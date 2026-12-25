# Versions

Newest first. The program was called LibreRamen up to 0.3.9.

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
