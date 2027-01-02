# LibreRaman — manual

This covers the desktop application (version 0.4.4). For the everyday steps see the [quick start](QUICKSTART.md);
for installation, the [README](../README.md). In the program both documents are under **Help**.

## The window

![The Measure area: a carbon tetrachloride spectrum (simulator) with picked peaks](manual-measure.png)

**Status bar (top).** Always visible:

| Tile | Meaning |
|---|---|
| INSTRUMENT | Connected instrument, model and serial number |
| LASER | *ARMED* once the ARM button on the instrument is pressed: only then can the laser be switched on |
| COMPARTMENT | *CLOSED* / *OPEN*: the instrument's interlock cuts the laser when the lid is open |
| CHANNEL | Laser channel in use (532 or 1064 nm) |
| REMOTE | State of the local API (used by scripts and the MCP server) |
| **STOP** | Switches the laser off and stops any measurement immediately |

**Desktop icon.** The Windows installer offers one (*Create a desktop shortcut*). On Linux, LibreRaman asks
the first time it starts; **File → Put an icon on the desktop** makes one at any time (from an AppImage it also
adds LibreRaman to the applications menu). On GNOME the desktop shows icons only with the *Desktop Icons NG*
extension.

**Instrument menu (top left).** Choose *Cora 5000* or *Molly* and press **Connect** (a Cora found on USB is already
selected; connecting switches it on). The status says *Connected to* the instrument or *Not connected*. Files open
always, without an instrument. The choice is locked while a measurement runs, and the last instrument chosen is
selected again at the next start (not connected). **Disconnect** ends the connection and leaves the instrument on.

**Simulator (instrument menu).** A simulated instrument with calculated spectra and no laser; its bar chooses the instrument
it plays. Choose an instrument in the menu to end it. Every start is on an instrument, also when the simulator was used last.

**From outside.** Every control has a command: `LibreRamanCLI --remote commands` lists them, with values and choices
(AGENTS.md).

**Areas (left).** Measure, Data, Library, Analysis and Calibration. The log at the bottom shows what the
program and the instrument did; the **Instrument** menu has *Shut down instrument…* and what to do with the
instrument when LibreRaman closes; **Help** has *Quick start* (F1), this *Manual*, and *Methods and references* (what each calculation does,
when to trust it, and the literature; [METHODS.md](METHODS.md)).

**Who is measuring.** LibreRaman starts with *Who is measuring?*: type to find your name and press **Start**
(or Enter), or **New user…** the first time (name and research group; names that look like one already in the list
are offered first). Each user's spectra go to their own folder, `Documents/LibreRaman/<user>/<date>`. The button
with your name, bottom left, has *My folder*, *Report a problem…* (kept in the usage log and shown to the next
user) and *Sign out*. After 15 minutes without input (and nothing measuring) LibreRaman signs you out, with a
minute's warning. **File → Usage log…** lists every sign-in: user, group, time, spectra saved, problems and errors,
with each session's own log. **Tools → Ask who is measuring** switches sign-in off (one folder per day, no usage
log); **Tools → Sign out when idle** sets the time.

> **Laser safety.** The laser only switches on when the instrument is armed and the compartment is closed —
> except in *Focus* mode, which also runs with the compartment open when the lid-open accessory is attached (a red
> warning stays on). Follow your laboratory's laser rules regardless: laser goggles with the lid open.

## Measure

1. Put the sample in, close the compartment, press **ARM** on the instrument.
2. Set exposure and number of scans, optionally *remove cosmic rays* and *smooth (Savitzky–Golay)*.
3. Press **▶ MEASURE** for one spectrum, or switch to *Time series* and press **⟳ START SERIES** for repeated
   spectra at a fixed interval (or *as fast as possible*, laser stays on; the background is then measured once
   at the start, or not at all with *background: none*, and a pre-bleach runs once before the first spectrum).
   **❚❚ Pause** / **■ Stop** control the series.
4. To try a series without the instrument: choose **Simulator** in the instrument menu, then a *reaction:* sample in the
   simulator bar (its spectra change with time), press *Press ARM* and *Close compartment*. The sample
   *demo: sample changing under the laser* fades and shifts while the laser is on (to try the damage check).
5. During a series the *Trend* plot follows one peak; right-click a peak and choose *Use peak … for the trend*.

The sample name (box *Sample*) goes into the file names and the files. If it is empty, LibreRaman asks for one
when you press MEASURE or START SERIES; the last name is kept for the next start of the program, so change it
when you change the sample. The *comment* field beside it is free text stored in the file of every spectrum
measured while it is filled in (`# comment:`), e.g. the vial, the batch or the conditions.

**Latest and All loaded.** The plot has two tabs: *Latest* shows the newest spectrum (with the baseline strip
below), *All loaded* overlays every spectrum of the *Spectra* list that is shown, each in its own colour and line
width and with its own processing. Right-click either plot for **Copy plot** (an image on the clipboard, 2000 px
wide) or **Save plot…** (PNG 2000 px wide, or SVG for article figures).

**Spectra list and Details (left, under the areas).** Every spectrum measured in this session is added; **Open…**
adds files (LibreRaman CSV, SPC, WDF, JCAMP-DX, text). A text file with several data columns gives one spectrum per
column, named from its heading, all in the same list; columns of SD, errors, counts (n) or one constant value are
left out, and the log says which, as are columns with fewer than two values and rows without an x value; when every
data column is left out, nothing is opened and the message says why. An SPC file with absolute wavenumbers (all above
5000 cm⁻¹) is converted to Raman shift with the laser wavelength in the file (a number in nm, or under a wavelength
key; a laser power never counts); when the file has none, the program asks for it. A wavelength given (the answer,
`--laser-nm`) is used instead of the file's. Select a spectrum to see its *Details*: the
processing applied to it, then how it was recorded (sample, comment, time, instrument, laser, exposure or
integration time, scans, tip, calibration, …) and its file. Right-click a spectrum for:

- **Colour…**, **Line width** (thin to very thick), **Hide in plot** / **Show in plot** (in *All loaded*);
- **Process** — applied to this spectrum only and listed in its details: *Subtract baseline* (the method and
  strength set above the *Latest* plot), *Normalise to maximum* or *to area*, *Smooth (Savitzky-Golay, 9 points)*,
  *Remove spikes*, and *Undo processing* (back to the data as recorded or as read);
- **Save** / **Save as…**, **Unload**, **Unload all** (files on disk are kept).

A processed spectrum has a pencil beside its colour; one with unsaved changes also a `*` after its name. Saving
a processed spectrum whose file holds the recorded raw data asks *This is no longer the recorded raw data. Save
under a new name, or overwrite?* (*Save as new…* suggests `<file>_processed.csv` beside it); choosing any other
file that holds recorded raw data under *Save as…* asks too. A saved processed
file lists its steps (`# processing_steps:`) and is overwritten without asking the next time. Spectra are saved as
LibreRaman CSV (`.csv` is added to any other name): a spectrum opened from an SPC, JCAMP-DX or multi-spectrum file
is saved under a new name beside it, never over that file. An unchanged recording saved under a new name is copied
as it is (all columns). A file that cannot be written completely (e.g. a full disk) keeps its old contents. Unloading a
spectrum with unsaved changes, or closing LibreRaman with any, warns that the changes will be lost.

**Baseline** (the strip above the *Latest* plot): the method, its strength, and whether the plot shows the raw spectrum,
the corrected one or both (the dashed line is the baseline), and whether the baseline and the earlier spectra
of the same sample (faded) are drawn. *arPLS* (strength 6) is the default; for *polynomial* the control is the order (1 = straight line). Cosmic-ray
removal, smoothing, intensity correction, normalisation and derivative are under *Processing* in the right
column.

The dashboard's *Fluorescence* line mentions a dominant fluorescence background (background at least as
high as the strongest band, e.g. ZnS); hover it for advice. The default *arPLS* baseline handles such samples.

**Laser-damage check.** Dark samples such as carbon can heat and change under the laser while
they are measured; the averaged spectrum then looks clean but is wrong. Whenever a spectrum has 2 or more scans,
LibreRaman compares the first third of the scans with the last third: did the strongest bands move (more than
2.5 cm⁻¹), lose height (more than 15 %), or did the background rise (more than 20 % of the strongest band or of
the background)? Nothing is shown while all is well. If the check fires, a *Laser* line appears in the dashboard:
*sample changing under the laser: shorten the exposure or defocus slightly (distance knob)* (hover it for the
numbers), and the file gets `# laser_damage: suspected` with the details in `# laser_damage_check`. The Cora's
laser power cannot be changed, so shorter exposures, more scans and a slightly defocused beam are the remedies.
Every saved spectrum also records its signal-to-noise ratio (`# snr`, strongest band). The thresholds are first
guesses, not yet checked on the real instrument.

### Acquire until S/N

**Measure → Acquire until S/N…** keeps adding short frames until a band reaches a target signal-to-noise ratio:
for weak or heat-sensitive samples, instead of guessing exposure × scans. Set the *Target S/N* (100 by default;
S/N grows with the square root of the number of frames), the *Band* (the strongest, or one at a given shift),
the *Frame exposure* and a *Time limit*. A background (laser off) is taken first; then the window shows the running
S/N, the frames so far, the time and about how many frames are still needed. It stops when the target is reached,
at the time limit, with **■ Stop**, or — with *stop if the sample changes under the laser* — when the damage check
fires. The mean is saved and shown like a normal spectrum (`# mode: until S/N`, `# stop_reason`, `# snr`). Sample
name, folder, background and laser come from the Measure page.

### Repeated measurements of one vial

A powder is not the same everywhere and the laser sees one spot. **Measure → Repeated measurements…** measures the
vial N times (5 by default) with the Measure page's settings. After each spectrum it asks you to *shake or rotate
the vial, put it back and close the lid* (press ARM again after opening), then **Continue** (or **Finish now**).
At the end it shows all spectra and their mean, a table of the spectra and the strongest bands of the mean as
**mean ± sd**: position, height (with its relative spread) and the ratio to the strongest band (independent of how
the powder is packed). A spectrum whose shape differs much from the others (e.g. a burnt spot; shape distance
above 0.10 and far outside the spread of the rest) is flagged; untick *Use* to leave a spectrum out, and the
results and files are updated. Every spectrum is saved as usual (`# repeat: 2/5`); in addition
`<sample>_mean_<time>.csv` (the mean, with the band results in its header) and `<sample>_repeats_<time>.csv`
(mean, sd and every spectrum as columns, band results, which were excluded).

Spectra are saved automatically (*Saved in* shows the folder); a series is saved as a folder with one CSV per spectrum plus `series.csv`.
**Add to library…** in the *Last spectrum* box stores the newest spectrum in the library; the **⋯** menu
has *Clear*.

### Focus mode

**◎ Focus…** (beside Stop and Pause on the Measure page) opens a window for setting the sample distance with the instrument's
distance knob. **START FOCUS** takes a dark background, switches the laser on and keeps it on, and measures short
spectra one after another (*Exposure*, 0.2 s by default). For each spectrum it shows

- the **strongest band**: its height above the background and where it is (or the band at *Follow band*), and
- the **total Raman signal**: everything above the background and the noise, 200–3200 cm⁻¹,

each with the **best so far** and a bar showing how close the current spectrum is to it, a trend of the last minute
(% of the best) and the live spectrum. Turn the knob slowly until the numbers peak, and go back to the best.
*Saturated* means the exposure is too long. Nothing is saved, except with **Keep this spectrum** (a CSV in the
Measure folder). The laser goes off with **STOP**, Esc, closing the window, or after *Laser off after* (5 min).

With the **lid-open accessory** the laser can run with the lid open. The accessory most likely makes the lid read
closed, so LibreRaman cannot tell: while Focus mode has the laser on, a red banner always warns that the lid may be
open — wear laser goggles. (If the compartment does read open, Focus mode still runs, normal measurements do not.)
The instrument must be armed. Not yet tried with the real accessory; the simulator's *Lid-open accessory* box
assumes that ARM works and stays on with the lid open.

## Data

Open spectra (CSV, TXT, SPC, WDF files of Renishaw microscopes with single spectra or maps, JCAMP-DX, Cora text exports) and compare them: overlay, waterfall or heat map.

- **Processing:** baseline correction, normalisation, derivative, *difference A − B*, and a **Calculator…**
  for arbitrary expressions.
- **Baseline:** *as Measure page* (default) follows the Measure page's method and strength; or pick a method
  and a strength (0–10, larger = stiffer) for the Data page alone:

  | Method | Use for |
  |---|---|
  | arPLS (default, strength 6) | clean and fluorescent samples alike (CCl₄, ZnS); keeps band areas within a few % |
  | Polynomial, order 1 (straight line) | clean samples on a flat or sloping background; the simplest to report |
  | Polynomial, higher order | smooth curved backgrounds; higher orders can cut into broad bands |
  | Rolling ball | narrow bands on a flat background; cannot follow fluorescence |
  | SNIP, SNIP 4th order, ALS, airPLS | for comparison; on fluorescent samples they leave part of the background under the bands |

  On a synthetic ZnS spectrum with a known background, arPLS kept the band areas within ~10 %; SNIP 4th order
  (the default up to 0.3.1) inflated them by 30–160 % and cut a quarter off the 218 cm⁻¹ band of CCl₄.

  Baselines are fitted from the shift in *fit from* upwards (default 150 cm⁻¹): below it the laser filter cuts
  the signal, and that edge would otherwise pull the baseline down beside low-wavenumber bands (ZnS 256/348
  cm⁻¹). For imported spectra from other instruments with real bands below 150 cm⁻¹, set it to 0. The page's
  baseline method, strength and *fit from* are kept for the next start of the program.
- **Peaks:** peaks are picked automatically; Ctrl+click (⌘+click on a Mac) the plot to add one, right-click near one to remove it.
- **Fitting:** zoom in on the bands of interest and press **Fit peaks**. The fitted window is shaded;
  drag it or its edges to fit another range. The table gives position, height, FWHM and area per band.
- **Carbon D/G** (**Tools ▸ Carbon D/G analysis…**, or right-click the plot): D and G bands of carbons (graphite,
  carbon materials, chars) in the current spectrum as shown (baseline-corrected), fitted in 950–1800 cm⁻¹ with
  a linear baseline. Models: *D Lorentzian + G Breit–Wigner–Fano* (D′ ~1620 cm⁻¹ is added when resolved) or
  *Sadezky five-band* (G, D1, D2 = D′, D4 Lorentzian, D3 Gaussian; I_D/I_G is then D1/G). The window lists
  I_D/I_G by height and by area, positions, FWHM, heights and areas with standard errors, the crystallite size
  L_a and, if the spectrum reaches 2800 cm⁻¹, the 2D band (~2700 cm⁻¹) with I_2D/I_G. **Copy** (tab-separated, for
  a spreadsheet) or **Save CSV…**; the fit is drawn on the plot and the peak table/peak CSV export list the bands.
  - G (BWF): I(ω) = I₀(1 + 2(ω−ω₀)/(qΓ))² / (1 + (2(ω−ω₀)/Γ)²). The reported G position is the **maximum**
    ω₀ + Γ/(2q), not ω₀ (also listed). q < 0 puts the tail on the low-shift side (Ferrari & Robertson); a large
    |q| is a Lorentzian. The BWF area is taken above its asymptote I₀/q²: π I₀ Γ (1 − 1/q²)/2.
  - L_a (nm) = 2.4·10⁻¹⁰ λ⁴ / (I_D/I_G) from the **area** ratio (Cançado et al. 2006), λ = 532 nm: 19.2 nm / (I_D/I_G).
    For spectra from other instruments λ is taken from the file, or from its name (`..._405nm_...`); if neither names the
    laser, 532 nm is used and the result says so.
    Valid for nanocrystalline graphite (L_a ≳ 2 nm); for amorphous carbon it is meaningless.
  - A row *uncertain* names a band whose width or area the fit does not decide: do not use that value.
  - For a series, use the *Carbon* quantities in **Analysis ▸ Peak trends**.
  If the D and G bands do not describe the spectrum (R² below 0.5) there is no ratio and no L_a; below 0.85 a note asks
  to check the fit by eye.
- **Band help:** tick *organic*, *inorganic* or both (mixed samples) to show the typical Raman ranges of
  functional groups, ions, minerals and oxides above the spectrum (about 290 entries; zoom in to see more, hover
  a bar for details). The peak table then lists possible assignments for every peak, most specific first, and
  the peak CSV export includes them. Ranges are typical values; positions shift with phase, hydrogen bonding
  and neighbouring groups. The table is `cpp/resources/band_assignments.csv`.
- **Add to library…** (next to *Calculator…*): the ticked spectrum; with several ticked you choose which.
- **Match:** identifies the ticked spectrum (with several ticked you choose which): the Library area opens on
  its *Match* tab with the spectrum as the query and the library entries ranked against it.
- **Export:** ticked spectra as CSV, JCAMP-DX (one or multi-block), SPC or one table on a common axis; the
  peak table as CSV; the plot as PNG or SVG.

## Library

A spectral library is an SQLite file (**New library…**, **Open…**). Add spectra from Data or Measure, from
files, or import a RRUFF folder. Select a spectrum and press **Match** to rank the library entries against
it; *Filters* narrow the search. Three methods: **Full spectrum** (the default) correlates the whole spectra (hit quality index) and copes
best with fluorescence and broad or overlapping bands; **Peaks** compares peak positions with every entry's peak
or band list; **Mixture** fits 1–3 of the best full-spectrum hits. In full-spectrum search, entries
that only have a band list are compared with a spectrum drawn from their bands, using the typical peak width of
your spectrum; such hits are marked *(band list)*. The method you choose is remembered. Matching removes the baseline with *arPLS* by default, so fluorescent
samples are still matched to clean reference spectra (classic SNIP left part of the fluorescence behind and
matched them to the wrong entry).

**Reference entries.** The default library comes with literature reference entries: band positions of common
substances (silicon, graphite, anatase, lithium carbonate, microcrystalline cellulose, β-carotene), common
solvents (water, alcohols, acetone, acetonitrile, DMSO, DMF, organic carbonates, chlorinated and aromatic solvents, alkanes) and the
ASTM E1840 shift standards (cyclohexane, paracetamol, naphthalene, polystyrene, sulfur, toluene). Band-list
entries come with their sources (DOIs), the excitation laser, notes on composition and phase, and a confidence. Most bands carry a
relative intensity; where the source gave none, it is an estimate of typical published spectra (noted in the
entry); class *Literature*, tag *reference*. The default library also
has measured spectra from open data sets, usable with full-spectrum search: 25 polymers and related materials (PE, PP,
PTFE, PVDF, nylon, PET, PMMA, polyimide and more; Miller et al. 2022, CC BY 4.0; PEO: Karapin-Springorum et al. 2025,
CC0) and 415 minerals and inorganic compounds from the Raman Open Database (quartz, glass,
sapphire, calcite, gypsum, TiO₂, metal oxides and more; CC0, mostly 532 nm). The licence
and citation are in each entry. New versions of
LibreRaman update the reference entries of the default library; your own entries and the ones you edited are kept, and
unedited reference entries that are no longer in the set are removed. **Library ▸ Add
reference entries** does the same for any other library. Peak tables picked automatically by an older version (0.3.1 or older) are
re-picked the same way the first time the library is opened for writing; edited peak tables are kept.

**Own reference libraries.** Put your own collection of reference entries as `*.json` files into the folder `references`
beside the default library (hover the library's name for its place; Windows: `%APPDATA%`, Linux: `~/.local/share`, macOS:
`~/Library/Application Support`, there under *LibreRaman*). They are read at every start and searched like the others. The
format is that of the shipped set
([description](https://github.com/ohlincha/libreraman/blob/main/cpp/resources/reference/README.md)); a name and either
`peaks` or a `spectrum` are enough:

```json
[
 {"name": "My substance", "laser_nm": 532, "tags": ["own"],
  "peaks": [{"position": 520.5, "intensity": 1.0, "width": 4, "label": ""}]}
]
```

A changed file replaces its unedited entries; entries you edited stay, and so do all entries when the file is taken away. A
file with a fault is not read; the message names the file and the line. **Library ▸ Add reference entries** reads the
folder again, also into any other library.

An entry of the same name is not doubled: an entry from your own file is used instead of the shipped one (unless you edited
that), and a shipped entry that is new in an update is left out if you already have an entry of its name. The log names
them. When your entry is gone, the shipped one comes at the next start.

**Black samples.** When the D and G bands of carbon are the strongest bands of the spectrum, a sentence below the results
says so: the search then ranks the carbon, and weaker compounds beside it are not judged,
neither by the full-spectrum hits nor by *Mixture*.

### Withdrawn reference spectra

Version 0.7.7 withdrew these measured spectra: they do not show the named material, or cannot be shown to. **Check hits on
them from earlier versions again.** They came from the open data sets as published; the entries' band lists from the
literature are not affected.

| Entry | What the spectrum shows |
|---|---|
| Butadiene rubber (BR), Cellulose (measured spectrum), Chitin | D and G bands of carbon |
| SBS | no bands of styrene or butadiene |
| PFA, fluoroelastomer (FPM/FKM) | polyethylene or similar |
| Polycarbonate (PC), PBS, poly(vinyl alcohol) (PVA) | a terephthalate polyester, as PET |
| PBAT | cannot be told from PET |
| Poly(lactic acid) (PLA) | polypropylene and a foreign band at 835 cm⁻¹ |
| PVC, natural rubber latex, nitrile rubber (NBR) | a phthalocyanine pigment |
| Polystyrene (measured spectrum) | a dye beside polystyrene; use *Expanded polystyrene (EPS)* |
| UHMWPE, cellulose acetate, alginate | fluorescence, no bands of the polymer |
| PET (measured spectrum) | fluorescence; replaced by the spectrum of another sample |
| Europium oxide, samarium(III) oxide | luminescence of the ion, not Raman bands |
| Tungsten dioxide | WO₃ |
| Vanadium(IV) oxide | V₂O₅ |
| Lithium metaborate | mostly lithium carbonate |
| Pyrite | bands at 321, 342 and 362 cm⁻¹ instead of 343, 379 and 430 |

The spectra are removed from the default library at the first start. An entry you edited stays, with the reason in its
notes and the tag *withdrawn*. In any library, also a read-only one, the withdrawn spectra are no longer used in
searches; a spectrum of your own in such an entry is.

## Analysis

Multivariate analysis of a data set (e.g. a time series): **PCA**, **EFA**, **MCR-ALS** (with
non-negativity, unimodality and closure constraints), **NNLS fit** against known spectra, and **Peak trends**
(band areas vs time with kinetic fits). "≈" in the table of band values marks
a fitted width or area that the spectrum does not decide (the reason is in the tooltip and in the exported CSV). Peak trends also offer the carbon D/G quantities *Carbon I_D/I_G
(area)*, *(height)*, *Carbon L_a* and *Carbon G position* (D Lorentzian + G BWF as in **Tools ▸ Carbon D/G
analysis…**; the fit region is the band's range if it spans 1300–1620 cm⁻¹, else 950–1800 cm⁻¹). *Carbon L_a* is calculated with the laser of each spectrum, taken from
the file or its name; a spectrum whose laser is not known gets no L_a, and the note below the plot says so. Computed spectra from Gaussian, ORCA, xtb and others can be loaded for
comparison.

## Calibration

The Raman shift axis comes from the instrument's **factory calibration**. For a new instrument, load its
`BS_Device_Settings.ini` (in the `BS_System` folder of the instrument PC) once with **Instrument → Load factory
calibration…**; it is stored per serial number and used whenever that instrument is connected. A user calibration corrects it
using one or more reference standards. The header shows which calibration is in use; **Revert to factory
calibration** returns to the factory one at any time.

### Steps (one tab each; Check and accept stays below them)

1. **Standards.** Tick the standard(s) you have. Below the list are the reference bands of the selected one.
2. **Spectra.** Put the standard in, close the compartment, arm, press **MEASURE** (or *Load file…*). The
   table shows how many reference bands were found. Repeat for each ticked standard.
   With 3 scans or more, cosmic rays are left out of the mean (also in the quick check).
3. **Fit.** Choose the kind of calibration and press **Fit**:
   - *Polynomial correction*: a smooth correction to the factory calibration. *Degree auto* picks offset,
     linear, quadratic or cubic depending on how many bands there are and how much of the detector they cover.
   - *One-point offset / laser wavelength*: every band moves by the same amount, equivalent to a slightly
     different laser wavelength. One band is enough (silicon 520.5 cm⁻¹ is the classic).
4. **Check and accept.** The checklist must pass before **Accept** is enabled.

### Reading the plots

- **Spectrum (top):** dashed lines are the reference bands, diamonds the matched peaks.
- **Deviation (bottom left):** residual of each band, for the calibration in use and for the new fit.
- **Whole detector (bottom right):** new calibration minus factory over every pixel. The **shaded range**
  is covered by the bands; outside it the correction is extrapolated. The dashed line is the calibration in
  use. A good calibration is a small, smooth curve. A curve that swings by several cm⁻¹ between the bands is
  a bad one, even if its band residuals are small.

![The Calibration area: choosing the standards (simulator)](manual-calibration-offset.png)

### Choosing standards

- Bands should be **sharp** and **spread over the whole range** you measure. A gap with no bands (ethanol has
  none between 1460 and 2870 cm⁻¹) leaves the correction unconstrained there.
- The **ASTM E1840** standards (cyclohexane, paracetamol, naphthalene, polystyrene, …) have certified band
  positions; solvents marked *literature* are fine but less exact.
- Combining standards helps: e.g. CCl₄ for the low end (218–790 cm⁻¹) plus cyclohexane or paracetamol.
- With only one standard, or a small correction, a **one-point offset** is the safe choice.

### Checking a calibration

**Quick check** measures a standard and compares it with the calibration in use without changing anything.
**History** lists all calibrations of the instrument (make an older one active again, or revert to factory).
*Remind after* sets when the program asks for a new check.

### Intensity correction

The detector, grating and filters don't respond equally at every wavelength, so band intensities far apart in
the spectrum (2D/G in carbons, or ratios of bands at 500 and 3000 cm⁻¹) depend on the instrument. The
**Intensity** tab measures a reference with a known emission curve and computes a correction factor:

| Reference | True curve |
|---|---|
| NIST SRM 2242 glass (532 nm) | the certified polynomial (NIST certificate, 150–4000 cm⁻¹) |
| NIST SRM 2242a glass (532 nm) | the certified log-normal curve (NIST certificate of 20 June 2025, 150–4000 cm⁻¹); choose the glass you measured |
| Tungsten-halogen lamp | blackbody (Planck) curve at the lamp's colour temperature, a few % approximation |
| Table from a file | two columns: Raman shift (cm⁻¹) and relative intensity, e.g. from a certificate |

A table from a file may use a decimal comma (with `;`, tabs or spaces between the columns). A table whose first
column is in nm or µm (said in its heading) is converted to Raman shift with the laser wavelength of the measurement;
without a laser it is refused. Only the axis is converted: the values are used as given, so a table given per
nanometre (a spectral density) needs the λ² factor applied before use. A table on a pixel axis is refused. The
heading may be quoted or a `#` comment line.

1. Put the reference in the sample position, choose it, and press **▶ MEASURE REFERENCE** (or **Use a saved
   spectrum…**). Use an exposure that keeps the signal well below saturation; the reference must reach S/N ≥ 50.
   A lamp is measured with the laser off: after the lamp spectrum, switch the lamp off when asked; its dark
   spectrum is subtracted. Changing the reference or the lamp temperature recomputes the result.
2. Check the plots: measured vs true curve (the valid range is shaded) and the correction factor next to the one
   in use. Warnings appear if the factor varies more than 30-fold or covers less than 1500 cm⁻¹.
3. **Accept** stores it for this instrument and channel (`response_<serial>_<channel>.json` next to the
   calibration files, with a dated history copy). **Remove correction** stops using it.

Tick **intensity correction** in Measure (Processing) or on the Data page to apply it. Raw data are never
changed; saved spectra carry the instrument's serial number, so the Data page corrects each file with its own
instrument's response. Outside the valid range the factor at the nearest end is used.

## Molly

Molly is a handheld Raman spectrometer with two lasers (785 and 852 nm) that is driven over the network. It
removes fluorescence and background itself and returns a finished spectrum from 300 to 3200 cm⁻¹. LibreRaman's
Molly support has not been tested on the instrument yet.

**Choosing it.** **Molly** in the menu at the top left, then **Connect**. The first
time, LibreRaman asks for Molly's **Address** (10.10.0.1 in the dock), **User name** and **Password**
(**Connect to Molly**; later **Instrument → Molly connection…**). It then asks Molly for its service namespace and
stores everything in a file that only your user account can read (on Windows this relies on the file permissions
Qt sets, which an administrator can still read). If Molly does not reveal its namespace, the dialog says so: use
**Load connection file…** with the connection file from the instrument's owner (below). On the first connection
LibreRaman remembers Molly's certificate (the log shows its SHA-256 fingerprint) and from then on refuses any
other; loading a connection file again keeps it. Make the first connection through the dock's cable rather than a
shared Wi-Fi network. **Instrument → Forget Molly's certificate** is for a repaired or replaced instrument.
**Simulator** in the instrument menu, with *Molly* in its bar, gives a simulated Molly.

**Connection test.** **Help → Molly connection test…** (Address, User name, Password, **Run**) sends Molly two
reading requests (its service description, `GET /soap/Info?wsdl`, and one status request) and shows the TLS
connection, Molly's certificate, both answers and whether a connection file is needed. **Save report…** writes it
to a text file (without the password) to send to whoever helps with the connection. The same from a command
prompt: `LibreRamanCLI molly-probe --host 10.10.0.1 --user USER` (asks for the password without showing it;
`--password-stdin` reads it from standard input; `--out FILE`, default `molly-probe.txt`; `--port`, default 8443).

**The connection file.** Needed only when Molly does not reveal its namespace. A plain UTF-8 text file (any name; LibreRaman keeps its copy as `molly.conf` in
`~/.config/libreraman/` on every system, or `$XDG_CONFIG_HOME/libreraman/`). It can be written by hand:

```
[molly]
# lines starting with # or ; are comments; keys are not case-sensitive
host=10.10.0.1
port=8443
namespace=<the service namespace>
user=<user name>
password=<password>
certificate_sha256=<64 hexadecimal digits>
```

| Key | Required | Meaning |
|---|---|---|
| `host` | no (10.10.0.1) | Molly's address: 10.10.0.1 in the dock, or its Wi-Fi address (IPv4 or host name) |
| `port` | no (8443) | Molly's HTTPS port |
| `namespace` | yes | the XML namespace of Molly's services: the `xmlns="…"` of the element inside `<soap:Body>` in any message the maker's software sends (e.g. `GetDeviceStatus`) |
| `user`, `password` | user: yes | the login the maker's software sends with every request (its HTTP `Authorization: Basic` header is base64 of `user:password`) |
| `certificate_sha256` | no | SHA-256 of Molly's certificate (DER), in hex; when missing, the first connection stores it |

Each value is the rest of the line after `=`, without leading or trailing blanks (a password cannot start or end
with a blank or contain a line break); only the `[molly]` section is read. The namespace and login can be read
from a recording of the maker's software (LibreTap/Tick records the decrypted messages). The fingerprint can be
checked independently with OpenSSL 3 (cable connected):
`openssl s_client -connect 10.10.0.1:8443 -tls1 -cipher 'DEFAULT:@SECLEVEL=0' </dev/null | openssl x509 -noout -fingerprint -sha256`
(write it in lower case without colons).

**TLS 1.0.** Molly only speaks the old TLS 1.0, which LibreRaman makes through OpenSSL 3. The Windows and macOS
installers include it; on Linux it comes with the system (install the `openssl` or `libssl3` package if connecting
reports that OpenSSL is missing).

**Measuring.** *Settings*: **automatic** lets the instrument choose the integration time and the number of scans;
**fixed** uses *Integration* (at most 60 s) and *Scans* (at most 1000). One spectrum takes about 2 s + 11 × the
total integration time (the instrument measures three shifted excitations per laser). There is no laser choice,
background, pre-bleach, Focus, *Acquire until S/N* or *as fast as possible* for Molly; the remote API refuses these
settings too (HTTP 400). Over the API, `exposure_s` 0 with `averages` 0 means automatic. While a repeated-measurement group is open the instrument cannot be switched.

**Connection.** While idle, LibreRaman asks Molly for its status every 30 s; when Molly no longer answers, or a
measurement's answer is lost, the connection is shown as lost (press **Connect** again). If a measurement's
answer is lost, LibreRaman cancels the measurement; if that fails too, the log says that the lasers' state is
unknown and the status bar shows *LASER ON*, also while the connection is lost, until a cancel succeeds (LibreRaman
retries every 30 s). The status bar shows both lasers under CHANNEL, *LASER ON* while
Molly measures, and under TIP the tip it detected in the last measurement (*at the last spectrum*: Molly does not
report its tip between measurements, so a tip changed since is shown with the next spectrum). Molly's laser must be
armed on the instrument, as Cora's must be: when it is not, Molly refuses the measurement at once and LibreRaman says
*Not armed: arm the laser on Molly, then measure again.* The LASER tile then shows *NOT ARMED* until the next
spectrum, and *ARMED (at the last spectrum)* after one; before the first measurement it shows *OFF* (Molly cannot be
asked whether it is armed). Molly calibrates itself with every
measurement, so the Calibration area only shows its qualification state (OQ/PQ).

### Network set-up (Molly)

Molly's dock has an Ethernet port. Molly has the address **10.10.0.1** there and gives out no addresses, so the
computer's Ethernet port needs a fixed address: **10.10.0.2**, mask **255.255.255.0**, no gateway and no DNS.
Connect the cable from the dock to the computer, then:

**Windows 10 and 11**

1. Settings → Network & internet → Ethernet (Windows 10: Settings → Network & Internet → Ethernet → the
   adapter's name).
2. Under *IP assignment* choose **Edit** (Windows 10: *IP settings → Edit*), then **Manual**.
3. Switch **IPv4** on. IP address `10.10.0.2`, Subnet mask `255.255.255.0` (Windows 11 may ask for the prefix
   length: `24`), leave Gateway and DNS empty.
4. **Save**.

**macOS**

1. System Settings → Network → the Ethernet port (for a USB adapter: its name) → **Details…**
   (macOS 12 and older: System Preferences → Network → Ethernet).
2. TCP/IP: Configure IPv4 **Manually**; IP address `10.10.0.2`, Subnet mask `255.255.255.0`, Router empty.
3. **OK**, then **Apply** if asked.

**Linux**

- Desktop (GNOME): Settings → Network → the wired connection's ⚙ → IPv4 → **Manual**; Address `10.10.0.2`,
  Netmask `255.255.255.0`, Gateway empty; **Apply**, then switch the connection off and on.
- Terminal (NetworkManager; replace `eth0` with the port's name from `nmcli device`):

  ```
  sudo nmcli connection add type ethernet ifname eth0 con-name molly ipv4.method manual ipv4.addresses 10.10.0.2/24 ipv6.method disabled
  sudo nmcli connection up molly
  ```

Check with `ping 10.10.0.1` (Molly switched on and in its dock), then press **Connect**.

**Wi-Fi.** Molly can also join a Wi-Fi network. Then no fixed address is needed on the computer; enter the address
set on Molly under **Instrument → Molly address…** (for the dock again: `10.10.0.1`).

