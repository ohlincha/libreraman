// Command line (src/cli): `standards` and offline `calibrate --from` must print exactly what
// tests/golden/cli.json holds (output of the first version, in Python); live `calibrate` is run against
// the simulator.
#include "core/calibrate.h"
#include "core/pyformat.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QDir>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>
#include <cstring>

namespace {

QJsonObject load(const QString& name) {
    QFile f(QStringLiteral(GOLDEN_DIR "/") + name);
    if (!f.open(QIODevice::ReadOnly)) qFatal("cannot open %s", qPrintable(f.fileName()));
    return QJsonDocument::fromJson(f.readAll()).object();
}

struct Run {
    int code = -1;
    QString out;
};

Run cli(const QStringList& args, const QByteArray& input = {}, int timeoutMs = 60000) {
    QProcess p;
    p.setProcessChannelMode(QProcess::SeparateChannels);
    p.start(QStringLiteral(CLI_PATH), args);
    if (!p.waitForStarted()) return {};
    if (!input.isEmpty()) p.write(input);
    p.closeWriteChannel();
    if (!p.waitForFinished(timeoutMs)) {
        p.kill();
        p.waitForFinished();
        return {};
    }
    // Windows consoles write "\r\n" (like Python's print there); the golden output is from Linux.
    QString out = QString::fromUtf8(p.readAllStandardOutput());
    out.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    return {p.exitStatus() == QProcess::NormalExit ? p.exitCode() : -1, out};
}

}  // namespace

class TestCli : public QObject {
    Q_OBJECT
private slots:
    void goldenRuns();
    void savedCalibration();
    void liveCalibrationSimulator();
    void readFiles();
};

void TestCli::goldenRuns() {
    const QJsonObject gold = load("cli.json");
    const QJsonObject spectra = load("calibrate.json")["spectra"].toObject();
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString dir = tmp.path() + "/";
    const QJsonObject files = gold["files"].toObject();
    for (auto it = files.begin(); it != files.end(); ++it) {      // same text as gold_cli() wrote
        QFile f(dir + it.key());
        QVERIFY(f.open(QIODevice::WriteOnly));
        QString s = "# test spectrum (calibration pixel order)\npixel,intensity\n";
        const QJsonArray y = spectra[it.value().toString()].toArray();
        for (int i = 0; i < y.size(); ++i) s += QString::number(i) + "," + lr::py::str(y[i].toDouble()) + "\n";
        f.write(s.toUtf8());
    }
    const QJsonArray runs = gold["runs"].toArray();
    QVERIFY(runs.size() >= 5);
    for (const QJsonValue& v : runs) {
        const QJsonObject r = v.toObject();
        QStringList args;
        for (const QJsonValue& a : r["args"].toArray()) {
            const QString s = a.toString();
            args << ((files.contains(s) || s == "OUT.json") ? dir + s : s);
        }
        const Run run = cli(args);
        QString out = QString(run.out).replace(dir, "DIR/");
        out.replace(QDir::toNativeSeparators(dir), "DIR/");   // paths printed with native separators (Windows)
        QCOMPARE(out, r["stdout"].toString());
        QCOMPARE(run.code, r["rc"].toInt());
    }
}

void TestCli::savedCalibration() {
    // -o: JSON readable as a calibration (same structure as the Python save())
    const QJsonObject spectra = load("calibrate.json")["spectra"].toObject();
    QTemporaryDir tmp;
    QFile f(tmp.path() + "/etoh.csv");
    QVERIFY(f.open(QIODevice::WriteOnly));
    QString s = "pixel,intensity\n";
    const QJsonArray y = spectra["ethanol"].toArray();
    for (int i = 0; i < y.size(); ++i) s += QString::number(i) + "," + lr::py::str(y[i].toDouble()) + "\n";
    f.write(s.toUtf8());
    f.close();
    const QString outPath = tmp.path() + "/cal.json";
    const Run run = cli({"calibrate", "--standard", "etoh", "--from", f.fileName(), "-o", outPath});
    QCOMPARE(run.code, 0);
    QVERIFY(run.out.endsWith("saved " + outPath + "\n"));
    QFile j(outPath);
    QVERIFY(j.open(QIODevice::ReadOnly));
    const QJsonObject o = QJsonDocument::fromJson(j.readAll()).object();
    QCOMPARE(o["channel"].toInt(), 532);
    QCOMPARE(o["serial"].toString(), QStringLiteral("99002169"));
    // stored as factory + correction, one polynomial of degree kStoreDegree; "degree" = degree of the correction
    QCOMPARE(o["poly"].toObject()["coeff"].toArray().size(), lr::calib::kStoreDegree + 1);
    QCOMPARE(o["degree"].toInt(), 2);
    // errors: unknown standard, missing file
    Run bad = cli({"calibrate", "--standard", "unobtainium", "--from", f.fileName()});
    QCOMPARE(bad.code, 1);
    QVERIFY(bad.out.startsWith("error: "));
    bad = cli({"calibrate", "--standard", "ethanol", "--from", tmp.path() + "/missing.csv"});
    QCOMPARE(bad.code, 1);
    QVERIFY(bad.out.startsWith("error: "));
}

void TestCli::liveCalibrationSimulator() {
    QTemporaryDir cfg;                                   // never touch the user's calibration
    qputenv("XDG_CONFIG_HOME", cfg.path().toUtf8());
    const Run run = cli({"calibrate", "--sim", "--speed", "200", "--standard", "ccl4", "--standard", "ethanol", "-e",
                         "0.2"},
                        "\n\nn\n", 180000);
    qunsetenv("XDG_CONFIG_HOME");
    QVERIFY2(run.code == 0, qPrintable(run.out));
    QVERIFY(run.out.contains("Put in ccl4, close the compartment, press ARM, then press Enter here… "));
    QVERIFY(run.out.contains("Put in ethanol, close the compartment"));
    QVERIFY2(run.out.contains("Calibration with ccl4, ethanol: "), qPrintable(run.out));
    QVERIFY(run.out.contains("  ccl4: 5 of 5 reference bands matched"));
    QVERIFY(run.out.contains("  reference   residual   pixel   before\n"));
    QVERIFY(run.out.contains("Save this calibration? [y/N] "));
    QVERIFY(!run.out.contains("saved "));
    // without a standard: error after connecting (as Python)
    const Run none = cli({"calibrate", "--sim", "--speed", "200"}, {}, 120000);
    QCOMPARE(none.code, 1);
    QVERIFY2(none.out.contains("error: give at least one --standard"), qPrintable(none.out));
}

// `read --from FILE [--laser-nm N]`: spectra as File > Open reads them (synthetic files)
void TestCli::readFiles() {
    QTemporaryDir tmp;
    auto put = [&](const QString& name, const QByteArray& bytes) {
        QFile f(tmp.filePath(name));
        if (f.open(QIODevice::WriteOnly)) f.write(bytes);
        return tmp.filePath(name);
    };
    // 5 columns with an SD column: three spectra named from the headings, the SD column left out with a note
    const QString csv = put("five.csv", "shift,toluene,cyclohexane,SD,polystyrene\n100,1,10,0.1,5\n200,2,20,0.2,6\n300,3,30,0.3,7\n");
    const Run five = cli({"read", "--from", csv, "--json"});
    QCOMPARE(five.code, 0);
    const QJsonArray sps = QJsonDocument::fromJson(five.out.toUtf8()).object()["files"].toArray()[0].toObject()["spectra"].toArray();
    QCOMPARE(sps.size(), 3);
    QCOMPARE(sps[0].toObject()["name"].toString(), QString("toluene"));
    QCOMPARE(sps[2].toObject()["name"].toString(), QString("polystyrene"));
    QVERIFY(sps[0].toObject()["note"].toString().contains("SD"));
    // SPC, absolute wavenumbers (fxtype 1), no laser in the file: refused with the reason; --laser-nm converts
    QByteArray b(512, '\0');
    auto* h = reinterpret_cast<uchar*>(b.data());
    const double v0 = 1e7 / 532.0, first = v0 - 300, last = v0 - 100;
    h[1] = 0x4B;
    h[3] = 0x80;
    h[4] = 3;                                          // points
    std::memcpy(h + 8, &first, 8);                     // (little-endian hosts)
    std::memcpy(h + 16, &last, 8);
    h[24] = 1;                                         // sub-files
    h[28] = 1;                                         // fxtype: wavenumbers
    b += QByteArray(32, '\0');
    b[512 + 1] = char(0x80);
    for (float f : {1.0f, 2.0f, 3.0f}) b += QByteArray(reinterpret_cast<const char*>(&f), 4);
    const QString spc = put("abs.spc", b);
    const Run refused = cli({"read", "--from", spc});
    QCOMPARE(refused.code, 1);
    QVERIFY2(refused.out.contains("absolute wavenumbers") && refused.out.contains("--laser-nm"), qPrintable(refused.out));
    const Run given = cli({"read", "--from", spc, "--laser-nm", "532"});
    QCOMPARE(given.code, 0);
    QVERIFY2(given.out.contains("3 points, 100.0-300.0 cm-1") && given.out.contains("note:"), qPrintable(given.out));
}

QTEST_GUILESS_MAIN(TestCli)
#include "test_cli.moc"
