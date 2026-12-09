// Baseline goldens (tests/baseline_util.h): the simulator's spectra and log for a fixed seed, and every file
// writer's bytes, as the program makes them now. Guards the Cora path while other instruments are added.
// The simulator's noise comes from std::normal_distribution, whose sequence depends on the C++ library, so the
// simulator goldens are checked with libstdc++ (Linux) only; the writer goldens everywhere.
#include <QDateTime>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

#include "baseline_util.h"
#include "core/calibration.h"
#include "core/fileio.h"
#include "core/simulator.h"

using namespace lr;

namespace {

QByteArray num(double v) { return QByteArray::number(v, 'g', 9); }

// A spectrum as text: metadata, then every k-th point (shift, intensity, signal, background, pixel).
QByteArray dump(const Spectrum& s, int every = 16) {
    QByteArray o = "channel " + QByteArray::number(s.channel) + " exposure " + num(s.exposure_s) + " averages " +
                   QByteArray::number(s.averages) + " points " + QByteArray::number(qsizetype(s.shift.size())) + "\n";
    for (const auto& [k, v] : s.meta) o += "meta " + k.toUtf8() + " = " + v.toUtf8() + "\n";
    for (size_t i = 0; i < s.shift.size(); i += size_t(every)) {
        o += num(s.shift[i]) + " " + num(s.intensity[i]);
        if (i < s.signal.size()) o += " " + num(s.signal[i]);
        if (i < s.background.size()) o += " " + num(s.background[i]);
        if (i < s.pixels.size()) o += " " + num(s.pixels[i]);
        o += "\n";
    }
    return o;
}

QByteArray readAll(const QString& p) {
    QFile f(p);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

const QDateTime kWhen(QDate(2026, 12, 9), QTime(12, 0, 0), QTimeZone(3600));

// A deterministic spectrum for the writers (no simulator, so the same on every platform)
fileio::DataSpectrum synthetic(const QString& name, double scale) {
    fileio::DataSpectrum d;
    d.name = name;
    for (int i = 0; i < 300; ++i) {
        const double x = 150.0 + i * 10.37;
        d.x.push_back(x);
        d.y.push_back(scale * (100.0 * std::exp(-std::pow((x - 1001.0) / 8.0, 2)) + 0.01 * i));
        d.signal.push_back(d.y.back() + 500.0);
        d.background.push_back(500.0);
    }
    d.meta = {{"sample", "baseline \"quoted\", comma"}, {"exposure s", "1.5"}, {"averages", "3"},
              {"acquired", "2026-12-09T12:00:00+01:00"}, {"series_elapsed_s", QString::number(scale * 10)}};
    return d;
}

}  // namespace

class TestBaseline : public QObject {
    Q_OBJECT
    QTemporaryDir m_cfg;
private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);   // no user calibration from this machine
        qputenv("XDG_CONFIG_HOME", m_cfg.path().toUtf8());   // calibrations are kept there
    }

    void simulatorSpectra() {
#if !defined(__GLIBCXX__)
        QSKIP("simulator noise sequence is library-specific; checked with libstdc++");
#endif
        QStringList log;
        SimCora sim(defaultCalibration(), [&](const QString& m) { log << m; }, 1e6, 42);
        sim.connect();
        sim.initialize();
        sim.selectChannel(532);
        sim.closeCompartment();
        sim.pressArm();
        QByteArray out;
        QStringList samples;
        for (const QString& s : sim.sampleNames())
            if (!simulatorReactionNames().contains(s) && s != simulatorDamageName()) samples << s;
        out += "samples: " + samples.join(", ").toUtf8() + "\n";
        for (const QString& name : samples) {
            sim.setSample(name);
            AcquireOptions o;
            o.exposure_s = 0.5;
            o.averages = 2;
            Spectrum s = sim.acquire(o);
            s.t = kWhen;
            out += "== " + name.toUtf8() + "\n" + dump(s);
        }
        sim.setSample(QStringLiteral("ethanol"));
        AcquireOptions nb;
        nb.exposure_s = 1;
        nb.background = false;
        out += "== ethanol, no background\n" + dump(sim.acquire(nb));
        try {   // the simulator has no 1064 nm data: the message is part of the behaviour
            sim.selectChannel(1064);
            AcquireOptions p;
            p.exposure_s = 1;
            p.power_mw = 120;
            out += "== ethanol, 1064 nm, 120 mW\n" + dump(sim.acquire(p));
        } catch (const std::exception& e) {
            out += "== ethanol, 1064 nm: " + QByteArray(e.what()) + "\n";
        }
        sim.selectChannel(532);
        const Vec d = sim.dark(0.5, 2);
        out += "== dark 0.5 s x2: " + QByteArray::number(qsizetype(d.size())) + " pixels, first " + num(d.front()) +
               ", last " + num(d.back()) + "\n";
        const Status st = sim.status();
        out += "== status armed " + QByteArray::number(st.armed) + " open " + QByteArray::number(st.compartment_open) +
               " channel " + QByteArray::number(st.channel) + " laser " + QByteArray::number(st.laser_on) + "\n";
        sim.close();
        out += "== log\n" + log.join("\n").toUtf8() + "\n";
        BASELINE("simulator.txt", out);
    }

    void writers() {
        QTemporaryDir dir;
        const fileio::DataSpectrum a = synthetic("baseline A", 1.0), b = synthetic("baseline B", 2.0);
        fileio::writeCsv(dir.filePath("one.csv"), a);
        fileio::writeJcamp(dir.filePath("one.jdx"), a);
        fileio::writeTable(dir.filePath("table.csv"), {a, b}, 5.0);
        fileio::writeJcampMulti(dir.filePath("multi.jdx"), {a, b}, "baseline series", {{"instrument", "test"}});
        fileio::writeSpcMulti(dir.filePath("multi.spc"), {a, b}, "baseline series", {{"instrument", "test"}});
        // the measurement file (Spectrum::saveCsv), as the Measure page saves it
        Spectrum s;
        s.channel = 532;
        s.exposure_s = 1.5;
        s.averages = 3;
        s.shift = a.x;
        s.intensity = a.y;
        s.signal = a.signal;
        s.background = a.background;
        for (size_t i = 0; i < a.x.size(); ++i) s.pixels.push_back(double(i));
        s.t = kWhen;
        s.meta = {{"sample", "baseline"}, {"calibration", "factory (built-in)"}};
        s.saveCsv(dir.filePath("measurement.csv"));
        for (const char* f : {"one.csv", "one.jdx", "table.csv", "multi.jdx", "multi.spc", "measurement.csv"}) {
            QByteArray bytes = readAll(dir.filePath(f));
            if (qstrcmp(f, "measurement.csv") == 0)   // written in text mode: CRLF on Windows
                bytes.replace("\r\n", "\n");
            BASELINE(QStringLiteral("writers/") + f, bytes);
        }
        // and what the readers make of them
        QByteArray r;
        for (const char* f : {"one.csv", "one.jdx", "table.csv", "multi.jdx", "multi.spc", "measurement.csv"}) {
            std::vector<fileio::DataSpectrum> got;
            try {
                got = fileio::read(dir.filePath(f));
            } catch (const std::exception& e) {   // e.g. the table: not read back (the message is behaviour too)
                r += QByteArray(f) + ": " + QByteArray(e.what()).replace(dir.path().toUtf8(), "<dir>") + "\n";
            }
            for (const fileio::DataSpectrum& d : got) {
                r += QByteArray(f) + ": " + d.name.toUtf8() + ", " + QByteArray::number(qsizetype(d.x.size())) +
                     " points, x " + num(d.x.front()) + ".." + num(d.x.back()) + ", y[150] " + num(d.y[150]) + "\n";
                for (const auto& [k, v] : d.meta) r += "  " + k.toUtf8() + " = " + v.toUtf8() + "\n";
            }
        }
        BASELINE("writers/read-back.txt", r);
    }
};

QTEST_GUILESS_MAIN(TestBaseline)
#include "test_baseline.moc"
