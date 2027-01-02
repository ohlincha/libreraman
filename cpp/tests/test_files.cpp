// Reading faults found in the file check of 2 January 2027 (synthetic files only): encodings, decimal commas, empty
// cells, wavelength axes, JCAMP-DX compressed forms, own files read back as written.
#include <QStringEncoder>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest>
#include <cmath>
#include <cstring>

#include "core/errors.h"
#include "core/fileio.h"

using namespace lr;

namespace {

QByteArray utf16(const QString& s, bool bigEndian, bool bom) {
    QStringEncoder e(bigEndian ? QStringEncoder::Utf16BE : QStringEncoder::Utf16LE,
                     bom ? QStringEncoder::Flag::WriteBom : QStringEncoder::Flag::Default);
    return e.encode(s);
}

// A small Raman spectrum: 5 points, ascending
const char* kColumns = "150.5,10.25\n200.5,20.5\n250.5,30.75\n300.5,40\n350.5,50.5\n";
const Vec kX = {150.5, 200.5, 250.5, 300.5, 350.5};
const Vec kY = {10.25, 20.5, 30.75, 40, 50.5};

// Galactic SPC, one evenly spaced spectrum, float y; fxtype and comment given
QByteArray spc(int fxtype, const QByteArray& comment, double first, double last, const Vec& y) {
    QByteArray b(512, '\0');
    auto* h = reinterpret_cast<uchar*>(b.data());
    h[1] = 0x4B;
    h[3] = 0x80;
    qToLittleEndian<quint32>(quint32(y.size()), h + 4);
    quint64 w;
    std::memcpy(&w, &first, 8);
    qToLittleEndian<quint64>(w, h + 8);
    std::memcpy(&w, &last, 8);
    qToLittleEndian<quint64>(w, h + 16);
    qToLittleEndian<quint32>(1, h + 24);
    h[28] = uchar(fxtype);
    std::memcpy(h + 88, comment.constData(), size_t(comment.size()));
    QByteArray sub(32, '\0');
    sub[1] = char(0x80);
    b += sub;
    for (double v : y) {
        const float f = float(v);
        quint32 u;
        std::memcpy(&u, &f, 4);
        QByteArray le(4, '\0');
        qToLittleEndian<quint32>(u, reinterpret_cast<uchar*>(le.data()));
        b += le;
    }
    return b;
}

}  // namespace

class TestFiles : public QObject {
    Q_OBJECT
    QTemporaryDir dir;

    QString put(const QString& name, const QByteArray& bytes) {
        const QString p = dir.filePath(name);
        QFile f(p);
        if (!f.open(QIODevice::WriteOnly)) return {};
        f.write(bytes);
        return p;
    }
    static void same(const fileio::DataSpectrum& d, const Vec& x, const Vec& y, double tol = 0) {
        QCOMPARE(d.x.size(), x.size());
        QCOMPARE(d.y.size(), y.size());
        for (size_t i = 0; i < x.size(); ++i) {
            QVERIFY2(std::abs(d.x[i] - x[i]) <= tol, qPrintable(QString("x[%1] %2 vs %3").arg(i).arg(d.x[i]).arg(x[i])));
            QVERIFY2(std::abs(d.y[i] - y[i]) <= tol, qPrintable(QString("y[%1] %2 vs %3").arg(i).arg(d.y[i]).arg(y[i])));
        }
    }
    bool refused(const QString& path, const QString& part) {
        try {
            fileio::read(path);
        } catch (const Error& e) {
            if (QString::fromUtf8(e.what()).contains(part)) return true;
            qWarning() << "other message:" << e.what();
            return false;
        }
        qWarning() << "not refused:" << path;
        return false;
    }

private slots:
    // UTF-8 BOM, UTF-16 LE/BE with and without BOM, Latin-1 (old: JCAMP-DX with a BOM read as two columns of
    // XYDATA, x 100 y 10; a table with a BOM read as plain columns; UTF-16 refused as "no numeric columns")
    void encodings() {
        const QString jdx = "##TITLE=toluene\n##JCAMP-DX=4.24\n##XUNITS=1/CM\n##FIRSTX=100\n##LASTX=400\n##NPOINTS=4\n"
                            "##YFACTOR=1\n##XYDATA=(X++(Y..Y))\n100 5 6 7 8\n##END=\n";
        const auto a = fileio::read(put("bom.jdx", "\xEF\xBB\xBF" + jdx.toUtf8()));
        same(a[0], {100, 200, 300, 400}, {5, 6, 7, 8});
        const QString own = "# LibreRaman spectrum: µ-sample\n# sample: µ-sample\nraman_shift_cm1,intensity\n" + QString(kColumns);
        for (bool be : {false, true})
            for (bool bom : {false, true}) {
                const auto d = fileio::read(put(QString("u16_%1_%2.csv").arg(be).arg(bom), utf16(own, be, bom)));
                QCOMPARE(d[0].name, QString("µ-sample"));
                same(d[0], kX, kY);
                const auto j = fileio::read(put(QString("u16_%1_%2.jdx").arg(be).arg(bom), utf16(jdx, be, bom)));
                same(j[0], {100, 200, 300, 400}, {5, 6, 7, 8});
            }
        const auto l = fileio::read(put("latin1.csv", QString(own).toLatin1()));
        QCOMPARE(l[0].name, QString("µ-sample"));
        // the table export with a BOM (spreadsheet): both spectra, not one "columns" spectrum
        const auto t = fileio::read(put("bomtable.csv", "\xEF\xBB\xBFraman_shift_cm1,a,b\r\n150.5,1,2\r\n200.5,3,4\r\n"));
        QCOMPARE(int(t.size()), 2);
        QCOMPARE(t[1].name, QString("b"));
        same(t[1], {150.5, 200.5}, {2, 4});
    }

    // decimal commas with semicolons, tabs or blanks between the columns (old: "150,5;10,25" read as x 150, y 5)
    void decimalCommas() {
        for (const char* sep : {";", "\t", " "}) {
            QByteArray b = "Raman shift (cm-1)" + QByteArray(sep) + "Intensity\n";
            for (size_t i = 0; i < kX.size(); ++i)
                b += QByteArray::number(kX[i]).replace('.', ',') + sep + QByteArray::number(kY[i]).replace('.', ',') + "\n";
            same(fileio::read(put("comma.csv", b))[0], kX, kY);
        }
        // vendor text export, tab-separated, decimal commas (old: 150 and 5)
        QByteArray v = "Device:\tCora5001\nRaman Shift\tCounts\n";
        for (size_t i = 0; i < kX.size(); ++i)
            v += QByteArray::number(kX[i]).replace('.', ',') + "\t" + QByteArray::number(kY[i]).replace('.', ',') + "\n";
        const auto dv = fileio::read(put("vendor.txt", v));
        same(dv[0], kX, kY);
        QCOMPARE(dv[0].metaValue("Device"), QString("Cora5001"));
        // own file saved again by a spreadsheet: semicolons and decimal commas (old: refused, "no intensity column")
        QByteArray o = "# Cora 5000 spectrum, 2026-11-20T18:21:07+01:00\n# sample: cyclohexane\n"
                       "raman_shift_cm1;intensity;signal;background\n";
        for (size_t i = 0; i < kX.size(); ++i)
            o += QByteArray::number(kX[i]).replace('.', ',') + ";" + QByteArray::number(kY[i]).replace('.', ',') + ";300,5;290\n";
        const auto dox = fileio::read(put("own_semicolon.csv", o));
        same(dox[0], kX, kY);
        QCOMPARE(dox[0].signal, Vec(5, 300.5));
        // integers separated by commas stay two columns
        same(fileio::read(put("int.csv", "100,5\n101,7\n"))[0], {100, 101}, {5, 7});
    }

    // empty cells (old: a series spectrum shorter than the others got 0 in the empty cells; "x;;y2" read y2 as y;
    // a vendor file stopped at the first shift without intensity)
    void emptyCells() {
        const auto s = fileio::read(put("series.csv", "# Cora 5000 time series, started 2026-11-20T10:00:00+01:00\n"
                                                      "raman_shift_cm1,t=0.0s,t=10.0s\n100,1,2\n200,3,4\n300,5,\n"));
        QCOMPARE(int(s.size()), 2);
        same(s[0], {100, 200, 300}, {1, 3, 5});
        same(s[1], {100, 200}, {2, 4});
        same(fileio::read(put("cells.csv", "100;1;9\n200;;9\n300;3;9\n"))[0], {100, 300}, {1, 3});
        same(fileio::read(put("cells2.csv", "100,1,9\n200,,9\n300,3,9\n"))[0], {100, 300}, {1, 3});
        const auto v = fileio::read(put("vendor.csv", "Sample_Name:,toluene\nSpectrum_Raman_Shift(cm-1),Intensity\n"
                                                      "100,1\n200,\n300,3\n400,4\n"));
        same(v[0], {100, 300, 400}, {1, 3, 4});
    }

    // absolute wavelengths (old: nm read as cm-1 in columns, JCAMP-DX and SPC, silently)
    void wavelengthAxis() {
        const double laser = 532.0;
        auto shift = [&](double nm) { return 1e7 / laser - 1e7 / nm; };
        const QByteArray body = "Wavelength (nm),Intensity\n540,1\n550,2\n560,3\n";
        const auto c = fileio::read(put("nm.csv", "# Laser wavelength: 532 nm\n" + body));
        same(c[0], {shift(540), shift(550), shift(560)}, {1, 2, 3}, 1e-9);
        QCOMPARE(c[0].metaValue("laser_nm"), QString("532"));
        QVERIFY(refused(put("nm2.csv", body), "laser wavelength"));
        QVERIFY(refused(put("nm3.csv", "# laser_power_mw: 250\n" + body), "laser wavelength"));   // a power is no laser line
        QVERIFY(refused(put("px.csv", "Pixel,Counts\n1,5\n2,6\n"), "pixel"));
        const QByteArray jdx = "##TITLE=toluene\n##JCAMP-DX=5.01\n##XUNITS=NANOMETERS\n##YUNITS=COUNTS\n"
                               "##XYPOINTS=(XY..XY)\n540, 1\n550, 2\n560, 3\n##END=\n";
        QVERIFY(refused(put("nm.jdx", jdx), "laser wavelength"));
        const auto j = fileio::read(put("nm_laser.jdx", QByteArray(jdx).replace("##XUNITS", "##$LASER WAVELENGTH=532\n##XUNITS")));
        same(j[0], {shift(540), shift(550), shift(560)}, {1, 2, 3}, 1e-9);
        QVERIFY(refused(put("nm.spc", spc(3, "toluene", 540, 560, {1, 2, 3})), "laser wavelength"));
        const auto sp = fileio::read(put("nm_laser.spc", spc(3, "sample=toluene, laser=532 nm", 540, 560, {1, 2, 3})));
        same(sp[0], {shift(540), shift(550), shift(560)}, {1, 2, 3}, 1e-9);
        // Raman shift files as before
        same(fileio::read(put("cm.spc", spc(13, "toluene", 100, 300, {1, 2, 3})))[0], {100, 200, 300}, {1, 2, 3});
    }

    // JCAMP-DX compressed data and "?" (old: SQZ/DIF/DUP letters skipped, digits read as values; "?" skipped, so the
    // following points moved to the wrong x)
    void jcampCompressed() {
        const Vec y = {2000, 2001, 2002, 2003, 2003, 2003, 2002, 2001};
        const Vec x = {100, 101, 102, 103, 104, 105, 106, 107};
        const QByteArray head = "##TITLE=t\n##JCAMP-DX=5.01\n##XUNITS=1/CM\n##FIRSTX=100\n##LASTX=107\n##NPOINTS=8\n"
                                "##YFACTOR=1\n##XYDATA=(X++(Y..Y))\n";
        for (const char* data : {"100 2000 2001 2002 2003 2003 2003 2002 2001",   // AFFN
                                 "100B000B001B002B003B003B003B002B001",           // SQZ
                                 "100B000JJJ%%jj",                                // DIF
                                 "100B000JTJ%TjT",                                // DIF + DUP
                                 "100B000JTJ\n103B003%TjT"}) {                    // two lines, Y check
            const auto d = fileio::read(put("asdf.jdx", head + data + "\n##END=\n"));
            same(d[0], x, y);
        }
        // a missing value: that point is left out, the others keep their x
        const auto m = fileio::read(put("q.jdx", "##TITLE=t\n##XUNITS=1/CM\n##FIRSTX=100\n##LASTX=102\n##NPOINTS=3\n"
                                                 "##XYDATA=(X++(Y..Y))\n100 5 ? 7\n##END=\n"));
        same(m[0], {100, 102}, {5, 7});
        // NPOINTS and the data disagree: refused, not read onto a wrong axis
        QVERIFY(refused(put("n.jdx", "##TITLE=t\n##FIRSTX=100\n##LASTX=103\n##NPOINTS=4\n##XYDATA=(X++(Y..Y))\n100 5 6 7\n"
                                     "##END=\n"),
                        "NPOINTS"));
        // two blocks one after the other (no LINK block): two spectra (old: merged into one)
        const auto two = fileio::read(put("two.jdx", "##TITLE=a\n##XUNITS=1/CM\n##XYPOINTS=(XY..XY)\n100, 1\n200, 2\n##END=\n"
                                                     "##TITLE=b\n##XUNITS=1/CM\n##XYPOINTS=(XY..XY)\n100, 3\n200, 4\n##END=\n"));
        QCOMPARE(int(two.size()), 2);
        QCOMPARE(two[1].name, QString("b"));
        same(two[1], {100, 200}, {3, 4});
    }

    // own files read back as written
    void codexCases() {   // review 01-02
        auto put = [&](const char* n, const QByteArray& b) { QFile f(dir.filePath(n)); f.open(QIODevice::WriteOnly); f.write(b); f.close(); return dir.filePath(n); };
        // laser power is not the laser line
        auto a = fileio::read(put("pw.jdx", "##TITLE=p\n##JCAMP-DX=4.24\n##$LASER_POWER_MW=250\n##$LASER_WAVELENGTH=532\n##XUNITS=NM\n##YUNITS=COUNTS\n##XYPOINTS=(XY..XY)\n540,1\n545,2\n##END=\n"));
        QVERIFY(std::abs(a[0].x.front() - (1e7 / 532 - 1e7 / 540)) < 1e-6);
        // µm column
        a = fileio::read(put("um.csv", "# Laser wavelength: 532 nm\nWavelength (um),Intensity\n0.540,1\n0.545,2\n"));
        QVERIFY(std::abs(a[0].x.front() - (1e7 / 532 - 1e7 / 540)) < 1e-6);
        // an empty tab cell: no intensity, the point is left out
        a = fileio::read(put("tab.txt", "100\t1\t9\n200\t\t9\n300\t3\t9\n"));
        QCOMPARE(int(a[0].x.size()), 2);
        QCOMPARE(a[0].y[1], 3.0);
        // "100.0 ,5": comma CSV, not a decimal comma
        a = fileio::read(put("sp.csv", "100.0 ,5\n101.0 ,7\n102.0 ,9\n"));
        QCOMPARE(a[0].y[0], 5.0);
        // "?" between blank-separated pairs
        a = fileio::read(put("q.jdx", "##TITLE=q\n##JCAMP-DX=4.24\n##XUNITS=1/CM\n##YUNITS=COUNTS\n##XYPOINTS=(XY..XY)\n100 5 101 ? 102 7\n##END=\n"));
        QCOMPARE(int(a[0].x.size()), 2);
        QCOMPARE(a[0].y[1], 7.0);
        // NPOINTS disagreeing with pairs: refused
        QVERIFY_THROWS_EXCEPTION(std::exception, fileio::read(put("np.jdx", "##TITLE=n\n##JCAMP-DX=4.24\n##XUNITS=1/CM\n##YUNITS=COUNTS\n##NPOINTS=3\n##XYPOINTS=(XY..XY)\n100,1\n200,2\n##END=\n")));
        // DIF across a comment line
        a = fileio::read(put("dif.jdx", "##TITLE=d\n##JCAMP-DX=4.24\n##XUNITS=1/CM\n##YUNITS=COUNTS\n##FIRSTX=100\n##LASTX=103\n##NPOINTS=4\n##XYDATA=(X++(Y..Y))\n100AJJ\n$$ comment\n102CJ\n##END=\n"));
        QCOMPARE(int(a[0].y.size()), 4);
        QCOMPARE(a[0].y[3], 4.0);
        // agy 01-02
        a = fileio::read(put("um2.csv", "# Laser: 532 nm\nx (um),Intensity\n0.540,100\n0.545,200\n"));
        QVERIFY(std::abs(a[0].x.front() - (1e7 / 532 - 1e7 / 540)) < 1e-6);
        a = fileio::read(put("lz.txt", "Laser: 532 nm\n500 100\n501 120\n"));   // a remark, not the column names
        QCOMPARE(a[0].x.front(), 500.0);
        a = fileio::read(put("cm.jdx", "##TITLE=c\n##JCAMP-DX=4.24\n##COMMENTS=Laser wavelength: 532 nm\n##XUNITS=NANOMETERS\n##YUNITS=COUNTS\n##XYPOINTS=(XY..XY)\n540,1\n545,2\n##END=\n"));
        QVERIFY(std::abs(a[0].x.front() - (1e7 / 532 - 1e7 / 540)) < 1e-6);
        a = fileio::read(put("qc.jdx", "##TITLE=q\n##JCAMP-DX=4.24\n##XUNITS=1/CM\n##YUNITS=COUNTS\n##NPOINTS=3\n##XYPOINTS=(XY..XY)\n150, 3.6\n160, ?\n170, 4.2\n##END=\n"));
        QCOMPARE(int(a[0].x.size()), 2);
        {
            QByteArray u;
            for (QChar c : QString::fromUtf8("Shift (cm\u207B\u00B9)\tIntensity\n100\t50\n200\t60\n300\t70\n")) u.append(char(c.unicode() & 0xFF)).append(char(c.unicode() >> 8));
            a = fileio::read(put("u16.txt", u));
            QCOMPARE(a[0].y[1], 60.0);
        }
        // ordinary intensities keep 4 decimals (byte-identical exports)
        fileio::DataSpectrum s;
        s.name = "s";
        s.x = {100, 200};
        s.y = {0.25, -0.5};
        fileio::writeCsv(dir.filePath("four.csv"), s);
        QFile f(dir.filePath("four.csv"));
        QVERIFY(f.open(QIODevice::ReadOnly));
        QVERIFY(f.readAll().contains("0.2500"));
    }
    void ownRoundTrip() {
        fileio::DataSpectrum s;
        s.name = "polystyrene";
        s.meta = {{"sample", "polystyrene"}, {"processing", "normalised to unit area"},
                  {"processing_steps", "baseline asls, strength 1e+05 | normalised to unit area"}};
        for (int i = 0; i < 50; ++i) {
            s.x.push_back(200.0 + 20.0 * i);
            s.y.push_back(1e-4 * std::exp(-0.02 * (i - 25) * (i - 25)) + 3e-6);   // area-normalised scale
        }
        // single JCAMP-DX (Data > Export): metadata come back under their ##$KEY names, small values unrounded (old:
        // values rounded to 4 decimals, i.e. 0.0000 / 0.0001)
        fileio::writeJcamp(dir.filePath("ps.jdx"), s);
        const auto j = fileio::read(dir.filePath("ps.jdx"));
        QCOMPARE(j[0].metaValue("$PROCESSING_STEPS"), s.metaValue("processing_steps"));
        same(j[0], s.x, s.y, 1e-12);
        fileio::writeCsv(dir.filePath("ps.csv"), s);
        same(fileio::read(dir.filePath("ps.csv"))[0], s.x, s.y, 1e-12);
        fileio::writeJcampMulti(dir.filePath("ps_multi.jdx"), {s, s}, "two");
        same(fileio::read(dir.filePath("ps_multi.jdx"))[1], s.x, s.y, 1e-12);
        // the table export opens again (old: refused, "no intensity column")
        fileio::DataSpectrum b = s;
        b.name = "toluene, \"b\"";
        for (double& v : b.y) v *= 2e4;
        fileio::writeTable(dir.filePath("table.csv"), {s, b}, 20.0);
        const auto t = fileio::read(dir.filePath("table.csv"));
        QCOMPARE(int(t.size()), 2);
        QCOMPARE(t[1].name, b.name);
        QCOMPARE(t[1].x.size(), s.x.size() - 1);
        same(t[0], Vec(s.x.begin(), s.x.end() - 1), Vec(s.y.begin(), s.y.end() - 1), 1e-12);   // small values kept
        // a recording with a long header (many metadata lines): still our file, signal and background kept (old: read
        // as plain columns after 40 lines)
        QByteArray rec = "# Cora 5000 spectrum, 2026-11-20T18:21:07+01:00\n";
        for (int k = 0; k < 45; ++k) rec += "# key" + QByteArray::number(k) + ": " + QByteArray::number(k) + "\n";
        rec += "raman_shift_cm1,intensity,signal,background\n100.00,1.5,301.5,300\n200.00,2.5,302.5,300\n";
        const auto r = fileio::read(put("long.csv", rec));
        QCOMPARE(r[0].signal, (Vec{301.5, 302.5}));
        QCOMPARE(r[0].metaValue("key44"), QString("44"));
    }

    // Decisions of 2 January 2027 (points 44-50 of the check)
    // 3+ columns: one spectrum per data column, named from its heading; SD-like columns left out with a note (old:
    // the first data column only, no note)
    void manyColumns() {
        const auto three = fileio::read(put("three.csv", "Raman shift (cm-1),toluene,SD\n100,1,0.1\n200,2,0.2\n300,3,0.3\n"));
        QCOMPARE(int(three.size()), 1);
        QCOMPARE(three[0].name, QString("three"));
        same(three[0], {100, 200, 300}, {1, 2, 3});
        QVERIFY2(three[0].note.contains("SD"), qPrintable(three[0].note));
        const auto five = fileio::read(put("five.csv", "shift;toluene;cyclohexane;std;polystyrene\n"
                                                       "100;1,5;10;0,1;100\n200;2,5;;0,2;200\n300;3,5;30;0,3;300\n"));
        QCOMPARE(int(five.size()), 3);
        QCOMPARE(five[0].name, QString("toluene"));
        QCOMPARE(five[1].name, QString("cyclohexane"));
        QCOMPARE(five[2].name, QString("polystyrene"));
        same(five[0], {100, 200, 300}, {1.5, 2.5, 3.5});
        same(five[1], {100, 300}, {10, 30});                  // the empty cell is a missing point
        same(five[2], {100, 200, 300}, {100, 200, 300});
        QVERIFY2(five[0].note.contains("std"), qPrintable(five[0].note));
        QVERIFY(five[1].note.isEmpty());
        // no headings: the file name and the column number; "n" and "error" columns left out
        const auto bare = fileio::read(put("bare.txt", "100 1 2\n200 3 4\n300 5 6\n"));
        QCOMPARE(int(bare.size()), 2);
        QCOMPARE(bare[0].name, QString("bare column 2"));
        QCOMPARE(bare[1].name, QString("bare column 3"));
        same(bare[1], {100, 200, 300}, {2, 4, 6});
        const auto err = fileio::read(put("err.csv", "x,a,b,error,n\n100,1,2,0.1,3\n200,3,4,0.1,3\n"));
        QCOMPARE(int(err.size()), 2);
        QVERIFY(err[0].note.contains("error") && err[0].note.contains("\u201Cn\u201D"));
        // two columns and a trailing separator: as before, one spectrum named after the file, no note
        const auto two = fileio::read(put("two.csv", "100,1,\n200,2,\n300,3,\n"));
        QCOMPARE(int(two.size()), 1);
        QCOMPARE(two[0].name, QString("two"));
        QVERIFY(two[0].note.isEmpty());
    }

    // SPC with absolute wavenumbers (fxtype 1, all x above 5000 cm-1): converted with the file's laser, else the
    // option's, else LaserNeeded (old: read as Raman shift)
    void spcAbsolute() {
        const double laser = 532.0, v0 = 1e7 / laser;
        const QString none = put("abs.spc", spc(1, "toluene", v0 - 300, v0 - 100, {1, 2, 3}));
        try {
            fileio::read(none);
            QFAIL("not refused");
        } catch (const fileio::LaserNeeded& e) {
            QVERIFY(QString::fromUtf8(e.what()).contains("absolute wavenumbers"));
        }
        fileio::ReadOptions opt;
        opt.laserNm = laser;
        const auto given = fileio::read(none, opt);
        same(given[0], {100, 200, 300}, {3, 2, 1}, 1e-6);
        QVERIFY(given[0].note.contains("532"));
        const auto inFile = fileio::read(put("abs_laser.spc", spc(1, "sample=toluene, laser=532 nm", v0 - 300, v0 - 100, {1, 2, 3})));
        same(inFile[0], {100, 200, 300}, {3, 2, 1}, 1e-6);
        QVERIFY(inFile[0].note.isEmpty());
        // wavenumbers that are a Raman shift (below 5000) stay as they are
        same(fileio::read(put("shift1.spc", spc(1, "toluene", 100, 300, {1, 2, 3})))[0], {100, 200, 300}, {1, 2, 3});
        // the option also serves a nm file without a laser
        same(fileio::read(put("nm_opt.spc", spc(3, "toluene", 1e7 / (v0 - 100), 1e7 / (v0 - 300), {1, 2})), opt)[0],
             {100, 300}, {1, 2}, 1e-6);
    }

    // a recording's banner is a title and a time (old: key "Cora 5000 spectrum, 2026-11-20T18" = "21:07+01:00")
    void bannerLine() {
        const auto r = fileio::read(put("banner.csv", "# Cora 5000 spectrum, 2026-11-20T18:21:07+01:00\n# channel: 532 nm\n"
                                                       "raman_shift_cm1,intensity,signal,background\n100.00,1.5,301.5,300\n"
                                                       "200.00,2.5,302.5,300\n"));
        QCOMPARE(r[0].metaValue("instrument"), QString("Cora 5000"));
        QCOMPARE(r[0].metaValue("acquired"), QString("2026-11-20T18:21:07+01:00"));
        QCOMPARE(r[0].metaValue("channel"), QString("532 nm"));
        for (const auto& kv : r[0].meta) QVERIFY2(!kv.first.contains("spectrum,"), qPrintable(kv.first));
        // our exported CSV's first line is still a key ("LibreRaman spectrum: name")
        fileio::DataSpectrum s;
        s.name = "toluene";
        s.x = {100, 200};
        s.y = {1, 2};
        fileio::writeCsv(dir.filePath("own.csv"), s);
        QCOMPARE(fileio::read(dir.filePath("own.csv"))[0].metaValue("LibreRaman spectrum"), QString("toluene"));
    }

    // review of 2 January 2027
    // 1: a laser power is never a wavelength; the laser given wins over the file's
    void laserPowerNotWavelength() {
        const double v0 = 1e7 / 532.0;
        const QString power = put("abs_power.spc", spc(1, "sample=toluene, Laser=500 mW", v0 - 300, v0 - 100, {1, 2, 3}));
        QVERIFY_THROWS_EXCEPTION(fileio::LaserNeeded, fileio::read(power));
        fileio::ReadOptions opt;
        opt.laserNm = 532;
        same(fileio::read(power, opt)[0], {100, 200, 300}, {3, 2, 1}, 1e-6);
        const double v785 = 1e7 / 785.0;
        const QString wrong = put("abs_532.spc", spc(1, "laser=532 nm", v785 - 300, v785 - 100, {1, 2, 3}));
        opt.laserNm = 785;
        const auto given = fileio::read(wrong, opt);
        same(given[0], {100, 200, 300}, {3, 2, 1}, 1e-6);
        QCOMPARE(given[0].metaValue("laser_nm"), QString("785"));
        // a plain number under a wavelength key still counts; a power with a unit after the number never
        QVERIFY(fileio::read(put("abs_wl.spc", spc(1, "laser wavelength=532", v0 - 300, v0 - 100, {1, 2, 3})))[0].x.front() < 150);
        QVERIFY_THROWS_EXCEPTION(fileio::LaserNeeded,
                                 fileio::read(put("abs_pct.spc", spc(1, "laser power 600", v0 - 300, v0 - 100, {1, 2, 3}))));
    }

    // 4: an empty first cell is a row without x (skipped, counted in the note), never a shifted row
    void rowWithoutX() {
        const auto r = fileio::read(put("nox.txt", "x\tA\tB\n100\t1\t10\n\t150\t20\n200\t3\t30\n300\t4\t40\n"));
        QCOMPARE(int(r.size()), 2);
        QCOMPARE(r[0].name, QString("A"));
        same(r[0], {100, 200, 300}, {1, 3, 4});
        same(r[1], {100, 200, 300}, {10, 30, 40});
        QVERIFY2(r[0].note.contains("1 row without x"), qPrintable(r[0].note));
        const auto semi = fileio::read(put("nox.csv", "x;A;B\n100;1;10\n;150;20\n200;3;30\n"));
        same(semi[0], {100, 200}, {1, 3});
    }

    // 5: quoted headings with ';' or ',' are one cell (CSV quoting, as the data rows)
    void quotedHeadings() {
        const auto r = fileio::read(put("quoted.csv", "x,\"Sample; one\",SD,SampleB\n100,1,0.1,10\n200,2,0.2,20\n"));
        QCOMPARE(int(r.size()), 2);
        QCOMPARE(r[0].name, QString("Sample; one"));
        QCOMPARE(r[1].name, QString("SampleB"));
        same(r[1], {100, 200}, {10, 20});
        QVERIFY2(r[0].note.contains("SD"), qPrintable(r[0].note));
        const auto c = fileio::read(put("quoted2.csv", "x;\"a, b\";c\n100;1;5\n200;2;6\n"));
        QCOMPARE(c[0].name, QString("a, b"));
        QCOMPARE(c[1].name, QString("c"));
    }

    // 6: headings with '=' or ':' in their cells are headings; a "key: value" line is not
    void headingsWithEquals() {
        const auto r = fileio::read(put("times.csv", "# Laser: 532 nm\nshift,t=0s,t=10s,SD\n100,1,3,0.1\n200,2,4,0.2\n"));
        QCOMPARE(int(r.size()), 2);
        QCOMPARE(r[0].name, QString("t=0s"));
        QCOMPARE(r[1].name, QString("t=10s"));
        QVERIFY2(r[0].note.contains("SD"), qPrintable(r[0].note));
        const auto k = fileio::read(put("kv.csv", "Date: 2027-01-01, 12:00\nx,a,b\n100,1,3\n200,2,4\n"));
        QCOMPARE(k[0].name, QString("a"));
    }

    // 7: every data column left out: said so, nothing opened
    void allColumnsLeftOut() {
        try {
            fileio::read(put("alloff.csv", "x,SD,n\n100,0.1,3\n200,0.2,3\n"));
            QFAIL("opened");
        } catch (const Error& e) {
            const QString m = QString::fromUtf8(e.what());
            QVERIFY2(m.contains("no spectrum") && m.contains("SD") && m.contains("\u201Cn\u201D"), qPrintable(m));
        }
        // a genuine two-column file still reads its column whatever the heading
        QCOMPARE(int(fileio::read(put("twosd.csv", "x,SD\n100,0.1\n200,0.2\n"))[0].x.size()), 2);
    }

    // 8: ragged columns: a column with one point is left out with a note, whatever its position
    void raggedColumns() {
        const auto last = fileio::read(put("ragged_b.csv", "x,A,B\n100,1,10\n200,2,\n300,3,\n"));
        QCOMPARE(int(last.size()), 1);
        same(last[0], {100, 200, 300}, {1, 2, 3});
        QVERIFY2(last[0].note.contains("\u201CB\u201D") && last[0].note.contains("fewer than two"), qPrintable(last[0].note));
        const auto first = fileio::read(put("ragged_a.csv", "x,A,B\n100,10,1\n200,,2\n300,,3\n"));
        QCOMPARE(int(first.size()), 1);
        same(first[0], {100, 200, 300}, {1, 2, 3});
        QVERIFY2(first[0].note.contains("\u201CA\u201D") && first[0].note.contains("fewer than two"), qPrintable(first[0].note));
    }

    // agy: an absolute SPC comes out with ascending shifts; a two-column file with a trailing separator is two columns
    void agyReview() {
        const double v0 = 1e7 / 532.0;
        const auto s = fileio::read(put("abs_asc.spc", spc(1, "laser wavelength=532", v0 - 300, v0 - 100, {1, 2, 3})))[0];
        QVERIFY(s.x.size() == 3 && s.x[0] < s.x[1] && s.x[1] < s.x[2]);
        QVERIFY(std::abs(s.x[0] - 100) < 1e-6 && s.y[0] == 3);
        same(fileio::read(put("trail.csv", "Shift,Intensity,\n100,0,\n200,0,\n"))[0], {100, 200}, {0, 0});
        same(fileio::read(put("trail_err.csv", "Shift,Error,\n100,0.1,\n200,0.2,\n"))[0], {100, 200}, {0.1, 0.2});
    }
};

QTEST_GUILESS_MAIN(TestFiles)
#include "test_files.moc"
