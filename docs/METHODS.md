# LibreRaman — methods and references

What LibreRaman calculates, how, and when to trust it. Numbers in brackets refer to the list at the end. Raw data
are never changed: every correction below is a processing step on a copy, and the file keeps the raw counts.

## Raman shift and wavelength calibration

The detector pixel p gives a wavelength from the factory polynomial λ(p) = c₀ + c₁p + c₂p² + c₃p³ (the
instrument's own coefficients), and the Raman shift is ν̃ = 10⁷/λ<sub>laser</sub> − 10⁷/λ(p) (nm in, cm⁻¹ out).

**Calibration ▸ Calibrate** corrects this with standards of known band positions. Each reference band has a
tolerance: 0.5 cm⁻¹ for the ASTM E1840 values [1] (and indene), 2 cm⁻¹ for other literature values. Peaks are found in the
background-subtracted spectrum and matched to the reference bands within ±12 cm⁻¹. LibreRaman then fits a
**correction** to the factory calibration, Δ(p) = reference − factory(p), not a free polynomial. A free polynomial
through bands on a small part of the detector extrapolates wildly: carbon tetrachloride alone, fitted with a cubic,
puts the far end of the detector tens of thousands of cm⁻¹ off.
- The degree of the correction follows from how much of the detector the matched bands cover, how many there are and
  how large the gaps are (offset for one band). A degree can also be chosen by hand.
- Inside the matched range the correction is a weighted polynomial; outside it, it continues as a straight line.
- The result is stored as one 6th-degree polynomial over the whole detector (what the instrument evaluates), so the
  continuation outside the matched range is close to, not exactly, linear.
- Several standards can be combined.

**When to trust it:** the residuals of the matched bands should be within their tolerance and show no trend; the
checklist asks for an RMS below 3 cm⁻¹ when the fit has spare degrees of freedom. Outside the range the standards
cover, the shift is the factory calibration plus a near-linear continuation: choose standards that span the region
you report.

## Intensity (instrument-response) correction

Detector, grating and filters weight every shift differently, so band ratios far apart in the spectrum (2D/G, D/G
with a strong background) depend on the instrument. A reference with a known relative emission T(ν̃) is measured,
M(ν̃) = R(ν̃)·T(ν̃). The measurement is despiked and smoothed (41-point Savitzky–Golay), and the correction factor
F = T/M, normalised to a median of 1, turns any spectrum measured the same way into relative intensities, S·F [2]. References:
- **NIST SRM 2242**, luminescent glass for 532 nm: a 5th-degree polynomial in the Raman shift, certified from 150 to
  4000 cm⁻¹ [2, 3]. The program uses the coefficients of NIST's 2013 certificate. The instrument's factory file
  carries other coefficients (constant term 0.0972 against 0.0370): those are the certificate values of SRM 2241,
  the glass for 785 nm, and are not used.
- **NIST SRM 2242a**, the successor glass for 532 nm: a linearly shifted log-normal curve,
  I = H·exp(−ln2/(ln ρ)²·[ln((ν̃ − x₀)(ρ² − 1)/(wρ) + 1)]²) + m·ν̃ + b, with the certified mean values H = 0.99747,
  w = 3100.6 cm⁻¹, ρ = 1.1573, x₀ = 2972.1 cm⁻¹, m = −3.7168·10⁻⁶ cm, b = 0.012864, certified from 150 to 4000 cm⁻¹
  (at 20–25 °C) [3]. The two glasses are different materials: the curve must be the one of the glass measured. The
  saved correction and every corrected result name it ("NIST SRM 2242" or "NIST SRM 2242a").
- **A tungsten-halogen lamp** of known colour temperature: Planck photon flux (tungsten is not a perfect blackbody;
  good to a few per cent).
- **A table** from a certificate (shift, relative intensity).

The valid range is where the shift is above 150 cm⁻¹, the reference curve is defined and the smoothed measurement is
above 5 % of its maximum; the longest such stretch is kept and its ends trimmed. Outside it, F keeps its edge
values. The whole measurement is refused when its median signal is below 50× its noise.

**When to trust it:** only inside the valid range (the program warns when it is narrower than 1500 cm⁻¹ or when F
varies by more than 30×). The anti-Stokes side is not corrected: it gets the factor of the lower edge. Re-measure the reference after anything in the
optical path changes.

## Spectrum processing

- **Cosmic-ray removal, one spectrum:** a point is a spike when it rises more than *threshold* × noise (default 8)
  above the median of the 5 points centred on it, and that excess is most of its height above the local background
  (41-point median). Noise is 1.4826 × the median absolute deviation (MAD) of those residuals, a robust standard
  deviation [4]. Spikes, and neighbours more than 3 × noise above their median, are replaced by the median. One
  scan cannot tell a band with a FWHM of 2 pixels or less from a cosmic ray: such a band is lowered too (to about half).
  Switch the removal off, or measure several scans, where bands are that narrow.
- **Averaging scans:** the scans of one spectrum are averaged without rejecting single scans; use cosmic-ray
  removal (above) on the average.
- **Calibration and quick check, 3 scans or more:** the plain mean, except where one scan alone is more than 8 σ above
  every other scan and above the value expected from the others (a straight line through the surrounding 12 pixels on
  each side), at most 3 pixels wide. That value is replaced by the expected one. On a band narrower than these
  surroundings it must also be 30 % above every other scan. An excess that a shift of the band explains, and saturated
  pixels, are left as they are.
- **Smoothing:** Savitzky–Golay [7], default window 9, order 3; derivatives default to window 11.
- **Baselines** are fitted above 150 cm⁻¹ (adjustable), where the edge filter lets the signal through; below it the
  baseline equals the data. With fewer than 16 points above the limit the whole spectrum is used.
  - *ALS*, asymmetric least squares [8]; *arPLS* [9] and *airPLS* [10], its reweighted variants: smooth curves that
    stay under the bands. Strength sets the smoothness λ.
  - *Modified polynomial* [11]: a polynomial is fitted, points above it are lowered to it, and it is fitted again.
  - *SNIP* [12, 13]: iterative peak clipping; *SNIP 4th order* [14] follows curved fluorescence backgrounds.
  - *Rolling ball*: a flat minimum then maximum filter of the given half-width (a morphological opening), then a
    moving average.

  **When to trust it:** every baseline method can cut into broad bands or leave fluorescence under narrow ones.
  Look at the baseline drawn on the spectrum; compare two methods when areas or ratios matter.
- **Fluorescence check:** the median 4th-order SNIP background over 150–3500 cm⁻¹ divided by the strongest band
  above it. Clear liquids give 0.01–0.05. When the ratio is 1 or more and the background is above 1000 counts, the
  program says that fluorescence dominates.
- **Normalisation:** to the maximum, the area, or a chosen band.

## Signal-to-noise, acquisition checks

- **Noise:** the robust standard deviation of the second differences over 150–3500 cm⁻¹,
  1.4826 × MAD(y<sub>i−1</sub> − 2y<sub>i</sub> + y<sub>i+1</sub>) / √6. A second difference of independent noise has
  six times its variance [6]; bands and smooth backgrounds hardly affect it.
- **S/N** = height of a band above a SNIP background, divided by that noise.
- **Acquire until S/N:** frames are added until the target is reached (at least 3 frames), the time limit runs
  out, or the sample changes.
- **Laser damage:** the mean of about the first third of the frames is compared with the last third:
  - band shift: more than 2.5 cm⁻¹ and 3 % of the band width;
  - loss of band height: the summed height of the bands falls by more than 15 %;
  - rising background: the rise is more than 20 % of the early background or of the tallest early band, whichever
    is larger;
  - each change also above 4 noise standard deviations.

  Dark samples heat under the beam; the averaged spectrum then looks clean and is wrong. The result is advice and a
  flag in the file; stopping on damage is optional (from 6 frames).
- **Repeated measurements of one vial:** each spectrum is scaled to unit norm over 150–3500 cm⁻¹, then its distance
  from the point-wise median spectrum is taken (Euclidean, divided by the median spectrum's norm). Only the shape
  counts: a repeat that is just weaker or stronger is not flagged. A spectrum is flagged when its modified z-score
  0.6745(d<sub>i</sub> − median d)/MAD(d) exceeds 3.5 [15] and its distance exceeds 10 %. You decide which spectra
  to keep; band results are mean ± sd over those.

These thresholds are this program's choices, checked on the simulator and synthetic spectra; treat the warnings as
advice.

## Peaks

- **Picking:** on a 7-point cubic Savitzky–Golay smoothed copy, peaks whose prominence exceeds a set multiple of
  the noise (here the first-difference estimate 1.4826 × MAD(y<sub>i+1</sub> − y<sub>i</sub>)/√2 [5]); sub-pixel
  position, height, FWHM at half prominence, S/N, and an area 1.064 × height × FWHM, shown as "area (Gaussian)": exact for a
  Gaussian on a zero background; a Lorentzian band has 1.48 times this. Fit the peaks for the area. Shoulders, optional, come from the second derivative with their own rules.
- **Overlapping peaks:** the peak's own baseline is the line through the lowest points on both sides of the peak and
  its neighbours. Where the valley to a neighbour lies more than 10 % of the peak height above it, the FWHM is read at
  half height above that line. FWHM and area stay empty where that level is not reached before the neighbour, where the
  two half widths differ by more than 25 %, or where the neighbours' tails (as Lorentzians) give more than 8 % of the
  height: fit the peaks. On synthetic pairs (Lorentzian and Gaussian, 0.5 to 3 FWHM apart, height ratio 1 to 10, S/N 50
  and 200) 99 % of the FWHM shown are within 15 % of the true one. Two bands that show one maximum are measured as one.
- **Fitting:** bounded least squares of a sum of Lorentzian, Gaussian, pseudo-Voigt, Voigt or Breit–Wigner–Fano
  profiles plus a straight baseline in the fitted window, with standard errors from the Jacobian (singular values, columns scaled). The BWF profile is
  I(x) = I₀(1 + 2(x − x₀)/(qΓ))²/(1 + (2(x − x₀)/Γ)²), with q < 0 giving the tail on the low-shift side [16]. Its
  position is reported at the maximum, x₀ + Γ/(2q), and its width as the FWHM Γ(1 + q⁻²)/(1 − q⁻²), not Γ.

  Overlapping peaks have several minima. They are fitted from six sets of start widths, and the solution with the lowest
  residual is kept. A width or area is marked uncertain (≈) when its standard error is above 30 %, the height is below 3
  standard errors, the width is at its limit, or another solution within 4 units of χ² has a width or area more than 30 % away; the
  error then spans both. On synthetic pairs and triplets (0.5 to 3 FWHM apart, height ratio 1 to 10, S/N 20 to 200,
  pseudo-Voigt fit) false minima fell from 5 % to 0.4 %. The FWHM lay within one standard error in 70 % and within two in
  92 % of the unmarked cases; at half a FWHM apart in 59 % and 77 %: the errors are then too small.

**When to trust it:** standard errors assume the profile is right and the noise independent; with overlapping
bands they can be far too small. Fix the number of peaks from the spectrum, not from the wish to fit.

## Carbon D and G bands

Fits on a baseline-corrected spectrum, 950–1800 cm⁻¹ by default:

- *Lorentz + BWF:* D (Lorentzian) and G (BWF) [16]. D′ is added when it is resolved: height above 3 standard
  errors, RMS residual lowered by more than 5 %, and position within 1605.5–1639.5 cm⁻¹.
- *Sadezky:* five bands G, D1, D2 (D′), D4 (Lorentzians) and D3 (Gaussian) [17].

Reported:
- I<sub>D</sub>/I<sub>G</sub> by height and by area, with propagated errors.
- The in-plane crystallite size L<sub>a</sub> = (2.4 × 10⁻¹⁰ nm⁻³) λ⁴ (I<sub>D</sub>/I<sub>G</sub>)⁻¹ from the area ratio
  [18, 19], always with λ = 532 nm (19.2 nm/(I<sub>D</sub>/I<sub>G</sub>)), and its error.
- The 2D band and I<sub>2D</sub>/I<sub>G</sub> by height (on by default), when the spectrum covers 2550–2800 cm⁻¹
  and the band is above 3 standard errors and 3 × noise.

**When to trust it:**
- The L<sub>a</sub> equation was established for nanographites with L<sub>a</sub> from about 20 nm upwards [19]; below a
  few nm (amorphous carbons) the ratio rises with order instead, and L<sub>a</sub> from it is meaningless [16].
- For spectra measured with another laser, L<sub>a</sub> is wrong by (λ/532)⁴.
- Ratios from different fit models are not comparable.

## Library search and mixtures

- **Full spectrum:** query and library spectra get the same preparation (common grid, baseline, optional smoothing
  or derivative) and are compared over their overlap, at least 400 cm⁻¹, by the hit quality index
  HQI = max(r, 0)². Here r is the Pearson correlation of the mean-centred spectra, so HQI runs from 0 to 1 and does
  not depend on scale or offset.
- **Peak search:** the query's peaks are paired one-to-one with each entry's peaks within the tolerance, weighted by
  closeness and intensity; score = √(recall × precision).
- **Mixtures:** non-negative least squares (Lawson–Hanson [20]) of the query on 1–3 of the best hits, query and
  references normalised over their common range. Components below 1 % are dropped and the fit repeated. Fits are
  ranked by their HQI minus 0.005 per extra component. A fraction is a component's coefficient divided by the sum of
  the coefficients: a share of the normalised spectra, not a concentration.

**When to trust it:** a high HQI says the shapes agree over the overlap, not that the substance is right: check
that the hit's bands are all there. An entry made from a band list is drawn as pseudo-Voigt bands and matches
less well than a measured spectrum.

## Analysis of a series (factor analysis)

A set of spectra becomes a matrix D, one spectrum per row, D = C·S + E (C the concentration profiles, S the pure
spectra).

- **PCA** by singular value decomposition; the number of components is read from the explained variance and the
  scores and loadings.
- **Evolving factor analysis (EFA)** [22, 23]: singular values of growing windows, forwards and backwards. A
  component is taken to appear and disappear where its singular value crosses a threshold, by default twice the
  noise level (the (k + 1)-th singular value of the whole matrix). The windows assume that the first component to
  appear is the first to disappear.
- **Orthogonal projection approach (OPA)** [24] and **SIMPLISMA** [25]: the most dissimilar spectra or the purest
  variables, as starting estimates.
- **MCR-ALS** [26]: C and S alternately by least squares, with non-negativity (fast NNLS [21]), closure,
  unimodality, and spectra held fixed; lack of fit and convergence reported.
- **Rotational ambiguity** (after MCR-BANDS [27]): the smallest and largest contribution of each component among
  the rotations that still fit, under non-negativity and fixed spectra only. Closure and unimodality are not
  imposed, and the extremes come from a few local optimisations, so rotations can be missed. The band is an
  approximate range of each component's total signal, not a point-by-point envelope.

**When to trust it:** MCR-ALS gives *a* solution, not *the* solution. Wide ambiguity bands mean that the profiles
are not determined by the data; narrow bands do not prove that they are. Choose the number of components from the
singular values and EFA before fitting.

## Peak trends (kinetics)

Per band region and spectrum:
- height: the parabolic vertex;
- area: signed, over the whole region, after the optional straight local baseline;
- centroid: over the contiguous part around the maximum that is above half maximum, weighted by the height above
  half maximum;
- FWHM, and optionally fitted values.

Ratios to a reference band carry propagated errors where an error is known. A trend can be fitted with
y = A + B·exp(−(t − t₀)/τ) or a straight line.

## Computed spectra

Frequencies and Raman activities S (Å⁴/amu) read from quantum-chemistry output are turned into relative intensities
with the differential cross-section I ∝ (ν̃₀ − ν̃<sub>i</sub>)⁴ S / (ν̃<sub>i</sub>(1 − exp(−hcν̃<sub>i</sub>/kT))) [28].
- ν̃<sub>i</sub> is the scaled frequency of the mode, in every term.
- Defaults: laser 532 nm, T = 298.15 K.
- The activities can also be shown as they are; without activities every mode gets the same weight.

The lines are then broadened for display. Calculated harmonic frequencies are usually too high by a few per cent;
set the scale factor for the method before comparing positions.

## References

1. ASTM E1840-96(2022), *Standard Guide for Raman Shift Standards for Spectrometer Calibration*. ASTM International.
   [doi:10.1520/E1840-96R22](https://doi.org/10.1520/E1840-96R22)
2. S. J. Choquette, E. S. Etz, W. S. Hurst, D. H. Blackburn, S. D. Leigh, Relative intensity correction of Raman
   spectrometers: NIST SRMs 2241 through 2243 for 785 nm, 532 nm, and 488 nm/514.5 nm excitation.
   *Appl. Spectrosc.* 61 (2007) 117–129. [doi:10.1366/000370207779947585](https://doi.org/10.1366/000370207779947585)
3. NIST, *Certificate of Analysis, Standard Reference Material 2242, Relative Intensity Correction Standard for
   Raman Spectroscopy: 532 nm Excitation*. Issued 12 January 2004, revised 30 September 2008 and 22 October 2013.
   SRM 2242a replaces it: NIST, *Certificate, Standard Reference Material 2242a, Relative Intensity Correction
   Standard for Raman Spectroscopy: 532 nm Excitation*, issue date 20 June 2025 (Equation 1, Table 1; valid until
   31 December 2029), from NIST's certificate archive (tsapps.nist.gov, srmext).
4. F. R. Hampel, The influence curve and its role in robust estimation. *J. Am. Stat. Assoc.* 69 (1974) 383–393.
   [doi:10.1080/01621459.1974.10482962](https://doi.org/10.1080/01621459.1974.10482962)
5. J. Rice, Bandwidth choice for nonparametric regression. *Ann. Statist.* 12 (1984) 1215–1230.
   [doi:10.1214/aos/1176346788](https://doi.org/10.1214/aos/1176346788)
6. T. Gasser, L. Sroka, C. Jennen-Steinmetz, Residual variance and residual pattern in nonlinear regression.
   *Biometrika* 73 (1986) 625–633. [doi:10.1093/biomet/73.3.625](https://doi.org/10.1093/biomet/73.3.625)
7. A. Savitzky, M. J. E. Golay, Smoothing and differentiation of data by simplified least squares procedures.
   *Anal. Chem.* 36 (1964) 1627–1639. [doi:10.1021/ac60214a047](https://doi.org/10.1021/ac60214a047)
8. P. H. C. Eilers, H. F. M. Boelens, *Baseline correction with asymmetric least squares smoothing*. Leiden
   University Medical Centre report, 2005.
9. S.-J. Baek, A. Park, Y.-J. Ahn, J. Choo, Baseline correction using asymmetrically reweighted penalized least
   squares smoothing. *Analyst* 140 (2015) 250–257. [doi:10.1039/c4an01061b](https://doi.org/10.1039/c4an01061b)
10. Z.-M. Zhang, S. Chen, Y.-Z. Liang, Baseline correction using adaptive iteratively reweighted penalized least
    squares. *Analyst* 135 (2010) 1138–1146. [doi:10.1039/b922045c](https://doi.org/10.1039/b922045c)
11. C. A. Lieber, A. Mahadevan-Jansen, Automated method for subtraction of fluorescence from biological Raman
    spectra. *Appl. Spectrosc.* 57 (2003) 1363–1367.
    [doi:10.1366/000370203322554518](https://doi.org/10.1366/000370203322554518)
12. C. G. Ryan, E. Clayton, W. L. Griffin, S. H. Sie, D. R. Cousens, SNIP, a statistics-sensitive background
    treatment for the quantitative analysis of PIXE spectra in geoscience applications. *Nucl. Instrum. Methods B*
    34 (1988) 396–402. [doi:10.1016/0168-583X(88)90063-8](https://doi.org/10.1016/0168-583X(88)90063-8)
13. M. Morháč, J. Kliman, V. Matoušek, M. Veselský, I. Turzo, Background elimination methods for multidimensional
    coincidence γ-ray spectra. *Nucl. Instrum. Methods A* 401 (1997) 113–132.
    [doi:10.1016/S0168-9002(97)01023-1](https://doi.org/10.1016/S0168-9002(97)01023-1)
14. M. Morháč, V. Matoušek, Peak clipping algorithms for background estimation in spectroscopic data.
    *Appl. Spectrosc.* 62 (2008) 91–106. [doi:10.1366/000370208783412762](https://doi.org/10.1366/000370208783412762)
15. B. Iglewicz, D. C. Hoaglin, *How to Detect and Handle Outliers*. ASQC Quality Press, Milwaukee, 1993.
16. A. C. Ferrari, J. Robertson, Interpretation of Raman spectra of disordered and amorphous carbon. *Phys. Rev. B*
    61 (2000) 14095–14107. [doi:10.1103/PhysRevB.61.14095](https://doi.org/10.1103/PhysRevB.61.14095)
17. A. Sadezky, H. Muckenhuber, H. Grothe, R. Niessner, U. Pöschl, Raman microspectroscopy of soot and related
    carbonaceous materials: spectral analysis and structural information. *Carbon* 43 (2005) 1731–1742.
    [doi:10.1016/j.carbon.2005.02.018](https://doi.org/10.1016/j.carbon.2005.02.018)
18. F. Tuinstra, J. L. Koenig, Raman spectrum of graphite. *J. Chem. Phys.* 53 (1970) 1126–1130.
    [doi:10.1063/1.1674108](https://doi.org/10.1063/1.1674108)
19. L. G. Cançado, K. Takai, T. Enoki, M. Endo, Y. A. Kim, H. Mizusaki, A. Jorio, L. N. Coelho, R. Magalhães-Paniago,
    M. A. Pimenta, General equation for the determination of the crystallite size L<sub>a</sub> of nanographite by
    Raman spectroscopy. *Appl. Phys. Lett.* 88 (2006) 163106. [doi:10.1063/1.2196057](https://doi.org/10.1063/1.2196057)
20. C. L. Lawson, R. J. Hanson, *Solving Least Squares Problems*. SIAM, Philadelphia, 1995 (Prentice-Hall, 1974).
    [doi:10.1137/1.9781611971217](https://doi.org/10.1137/1.9781611971217)
21. R. Bro, S. de Jong, A fast non-negativity-constrained least squares algorithm. *J. Chemom.* 11 (1997) 393–401.
    [doi:10.1002/(SICI)1099-128X(199709/10)11:5&lt;393::AID-CEM483&gt;3.0.CO;2-L](https://doi.org/10.1002/(SICI)1099-128X(199709/10)11:5%3C393::AID-CEM483%3E3.0.CO;2-L)
22. M. Maeder, Evolving factor analysis for the resolution of overlapping chromatographic peaks. *Anal. Chem.* 59
    (1987) 527–530. [doi:10.1021/ac00130a035](https://doi.org/10.1021/ac00130a035)
23. H. R. Keller, D. L. Massart, Evolving factor analysis. *Chemom. Intell. Lab. Syst.* 12 (1991) 209–224.
    [doi:10.1016/0169-7439(92)80002-L](https://doi.org/10.1016/0169-7439(92)80002-L)
24. F. Cuesta Sánchez, J. Toft, B. van den Bogaert, D. L. Massart, Orthogonal projection approach applied to peak
    purity assessment. *Anal. Chem.* 68 (1996) 79–85. [doi:10.1021/ac950496g](https://doi.org/10.1021/ac950496g)
25. W. Windig, J. Guilment, Interactive self-modeling mixture analysis. *Anal. Chem.* 63 (1991) 1425–1432.
    [doi:10.1021/ac00014a016](https://doi.org/10.1021/ac00014a016)
26. R. Tauler, Multivariate curve resolution applied to second order data. *Chemom. Intell. Lab. Syst.* 30 (1995)
    133–146. [doi:10.1016/0169-7439(95)00047-X](https://doi.org/10.1016/0169-7439(95)00047-X)
27. J. Jaumot, R. Tauler, MCR-BANDS: a user friendly MATLAB program for the evaluation of rotation ambiguities in
    multivariate curve resolution. *Chemom. Intell. Lab. Syst.* 103 (2010) 96–107.
    [doi:10.1016/j.chemolab.2010.05.020](https://doi.org/10.1016/j.chemolab.2010.05.020)
28. P. L. Polavarapu, Ab initio vibrational Raman and Raman optical activity spectra. *J. Phys. Chem.* 94 (1990)
    8106–8112. [doi:10.1021/j100384a024](https://doi.org/10.1021/j100384a024)
