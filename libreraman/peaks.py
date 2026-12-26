"""
Peak picking and peak fitting (deconvolution of overlapping bands).

pick()  - noise-based detection: peaks above `snr` times the noise, with sub-pixel position, height,
          FWHM, area and S/N; optional shoulder detection from the second derivative.
fit()   - least-squares fit of a sum of profiles (lorentz, gauss, pvoigt, voigt) plus a linear baseline
          in a region, with standard errors from the Jacobian.
"""

from dataclasses import dataclass, field

import numpy as np
from scipy.optimize import least_squares
from scipy.signal import find_peaks, peak_widths, savgol_filter
from scipy.special import voigt_profile, wofz


@dataclass
class Peak:
    position: float
    height: float
    fwhm: float
    area: float
    snr: float
    shoulder: bool = False
    overlap: float = float("nan")   # neighbour that makes FWHM and area unreadable (both are then NaN)
    width: float = float("nan")     # width at half prominence: a start value for fit(), not a result


def noise_level(y):
    """Robust noise estimate (sigma) from the first difference (insensitive to peaks and baseline)."""
    d = np.diff(np.asarray(y, float))
    return 1.4826 * np.median(np.abs(d - np.median(d))) / np.sqrt(2) or 1e-12


def mark_overlaps(x, y, peaks):
    """Empty (NaN) FWHM and area of the peaks in `peaks` (sorted by position) whose width at half height cannot be
    read because of a neighbour, and name that neighbour in `overlap`. `width` stays, as start value of a fit.

    The peak's own baseline is the line through the lowest points on both sides of the peak and its neighbours.
    Where a valley beside the peak lies above it, the width is read at half height above that line, not at half
    the prominence. It is not readable if that level is not reached before a neighbour, if the half widths on the
    two sides differ by more than 25 %, or if the neighbours' tails (Lorentzian) give over 8 % of the height."""
    x = np.asarray(x, float)
    n = len(peaks)
    if n == 0 or len(x) < 7:
        return peaks
    if x[0] > x[-1]:
        x, y = x[::-1], np.asarray(y, float)[::-1]
    ys = savgol_filter(np.asarray(y, float), 7, 3)
    pos = [p.position for p in peaks]
    at = [int(np.argmin(np.abs(x - v))) for v in pos]

    def under(j, k):
        """Peak j is a broad background under the sharp peak k: at least 5 times as wide, a tenth of the curvature."""
        a, b = peaks[j], peaks[k]
        return a.width >= 5 * b.width and b.snr / b.width ** 2 >= 10 * a.snr / a.width ** 2

    sigma = noise_level(np.asarray(y, float))

    def sharp_on(j, k):
        """Sharp peak j on the broad peak k. A shoulder's width is not measured: always a neighbour."""
        return under(k, j) and not peaks[j].shoulder

    def beside(k, d):
        j = k + d
        while 0 <= j < n and (under(j, k) or sharp_on(j, k)):
            j += d
        return j if 0 <= j < n and abs(pos[j] - pos[k]) < 4 * max(peaks[j].width, peaks[k].width) else None

    def read(k):
        """Own baseline (level at the peak, height above it, half widths left and right; NaN: not reached)."""
        side = {-1: beside(k, -1), 1: beside(k, 1)}
        near = [j for j in side.values() if j is not None]
        reach = 2.5 * max([peaks[k].width] + [min(peaks[j].width, 5 * peaks[k].width) for j in near])
        first, last = min([k] + near), max([k] + near)
        a, b = int(np.searchsorted(x, pos[first] - reach)), int(np.searchsorted(x, pos[last] + reach, "right"))
        ia = a + int(np.argmin(ys[a:at[first] + 1]))
        ib = at[last] + int(np.argmin(ys[at[last]:max(b, at[last] + 1)]))
        slope = (ys[ib] - ys[ia]) / (x[ib] - x[ia]) if ib > ia else 0.0
        line = ys[ia] + slope * (x - x[ia])
        z = ys - line
        h = z[at[k]]
        half = []
        for d in (-1, 1):
            i, stop = at[k], (at[side[d]] if side[d] is not None else (0 if d < 0 else len(x) - 1))
            while i != stop and z[i] > h / 2:
                i += d
            half.append(np.nan if z[i] > h / 2 or i == at[k] else
                        abs(x[i - d] + (z[i - d] - h / 2) / (z[i - d] - z[i]) * (x[i] - x[i - d]) - pos[k]))
        lift = max([float(np.min(z[min(at[j], at[k]):max(at[j], at[k]) + 1])) / h for j in near], default=0.0) if h > 0 else 1.0
        return near, h, half, lift

    r = [read(k) for k in range(n)]
    # width for the estimate of a neighbour's tail: twice the smaller half width that can be read
    own = []
    for k in range(n):
        ok = [v for v in r[k][2] if np.isfinite(v)]
        own.append(2 * min(ok) if ok else peaks[k].width)
    for k, p in enumerate(peaks):
        near, h, half, lift = r[k]
        if p.shoulder:
            j = min((j for j in range(n) if j != k), key=lambda j: abs(pos[j] - pos[k]), default=None)
            p.fwhm = p.area = float("nan")
            p.overlap = pos[j] if j is not None else float("nan")
            continue
        on = [j for j in range(n) if j != k and sharp_on(j, k)]
        # a sharp peak whose tail reaches the summit or a half height
        reach = [max((peaks[j].snr * sigma / (1 + (2 * (c - pos[j]) / peaks[j].width) ** 2)
                      for c in (pos[k], pos[k] - half[0], pos[k] + half[1]) if np.isfinite(c)), default=0.0) for j in on]
        if on and max(reach) > 0.08 * h:
            p.fwhm = p.area = float("nan")
            p.overlap = pos[on[int(np.argmax(reach))]]
            continue
        if not near or lift < 0.1:
            # as measured, unless a sharp peak hides the foot: half the prominence is then not half the height
            whole = half[0] + half[1]
            if on:
                q = min((pos[j] for j in on), key=lambda v: abs(v - pos[k]))
                if abs(q - pos[k]) < 2 * np.fmax(p.width, whole) and not abs(p.fwhm - whole) <= 0.15 * whole:
                    p.fwhm = p.area = float("nan")
                    p.overlap = q
            continue
        tail = [r[j][1] / (1 + (2 * (pos[j] - pos[k]) / own[j]) ** 2) for j in near]
        if h > 0 and np.all(np.isfinite(half)) and max(half) <= 1.25 * min(half) and sum(tail) <= 0.08 * h:
            p.fwhm = float(sum(half))
            p.area = float(p.height * p.fwhm * 1.064)
            continue
        p.fwhm = p.area = float("nan")
        # the neighbour in the way: the one not separated at half height, else the one with the larger tail
        shut = [j for j in near if not np.isfinite(half[0 if j < k else 1])]
        p.overlap = pos[max(shut or near, key=lambda j: tail[near.index(j)])]
    return peaks


def pick(x, y, snr=5.0, min_fwhm=2.0, shoulders=False, xmin=None, xmax=None):
    """Find peaks in a baseline-corrected spectrum. Returns a list of Peak, sorted by position."""
    x = np.asarray(x, float)
    y = np.asarray(y, float)
    m = np.ones_like(x, bool)
    if xmin is not None:
        m &= x >= xmin
    if xmax is not None:
        m &= x <= xmax
    x, y = x[m], y[m]
    if len(y) < 7:
        return []
    sigma = noise_level(y)
    step = abs(np.median(np.diff(x)))
    ys = savgol_filter(y, 7, 3)
    idx, props = find_peaks(ys, prominence=snr * sigma, width=max(1.0, min_fwhm / step / 2))
    w = peak_widths(ys, idx, rel_height=0.5)[0]
    out = []
    for k, i in enumerate(idx):
        pos = _subpixel(x, ys, i)
        fwhm = float(w[k] * step)
        out.append(Peak(pos, float(ys[i]), fwhm, float(ys[i] * fwhm * 1.064), float(props["prominences"][k] / sigma)))
    if shoulders:
        d2 = savgol_filter(y, 11, 3, deriv=2)
        s2 = noise_level(d2)
        cand, _ = find_peaks(-d2, prominence=snr * s2 * 2)
        hw = max(3, int(round(min_fwhm * 2 / step)))
        for i in cand:
            lo_, hi_ = max(0, i - hw), min(len(ys), i + hw + 1)
            on_flank = ys[i] > np.min(ys[lo_:hi_]) + 3 * snr * sigma      # not in a valley between peaks
            monotone = (ys[lo_] - ys[i]) * (ys[i] - ys[hi_ - 1]) > 0       # rising or falling through i
            if (all(abs(x[i] - p.position) > 1.5 * max(p.fwhm, 4 * step) for p in out) and ys[i] > snr * sigma
                    and on_flank and monotone):
                out.append(Peak(float(x[i]), float(ys[i]), float(4 * step), float(ys[i] * 4 * step), float(ys[i] / sigma),
                                shoulder=True))
    out = sorted(out, key=lambda p: p.position)
    for p in out:
        p.width = p.fwhm
    return mark_overlaps(x, y, out)


def _subpixel(x, y, i):
    if 0 < i < len(y) - 1:
        a, b, c = y[i - 1], y[i], y[i + 1]
        den = a - 2 * b + c
        off = 0.5 * (a - c) / den if den else 0.0
        off = max(-0.5, min(0.5, off))
        return float(x[i] + off * (x[i + 1] - x[i - 1]) / 2)
    return float(x[i])


# ----------------------------------------------------------------------------- profiles
def lorentz(x, a, x0, w):
    """a = height, w = FWHM."""
    return a / (1 + ((x - x0) / (w / 2)) ** 2)


def gauss(x, a, x0, w):
    return a * np.exp(-4 * np.log(2) * ((x - x0) / w) ** 2)


def pvoigt(x, a, x0, w, eta):
    return eta * lorentz(x, a, x0, w) + (1 - eta) * gauss(x, a, x0, w)


def voigt(x, a, x0, wg, wl):
    sg = max(wg, 1e-9) / (2 * np.sqrt(2 * np.log(2)))
    gl = max(wl, 1e-9) / 2
    v = voigt_profile(x - x0, sg, gl)
    return a * v / voigt_profile(0.0, sg, gl)


PROFILES = {"lorentz": (lorentz, 3), "gauss": (gauss, 3), "pvoigt": (pvoigt, 4), "voigt": (voigt, 4)}


def _area(shape, p):
    if shape == "lorentz":
        return np.pi * p[0] * p[2] / 2
    if shape == "gauss":
        return p[0] * p[2] * np.sqrt(np.pi / (4 * np.log(2)))
    if shape == "pvoigt":
        return p[3] * np.pi * p[0] * p[2] / 2 + (1 - p[3]) * p[0] * p[2] * np.sqrt(np.pi / (4 * np.log(2)))
    return None   # voigt: integrated numerically


@dataclass
class FitResult:
    shape: str
    peaks: list                      # dicts: position, height, fwhm, area (+ _err)
    baseline: tuple                  # (offset, slope) at the region centre
    x: np.ndarray = field(repr=False)
    y: np.ndarray = field(repr=False)
    model: np.ndarray = field(repr=False)
    components: list = field(repr=False)
    r2: float = 0.0
    rms: float = 0.0

    def table(self):
        rows = [f"{'position':>10} {'±':>6} {'height':>10} {'fwhm':>8} {'±':>6} {'area':>12}"]
        for p in self.peaks:
            rows.append(f"{p['position']:10.2f} {p['position_err']:6.2f} {p['height']:10.1f} "
                        f"{p['fwhm']:8.2f} {p['fwhm_err']:6.2f} {p['area']:12.1f}" + ("  " + p["note"] if p.get("note") else ""))
        rows.append(f"R² = {self.r2:.5f}, RMS residual = {self.rms:.2f}")
        return "\n".join(rows)


def fit(x, y, region, guesses=None, shape="pvoigt", fix_positions=False):
    """Fit `shape` profiles in region (xmin, xmax). guesses: positions (or Peak list); default: pick()."""
    x = np.asarray(x, float)
    y = np.asarray(y, float)
    m = (x >= region[0]) & (x <= region[1])
    xr, yr = x[m], y[m]
    if guesses is None:          # pick on the whole spectrum (a noise estimate from a zoomed band is far too high)
        guesses = [p for p in pick(x, y, snr=4) if region[0] <= p.position <= region[1]]
    pos = [g.position if isinstance(g, Peak) else float(g) for g in guesses]
    if not pos:
        raise ValueError("no peaks to fit in this region")
    fn, npar = PROFILES[shape]
    xc = xr.mean()
    step = abs(np.median(np.diff(xr)))
    lo, hi = [-np.inf, -np.inf], [np.inf, np.inf]
    width = [max(next((g.width if np.isfinite(g.width) else g.fwhm for g in guesses if isinstance(g, Peak) and g.position == x0),
                      10.0), 3 * step) for x0 in pos]
    # groups of peaks that may overlap: geometric mean and largest of their start widths (as in cpp/src/core/peaks.cpp)
    common, wide, order = list(width), list(width), sorted(range(len(pos)), key=lambda k: pos[k])
    grouped = [False] * len(pos)
    a = 0
    while a < len(order):
        b = a + 1
        while b < len(order) and pos[order[b]] - pos[order[b - 1]] < 1.5 * (width[order[b]] + width[order[b - 1]]):
            b += 1
        group = order[a:b]
        for k in group:
            common[k] = float(np.exp(np.mean([np.log(width[j]) for j in group]))) if b - a > 1 else width[k]
            wide[k] = max(width[j] for j in group)
            grouped[k] = b - a > 1
        a = b

    def start(ws, eta):
        out = [float(np.min(yr)), 0.0]
        for x0, w in zip(pos, ws):
            i = int(np.argmin(np.abs(xr - x0)))
            w = max(w, 1.5 * step)
            out += [max(float(yr[i] - np.min(yr)), 1e-6), x0]
            out += [w] if npar == 3 else [w, eta] if shape == "pvoigt" else [w * (1 - eta), w * eta]
        return out

    for x0, w in zip(pos, wide):
        tol = 1e-6 if fix_positions else max(3 * w, 10 * step)
        if shape in ("lorentz", "gauss"):
            lo += [0, x0 - tol, step]
            hi += [np.inf, x0 + tol, 20 * w + 50]
        elif shape == "pvoigt":
            lo += [0, x0 - tol, step, 0]
            hi += [np.inf, x0 + tol, 20 * w + 50, 1]
        else:
            lo += [0, x0 - tol, 1e-3, 1e-3]
            hi += [np.inf, x0 + tol, 20 * w + 50, 20 * w + 50]

    def model(p, xx):
        out = p[0] + p[1] * (xx - xc)
        for k in range(len(pos)):
            out = out + fn(xx, *p[2 + k * npar: 2 + (k + 1) * npar])
        return out

    def solve(p0, **kw):
        return least_squares(lambda p: model(p, xr) - yr, np.clip(p0, lo, hi), bounds=(lo, hi), x_scale="jac", **kw)

    def fwhm_of(p, k):
        q = p[2 + k * npar: 2 + (k + 1) * npar]
        return 0.5346 * q[3] + np.sqrt(0.2166 * q[3] ** 2 + q[2] ** 2) if shape == "voigt" else q[2]

    def area_of(q):
        """Area for the error (voigt: closed form)."""
        if shape != "voigt":
            return _area(shape, q)
        return q[0] * q[2] * np.sqrt(np.pi / (4 * np.log(2))) / wofz(1j * np.sqrt(np.log(2)) * q[3] / q[2]).real

    def named(v, by=None):
        """Peaks that changed places: named in the order of the guesses."""
        by, out = v if by is None else by, v.copy()
        for k, j in zip(order, sorted(order, key=lambda j: by[3 + j * npar])):
            out[2 + k * npar: 2 + (k + 1) * npar] = v[2 + j * npar: 2 + (j + 1) * npar]
        return out

    res = solve(start(width, 0.5), max_nfev=20000)
    # overlapping peaks have several minima: further starts, the lowest residual counts. One that ends as low within
    # the noise (chi2 + 4) with another width makes that width uncertain.
    ends = []
    if any(grouped):
        for even, odd, eta in ((1, 1, 0.9), (0.5, 0.5, 0.5), (2, 2, 0.5), (2, 0.6, 0.5), (0.6, 2, 0.5)):
            ws = list(width)
            for i, k in enumerate(order):
                if grouped[k]:
                    ws[k] = common[k] * (odd if i % 2 else even)
            r = solve(start(ws, eta), ftol=1e-4, max_nfev=60)
            ends.append((r.cost, r.x))
        ends.append((res.cost, res.x))
        cost, v = min(ends, key=lambda e: e[0])
        if cost < res.cost * (1 - 1e-6):
            res = solve(v, max_nfev=20000)
        ends = [named(v) for c, v in ends if c - res.cost < 4 * res.cost / max(1, len(yr) - len(v))]
        swap = named(np.arange(len(res.x), dtype=float), res.x).astype(int)
    else:
        swap = np.arange(len(res.x))
    p, jac = res.x[swap], res.jac[:, swap]
    resid = res.fun
    dof = max(1, len(yr) - len(p))
    s2 = float(resid @ resid) / dof
    try:
        # from the singular values of J itself, columns scaled to length 1; an undecided direction gets a huge error
        scale = np.linalg.norm(jac, axis=0)
        scale[~(scale > 0)] = 1
        _, sv, vt = np.linalg.svd(jac / scale, full_matrices=False)
        half = vt[sv > 0].T / scale[:, None] / np.maximum(sv[sv > 0], 1e-10 * sv[0])
        cov = half @ half.T * s2
        err = np.sqrt(np.clip(np.diag(cov), 0, None))
    except np.linalg.LinAlgError:
        cov = np.full((len(p), len(p)), np.nan)
        err = np.full(len(p), np.nan)
    peaks, comps = [], []
    for k in range(len(pos)):
        q = p[2 + k * npar: 2 + (k + 1) * npar]
        e = err[2 + k * npar: 2 + (k + 1) * npar]
        comp = fn(xr, *q)
        comps.append(comp)
        if shape == "voigt":
            fg, fl = q[2], q[3]
            fwhm = 0.5346 * fl + np.sqrt(0.2166 * fl ** 2 + fg ** 2)
            root = np.sqrt(0.2166 * fl ** 2 + fg ** 2)
            d = np.array([fg / root, 0.5346 + 0.2166 * fl / root])
            i = 4 + k * npar                         # the two widths are strongly correlated
            fwhm_err = float(np.sqrt(max(d @ cov[i:i + 2, i:i + 2] @ d, 0)))
            dense = np.linspace(q[1] - 50 * fwhm, q[1] + 50 * fwhm, 20001)
            area = float(np.trapezoid(fn(dense, *q), dense) if hasattr(np, "trapezoid") else np.trapz(fn(dense, *q), dense))
        else:
            fwhm, fwhm_err = float(q[2]), float(e[2])
            area = float(_area(shape, q))
        d = {"position": float(q[1]), "position_err": float(e[1]), "height": float(q[0]), "height_err": float(e[0]),
             "fwhm": float(fwhm), "fwhm_err": fwhm_err, "area": area}
        if shape == "pvoigt":
            d["eta"] = float(q[3])
        i, a0 = 2 + k * npar, area_of(q)
        grad = np.array([(area_of(q + dq) - a0) / max(dq.sum(), 1e-300) for dq in np.diag(1e-5 * np.maximum(np.abs(q), 1e-3))])
        area_err = float(np.sqrt(max(grad @ cov[i:i + npar, i:i + npar] @ grad, 0)))
        d["width_uncertain"] = bool(not fwhm_err <= 0.3 * fwhm or not q[0] > 3 * e[0] or fwhm <= 1.001 * step
                                    or fwhm >= abs(xr[-1] - xr[0])
                                    or any(abs(fwhm_of(v, k) - fwhm) > 0.3 * fwhm for v in ends))
        for v in ends:                                 # solutions that fit as well: the errors span them
            dw, da = abs(fwhm_of(v, k) - fwhm), abs(area_of(v[i:i + npar]) - area)
            if dw > 0.3 * fwhm:
                d["fwhm_err"] = float(max(d["fwhm_err"], dw))
            if d["width_uncertain"] or da > 0.3 * area:
                area_err = float(max(area_err, da))
        d["area_err"] = area_err
        d["area_uncertain"] = bool(d["width_uncertain"] or not area_err <= 0.3 * area)
        peaks.append(d)
    for d in peaks:
        d["note"] = "width uncertain" if d["width_uncertain"] else "area uncertain" if d["area_uncertain"] else ""
        near = [o for o in peaks if o is not d and abs(o["position"] - d["position"]) < d["fwhm"] + o["fwhm"]]
        if d["note"] and near:
            d["note"] += f": overlaps with {min(near, key=lambda o: abs(o['position'] - d['position']))['position']:.0f}"
    mod = model(p, xr)
    ss_res = float(np.sum((yr - mod) ** 2))
    ss_tot = float(np.sum((yr - yr.mean()) ** 2)) or 1.0
    return FitResult(shape, peaks, (float(p[0]), float(p[1])), xr, yr, mod, comps,
                     1 - ss_res / ss_tot, float(np.sqrt(ss_res / len(yr))))
