#include "response.h"
#include "fileio.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QTextStream>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>

#include "calibrate.h"
#include "errors.h"
#include "processing.h"

namespace lr::response {

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

double medianOf(Vec v) {
    if (v.empty()) return kNaN;
    const size_t m = v.size() / 2;
    std::nth_element(v.begin(), v.begin() + long(m), v.end());
    const double hi = v[m];
    if (v.size() % 2) return hi;
    return (*std::max_element(v.begin(), v.begin() + long(m)) + hi) / 2.0;
}

double interp(const Vec& xs, const Vec& ys, double x) {        // xs ascending, clamps at the ends
    if (xs.empty()) return kNaN;
    if (x <= xs.front()) return ys.front();
    if (x >= xs.back()) return ys.back();
    const auto it = std::upper_bound(xs.begin(), xs.end(), x);
    const size_t i = size_t(it - xs.begin());
    const double t = (x - xs[i - 1]) / (xs[i] - xs[i - 1]);
    return ys[i - 1] + t * (ys[i] - ys[i - 1]);
}

QJsonArray toArray(const Vec& v) {
    QJsonArray a;
    for (double d : v) a.append(d);
    return a;
}

Vec toVec(const QJsonValue& v) {
    Vec out;
    for (const QJsonValue& d : v.toArray()) out.push_back(d.toDouble());
    return out;
}

QString stem(const QString& serial, int channel) {
    return QDir(calib::configDir()).filePath(QStringLiteral("response_%1_%2").arg(serial).arg(channel));
}

}  // namespace

// ============================================================================================ reference
const std::vector<double>& Reference::srm2242() {
    // NIST SRM 2242 certificate (revised 22 October 2013), Table 1: relative spectral intensity for 532 nm excitation,
    // certified 150-4000 cm-1; here x = shift / 1000 cm-1
    // (A0..A5 = 3.7014e-2, 1.22531e-4, -4.21311e-8, 2.19705e-10, -9.04836e-14, 9.76795e-18 with x in cm-1).
    // Not the vendor's NIST_Coeff_00..05 (9.71937e-2, 2.28325e-4, ...): those are SRM 2241's, the 785 nm glass.
    static const std::vector<double> c = {0.037014, 0.122531, -0.0421311, 0.219705, -0.0904836, 0.00976795};
    return c;
}

double Reference::srm2242a(double shift) {
    // NIST SRM 2242a certificate (issue date 20 June 2025, https://tsapps.nist.gov/srmext/certificates/2242A.pdf),
    // Equation 1 and Table 1 (mean values): linearly shifted
    // log-normal model, certified 150-4000 cm-1 for 532 nm excitation,
    //   I = H exp(-ln2/(ln rho)^2 * [ln((shift - x0)(rho^2 - 1)/(w rho) + 1)]^2) + m shift + b
    // (the formula of NIST's "SRM 2242a certified log normal calculations" spreadsheet).
    constexpr double H = 9.9747e-01, w = 3.1006e+03, rho = 1.1573, x0 = 2.9721e+03, m = -3.7168e-06, b = 1.2864e-02;
    const double a = (shift - x0) * (rho * rho - 1.0) / (w * rho) + 1.0;
    if (!(a > 0)) return m * shift + b;              // far below the certified range only (shift < -7600 cm-1)
    const double l = std::log(a), lr = std::log(rho);
    return H * std::exp(-std::log(2.0) / (lr * lr) * l * l) + m * shift + b;
}

QString Reference::label() const {
    switch (kind) {
    case Kind::Srm2242: return QStringLiteral("NIST SRM 2242");
    case Kind::Srm2242a: return QStringLiteral("NIST SRM 2242a");
    case Kind::Blackbody: return QStringLiteral("blackbody %1 K").arg(temperatureK, 0, 'f', 0);
    case Kind::Table: return QStringLiteral("table %1").arg(tableName);
    }
    return {};
}

Vec Reference::curve(const Vec& shift, double laserNm) const {
    Vec out(shift.size(), kNaN);
    switch (kind) {
    case Kind::Srm2242: {
        const std::vector<double>& c = coeff.empty() ? srm2242() : coeff;
        for (size_t i = 0; i < shift.size(); ++i) {
            if (shift[i] < range[0] || shift[i] > range[1]) continue;
            const double x = shift[i] / 1000.0;
            double s = 0.0;
            for (size_t k = c.size(); k-- > 0;) s = s * x + c[k];
            out[i] = s;
        }
        break;
    }
    case Kind::Srm2242a:
        for (size_t i = 0; i < shift.size(); ++i)
            if (shift[i] >= range[0] && shift[i] <= range[1]) out[i] = srm2242a(shift[i]);
        break;
    case Kind::Blackbody: {
        constexpr double c2 = 1.438777;                       // second radiation constant, cm K
        for (size_t i = 0; i < shift.size(); ++i) {
            const double v = 1e7 / laserNm - shift[i];         // absolute wavenumber of the scattered light
            if (v <= 0 || temperatureK <= 0) continue;
            out[i] = v * v / std::expm1(c2 * v / temperatureK);
        }
        break;
    }
    case Kind::Table:
        if (tableShift.size() < 2) break;
        if (tableNm && !(laserNm > 0)) break;              // a table in nm needs the laser line (compute() refuses)
        for (size_t i = 0; i < shift.size(); ++i) {
            double x = shift[i];
            if (tableNm) {                                 // the wavelength of the scattered light at this shift
                const double v = 1e7 / laserNm - shift[i];
                if (!(v > 0)) continue;
                x = 1e7 / v;
            }
            if (x >= tableShift.front() && x <= tableShift.back()) out[i] = interp(tableShift, tableValue, x);
        }
        break;
    }
    return out;
}

namespace {
// One row of a table: ';' or tab separated cells (decimal commas allowed in them), else blanks (decimal commas
// when every comma is one), else ',' (and blanks).
QStringList tableCells(const QString& line) {
    static const QRegularExpression decimalComma(QStringLiteral(R"(^[+-]?\d+,\d+(?:[eE][+-]?\d+)?$)"));
    static const QRegularExpression blanks(QStringLiteral("[\\t ]+")), any(QStringLiteral("[,;\\t ]+"));
    auto fixed = [&](QStringList c) {
        for (QString& v : c) {
            v = v.trimmed();
            if (decimalComma.match(v).hasMatch()) v.replace(QLatin1Char(','), QLatin1Char('.'));
        }
        c.removeAll(QString());
        return c;
    };
    if (line.contains(QLatin1Char('"'))) return fixed(fileio::headingCells(line));   // CSV quoting: "540,5","0,85"
    if (line.contains(QLatin1Char(';'))) return fixed(line.split(QLatin1Char(';')));
    if (line.contains(QLatin1Char('\t'))) return fixed(line.split(QLatin1Char('\t')));
    const QStringList w = line.split(blanks, Qt::SkipEmptyParts);
    if (w.size() >= 2 && std::all_of(w.begin(), w.end(), [&](const QString& c) {
            return !c.contains(QLatin1Char(',')) || decimalComma.match(c).hasMatch();
        }))
        return fixed(w);
    return line.split(any, Qt::SkipEmptyParts);
}
}  // namespace

Reference readTable(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) throw Error(("cannot read " + path).toStdString());
    std::vector<std::pair<double, double>> rows;
    QTextStream in(&f);
    // the first cell of the last heading line before the data, read with CSV quoting; a "# Wavelength (nm)" comment
    // line is a heading too, a "key: value" line ("# Laser: 532 nm") is not
    QString header;
    bool plainHeader = false;   // a heading line that is not a comment: a later "# ..." comment does not replace it
    static const QRegularExpression axisWord(QStringLiteral(R"(nm|µm|μm|um\b|micron|wave|shift|cm|pixel|px)"));
    while (!in.atEnd()) {
        const QString line = in.readLine().trimmed();
        if (line.isEmpty()) continue;
        const bool comment = line.startsWith(QLatin1Char('#'));
        bool ok1 = false;
        if (!comment) {
            const QStringList t = tableCells(line);
            bool ok2 = false;
            const double a = t.value(0).toDouble(&ok1), b = t.value(1).toDouble(&ok2);
            if (t.size() >= 2 && ok1 && ok2 && std::isfinite(a) && std::isfinite(b)) {
                rows.emplace_back(a, b);
                continue;
            }
        }
        if (rows.empty() && !ok1) {
            const QString first = fileio::headingCells(comment ? line.mid(1) : line).value(0).toLower();
            // a comment is a heading only when it names an axis ("# Wavelength (nm)"), never over a plain heading line
            if (!first.isEmpty() && !first.contains(QLatin1Char(':')) && !first.contains(QLatin1Char('=')) &&
                (!comment || (!plainHeader && first.contains(axisWord)))) {
                header = first;
                plainHeader = plainHeader || !comment;
            }
        }
    }
    if (fileio::pixelHeading(header))
        throw Error(("the x axis of " + QFileInfo(path).fileName() + " is pixel numbers, not a Raman shift").toStdString());
    static const QRegularExpression nmRe(QStringLiteral(R"((^|[^a-z])(nm|wavelength)([^a-z]|$))")),
        umRe(QStringLiteral(R"((^|[^a-z])(um|µm|μm|micron|micromet))"));
    const bool um = umRe.match(header).hasMatch();
    const bool nm = (um || nmRe.match(header).hasMatch()) && !header.contains(QLatin1String("cm")) &&
                    !header.contains(QLatin1String("shift"));
    if (um && nm)   // a shift heading that mentions µm elsewhere ("cm-1, 10 um spot") stays a shift
        for (auto& r : rows) r.first *= 1000.0;
    if (rows.size() < 2) throw Error(("no (shift, intensity) rows in " + path).toStdString());
    std::sort(rows.begin(), rows.end());
    Reference r;
    r.kind = Reference::Kind::Table;
    r.tableName = QFileInfo(path).fileName();
    r.tableNm = nm;
    for (const auto& [a, b] : rows) {
        if (!r.tableShift.empty() && a == r.tableShift.back()) continue;
        r.tableShift.push_back(a);
        r.tableValue.push_back(b);
    }
    if (r.tableShift.size() < 2) throw Error(("no (shift, intensity) rows in " + path).toStdString());
    if (nm && !(r.tableShift.front() > 0))
        throw Error(("the wavelengths in " + QFileInfo(path).fileName() + " must be above 0 nm").toStdString());
    return r;
}

// ============================================================================================ response
Vec Response::factorAt(const Vec& x) const {
    Vec out(x.size(), 1.0);
    if (shift.size() < 2) return out;
    for (size_t i = 0; i < x.size(); ++i) out[i] = interp(shift, factor, std::clamp(x[i], range[0], range[1]));
    return out;
}

Vec Response::apply(const Vec& x, const Vec& y) const {
    const Vec f = factorAt(x);
    Vec out(y.size());
    for (size_t i = 0; i < y.size(); ++i) out[i] = y[i] * (i < f.size() ? f[i] : 1.0);
    return out;
}

QString Response::summary() const {
    return QStringLiteral("%1, %2, %3-%4 cm-1").arg(reference, date).arg(range[0], 0, 'f', 0).arg(range[1], 0, 'f', 0);
}

Response compute(const Vec& shift, const Vec& measured, const Reference& ref, double laserNm, double rawMax) {
    const size_t n = shift.size();
    if (n < 64 || measured.size() != n) throw Error("the reference spectrum is too short");
    if (ref.kind == Reference::Kind::Table && ref.tableNm && !(laserNm > 0))
        throw Error("the table is in nm: the laser wavelength is needed to convert it to Raman shift");
    for (size_t i = 1; i < n; ++i)
        if (!(shift[i] > shift[i - 1])) throw Error("the reference spectrum must have ascending shifts");
    if (std::isfinite(rawMax) && rawMax >= kSaturated)
        throw Error("the reference spectrum is saturated: shorten the exposure");

    // smooth the (broad) reference: remove spikes, then a wide Savitzky-Golay filter
    Vec sm = processing::despike(measured);
    const int window = std::min<int>(int(n) - (int(n) % 2 == 0 ? 1 : 0), 41);
    if (window >= 5) sm = sig::savgolFilter(sm, window, 2);
    const Vec truth = ref.curve(shift, laserNm);

    double smMax = 0.0;
    for (size_t i = 0; i < n; ++i)
        if (shift[i] >= kMinShift) smMax = std::max(smMax, sm[i]);
    if (smMax <= 0) throw Error("the reference spectrum has no signal above 150 cm-1");

    // valid points: inside the reference's range, above the filter edge, reference well above zero;
    // the longest contiguous run of them is the valid range
    std::vector<bool> ok(n);
    for (size_t i = 0; i < n; ++i)
        ok[i] = shift[i] >= kMinShift && std::isfinite(truth[i]) && truth[i] > 0 && sm[i] > kMinLevel * smMax;
    size_t best = 0, bestLen = 0;
    for (size_t i = 0; i < n;) {
        if (!ok[i]) { ++i; continue; }
        size_t j = i;
        while (j < n && ok[j]) ++j;
        if (j - i > bestLen) { best = i; bestLen = j - i; }
        i = j;
    }
    // the smoothing window reaches across the ends of the run: drop half a window on each side
    const size_t trim = size_t(std::max(window, 1) / 2);
    if (bestLen < 32 + 2 * trim) throw Error("the reference and the detector overlap too little");
    const size_t lo = best + trim, hi = best + bestLen - 1 - trim;

    Vec resid, level;
    for (size_t i = lo; i <= hi; ++i) {
        resid.push_back(measured[i] - sm[i]);
        level.push_back(sm[i]);
    }
    const double mr = medianOf(resid);
    for (double& r : resid) r = std::abs(r - mr);
    const double noise = std::max(1.4826 * medianOf(resid), 1e-9);
    Response r;
    r.snr = medianOf(level) / noise;
    if (r.snr < kMinSnr)
        throw Error(QStringLiteral("the reference is too weak (S/N %1, needs %2): measure longer")
                        .arg(r.snr, 0, 'f', 0).arg(kMinSnr, 0, 'f', 0).toStdString());

    Vec f(n, kNaN), inRange;
    for (size_t i = lo; i <= hi; ++i) {
        f[i] = truth[i] / sm[i];
        inRange.push_back(f[i]);
    }
    const double norm = medianOf(inRange);
    for (size_t i = lo; i <= hi; ++i) f[i] /= norm;
    for (size_t i = 0; i < lo; ++i) f[i] = f[lo];
    for (size_t i = hi + 1; i < n; ++i) f[i] = f[hi];
    const auto [mn, mx] = std::minmax_element(f.begin() + long(lo), f.begin() + long(hi) + 1);
    r.dynamic = *mn > 0 ? *mx / *mn : kNaN;
    if (!(r.dynamic <= kMaxDynamic))
        r.warnings << QStringLiteral("the correction varies %1-fold over the range: check the reference and the "
                                     "exposure").arg(r.dynamic, 0, 'f', 0);
    r.reference = ref.label();
    r.laserNm = laserNm;
    r.range[0] = shift[lo];
    r.range[1] = shift[hi];
    if (r.range[1] - r.range[0] < 1500)
        r.warnings << QStringLiteral("the correction covers only %1-%2 cm-1").arg(r.range[0], 0, 'f', 0).arg(r.range[1], 0, 'f', 0);
    r.shift = shift;
    r.factor = f;
    r.date = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm"));
    return r;
}

// ============================================================================================ storage
QString activePath(const QString& serial, int channel) { return stem(serial, channel) + QStringLiteral(".json"); }

QString historyPath(const QString& serial, int channel) {
    const QString base = stem(serial, channel) + QLatin1Char('_') +
                         QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
    QString p = base + QStringLiteral(".json");
    for (int k = 2; QFile::exists(p); ++k) p = base + QStringLiteral("_%1.json").arg(k);
    return p;
}

void save(const Response& r, const QString& path) {
    QJsonObject o;
    o["kind"] = QStringLiteral("intensity response");
    o["serial"] = r.serial;
    o["channel"] = r.channel;
    o["date"] = r.date;
    o["reference"] = r.reference;
    o["laser_nm"] = r.laserNm;
    o["range"] = QJsonArray{r.range[0], r.range[1]};
    o["exposure_s"] = r.exposure_s;
    o["averages"] = r.averages;
    o["source"] = r.sourceFile;
    o["snr"] = r.snr;
    o["dynamic"] = r.dynamic;
    o["warnings"] = QJsonArray::fromStringList(r.warnings);
    o["shift"] = toArray(r.shift);
    o["factor"] = toArray(r.factor);
    if (r.reference == QStringLiteral("NIST SRM 2242")) o["srm2242_curve"] = QStringLiteral("certificate 2013");
    if (r.reference == QStringLiteral("NIST SRM 2242a")) o["srm2242_curve"] = QStringLiteral("SRM 2242a certificate 2025");
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) throw Error(("cannot write " + path).toStdString());
    f.write(QJsonDocument(o).toJson(QJsonDocument::Indented));
}

std::optional<Response> loadFile(const QString& path) {
    QFile f(path);
    if (!f.exists()) return std::nullopt;
    if (!f.open(QIODevice::ReadOnly)) throw Error(("cannot read " + path).toStdString());
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject())
        throw Error(("invalid response file " + path + ": " + err.errorString()).toStdString());
    const QJsonObject o = doc.object();
    Response r;
    r.serial = o["serial"].toString();
    r.channel = o["channel"].toInt(532);
    r.date = o["date"].toString();
    r.reference = o["reference"].toString();
    r.laserNm = o["laser_nm"].toDouble(532.1);
    const QJsonArray rg = o["range"].toArray();
    r.range[0] = rg.at(0).toDouble();
    r.range[1] = rg.at(1).toDouble();
    r.exposure_s = o["exposure_s"].toDouble();
    r.averages = o["averages"].toInt();
    r.sourceFile = o["source"].toString();
    r.snr = o["snr"].toDouble();
    r.dynamic = o["dynamic"].toDouble();
    for (const QJsonValue& w : o["warnings"].toArray()) r.warnings << w.toString();
    r.shift = toVec(o["shift"]);
    r.factor = toVec(o["factor"]);
    if (r.shift.size() < 2 || r.shift.size() != r.factor.size() || !(r.range[1] > r.range[0]))
        throw Error(("invalid response file " + path + ": no correction curve").toStdString());
    // Saved before 0.7.14 with "NIST SRM 2242": made with SRM 2241's polynomial (the 785 nm glass). The factor is
    // reference / measured, normalised to its median, so multiplying by SRM 2242 / SRM 2241 and normalising again gives
    // exactly the factor the certified curve would have given.
    if (r.reference == QStringLiteral("NIST SRM 2242") && !o.contains("srm2242_curve")) {
        static const std::vector<double> srm2241 = {0.0971937, 0.228325, -0.0586762, 0.216023, -0.0977171, 0.0115596};
        auto poly = [](const std::vector<double>& c, double shift) {
            const double x = shift / 1000.0;
            double s = 0.0;
            for (size_t k = c.size(); k-- > 0;) s = s * x + c[k];
            return s;
        };
        Vec in;
        size_t lo = r.shift.size(), hi = 0;
        for (size_t i = 0; i < r.shift.size(); ++i) {
            if (r.shift[i] < r.range[0] || r.shift[i] > r.range[1]) continue;
            const double old = poly(srm2241, r.shift[i]);
            if (!(old > 0)) continue;
            r.factor[i] *= poly(Reference::srm2242(), r.shift[i]) / old;
            in.push_back(r.factor[i]);
            lo = std::min(lo, i), hi = std::max(hi, i);
        }
        if (!in.empty()) {
            const double norm = medianOf(in);
            for (size_t i = lo; i <= hi; ++i) r.factor[i] /= norm;
            for (size_t i = 0; i < lo; ++i) r.factor[i] = r.factor[lo];
            for (size_t i = hi + 1; i < r.factor.size(); ++i) r.factor[i] = r.factor[hi];
            const auto [mn, mx] = std::minmax_element(r.factor.begin() + long(lo), r.factor.begin() + long(hi) + 1);
            r.dynamic = *mn > 0 ? *mx / *mn : kNaN;
            r.warnings << QStringLiteral("converted to the certified SRM 2242 curve (it was made with the 785 nm glass's)");
        }
    }
    return r;
}

std::optional<Response> load(const QString& serial, int channel) { return loadFile(activePath(serial, channel)); }

namespace {
std::atomic<int> g_revision{0};
}

int revision() { return g_revision.load(); }

QString accept(const Response& r) {
    const QString hist = historyPath(r.serial, r.channel);
    save(r, hist);
    save(r, activePath(r.serial, r.channel));
    ++g_revision;
    return hist;
}

bool remove(const QString& serial, int channel) {
    const QString p = activePath(serial, channel);
    const bool removed = QFile::exists(p) && QFile::remove(p);
    if (removed) ++g_revision;
    return removed;
}

Vec corrected(const Vec& x, const Vec& y, const QString& serial, int channel, bool* applied) {
    const auto r = active(serial, channel);
    if (applied) *applied = r != nullptr;
    return r ? r->apply(x, y) : y;
}

int channelOf(const QString& meta) {
    static const QRegularExpression num(QStringLiteral("^\\s*(\\d+)"));
    const auto m = num.match(meta);
    return m.hasMatch() ? m.captured(1).toInt() : 0;
}

std::shared_ptr<const Response> active(const QString& serial, int channel) {
    struct Entry {
        QDateTime mtime;
        qint64 size = -1;
        std::shared_ptr<const Response> r;
    };
    static QMutex mutex;
    static std::map<QString, Entry> cache;
    if (serial.isEmpty()) return nullptr;
    const QString p = activePath(serial, channel);
    const QFileInfo fi(p);
    QMutexLocker lock(&mutex);
    Entry& e = cache[p];
    if (!fi.exists()) {
        e = Entry{};
        return nullptr;
    }
    if (e.r && e.mtime == fi.lastModified() && e.size == fi.size()) return e.r;
    e.mtime = fi.lastModified();
    e.size = fi.size();
    try {
        auto r = loadFile(p);
        e.r = r ? std::make_shared<const Response>(std::move(*r)) : nullptr;
    } catch (const std::exception&) {
        e.r = nullptr;
    }
    return e.r;
}

}  // namespace lr::response
