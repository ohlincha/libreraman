// Golden tests for core/peaks (Python: peaks.py), data from golden/peaks.json.
//
// Tolerances:
//  * noise level, pick(), profiles: 1e-9 relative (same arithmetic; Savitzky-Golay coefficients from a
//    different least-squares solver).
//  * Faddeeva function: 1e-13 relative to |w| against scipy.special.wofz (TOMS 680, ~14 digits).
//  * fit(): scipy's least_squares (TRF) stops at ftol = xtol = 1e-8, the C++ fit iterates to the
//    constrained minimum, so parameters agree to a small fraction of their standard error:
//    |delta| <= 0.01 * stderr + 1e-8 |value| (observed: < 2e-4 * stderr); standard errors 1 %, eta 0.01,
//    areas 1e-4 relative + 0.02 * error-derived spread, R^2 1e-8, RMS 1e-6 relative, model and
//    component curves 1e-4 of the model's maximum.
#include <array>
#include <random>
#include <QJsonArray>
#include <QJsonObject>
#include <QtTest>

#include "core/errors.h"
#include "core/peaks.h"
#include "core/processing.h"
#include "golden_util.h"

using namespace lr;

namespace {

peaks::Peak peakFrom(const QJsonObject& o) {
    peaks::Peak p;
    p.position = o["position"].toDouble();
    p.height = o["height"].toDouble();
    p.fwhm = o["fwhm"].toDouble(NAN);                    // null: a neighbour makes it unreadable
    p.area = o["area"].toDouble(NAN);
    p.width = o["width"].toDouble(NAN);
    p.overlap = o["overlap"].toDouble(NAN);
    p.snr = o["snr"].toDouble();
    p.shoulder = o["shoulder"].toBool();
    return p;
}

QString comparePeaks(const std::vector<peaks::Peak>& a, const QJsonArray& e, double rtol) {
    if (a.size() != size_t(e.size())) return QString("%1 peaks, expected %2").arg(a.size()).arg(e.size());
    for (size_t i = 0; i < a.size(); ++i) {
        const peaks::Peak p = peakFrom(e[int(i)].toObject());
        const double av[] = {a[i].position, a[i].height, a[i].fwhm, a[i].area, a[i].snr, a[i].width, a[i].overlap};
        const double ev[] = {p.position, p.height, p.fwhm, p.area, p.snr, p.width, p.overlap};
        for (int k = 0; k < 7; ++k)
            if (std::isnan(av[k]) != std::isnan(ev[k]) || (!std::isnan(av[k]) && !golden::close(av[k], ev[k], 1e-12, rtol)))
                return QString("peak %1 field %2: %3 vs %4").arg(i).arg(k).arg(av[k], 0, 'g', 17).arg(ev[k], 0, 'g', 17);
        if (a[i].shoulder != p.shoulder) return QString("peak %1: shoulder flag").arg(i);
    }
    return {};
}

}  // namespace

namespace {

// Synthetic bands on a slope with a fixed noise pattern; the widths must come back with every shape that can
// describe them, whatever start widths the overlapped picks give.
struct Band { double x0, h, w; };
std::pair<Vec, Vec> synthetic(const std::vector<Band>& bands, double noise) {
    Vec xs, ys;
    quint32 state = 12345;
    auto uniform = [&] { state = state * 1664525u + 1013904223u; return (state >> 8) / 16777216.0; };
    for (double v = 100; v < 1900; v += 1.5) {
        double s = 20 + 0.02 * v, n = 0;
        for (const Band& b : bands) s += peaks::lorentz(v, b.h, b.x0, b.w);
        for (int i = 0; i < 12; ++i) n += uniform();
        xs.push_back(v);
        ys.push_back(s + noise * (n - 6));
    }
    return {xs, ys};
}
std::vector<peaks::Peak> guess(const std::vector<std::pair<double, double>>& posWidth) {
    std::vector<peaks::Peak> g;
    for (const auto& [pos, w] : posWidth) {
        peaks::Peak p;
        p.position = pos;
        p.fwhm = p.width = w;
        g.push_back(p);
    }
    return g;
}

}  // namespace

class TestPeaks : public QObject {
    Q_OBJECT
    QJsonObject g;
    Vec x, y;

private slots:
    void initTestCase() {
        g = golden::load("peaks.json");
        x = golden::vec(g["x"]);
        y = golden::vec(g["y"]);
    }

    void noiseLevel() {
        for (const QJsonValue& v : g["noise_level"].toArray()) {
            const QJsonObject c = v.toObject();
            const Vec in = c["y"].isString() ? y : golden::vec(c["y"]);
            COMPARE_NUM(peaks::noiseLevel(in), c["out"].toDouble(), 0.0, 1e-12, "noise level");
        }
    }

    void pick() {
        for (const QJsonValue& v : g["pick"].toArray()) {
            const QJsonObject c = v.toObject(), a = c["args"].toObject();
            const Vec in = c["input"].toString() == "shoulder" ? golden::vec(g["shoulder"]) : y;
            std::optional<double> xmin, xmax;
            if (a.contains("xmin")) xmin = a["xmin"].toDouble();
            if (a.contains("xmax")) xmax = a["xmax"].toDouble();
            const auto r = peaks::pick(x, in, a["snr"].toDouble(5.0), a["min_fwhm"].toDouble(2.0), a["shoulders"].toBool(),
                                       xmin, xmax);
            const QString msg = comparePeaks(r, c["peaks"].toArray(), 1e-9);
            QVERIFY2(msg.isEmpty(), qPrintable(msg));
        }
        bool sawShoulder = false;
        for (const QJsonValue& v : g["pick"].toArray().last().toObject()["peaks"].toArray())
            sawShoulder |= v.toObject()["shoulder"].toBool();
        QVERIFY(sawShoulder);
        QVERIFY(peaks::pick({1, 2, 3}, {1, 5, 1}).empty());
    }

    // Pairs with known widths: a FWHM that is shown is right, an unreadable one is empty with the neighbour's position.
    void overlappingPairs() {
        std::mt19937 rng(7);
        std::normal_distribution<double> gauss;
        Vec px;
        for (double v = 100; v < 1900; v += 1.5) px.push_back(v);
        auto noisy = [&](bool g2, const std::vector<std::array<double, 3>>& bands, double slope, double sigma) {
            Vec v;
            for (double t : px) {
                double s = slope * (t - 100) + sigma * gauss(rng);
                for (const auto& b : bands) s += g2 ? peaks::gauss(t, b[0], b[1], b[2]) : peaks::lorentz(t, b[0], b[1], b[2]);
                v.push_back(s);
            }
            return v;
        };
        int shown = 0, wrong = 0, empty = 0;
        double worst = 0;
        for (bool g2 : {false, true})
            for (double ratio : {1.0, 1.5, 2.0, 3.0, 5.0, 10.0})
                for (double sep : {0.5, 0.75, 1.0, 1.25, 1.5, 2.0, 2.5, 3.0})
                    for (double w : {12.0, 30.0})
                        for (double slope : {0.0, 0.2})
                            for (int t = 0; t < 3; ++t) {
                                const double p2 = 1000 + sep * w;
                                std::vector<peaks::Peak> pk;
                                for (const auto& p : peaks::pick(px, noisy(g2, {{1000, 1000, w}, {1000 / ratio, p2, w}}, slope, 5)))
                                    if (p.position > 1000 - w / 2 && p.position < p2 + w / 2 && p.width > w / 4) pk.push_back(p);
                                if (pk.size() < 2) continue;                  // one maximum: one band
                                for (const auto& p : pk) {
                                    QCOMPARE(std::isnan(p.fwhm), std::isnan(p.area));
                                    QCOMPARE(std::isnan(p.fwhm), !std::isnan(p.overlap));
                                    if (std::isnan(p.fwhm)) { ++empty; continue; }
                                    ++shown;
                                    worst = std::max(worst, std::abs(p.fwhm / w - 1));
                                    wrong += std::abs(p.fwhm / w - 1) > 0.15;
                                }
                            }
        qInfo("pairs: %d shown, %d over 15 %%, worst %.0f %%, %d empty", shown, wrong, 100 * worst, empty);
        QVERIFY(shown > 400 && empty > 300);
        QVERIFY2(wrong <= shown / 50 && worst < 0.3, "FWHM shown for overlapping peaks");
        // a peak that stands alone, also with a weak shoulder, keeps its numbers
        for (bool g2 : {false, true})
            for (double w : {8.0, 15.0, 40.0})
                for (double slope : {0.0, 0.3})
                    for (double weak : {0.0, 0.05, 0.1})
                        for (double sigma : {5.0, 50.0}) {
                            const auto all = peaks::pick(px, noisy(g2, {{1000, 1000, w}, {1000 * weak, 1000 + w, w}}, slope, sigma));
                            const auto it = std::max_element(all.begin(), all.end(), [](const auto& a, const auto& b) { return a.height < b.height; });
                            QVERIFY(it != all.end());
                            QVERIFY(std::isfinite(it->fwhm) && std::isfinite(it->area) && std::isnan(it->overlap));
                        }
        // two strong bands 26 cm-1 apart, FWHM 31: neither can be read, positions and heights stay
        std::vector<peaks::Peak> two;
        for (const auto& p : peaks::pick(px, noisy(false, {{800, 763, 31}, {780, 789, 31}}, 0, 3)))
            if (p.height > 500) two.push_back(p);
        QCOMPARE(int(two.size()), 2);
        QCOMPARE(two[0].overlap, two[1].position);
        QCOMPARE(two[1].overlap, two[0].position);
        QVERIFY(std::isnan(two[0].fwhm) && std::isnan(two[1].fwhm) && two[0].height > 900);
    }

    void pickSimulator() {
        const QJsonObject pg = golden::load("processing.json");
        const Vec sx = golden::vec(pg["x"]);
        for (const QJsonValue& v : g["pick_sim"].toArray()) {
            const QJsonObject c = v.toObject();
            processing::Settings st;
            st.baseline = "snip";
            st.despike = st.smooth = true;
            const Vec sy = processing::process(sx, golden::vec(pg["spectra"].toObject()[c["spectrum"].toString()]), st).first;
            const QString msg = comparePeaks(peaks::pick(sx, sy, 8, 2.0, false, 150.0), c["peaks"].toArray(), 1e-8);
            QVERIFY2(msg.isEmpty(), qPrintable(c["spectrum"].toString() + ": " + msg));
        }
    }

    void profiles() {
        const QJsonObject p = g["profiles"].toObject();
        const Vec xs = golden::vec(p["x"]);
        auto map = [&](auto f) {
            Vec out;
            for (double xv : xs) out.push_back(f(xv));
            return out;
        };
        COMPARE_VEC(map([](double t) { return peaks::lorentz(t, 2.0, 1.5, 7.0); }), golden::vec(p["lorentz"]), 1e-15, 1e-12, "lorentz");
        COMPARE_VEC(map([](double t) { return peaks::gauss(t, 2.0, 1.5, 7.0); }), golden::vec(p["gauss"]), 1e-15, 1e-12, "gauss");
        COMPARE_VEC(map([](double t) { return peaks::pvoigt(t, 2.0, 1.5, 7.0, 0.3); }), golden::vec(p["pvoigt"]), 1e-15, 1e-12, "pvoigt");
        COMPARE_VEC(map([](double t) { return peaks::voigt(t, 2.0, 1.5, 5.0, 3.0); }), golden::vec(p["voigt"]), 1e-13, 1e-11, "voigt");
        COMPARE_VEC(map([](double t) { return peaks::voigt(t, 1.0, 0.0, 8.0, 1e-4); }), golden::vec(p["voigt_narrow_l"]), 1e-13, 1e-9,
                    "voigt (gaussian limit)");
        COMPARE_VEC(map([](double t) { return peaks::voigt(t, 1.0, 0.0, 0.0, 6.0); }), golden::vec(p["voigt_narrow_g"]), 1e-13, 1e-9,
                    "voigt (lorentzian limit)");
        QCOMPARE(peaks::profiles(), (QStringList{"lorentz", "gauss", "pvoigt", "voigt", "bwf"}));
        QCOMPARE(peaks::profileParams("gauss"), 3);
        QCOMPARE(peaks::profileParams("voigt"), 4);
        QVERIFY(golden::throws<Error>([&] { peaks::profileParams("cauchy"); }));
        const double q[4] = {2.0, 0.0, 3.0, 0.25};
        COMPARE_NUM(*peaks::area("lorentz", q), M_PI * 3.0, 0.0, 1e-15, "lorentz area");
        QVERIFY(!peaks::area("voigt", q));
        COMPARE_NUM(peaks::profile("pvoigt", 1.0, q), peaks::pvoigt(1.0, 2.0, 0.0, 3.0, 0.25), 0.0, 1e-15, "profile()");
    }

    void faddeeva() {
        for (const QJsonValue& v : g["wofz"].toArray()) {
            const QJsonArray a = v.toArray();
            const std::complex<double> w = peaks::faddeeva({a[0].toDouble(), a[1].toDouble()});
            const std::complex<double> e(a[2].toDouble(), a[3].toDouble());
            QVERIFY2(std::abs(w - e) <= 1e-13 * std::abs(e),
                     qPrintable(QString("w(%1+%2i)").arg(a[0].toDouble()).arg(a[1].toDouble())));
        }
        // lower half plane and symmetry: w(-z) = 2 exp(-z^2) - w(z), w(-conj z) = conj w(z)
        const std::complex<double> z(1.3, 0.7);
        const auto a = peaks::faddeeva(-z), b = 2.0 * std::exp(-z * z) - peaks::faddeeva(z);
        QVERIFY(std::abs(a - b) < 1e-14);
        QVERIFY(std::abs(peaks::faddeeva(-std::conj(z)) - std::conj(peaks::faddeeva(z))) < 1e-15);
    }

    void fit() {
        int n = 0;
        for (const QJsonValue& v : g["fit"].toArray()) {
            const QJsonObject c = v.toObject(), e = c["result"].toObject();
            const QString shape = c["shape"].toString();
            const QJsonArray reg = c["region"].toArray();
            const std::pair<double, double> region{reg[0].toDouble(), reg[1].toDouble()};
            const bool fix = c["fix_positions"].toBool();
            peaks::FitResult r;
            const QJsonValue gs = c["guesses"];
            if (gs.isNull()) {
                r = peaks::fit(x, y, region, std::nullopt, shape, fix);
            } else if (gs.toArray().first().isObject()) {
                std::vector<peaks::Peak> pk;
                for (const QJsonValue& p : gs.toArray()) pk.push_back(peakFrom(p.toObject()));
                r = peaks::fit(x, y, region, pk, shape, fix);
            } else {
                r = peaks::fit(x, y, region, golden::vec(gs), shape, fix);
            }
            const QString what = QString("%1 fit #%2").arg(shape).arg(n++);
            QCOMPARE(r.shape, shape);
            const QJsonArray ep = e["peaks"].toArray();
            QCOMPARE(r.peaks.size(), size_t(ep.size()));
            for (size_t k = 0; k < r.peaks.size(); ++k) {
                const QJsonObject q = ep[int(k)].toObject();
                const peaks::FitPeak& p = r.peaks[k];
                auto param = [&](double a, const char* key, const char* errKey) {
                    const double ev = q[key].toDouble(), ee = q[errKey].toDouble();
                    COMPARE_NUM(a, ev, 0.01 * ee, 1e-8, what + " " + key);
                };
                param(p.position, "position", "position_err");
                param(p.height, "height", "height_err");
                param(p.fwhm, "fwhm", "fwhm_err");
                COMPARE_NUM(p.positionErr, q["position_err"].toDouble(), 0.0, 0.01, what + " position_err");
                COMPARE_NUM(p.heightErr, q["height_err"].toDouble(), 0.0, 0.01, what + " height_err");
                COMPARE_NUM(p.fwhmErr, q["fwhm_err"].toDouble(), 0.0, 0.01, what + " fwhm_err");
                COMPARE_NUM(p.areaErr, q["area_err"].toDouble(), 0.0, 0.05, what + " area_err");
                const double areaSpread = q["area"].toDouble() * (q["height_err"].toDouble() / q["height"].toDouble() +
                                                                  q["fwhm_err"].toDouble() / q["fwhm"].toDouble());
                COMPARE_NUM(p.area, q["area"].toDouble(), 0.02 * areaSpread, 1e-4, what + " area");
                QCOMPARE(p.eta.has_value(), q.contains("eta"));
                if (p.eta) COMPARE_NUM(*p.eta, q["eta"].toDouble(), 0.01, 0.0, what + " eta");
            }
            COMPARE_VEC(r.x, golden::vec(e["x"]), 0.0, 0.0, what + " x");
            const Vec em = golden::vec(e["model"]);
            COMPARE_VEC(r.model, em, 1e-4 * golden::maxAbs(em), 0.0, what + " model");
            QCOMPARE(r.components.size(), r.peaks.size());
            for (size_t k = 0; k < r.components.size(); ++k)
                COMPARE_VEC(r.components[k], golden::vec(e["components"].toArray()[int(k)]), 1e-4 * golden::maxAbs(em), 0.0,
                            what + " component");
            COMPARE_NUM(r.r2, e["r2"].toDouble(), 1e-8, 0.0, what + " r2");
            COMPARE_NUM(r.rms, e["rms"].toDouble(), 0.0, 1e-6, what + " rms");
            const QJsonArray b = e["baseline"].toArray();
            COMPARE_NUM(r.baseline.first, b[0].toDouble(), 1e-3 * r.rms, 1e-6, what + " baseline offset");
            COMPARE_NUM(r.baseline.second, b[1].toDouble(), 1e-3 * r.rms, 1e-6, what + " baseline slope");
        }
        try {
            peaks::fit(x, y, {1650, 1700});
            QFAIL("no exception");
        } catch (const Error& ex) {
            QCOMPARE(QString(ex.what()), g["fit_error"].toString());
        }
    }

    void overlappingWidths() {
        const std::vector<Band> pair{{763, 1500, 31}, {789, 1460, 31}}, triplet{{740, 900, 25}, {765, 1500, 25}, {792, 700, 25}},
            unequal{{760, 1500, 20}, {795, 600, 45}};
        const std::vector<std::vector<std::pair<double, double>>> poor{{{763, 56}, {789, 8.5}}, {{741, 10}, {765, 70}, {791, 9}}, {{760, 60}, {793, 8}}};
        const std::vector<std::vector<Band>> all{pair, triplet, unequal};
        for (size_t c = 0; c < all.size(); ++c) {
            const auto [xs, ys] = synthetic(all[c], 3);
            for (const char* shape : {"pvoigt", "voigt", "lorentz"}) {
                const peaks::FitResult r = peaks::fit(xs, ys, {600, 1000}, guess(poor[c]), shape);
                QCOMPARE(r.peaks.size(), all[c].size());
                for (size_t k = 0; k < r.peaks.size(); ++k) {
                    const peaks::FitPeak& p = r.peaks[k];
                    const QString what = QString("case %1 %2 peak %3: FWHM %4 ± %5").arg(c).arg(shape).arg(k).arg(p.fwhm).arg(p.fwhmErr);
                    QVERIFY2(std::abs(p.fwhm / all[c][k].w - 1) < 0.05, qPrintable(what));
                    QVERIFY2(std::abs(p.position - all[c][k].x0) < 0.5, qPrintable(what));
                    QVERIFY2(p.uncertainty().isEmpty(), qPrintable(what + p.uncertainty()));
                }
            }
        }
        // picked by the program itself
        const auto [xs, ys] = synthetic(pair, 3);
        for (const peaks::FitPeak& p : peaks::fit(xs, ys, {600, 1000}).peaks) QVERIFY(std::abs(p.fwhm - 31) < 1);
    }

    void isolatedPeakUnchanged() {              // the same numbers alone and beside a distant band
        const auto [xs, ys] = synthetic({{700, 1000, 20}, {1300, 800, 25}}, 5);
        const peaks::FitPeak a = peaks::fit(xs, ys, {500, 1500}, guess({{700, 20}, {1300, 25}})).peaks[0],
                             b = peaks::fit(xs, ys, {600, 800}, guess({{700, 20}})).peaks[0];
        QVERIFY(std::abs(a.fwhm - b.fwhm) < 2 * b.fwhmErr && std::abs(b.fwhm - 20) < 4 * b.fwhmErr);
        QVERIFY(!a.widthUncertain && !b.widthUncertain && std::isnan(b.overlap));
        QVERIFY(b.areaErr > 0 && b.areaErr < 0.1 * b.area);
    }

    void undecidedWidthSaysSo() {               // half a width apart in strong noise
        const auto [xs, ys] = synthetic({{763, 300, 30}, {775, 200, 30}}, 25);
        const peaks::FitResult r = peaks::fit(xs, ys, {600, 1000}, guess({{763, 30}, {776, 10}}));
        QVERIFY(r.peaks[0].widthUncertain || r.peaks[1].widthUncertain);
        for (const peaks::FitPeak& p : r.peaks)
            if (p.widthUncertain) QVERIFY2(p.uncertainty().startsWith("width uncertain: overlaps with 7"), qPrintable(p.uncertainty()));
        QVERIFY(r.table().contains("width uncertain"));
    }

    void errorsDoNotDependOnTheScale() {        // counts x 1e6: the same relative errors, the same marks
        const auto [xs, ys] = synthetic({{763, 300, 30}, {775, 200, 30}}, 6);
        Vec big = ys;
        for (double& v : big) v *= 1e6;
        for (const char* shape : {"pvoigt", "voigt", "bwf"}) {
            const peaks::FitResult a = peaks::fit(xs, ys, {600, 1000}, guess({{763, 30}, {776, 25}}), shape),
                                   b = peaks::fit(xs, big, {600, 1000}, guess({{763, 30}, {776, 25}}), shape);
            for (size_t k = 0; k < 2; ++k) {
                const peaks::FitPeak &p = a.peaks[k], &q = b.peaks[k];
                const QString what = QString("%1 peak %2: %3 ± %4, x 1e6 %5 ± %6").arg(shape).arg(k).arg(p.fwhm).arg(p.fwhmErr).arg(q.fwhm).arg(q.fwhmErr);
                QVERIFY2(std::abs(q.fwhmErr - p.fwhmErr) < 0.02 * p.fwhmErr, qPrintable(what));
                QVERIFY2(std::abs(q.areaErr / 1e6 - p.areaErr) < 0.02 * p.areaErr, qPrintable(what));
                QCOMPARE(q.widthUncertain, p.widthUncertain);
            }
        }
        // two peaks at one place: the data say nothing about the share of each
        const peaks::FitResult same = peaks::fit(xs, ys, {600, 1000}, Vec{768, 768}, "lorentz", true);
        QVERIFY(same.peaks[0].areaUncertain && same.peaks[1].areaUncertain);
    }

    void equalStartWidths() {                   // several start widths also where all guesses have the same one
        const std::vector<std::vector<Band>> all{{{763, 1500, 14}, {783, 500, 40}}, {{740, 900, 12}, {765, 1500, 45}, {792, 700, 12}},
                                                 {{740, 300, 40}, {762, 1500, 12}, {784, 400, 40}}, {{745, 1500, 50}, {765, 800, 10}, {775, 700, 10}},
                                                 {{740, 1500, 10}, {755, 1400, 40}, {770, 300, 10}, {800, 900, 40}}};
        int wrong = 0, n = 0;
        for (const char* shape : {"pvoigt", "lorentz", "bwf"})
            for (const std::vector<Band>& bands : all)
                for (const double w : {3.0, 10.0, 30.0, 60.0}) {
                    const auto [xs, ys] = synthetic(bands, 5);
                    std::vector<std::pair<double, double>> same, right;
                    for (const Band& b : bands) { same.push_back({b.x0, w}); right.push_back({b.x0, b.w}); }
                    const peaks::FitResult r = peaks::fit(xs, ys, {600, 1000}, guess(same), shape),
                                           best = peaks::fit(xs, ys, {600, 1000}, guess(right), shape);
                    ++n;
                    if (r.rms > best.rms * 1.01) { ++wrong; qInfo("%s, %d bands, start %g: rms %g, lowest %g", shape, int(bands.size()), w, r.rms, best.rms); }
                }
        QCOMPARE(wrong, 0);
    }

    void descendingAxis() {
        auto [xs, ys] = synthetic({{700, 1000, 20}, {1300, 800, 25}}, 5);
        const peaks::FitPeak a = peaks::fit(xs, ys, {600, 800}, guess({{700, 20}})).peaks[0];
        std::reverse(xs.begin(), xs.end());
        std::reverse(ys.begin(), ys.end());
        const peaks::FitPeak b = peaks::fit(xs, ys, {600, 800}, guess({{700, 20}})).peaks[0];
        QVERIFY2(b.uncertainty().isEmpty(), qPrintable(b.uncertainty()));
        QVERIFY(std::abs(a.fwhm - b.fwhm) < 1e-3 && std::abs(a.fwhmErr - b.fwhmErr) < 1e-3 * a.fwhmErr);
    }

    void swappedPeaks() {                       // guesses beyond each other's peak: named as in the guesses, compared alike
        const auto [xs, ys] = synthetic({{763, 1500, 12}, {785, 1400, 34}}, 3);
        for (const auto& g : std::vector<std::vector<std::pair<double, double>>>{{{763, 12}, {785, 34}}, {{785, 34}, {763, 12}},
                                                                                {{784, 12}, {790, 34}}, {{758, 34}, {764, 12}}, {{790, 34}, {784, 12}}}) {
            const peaks::FitResult r = peaks::fit(xs, ys, {600, 1000}, guess(g));
            const bool up = g[0].first < g[1].first;
            const peaks::FitPeak &a = r.peaks[up ? 0 : 1], &b = r.peaks[up ? 1 : 0];
            const QString what = QString("guesses %1, %2: %3 ± %4 at %5, %6 ± %7 at %8").arg(g[0].first).arg(g[1].first).arg(a.fwhm).arg(a.fwhmErr).arg(a.position).arg(b.fwhm).arg(b.fwhmErr).arg(b.position);
            QVERIFY2(a.position < b.position && std::abs(a.fwhm - 12) < 1 && std::abs(b.fwhm - 34) < 2, qPrintable(what));
            QVERIFY2(!a.widthUncertain && !b.widthUncertain && a.fwhmErr < 1 && b.fwhmErr < 2, qPrintable(what));
        }
    }

    void equallyGoodFitsWidenTheError() {       // where another start fits as well, FWHM and area errors span it
        int shown = 0, wrongArea = 0, wrongWidth = 0;
        for (const char* shape : {"pvoigt", "bwf"})
            for (const double sep : {8.0, 12.0, 16.0, 22.0})
                for (const double noise : {5.0, 15.0, 30.0})
                    for (const double h : {250.0, 500.0}) {
                        const auto [xs, ys] = synthetic({{763, 500, 24}, {763 + sep, h, 24}}, noise);
                        std::vector<peaks::FitResult> all;
                        for (const auto& w : std::vector<std::pair<double, double>>{{24, 24.5}, {12, 40}, {40, 12}, {12, 12.5}, {48, 47}})
                            all.push_back(peaks::fit(xs, ys, {600, 1000}, guess({{763, w.first}, {763 + sep, w.second}}), shape));
                        for (size_t i = 0; i < all.size(); ++i)
                            for (size_t j = 0; j < all.size(); ++j) {
                                const double n = double(all[i].x.size());
                                if (n * (all[j].rms * all[j].rms / (all[i].rms * all[i].rms) - 1) > 2) continue;
                                for (size_t k = 0; k < 2; ++k) {
                                    const peaks::FitPeak &p = all[i].peaks[k], &q = all[j].peaks[k];
                                    ++shown;
                                    wrongArea += !p.areaUncertain && std::abs(q.area - p.area) > 0.35 * p.area;
                                    wrongWidth += !p.widthUncertain && std::abs(q.fwhm - p.fwhm) > 0.35 * p.fwhm;
                                }
                            }
                    }
        const QString what = QString("%1 compared: area %2, FWHM %3 unmarked").arg(shown).arg(wrongArea).arg(wrongWidth);
        qInfo("%s", qPrintable(what));
        QVERIFY2(wrongArea <= shown / 200 && wrongWidth <= shown / 200, qPrintable(what));
    }

    void shoulderOnBroadPeak() {                // a shoulder or a sharp peak on the flank of a broad one
        int unmarked = 0, n = 0;
        auto check = [&](const std::vector<peaks::Peak>& list, double w, const QString& what) {
            for (const peaks::Peak& p : list)
                if (std::abs(p.position - 700) < 5) {
                    ++n;
                    if (std::isfinite(p.fwhm) && std::abs(p.fwhm / w - 1) > 0.2) { ++unmarked; qInfo("%s: FWHM %g, true %g", qPrintable(what), p.fwhm, w); }
                }
        };
        for (const double d : {16.0, 18.0, 20.0, 24.0})
            for (const double h : {250.0, 400.0, 600.0}) {
                const auto [xs, ys] = synthetic({{700, 1000, 25}, {700 + d, h, 14}}, 3);
                std::vector<peaks::Peak> list = peaks::pick(xs, ys, 5, 2, true);
                if (list.size() != 1) continue;                 // seen as two peaks anyway
                peaks::Peak s;                                  // found or added by hand: its width is not measured
                s.position = 700 + d;
                s.height = h;
                s.fwhm = s.width = 6;
                s.snr = h / 3;
                s.shoulder = true;
                list.push_back(s);
                peaks::markOverlaps(xs, ys, list);
                check(list, 25, QString("shoulder %1, %2").arg(d).arg(h));
            }
        for (const double d : {30.0, 38.0, 45.0, 60.0})
            for (const double h : {300.0, 900.0, 3000.0, 10000.0}) {
                const auto [xs, ys] = synthetic({{700, 1000, 80}, {700 + d, h, 7}}, 3);
                check(peaks::pick(xs, ys), 80, QString("sharp %1, %2").arg(d).arg(h));
            }
        QVERIFY2(n > 12 && unmarked == 0, qPrintable(QString("%1 of %2 wrong and unmarked").arg(unmarked).arg(n)));
        // far out on the tail it does not matter: the broad one keeps its FWHM
        const auto [xs, ys] = synthetic({{700, 1000, 80}, {830, 300, 7}}, 3);
        for (const peaks::Peak& p : peaks::pick(xs, ys))
            if (std::abs(p.position - 700) < 8) QVERIFY2(std::abs(p.fwhm / 80 - 1) < 0.2, qPrintable(QString::number(p.fwhm)));
    }

    void table() {          // formatting, with the Python numbers
        for (const QJsonValue& v : g["fit"].toArray()) {
            const QJsonObject e = v.toObject()["result"].toObject();
            peaks::FitResult r;
            r.r2 = e["r2"].toDouble();
            r.rms = e["rms"].toDouble();
            for (const QJsonValue& q : e["peaks"].toArray()) {
                const QJsonObject o = q.toObject();
                peaks::FitPeak p;
                p.position = o["position"].toDouble();
                p.positionErr = o["position_err"].toDouble();
                p.height = o["height"].toDouble();
                p.fwhm = o["fwhm"].toDouble();
                p.fwhmErr = o["fwhm_err"].toDouble();
                p.area = o["area"].toDouble();
                r.peaks.push_back(p);
            }
            QCOMPARE(r.table(), e["table"].toString());
        }
    }
};

QTEST_GUILESS_MAIN(TestPeaks)
#include "test_peaks.moc"
