# Versions

Newest first. The program was called LibreRamen up to 0.3.9.

## 0.7.19 (2 January 2027)

- Text files with several data columns give one spectrum per column, all in the same window, each named from its
  heading. Columns of SD, errors, counts (n) or one constant value are left out, and a note says which. Before, only
  the first data column was read. Columns with fewer than two values and rows without an x value are left out with
  a note, whatever their position; quoted headings and headings such as "t=0s" are read as headings; a file whose
  data columns are all left out opens nothing and says why.
- SPC files with absolute wavenumbers (all x above 5000 cm⁻¹) are converted to Raman shift with the laser wavelength
  in the file. Without one, the window asks for it; `--remote open FILE --laser-nm N` and the new command
  `read --from FILE [--laser-nm N] [--json]` take it as an option and refuse without it. Before, such a file was
  read as Raman shift. A laser power in the file ("500 mW") is never taken for the wavelength, and a wavelength
  given (the window's answer, `--laser-nm`) is used instead of the file's.
- The first line of a recording ("Cora 5000 spectrum, <time>") is shown as the instrument and the time it was
  recorded, not as a garbled key.
- Intensity-correction tables: decimal commas are read; a table in nm or µm is converted with the laser wavelength
  (refused without one); a table on a pixel axis is refused in any spelling of the heading, also when quoted or in a
  `#` comment line.

## 0.7.18 (2 January 2027)

- The usage log (logs/usage.csv) saved again by a spreadsheet is read: semicolons or tabs between the columns,
  Windows-1252 text, dates written back as "2027-01-02 09:00". Before, such a log was read as empty and the next
  sign-in replaced it with one row: the earlier sessions were lost.
- A usage log that can't be read for certain (a column the program does not write, a row of another width, a quote
  left open, a date that can't be read) is never changed: it is kept as it is, the reason is given at sign-in and in
  the usage window, and Export CSV says so, too.

## 0.7.17 (2 January 2027)

- Opening files: text in UTF-16 or Latin-1 and files with a UTF-8 BOM are read (a JCAMP-DX file with a BOM was read as
  two columns). Decimal commas with semicolons or tabs between the columns are read (were read as x 150, y 5).
- Empty cells: a shorter spectrum in a series table no longer gets 0 in its empty cells; a vendor text file no longer
  stops at a shift without intensity.
- Absolute wavelength axes (column header in nm or µm, JCAMP-DX and SPC in nm or µm) are converted with the
  laser line named in the file (not the laser power), or refused with the reason; they were read as Raman shift.
- JCAMP-DX: compressed data (SQZ, DIF, DUP) are decoded, "?" is a missing point, several blocks in one file are several
  spectra; a point count that disagrees with the data is refused. An empty cell in a tab-separated file no longer
  moves the next column in.
- The program's own files: the table export opens again;
  spectra normalised to unit area keep their digits in exported CSV, JCAMP-DX and tables (were rounded to 4 decimals).

## 0.7.16 (2 January 2027)

- Calibration standards: indene is no ASTM E1840 material; it is now a literature standard (tolerance 2 cm⁻¹, was 0.5).

## 0.7.15 (2 January 2027)

- Intensity correction: **NIST SRM 2242a (glass, 532 nm)** is a second choice beside SRM 2242, with its own certified
  curve (log-normal model of the NIST certificate of 20 June 2025, 150–4000 cm⁻¹). The saved correction and corrected
  results name the glass used; corrections saved earlier load as before.

## 0.7.14 (1 January 2027)

- Intensity correction with NIST SRM 2242 (532 nm): the built-in curve was the one of SRM 2241, the 785 nm glass, and the
  Intensity tab took the same values from the instrument's settings file. Band ratios far apart were wrong (3000 to 1000 cm⁻¹
  by a factor of 1.58). Now the certificate's coefficients (150–4000 cm⁻¹); corrections saved earlier are converted exactly
  when loaded, with a note. Calculations checked against published formulas and worked examples (new tests).

## 0.7.13 (31 December 2026)

- The instrument menu has **Simulator** again, as its last entry; Help > Practice run is gone. Its bar chooses the instrument it plays. Every start is on an instrument (a Cora found on USB first), also when the simulator was used last. Files open always.
- Command line: `simulator on` and `simulator off` replace `practice`; `state` says `simulator`; the simulator bar's commands are `window.simulator-…`. Refused while it measures. Quit names a simulated measurement.

## 0.7.12 (27 December 2026)

The first version of the program, in Python, is removed: its installers (`LibreRaman-Setup-0.1.0.exe`, `LibreRaman-Windows.zip`, `LibreRamanCLI-Windows.zip`, `LibreRaman-macOS-Intel.dmg`) are no longer part of a release. Macs with an Intel processor use the universal .dmg. The small Python client that drives the running program is now `clients/python/libreraman_client.py`.

## 0.7.11 (26 December 2026)

Reference library: ethylene, ethyl methyl, diethyl, fluoroethylene and vinylene carbonate are among the solvents again. If you already have an entry of the same name, yours is used and the shipped one is left out; the log names it. When yours is gone, the shipped one comes at the next start.

Calibration: cosmic rays are taken out of calibration and quick check spectra (three scans or more). Only where one scan alone stands far above all the others, 3 pixels wide at most, is its value replaced by the one expected from the others; everywhere else the result is the plain mean, also when the scans differ in brightness or background. Saturated pixels are never changed. In a simulation of 2000 calibrations (5 scans of 1 s) a ray or noise put a band more than 2 cm⁻¹ off in 33; now in 12, as many as without any rays (noise at weak bands).

Labels of reference lines in plots no longer touch the next line where there is room on the other side.

Peak fit, uncertainties: values of position, height, FWHM and area are the same as before, except that peaks which changed places during a fit are now listed in the order of the guesses. Repaired:

- Carbon D/G: the standard errors of the band areas, of I_D/I_G (area) and of the L_a calculated from it left out the band shape and the link between height and width. On synthetic spectra the error of the area ratio is now 7 % smaller at the median for Lorentz + BWF (between 23 % smaller and 11 % larger), and 25 % larger for the five-band model (up to 38 %). The ratios themselves have not changed.
- Strongly overlapping peaks in spectra with very high counts: standard errors could come out too small (four times in a test spectrum with 3 × 10⁸ counts), and "uncertain" could be missing.
- Files with a falling wavenumber axis: every fitted peak was marked "width uncertain". It no longer is.
- A peak is marked "area uncertain" also where another solution fits as well with an area more than 30 % off.
- Peaks that changed places during a fit could be marked uncertain by comparison with their neighbour. Breit-Wigner-Fano peaks are compared by their FWHM.
- Guesses that all have the same width are fitted from several start widths, too.

Peak table without a fit: a broad band with a shoulder added on its flank, or with a sharp peak on it, could show a FWHM and area up to 70 % off. Both are now empty, and the neighbour is named: fit the peaks.

"Remove cosmic rays" on a single scan also lowers real bands with a FWHM of 2 pixels or less, to about half. This is not new; the program and docs/METHODS.md now say so.

What to do: repeat carbon D/G analyses whose area errors you have quoted (the area errors were wrong in 0.3.9 to 0.7.10), and fits of strongly overlapping peaks where the uncertainty matters (all versions up to 0.7.10). Peak tables: look again at broad bands with a sharp peak or shoulder on them.

## 0.7.10 (26 December 2026)

The reference library holds common substances; own reference libraries are read from a folder: every `*.json` file in `references`, beside the default library, at every start (docs/MANUAL.md, *Own reference libraries*). A file with a fault is named with the line.

The first start brings the default library to the new set. Your own entries, and reference entries you edited, stay.

## 0.7.9 (26 December 2026)

Everything in the window can be done from the command line and by AI agents: `LibreRamanCLI --remote commands` (AGENTS.md). Measurements from outside keep their conditions. The instrument menu names only instruments: files open always, and the simulator is Help > Practice run.

Every command is named after what it sets (`library.results-shown`, `analysis.region-from`), also in the dialogs. Labels say what a number is: "Series elapsed: 1 h 25 min", "Band at", units in the headings of the peak trend and quick check tables.

Peak table without a fit: where a neighbour makes the width at half height unreadable, FWHM and area are empty ("overlaps with 788: fit the peaks"); until now a wrong number stood there. Position and height stay. Beside a neighbour that leaves it readable, the FWHM is read at half height above the peak's own baseline instead of half its prominence. The same in the CSV, in `LibreRamanCLI peaks`, in the API (`null`, with `overlaps_with`) and in the library search.

The Carbon D/G window names the laser wavelength used for L_a and says when 532 nm is only assumed. Library: what the HQI compares, and "No match" below 60. Texts are shorter and name quantity and basis.

Exports: the peak table (CSV) has a new last column, `overlaps_with_cm-1`; in the carbon D/G table `error` is now `standard_error`, and heights and areas have units.

Fit of overlapping peaks: the widths and areas could be wrong although the curve looked right (two equal bands of 31 cm⁻¹, 26 cm⁻¹ apart, came out as 54 and 14). The fit now starts from several widths and keeps the best solution. This concerns every earlier version: fit overlapping peaks again. Where the spectrum does not decide the width, the row says so ("width uncertain: overlaps with 789") and the value is marked ≈. The standard error of a Voigt FWHM was too large. The CSV after a fit has three new last columns: `fwhm_err`, `area_err`, `uncertain`. Fits of single peaks and carbon D/G values are unchanged.

Area in the peak table: without a fit it is height × FWHM × 1.064 and is now called "area (Gaussian)", in the CSV `area_gaussian`; a Lorentzian band has 1.48 times this. After a fit it is "area (fit)", in the CSV `area_fit`. The numbers are unchanged; the JSON key is still `area`.

New headings in the analysis exports: `spectrum_number` (was `index`), `Q_residual`, `Hotelling_T2`, `explained_variance_fraction`, `cumulative_fraction`, `forward_singular_value_N`, `backward_singular_value_N`, `estimated_spectrum_N`. Pure variables are listed in cm⁻¹ (were indices).

Peak trends and Carbon D/G also say when a fit does not decide a width or an area: "≈" in the table of band values with the reason as tooltip, a note below the trends, a last column `uncertain` in the trends CSV, and rows `uncertain` in the D/G table and CSV. The D/G window is wider, and its texts are no longer cut. Labels of neighbouring peaks at the top of the plot are no longer cut.

## 0.7.8 (23 December 2026)

Windows: an update from LibreRamen (the name until 0.3.9) removes the old program and its icons, which went on starting the old version.

## 0.7.7 (23 December 2026)

Corrects the shipped reference library: 18 polymer and 6 mineral spectra showed another material and are withdrawn, and the PET spectrum is replaced. **Check earlier library hits on these entries again**: butadiene rubber, cellulose (measured spectrum), chitin, SBS, PFA, FPM/FKM, PC, PBS, PBAT, PVA, PLA, PVC, natural rubber latex, NBR, polystyrene (measured spectrum), UHMWPE, cellulose acetate, alginate, PET; europium oxide, samarium oxide, WO₂, VO₂, LiBO₂, pyrite ([reasons](docs/MANUAL.md#withdrawn-reference-spectra)). Carbon black, for example, was named butadiene rubber or cellulose. Your default library is corrected at the first start; your own entries are kept. The crystallite size L_a uses each spectrum's own laser (it was always calculated for 532 nm: three times too large for 405 nm).

## 0.7.6 (22 December 2026)

One instrument menu at the top left, the same in every program: Files only, the instrument, or the Simulator; choosing never connects (press Connect), and the last choice is selected again next time.

## 0.7.5 (21 December 2026)

The series heat map's colour scale is taken from the data (it was not applied); Data page in three rows, stacked offset and angle typed in.

## 0.7.4 (20 December 2026)

Start on the sign-in page takes the highlighted name however it was chosen (mouse, keyboard or assistive tools) and asks for one if none is chosen.

## 0.7.3 (20 December 2026)

Simulator: LibreRaman --sim --demo reaction measures a reaction (A → B → C) as a series and resolves it with MCR-ALS, in about half a minute; simulated series run as fast as the simulator.

## 0.7.2 (20 December 2026)

STOP is grey when nothing runs; signing in is possible while the instrument connects.

## 0.7.1 (14 December 2026)

Signed out after a while without input? Sign in again and your save folder is as you left it.

## 0.7.0 (14 December 2026)

*Who is measuring?* sign-in with a folder per user, automatic sign-out and File → Usage log (as in LibreIR and LibreUVVis); Help → Methods and references (each calculation, when to trust it, 28 checked references); File → Open… for every spectrum and series the program writes.

## 0.6.0 (10 December 2026)

- **Spectra list and Details** (left of the Measure area): every spectrum measured in the session and any file
  opened there. Select one to see how it was recorded (sample, comment, time, instrument, laser, exposure or
  integration, scans, tip, …) and every processing step applied to it.
- **Two plot tabs:** *Latest* (the newest spectrum) and *All loaded* (all shown spectra overlaid).
- **Right-click a spectrum:** colour, line width, hide/show, process (baseline, normalise, smooth, remove spikes,
  undo; applied to that spectrum only), save, save as, unload.
- **Raw data protected:** processed spectra carry a pencil mark (`*` while unsaved). Saving one over its recorded
  raw file asks *This is no longer the recorded raw data. Save under a new name, or overwrite?*; closing with
  unsaved changes warns.
- **Comment** beside the sample name, stored in the file of every spectrum measured.
- **Copy plot / Save plot…** (PNG 2000 px, SVG) from the right-click menu of either plot.
- **Molly:** arming works as on Cora: a measurement refused because the laser is not armed says *Not armed: arm
  the laser on Molly, then measure again.*, and the LASER tile shows *NOT ARMED* until the next spectrum. The TIP
  tile is marked *at the last spectrum*, because Molly reports its tip only with a measurement. Both are untested on
  the instrument (simulator only).

**Documentation:** the **[quick start](docs/QUICKSTART.md)** for lab users (install, connect, laser safety, measure,
focus, export, calibration check, troubleshooting; printable:
[LibreRaman-QuickStart.pdf](docs/LibreRaman-QuickStart.pdf)) and the **[manual](docs/MANUAL.md)** for how to
measure, analyse and calibrate in detail ([LibreRaman-Manual.pdf](docs/LibreRaman-Manual.pdf)). Both are also in the
program under **Help**. `tools/manual_pdf.sh` remakes the PDFs (pandoc and Chrome).
