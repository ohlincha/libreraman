#include "peaks.h"

#include <Eigen/Dense>
#include <algorithm>
#include <tuple>
#include <cmath>
#include <limits>

#include "errors.h"
#include "processing.h"

namespace lr::peaks {

namespace {

constexpr double NaN = std::numeric_limits<double>::quiet_NaN();
const double kLn2 = std::log(2.0);
const double kSqrtPi = std::sqrt(M_PI);

double median(Vec v) {                              // numpy.median
    if (v.empty()) return std::numeric_limits<double>::quiet_NaN();
    const size_t m = v.size() / 2;
    std::nth_element(v.begin(), v.begin() + long(m), v.end());
    const double hi = v[m];
    if (v.size() % 2) return hi;
    return (*std::max_element(v.begin(), v.begin() + long(m)) + hi) / 2.0;
}

double medianStep(const Vec& x) {
    Vec d;
    for (size_t i = 0; i + 1 < x.size(); ++i) d.push_back(x[i + 1] - x[i]);
    return std::abs(median(d));
}

double subpixel(const Vec& x, const Vec& y, size_t i) {      // _subpixel
    if (0 < i && i + 1 < y.size()) {
        const double a = y[i - 1], b = y[i], c = y[i + 1];
        const double den = a - 2 * b + c;
        double off = den != 0.0 ? 0.5 * (a - c) / den : 0.0;
        off = std::max(-0.5, std::min(0.5, off));
        return x[i] + off * (x[i + 1] - x[i - 1]) / 2;
    }
    return x[i];
}

// w'(z) = -2 z w(z) + 2i/sqrt(pi); for large |z| the asymptotic series avoids the cancellation.
std::complex<double> faddeevaDeriv(std::complex<double> z, std::complex<double> w) {
    if (std::abs(z) > 50.0) {
        const std::complex<double> z2 = z * z, iz2 = 1.0 / z2;
        std::complex<double> s = 0.0, t = iz2;
        double c = 1.0;                                       // (2k+1)!! / 2^k
        for (int k = 0; k < 6; ++k) {
            s += c * t;
            t *= iz2;
            c *= (2.0 * k + 3.0) / 2.0;
        }
        return -std::complex<double>(0.0, 1.0) / kSqrtPi * s;
    }
    return -2.0 * z * w + std::complex<double>(0.0, 2.0 / kSqrtPi);
}

// Profile value and its gradient with respect to the parameters (a, x0, w[, eta | wl]).
double profileGrad(int kind, double x, const double* p, double* g) {
    switch (kind) {
    case 0: {                                                 // lorentz
        const double a = p[0], w = p[2], q = (x - p[1]) / (w / 2), d = 1 + q * q;
        if (g) {
            g[0] = 1 / d;
            g[1] = 4 * a * q / (w * d * d);
            g[2] = 2 * a * q * q / (w * d * d);
        }
        return a / d;
    }
    case 1: {                                                 // gauss
        const double a = p[0], w = p[2], q = (x - p[1]) / w, e = std::exp(-4 * kLn2 * q * q), f = a * e;
        if (g) {
            g[0] = e;
            g[1] = 8 * kLn2 * q * f / w;
            g[2] = 8 * kLn2 * q * q * f / w;
        }
        return f;
    }
    case 2: {                                                 // pvoigt
        double gl[3], gg[3];
        const double eta = p[3];
        const double l = profileGrad(0, x, p, g ? gl : nullptr), gs = profileGrad(1, x, p, g ? gg : nullptr);
        if (g) {
            for (int k = 0; k < 3; ++k) g[k] = eta * gl[k] + (1 - eta) * gg[k];
            g[3] = l - gs;
        }
        return eta * l + (1 - eta) * gs;
    }
    case 4: {                                                 // bwf: a (1 + s u)² / (1 + u²), s = 1/q
        const double a = p[0], w = p[2], s = p[3], u = 2 * (x - p[1]) / w, n = 1 + s * u, d = 1 + u * u;
        if (g) {
            const double dfdu = 2 * a * n * (s - u) / (d * d);
            g[0] = n * n / d;
            g[1] = dfdu * (-2 / w);
            g[2] = dfdu * (-u / w);
            g[3] = 2 * a * n * u / d;
        }
        return a * n * n / d;
    }
    default: {                                                // voigt: a * Re w(z) / Re w(z0)
        const double a = p[0], wg = std::max(p[2], 1e-9), wl = std::max(p[3], 1e-9);
        const double sg = wg / (2 * std::sqrt(2 * kLn2)), gl = wl / 2, s = sg * std::sqrt(2.0);
        const std::complex<double> z((x - p[1]) / s, gl / s), z0(0.0, gl / s);
        const std::complex<double> w = faddeeva(z), w0 = faddeeva(z0);
        const double R = w.real(), R0 = w0.real();
        if (g) {
            const std::complex<double> dw = faddeevaDeriv(z, w), dw0 = faddeevaDeriv(z0, w0);
            const std::complex<double> I(0.0, 1.0);
            g[0] = R / R0;
            g[1] = a / R0 * (dw * (-1.0 / s)).real();
            const double dsdwg = p[2] > 1e-9 ? std::sqrt(2.0) / (2 * std::sqrt(2 * kLn2)) : 0.0;
            const double dgldwl = p[3] > 1e-9 ? 0.5 : 0.0;
            const double dRs = (dw * (-z / s)).real(), dR0s = (dw0 * (-z0 / s)).real();
            const double dRg = (dw * (I / s)).real(), dR0g = (dw0 * (I / s)).real();
            g[2] = a * (dRs * R0 - R * dR0s) / (R0 * R0) * dsdwg;
            g[3] = a * (dRg * R0 - R * dR0g) / (R0 * R0) * dgldwl;
        }
        return a * R / R0;
    }
    }
}

int kindOf(const QString& shape) {
    const int k = int(profiles().indexOf(shape));
    if (k < 0) throw Error(("unknown profile '" + shape + "'").toStdString());
    return k;
}

Vec linspace(double a, double b, int n) {                     // numpy.linspace
    Vec v(size_t(std::max(n, 0)));
    if (n == 1) v[0] = a;
    if (n < 2) return v;
    const double step = (b - a) / (n - 1);
    for (int i = 0; i < n; ++i) v[size_t(i)] = i * step + a;
    v[size_t(n - 1)] = b;
    return v;
}

// ---- bounded least squares (stands in for scipy.optimize.least_squares(method="trf", x_scale="jac")):
// Levenberg-Marquardt with Jacobian column scaling; variables at a bound whose gradient points outwards are
// held fixed, steps are projected onto the box. Iterates to the constrained minimum.
struct Model {
    const Vec& x;
    const Vec& y;
    double xc;
    std::vector<int> kinds, offsets;                          // per component: profile, first parameter

    double value(const Eigen::VectorXd& p, double xx, double* grad) const {
        double v = p(0) + p(1) * (xx - xc);
        if (grad) { grad[0] = 1.0; grad[1] = xx - xc; }
        for (size_t k = 0; k < kinds.size(); ++k) {
            const int o = offsets[k];
            v += profileGrad(kinds[k], xx, p.data() + o, grad ? grad + o : nullptr);
        }
        return v;
    }
    void eval(const Eigen::VectorXd& p, Eigen::VectorXd& r, Eigen::MatrixXd* J) const {
        const Eigen::Index n = Eigen::Index(x.size()), m = p.size();
        r.resize(n);
        if (J) J->resize(n, m);
        std::vector<double> g(static_cast<size_t>(m));
        for (Eigen::Index i = 0; i < n; ++i) {
            r(i) = value(p, x[size_t(i)], J ? g.data() : nullptr) - y[size_t(i)];
            if (J)
                for (Eigen::Index j = 0; j < m; ++j) (*J)(i, j) = g[size_t(j)];
        }
    }
};

// ftol: relative gain of the last step at which it stops; 1e-15 is the minimum itself, larger values are for comparing
// starts. `sse`: residual sum of squares at the result.
Eigen::VectorXd boundedLeastSquares(const Model& f, Eigen::VectorXd p, const Eigen::VectorXd& lo,
                                    const Eigen::VectorXd& hi, double ftol = 1e-15, double* sse = nullptr, int maxEval = 20000) {
    const Eigen::Index m = p.size();
    p = p.cwiseMax(lo).cwiseMin(hi);
    Eigen::VectorXd r, rn;
    Eigen::MatrixXd J;
    f.eval(p, r, &J);
    double cost = 0.5 * r.squaredNorm();
    Eigen::VectorXd D = J.colwise().norm().transpose();
    for (Eigen::Index j = 0; j < m; ++j)
        if (D(j) == 0) D(j) = 1;
    double mu = 1e-3, nu = 2, checked = cost;
    int nfev = 1;
    Eigen::MatrixXd JtJ = J.transpose() * J;
    Eigen::VectorXd g = J.transpose() * r;
    while (nfev < maxEval) {
        // creeping along a flat valley (parameters the data do not decide): below 1e-7 of the residual in 50 steps
        if (nfev % 50 == 0) {
            if (checked - cost <= 1e-7 * cost) break;
            checked = cost;
        }
        std::vector<Eigen::Index> free;
        for (Eigen::Index j = 0; j < m; ++j)
            if (!((p(j) <= lo(j) && g(j) > 0) || (p(j) >= hi(j) && g(j) < 0))) free.push_back(j);
        if (free.empty()) break;
        const Eigen::Index nf = Eigen::Index(free.size());
        Eigen::MatrixXd A(nf, nf);
        Eigen::VectorXd b(nf);
        for (Eigen::Index a = 0; a < nf; ++a) {
            b(a) = -g(free[size_t(a)]);
            for (Eigen::Index c = 0; c < nf; ++c) A(a, c) = JtJ(free[size_t(a)], free[size_t(c)]);
            A(a, a) += mu * D(free[size_t(a)]) * D(free[size_t(a)]);
        }
        const Eigen::VectorXd dxf = A.ldlt().solve(b);
        Eigen::VectorXd pn = p;
        for (Eigen::Index a = 0; a < nf; ++a) pn(free[size_t(a)]) += dxf(a);
        pn = pn.cwiseMax(lo).cwiseMin(hi);
        const Eigen::VectorXd s = pn - p;
        if ((s.array().abs() <= 1e-15 * (p.array().abs() + 1e-300)).all()) break;     // no representable step
        f.eval(pn, rn, nullptr);
        ++nfev;
        const double costn = 0.5 * rn.squaredNorm();
        const double pred = -g.dot(s) - 0.5 * (J * s).squaredNorm();
        if (costn < cost) {
            const double rho = pred > 0 ? (cost - costn) / pred : 1.0;
            const bool tiny = cost - costn <= ftol * cost;
            p = pn;
            r = rn;
            cost = costn;
            f.eval(p, r, &J);
            JtJ.noalias() = J.transpose() * J;
            g.noalias() = J.transpose() * r;
            D = D.cwiseMax(J.colwise().norm().transpose());
            mu *= std::max(1.0 / 3.0, 1.0 - std::pow(2 * rho - 1, 3));
            nu = 2;
            if (tiny) break;
        } else {
            mu *= nu;
            nu *= 2;
            if (mu > 1e30) break;
        }
    }
    if (sse) *sse = 2 * cost;
    return p;
}

}  // namespace

// ----------------------------------------------------------------------------- Faddeeva function
// w(z) = exp(-z^2) erfc(-iz), algorithm of G.P.M. Poppe and C.M.J. Wijers (ACM TOMS 680), about 14
// significant digits.
std::complex<double> faddeeva(std::complex<double> z) {
    const double xi = z.real(), yi = z.imag();
    if (yi < 0) {                                             // w(z) = 2 exp(-z^2) - w(-z)
        return 2.0 * std::exp(-z * z) - faddeeva(-z);
    }
    const double factor = 1.12837916709551257388;             // 2 / sqrt(pi)
    const double xa = std::abs(xi), ya = yi;
    const double x = xa / 6.3, y = ya / 4.4;
    double qrho = x * x + y * y;
    const double xq = xa * xa - ya * ya, yq = 2 * xa * ya;
    double u, v;
    if (qrho < 0.085264) {                                    // power series
        qrho = (1 - 0.85 * y) * std::sqrt(qrho);
        const int n = int(std::floor(6 + 72 * qrho + 0.5));
        int j = 2 * n + 1;
        double xs = 1.0 / j, ys = 0.0;
        for (int i = n; i >= 1; --i) {
            j -= 2;
            const double xaux = (xs * xq - ys * yq) / i;
            ys = (xs * yq + ys * xq) / i;
            xs = xaux + 1.0 / j;
        }
        const double u1 = -factor * (xs * ya + ys * xa) + 1.0, v1 = factor * (xs * xa - ys * ya);
        const double d = std::exp(-xq), u2 = d * std::cos(yq), v2 = -d * std::sin(yq);
        u = u1 * u2 - v1 * v2;
        v = u1 * v2 + v1 * u2;
    } else {                                                  // continued fraction / Laplace
        double h = 0.0, h2 = 0.0;
        int kapn = 0, nu;
        if (qrho > 1.0) {
            qrho = std::sqrt(qrho);
            nu = int(3 + (1442 / (26 * qrho + 77)));
        } else {
            qrho = (1 - y) * std::sqrt(1 - qrho);
            h = 1.88 * qrho;
            h2 = 2 * h;
            kapn = int(std::floor(7 + 34 * qrho + 0.5));
            nu = int(std::floor(16 + 26 * qrho + 0.5));
        }
        const bool b = h > 0;
        double ql = b ? std::pow(h2, kapn) : 0.0;
        double rx = 0, ry = 0, sx = 0, sy = 0;
        for (int n = nu; n >= 0; --n) {
            const int np1 = n + 1;
            double tx = ya + h + np1 * rx;
            const double ty = xa - np1 * ry;
            const double c = 0.5 / (tx * tx + ty * ty);
            rx = c * tx;
            ry = c * ty;
            if (b && n <= kapn) {
                tx = ql + sx;
                sx = rx * tx - ry * sy;
                sy = ry * tx + rx * sy;
                ql = ql / h2;
            }
        }
        u = factor * (h == 0 ? rx : sx);
        v = factor * (h == 0 ? ry : sy);
        if (ya == 0) u = std::exp(-xa * xa);
    }
    if (xi < 0) v = -v;
    return {u, v};
}

// ----------------------------------------------------------------------------- picking
double noiseLevel(const Vec& y) {
    Vec d;
    for (size_t i = 0; i + 1 < y.size(); ++i) d.push_back(y[i + 1] - y[i]);
    const double md = median(d);
    for (double& v : d) v = std::abs(v - md);
    const double s = 1.4826 * median(d) / std::sqrt(2.0);
    return s != 0.0 ? s : 1e-12;
}

std::vector<Peak> pick(const Vec& x0, const Vec& y0, double snr, double minFwhm, bool shoulders,
                       std::optional<double> xmin, std::optional<double> xmax) {
    Vec x, y;
    for (size_t i = 0; i < x0.size(); ++i) {
        if ((xmin && !(x0[i] >= *xmin)) || (xmax && !(x0[i] <= *xmax))) continue;
        x.push_back(x0[i]);
        y.push_back(y0[i]);
    }
    if (y.size() < 7) return {};
    const double sigma = noiseLevel(y);
    const double step = medianStep(x);
    const Vec ys = sig::savgolFilter(y, 7, 3);
    const sig::PeakSet ps = sig::findPeaks(ys, snr * sigma, std::max(1.0, minFwhm / step / 2));
    const Vec w = sig::peakWidths(ys, ps.peaks, 0.5);
    std::vector<Peak> out;
    for (size_t k = 0; k < ps.peaks.size(); ++k) {
        const size_t i = size_t(ps.peaks[k]);
        Peak p;
        p.position = subpixel(x, ys, i);
        p.height = ys[i];
        p.fwhm = w[k] * step;
        p.area = ys[i] * p.fwhm * 1.064;
        p.snr = ps.prominences[k] / sigma;
        out.push_back(p);
    }
    if (shoulders) {
        const Vec d2 = sig::savgolFilter(y, 11, 3, 2);
        const double s2 = noiseLevel(d2);
        Vec nd2(d2.size());
        for (size_t i = 0; i < d2.size(); ++i) nd2[i] = -d2[i];
        const sig::PeakSet cand = sig::findPeaks(nd2, snr * s2 * 2);
        const long hw = std::max(3L, long(std::nearbyint(minFwhm * 2 / step)));
        for (int ci : cand.peaks) {
            const long i = ci;
            const size_t lo = size_t(std::max(0L, i - hw)), hi = size_t(std::min(long(ys.size()), i + hw + 1));
            const double yi = ys[size_t(i)];
            const bool onFlank = yi > *std::min_element(ys.begin() + long(lo), ys.begin() + long(hi)) + 3 * snr * sigma;
            const bool monotone = (ys[lo] - yi) * (yi - ys[hi - 1]) > 0;    // rising or falling through i
            bool apart = true;
            for (const Peak& p : out)
                if (!(std::abs(x[size_t(i)] - p.position) > 1.5 * std::max(p.fwhm, 4 * step))) apart = false;
            if (apart && yi > snr * sigma && onFlank && monotone) {
                Peak p;
                p.position = x[size_t(i)];
                p.height = yi;
                p.fwhm = 4 * step;
                p.area = yi * 4 * step;
                p.snr = yi / sigma;
                p.shoulder = true;
                out.push_back(p);
            }
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const Peak& a, const Peak& b) { return a.position < b.position; });
    for (Peak& p : out) p.width = p.fwhm;
    markOverlaps(x, y, out);
    return out;
}

void markOverlaps(const Vec& x0, const Vec& y0, std::vector<Peak>& peaks) {
    const int n = int(peaks.size());
    if (n == 0 || x0.size() < 7) return;
    Vec x = x0, y = y0;
    if (x.front() > x.back()) {
        std::reverse(x.begin(), x.end());
        std::reverse(y.begin(), y.end());
    }
    const Vec ys = sig::savgolFilter(y, 7, 3);
    const int m = int(x.size());
    std::vector<int> at;
    for (const Peak& p : peaks) {
        const int i = int(std::lower_bound(x.begin(), x.end(), p.position) - x.begin());
        at.push_back(i >= m || (i > 0 && p.position - x[size_t(i - 1)] <= x[size_t(i)] - p.position) ? i - 1 : i);
    }
    // Peak j is a broad background under the sharp peak k: at least 5 times as wide, a tenth of the curvature.
    auto under = [&](int j, int k) {
        const Peak &a = peaks[size_t(j)], &b = peaks[size_t(k)];
        return a.width >= 5 * b.width && b.snr / (b.width * b.width) >= 10 * a.snr / (a.width * a.width);
    };
    // The width of a shoulder is not measured, so it is always a neighbour of the band it sits on.
    auto sharpOn = [&](int j, int k) { return under(k, j) && !peaks[size_t(j)].shoulder; };
    const double sigma = noiseLevel(y);
    // Own baseline: the line through the lowest points on both sides of the peak and its neighbours.
    struct Read {
        std::vector<int> near;
        double h = 0, lift = 0, half[2] = {NaN, NaN}, own = 0;         // height above it, highest valley / h, half widths
        double beside = std::numeric_limits<double>::infinity();       // nearest sharp peak on this band
        int sharp = -1;                                                // sharp peak that lifts the summit or a half height
    };
    std::vector<Read> r(peaks.size());
    for (int k = 0; k < n; ++k) {
        Read& q = r[size_t(k)];
        const Peak& p = peaks[size_t(k)];
        double reach = p.width;
        int side[2] = {-1, -1};
        for (int s = 0; s < 2; ++s) {
            const int d = s ? 1 : -1;
            int j = k + d;
            while (j >= 0 && j < n && (under(j, k) || sharpOn(j, k))) j += d;
            if (j < 0 || j >= n) continue;
            const Peak& o = peaks[size_t(j)];
            if (!(std::abs(o.position - p.position) < 4 * std::max(o.width, p.width))) continue;
            side[s] = j;
            q.near.push_back(j);
            reach = std::max(reach, std::min(o.width, 5 * p.width));
        }
        reach *= 2.5;
        const int first = q.near.empty() ? k : std::min(k, q.near.front()), last = q.near.empty() ? k : std::max(k, q.near.back());
        const int a = int(std::lower_bound(x.begin(), x.end(), peaks[size_t(first)].position - reach) - x.begin());
        const int b = int(std::upper_bound(x.begin(), x.end(), peaks[size_t(last)].position + reach) - x.begin());
        const int fa = at[size_t(first)], la = at[size_t(last)], ka = at[size_t(k)];
        const int ia = int(std::min_element(ys.begin() + std::min(a, fa), ys.begin() + fa + 1) - ys.begin());
        const int ib = int(std::min_element(ys.begin() + la, ys.begin() + std::max(b, la + 1)) - ys.begin());
        const double slope = ib > ia ? (ys[size_t(ib)] - ys[size_t(ia)]) / (x[size_t(ib)] - x[size_t(ia)]) : 0.0;
        auto z = [&](int i) { return ys[size_t(i)] - ys[size_t(ia)] - slope * (x[size_t(i)] - x[size_t(ia)]); };
        q.h = z(ka);
        for (int s = 0; s < 2; ++s) {
            const int d = s ? 1 : -1;
            const int stop = side[s] >= 0 ? at[size_t(side[s])] : (s ? m - 1 : 0);
            int i = ka;
            while (i != stop && z(i) > q.h / 2) i += d;
            if (i == ka || z(i) > q.h / 2) continue;
            const double z0 = z(i - d), z1 = z(i);
            q.half[s] = std::abs(x[size_t(i - d)] + (z0 - q.h / 2) / (z0 - z1) * (x[size_t(i)] - x[size_t(i - d)]) - p.position);
        }
        for (int j : q.near) {
            double low = std::numeric_limits<double>::infinity();
            for (int i = std::min(at[size_t(j)], ka); i <= std::max(at[size_t(j)], ka); ++i) low = std::min(low, z(i));
            q.lift = std::max(q.lift, q.h > 0 ? low / q.h : 1.0);
        }
        double most = 0.08 * q.h;                                      // skipped sharp peaks: do their tails reach there?
        for (int j = 0; j < n; ++j) {
            if (j == k || !sharpOn(j, k)) continue;
            const Peak& o = peaks[size_t(j)];
            if (std::abs(o.position - p.position) < std::abs(q.beside - p.position)) q.beside = o.position;
            for (double at0 : {p.position, p.position - q.half[0], p.position + q.half[1]}) {
                const double u = 2 * (at0 - o.position) / o.width, t = o.snr * sigma / (1 + u * u);
                if (t > most) { most = t; q.sharp = j; }
            }
        }
        const double least = std::fmin(q.half[0], q.half[1]);
        q.own = std::isfinite(least) ? 2 * least : p.width;            // for the estimate of this peak's tail
    }
    for (int k = 0; k < n; ++k) {
        Peak& p = peaks[size_t(k)];
        const Read& q = r[size_t(k)];
        if (p.shoulder) {
            p.fwhm = p.area = NaN;
            for (int j : {k - 1, k + 1})
                if (j >= 0 && j < n && !(std::abs(peaks[size_t(j)].position - p.position) >= std::abs(p.overlap - p.position)))
                    p.overlap = peaks[size_t(j)].position;
            continue;
        }
        if (q.sharp >= 0) {
            p.fwhm = p.area = NaN;
            p.overlap = peaks[size_t(q.sharp)].position;
            continue;
        }
        if (q.near.empty() || q.lift < 0.1) {                          // stands alone: as measured
            // ... unless a sharp peak on it hides its foot: half the prominence is then not half the height
            const double own = q.half[0] + q.half[1];
            if (std::abs(q.beside - p.position) < 2 * std::max(p.width, own) && !(std::abs(p.fwhm - own) <= 0.15 * own)) {
                p.fwhm = p.area = NaN;
                p.overlap = q.beside;
            }
            continue;
        }
        auto tail = [&](int j) {
            const Read& o = r[size_t(j)];
            const double u = 2 * (peaks[size_t(j)].position - p.position) / o.own;
            return o.h / (1 + u * u);
        };
        double tails = 0;
        for (int j : q.near) tails += tail(j);
        const double lo = std::min(q.half[0], q.half[1]), hi = std::max(q.half[0], q.half[1]);
        if (q.h > 0 && std::isfinite(q.half[0]) && std::isfinite(q.half[1]) && hi <= 1.25 * lo && tails <= 0.08 * q.h) {
            p.fwhm = lo + hi;
            p.area = p.height * p.fwhm * 1.064;
            continue;
        }
        p.fwhm = p.area = NaN;
        // the neighbour in the way: one not separated at half height, else the one with the larger tail
        int best = -1;
        bool bestShut = false;
        for (int j : q.near) {
            const bool shut = !std::isfinite(q.half[j < k ? 0 : 1]);
            if (best < 0 || (shut && !bestShut) || (shut == bestShut && tail(j) > tail(best))) {
                best = j;
                bestShut = shut;
            }
        }
        p.overlap = peaks[size_t(best)].position;
    }
}

// ----------------------------------------------------------------------------- profiles
double lorentz(double x, double a, double x0, double w) {
    const double p[3] = {a, x0, w};
    return profileGrad(0, x, p, nullptr);
}
double gauss(double x, double a, double x0, double w) {
    const double p[3] = {a, x0, w};
    return profileGrad(1, x, p, nullptr);
}
double pvoigt(double x, double a, double x0, double w, double eta) {
    const double p[4] = {a, x0, w, eta};
    return profileGrad(2, x, p, nullptr);
}
double voigt(double x, double a, double x0, double wg, double wl) {
    const double p[4] = {a, x0, wg, wl};
    return profileGrad(3, x, p, nullptr);
}
double bwf(double x, double i0, double x0, double w, double q) {
    const double p[4] = {i0, x0, w, std::isfinite(q) ? 1.0 / q : 0.0};
    return profileGrad(4, x, p, nullptr);
}

const QStringList& profiles() {
    static const QStringList p = {"lorentz", "gauss", "pvoigt", "voigt", "bwf"};
    return p;
}

int profileParams(const QString& shape) { return kindOf(shape) < 2 ? 3 : 4; }

double profile(const QString& shape, double x, const double* p) { return profileGrad(kindOf(shape), x, p, nullptr); }

std::optional<double> area(const QString& shape, const double* p) {
    const double g = p[0] * p[2] * std::sqrt(M_PI / (4 * kLn2));
    switch (kindOf(shape)) {
    case 0: return M_PI * p[0] * p[2] / 2;
    case 1: return g;
    case 2: return p[3] * M_PI * p[0] * p[2] / 2 + (1 - p[3]) * g;
    case 4: return M_PI * p[0] * p[2] * (1 - p[3] * p[3]) / 2;          // above the asymptote I0/q²
    default: return std::nullopt;
    }
}

// ----------------------------------------------------------------------------- fitting
QString FitResult::table() const {
    QStringList rows;
    rows << QString("%1 %2 %3 %4 %5 %6").arg("position", 10).arg(QString("±"), 6).arg("height", 10).arg("fwhm", 8)
                .arg(QString("±"), 6).arg("area", 12);
    for (const FitPeak& p : peaks) {
        const QString note = p.uncertainty();
        rows << QString("%1 %2 %3 %4 %5 %6").arg(p.position, 10, 'f', 2).arg(p.positionErr, 6, 'f', 2)
                    .arg(p.height, 10, 'f', 1).arg(p.fwhm, 8, 'f', 2).arg(p.fwhmErr, 6, 'f', 2).arg(p.area, 12, 'f', 1) +
                    (note.isEmpty() ? QString() : QStringLiteral("  ") + note);
    }
    rows << QString("R² = %1, RMS residual = %2").arg(r2, 0, 'f', 5).arg(rms, 0, 'f', 2);
    return rows.join("\n");
}

QString FitPeak::uncertainty() const {
    if (!widthUncertain && !areaUncertain) return {};
    const QString what = widthUncertain ? QStringLiteral("width uncertain") : QStringLiteral("area uncertain");
    return std::isfinite(overlap) ? QStringLiteral("%1: overlaps with %2").arg(what).arg(overlap, 0, 'f', 0) : what;
}

namespace {

struct Region {                                               // the data inside a fit region
    Vec x, y;
    double xc = 0, step = 0, ymin = 0;
};

Region regionData(const Vec& x, const Vec& y, std::pair<double, double> region) {
    Region r;
    for (size_t i = 0; i < x.size(); ++i)
        if (x[i] >= region.first && x[i] <= region.second) { r.x.push_back(x[i]); r.y.push_back(y[i]); }
    if (r.x.empty()) throw Error("no data in this region");
    for (double v : r.x) r.xc += v;
    r.xc /= double(r.x.size());
    r.step = medianStep(r.x);
    r.ymin = *std::min_element(r.y.begin(), r.y.end());
    return r;
}

double startHeight(const Region& r, double x0) {
    size_t i = 0;
    for (size_t j = 1; j < r.x.size(); ++j)
        if (std::abs(r.x[j] - x0) < std::abs(r.x[i] - x0)) i = j;
    return std::max(r.y[i] - r.ymin, 1e-6);
}

// Standard error of a function of one component's parameters with gradient g (cov block from offset o).
double propagate(const Eigen::MatrixXd& cov, int o, const double* g, int n) {
    double v = 0;
    for (int a = 0; a < n; ++a)
        for (int b = 0; b < n; ++b) v += g[a] * g[b] * cov(o + a, o + b);
    return std::sqrt(std::max(v, 0.0));
}

// Bounded least squares from p0 within [lo, hi] (baseline offset and slope first, then the components).
//
// Overlapping peaks have several minima, and the start widths read from them are poor: `others` are further starts
// (fitImpl()). Each is followed until it gains little, the best one to its minimum; the first start keeps the
// result unless another is really lower. A start that ends as low as the best within the noise, with another
// width, makes that width uncertain.
constexpr double kSameChi2 = 4;                               // chi² difference the noise explains (2 sigma)
constexpr double kUncertain = 0.3;                            // relative standard error that is no longer a result

double voigtArea(double h, double wg, double wl) {            // closed form, for the error only
    return h * wg * std::sqrt(M_PI / (4 * kLn2)) / faddeeva({0, std::sqrt(kLn2) * wl / wg}).real();
}

FitResult solve(const Region& rg, const std::vector<int>& kinds, const QStringList& shapes, std::vector<double> p0,
                std::vector<double> lo, std::vector<double> hi, const QString& label,
                const std::vector<std::vector<double>>& others = {}) {
    const Vec& xr = rg.x;
    const Vec& yr = rg.y;
    std::vector<int> offsets;
    int o = 2;
    for (int k : kinds) {
        offsets.push_back(o);
        o += k < 2 ? 3 : 4;
    }
    const Eigen::Index m = Eigen::Index(p0.size());
    const Model model{xr, yr, rg.xc, kinds, offsets};
    const Eigen::VectorXd vlo = Eigen::Map<Eigen::VectorXd>(lo.data(), m), vhi = Eigen::Map<Eigen::VectorXd>(hi.data(), m);
    double sse = 0;
    Eigen::VectorXd p = boundedLeastSquares(model, Eigen::Map<Eigen::VectorXd>(p0.data(), m), vlo, vhi, 1e-15, &sse);
    // Two peaks of one profile can change places on the way: named in the order of the guesses, in every solution.
    std::vector<size_t> order(kinds.size());
    for (size_t k = 0; k < order.size(); ++k) order[k] = k;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return p0[size_t(offsets[a]) + 1] < p0[size_t(offsets[b]) + 1]; });
    auto named = [&](Eigen::VectorXd v) {
        for (size_t i = 1; i < order.size(); ++i)
            for (size_t j = i; j > 0; --j) {
                const int a = offsets[order[j - 1]], b = offsets[order[j]], n = kinds[order[j]] < 2 ? 3 : 4;
                if (kinds[order[j]] != kinds[order[j - 1]] || !(v(b + 1) < v(a + 1))) break;
                const Eigen::VectorXd t = v.segment(a, n);
                v.segment(a, n) = v.segment(b, n).eval();
                v.segment(b, n) = t;
            }
        return v;
    };
    std::vector<Eigen::VectorXd> ends;
    if (!others.empty()) {
        std::vector<double> endSse;
        size_t best = 0;
        for (const std::vector<double>& start : others) {
            double e = 0;
            Eigen::VectorXd v = boundedLeastSquares(model, Eigen::Map<const Eigen::VectorXd>(start.data(), m), vlo, vhi, 1e-4, &e, 60);
            endSse.push_back(e);
            if (e < endSse[best]) best = endSse.size() - 1;
            ends.push_back(v);
        }
        const double dof = double(std::max<Eigen::Index>(1, Eigen::Index(yr.size()) - m));
        ends.push_back(p);
        endSse.push_back(sse);
        if (endSse[best] < sse * (1 - 1e-6)) p = boundedLeastSquares(model, ends[best], vlo, vhi, 1e-15, &sse);
        p = named(p);
        size_t n = 0;                                         // only those the noise cannot tell from the best
        for (size_t i = 0; i < ends.size(); ++i)
            if (endSse[i] - sse < kSameChi2 * sse / dof) ends[n++] = named(ends[i]);
        ends.resize(n);
    }
    Eigen::VectorXd resid;
    Eigen::MatrixXd J;
    model.eval(p, resid, &J);
    const double dof = double(std::max<Eigen::Index>(1, Eigen::Index(yr.size()) - m));
    const double s2 = resid.squaredNorm() / dof;
    // covariance = s2 (J'J)^-1 from the singular values of J itself, its columns scaled to length 1 (heights are counts,
    // shapes are 0 to 1). A direction the data say nothing about gets a huge error, not none.
    Eigen::VectorXd scale = J.colwise().norm().transpose();
    for (Eigen::Index k = 0; k < m; ++k)
        if (!(scale(k) > 0)) scale(k) = 1;
    const Eigen::JacobiSVD<Eigen::MatrixXd> svd(J * scale.cwiseInverse().asDiagonal(), Eigen::ComputeThinU | Eigen::ComputeThinV);
    const Eigen::VectorXd sv = svd.singularValues();
    Eigen::MatrixXd V = Eigen::MatrixXd::Zero(m, m);
    for (Eigen::Index k = 0; k < sv.size(); ++k)              // 0: a parameter without effect (peak of height 0)
        if (sv(k) > 0) V.col(k) = svd.matrixV().col(k).cwiseQuotient(scale) / std::max(sv(k), 1e-10 * sv(0));
    const Eigen::MatrixXd cov = V * V.transpose() * s2;
    Eigen::VectorXd err(m);
    for (Eigen::Index k = 0; k < m; ++k) err(k) = std::sqrt(std::max(cov(k, k), 0.0));

    FitResult res;
    res.shape = label;
    res.baseline = {p(0), p(1)};
    res.x = xr;
    res.y = yr;
    for (size_t k = 0; k < kinds.size(); ++k) {
        const int kind = kinds[k], off = offsets[k];
        const double* q = p.data() + off;
        const double* e = err.data() + off;
        Vec comp(xr.size());
        for (size_t i = 0; i < xr.size(); ++i) comp[i] = profileGrad(kind, xr[i], q, nullptr);
        res.components.push_back(comp);
        FitPeak fp;
        fp.shape = shapes[int(k)];
        fp.position = q[1];
        fp.positionErr = e[1];
        fp.height = q[0];
        fp.heightErr = e[0];
        if (kind == 3) {
            const double fg = q[2], fl = q[3];
            fp.fwhm = 0.5346 * fl + std::sqrt(0.2166 * fl * fl + fg * fg);
            const double root = std::sqrt(0.2166 * fl * fl + fg * fg);
            const double gw[4] = {0, 0, fg / root, 0.5346 + 0.2166 * fl / root};
            fp.fwhmErr = propagate(cov, off, gw, 4);         // the two widths are strongly correlated
            const Vec dense = linspace(q[1] - 50 * fp.fwhm, q[1] + 50 * fp.fwhm, 20001);
            double a = 0.0, prev = profileGrad(kind, dense[0], q, nullptr);
            for (size_t i = 1; i < dense.size(); ++i) {
                const double cur = profileGrad(kind, dense[i], q, nullptr);
                a += (dense[i] - dense[i - 1]) * (cur + prev) / 2.0;
                prev = cur;
            }
            fp.area = a;
            double ga[4] = {0, 0, 0, 0};
            const double a0 = voigtArea(q[0], fg, fl), dw = 1e-4 * fp.fwhm;
            ga[0] = q[0] > 0 ? a0 / q[0] : 0;
            ga[2] = (voigtArea(q[0], fg + dw, fl) - a0) / dw;
            ga[3] = (voigtArea(q[0], fg, fl + dw) - a0) / dw;
            fp.areaErr = propagate(cov, off, ga, 4);
        } else if (kind == 4) {                               // bwf: report the maximum (see peaks.h)
            const double a = q[0], w = q[2], s = q[3];
            fp.position = q[1] + w * s / 2;
            const double gp[4] = {0, 1, s / 2, w / 2};
            fp.positionErr = propagate(cov, off, gp, 4);
            fp.height = a * (1 + s * s);
            const double gh[4] = {1 + s * s, 0, 0, 2 * a * s};
            fp.heightErr = propagate(cov, off, gh, 4);
            fp.fwhm = w * (1 + s * s) / (1 - s * s);
            const double dfs = w * 4 * s / ((1 - s * s) * (1 - s * s));
            const double gw[4] = {0, 0, (1 + s * s) / (1 - s * s), dfs};
            fp.fwhmErr = propagate(cov, off, gw, 4);
            fp.area = *area(QStringLiteral("bwf"), q);
            const double ga[4] = {M_PI * w * (1 - s * s) / 2, 0, M_PI * a * (1 - s * s) / 2, -M_PI * a * w * s};
            fp.areaErr = propagate(cov, off, ga, 4);
            fp.center = q[1];
            fp.centerErr = e[1];
            fp.q = s != 0 ? 1 / s : -std::numeric_limits<double>::infinity();
            fp.qErr = s != 0 ? e[3] / (s * s) : std::numeric_limits<double>::infinity();
        } else {
            fp.fwhm = q[2];
            fp.fwhmErr = e[2];
            fp.area = *area(fp.shape, q);
            const double cg = std::sqrt(M_PI / (4 * kLn2)), cl = M_PI / 2, n = q[0] * q[2];
            const double f = kind == 0 ? cl : kind == 1 ? cg : q[3] * cl + (1 - q[3]) * cg;
            const double ga[4] = {f * q[2], 0, f * q[0], n * (cl - cg)};
            fp.areaErr = propagate(cov, off, ga, kind == 2 ? 4 : 3);
        }
        if (kind == 2) fp.eta = q[3];
        // a peak below 3 standard errors of its height has no width; pinv gives no error at height 0
        fp.widthUncertain = !(fp.fwhmErr <= kUncertain * fp.fwhm) || !(fp.height > 3 * fp.heightErr) ||
                            fp.fwhm <= rg.step * 1.001 || fp.fwhm >= std::abs(xr.back() - xr.front());
        if (kind != 3) fp.widthUncertain |= q[2] <= vlo(off + 2) * 1.001 || q[2] >= vhi(off + 2) * 0.999;
        for (const Eigen::VectorXd& v : ends) {               // solutions that fit as well: the error spans them
            const double* o2 = v.data() + off;
            const double s = kind == 4 ? o2[3] : 0;
            const double w = kind == 3 ? 0.5346 * o2[3] + std::sqrt(0.2166 * o2[3] * o2[3] + o2[2] * o2[2]) : o2[2] * (1 + s * s) / (1 - s * s);
            const double dw = std::abs(w - fp.fwhm), da = std::abs((kind == 3 ? voigtArea(o2[0], o2[2], o2[3]) : *area(fp.shape, o2)) - fp.area);
            // bwf: another Γ with the same FWHM is a trade against the asymmetry, no less undecided
            if (dw > kUncertain * fp.fwhm || (kind == 4 && std::abs(o2[2] - q[2]) > kUncertain * q[2])) {
                fp.widthUncertain = true;
                fp.fwhmErr = std::max(fp.fwhmErr, dw);
            }
            if (fp.widthUncertain || da > kUncertain * fp.area) fp.areaErr = std::max(fp.areaErr, da);
        }
        fp.areaUncertain = fp.widthUncertain || !(fp.areaErr <= kUncertain * fp.area);
        res.peaks.push_back(fp);
    }
    for (FitPeak& a : res.peaks) {
        double near = std::numeric_limits<double>::infinity();
        for (const FitPeak& b : res.peaks) {
            const double d = std::abs(a.position - b.position);
            if (&a != &b && d < a.fwhm + b.fwhm && d < near) { near = d; a.overlap = b.position; }
        }
    }
    res.model.resize(xr.size());
    double ssRes = 0.0, mean = 0.0, ssTot = 0.0;
    for (size_t i = 0; i < xr.size(); ++i) {
        res.model[i] = model.value(p, xr[i], nullptr);
        ssRes += (yr[i] - res.model[i]) * (yr[i] - res.model[i]);
        mean += yr[i];
    }
    mean /= double(yr.size());
    for (double v : yr) ssTot += (v - mean) * (v - mean);
    if (ssTot == 0.0) ssTot = 1.0;
    res.r2 = 1 - ssRes / ssTot;
    res.rms = std::sqrt(ssRes / double(yr.size()));
    return res;
}

FitResult fitImpl(const Vec& x, const Vec& y, std::pair<double, double> region, const Vec& pos,
                  const std::vector<std::optional<double>>& fwhm, const QString& shape, bool fixPositions) {
    if (pos.empty()) throw Error("no peaks to fit in this region");
    const int kind = kindOf(shape), npk = int(pos.size());
    const Region rg = regionData(x, y, region);
    const double step = rg.step, ymin = rg.ymin;
    const double inf = std::numeric_limits<double>::infinity();
    std::vector<double> width;
    for (const auto& f : fwhm) width.push_back(std::max(f.value_or(10.0), 3 * step));
    // groups of peaks that may overlap: `common` is the geometric mean of the start widths of a group, `wide` the largest
    std::vector<double> common = width, wide = width;
    std::vector<bool> grouped(pos.size(), false);
    bool overlapping = false;
    std::vector<size_t> order(pos.size());
    for (size_t k = 0; k < order.size(); ++k) order[k] = k;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return pos[a] < pos[b]; });
    for (size_t a = 0; a < order.size();) {
        size_t b = a + 1;
        double sum = std::log(width[order[a]]), top = width[order[a]];
        for (; b < order.size() && pos[order[b]] - pos[order[b - 1]] < 1.5 * (width[order[b]] + width[order[b - 1]]); ++b) {
            sum += std::log(width[order[b]]);
            top = std::max(top, width[order[b]]);
        }
        for (size_t k = a; k < b; ++k) {
            common[order[k]] = std::exp(sum / double(b - a));
            wide[order[k]] = top;
            grouped[order[k]] = b - a > 1;
        }
        overlapping |= b - a > 1;
        a = b;
    }
    auto start = [&](const std::vector<double>& ws, double eta) {
        std::vector<double> p = {ymin, 0.0};
        for (size_t k = 0; k < pos.size(); ++k) {
            const double h = startHeight(rg, pos[k]), w = std::max(ws[k], 1.5 * step);
            if (kind == 3) p.insert(p.end(), {h, pos[k], w * (1 - eta), w * eta});
            else p.insert(p.end(), {h, pos[k], w});
            if (kind == 2) p.push_back(eta);
            if (kind == 4) p.push_back(-0.1);
        }
        return p;
    };
    const std::vector<double> p0 = start(width, 0.5);
    std::vector<double> lo = {-inf, -inf}, hi = {inf, inf};
    for (int k = 0; k < npk; ++k) {
        const double x0 = pos[size_t(k)], w = wide[size_t(k)];
        const double tol = fixPositions ? 1e-6 : std::max(3 * w, 10 * step);
        lo.insert(lo.end(), {0, x0 - tol, kind == 3 ? 1e-3 : step});
        hi.insert(hi.end(), {inf, x0 + tol, 20 * w + 50});
        if (kind >= 2) {
            lo.push_back(kind == 2 ? 0 : kind == 3 ? 1e-3 : -0.5);
            hi.push_back(kind == 2 ? 1 : kind == 3 ? 20 * w + 50 : 0.5);
        }
    }
    std::vector<std::vector<double>> others;
    if (overlapping) {
        // equal widths, equal and half or double, and every second peak of a group wide or narrow
        for (const auto [even, odd, eta] : {std::tuple{1.0, 1.0, 0.9}, {0.5, 0.5, 0.5}, {2.0, 2.0, 0.5}, {2.0, 0.6, 0.5}, {0.6, 2.0, 0.5}}) {
            std::vector<double> w = width;
            for (size_t i = 0; i < order.size(); ++i)
                if (const size_t k = order[i]; grouped[k]) w[k] = common[k] * (i % 2 ? odd : even);
            others.push_back(start(w, eta));
        }
    }
    QStringList shapes;
    for (int k = 0; k < npk; ++k) shapes << shape;
    return solve(rg, std::vector<int>(size_t(npk), kind), shapes, p0, lo, hi, shape, others);
}

}  // namespace

FitResult fitComponents(const Vec& x, const Vec& y, std::pair<double, double> region,
                        const std::vector<Component>& components) {
    if (components.empty()) throw Error("no peaks to fit in this region");
    const Region rg = regionData(x, y, region);
    const double inf = std::numeric_limits<double>::infinity();
    std::vector<double> p0 = {rg.ymin, 0.0}, lo = {-inf, -inf}, hi = {inf, inf};
    std::vector<int> kinds;
    QStringList shapes;
    auto orElse = [](double v, double d) { return std::isnan(v) ? d : v; };
    for (const Component& c : components) {
        const int kind = kindOf(c.shape);
        kinds.push_back(kind);
        shapes << c.shape;
        const double w = std::max(c.fwhm, 3 * rg.step);
        const double tol = std::max(3 * w, 10 * rg.step);
        const double plo = orElse(c.posLo, c.position - tol), phi = orElse(c.posHi, c.position + tol);
        const double wlo = orElse(c.fwhmLo, rg.step), whi = orElse(c.fwhmHi, 20 * w + 50);
        const double h = std::isnan(c.height) ? startHeight(rg, c.position) : c.height;
        const double x0 = std::clamp(c.position, plo, phi);
        if (kind == 3) {
            p0.insert(p0.end(), {h, x0, w / 2, w / 2});
            lo.insert(lo.end(), {0, plo, std::max(1e-3, wlo / 2), std::max(1e-3, wlo / 2)});
            hi.insert(hi.end(), {inf, phi, whi, whi});
            continue;
        }
        p0.insert(p0.end(), {h, x0, std::clamp(w, wlo, whi)});
        lo.insert(lo.end(), {0, plo, wlo});
        hi.insert(hi.end(), {inf, phi, whi});
        if (kind == 2) {
            p0.push_back(0.5);
            lo.push_back(0);
            hi.push_back(1);
        } else if (kind == 4) {
            p0.push_back(std::clamp(c.invQ, -0.5, 0.5));
            lo.push_back(-0.5);
            hi.push_back(0.5);
        }
    }
    return solve(rg, kinds, shapes, p0, lo, hi, shapes.join('+'));
}

FitResult fit(const Vec& x, const Vec& y, std::pair<double, double> region,
              const std::optional<std::vector<Peak>>& guesses, const QString& shape, bool fixPositions) {
    std::vector<Peak> g;
    if (guesses) {
        g = *guesses;
    } else {             // pick on the whole spectrum (a noise estimate from a zoomed band is far too high)
        for (const Peak& p : pick(x, y, 4.0))
            if (region.first <= p.position && p.position <= region.second) g.push_back(p);
    }
    Vec pos;
    std::vector<std::optional<double>> w;
    for (const Peak& p : g) {
        pos.push_back(p.position);
        std::optional<double> f;
        for (const Peak& q : g)                               // the first guess at this position
            if (q.position == p.position) { f = q.startWidth(); break; }
        w.push_back(f);
    }
    return fitImpl(x, y, region, pos, w, shape, fixPositions);
}

FitResult fit(const Vec& x, const Vec& y, std::pair<double, double> region, const Vec& positions,
              const QString& shape, bool fixPositions) {
    return fitImpl(x, y, region, positions, std::vector<std::optional<double>>(positions.size()), shape, fixPositions);
}

}  // namespace lr::peaks
