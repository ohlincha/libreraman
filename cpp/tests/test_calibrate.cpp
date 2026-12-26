// Golden tests for core/calibrate and core/standards (Python: calibrate.py, standards.py), data from
// golden/calibrate.json, golden/standards.json and golden/calibration_99002169_532.json (Python save()).
//
// The calibration code is plain arithmetic in the same order as the Python version: values are compared at
// 1e-12 relative (1e-9 where they pass through the factory calibration, whose polynomial is evaluated with
// repeated multiplication in C++ and with pow() in Python). The text report is compared exactly.
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>
#include <random>

#include "core/calibrate.h"
#include "core/calibration.h"
#include "core/errors.h"
#include "core/processing.h"
#include "core/simulator.h"
#include "core/standards.h"
#include "golden_util.h"

using namespace lr;

namespace {

Poly polyFrom(const QJsonObject& o) {
    Poly p;
    p.coeff = golden::vec(o["coeff"]);
    p.x0 = o["x0"].toDouble();
    p.scale = o["scale"].toDouble();
    return p;
}

QString comparePoly(const Poly& a, const QJsonObject& e, double rtol) {
    const QString m = golden::compare(a.coeff, golden::vec(e["coeff"]), 1e-12, rtol);
    if (!m.isEmpty()) return "coeff " + m;
    if (!golden::close(a.x0, e["x0"].toDouble(), 0, 1e-15) || !golden::close(a.scale, e["scale"].toDouble(), 0, 1e-15))
        return "x0/scale";
    return {};
}

std::vector<calib::Match> matchesFrom(const QJsonArray& a) {
    std::vector<calib::Match> out;
    for (const QJsonValue& v : a) {
        const QJsonArray m = v.toArray();
        out.push_back({m[0].toDouble(), m[1].toDouble(), m[2].toInt(), m[3].toDouble()});
    }
    return out;
}

QString compareMatches(const std::vector<calib::Match>& a, const QJsonArray& e, double rtol) {
    if (a.size() != size_t(e.size())) return QString("%1 matches, expected %2").arg(a.size()).arg(e.size());
    const auto em = matchesFrom(e);
    for (size_t i = 0; i < a.size(); ++i)
        if (!golden::close(a[i].pixel, em[i].pixel, 0, rtol) || a[i].reference != em[i].reference ||
            a[i].strength != em[i].strength || !golden::close(a[i].height, em[i].height, 1e-12, rtol))
            return QString("match %1").arg(i);
    return {};
}

QString compareResiduals(const std::vector<calib::Residual>& a, const QJsonArray& e, double atol) {
    if (a.size() != size_t(e.size())) return "count";
    for (size_t i = 0; i < a.size(); ++i) {
        const QJsonArray r = e[int(i)].toArray();
        if (a[i].reference != r[0].toDouble() || !golden::close(a[i].residual, r[1].toDouble(), atol) ||
            !golden::close(a[i].pixel, r[2].toDouble(), atol))
            return QString("residual %1: %2 vs %3").arg(i).arg(a[i].residual, 0, 'g', 17).arg(r[1].toDouble(), 0, 'g', 17);
    }
    return {};
}

calib::ShiftFn factory() {
    const ChannelCal ch = defaultCalibration().channels.at(532);
    return [ch](double p) { return ch.shift(p); };
}

#define CHECK_MSG(expr)                                \
    do {                                               \
        const QString m_ = (expr);                     \
        QVERIFY2(m_.isEmpty(), qPrintable(m_));        \
    } while (0)

}  // namespace

class TestCalibrate : public QObject {
    Q_OBJECT
    QJsonObject g, spectra;
    Vec spectrum(const QString& n) const { return golden::vec(spectra[n]); }
    std::vector<std::pair<Vec, QString>> samples() const {
        return {{spectrum("carbon tetrachloride"), "carbon tetrachloride"}, {spectrum("chloroform"), "chloroform"},
                {spectrum("ethanol"), "ethanol"}};
    }

private slots:
    void initTestCase() {
        g = golden::load("calibrate.json");
        spectra = g["spectra"].toObject();
    }

    void smoothAndBaseline() {
        const QJsonObject s = g["smooth"].toObject();
        const Vec in = golden::vec(s["in"]);
        COMPARE_VEC(calib::smooth(in, s["w"].toInt()), golden::vec(s["out"]), 1e-12, 1e-13, "smooth");
        const QJsonObject b = g["baseline"].toObject();
        COMPARE_VEC(calib::baseline(in, b["w"].toInt()), golden::vec(b["out"]), 1e-12, 1e-13, "baseline");
    }

    void polyfit() {
        const QJsonObject p = g["polyfit"].toObject();
        const Vec x = golden::vec(p["x"]), y = golden::vec(p["y"]);
        const Poly a = calib::polyfit(x, y, p["deg"].toInt(), golden::vec(p["w"]));
        CHECK_MSG(comparePoly(a, p["poly"].toObject(), 1e-12));
        for (const QJsonValue& v : p["eval"].toArray()) {
            const QJsonArray e = v.toArray();
            COMPARE_NUM(a(e[0].toDouble()), e[1].toDouble(), 1e-12, 1e-12, "polyval");
        }
        CHECK_MSG(comparePoly(calib::polyfit(x, y, 2), p["unweighted"].toObject(), 1e-12));
        try {
            calib::solve({{1.0, 2.0}, {2.0, 4.0}}, {1.0, 2.0});
            QFAIL("no exception");
        } catch (const Error& e) {
            QCOMPARE(QString(e.what()), g["solve_error"].toString());
        }
    }

    void factoryCalibration() {         // the shift function used as the starting point below
        for (const QJsonValue& v : g["shift_of"].toArray())
            COMPARE_NUM(factory()(v.toArray()[0].toDouble()), v.toArray()[1].toDouble(), 1e-9, 0, "factory shift");
    }

    void findPeaks() {
        const QJsonObject fp = g["find_peaks"].toObject();
        for (const QString& n : fp.keys()) {
            const auto a = calib::findPeaks(spectrum(n));
            const QJsonArray e = fp[n].toArray();
            QCOMPARE(a.size(), size_t(e.size()));
            for (size_t i = 0; i < a.size(); ++i) {
                COMPARE_NUM(a[i].pixel, e[int(i)].toArray()[0].toDouble(), 0, 1e-12, n);
                COMPARE_NUM(a[i].height, e[int(i)].toArray()[1].toDouble(), 1e-9, 1e-12, n);
            }
        }
        const auto a = calib::findPeaks(spectrum("ethanol"), 0.1, 5);
        QCOMPARE(a.size(), size_t(g["find_peaks_args"].toArray().size()));
    }

    void match() {
        const QJsonObject m = g["match"].toObject();
        for (const QString& n : m.keys()) {
            const QJsonObject c = m[n].toObject();
            CHECK_MSG(compareMatches(calib::match(calib::findPeaks(spectrum(n)), factory(), c["standard"].toString()),
                                     c["matches"].toArray(), 1e-12));
        }
        CHECK_MSG(compareMatches(calib::match(calib::findPeaks(spectrum("ethanol")), factory(), "ethanol", 4.0),
                                 g["match_window"].toArray(), 1e-12));
    }

    void calibrate() {
        const QJsonObject e = g["calibrate"].toObject();
        const calib::Result r = calib::calibrate(samples(), factory());
        CHECK_MSG(comparePoly(r.poly, e["poly"].toObject(), 1e-9));
        CHECK_MSG(compareResiduals(r.residuals, e["residuals"].toArray(), 1e-9));
        COMPARE_NUM(r.rms, e["rms"].toDouble(), 0, 1e-9, "rms");
        QCOMPARE(r.degree, e["degree"].toInt());
        QCOMPARE(r.matches.size(), size_t(3));
        for (size_t i = 0; i < r.matches.size(); ++i) {
            const QJsonArray em = e["matches"].toArray()[int(i)].toArray();
            QCOMPARE(r.matches[i].first, em[0].toString());
            CHECK_MSG(compareMatches(r.matches[i].second, em[1].toArray(), 1e-12));
        }
        QCOMPARE(r.standards, (std::vector<QString>{"carbon tetrachloride", "chloroform", "ethanol"}));
        QCOMPARE(r.date.size(), 16);
        QCOMPARE(calib::report(r), e["report"].toString());
        QCOMPARE(calib::report(r, factory()), e["report_before"].toString());
        const UserCalibration u = r.userCalibration();
        QCOMPARE(u.rms, r.rms);
        QCOMPARE(u.poly.coeff, r.poly.coeff);

        const QJsonObject e2 = g["calibrate_deg2"].toObject();
        const calib::Result r2 = calib::calibrate({samples()[0]}, factory(), 2);
        CHECK_MSG(comparePoly(r2.poly, e2["poly"].toObject(), 1e-9));
        QCOMPARE(calib::report(r2), e2["report"].toString());
    }

    void fitSpecialCases() {
        const QJsonObject one = g["fit_one"].toObject();
        const calib::FitOutput f1 = calib::fit(matchesFrom(one["matches"].toArray()), std::nullopt, factory());
        // degree-6 fit of the factory curve: the highest coefficients amplify the last-digit differences of the
        // factory evaluation (repeated multiplication vs pow); compare them loosely and the curve tightly
        CHECK_MSG(comparePoly(f1.poly, one["poly"].toObject(), 1e-7));
        for (double px = 0; px < 2048; px += 97)
            COMPARE_NUM(f1.poly(px), polyFrom(one["poly"].toObject())(px), 1e-8, 0, "one-point curve");
        QCOMPARE(f1.degree, 0);
        CHECK_MSG(compareResiduals(f1.residuals, one["residuals"].toArray(), 1e-9));
        COMPARE_NUM(f1.rms, one["rms"].toDouble(), 1e-8, 0, "one-point rms");   // approximation error only
        QVERIFY(f1.rms < 0.05);
        const QJsonObject two = g["fit_two"].toObject();
        const calib::FitOutput f2 = calib::fit(matchesFrom(two["matches"].toArray()));
        CHECK_MSG(comparePoly(f2.poly, two["poly"].toObject(), 1e-12));
        CHECK_MSG(compareResiduals(f2.residuals, two["residuals"].toArray(), 1e-9));
        try {
            calib::fit({});
            QFAIL("no exception");
        } catch (const Error& e) {
            QCOMPARE(QString(e.what()), g["fit_error_none"].toString());
        }
        try {
            calib::fit(matchesFrom(one["matches"].toArray()));
            QFAIL("no exception");
        } catch (const Error& e) {
            QCOMPARE(QString(e.what()), g["fit_error_one"].toString());
        }
    }

    // ---- correction model (hardware test round: CCl4 alone extrapolated to 27000 cm-1 at the last pixel)
    void autoDegree() {
        QCOMPARE(calib::autoDegree({300.0}), 0);
        QCOMPARE(calib::autoDegree({257, 287, 333, 433, 441}), 0);              // CCl4: 9 % of the detector
        QCOMPARE(calib::autoDegree({300, 900}), 1);
        QCOMPARE(calib::autoDegree({300, 600, 900}), 1);
        QCOMPARE(calib::autoDegree({325, 474, 533, 548, 680, 1297, 1321, 1343}), 2);   // ethanol: 50 %
        QCOMPARE(calib::autoDegree({100, 400, 700, 1000, 1300, 1600}), 3);
        QCOMPARE(calib::autoDegree({100, 120, 140, 160, 180, 1600}), 2);       // not spread out
        QCOMPARE(calib::autoDegree({10, 30, 50, 70}, 256), 0);                 // 1064 nm detector: 23 %
        QCOMPARE(calib::autoDegree({10, 50, 90}, 256), 1);                     // 31 %
    }

    void correctionExtrapolatesLinearly() {
        const std::vector<calib::Match> m = {{300, 0, 3, 1}, {500, 0, 2, 1}, {700, 0, 3, 1}, {900, 0, 1, 1}};
        const calib::ShiftFn zero = [](double) { return 0.0; };
        std::vector<calib::Match> q = m;
        for (auto& x : q) x.reference = 1e-4 * (x.pixel - 600) * (x.pixel - 600);   // a parabola
        const calib::ShiftFn d2 = calib::correction(q, 2, zero);
        QVERIFY(std::abs(d2(500) - 1.0) < 1e-9);
        // outside 300..900: straight lines (second difference 0), continuous at the edges
        QVERIFY(std::abs(d2(100) - 2 * d2(200) + d2(300)) < 1e-9);
        QVERIFY(std::abs(d2(2047) - 2 * d2(1500) + d2(953)) < 1e-9);
        QVERIFY(std::abs(d2(900.0001) - d2(900)) < 1e-3);
        const calib::ShiftFn d0 = calib::correction(q, 0, zero);
        QCOMPARE(d0(0), d0(2047));                                               // offset: constant
    }

    void ccl4AloneDoesNotExtrapolate() {
        const calib::ShiftFn f = factory();
        const calib::Result r = calib::calibrate({samples()[0]}, f);
        QCOMPARE(r.degree, 0);                                                   // narrow coverage: offset
        double worst = 0;
        for (int p = 1000; p < 2048; ++p) worst = std::max(worst, std::abs(r.poly(p) - f(p)));
        QVERIFY2(worst < 15.0, qPrintable(QString::number(worst)));
        QVERIFY(r.rms < 2.0);
        QVERIFY(calib::report(r).contains("the offset applies to the whole detector"));
        // the old model (free polynomial, auto cubic) is what went wrong on the instrument
        std::vector<calib::Match> all = r.matches[0].second;
        const calib::FitOutput old = calib::fit(all, 3);
        QVERIFY(std::abs(old.poly(2047.0) - f(2047.0)) > 1000.0);
        // even a linear correction through these bands runs away by ~20 cm-1 (the GUI refuses that: rule c)
        const calib::Result r1 = calib::calibrate({samples()[0]}, f, 1);
        QVERIFY(std::abs(r1.poly(2047.0) - f(2047.0)) > 15.0);
    }

    void wideCoverageCalibratesWell() {
        const calib::ShiftFn f = factory();
        const calib::Result r = calib::calibrate({samples()[0], samples()[1]}, f);     // CCl4 + chloroform
        QCOMPARE(r.degree, 2);
        QVERIFY(r.rms < 1.5);
        for (int p = 0; p < 2048; p += 7) QVERIFY(std::abs(r.poly(p) - f(p)) < 5.0);
        const calib::Result e = calib::calibrate({samples()[2]}, f);                   // ethanol alone
        QCOMPARE(e.degree, 2);
        QVERIFY(e.rms < 1.5);
        // the stored polynomial reproduces factory + correction (largest error, ~0.3 cm-1, at the kink where the
        // quadratic correction turns into its linear continuation)
        std::vector<calib::Match> all;
        for (const auto& [n, m] : r.matches) all.insert(all.end(), m.begin(), m.end());
        const calib::ShiftFn d = calib::correction(all, 2, f);
        for (int p = 0; p < 2048; p += 3) QVERIFY(std::abs(r.poly(p) - f(p) - d(p)) < 0.5);
    }

    void matchingFromAWrongCalibration() {
        // the calibration in use = the old CCl4-only cubic: only 2 of 8 ethanol bands are found; from the factory
        // calibration all 8
        const calib::ShiftFn f = factory();
        const calib::Result r = calib::calibrate({samples()[0]}, f);
        const calib::FitOutput bad = calib::fit(r.matches[0].second, 3);
        const Poly bp = bad.poly;
        const calib::ShiftFn wrong = [bp](double p) { return bp(p); };
        const auto peaks = calib::findPeaks(spectrum("ethanol"));
        QCOMPARE(calib::match(peaks, wrong, "ethanol").size(), size_t(2));
        QCOMPARE(calib::match(peaks, f, "ethanol").size(), size_t(8));
        // matched against the wrong calibration but fitted to the factory one: still a sane curve
        const calib::Result e = calib::calibrate({samples()[2]}, f, std::nullopt, 12.0, f);
        QCOMPARE(e.degree, 2);
    }

    void wrongCalibrationIsNeverAccepted() {
        // 1000 simulated measurements, each with its own noise and cosmic rays: the old CCl4-only cubic is the
        // calibration in use, ethanol is matched against it. Usually 2 or 3 of the 8 bands are found: the cubic
        // decides whether the band at 1096 falls inside the window. Cosmic rays add one now and then (4 or more bands
        // in about 1 of 100). It must be refused every time: too few bands, a strong band missing, or residuals of
        // the new fit above the limit (rules a and d of the calibration page).
        const calib::ShiftFn f = factory();
        SimCora sim(defaultCalibration(), [](const QString&) {}, 1e7, uint64_t(7));
        sim.connect();
        sim.initialize();
        sim.selectChannel(532);
        sim.closeCompartment();
        const auto measure = [&](const QString& name) {
            sim.setSample(name);
            sim.pressArm();
            AcquireOptions o;
            o.averages = 5;                                             // as on the calibration page
            const Spectrum sp = sim.acquire(o);
            Vec y(sp.signal.size());
            for (size_t i = 0; i < y.size(); ++i) y[i] = sp.signal[i] - sp.background[i];
            return y;
        };
        int four = 0, accepted = 0;
        for (int k = 0; k < 1000; ++k) {
            const auto ccl4 = calib::match(calib::findPeaks(measure("carbon tetrachloride")), f, "carbon tetrachloride");
            const Poly cubic = calib::fit(ccl4, 3).poly;
            const auto m = calib::match(calib::findPeaks(measure("ethanol")), [&](double p) { return cubic(p); }, "ethanol");
            int strong = 0;
            Vec px;
            for (const calib::Match& b : m) {
                strong += b.strength >= standards::S;
                px.push_back(b.pixel);
            }
            four += m.size() >= 4;
            if (m.size() >= 6 && strong == 4 && calib::fit(m, calib::autoDegree(px, 2048), f, 2048).rms <= 3.0) ++accepted;
        }
        QCOMPARE(accepted, 0);
        QVERIFY2(four <= 25, qPrintable(QString::number(four)));
    }

    void saveAndLoad() {
        const calib::Result r = calib::calibrate(samples(), factory());
        QTemporaryDir dir;
        const QString path = calib::save(r, 532, "99002169", dir.filePath("sub/cal.json"));
        QFile f(path);
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QJsonObject a = QJsonDocument::fromJson(f.readAll()).object();
        QFile pf(golden::path(g["saved"].toString()));
        QVERIFY(pf.open(QIODevice::ReadOnly));
        const QJsonObject e = QJsonDocument::fromJson(pf.readAll()).object();
        QCOMPARE(a.keys(), e.keys());                                   // same structure as Python's save()
        CHECK_MSG(comparePoly(polyFrom(a["poly"].toObject()), e["poly"].toObject(), 1e-9));
        QCOMPARE(a["poly"].toObject().keys(), e["poly"].toObject().keys());
        QCOMPARE(a["channel"].toInt(), 532);
        QCOMPARE(a["serial"].toString(), QString("99002169"));
        QCOMPARE(a["standards"], e["standards"]);
        QCOMPARE(a["degree"], e["degree"]);
        QCOMPARE(a["residuals"].toArray().size(), e["residuals"].toArray().size());
        QCOMPARE(a["residuals"].toArray()[0].toArray().size(), 3);
        const QJsonArray am = a["matches"].toArray(), em = e["matches"].toArray();
        QCOMPARE(am.size(), em.size());
        for (int i = 0; i < am.size(); ++i) {
            QCOMPARE(am[i].toArray()[0], em[i].toArray()[0]);
            CHECK_MSG(compareMatches(matchesFrom(am[i].toArray()[1].toArray()), em[i].toArray()[1].toArray(), 1e-12));
        }
        // the (temporary) loader reads both the C++ and the Python file
        for (const QString& p : {path, golden::path(g["saved"].toString())}) {
            const auto u = calib::load(532, "99002169", p);
            QVERIFY(u.has_value());
            COMPARE_NUM(u->rms, r.rms, 0, 1e-9, "loaded rms");
            QCOMPARE(u->standards, r.standards);
            COMPARE_NUM((u->poly)(1000.0), r.poly(1000.0), 1e-9, 0, "loaded poly");
        }
        QVERIFY(!calib::load(532, "none", dir.filePath("missing.json")));
        // default location: $XDG_CONFIG_HOME/libreraman/calibration_<serial>_<channel>.json
        const QByteArray old = qgetenv("XDG_CONFIG_HOME");
        qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
        QCOMPARE(calib::configDir(), dir.path() + "/libreraman");
        const QString def = calib::save(r, 1064, "SN1");
        QCOMPARE(QFileInfo(def).fileName(), QString("calibration_SN1_1064.json"));
        QVERIFY(calib::load(1064, "SN1").has_value());
        if (old.isEmpty()) qunsetenv("XDG_CONFIG_HOME");
        else qputenv("XDG_CONFIG_HOME", old);
    }

    // Cosmic rays in single scans must not move a band of the calibration; without rays the mean stays as it is, also
    // when the scans differ in brightness.
    void raysInScans() {
        const SimData& d = simulatorData();
        const QString name = "chloroform";
        const auto it = std::find_if(d.samples.begin(), d.samples.end(), [&](const auto& s) { return s.first == name; });
        QVERIFY(it != d.samples.end());
        const ChannelCal& ch = defaultCalibration().channels.at(532);
        const calib::ShiftFn shift = [&](double p) { return ch.shift(p); };
        std::mt19937_64 rng(11);
        std::normal_distribution<double> normal(0, 1);
        const auto scans = [&](double drift) {
            std::vector<Vec> f;
            for (int j = 0; j < 5; ++j) {
                Vec y(d.darkOffset.size());
                const double g = 1 + drift * normal(rng);
                for (size_t i = 0; i < y.size(); ++i) {
                    y[i] = d.darkOffset[i] + d.darkRate[i] + g * it->second[i];
                    y[i] += normal(rng) * std::sqrt(std::max(y[i], 1.0) + 64);
                }
                f.push_back(std::move(y));
            }
            return f;
        };
        const auto largest = [&](const Vec& a, const Vec& b) {      // largest move of a band, cm-1; 1000: another set
            const auto ma = calib::match(calib::findPeaks(a), shift, name), mb = calib::match(calib::findPeaks(b), shift, name);
            if (ma.size() != mb.size() || ma.empty()) return 1000.0;
            double e = 0;
            for (size_t i = 0; i < ma.size(); ++i)
                e = std::max(e, ma[i].reference != mb[i].reference ? 1000.0
                                                                   : std::abs(shift(ma[i].pixel) - shift(mb[i].pixel)));
            return e;
        };
        for (double drift : {0.0, 0.01, 0.03})
            for (int k = 0; k < 10; ++k) {
                const auto f = scans(drift);
                QVERIFY(largest(meanFrames(f), processing::meanWithoutRays(f)) < 0.05);
            }
        const auto ref = calib::match(calib::findPeaks(it->second), shift, name);
        int moved = 0;
        for (const auto& m : ref) {                                 // a ray beside each band in turn
            auto f = scans(0.01);
            const Vec clean = meanFrames(f);
            const size_t at = size_t(m.pixel) + 4;
            f[2][at] += 12000;
            f[2][at + 1] += 12000;
            moved += largest(clean, meanFrames(f)) > 1;
            QVERIFY2(largest(clean, processing::meanWithoutRays(f)) < 0.5, qPrintable(QString::number(m.reference)));
        }
        QVERIFY(moved > 0);                                         // the rays do harm in the plain mean
        const auto f = scans(0);
        QCOMPARE(processing::meanWithoutRays({f[0], f[1]}), meanFrames({f[0], f[1]}));
    }

    // Real signal is never changed: without a clear ray the result is the plain mean bit for bit; a ray changes only its
    // own pixels (3 at most), back to what the scans had without it.
    void raysNeverTouchBands_data() {
        QTest::addColumn<int>("pixels");
        QTest::addColumn<std::vector<double>>("gain");       // of the bands, scan by scan
        QTest::addColumn<std::vector<double>>("bleach");     // of the sloping background
        QTest::addColumn<double>("height");
        QTest::addColumn<double>("width");                   // Gaussian sigma, pixels
        QTest::addColumn<double>("moved");                   // scan 1 shifted by this many pixels
        QTest::addColumn<double>("slope");
        QTest::addColumn<bool>("hot");
        QTest::addColumn<int>("scan");                       // the scan that is hit, ...
        QTest::addColumn<int>("at");                         // ... pixels from the band
        QTest::addColumn<double>("ray");
        using V = std::vector<double>;
        const V one5(5, 1.0), one3(3, 1.0);
        QTest::newRow("saturated, one weak scan") << 2048 << V{0.6, 1, 1, 1, 1} << one5 << 150000. << 6. << 0. << 0. << false << 2 << 40 << 9000.;
        QTest::newRow("ray in the dimmest scan") << 2048 << V{0.5, 1, 1.5} << one3 << 20000. << 6. << 0. << 0. << false << 0 << 0 << 40000.;
        QTest::newRow("narrow band, one bright scan") << 2048 << V{1, 1, 1.2, 1, 1} << one5 << 40000. << 1.3 << 0. << 0. << false << 1 << 0 << 24000.;
        QTest::newRow("narrow band, one very bright scan") << 2048 << V{1, 1, 1.5, 1, 1} << one5 << 40000. << 1.3 << 0. << 0. << false << 1 << 14 << 6000.;
        QTest::newRow("many saturated pixels, drift") << 2048 << V{0.85, 0.92, 1, 1.08, 1.15} << one5 << 150000. << 12. << 0. << 0. << false << 4 << 50 << 9000.;
        QTest::newRow("hot pixels, one weak scan") << 2048 << V{0.5, 1, 1, 1, 1} << one5 << 30000. << 5. << 0. << 0. << true << 3 << 1 << 20000.;
        QTest::newRow("hot pixels, one bright scan") << 2048 << V{1.4, 1, 1, 1, 1} << one5 << 20000. << 5. << 0. << 0. << true << 3 << 1 << 20000.;
        QTest::newRow("256 pixels") << 256 << V{1, 0.97, 1.04} << one3 << 10000. << 3. << 0. << 0. << false << 0 << 0 << 20000.;
        QTest::newRow("bleaching background") << 2048 << one5 << V{1.5, 1.05, 1, 0.98, 0.97} << 5000. << 4. << 0. << 9500. << false << 0 << 0 << 9000.;
        QTest::newRow("one scan shifted") << 2048 << one5 << one5 << 40000. << 2.5 << 0.3 << 0. << false << 3 << 14 << 12000.;
    }
    void raysNeverTouchBands() {
        QFETCH(int, pixels);
        QFETCH(std::vector<double>, gain);
        QFETCH(std::vector<double>, bleach);
        QFETCH(double, height);
        QFETCH(double, width);
        QFETCH(double, moved);
        QFETCH(double, slope);
        QFETCH(bool, hot);
        QFETCH(int, scan);
        QFETCH(int, at);
        QFETCH(double, ray);
        std::mt19937_64 rng(3);
        std::normal_distribution<double> normal(0, 1);
        for (int turn = 0; turn < 20; ++turn) {
            const double band = pixels * 0.4 + 0.05 * turn;
            std::vector<Vec> f;
            for (size_t j = 0; j < gain.size(); ++j) {
                Vec y(static_cast<size_t>(pixels));
                for (int i = 0; i < pixels; ++i) {
                    const auto line = [&](double c, double h) {
                        const double z = (i - c - (j == 1 ? moved : 0.0)) / width;
                        return h * std::exp(-z * z / 2);
                    };
                    double v = 500 + bleach[j] * slope * i / pixels;
                    v += gain[j] * (line(band, height) + line(band + pixels * 0.3, 0.5 * height) + line(band - pixels * 0.2, 0.1 * height));
                    if (hot && (i % 97 == 5 || i == int(band) + 3 || i == int(band) + 9)) v += 15000;
                    y[size_t(i)] = std::clamp(std::round(v + normal(rng) * std::sqrt(v + 64)), 0.0, 65535.0);
                }
                f.push_back(std::move(y));
            }
            const Vec mean = meanFrames(f);
            QVERIFY(processing::meanWithoutRays(f) == mean);        // bit for bit
            const size_t hit = size_t(std::lround(band)) + size_t(at);
            f[size_t(scan)][hit] += ray;
            f[size_t(scan)][hit + 1] += ray / 2;
            if (f[size_t(scan)][hit] >= 65000) continue;
            const Vec out = processing::meanWithoutRays(f), with = meanFrames(f);
            for (size_t i = 0; i < out.size(); ++i)
                if (i < hit - 1 || i > hit + 2) QVERIFY(out[i] == with[i]);
            const double left = std::abs(out[hit] - mean[hit]) * double(f.size()) / ray;
            QVERIFY2(left < 0.2, qPrintable(QStringLiteral("turn %1: %2 of the ray left").arg(turn).arg(left)));
        }
    }

    // A saturated value is never replaced, not even where only one scan is saturated.
    void raysSaturated() {
        std::vector<Vec> f(5, Vec(500, 600.0));
        f[1][200] = 65535;
        QVERIFY(processing::meanWithoutRays(f) == meanFrames(f));
        f[1][200] = 30000;
        QCOMPARE(processing::meanWithoutRays(f)[200], 600.0);
    }

    void standards() {
        const QJsonObject s = golden::load("standards.json");
        const QJsonArray all = s["standards"].toArray();
        QCOMPARE(standards::all().size(), size_t(all.size()));
        for (int i = 0; i < all.size(); ++i) {
            const QJsonObject e = all[i].toObject();
            const standards::Standard& a = standards::all()[size_t(i)];
            QCOMPARE(a.name, e["name"].toString());
            QCOMPARE(a.kind, e["kind"].toString());
            QCOMPARE(a.source, e["source"].toString());
            QCOMPARE(a.note, e["note"].toString());
            QCOMPARE(QJsonArray::fromStringList(a.aka), e["aka"].toArray());
            const auto b = standards::bands(a.name);
            const QJsonArray eb = e["bands"].toArray();
            QCOMPARE(b.size(), size_t(eb.size()));
            for (size_t k = 0; k < b.size(); ++k) {
                const QJsonArray t = eb[int(k)].toArray();
                QCOMPARE(b[k].position, t[0].toDouble());
                QCOMPARE(b[k].strength, t[1].toInt());
                QCOMPARE(b[k].tolerance, t[2].toDouble());
            }
        }
        const QJsonObject f = s["find"].toObject();
        for (const QString& q : f.keys()) QCOMPARE(standards::find(q).name, f[q].toString());
        try {
            standards::find("unobtainium");
            QFAIL("no exception");
        } catch (const Error& e) {
            QCOMPARE(QString(e.what()), s["error"].toString());
        }
    }
};

QTEST_GUILESS_MAIN(TestCalibrate)
#include "test_calibrate.moc"
