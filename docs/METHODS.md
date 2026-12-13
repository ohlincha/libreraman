# LibreRaman — methods and references

What LibreRaman calculates, how, and when to trust it. Numbers in brackets refer to the list at the end. Raw data
are never changed: every correction below is a processing step on a copy, and the file keeps the raw counts.

## Raman shift and wavelength calibration

The detector pixel p gives a wavelength from the factory polynomial λ(p) = c₀ + c₁p + c₂p² + c₃p³ (the
instrument's own coefficients), and the Raman shift is ν̃ = 10⁷/λ<sub>laser</sub> − 10⁷/λ(p) (nm in, cm⁻¹ out).

**Calibration ▸ Wavelength** corrects this with standards of known band positions (ASTM E1840 values where they
exist, ±0.5 cm⁻¹; literature values otherwise, ±2 cm⁻¹) [1]. Peaks are found in the background-subtracted spectrum
and matched to the reference bands. LibreRaman then fits a **correction** to the factory calibration,
Δ(p) = reference − factory(p), not a free polynomial: the degree is limited by how much of the detector the
matched bands cover, and outside the matched range the correction only continues linearly. A free polynomial
through bands on a small part of the detector extrapolates wildly (one standard alone can put the far end of the
detector tens of thousands of cm⁻¹ off). Several standards can be combined; one-point (offset) calibration is
possible.

**When to trust it:** the residuals of the matched bands should be within their tolerance and show no trend.
Outside the range the standards cover, the shift is the factory calibration plus a linear continuation: choose
standards that span the region you report.

## Intensity (instrument-response) correction

Detector, grating and filters weight every shift differently, so band ratios far apart in the spectrum (2D/G,
anti-Stokes/Stokes) depend on the instrument. A reference with a known relative emission T(ν̃) is measured,
M(ν̃) = R(ν̃)·T(ν̃), and the correction factor F = T/M (smoothed, normalised to a median of 1 over the valid range)
turns any spectrum measured the same way into relative intensities, S·F [2]. References: NIST SRM 2242 (luminescent
glass for 532 nm, its certified polynomial) [2], a tungsten-halogen lamp of known colour temperature (Planck photon
flux; tungsten is not a perfect blackbody, good to a few per cent), or a table from a certificate.

**When to trust it:** only where the reference was bright enough (above 5 % of its maximum and 50× its noise);
the program warns when the factor varies by more than 30× across the range. Re-measure the reference after
anything in the optical path changes.

## Spectrum processing

- **Cosmic-ray removal, one spectrum:** a point is a spike if it rises more than *threshold* × noise above the
  median of its 5 neighbours (noise: 1.4826 × the median absolute deviation of those residuals, a robust standard
  deviation [3]) **and** that excess is most of its height above the local background (41-point median). Spikes are
  replaced by the median.
- **Cosmic-ray removal, several scans:** per pixel, a value far above the median of the scans (more than k × its
  median absolute deviation plus the shot noise) is replaced by that median before averaging.
- **Smoothing:** Savitzky–Golay [4] (default window 9, order 3); derivatives the same way.
- **Baselines** (fitted above 150 cm⁻¹, where the edge filter lets the signal through; below it the baseline equals
  the data):
  - *ALS*, asymmetric least squares [5]; *arPLS* [6] and *airPLS* [7], its reweighted variants: smooth curves that
    stay under the bands. Strength sets the smoothness λ.
  - *Modified polynomial* [8]: a polynomial refitted to the points below it.
  - *SNIP* [9, 10]: iterative peak clipping; *SNIP 4th order* follows curved fluorescence backgrounds.
  - *Rolling ball*: the lower envelope traced by a disc of the given radius.

  **When to trust it:** every baseline method can cut into broad bands or leave fluorescence under narrow ones.
  Look at the baseline drawn on the spectrum; compare two methods when areas or ratios matter.
- **Fluorescence check:** the median SNIP background over 150–3500 cm⁻¹ divided by the strongest band above it.
  Clear liquids give 0.01–0.05; above 1 (and above 1000 counts) the program says that fluorescence dominates.
- **Normalisation:** to the maximum, the area, or a chosen band.

## Signal-to-noise, acquisition checks

- **Noise** is the robust standard deviation of the point-to-point scatter: 1.4826 × median |y<sub>i−1</sub> −
  2y<sub>i</sub> + y<sub>i+1</sub>| / √6 (a second difference of independent noise has six times its variance) [3].
  Bands and smooth backgrounds hardly affect it.
- **S/N** = height of a band above a SNIP background, divided by the noise. *Acquire until S/N* stops when the target
  is reached (never before 3 frames), at the time limit, or when the sample changes.
- **Laser damage:** the mean of the first third of the frames is compared with the last third (band shift, loss of
  height, rising background), each change also above 4 noise standard deviations. Dark samples heat under the beam;
  the averaged spectrum then looks clean and is wrong. The result is advice and a flag in the file.
- **Repeated measurements of one vial:** each spectrum scaled to unit norm and compared with the point-wise median
  of all; a spectrum is flagged when its modified z-score 0.6745(d<sub>i</sub> − median d)/MAD(d) exceeds 3.5 [11]
  and its distance exceeds 10 %. Band results are mean ± sd over the spectra kept.

These thresholds are this program's choices and have been checked on the simulator and synthetic spectra; treat
the warnings as advice.

## Peaks

- **Picking:** peaks above a set multiple of the noise, with sub-pixel position, height, FWHM, area and S/N;
  optional shoulders from the second derivative.
- **Fitting:** bounded least squares of a sum of Lorentzian, Gaussian, pseudo-Voigt, Voigt or Breit–Wigner–Fano
  profiles plus a straight baseline in the fitted window, with standard errors from the Jacobian. The BWF profile
  I(x) = I₀(1 + 2(x − x₀)/(qΓ))²/(1 + (2(x − x₀)/Γ)²), q < 0 giving the tail on the low-shift side [12]; its
  position is reported at the maximum, x₀ + Γ/(2q).

**When to trust it:** standard errors assume the profile is right and the noise independent; with overlapping
bands they can be far too small. Fix the number of peaks from the spectrum, not from the wish to fit.

## Carbon D and G bands

Fits on a baseline-corrected spectrum, 950–1800 cm⁻¹ by default:

- *Lorentz + BWF:* D (Lorentzian), G (BWF) and D′ when resolved (kept if its height is above 3 standard errors
  and it lowers the residual by more than 5 %) [12].
- *Sadezky:* five bands G, D1, D2 (D′), D4 (Lorentzians) and D3 (Gaussian) [13].

Reported: I<sub>D</sub>/I<sub>G</sub> by height and by area with propagated errors, and the in-plane crystallite size
L<sub>a</sub> (nm) = 2.4 × 10⁻¹⁰ λ⁴ (I<sub>D</sub>/I<sub>G</sub>)⁻¹ from the area ratio (λ in nm; 19.2 nm/(I<sub>D</sub>/I<sub>G</sub>)
at 532 nm) [14, 15]; the 2D band and I<sub>2D</sub>/I<sub>G</sub> when the spectrum reaches it.

**When to trust it:** the L<sub>a</sub> formula holds for nanocrystalline graphite (L<sub>a</sub> ≳ 2 nm). For amorphous
carbons the ratio rises with order instead and L<sub>a</sub> from it is meaningless [12]. Ratios from different
fit models are not comparable.

## Library search and mixtures

- **Full spectrum:** query and library spectra get the same preparation (common grid, baseline, optional smoothing
  or derivative) and are compared over their overlap by the hit quality index HQI = max(r, 0)², r the Pearson
  correlation of the mean-centred spectra (0 to 1, independent of scale and offset).
- **Peak search:** the query's peaks are paired one-to-one with each entry's peaks within the tolerance, weighted by
  closeness and intensity; score = √(recall × precision).
- **Mixtures:** non-negative least squares [16, 17] of the query on 1–3 of the best hits (each scaled to unit
  norm); ranked by HQI of the fit minus 0.005 per extra component. A fraction is the share of each scaled
  reference, not a concentration.

**When to trust it:** a high HQI says the shapes agree over the overlap, not that the substance is right: check
that the hit's bands are all there. An entry made from a band list is drawn as pseudo-Voigt bands and matches
less well than a measured spectrum.

## Analysis of a series (factor analysis)

A set of spectra becomes a matrix D, one spectrum per row, D = C·S + E (C the concentration profiles, S the pure
spectra).

- **PCA** by singular value decomposition; the number of components is read from the explained variance and the
  scores and loadings.
- **Evolving factor analysis (EFA)** [18, 19]: singular values of growing windows forwards and backwards; where a
  component appears or disappears. The noise level is the (k + 1)-th singular value of the whole matrix.
- **Orthogonal projection approach (OPA)** [20] and **SIMPLISMA** [21]: the most dissimilar spectra or the purest
  variables, as starting estimates.
- **MCR-ALS** [22]: C and S alternately by least squares, with non-negativity (fast NNLS [17]), closure,
  unimodality, and spectra held fixed; lack of fit and convergence reported.
- **Rotational ambiguity** (MCR-BANDS) [23]: the range of profiles that fit equally well under the same
  constraints, drawn as bands.

**When to trust it:** MCR-ALS gives *a* solution, not *the* solution: if the ambiguity bands are wide, the profiles
are not determined by the data. Choose the number of components from the singular values and EFA before fitting.

## Peak trends (kinetics)

Per band region and spectrum: height (parabolic vertex), area (trapezoids above a straight local baseline),
centroid (over the part above half maximum), FWHM, and optionally fitted values; ratios to a reference band with
propagated errors. A trend can be fitted with y = A + B·exp(−(t − t₀)/τ) or a straight line.

## Computed spectra

Frequencies and Raman activities S (Å⁴/amu) read from quantum-chemistry output are turned into relative intensities
with the differential cross-section I ∝ (ν̃₀ − ν̃<sub>i</sub>)⁴ S / (ν̃<sub>i</sub>(1 − exp(−hcν̃<sub>i</sub>/kT))) at
the laser wavenumber ν̃₀ and temperature T [24], then broadened for display. Calculated harmonic frequencies are
usually too high by a few per cent; a scale factor for the method is needed before comparing positions.

## References

1. ASTM E1840, *Standard Guide for Raman Shift Standards for Spectrometer Calibration*. ASTM International.
2. S. J. Choquette, E. S. Etz, W. S. Hurst, D. H. Blackburn, S. D. Leigh, Relative intensity correction of Raman
   spectrometers: NIST SRMs 2241 through 2243 for 785 nm, 532 nm, and 488 nm/514.5 nm excitation.
   *Appl. Spectrosc.* 61 (2007) 117–129. [doi:10.1366/000370207779947585](https://doi.org/10.1366/000370207779947585)
3. P. J. Rousseeuw, C. Croux, Alternatives to the median absolute deviation. *J. Am. Stat. Assoc.* 88 (1993)
   1273–1283. [doi:10.1080/01621459.1993.10476408](https://doi.org/10.1080/01621459.1993.10476408)
4. A. Savitzky, M. J. E. Golay, Smoothing and differentiation of data by simplified least squares procedures.
   *Anal. Chem.* 36 (1964) 1627–1639. [doi:10.1021/ac60214a047](https://doi.org/10.1021/ac60214a047)
5. P. H. C. Eilers, H. F. M. Boelens, *Baseline correction with asymmetric least squares smoothing*. Leiden
   University Medical Centre report, 2005.
6. S.-J. Baek, A. Park, Y.-J. Ahn, J. Choo, Baseline correction using asymmetrically reweighted penalized least
   squares smoothing. *Analyst* 140 (2015) 250–257. [doi:10.1039/c4an01061b](https://doi.org/10.1039/c4an01061b)
7. Z.-M. Zhang, S. Chen, Y.-Z. Liang, Baseline correction using adaptive iteratively reweighted penalized least
   squares. *Analyst* 135 (2010) 1138–1146. [doi:10.1039/b922045c](https://doi.org/10.1039/b922045c)
8. C. A. Lieber, A. Mahadevan-Jansen, Automated method for subtraction of fluorescence from biological Raman spectra.
   *Appl. Spectrosc.* 57 (2003) 1363–1367. [doi:10.1366/000370203322554518](https://doi.org/10.1366/000370203322554518)
9. C. G. Ryan, E. Clayton, W. L. Griffin, S. H. Sie, D. R. Cousens, SNIP, a statistics-sensitive background
   treatment for the quantitative analysis of PIXE spectra in geoscience applications. *Nucl. Instrum. Methods B* 34
   (1988) 396–402. [doi:10.1016/0168-583X(88)90063-8](https://doi.org/10.1016/0168-583X(88)90063-8)
10. M. Morháč, J. Kliman, V. Matoušek, M. Veselský, I. Turzo, Background elimination methods for multidimensional
    coincidence γ-ray spectra. *Nucl. Instrum. Methods A* 401 (1997) 113–132.
    [doi:10.1016/S0168-9002(97)01023-1](https://doi.org/10.1016/S0168-9002(97)01023-1)
11. B. Iglewicz, D. C. Hoaglin, *How to Detect and Handle Outliers*. ASQC Quality Press, Milwaukee, 1993.
12. A. C. Ferrari, J. Robertson, Interpretation of Raman spectra of disordered and amorphous carbon. *Phys. Rev. B*
    61 (2000) 14095–14107. [doi:10.1103/PhysRevB.61.14095](https://doi.org/10.1103/PhysRevB.61.14095)
13. A. Sadezky, H. Muckenhuber, H. Grothe, R. Niessner, U. Pöschl, Raman microspectroscopy of soot and
    related carbonaceous materials: spectral analysis and structural information. *Carbon* 43 (2005) 1731–1742.
    [doi:10.1016/j.carbon.2005.02.018](https://doi.org/10.1016/j.carbon.2005.02.018)
14. F. Tuinstra, J. L. Koenig, Raman spectrum of graphite. *J. Chem. Phys.* 53 (1970) 1126–1130.
    [doi:10.1063/1.1674108](https://doi.org/10.1063/1.1674108)
15. L. G. Cançado, K. Takai, T. Enoki, M. Endo, Y. A. Kim, H. Mizusaki, A. Jorio, L. N. Coelho, R. Magalhães-Paniago,
    M. A. Pimenta, General equation for the determination of the crystallite size L<sub>a</sub> of nanographite by Raman
    spectroscopy. *Appl. Phys. Lett.* 88 (2006) 163106. [doi:10.1063/1.2196057](https://doi.org/10.1063/1.2196057)
16. C. L. Lawson, R. J. Hanson, *Solving Least Squares Problems*. SIAM, Philadelphia, 1995 (Prentice-Hall, 1974).
    [doi:10.1137/1.9781611971217](https://doi.org/10.1137/1.9781611971217)
17. R. Bro, S. de Jong, A fast non-negativity-constrained least squares algorithm. *J. Chemom.* 11 (1997) 393–401.
    [doi:10.1002/(SICI)1099-128X(199709/10)11:5<393::AID-CEM483>3.0.CO;2-L](https://doi.org/10.1002/(SICI)1099-128X(199709/10)11:5%3C393::AID-CEM483%3E3.0.CO;2-L)
18. M. Maeder, Evolving factor analysis for the resolution of overlapping chromatographic peaks. *Anal. Chem.* 59
    (1987) 527–530. [doi:10.1021/ac00130a035](https://doi.org/10.1021/ac00130a035)
19. H. R. Keller, D. L. Massart, Evolving factor analysis. *Chemom. Intell. Lab. Syst.* 12 (1991) 209–224.
    [doi:10.1016/0169-7439(92)80002-L](https://doi.org/10.1016/0169-7439(92)80002-L)
20. F. Cuesta Sánchez, J. Toft, B. van den Bogaert, D. L. Massart, Orthogonal projection approach applied to peak
    purity assessment. *Anal. Chem.* 68 (1996) 79–85. [doi:10.1021/ac950496g](https://doi.org/10.1021/ac950496g)
21. W. Windig, J. Guilment, Interactive self-modeling mixture analysis. *Anal. Chem.* 63 (1991) 1425–1432.
    [doi:10.1021/ac00014a016](https://doi.org/10.1021/ac00014a016)
22. R. Tauler, Multivariate curve resolution applied to second order data. *Chemom. Intell. Lab. Syst.* 30 (1995)
    133–146. [doi:10.1016/0169-7439(95)00047-X](https://doi.org/10.1016/0169-7439(95)00047-X)
23. J. Jaumot, R. Tauler, MCR-BANDS: a user friendly MATLAB program for the evaluation of rotation ambiguities in
    multivariate curve resolution. *Chemom. Intell. Lab. Syst.* 103 (2010) 96–107.
    [doi:10.1016/j.chemolab.2010.05.020](https://doi.org/10.1016/j.chemolab.2010.05.020)
24. P. L. Polavarapu, Ab initio vibrational Raman and Raman optical activity spectra. *J. Phys. Chem.* 94 (1990)
    8106–8112. [doi:10.1021/j100384a024](https://doi.org/10.1021/j100384a024)
