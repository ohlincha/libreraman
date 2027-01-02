// Intensity (instrument-response) correction: reference curves, computing the correction, storage.
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>
#include <QJsonObject>
#include <QJsonDocument>
#include <cmath>
#include <random>

#include "core/calibration.h"
#include "core/errors.h"
#include "core/response.h"

using namespace lr;

namespace {

Vec axis() {                                   // 2048 points, -660..4190 cm-1, ascending (like the 532 nm channel)
    Vec x(2048);
    for (size_t i = 0; i < x.size(); ++i) x[i] = -660.0 + 4850.0 * double(i) / 2047.0;
    return x;
}

// A plausible instrument response: filter edge at 135 cm-1, a broad maximum, falling sensitivity in the red.
double instrumentResponse(double s) {
    const double edge = 1.0 / (1.0 + std::exp(-(s - 135.0) / 8.0));
    return edge * (0.4 + std::exp(-0.5 * std::pow((s - 1200.0) / 1300.0, 2))) * (1.0 - 0.15 * std::sin(s / 700.0));
}

Vec measure(const Vec& x, const Vec& truth, double scale, unsigned seed, double noise = 20.0) {
    std::mt19937 g(seed);
    std::normal_distribution<double> n(0.0, noise > 0 ? noise : 1.0);   // (a width of 0 is not allowed: no noise then)
    Vec y(x.size());
    for (size_t i = 0; i < x.size(); ++i)
        y[i] = (std::isfinite(truth[i]) ? truth[i] : 0.0) * instrumentResponse(x[i]) * scale + (noise > 0 ? n(g) : 0.0);
    return y;
}

}  // namespace

class TestResponse : public QObject {
    Q_OBJECT
    QTemporaryDir m_dir;

private slots:
    void initTestCase() {
        QVERIFY(m_dir.isValid());
        qputenv("XDG_CONFIG_HOME", m_dir.path().toUtf8());
    }

    // SRM 2242 (532 nm) certificate, Table 1 (revision of 22 October 2013): I = sum A_k shift^k, 150-4000 cm-1.
    // Worked example: I(1000) = 0.037014 + 0.122531 - 0.0421311 + 0.219705 - 0.0904836 + 0.00976795 = 0.25640325.
    void srmCoefficientsAreTheCertificate() {
        const double a[6] = {0.037014, 1.22531e-4, -4.21311e-8, 2.19705e-10, -9.04836e-14, 9.76795e-18};
        auto cert = [&](double v) {
            double s = 0, p = 1;
            for (double c : a) { s += c * p; p *= v; }
            return s;
        };
        response::Reference r;
        const Vec v = r.curve({100.0, 150.0, 1000.0, 3000.0, 4000.0, 4100.0}, 532.1);
        QVERIFY(std::isnan(v[0]) && std::isnan(v[5]));            // outside the certified 150-4000 cm-1
        for (size_t i = 1; i < 5; ++i)
            QVERIFY2(std::abs(v[i] - cert(std::vector<double>{100, 150, 1000, 3000, 4000, 4100}[i])) < 1e-12,
                     qPrintable(QString::number(i)));
        QVERIFY(std::abs(v[2] - 0.25640325) < 1e-9);
        QVERIFY(std::abs(v[3] - 1.00190235) < 1e-8);
        // the vendor's NIST_Coeff_00..05 are SRM 2241's (785 nm glass): A0 = 9.71937e-2, A1 = 2.28325e-4, ...;
        // a 532 nm SRM 2242 correction must not use them (their 3000/1000 ratio is 2.47, the certificate's 3.91)
        const ChannelCal& c = defaultCalibration().channels.at(532);
        QCOMPARE(c.nist_coeff.size(), size_t(6));
        QCOMPARE(c.nist_coeff[0], 0.0971937);
        QVERIFY(std::abs(c.nist_coeff[0] - r.srm2242()[0]) > 0.05);
    }

    void blackbodyShape() {
        response::Reference r;
        r.kind = response::Reference::Kind::Blackbody;
        r.temperatureK = 2856;
        QCOMPARE(r.label(), QStringLiteral("blackbody 2856 K"));
        // 532 nm excitation, Stokes side = red: a 2856 K lamp gets brighter towards the red up to ~1 um
        const Vec v = r.curve({200.0, 1500.0, 3000.0}, 532.1);
        QVERIFY(v[0] < v[1] && v[1] < v[2]);
        r.temperatureK = 1e6;                                      // Rayleigh-Jeans: ~ v (photons per wavenumber)
        const Vec w = r.curve({0.0, 1000.0}, 500.0);               // v = 20000 and 19000 cm-1
        QVERIFY(std::abs(w[1] / w[0] - 0.95) < 0.01);
    }

    // With a known reference, the correction recovers the true curve and removes the instrument from a sample.
    void recoversTheTrueCurve() {
        const Vec x = axis();
        for (const auto kind : {response::Reference::Kind::Srm2242, response::Reference::Kind::Srm2242a,
                                response::Reference::Kind::Blackbody}) {
            response::Reference ref;
            ref.kind = kind;
            const Vec truth = ref.curve(x, 532.1);
            double tmax = 0;
            for (double t : truth) if (std::isfinite(t)) tmax = std::max(tmax, t);
            const Vec meas = measure(x, truth, 30000.0 / tmax, 7);
            const response::Response r = response::compute(x, meas, ref, 532.1, 40000);
            QVERIFY2(r.snr > 100, qPrintable(QString::number(r.snr)));
            QVERIFY(r.range[0] >= response::kMinShift);
            QVERIFY(r.range[1] > 3000);
            QVERIFY(r.warnings.isEmpty());
            // corrected reference / truth is constant over the valid range (within 2 %)
            const Vec corr = r.apply(x, meas);
            Vec q;
            for (size_t i = 0; i < x.size(); ++i)
                if (x[i] >= r.range[0] + 50 && x[i] <= r.range[1] - 50) q.push_back(corr[i] / truth[i]);
            std::sort(q.begin(), q.end());
            const double med = q[q.size() / 2];
            const double lo = q[q.size() / 50], hi = q[q.size() - 1 - q.size() / 50];   // 2nd/98th percentile
            QVERIFY2(lo > 0.97 * med && hi < 1.03 * med, qPrintable(ref.label()));
        }
        // a sample with two equal bands far apart: equal again after correction
        response::Reference ref;
        const Vec meas = measure(x, ref.curve(x, 532.1), 1e5, 3);
        const response::Response r = response::compute(x, meas, ref, 532.1);
        Vec band(x.size());
        for (size_t i = 0; i < x.size(); ++i)
            band[i] = 1000 * (std::exp(-0.5 * std::pow((x[i] - 500) / 8, 2)) + std::exp(-0.5 * std::pow((x[i] - 2900) / 8, 2)))
                      * instrumentResponse(x[i]);
        const Vec c = r.apply(x, band);
        auto peak = [&](const Vec& y, double at) {
            double m = 0;
            for (size_t i = 0; i < x.size(); ++i) if (std::abs(x[i] - at) < 20) m = std::max(m, y[i]);
            return m;
        };
        QVERIFY(std::abs(peak(band, 500) / peak(band, 2900) - 1) > 0.2);   // raw: unequal
        QVERIFY2(std::abs(peak(c, 500) / peak(c, 2900) - 1) < 0.03, qPrintable(QString::number(peak(c, 500) / peak(c, 2900))));
        // constant outside the valid range
        const Vec f = r.factorAt({-500.0, r.range[0], 4500.0, r.range[1]});
        QCOMPARE(f[0], f[1]);
        QCOMPARE(f[2], f[3]);
    }

    void refusesBadReferences() {
        const Vec x = axis();
        response::Reference ref;
        const Vec truth = ref.curve(x, 532.1);
        QVERIFY(golden_throws([&] { response::compute(x, measure(x, truth, 1e5, 1), ref, 532.1, 65535); }));  // saturated
        QVERIFY(golden_throws([&] { response::compute(x, measure(x, truth, 50, 1), ref, 532.1); }));          // weak
        QVERIFY(golden_throws([&] { response::compute(x, Vec(x.size(), 0.0), ref, 532.1); }));                // no signal
        QVERIFY(golden_throws([&] { response::compute({1, 2, 3}, {1, 2, 3}, ref, 532.1); }));                 // short
    }

    void tableReference() {
        const QString p = m_dir.filePath("cert.csv");
        QFile f(p);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("# certificate\nshift;intensity\n2000;3\n200;1\n1000;2\n");
        f.close();
        const response::Reference r = response::readTable(p);
        QCOMPARE(r.label(), QStringLiteral("table cert.csv"));
        const Vec v = r.curve({100, 200, 600, 1500, 2000, 2500}, 532.1);
        QVERIFY(std::isnan(v[0]) && std::isnan(v[5]));
        QCOMPARE(v[1], 1.0);
        QCOMPARE(v[2], 1.5);
        QCOMPARE(v[3], 2.5);
        QVERIFY(golden_throws([&] { response::readTable(m_dir.filePath("missing.csv")); }));
    }

    // 01-02 check: decimal commas (old: "200,5;1,5" read as x 200, y 5), tables in nm (old: nm read as cm-1), pixels
    void tableFormats() {
        auto put = [&](const QString& name, const QByteArray& text) {
            QFile f(m_dir.filePath(name));
            if (f.open(QIODevice::WriteOnly)) f.write(text);
            return m_dir.filePath(name);
        };
        const response::Reference semi = response::readTable(put("semi.csv", "shift;intensity\n200,5;1,5\n1000;2,25\n2000,0;3\n"));
        QCOMPARE(semi.tableShift, (Vec{200.5, 1000, 2000}));
        QCOMPARE(semi.tableValue, (Vec{1.5, 2.25, 3}));
        const response::Reference tab = response::readTable(put("tab.txt", "200,5\t1,5\n1000\t2,25\n"));
        QCOMPARE(tab.tableShift, (Vec{200.5, 1000}));
        QCOMPARE(tab.tableValue, (Vec{1.5, 2.25}));
        const response::Reference blanks = response::readTable(put("blanks.txt", "200,5 1,5\n1000 2,25\n"));
        QCOMPARE(blanks.tableValue, (Vec{1.5, 2.25}));
        const response::Reference plain = response::readTable(put("plain.csv", "200.5,1.5\n1000,2.25\n"));   // as before
        QCOMPARE(plain.tableShift, (Vec{200.5, 1000}));
        QCOMPARE(plain.tableValue, (Vec{1.5, 2.25}));

        // nm: kept as wavelength, converted with the laser line in curve(); compute() refuses without a laser
        const double laser = 532.0, v0 = 1e7 / laser;
        const double l200 = 1e7 / (v0 - 200), l2000 = 1e7 / (v0 - 2000);
        const QByteArray nmText = "Wavelength (nm),relative intensity\n" + QByteArray::number(l200, 'g', 17) + ",1\n" +
                                  QByteArray::number(l2000, 'g', 17) + ",3\n";
        const response::Reference nm = response::readTable(put("nm.csv", nmText));
        QVERIFY(nm.tableNm);
        const Vec c = nm.curve({100, 200, 2000, 2500}, laser);
        QVERIFY(std::isnan(c[0]) && std::isnan(c[3]));
        QVERIFY(std::abs(c[1] - 1) < 1e-6 && std::abs(c[2] - 3) < 1e-6);
        QVERIFY(std::isnan(nm.curve({200}, 0)[0]));
        const Vec x = axis();
        try {
            response::compute(x, Vec(x.size(), 100.0), nm, 0);
            QFAIL("not refused");
        } catch (const Error& e) {
            QVERIFY(QString::fromUtf8(e.what()).contains("laser"));
        }
        // µm as nm; cm-1 headers stay shifts; pixels refused
        const response::Reference um = response::readTable(put("um.csv", "wavelength (um),I\n0.538,1\n0.6,2\n"));
        QVERIFY(um.tableNm);
        QVERIFY(std::abs(um.tableShift[0] - 538) < 1e-9 && std::abs(um.tableShift[1] - 600) < 1e-9);
        QVERIFY(!response::readTable(put("cm.csv", "Raman shift (cm-1),I\n200,1\n300,2\n")).tableNm);
        QVERIFY(golden_throws([&] { response::readTable(put("px.csv", "Pixel,I\n1,1\n2,2\n")); }));
    }

    // review 01-02: headings read with CSV quoting, a "#" heading line is a heading, pixels in every spelling
    void tableHeadings() {
        auto put = [&](const QString& name, const QByteArray& text) {
            QFile f(m_dir.filePath(name));
            if (f.open(QIODevice::WriteOnly)) f.write(text);
            return m_dir.filePath(name);
        };
        for (const QByteArray& h : {QByteArray("\"Pixel\",\"Intensity\""), QByteArray("Pixels;I"), QByteArray("Pixel #\tI"),
                                    QByteArray("CCD pixel,I"), QByteArray("px,I"), QByteArray("# Pixel number, counts"),
                                    QByteArray("pixel_no I")}) {
            try {
                response::readTable(put("pix.csv", h + "\n200,1\n300,2\n"));
                QFAIL(h.constData());
            } catch (const Error& e) {
                QVERIFY2(QString::fromUtf8(e.what()).contains("pixel"), h.constData());
            }
        }
        QVERIFY(response::readTable(put("hash.csv", "# Wavelength (nm)\n540,1\n600,2\n")).tableNm);
        QVERIFY(response::readTable(put("qnm.csv", "\"Wavelength (nm)\",\"I\"\n540,1\n600,2\n")).tableNm);
        // a "key: value" comment is not the heading; the heading above it still is
        QVERIFY(response::readTable(put("kv.csv", "Wavelength (nm),I\n# Laser: 532 nm\n540,1\n600,2\n")).tableNm);
        QVERIFY(!response::readTable(put("shift.csv", "# created: 2027-01-01\n200,1\n300,2\n")).tableNm);
        // agy: a later comment does not replace the heading; quoted rows; a shift heading that mentions um elsewhere
        QVERIFY(response::readTable(put("cmt.csv", "Wavelength (nm),Intensity\n# calibration run 2026-01-01\n540,0.85\n550,0.92\n")).tableNm);
        QVERIFY_THROWS_EXCEPTION(Error, response::readTable(put("pixc.csv", "Pixel,Intensity\n# run 1\n0,0.5\n1,0.6\n")));
        const auto q = response::readTable(put("qrows.csv", "\"Wavelength (nm)\",\"Intensity\"\n\"540,5\",\"0,85\"\n\"550,0\",\"0,92\"\n"));
        QVERIFY(q.tableNm && q.tableShift.size() == 2 && std::abs(q.tableShift[0] - 540.5) < 1e-9 && std::abs(q.tableValue[0] - 0.85) < 1e-9);
        QCOMPARE(int(response::readTable(put("qshift.csv", "\"Shift (cm-1)\",\"Intensity\"\n\"150.0\",\"0.85\"\n\"200.0\",\"0.92\"\n")).tableShift.size()), 2);
        const auto spot = response::readTable(put("spot.csv", "\"Raman shift (cm-1, 10 um spot)\",Intensity\n150,0.5\n200,0.8\n"));
        QVERIFY(!spot.tableNm && spot.tableShift.front() == 150);
    }

    void storage() {
        const Vec x = axis();
        response::Reference ref;
        response::Response r = response::compute(x, measure(x, ref.curve(x, 532.1), 1e5, 5), ref, 532.1);
        r.serial = "TEST1";
        r.channel = 532;
        QVERIFY(!response::active("TEST1", 532));
        const QString hist = response::accept(r);
        QVERIFY(QFile::exists(hist));
        QVERIFY(QFile::exists(response::activePath("TEST1", 532)));
        const auto a = response::active("TEST1", 532);
        QVERIFY(a);
        QCOMPARE(a->reference, QStringLiteral("NIST SRM 2242"));
        QCOMPARE(a->factor.size(), r.factor.size());
        QCOMPARE(a->range[0], r.range[0]);
        QCOMPARE(a->factorAt({1000})[0], r.factorAt({1000})[0]);
        QVERIFY(response::active("TEST1", 532) == a);              // cached
        QVERIFY(response::remove("TEST1", 532));
        QVERIFY(!response::active("TEST1", 532));
        QVERIFY(QFile::exists(hist));                              // history kept
        QVERIFY(!response::remove("TEST1", 532));
    }

    // a correction saved before 0.7.14 was made with SRM 2241's polynomial under the name "NIST SRM 2242": loading it
    // converts it to what the certified curve gives (codex)
    void oldSrm2242FileIsConverted() {
        const Vec x = axis();
        response::Reference cert, wrong;
        wrong.coeff = {0.0971937, 0.228325, -0.0586762, 0.216023, -0.0977171, 0.0115596};
        const Vec meas = measure(x, cert.curve(x, 532.1), 1e5, 5);
        const response::Response good = response::compute(x, meas, cert, 532.1);
        response::Response old = response::compute(x, meas, wrong, 532.1);
        const QString p = m_dir.filePath("old2242.json");
        response::save(old, p);
        QFile f(p);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
        f.close();
        QVERIFY(o.contains("srm2242_curve"));
        o.remove("srm2242_curve");
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(QJsonDocument(o).toJson());
        f.close();
        const auto conv = response::loadFile(p);
        QVERIFY(conv);
        for (double s : {500.0, 1000.0, 2000.0, 3000.0})
            QVERIFY2(std::abs(conv->factorAt({s})[0] / good.factorAt({s})[0] - 1) < 1e-9, qPrintable(QString::number(s)));
        QVERIFY(conv->warnings.join(' ').contains("converted"));
        response::save(good, m_dir.filePath("good2242.json"));
        const auto g = response::loadFile(m_dir.filePath("good2242.json"));
        QVERIFY(g && std::abs(g->factorAt({3000})[0] / good.factorAt({3000})[0] - 1) < 1e-12);
    }

    // SRM 2242a (532 nm) certificate, issue date 20 June 2025: Equation 1 with the Table 1 mean values, certified
    // 150-4000 cm-1. Expected values: NIST's "SRM 2242a certified log normal calculations" spreadsheet, column CERT.
    void srm2242aIsTheCertificate() {
        response::Reference r;
        r.kind = response::Reference::Kind::Srm2242a;
        QCOMPARE(r.label(), QStringLiteral("NIST SRM 2242a"));
        const Vec v = r.curve({100.0, 150.0, 1000.0, 3000.0, 4000.0, 4100.0}, 532.1);
        QVERIFY(std::isnan(v[0]) && std::isnan(v[5]));            // outside the certified 150-4000 cm-1
        QVERIFY(std::abs(v[1] - 5.5906463641295631e-2) < 1e-12);
        QVERIFY(std::abs(v[2] - 0.25916420115162275) < 1e-12);
        QVERIFY(std::abs(v[3] - 0.99895869658932446) < 1e-12);
        QVERIFY(std::abs(v[4] - 0.75224485269848806) < 1e-12);
        // not the SRM 2242 polynomial (the two certified shapes differ by up to ~1.5 %, e.g. 1000 cm-1: 0.2592 vs 0.2564)
        response::Reference old;
        QVERIFY(std::abs(old.curve({1000.0}, 532.1)[0] - v[2]) > 0.002);
    }

    // A glass measured as SRM 2242a with the 2242a curve chosen: a flat true spectrum measured on the same instrument
    // is corrected back to flat over the valid range.
    void srm2242aCorrectsFlatSpectrum() {
        const Vec x = axis();
        response::Reference ref;
        ref.kind = response::Reference::Kind::Srm2242a;
        const Vec glass = measure(x, ref.curve(x, 532.1), 30000.0, 11);
        const response::Response r = response::compute(x, glass, ref, 532.1, 40000);
        QCOMPARE(r.reference, QStringLiteral("NIST SRM 2242a"));
        QVERIFY(r.range[0] >= 150 && r.range[1] <= 4000 && r.range[1] > 3500);
        const Vec flat = measure(x, Vec(x.size(), 1.0), 20000.0, 12, 0.0);
        const Vec c = r.apply(x, flat);
        Vec q;
        for (size_t i = 0; i < x.size(); ++i)
            if (x[i] >= r.range[0] + 50 && x[i] <= r.range[1] - 50) q.push_back(c[i]);
        std::sort(q.begin(), q.end());
        const double med = q[q.size() / 2];
        const double lo = q[q.size() / 50], hi = q[q.size() - 1 - q.size() / 50];   // 2nd/98th percentile
        QVERIFY2(lo > 0.98 * med && hi < 1.02 * med, qPrintable(QStringLiteral("%1 %2").arg(lo / med).arg(hi / med)));
        // saved and loaded: the glass is named, nothing converted
        const QString p = m_dir.filePath("srm2242a.json");
        response::save(r, p);
        QFile f(p);
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
        QCOMPARE(o["reference"].toString(), QStringLiteral("NIST SRM 2242a"));
        QVERIFY(o["srm2242_curve"].toString().contains("2242a"));
        const auto l = response::loadFile(p);
        QVERIFY(l && l->warnings.isEmpty() && l->reference == QStringLiteral("NIST SRM 2242a"));
        for (double s : {300.0, 1500.0, 3500.0}) QCOMPARE(l->factorAt({s})[0], r.factorAt({s})[0]);
        QVERIFY(l->summary().startsWith(QStringLiteral("NIST SRM 2242a, ")));
    }

    // a file written by 0.7.14 (SRM 2242, "srm2242_curve": "certificate 2013") loads exactly as before
    void file0714LoadsUnchanged() {
        const QString p = m_dir.filePath("v0714.json");
        QFile f(p);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(R"({"kind": "intensity response", "serial": "TEST2", "channel": 532, "date": "2027-01-01 12:00",
            "reference": "NIST SRM 2242", "laser_nm": 532.1, "range": [200, 3000], "exposure_s": 1, "averages": 1,
            "source": "", "snr": 500, "dynamic": 3, "warnings": [], "shift": [100, 200, 1000, 3000, 4000],
            "factor": [1.5, 1.5, 1.0, 0.5, 0.5], "srm2242_curve": "certificate 2013"})");
        f.close();
        const auto l = response::loadFile(p);
        QVERIFY(l);
        QCOMPARE(l->reference, QStringLiteral("NIST SRM 2242"));
        QVERIFY(l->warnings.isEmpty());
        QCOMPARE(l->factor, (Vec{1.5, 1.5, 1.0, 0.5, 0.5}));
        QCOMPARE(l->factorAt({600.0})[0], 1.25);
        QCOMPARE(l->dynamic, 3.0);
    }

private:
    template <class F> static bool golden_throws(F f) {
        try {
            f();
        } catch (const Error&) {
            return true;
        }
        return false;
    }
};

QTEST_MAIN(TestResponse)
#include "test_response.moc"
