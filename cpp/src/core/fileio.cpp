#include "fileio.h"

#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QSaveFile>
#include <QStringDecoder>
#include <QRegularExpression>
#include <QStringList>
#include <QtEndian>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <numeric>
#include <optional>

#include "errors.h"

namespace lr::fileio {

namespace {

[[noreturn]] void fail(const QString& msg) { throw Error(msg.toStdString()); }

// Python float(s): surrounding whitespace, inf/infinity/nan, underscores between digits.
std::optional<double> num(const QString& s0) {
    QString s = s0.trimmed().toLower();
    if (s.isEmpty()) return std::nullopt;
    QString body = s;
    double sign = 1.0;
    if (body.startsWith('+') || body.startsWith('-')) {
        sign = body.startsWith('-') ? -1.0 : 1.0;
        body = body.mid(1);
    }
    if (body == "inf" || body == "infinity") return sign * INFINITY;
    if (body == "nan") return std::nan("");
    static const QRegularExpression re(
        R"(^[+-]?(?:\d(?:_?\d)*(?:\.(?:\d(?:_?\d)*)?)?|\.\d(?:_?\d)*)(?:e[+-]?\d(?:_?\d)*)?$)");
    if (!re.match(s).hasMatch()) return std::nullopt;
    s.remove('_');
    bool ok = false;
    const double v = QLocale::c().toDouble(s, &ok);
    return v;            // !ok only on overflow/underflow, where Qt returns +-inf / 0 like Python
}

double toFloat(const QString& s) {                  // float(s), raising like Python
    const auto v = num(s);
    if (!v) fail(QString("could not convert string to float: '%1'").arg(s));
    return *v;
}

QString fixed(double v, int prec) {                 // f"{v:.{prec}f}"
    QString s = QString::number(v, 'f', prec);
    if (std::signbit(v) && !std::isnan(v) && !s.startsWith('-')) s.prepend('-');
    return s;
}

// Intensities to write: 4 decimals, or 10 significant digits when every value is below 0.1 (processed data, e.g.
// normalised to unit area, 1e-5 .. 1e-3, which 4 decimals round to 0.0000 .. 0.0010; 4 decimals keep less than 3 digits).
bool smallValues(const Vec& y) {
    double m = 0;
    for (double v : y)
        if (std::isfinite(v)) m = std::max(m, std::abs(v));
    return m < 0.1;
}
QString yText(double v, bool small) { return small ? QString::number(v, 'g', 10) : fixed(v, 4); }

// str(float) of Python: shortest repr, exponent outside 1e-4 <= |v| < 1e16
QString pyRepr(double v) {
    if (std::isnan(v)) return "nan";
    if (std::isinf(v)) return v > 0 ? "inf" : "-inf";
    if (v == 0.0) return std::signbit(v) ? "-0.0" : "0.0";
    QString e;
    for (int p = 0; p <= 17; ++p) {
        e = QString::number(v, 'e', p);
        if (e.toDouble() == v) break;
    }
    const int epos = int(e.indexOf('e'));
    QString mant = e.left(epos);
    const int exp = e.mid(epos + 1).toInt();
    const bool neg = mant.startsWith('-');
    if (neg) mant = mant.mid(1);
    QString digits = mant;
    digits.remove('.');
    while (digits.size() > 1 && digits.endsWith('0')) digits.chop(1);
    QString out;
    if (exp >= -4 && exp < 16) {
        if (exp >= 0) {
            QString ip = digits.left(exp + 1), fp = digits.mid(exp + 1);
            while (ip.size() < exp + 1) ip += '0';
            out = ip + "." + (fp.isEmpty() ? QString("0") : fp);
        } else {
            out = "0." + QString(-exp - 1, '0') + digits;
        }
    } else {
        out = digits.left(1) + (digits.size() > 1 ? "." + digits.mid(1) : QString()) + "e" + (exp < 0 ? "-" : "+") +
              QString::number(std::abs(exp)).rightJustified(2, '0');
    }
    return neg ? "-" + out : out;
}

void setMetaIn(Meta& meta, const QString& k, const QString& v) {
    for (auto& kv : meta)
        if (kv.first == k) { kv.second = v; return; }
    meta.emplace_back(k, v);
}

QString metaIn(const Meta& meta, const QString& k, const QString& fallback) {
    for (const auto& kv : meta)
        if (kv.first == k) return kv.second;
    return fallback;
}

QStringList splitLines(const QString& text) {       // str.splitlines()
    static const QRegularExpression re("\r\n|[\r\n\v\f\x1c\x1d\x1e\u0085  ]");
    QStringList lines = text.split(re);
    if (!lines.isEmpty() && lines.last().isEmpty()) lines.removeLast();
    return lines;
}

QStringList csvRow(const QString& line) {           // csv.reader, excel dialect, one line
    QStringList out;
    if (line.isEmpty()) return out;
    QString cur;
    enum { Start, Field, Quoted } st = Start;
    for (int i = 0; i < line.size(); ++i) {
        const QChar c = line[i];
        if (st == Quoted) {
            if (c == '"') {
                if (i + 1 < line.size() && line[i + 1] == '"') { cur += '"'; ++i; }
                else st = Field;
            } else {
                cur += c;
            }
        } else if (c == ',') {
            out << cur;
            cur.clear();
            st = Start;
        } else if (c == '"' && st == Start) {
            st = Quoted;
        } else {
            cur += c;
            st = Field;
        }
    }
    out << cur;
    return out;
}

QString csvField(const QString& s) {                // csv.writer, QUOTE_MINIMAL
    if (s.contains(',') || s.contains('"') || s.contains('\r') || s.contains('\n'))
        return '"' + QString(s).replace("\"", "\"\"") + '"';
    return s;
}

QByteArray readAll(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) fail(QString("cannot read %1").arg(path));
    return f.readAll();
}

QString baseName(const QString& path) { return QFileInfo(path).fileName(); }

// Text of a file: UTF-8 (BOM dropped), UTF-16 LE/BE with or without BOM, else Latin-1 when it is not valid UTF-8.
bool looksUtf16(const QByteArray& raw, bool* bigEndian = nullptr) {
    const qsizetype n = std::min<qsizetype>(raw.size(), 256) & ~qsizetype(1);
    if (n < 4) return false;
    int zeroEven = 0, zeroOdd = 0;
    for (qsizetype i = 0; i < n; i += 2) {
        zeroEven += raw[i] == '\0';
        zeroOdd += raw[i + 1] == '\0';
    }
    const int pairs = int(n / 2);
    // ASCII in UTF-16 has a zero high byte; allow a few characters above U+00FF ("cm⁻¹", "µ"), none zero on the other side
    if (zeroOdd * 10 >= pairs * 9 && zeroEven == 0) { if (bigEndian) *bigEndian = false; return true; }
    if (zeroEven * 10 >= pairs * 9 && zeroOdd == 0) { if (bigEndian) *bigEndian = true; return true; }
    return false;
}

QString decodeText(const QByteArray& raw) {
    if (raw.startsWith("\xEF\xBB\xBF")) return QString::fromUtf8(raw.mid(3));
    if (raw.startsWith("\xFF\xFE")) return QStringDecoder(QStringDecoder::Utf16LE).decode(raw.mid(2));
    if (raw.startsWith("\xFE\xFF")) return QStringDecoder(QStringDecoder::Utf16BE).decode(raw.mid(2));
    bool be = false;
    if (looksUtf16(raw, &be)) return QStringDecoder(be ? QStringDecoder::Utf16BE : QStringDecoder::Utf16LE).decode(raw);
    QStringDecoder utf8(QStringDecoder::Utf8);
    const QString s = utf8.decode(raw);
    return utf8.hasError() ? QString::fromLatin1(raw) : s;
}

// A number with a decimal comma ("150,07", "-3,6", "1,5E-03")
bool decimalComma(const QString& s) {
    static const QRegularExpression re(R"(^[+-]?\d+,\d+(?:[eE][+-]?\d+)?$)");
    return re.match(s).hasMatch();
}

// One row of a text table. ';' separates cells (empty cells kept); else runs of tabs or spaces; else ','
// (empty cells kept). Decimal commas are read when another separator is used: "150,07;-3,6", "150,07<tab>-3,6".
// (a leading tab or ';' is an empty first cell: "<tab>150<tab>20" is a row without x, not x = 150)
QString trimKeepTabs(const QString& line) {
    int a = 0, b = int(line.size());
    while (a < b && line[a].isSpace() && line[a] != '\t') ++a;
    while (b > a && line[b - 1].isSpace()) --b;
    return line.mid(a, b - a);
}

QStringList splitCells(const QString& line) {
    static const QRegularExpression ws("[\t ]+");
    const QString t = trimKeepTabs(line);
    if (t.contains(';')) {
        QStringList p = t.split(';');
        for (QString& c : p) {
            c = c.trimmed();
            if (decimalComma(c)) c.replace(',', '.');
        }
        return p;
    }
    if (t.contains('\t')) {   // tabs: each tab ends a cell, empty cells kept ("200<tab><tab>9": no intensity)
        QStringList q = t.split('\t');
        for (QString& c : q) c = c.trimmed();
        if (q.size() >= 2 && std::all_of(q.begin(), q.end(), [](const QString& c) { return !c.contains(',') || decimalComma(c); })) {
            for (QString& c : q) c.replace(',', '.');
            return q;
        }
    }
    QStringList p = t.split(ws, Qt::SkipEmptyParts);
    if (p.size() >= 2 && std::all_of(p.begin(), p.end(), [](const QString& c) { return !c.contains(',') || decimalComma(c); })) {
        for (QString& c : p) c.replace(',', '.');
        return p;
    }
    QStringList out;
    for (const QString& c : t.split(',')) {
        const QStringList w = c.trimmed().split(ws, Qt::SkipEmptyParts);
        if (w.size() <= 1) out << c.trimmed();
        else out << w;
    }
    return out;
}

// The laser wavelength (nm) named in a header text ("Laser wavelength: 532.1 nm", "laser=785 nm", "laser line 633"),
// 0 = none. Only a number with the unit nm, or under a key that says wavelength (wave, line, λ, excitation, "(nm)");
// a number with another unit ("500 mW", "50 %") or under a power key is never taken.
double laserIn(const QString& text) {
    static const QRegularExpression re(R"(laser([^0-9\r\n]{0,40}?)(\d{3,4}(?:[.,]\d+)?)(?!\d)(\s*(nm|mw|µw|uw|kw|w|mj|j|%)(?![a-z]))?)",
                                       QRegularExpression::CaseInsensitiveOption);
    for (auto it = re.globalMatch(text); it.hasNext();) {
        const auto m = it.next();
        const QString between = m.captured(1).toLower(), unit = m.captured(4).toLower();
        if (between.contains("power") || between.contains("mw") || between.contains('%') || between.contains("intens")) continue;
        if (!unit.isEmpty() && unit != "nm") continue;
        if (!(unit == "nm" || between.contains("wave") || between.contains("line") || between.contains("nm") ||
              between.contains(QChar(0x03BB)) || between.contains("excit")))
            continue;
        const double v = QString(m.captured(2)).replace(',', '.').toDouble();
        if (v >= 200 && v <= 1100) return v;
    }
    return 0;
}

// Absolute wavelengths (nm) to Raman shift (cm-1) with the laser line; refuses without one.
void wavelengthToShift(Vec& x, Meta& meta, double laserNm, const QString& file, const QString& what) {
    if (laserNm <= 0)
        fail(QString("%1: the x axis is %2, not a Raman shift; the file does not give the laser wavelength to convert it")
                 .arg(file, what));
    for (double& v : x) v = 1e7 / laserNm - 1e7 / v;
    setMetaIn(meta, "x_axis", QString("converted from %1, laser %2 nm").arg(what, QString::number(laserNm)));
}

// ---- LibreRaman CSV (single spectrum or series table)
std::vector<DataSpectrum> readOwn(const QStringList& lines, const QString& base, const QString& path) {
    Meta meta;
    std::vector<QStringList> rows;
    bool semicolons = false;                                  // saved again by a spreadsheet: "a;b", decimal commas
    bool comments = false;
    // a recording's banner "# Cora 5000 spectrum, 2026-11-20T18:21:07+01:00" (Spectrum::saveCsv): a title and the
    // time, not "key: value" (read as key "...T18" = "21:07+01:00" before 0.7.19)
    static const QRegularExpression banner(R"(^#\s*(.+) spectrum, (\d{4}-\d\d-\d\dT\d\d:\d\d\S*)\s*$)");
    if (!lines.isEmpty())
        if (const auto m = banner.match(lines[0]); m.hasMatch()) {
            setMetaIn(meta, "instrument", m.captured(1).trimmed());
            setMetaIn(meta, "acquired", m.captured(2));
        }
    for (const QString& line : lines) {
        if (line.startsWith('#')) {
            comments = true;
            if (&line == &lines[0] && banner.match(line).hasMatch()) continue;
            const QString t = line.mid(1).trimmed();
            const int c = int(t.indexOf(':'));
            if (c >= 0 && c + 1 < t.size()) setMetaIn(meta, t.left(c).trimmed(), t.mid(c + 1).trimmed());
        } else if (!line.trimmed().isEmpty()) {
            if (rows.empty()) semicolons = line.contains(';') && !line.contains(',');
            if (semicolons) {
                QStringList r = line.split(';');
                for (QString& c : r)
                    if (decimalComma(c.trimmed())) c = c.trimmed().replace(',', '.');
                rows.push_back(r);
            } else {
                rows.push_back(csvRow(line));
            }
        }
    }
    if (rows.empty()) fail(QString("%1: no data").arg(baseName(path)));
    QStringList hdr;
    for (const QString& h : rows[0]) hdr << h.trimmed();
    std::vector<QStringList> data;
    for (size_t i = 1; i < rows.size(); ++i)
        if (!rows[i].isEmpty() && num(rows[i][0])) data.push_back(rows[i]);
    auto cell = [&](const QStringList& r, int j) {
        if (j >= r.size()) fail(QString("%1: row too short").arg(baseName(path)));
        return r[j];
    };
    const int xi = hdr.contains("raman_shift_cm1") ? int(hdr.indexOf("raman_shift_cm1")) : 0;
    Vec x;
    for (const QStringList& r : data) x.push_back(toFloat(cell(r, xi)));
    std::vector<DataSpectrum> out;
    // series table (also of one spectrum), or a table of spectra on a common axis (writeTable: no comment lines, no
    // intensity column; the column names are the spectra's names). An empty cell is a point that spectrum does not
    // have (a shorter spectrum in a series): left out, not read as 0.
    const bool series = hdr.size() >= 2 && hdr[1].startsWith("t=");
    const bool table = !series && hdr.size() >= 2 && !comments && hdr[0] == "raman_shift_cm1" &&
                       !hdr.contains("intensity") && !hdr.contains("difference");
    if (series || table) {
        for (int j = 1; j < hdr.size(); ++j) {
            DataSpectrum d;
            d.name = series ? base + " " + hdr[j] : hdr[j];
            for (size_t i = 0; i < data.size(); ++i)
                if (const auto v = num(cell(data[i], j))) {
                    d.x.push_back(x[i]);
                    d.y.push_back(*v);
                }
            d.meta = meta;
            if (series) setMetaIn(d.meta, "time", hdr[j]);
            d.source = path;
            out.push_back(std::move(d.sorted()));
        }
        return out;
    }
    auto column = [&](const QString& name) -> std::optional<Vec> {
        const int j = int(hdr.indexOf(name));
        if (j < 0) return std::nullopt;
        Vec v;
        for (const QStringList& r : data) {
            const auto n = num(cell(r, j));
            if (!n) return std::nullopt;
            v.push_back(*n);
        }
        return v;
    };
    auto y = column("intensity");
    if (!y) y = column("difference");                         // early test files
    if (!y) fail(QString("%1: no intensity column").arg(baseName(path)));
    auto sig = column("signal");
    if (!sig) sig = column("laser");
    DataSpectrum d;
    d.name = metaIn(meta, "sample", base);
    if (d.name.isEmpty()) d.name = base;
    d.x = x;
    d.y = *y;
    d.meta = meta;
    d.source = path;
    d.signal = sig.value_or(Vec());
    d.background = column("background").value_or(Vec());
    out.push_back(std::move(d.sorted()));
    return out;
}

// ---- vendor CSV / TXT
std::vector<DataSpectrum> readVendor(const QStringList& lines, const QString& base, const QString& path) {
    static const QRegularExpression sep("[,\t]");
    Meta meta;
    Vec x, y;
    bool inData = false;
    for (const QString& line : lines) {
        QStringList parts;
        const QStringList tabs = line.split('\t');
        if (tabs.size() > 1 && line.contains(',') && std::any_of(tabs.begin(), tabs.end(), [](const QString& c) { return decimalComma(c.trimmed()); })) {
            for (const QString& c : tabs) {                   // tab-separated with decimal commas ("150,07<tab>-3,6")
                if (decimalComma(c.trimmed())) parts << c.trimmed().replace(',', '.');
                else for (const QString& p : c.split(',')) parts << p.trimmed();
            }
        } else {
            for (const QString& p : line.split(sep)) parts << p.trimmed();
        }
        if (!inData) {
            if (parts[0].startsWith("Spectrum_Raman_Shift") || parts[0].toLower().startsWith("raman")) {
                inData = true;
            } else if (parts[0].endsWith(':')) {
                QStringList v;
                for (int i = 1; i < parts.size(); ++i)
                    if (!parts[i].isEmpty()) v << parts[i];
                setMetaIn(meta, parts[0].chopped(1), v.join(' '));
            }
            continue;
        }
        if (parts.size() >= 2 && num(parts[0]) && num(parts[1])) {
            x.push_back(*num(parts[0]));
            y.push_back(*num(parts[1]));
        } else if (!x.empty() && !num(parts[0])) {          // end of the data (a shift without intensity: skipped)
            break;
        }
    }
    if (x.empty()) fail(QString("%1: the file contains no spectrum data").arg(baseName(path)));
    setMetaIn(meta, "format", "vendor text");
    DataSpectrum d{base, x, y, meta, path, {}, {}, {}};
    return {std::move(d.sorted())};
}

// ---- any text with two numeric columns
// The header of the first column names the x axis: "Wavelength (nm)" is converted with the laser line given in the
// file, or refused; "Pixel" is refused. A row with an empty cell is left out.
// Three or more columns (x and two or more data columns): one spectrum per data column, named from its heading (the
// file name and the column number when it has none); columns that are clearly not spectra (SD, std, error, err,
// uncertainty, ±, n) are left out and the note says which. A point is left out where that column's cell is empty.

// Cells of a heading row, read with CSV quoting ("a; b" in quotes is one cell): one separator only, the first of
// ';', tab, ',' found outside quotes, else blanks, so "Raman shift (cm-1)" stays one cell. A leading tab or separator
// is an empty first cell.
QStringList headingRow(const QString& line) {
    const QString t = trimKeepTabs(line);
    QChar sep;
    bool quoted = false, semi = false, tab = false, comma = false;
    for (const QChar c : t) {
        if (c == '"') quoted = !quoted;
        else if (!quoted) semi = semi || c == ';', tab = tab || c == '\t', comma = comma || c == ',';
    }
    sep = semi ? QChar(';') : tab ? QChar('\t') : comma ? QChar(',') : QChar();
    QStringList c;
    if (sep.isNull()) {
        c = t.split(QRegularExpression("[ ]+"), Qt::SkipEmptyParts);
    } else {
        QString cur;
        quoted = false;
        for (int i = 0; i < t.size(); ++i) {
            const QChar ch = t[i];
            if (ch == '"') {
                if (quoted && i + 1 < t.size() && t[i + 1] == '"') cur += '"', ++i;
                else quoted = !quoted;
            } else if (ch == sep && !quoted) {
                c << cur;
                cur.clear();
            } else {
                cur += ch;
            }
        }
        c << cur;
    }
    for (QString& h : c) h = h.trimmed();
    return c;
}

// True when the line has a cell separator (';', tab, ',') outside quotes
bool hasSeparator(const QString& line) {
    bool quoted = false;
    for (const QChar c : line) {
        if (c == '"') quoted = !quoted;
        else if (!quoted && (c == ';' || c == '\t' || c == ',')) return true;
    }
    return false;
}

// A column heading that names something other than a spectrum (a spread or a count)
bool notSpectrum(const QString& heading) {
    static const QRegularExpression re(
        R"((^|[^a-z])(sd|s\.d\.|std|stdev|st\.? ?dev|standard deviation|error|err|uncertainty)([^a-z]|$))");
    const QString h = heading.trimmed().toLower();
    return h == "n" || h.contains(QChar(0x00B1)) || h.contains("+/-") || re.match(h).hasMatch();
}

std::vector<DataSpectrum> readColumns(const QStringList& lines, const QString& base, const QString& path) {
    std::vector<QStringList> rows;                            // data rows (x numeric, at least one value)
    QString text;                                             // all text rows
    QString oldHeader;                                        // x heading as before 0.7.19 (two-column files)
    QString header;                                           // x heading of the last heading row before the data
    QStringList headings;                                     // the cells of that row
    QString headingLine;
    int noX = 0;                                              // rows with values but no x (skipped)
    for (const QString& line : lines) {
        const QStringList parts = splitCells(line);
        const bool xNum = parts.size() >= 1 && num(parts[0]).has_value();
        bool anyY = false;
        for (int j = 1; j < parts.size() && !anyY; ++j) anyY = num(parts[j]).has_value();
        if (xNum && parts.size() >= 2 && anyY) {
            rows.push_back(parts);
        } else if (!xNum) {
            if (parts.size() >= 2 && parts[0].trimmed().isEmpty() && anyY) {   // "<tab>150<tab>20": no x
                ++noX;
                continue;
            }
            text += line + '\n';
            if (rows.empty() && parts.size() >= 2 && !line.trimmed().startsWith('#')) {
                const QStringList cells = headingRow(line);
                const QString first = (hasSeparator(line) ? cells.value(0) : line.trimmed()).toLower();
                if (!line.contains(':') && !line.contains('=')) oldHeader = first;   // not "Laser: 532 nm"
                // a heading, unless it is a "key: value" line (the first cell holds the ':' or '='): "t=0s" and
                // "time: s" in later cells are column names
                if (!cells.value(0).contains(':') && !cells.value(0).contains('=')) {
                    header = first;
                    headings = cells;
                    headingLine = line;
                }
            }
        }
    }
    int ncol = 0;
    for (const QStringList& r : rows) ncol = std::max(ncol, int(r.size()));
    // a trailing separator ("100,5,") makes an empty last column without a heading: not a column
    while (ncol > 2 && headings.value(ncol - 1).trimmed().isEmpty() &&
           std::all_of(rows.begin(), rows.end(), [&](const QStringList& r) { return r.value(ncol - 1).trimmed().isEmpty(); }))
        --ncol;
    if (ncol <= 2) header = oldHeader;                        // two columns: as before
    // headings separated by blanks ("Raman shift A B") cannot be matched to the columns when the counts differ
    if (headings.size() != ncol && !hasSeparator(headingLine)) headings.clear();
    auto label = [&](int j) {
        return headings.value(j).isEmpty() ? QString::number(j + 1) : QString("“%1”").arg(headings.value(j));
    };
    // Three or more columns: every data column by the same rule, whatever its position. Left out: headings that
    // name a spread or a count, columns with fewer than two values, columns with the same value in every row.
    std::vector<int> cols;
    QStringList skipped, few;
    if (ncol == 2) cols.push_back(1);                         // two columns: the data column as before
    for (int j = 1; ncol > 2 && j < ncol; ++j) {
        int n = 0;
        std::optional<double> first;
        bool same = true;
        for (const QStringList& r : rows)
            if (j < r.size())
                if (const auto v = num(r[j])) {
                    ++n;
                    if (!first) first = v;
                    same = same && *v == *first;
                }
        const QString h = headings.value(j);
        if (n == 0 && h.isEmpty()) continue;                  // a trailing separator makes an empty column
        if (notSpectrum(h)) skipped << label(j);
        else if (n < 2) few << label(j);
        else if (same) skipped << label(j);
        else cols.push_back(j);
    }
    QStringList notes;
    if (!skipped.isEmpty())
        notes << QString("%1 left out (not a spectrum)").arg(skipped.size() == 1 ? "column " + skipped[0] : "columns " + skipped.join(", "));
    if (!few.isEmpty())
        notes << QString("%1 left out (fewer than two points)").arg(few.size() == 1 ? "column " + few[0] : "columns " + few.join(", "));
    if (noX > 0) notes << QString("%1 row%2 without x skipped").arg(noX).arg(noX == 1 ? "" : "s");
    if (rows.empty()) fail(QString("%1: no numeric columns found").arg(path));
    if (cols.empty())                                         // every data column left out: nothing is opened
        fail(QString("%1: no spectrum in the file: %2").arg(baseName(path), notes.join("; ")));
    Meta meta = {{"format", "columns"}};
    static const QRegularExpression nmRe(R"((^|[^a-z])(nm|wavelength)([^a-z]|$))"), umRe(R"((^|[^a-z])(um|µm|μm|micron|micromet))");
    if (pixelHeading(header))
        fail(QString("%1: the x axis is pixel numbers, not a Raman shift").arg(baseName(path)));
    const bool wavelength = (nmRe.match(header).hasMatch() || umRe.match(header).hasMatch()) && !header.contains("cm") && !header.contains("shift");
    const bool um = umRe.match(header).hasMatch();
    const double laser = wavelength ? laserIn(text) : 0;
    std::vector<DataSpectrum> out;
    for (int j : cols) {
        Vec x, y;
        for (const QStringList& r : rows)
            if (j < r.size())
                if (const auto v = num(r[j])) {
                    x.push_back(*num(r[0]));
                    y.push_back(*v);
                }
        if (x.empty()) continue;
        Meta m = meta;
        if (wavelength) {
            if (um) for (double& v : x) v *= 1000.0;
            wavelengthToShift(x, m, laser, baseName(path), um ? "wavelength in µm" : "wavelength in nm");
            setMetaIn(m, "laser_nm", QString::number(laser));
        }
        QString name = base;
        if (cols.size() > 1) {
            const QString h = headings.value(j);
            name = h.isEmpty() ? QString("%1 column %2").arg(base).arg(j + 1) : h;
            setMetaIn(m, "column", QString::number(j + 1));
        }
        DataSpectrum d{name, x, y, m, path, {}, {}, {}};
        out.push_back(std::move(d.sorted()));
    }
    if (out.empty()) fail(QString("%1: no numeric columns found").arg(path));
    if (!notes.isEmpty()) out.front().note = notes.join("; ");
    return out;
}

Vec linspace(double a, double b, long n) {          // numpy.linspace
    Vec v(size_t(std::max(n, 0L)));
    if (n == 1) v[0] = a;
    if (n < 2) return v;
    const double step = (b - a) / double(n - 1);
    for (long i = 0; i < n; ++i) v[size_t(i)] = double(i) * step + a;
    v[size_t(n - 1)] = b;
    return v;
}

// ---- Galactic SPC (new format, 0x4B)
constexpr int kTMULTI = 0x04, kTRANDM = 0x08, kTORDRD = 0x10, kTXYXYS = 0x40, kTXVALS = 0x80;

double zSeconds(int fztype) {               // factor to seconds of a time z axis, 0 = not a time
    switch (fztype) {
    case 4: return 1.0;                     // XSECS
    case 5: return 60.0;                    // XMINUTS
    case 11: return 86400.0;                // XDAYS
    case 23: return 1e-3;                   // XMSEC
    case 24: return 1e-6;                   // XUSEC
    case 25: return 1e-9;                   // XNSEC
    case 30: return 3600.0;                 // XHOURS
    default: return 0.0;
    }
}

QString gNum(double v) { return QString::number(v, 'g', 7); }   // float32 values, shortest useful form

// ---- WDF (Renishaw microscopes): blocks of a 16-byte header (4 letters, uid, length with the header); WDF1 is the
// file header, XLST the Raman shifts, DATA the counts of all spectra, ORGN the stage positions of a map. Layout checked
// against 40 text exports of the same spectra (all points equal).
std::vector<DataSpectrum> readWdf(const QString& path, const QByteArray& b, const QString& base) {
    const auto* u = reinterpret_cast<const uchar*>(b.constData());
    const quint64 size = quint64(b.size());
    auto u32 = [&](quint64 o) { return qFromLittleEndian<quint32>(u + o); };
    auto u64 = [&](quint64 o) { return qFromLittleEndian<quint64>(u + o); };
    auto f32 = [&](quint64 o) {
        const quint32 w = u32(o);
        float f;
        std::memcpy(&f, &w, 4);
        return double(f);
    };
    auto f64 = [&](quint64 o) {
        const quint64 w = u64(o);
        double f;
        std::memcpy(&f, &w, 8);
        return f;
    };
    if (size < 512) fail(QString("%1: truncated WDF file").arg(path));
    struct Block { quint64 at = 0, len = 0; };
    Block xl, data, org;
    for (quint64 o = 0; o + 16 <= size;) {
        const quint64 len = u64(o + 8);
        if (len < 16 || len > size - o) fail(QString("%1: truncated WDF file").arg(path));
        const QByteArray id = b.mid(qsizetype(o), 4);
        if (id == "XLST" && !xl.len) xl = {o, len};
        else if (id == "DATA" && !data.len) data = {o, len};
        else if (id == "ORGN" && !org.len) org = {o, len};
        o += len;
    }
    const quint64 n = u32(60), capacity = u64(64), nx = u32(88);
    quint64 count = u64(72);                              // spectra measured; fewer than the capacity if stopped early
    if (!xl.len || !data.len || n < 2 || nx != n || count < 1 || count > capacity || (xl.len - 16) / 4 < n + 2 ||
        (data.len - 16) / 4 / n < count)
        fail(QString("%1: not a WDF file with Raman spectra that can be read").arg(path));
    if (u32(xl.at + 16) != 1 || u32(xl.at + 20) != 1)     // axis: Raman shift in cm-1
        fail(QString("%1: the x axis of this WDF file is not a Raman shift in cm⁻¹").arg(path));
    Vec x(static_cast<std::size_t>(n));
    for (quint64 i = 0; i < n; ++i) x[i] = f32(xl.at + 24 + 4 * i);
    for (quint64 i = 1; i < n; ++i)
        if (!std::isfinite(x[i - 1]) || !std::isfinite(x[i]) || x[i] == x[i - 1] || (x[i] > x[i - 1]) != (x[1] > x[0]))
            fail(QString("%1: the Raman shifts in this WDF file are damaged").arg(path));
    Meta meta = {{"format", "WDF"}};
    if (const double k = f32(156); k > 9000 && k < 50000) setMetaIn(meta, "laser_nm", QString::number(1e7 / k, 'f', 1));
    if (const quint32 acc = u32(80); acc > 0 && acc < 1000000) setMetaIn(meta, "accumulations", QString::number(acc));
    // stage positions: the number of entries, then per entry type (bit 31 = primary), unit, 16 letters, one double per place of the capacity
    struct Origin { const char* key; quint64 at; };
    std::vector<Origin> places;
    if (org.len >= 20 && capacity > 1 && capacity <= (org.len - 20) / 8) {
        const quint64 step = 24 + 8 * capacity, entries = std::min<quint64>(u32(org.at + 16), (org.len - 20) / step);
        for (quint64 k = 0; k < entries; ++k) {
            const quint64 at = org.at + 20 + k * step;
            const quint32 type = u32(at) & 0x7fffffffu;
            if (type == 3 || type == 4) places.push_back({type == 3 ? "stage_x_um" : "stage_y_um", at + 24});
        }
    }
    std::vector<DataSpectrum> out;
    for (quint64 k = 0; k < count; ++k) {
        DataSpectrum d;
        d.name = capacity == 1 ? base : QString("%1 #%2").arg(base).arg(k + 1);
        d.x = x;
        d.y.resize(static_cast<std::size_t>(n));
        for (quint64 i = 0; i < n; ++i) d.y[i] = f32(data.at + 16 + 4 * (k * n + i));
        d.meta = meta;
        for (const Origin& p : places) setMetaIn(d.meta, p.key, gNum(f64(p.at + 8 * k)));
        d.source = path;
        d.sorted();
        out.push_back(std::move(d));
    }
    return out;
}

std::vector<DataSpectrum> readSpc(const QString& path, const QString& base, double laserOption) {
    const QByteArray b = readAll(path);
    const auto* u = reinterpret_cast<const uchar*>(b.constData());
    const qsizetype size = b.size();
    auto need = [&](qsizetype end) {
        if (end > size) fail(QString("%1: truncated SPC file").arg(path));
    };
    need(512);
    const int flags = u[0], ver = u[1], fexp = u[3];
    if (ver != 0x4B) fail(QString("%1: only the new Galactic SPC format (0x4B) is supported").arg(path));
    const quint32 npts = qFromLittleEndian<quint32>(u + 4);
    double first, last;
    {
        const quint64 a = qFromLittleEndian<quint64>(u + 8), c = qFromLittleEndian<quint64>(u + 16);
        std::memcpy(&first, &a, 8);
        std::memcpy(&last, &c, 8);
    }
    const quint32 nsub = qFromLittleEndian<quint32>(u + 24);
    const int fztype = u[30];
    QByteArray cb = b.mid(88, 130);
    const qsizetype nul = cb.indexOf('\0');
    if (nul >= 0) cb.truncate(nul);
    const QString comment = QString::fromLatin1(cb);
    Meta meta = {{"format", "SPC"}, {"comment", comment}};
    for (const QString& item : comment.split(',')) {
        const int eq = int(item.indexOf('='));
        if (eq >= 0 && eq + 1 < item.size()) setMetaIn(meta, item.left(eq).trimmed(), item.mid(eq + 1).trimmed());
    }
    auto f32 = [&](qsizetype off) {
        const quint32 w = qFromLittleEndian<quint32>(u + off);
        float f;
        std::memcpy(&f, &w, 4);
        return double(f);
    };
    // log block: "key=value" lines (written by MultiEncoder; other programs' logs are read the same way)
    const quint32 flogoff = qFromLittleEndian<quint32>(u + 248);
    if (flogoff >= 512 && qsizetype(flogoff) + 64 <= size) {
        const quint32 sizd = qFromLittleEndian<quint32>(u + flogoff), txto = qFromLittleEndian<quint32>(u + flogoff + 8);
        const qsizetype from = qsizetype(flogoff) + qsizetype(txto);
        const qsizetype to = std::min<qsizetype>(size, qsizetype(flogoff) + qsizetype(sizd));
        if (txto >= 64 && from < to) {
            QByteArray text = b.mid(from, to - from);
            const qsizetype end = text.indexOf('\0');
            if (end >= 0) text.truncate(end);
            for (const QString& line : QString::fromUtf8(text).split(QRegularExpression("[\r\n]+"), Qt::SkipEmptyParts)) {
                const int eq = int(line.indexOf('='));
                if (eq > 0) setMetaIn(meta, line.left(eq).trimmed(), line.mid(eq + 1).trimmed());
            }
        }
    }
    const bool xyxys = (flags & kTXYXYS) != 0;
    qsizetype off = 512;
    Vec xs;
    if ((flags & kTXVALS) && !xyxys) {                        // TXVALS: one x array for all sub-files
        need(off + 4 * qsizetype(npts));
        for (quint32 i = 0; i < npts; ++i) xs.push_back(f32(off + 4 * qsizetype(i)));
        off += 4 * qsizetype(npts);
    }
    std::vector<DataSpectrum> out;
    Vec zs;
    const quint32 count = std::max<quint32>(1, nsub);
    for (quint32 k = 0; k < count; ++k) {
        need(off + 32);
        const int subExp = u[off + 1];
        zs.push_back(f32(off + 4));
        const quint32 n = xyxys ? qFromLittleEndian<quint32>(u + off + 16) : npts;
        off += 32;                                            // sub-file header
        Vec x;
        if (xyxys) {                                          // TXYXYS: x array in every sub-file
            need(off + 4 * qsizetype(n));
            for (quint32 i = 0; i < n; ++i) x.push_back(f32(off + 4 * qsizetype(i)));
            off += 4 * qsizetype(n);
        }
        // 0x80 (in the header or the sub-file) = IEEE float; otherwise a signed power-of-two exponent (the
        // sub-file's, or the header's when the sub-file has none) and 32-bit, or 16-bit with TSPREC, integers
        const bool isFloat = fexp == 0x80 || subExp == 0x80;
        const int e = qint8(subExp != 0 ? subExp : fexp);
        const bool y16 = !isFloat && (flags & 0x01);
        const qsizetype w = y16 ? 2 : 4;
        need(off + w * qsizetype(n));
        Vec y(n);
        for (quint32 i = 0; i < n; ++i) {
            const qsizetype o = off + w * qsizetype(i);
            y[i] = isFloat ? f32(o)
                   : y16   ? double(qFromLittleEndian<qint16>(u + o)) * std::pow(2.0, e - 16)
                           : double(qFromLittleEndian<qint32>(u + o)) * std::pow(2.0, e - 32);
        }
        off += w * qsizetype(n);
        DataSpectrum d;
        d.name = nsub <= 1 ? base : QString("%1 #%2").arg(base).arg(k + 1);
        d.x = xyxys ? x : (flags & kTXVALS) ? xs : linspace(first, last, long(npts));
        d.y = y;
        d.meta = meta;
        d.source = path;
        out.push_back(std::move(d));
    }
    // x in nm or µm (fxtype 3, 2: absolute wavelength), or absolute wavenumbers (fxtype 1 with every x above
    // 5000 cm-1: no Raman shift of a usable spectrum gets there): converted with the laser line named in the comment
    // or log, unless one is given in the options (that one wins), or refused (LaserNeeded: the window asks, the command line needs
    // --laser-nm)
    const int fxtype = u[28];
    bool absolute = fxtype == 1 && !out.empty();
    for (const DataSpectrum& d : out)
        absolute = absolute && !d.x.empty() && std::all_of(d.x.begin(), d.x.end(), [](double v) { return v > 5000.0; });
    if (fxtype == 2 || fxtype == 3 || absolute) {
        QString labels;
        for (const auto& kv : meta)
            if (kv.first.contains("laser", Qt::CaseInsensitive) || kv.second.contains("laser", Qt::CaseInsensitive))
                    labels += kv.first + '=' + kv.second + '\n';   // a laser key, or a comment naming the laser; the key says power or wavelength
        // the laser given (the window's answer, --laser-nm) always wins over the file's
        const bool fromFile = !(laserOption > 0);
        const double laser = fromFile ? laserIn(labels) : laserOption;
        const QString what = absolute ? "absolute wavenumbers" : fxtype == 2 ? "wavelength in µm" : "wavelength in nm";
        if (!(laser > 0))
            throw LaserNeeded(QString("%1: the x axis is %2, not a Raman shift; the file does not give the laser wavelength to convert it")
                                  .arg(baseName(path), what).toStdString());
        for (DataSpectrum& d : out) {
            if (absolute) {
                for (double& v : d.x) v = 1e7 / laser - v;   // ascending wavenumbers give descending shifts: sorted below
                setMetaIn(d.meta, "x_axis", QString("converted from %1, laser %2 nm").arg(what, QString::number(laser)));
            } else {
                if (fxtype == 2) for (double& v : d.x) v *= 1000.0;
                wavelengthToShift(d.x, d.meta, laser, baseName(path), what);
            }
            setMetaIn(d.meta, "laser_nm", QString::number(laser));
            d.sorted();
        }
        if (!fromFile)
            out.front().note = QString("%1 converted to Raman shift with the laser wavelength given, %2 nm").arg(what, QString::number(laser));
    }
    // z values (time series): only when the file says they mean something
    const double fzinc = f32(312);
    const bool zUsed = (flags & kTMULTI) && nsub > 1 &&
                       ((flags & (kTRANDM | kTORDRD)) || fzinc != 0.0 ||
                        std::any_of(zs.begin(), zs.end(), [](double z) { return z != 0.0; }));
    for (size_t k = 0; k < out.size(); ++k) {
        DataSpectrum& d = out[k];
        if (zUsed) {
            // even z (no TORDRD/TRANDM): subtime of the first sub-file + k * fzinc (when fzinc is given)
            const double z = (flags & (kTRANDM | kTORDRD)) || fzinc == 0.0 ? zs[k] : zs[0] + double(k) * fzinc;
            setMetaIn(d.meta, "z", gNum(z));
            if (const double f = zSeconds(fztype); f > 0) {
                setMetaIn(d.meta, "series_elapsed_s", gNum(z * f));
                d.name = QString("%1 t=%2s").arg(base, gNum(z * f));
            }
        }
        d.sorted();
    }
    return out;
}

// ---- JCAMP-DX
// One line of (X++(Y..Y)) data in any JCAMP-DX form: AFFN (numbers separated by blanks, commas or signs; "1.5E-03"),
// SQZ (@, A-I, a-i: the first digit with its sign), DIF (%, J-R, j-r: difference to the value before), DUP (S-Z, s:
// the value or difference before repeated, count including itself), "?" = missing (NaN), "$$" = comment.
// difBefore: the line before ended in DIF form, so its last value is repeated here first (the "Y check") and dropped.
Vec asdfLine(const QString& line, bool& difBefore, const QString& file) {
    Vec out;
    enum Kind { None, Abs, Dif, Dup } kind = None;
    QString digits;
    bool lastDif = false;
    double diff = 0;
    auto bad = [&](const QString& why) { fail(QString("%1: JCAMP-DX data line \"%2\": %3").arg(file, line.left(40), why)); };
    auto flush = [&] {
        if (kind == None) return;
        const auto v = num(digits);
        if (!v) bad("\"" + digits + "\" is not a number");
        if (kind == Abs) {
            out.push_back(*v);
            lastDif = false;
        } else if (kind == Dif) {
            if (out.size() < 2) bad("a difference without a value before it");
            diff = *v;
            out.push_back(out.back() + diff);
            lastDif = true;
        } else {
            if (out.size() < 2 || *v < 1) bad("a repeat without a value before it");
            for (long k = 1; k < long(*v); ++k) out.push_back(lastDif ? out.back() + diff : out.back());
        }
        kind = None;
        digits.clear();
    };
    auto start = [&](Kind k, const QString& d) {
        flush();
        kind = k;
        digits = d;
    };
    for (int i = 0; i < line.size(); ++i) {
        const QChar c = line[i];
        const char a = c.unicode() < 128 ? char(c.unicode()) : '\x7f';
        const QChar next = i + 1 < line.size() ? line[i + 1] : QChar();
        const QChar next2 = i + 2 < line.size() ? line[i + 2] : QChar();
        if ((a == 'e' || a == 'E') && kind == Abs && digits.contains(QRegularExpression("\\d")) &&
            (((next == '+' || next == '-') && next2.isDigit()) || (digits.contains('.') && next.isDigit()))) {
            digits += c;                                      // exponent of an AFFN number
            if (next == '+' || next == '-') digits += line[++i];
        } else if (c.isDigit() || a == '.') {
            if (kind == None) kind = Abs;
            digits += c;
        } else if (a == '+' || a == '-') {
            start(Abs, QString(c));
        } else if (a == '@') {
            start(Abs, "0");
        } else if (a >= 'A' && a <= 'I') {
            start(Abs, QString::number(a - 'A' + 1));
        } else if (a >= 'a' && a <= 'i') {
            start(Abs, QString::number(-(a - 'a' + 1)));
        } else if (a == '%') {
            start(Dif, "0");
        } else if (a >= 'J' && a <= 'R') {
            start(Dif, QString::number(a - 'J' + 1));
        } else if (a >= 'j' && a <= 'r') {
            start(Dif, QString::number(-(a - 'j' + 1)));
        } else if (a >= 'S' && a <= 'Z') {
            start(Dup, QString::number(a - 'S' + 1));
        } else if (a == 's') {
            start(Dup, "9");
        } else if (a == '?') {
            flush();
            out.push_back(std::nan(""));
            lastDif = false;
        } else if (a == '$' && next == '$') {
            break;
        } else if (c.isSpace() || a == ',' || a == ';') {
            flush();
        } else {
            bad(QString("unexpected character '%1'").arg(c));
        }
    }
    flush();
    if (out.empty()) return out;   // a comment or blank line: the DIF state goes on to the next data line
    if (difBefore && out.size() >= 2) out.erase(out.begin() + 1);   // the Y check value
    difBefore = lastDif;
    return out;
}

struct JcampBlock {
    Meta meta;
    Vec x, y;
    enum { None, XyData, Points } mode = None;
    std::optional<double> firstx, lastx;
    std::optional<long> npts;
    double xf = 1.0, yf = 1.0;
    bool link = false;                                        // ##DATA TYPE=LINK
    bool difBefore = false;                                   // XYDATA: the line before ended in DIF form
    QString file;                                             // for messages

    void label(const QString& k, const QString& v, const QString& metaKey) {
        setMetaIn(meta, metaKey, v);
        if (k == "FIRSTX") firstx = toFloat(v);
        else if (k == "LASTX") lastx = toFloat(v);
        else if (k == "NPOINTS") npts = long(toFloat(v));
        else if (k == "XFACTOR") xf = toFloat(v);
        else if (k == "YFACTOR") yf = toFloat(v);
        else if (k == "XYDATA") { mode = XyData; difBefore = false; }
        else if (k == "XYPOINTS" || k == "PEAK TABLE") mode = Points;
        else if (k == "END") mode = None;
        else if (k == "DATA TYPE" && v.trimmed().toUpper() == "LINK") link = true;
    }
    void data(const QString& line) {
        static const QRegularExpression pairRe(R"(([-+]?[\d.eE+-]+)\s*,\s*([-+]?[\d.eE+-]+|\?))");

        if (mode == XyData) {
            const Vec vals = asdfLine(line, difBefore, file);
            if (vals.size() > 1)
                for (size_t i = 1; i < vals.size(); ++i) y.push_back(vals[i] * yf);
        } else if (mode == Points) {
            if (!line.contains(',')) {                        // pairs separated by blanks only: "150 3.6 160 4.2"
                Vec vals;
                static const QRegularExpression numOrMissing(R"([-+]?\d*\.?\d+(?:[eE][-+]?\d+)?|\?)");
                for (auto it = numOrMissing.globalMatch(line); it.hasNext();) {
                    const QString v = it.next().captured(0);
                    vals.push_back(v == "?" ? std::nan("") : toFloat(v));
                }
                for (size_t i = 0; i + 1 < vals.size(); i += 2) {
                    x.push_back(vals[i] * xf);
                    y.push_back(vals[i + 1] * yf);
                }
                return;
            }
            for (auto it = pairRe.globalMatch(line); it.hasNext();) {
                const auto m = it.next();
                x.push_back(toFloat(m.captured(1)) * xf);
                y.push_back(m.captured(2) == "?" ? std::nan("") : toFloat(m.captured(2)) * yf);
            }
        }
    }
    bool hasData() const { return !x.empty() || !y.empty(); }
    DataSpectrum finish(const QString& name, const QString& path) {
        if (x.empty() && !y.empty()) {
            if (!firstx || !lastx) fail(QString("%1: FIRSTX/LASTX missing").arg(baseName(path)));
            if (npts && *npts && long(y.size()) != *npts)
                fail(QString("%1: ##NPOINTS=%2, but the data hold %3 values").arg(baseName(path)).arg(*npts).arg(y.size()));
            const long n = npts && *npts ? *npts : long(y.size());
            x = linspace(*firstx, *lastx, n);
            if (x.size() > y.size()) x.resize(y.size());
        }
        else if (npts && *npts && long(x.size()) != *npts)
            fail(QString("%1: ##NPOINTS=%2, but the data hold %3 points").arg(baseName(path)).arg(*npts).arg(x.size()));
        // "?" = a missing value: that point is left out
        for (size_t i = y.size(); i-- > 0;)
            if (std::isnan(y[i]) && i < x.size()) {
                x.erase(x.begin() + std::ptrdiff_t(i));
                y.erase(y.begin() + std::ptrdiff_t(i));
            }
        if (x.empty()) fail(QString("%1: no data in the JCAMP-DX file").arg(baseName(path)));
        // x in nm or µm (absolute wavelength): converted with the laser line given in the file, or refused
        const QString xu = metaIn(meta, "XUNITS", QString()).trimmed().toUpper();
        const bool nm = xu.startsWith("NANOMETER") || xu == "NM", um = xu.startsWith("MICROMETER") || xu == "UM" || xu == "MICRONS";
        if (nm || um) {
            if (um) for (double& v : x) v *= 1000.0;
            QString labels;
            for (const auto& kv : meta)
                if (kv.first.contains("laser", Qt::CaseInsensitive) || kv.second.contains("laser", Qt::CaseInsensitive))
                    labels += kv.first + '=' + kv.second + '\n';   // a laser key, or a comment naming the laser; the key says power or wavelength
            const double laser = laserIn(labels);
            wavelengthToShift(x, meta, laser, baseName(path), um ? "wavelength in µm" : "wavelength in nm");
        }
        DataSpectrum d;
        d.name = name;
        d.x = x;
        d.y = y;
        d.meta = meta;
        d.source = path;
        return std::move(d.sorted());
    }
};

// "##KEY=value" -> (normalised label, value); false for data lines
bool jcampLabel(const QString& line, QString& k, QString& v) {
    if (!line.startsWith("##")) return false;
    const QString rest = line.mid(2);
    const int eq = int(rest.indexOf('='));
    k = (eq >= 0 ? rest.left(eq) : rest).trimmed().toUpper();
    v = eq >= 0 ? rest.mid(eq + 1).trimmed() : QString();
    return true;
}

std::vector<DataSpectrum> readJcamp(const QString& text, const QString& base, const QString& path) {
    JcampBlock b;
    b.file = baseName(path);
    QString k, v;
    for (const QString& line : splitLines(text)) {
        if (jcampLabel(line, k, v)) b.label(k, v, k);
        else b.data(line);
    }
    QString name = metaIn(b.meta, "TITLE", base);
    if (name.isEmpty()) name = base;
    return {b.finish(name, path)};
}

// Compound file (##BLOCKS=): a LINK block enclosing data blocks. Every ##TITLE= starts a block; a block
// that is still open then (the LINK block) is the parent of the following ones.
std::vector<DataSpectrum> readJcampLinked(const QString& text, const QString& base, const QString& path) {
    auto metaKey = [](const QString& k) { return k.startsWith('$') ? k.mid(1).trimmed().toLower() : k; };
    std::vector<DataSpectrum> out;
    Meta parent;                                              // ##$ labels of the LINK block
    std::optional<JcampBlock> cur;
    QString k, v;
    for (const QString& line : splitLines(text)) {
        if (!jcampLabel(line, k, v)) {
            if (cur) cur->data(line);
            continue;
        }
        if (k == "TITLE") {
            if (cur && (cur->link || !cur->hasData()))         // the enclosing LINK block
                for (const auto& kv : cur->meta)
                    if (kv.first == kv.first.toLower()) setMetaIn(parent, kv.first, kv.second);
            cur.emplace();
            cur->meta = parent;
            cur->file = baseName(path);
        }
        if (!cur) continue;                                   // labels after the end of a block
        if (k == "END") {
            if (!cur->link && cur->hasData()) {
                QString name = metaIn(cur->meta, "TITLE", QString());
                if (name.isEmpty()) name = QString("%1 #%2").arg(base).arg(out.size() + 1);
                out.push_back(cur->finish(name, path));
            }
            cur.reset();
            continue;
        }
        cur->label(k, v, metaKey(k));
    }
    if (cur && !cur->link && cur->hasData()) {                // missing ##END=
        QString name = metaIn(cur->meta, "TITLE", QString());
        if (name.isEmpty()) name = QString("%1 #%2").arg(base).arg(out.size() + 1);
        out.push_back(cur->finish(name, path));
    }
    if (out.empty()) fail(QString("%1: no spectra in the JCAMP-DX blocks").arg(baseName(path)));
    return out;
}

void writeText(const QString& path, const QString& text) {   // atomic: the old file stays if anything fails
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) fail(QString("cannot write %1").arg(path));
    const QByteArray b = text.toUtf8();
    if (f.write(b) != b.size() || !f.commit()) {
        f.cancelWriting();
        fail(QString("cannot write %1 (disk full?)").arg(path));
    }
}

double interp(double v, const Vec& xp, const Vec& fp) {  // numpy.interp (clamped at the ends)
    const size_t n = xp.size();
    if (v <= xp[0]) return fp[0];
    if (v >= xp[n - 1]) return fp[n - 1];
    const size_t j = size_t(std::upper_bound(xp.begin(), xp.end(), v) - xp.begin()) - 1;
    if (v == xp[j]) return fp[j];
    const double slope = (fp[j + 1] - fp[j]) / (xp[j + 1] - xp[j]);
    double r = slope * (v - xp[j]) + fp[j];
    if (std::isnan(r)) {
        r = slope * (v - xp[j + 1]) + fp[j + 1];
        if (std::isnan(r) && fp[j] == fp[j + 1]) r = fp[j];
    }
    return r;
}

}  // namespace

// ----------------------------------------------------------------------------- DataSpectrum
DataSpectrum& DataSpectrum::sorted() {
    std::vector<size_t> o(x.size());
    std::iota(o.begin(), o.end(), 0);
    std::stable_sort(o.begin(), o.end(), [&](size_t a, size_t b) { return x[a] < x[b]; });
    if (y.size() < x.size()) fail(QString("%1: x and y differ in length").arg(name));
    auto perm = [&](const Vec& v) {
        Vec r(o.size());
        for (size_t k = 0; k < o.size(); ++k) r[k] = v[o[k]];
        return r;
    };
    y = perm(y);
    x = perm(x);
    if (signal.size() == o.size()) signal = perm(signal);
    if (background.size() == o.size()) background = perm(background);
    return *this;
}

QString DataSpectrum::metaValue(const QString& key, const QString& fallback) const { return metaIn(meta, key, fallback); }

void DataSpectrum::setMeta(const QString& key, const QString& value) { setMetaIn(meta, key, value); }

// ----------------------------------------------------------------------------- reading
QStringList headingCells(const QString& line) {
    if (hasSeparator(line)) return headingRow(line);
    return {QString(line).remove('"').trimmed()};
}

bool pixelHeading(const QString& heading) {
    static const QRegularExpression re(R"((^|[^a-z])(pix|px([^a-z]|$)))");
    return re.match(heading.trimmed().toLower()).hasMatch();
}

std::vector<DataSpectrum> read(const QString& path) { return read(path, ReadOptions{}); }

std::vector<DataSpectrum> read(const QString& path, const ReadOptions& options) {
    const QString base = QFileInfo(path).completeBaseName();
    const QByteArray raw = readAll(path);
    const QByteArray head = raw.left(4);
    if (head == "WDF1") return readWdf(path, raw, base);
    // SPC by extension, or by content: version byte 0x4B/0x4C/0x4D and a binary header (text has no NUL bytes;
    // "WL,counts" or "#Laser" would otherwise look like one)
    if (path.toLower().endsWith(".spc") ||
        (head.size() > 1 && (uchar(head[1]) == 0x4B || uchar(head[1]) == 0x4C || uchar(head[1]) == 0x4D) &&
         raw.size() >= 256 && raw.left(256).contains('\0') && !looksUtf16(raw)))
        return readSpc(path, base, options.laserNm);
    const QString text = decodeText(raw);
    if (text.trimmed().startsWith("##")) {
        static const QRegularExpression blocks(R"(^##\s*BLOCKS\s*=)",
                                               QRegularExpression::MultilineOption | QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression title(R"(^##\s*TITLE\s*=)",
                                              QRegularExpression::MultilineOption | QRegularExpression::CaseInsensitiveOption);
        // several blocks one after the other without a LINK block: read as the compound file (one spectrum each)
        int titles = 0;
        for (auto it = title.globalMatch(text); it.hasNext() && titles < 2; it.next()) ++titles;
        return blocks.match(text).hasMatch() || titles > 1 ? readJcampLinked(text, base, path) : readJcamp(text, base, path);
    }
    const QStringList lines = splitLines(text);
    bool own = !lines.isEmpty() && lines[0].startsWith("# Cora 5000");
    for (int i = 0; i < std::min<qsizetype>(40, lines.size()) && !own; ++i)
        own = lines[i].startsWith("raman_shift_cm1");
    if (!own)
        for (const QString& line : lines) {                   // a long "# key: value" header (many processing steps)
            if (line.startsWith('#') || line.trimmed().isEmpty()) continue;
            own = line.startsWith("raman_shift_cm1");
            break;
        }
    if (own) return readOwn(lines, base, path);
    static const QRegularExpression vendor(R"(^[A-Za-z_]+:\s*[,\t])");
    for (int i = 0; i < std::min<qsizetype>(5, lines.size()); ++i)
        if (vendor.match(lines[i]).hasMatch()) return readVendor(lines, base, path);
    return readColumns(lines, base, path);
}

// ----------------------------------------------------------------------------- writing
void writeCsv(const QString& path, const DataSpectrum& sp, bool fullPrecision) {
    QString t = "# LibreRaman spectrum: " + sp.name + "\n";
    for (const auto& kv : sp.meta) t += "# " + kv.first + ": " + kv.second + "\n";
    t += "raman_shift_cm1,intensity\n";
    const bool small = smallValues(sp.y);
    for (size_t i = 0; i < std::min(sp.x.size(), sp.y.size()); ++i)
        t += fixed(sp.x[i], 3) + "," + (fullPrecision || small ? QString::number(sp.y[i], 'g', 10) : fixed(sp.y[i], 4)) + "\n";
    writeText(path, t);
}

void writeJcamp(const QString& path, const DataSpectrum& sp) {
    if (sp.x.empty()) fail("no data to write");
    QString t = "##TITLE=" + sp.name + "\n##JCAMP-DX=5.01\n##DATA TYPE=RAMAN SPECTRUM\n##ORIGIN=LibreRaman\n";
    for (const auto& kv : sp.meta) t += "##$" + kv.first.toUpper().replace(' ', '_') + "=" + kv.second + "\n";
    const bool small = smallValues(sp.y);
    t += "##XUNITS=1/CM\n##YUNITS=ARBITRARY UNITS\n##FIRSTX=" + fixed(sp.x.front(), 4) + "\n##LASTX=" +
         fixed(sp.x.back(), 4) + "\n##NPOINTS=" + QString::number(sp.x.size()) +
         "\n##XFACTOR=1\n##YFACTOR=1\n##XYPOINTS=(XY..XY)\n";
    for (size_t i = 0; i < std::min(sp.x.size(), sp.y.size()); ++i) t += fixed(sp.x[i], 4) + ", " + yText(sp.y[i], small) + "\n";
    t += "##END=\n";
    writeText(path, t);
}

void writeTable(const QString& path, const std::vector<DataSpectrum>& spectra, double step) {
    if (spectra.empty()) fail("no spectra to write");
    double lo = -INFINITY, hi = INFINITY;
    for (const DataSpectrum& s : spectra) {
        if (s.x.empty()) fail(QString("%1: no data").arg(s.name));
        lo = std::max(lo, s.x.front());
        hi = std::min(hi, s.x.back());
    }
    const double start = std::ceil(lo);
    const long n = std::max(0L, long(std::ceil((hi - start) / step)));      // numpy.arange(start, hi, step)
    QStringList hdr = {"raman_shift_cm1"};
    for (const DataSpectrum& s : spectra) hdr << csvField(s.name);
    std::vector<bool> small;
    for (const DataSpectrum& s : spectra) small.push_back(smallValues(s.y));
    QString t = hdr.join(',') + "\r\n";                                     // csv.writer line terminator
    for (long i = 0; i < n; ++i) {
        const double g = start + double(i) * step;
        QStringList row = {fixed(g, 1)};
        for (size_t k = 0; k < spectra.size(); ++k) row << yText(interp(g, spectra[k].x, spectra[k].y), small[k]);
        t += row.join(',') + "\r\n";
    }
    writeText(path, t);
}

DataSpectrum fromSpectrum(const Spectrum& sp, const QString& name) {
    DataSpectrum d;
    d.meta = sp.meta;
    setMetaIn(d.meta, "channel", QString("%1 nm").arg(sp.channel));
    setMetaIn(d.meta, "exposure_s", pyRepr(sp.exposure_s));
    setMetaIn(d.meta, "averages", QString::number(sp.averages));
    d.name = name.isEmpty() ? metaIn(sp.meta, "sample", "spectrum") : name;
    d.x = sp.shift;
    d.y = sp.intensity;
    d.source = metaIn(sp.meta, "file", "");
    d.signal = sp.signal;
    d.background = sp.background;
    return d.sorted();
}

// ----------------------------------------------------------------------------- several spectra in one file
namespace {

QString oneLine(QString s) {                        // JCAMP values and SPC log lines: no line breaks
    s.replace(QRegularExpression("[\r\n]+"), " ");
    return s;
}

QString labelKey(const QString& key) {              // meta key -> ##$ label name
    QString k = key.toUpper();
    k.replace(' ', '_');
    k.replace('=', '_');
    return oneLine(k);
}

std::optional<double> elapsedOf(const DataSpectrum& sp) {
    if (const auto v = num(sp.metaValue("series_elapsed_s")); v && std::isfinite(*v)) return v;
    static const QRegularExpression re(R"(^\s*t\s*=\s*([-+0-9.eE]+)\s*s\s*$)");
    const auto m = re.match(sp.metaValue("time"));
    if (m.hasMatch())
        if (const auto v = num(m.captured(1)); v && std::isfinite(*v)) return v;
    return std::nullopt;
}

QDateTime acquiredOf(const DataSpectrum& sp) {
    for (const char* key : {"acquired", "time"}) {
        const QDateTime t = QDateTime::fromString(sp.metaValue(key).trimmed(), Qt::ISODateWithMs);
        if (t.isValid()) return t;
    }
    return {};
}

QString longDate(const QDateTime& t) {              // JCAMP-DX 5.01 ##LONGDATE: YYYY/MM/DD HH:MM:SS +UUUU
    const int off = t.offsetFromUtc() / 60;
    return t.toString("yyyy/MM/dd HH:mm:ss") +
           QString(" %1%2%3").arg(off < 0 ? '-' : '+').arg(std::abs(off) / 60, 2, 10, QChar('0')).arg(std::abs(off) % 60, 2, 10, QChar('0'));
}

QByteArray floats(const Vec& v) {
    QByteArray b(qsizetype(v.size()) * 4, '\0');
    auto* p = reinterpret_cast<uchar*>(b.data());
    for (size_t i = 0; i < v.size(); ++i) {
        const float f = float(v[i]);
        quint32 w;
        std::memcpy(&w, &f, 4);
        qToLittleEndian<quint32>(w, p + 4 * i);
    }
    return b;
}

void putF32(uchar* p, double v) {
    const float f = float(v);
    quint32 w;
    std::memcpy(&w, &f, 4);
    qToLittleEndian<quint32>(w, p);
}

}  // namespace

MultiEncoder::MultiEncoder(Format format, const QString& title, const Meta& fileMeta)
    : m_format(format), m_title(title), m_meta(fileMeta) {}

void MultiEncoder::add(const DataSpectrum& sp) {
    const size_t n = std::min(sp.x.size(), sp.y.size());
    if (n == 0) fail(QString("%1: no data to write").arg(sp.name));
    Item it;
    it.npts = quint32(n);
    it.first = sp.x.front();
    it.last = sp.x[n - 1];
    const auto el = elapsedOf(sp);
    it.hasTime = el.has_value();
    it.z = el.value_or(0.0);
    it.counts = sp.metaValue("processing").isEmpty();
    it.acquired = acquiredOf(sp);
    if (m_format == Format::Jcamp) {
        QString t;
        t.reserve(qsizetype(n) * 24 + 1024);
        t += "##TITLE=" + oneLine(sp.name) + "\n##JCAMP-DX=5.01\n##DATA TYPE=RAMAN SPECTRUM\n##BLOCK_ID=" +
             QString::number(m_items.size() + 1) + "\n##ORIGIN=LibreRaman\n##OWNER=" +
             oneLine(sp.metaValue("operator")) + "\n";
        if (it.acquired.isValid()) t += "##LONGDATE=" + longDate(it.acquired) + "\n";
        for (const auto& kv : sp.meta) t += "##$" + labelKey(kv.first) + "=" + oneLine(kv.second) + "\n";
        t += QString("##XUNITS=1/CM\n##YUNITS=") + (it.counts ? "COUNTS" : "ARBITRARY UNITS") + "\n##FIRSTX=" +
             fixed(it.first, 4) + "\n##LASTX=" + fixed(it.last, 4) + "\n##NPOINTS=" + QString::number(n) +
             "\n##FIRSTY=" + fixed(sp.y.front(), 4) + "\n##XFACTOR=1\n##YFACTOR=1\n##XYPOINTS=(XY..XY)\n";
        const bool small = smallValues(Vec(sp.y.begin(), sp.y.begin() + std::ptrdiff_t(n)));
        for (size_t i = 0; i < n; ++i) {
            t += fixed(sp.x[i], 4);
            t += ", ";
            t += yText(sp.y[i], small);
            t += '\n';
        }
        t += "##END=\n";
        it.data = t.toUtf8();
    } else {
        it.xs = floats(Vec(sp.x.begin(), sp.x.begin() + std::ptrdiff_t(n)));
        it.data = floats(Vec(sp.y.begin(), sp.y.begin() + std::ptrdiff_t(n)));
        if (!m_items.empty() && it.xs != m_items.front().xs) m_commonX = false;
    }
    m_size += it.data.size() + it.xs.size();
    m_items.push_back(std::move(it));
}

QByteArray MultiEncoder::bytes() const {
    if (m_items.empty()) fail("no spectra to write");
    const bool allTime = std::all_of(m_items.begin(), m_items.end(), [](const Item& i) { return i.hasTime; });
    const bool counts = std::all_of(m_items.begin(), m_items.end(), [](const Item& i) { return i.counts; });
    const QDateTime t0 = m_items.front().acquired;
    if (m_format == Format::Jcamp) {
        QString h = "##TITLE=" + oneLine(m_title) + "\n##JCAMP-DX=5.01\n##DATA TYPE=LINK\n##BLOCKS=" +
                    QString::number(m_items.size()) + "\n##ORIGIN=LibreRaman\n##OWNER=" +
                    oneLine(metaIn(m_meta, "operator", QString())) + "\n";
        if (t0.isValid()) h += "##LONGDATE=" + longDate(t0) + "\n";
        for (const auto& kv : m_meta) h += "##$" + labelKey(kv.first) + "=" + oneLine(kv.second) + "\n";
        QByteArray out = h.toUtf8();
        out.reserve(out.size() + m_size + 8);
        for (const Item& i : m_items) out += i.data;
        out += "##END=\n";
        return out;
    }
    // ---- SPC
    const int n = int(m_items.size());
    auto zOf = [&](int k) { return allTime ? m_items[size_t(k)].z : double(k); };
    QByteArray log;
    if (!m_meta.empty()) {
        QString text;
        for (const auto& kv : m_meta) text += oneLine(kv.first).remove('=') + "=" + oneLine(kv.second) + "\r\n";
        const QByteArray tb = text.toUtf8() + QByteArray(1, '\0');
        log = QByteArray(64, '\0');
        auto* lp = reinterpret_cast<uchar*>(log.data());
        const quint32 sizd = quint32(64 + tb.size());
        qToLittleEndian<quint32>(sizd, lp);                           // logsizd: size on disk
        qToLittleEndian<quint32>((sizd + 4095) / 4096 * 4096, lp + 4);   // logsizm: memory block, 4096 multiple
        qToLittleEndian<quint32>(64, lp + 8);                         // logtxto: text offset
        log += tb;                                                    // logbins, logdsks, logspar: 0
    }
    QByteArray out(512, '\0');
    auto* h = reinterpret_cast<uchar*>(out.data());
    h[0] = uchar(kTMULTI | kTXVALS | (m_commonX ? 0 : kTXYXYS) | (allTime ? kTORDRD : 0));   // ftflgs
    h[1] = 0x4B;                                                      // fversn
    h[2] = 11;                                                        // fexper: Raman
    h[3] = 0x80;                                                      // fexp: float32 y
    qToLittleEndian<quint32>(m_commonX ? m_items.front().npts : 0, h + 4);   // fnpts (XYXYS: directory, none)
    double first = m_items.front().first, last = m_items.front().last;
    if (!m_commonX)
        for (const Item& i : m_items) {
            first = std::min({first, i.first, i.last});
            last = std::max({last, i.first, i.last});
        }
    quint64 w;
    std::memcpy(&w, &first, 8);
    qToLittleEndian<quint64>(w, h + 8);                               // ffirst
    std::memcpy(&w, &last, 8);
    qToLittleEndian<quint64>(w, h + 16);                              // flast
    qToLittleEndian<quint32>(quint32(n), h + 24);                     // fnsub
    h[28] = 13;                                                       // fxtype: Raman shift (cm-1)
    h[29] = counts ? 4 : 0;                                           // fytype: counts / arbitrary
    h[30] = allTime ? 4 : 0;                                          // fztype: seconds / arbitrary
    if (t0.isValid()) {                                               // fdate: packed local time
        const QDate d = t0.date();
        const QTime tm = t0.time();
        qToLittleEndian<quint32>(quint32(d.year()) << 20 | quint32(d.month()) << 16 | quint32(d.day()) << 11 |
                                     quint32(tm.hour()) << 6 | quint32(tm.minute()),
                                 h + 32);
    }
    std::memcpy(h + 45, "LibreRmn", 8);                               // fsource (9 bytes, NUL-terminated)
    const QByteArray cmnt = (m_title.isEmpty() ? QString("LibreRaman") : oneLine(m_title) + ", LibreRaman").toLatin1().left(129);
    std::memcpy(h + 88, cmnt.constData(), size_t(cmnt.size()));      // fcmnt (130 bytes)
    putF32(h + 312, n > 1 ? (zOf(n - 1) - zOf(0)) / double(n - 1) : 0.0);   // fzinc
    out.reserve(512 + m_size + 32 * n + log.size());
    if (m_commonX) out += m_items.front().xs;                         // TXVALS: the shared x array
    for (int k = 0; k < n; ++k) {
        const Item& i = m_items[size_t(k)];
        uchar sub[32] = {};
        sub[1] = 0x80;                                                // subexp: float32
        qToLittleEndian<quint16>(quint16(k), sub + 2);                // subindx
        putF32(sub + 4, zOf(k));                                      // subtime
        putF32(sub + 8, zOf(k + 1 < n ? k + 1 : k));                  // subnext
        if (!m_commonX) qToLittleEndian<quint32>(i.npts, sub + 16);   // subnpts (XYXYS)
        out.append(reinterpret_cast<const char*>(sub), 32);
        if (!m_commonX) out += i.xs;
        out += i.data;
    }
    if (!log.isEmpty()) {
        qToLittleEndian<quint32>(quint32(out.size()), reinterpret_cast<uchar*>(out.data()) + 248);   // flogoff
        out += log;
    }
    return out;
}

void MultiEncoder::save(const QString& path) const {
    const QByteArray b = bytes();
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(b) != b.size() || !f.commit()) fail(QString("cannot write %1").arg(path));
}

void writeJcampMulti(const QString& path, const std::vector<DataSpectrum>& spectra, const QString& title,
                     const Meta& fileMeta) {
    MultiEncoder e(MultiEncoder::Format::Jcamp, title, fileMeta);
    for (const DataSpectrum& s : spectra) e.add(s);
    e.save(path);
}

void writeSpcMulti(const QString& path, const std::vector<DataSpectrum>& spectra, const QString& title,
                   const Meta& fileMeta) {
    MultiEncoder e(MultiEncoder::Format::Spc, title, fileMeta);
    for (const DataSpectrum& s : spectra) e.add(s);
    e.save(path);
}

std::pair<int, std::vector<std::pair<QString, QString>>> selftest(const QString& folder) {
    int ok = 0;
    std::vector<std::pair<QString, QString>> bad;
    const QStringList ext = {".csv", ".txt", ".spc", ".wdf", ".jdx", ".dx"};
    for (QDirIterator it(folder, QDir::Files, QDirIterator::Subdirectories); it.hasNext();) {
        const QString p = it.next();
        if (std::none_of(ext.begin(), ext.end(), [&](const QString& e) { return p.toLower().endsWith(e); })) continue;
        try {
            const auto s = read(p);
            if (s.empty() || s[0].x.size() <= 10) {
                bad.emplace_back(p, QString());
                continue;
            }
            ++ok;
        } catch (const std::exception& e) {
            bad.emplace_back(p, QString::fromStdString(e.what()).left(80));
        }
    }
    return {ok, bad};
}

}  // namespace lr::fileio
