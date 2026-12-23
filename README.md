# LibreRaman

Open-source, cross-platform software for Raman spectrometers that deserve a second life.
The first supported instrument is the **Anton Paar Cora 5000** (BaySpec hardware inside, 532 nm
and 1064 nm lasers), whose vendor software needs an old, never-updated Windows. LibreRaman talks
to the instrument directly over USB from Linux, Windows 10/11 and macOS and adds what the
vendor software lacks: scheduled scans, time series and calibration against common standards.

**Latest release: [0.7.8](https://github.com/ohlincha/libreraman/releases/latest)** (23 December 2026): Windows: an update from LibreRamen (the name until 0.3.9) removes the old program and its icons, which went on starting the old version. 0.7.7: Corrects the shipped reference library: 18 polymer and 6 mineral spectra showed another material and are withdrawn, and the PET spectrum is replaced. **Check earlier library hits on these entries again**: butadiene rubber, cellulose (measured spectrum), chitin, SBS, PFA, FPM/FKM, PC, PBS, PBAT, PVA, PLA, PVC, natural rubber latex, NBR, polystyrene (measured spectrum), UHMWPE, cellulose acetate, alginate, PET; europium oxide, samarium oxide, WO₂, VO₂, LiBO₂, pyrite ([reasons](docs/MANUAL.md#withdrawn-reference-spectra)). Carbon black, for example, was named butadiene rubber or cellulose. Your default library is corrected at the first start; your own entries are kept. The crystallite size L_a uses each spectrum's own laser (it was always calculated for 532 nm: three times too large for 405 nm). 0.7.6: One instrument menu at the top left, the same in every program: Files only, the instrument, or the Simulator; choosing never connects (press Connect), and the last choice is selected again next time. 0.7.5: The series heat map's colour scale is taken from the data (it was not applied); Data page in three rows, stacked offset and angle typed in. 0.7.4: Start on the sign-in page takes the highlighted name however it was chosen (mouse, keyboard or assistive tools) and asks for one if none is chosen. 0.7.3: Simulator: LibreRaman --sim --demo reaction measures a reaction (A → B → C) as a series and resolves it with MCR-ALS, in about half a minute; simulated series run as fast as the simulator. 0.7.2: STOP is grey when nothing runs; signing in is possible while the instrument connects. 0.7.1: Signed out after a while without input? Sign in again and your save folder is as you left it. 0.7.0: *Who is measuring?* sign-in with a folder per user, automatic sign-out and File → Usage log (as in LibreIR and LibreUVVis); Help → Methods and references (each calculation, when to trust it, 28 checked references); File → Open… for every spectrum and series the program writes.

*LibreRaman is an independent project, not affiliated with or endorsed by Anton Paar or BaySpec.
Product names are used only to describe compatibility.*

**Status: 0.7.0.** (Called LibreRamen up to 0.3.9.) The C++/Qt 6 application (`cpp/`) is the main program: measurement (single spectra and
time series with a laser watchdog), Data (overlay, waterfall, heat map, peak fitting, export to CSV, JCAMP-DX,
SPC), Library (SQLite, matching), Analysis (PCA, EFA, MCR-ALS, peak trends with kinetics, computed spectra
from Gaussian/ORCA/xtb/...), Calibration (standards wizard), a local API and an MCP server. Verified on the
real instrument at 532 nm (Windows 11, macOS 12 and Linux); 1064 nm is untested (faulty channel on the development
unit). See [PROTOCOL.md](PROTOCOL.md).
Molly, a handheld 785 + 852 nm Raman spectrometer driven over the network, is supported since 0.5.0 (with a
simulator); untested on the instrument so far. Its TLS 1.0 goes through OpenSSL 3, which the Windows
and macOS installers include and Linux provides.

## New in 0.6.0

![The spectrum browser and the All loaded plot (simulator)](docs/screenshot-browser.png)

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

![LibreRaman measuring a time series (simulator)](docs/screenshot-measure.png)

![Peak trends: fitted band areas vs time with kinetic fits](docs/screenshot-trends.png)

**Documentation:** the **[quick start](docs/QUICKSTART.md)** for lab users (install, connect, laser safety, measure,
focus, export, calibration check, troubleshooting; printable:
[LibreRaman-QuickStart.pdf](docs/LibreRaman-QuickStart.pdf)) and the **[manual](docs/MANUAL.md)** for how to
measure, analyse and calibrate in detail ([LibreRaman-Manual.pdf](docs/LibreRaman-Manual.pdf)). Both are also in the
program under **Help**. `tools/manual_pdf.sh` remakes the PDFs (pandoc and Chrome).

## Install

On Debian 13 and Ubuntu 24.04 the simplest way is the APT repository, which also brings updates with
`sudo apt upgrade`:

```
sudo apt install -y curl
sudo install -d -m 0755 /etc/apt/keyrings
sudo curl -fsSL https://ohlincha.github.io/apt/ohlincha.gpg -o /etc/apt/keyrings/ohlincha.gpg
echo "deb [signed-by=/etc/apt/keyrings/ohlincha.gpg] https://ohlincha.github.io/apt trixie main" \
  | sudo tee /etc/apt/sources.list.d/ohlincha.list
sudo apt update && sudo apt install libreraman
```

On Ubuntu 24.04 write `noble` instead of `trixie`.

Installers are attached to each
[release](https://github.com/ohlincha/libreraman/releases) (and to every CI run of *Build installers*):

| System | File | Notes |
|---|---|---|
| Windows 10 (1809+)/11, x64 | `LibreRaman-<version>-Windows-x64-Setup.exe` | also installs the USB drivers, see below |
| Windows 7 SP1, x64 | `LibreRaman-<version>-Windows7-x64-Setup.exe` | community-patched Qt; untested on real Windows 7 |
| macOS 12+ (Apple Silicon and Intel) | `LibreRaman-<version>-macOS-universal.dmg` | drag LibreRaman to Applications |
| Ubuntu 24.04+, Debian 13+ | `libreraman_<version>_amd64.deb` | `sudo apt install ./libreraman_<version>_amd64.deb` |
| other Linux (Debian 12, Ubuntu 22.04, Fedora, …) | `LibreRaman-<version>-Linux-x86_64.AppImage` | `chmod +x` and run; udev rule see below |

Every package contains the program `LibreRaman` and the command line `LibreRamanCLI`
(Windows: both in the installation folder; macOS: `LibreRaman.app/Contents/MacOS/LibreRamanCLI`;
Linux: `/usr/bin`). `LibreRaman --sim` starts with the simulator (else *Files only*, or the Cora found on USB, and **Connect**).

### Windows

Run `LibreRaman-<version>-Windows-x64-Setup.exe` and accept
the administrator prompt: it also installs the USB drivers. The instrument's USB devices need Microsoft's generic WinUSB
driver; the installer binds it with [libwdi](https://github.com/pbatard/libwdi)'s `wdi-simple`
(the library behind Zadig), so nothing has to be downloaded separately:

- **spectrometers** (BaySpec `BA8C:1688`): always, also if the instrument isn't connected yet;
- **I/O board** (Prolific PL2303 `067B:2303`, which Prolific's current driver refuses as
  "PL2303HXA PHASED OUT"): only if it is connected and refused. Ordinary USB-serial cables use the same
  ID and keep their own driver; with several connected, unplug the others first;
- the MCP2200 (`04D8:00DF`, ARM button and compartment) uses Windows' own driver.

If the instrument was not connected during installation, or Windows Update later puts Prolific's driver
back, use **Instrument → Repair USB drivers…** (or *Start menu → LibreRaman → Repair USB drivers*).
A log is kept in `%ProgramData%\LibreRaman\drivers.log`. After this, the vendor software no longer
works on that PC.

### macOS

The app is not notarised (no paid Apple developer account), so macOS refuses the first start: open
*System Settings → Privacy & Security* and click **Open Anyway** (macOS 15), or right-click the app → **Open**
(macOS 12–14). Alternatively: `xattr -dr com.apple.quarantine /Applications/LibreRaman.app`. LibreRaman uses macOS's own
USB and serial drivers; nothing else is installed.

### Linux

The `.deb` installs a udev rule (`/usr/lib/udev/rules.d/70-libreraman.rules`) that gives the logged-in user
access to the spectrometers and the ARM button; the I/O board's serial port needs membership in the `dialout`
group (`sudo usermod -aG dialout $USER`, then log in again). With the AppImage, install the rule yourself:
`sudo cp 70-cora.rules /etc/udev/rules.d/ && sudo udevadm control --reload && sudo udevadm trigger`.
The AppImage's command line program is in the image: `./LibreRaman-*.AppImage --appimage-extract`, then
`squashfs-root/usr/bin/LibreRamanCLI`.

### From source

LibreRaman is built with CMake and Qt 6, see [cpp/README.md](cpp/README.md).

The full feature plan is in [docs/SPECIFICATION.md](docs/SPECIFICATION.md).

## What's inside the instrument

A USB hub with: two BaySpec spectrometers (`ba8c:1688`, "BS2ACCD" for 532 nm and "BS2BASE" for
1064 nm), an I/O board on a Prolific serial port (power switching, 532 nm laser on/off), a CP210x
laser driver (1064 nm), and an MCP2200 that reports the state of the instrument's ARM button.
No vendor drivers are needed on Linux.

## Command line

`LibreRamanCLI` drives the instrument without the window (add `--json` for machine-readable output,
`--sim` for the simulator):

```
LibreRamanCLI status                       # armed? compartment? spectrometers?
LibreRamanCLI init                         # vendor-style start-up (no laser)
LibreRamanCLI dark -e 1                    # dark frame, laser off
LibreRamanCLI acquire -e 1 -n 3 -o s.csv   # 532 nm: 3 x 1 s, background-subtracted
LibreRamanCLI series -e 1 -n 1 --interval 10 --count 60 --background once
LibreRamanCLI shutdown                     # like the vendor's Shutdown
LibreRamanCLI --remote ...                 # talk to the running application
```

`--ini BS_Device_Settings.ini` loads the factory calibration of your own instrument (copy the file
from the vendor software's `BS_System` folder); without it, the development unit's values are used.

## Laser safety

LibreRaman only switches the laser on when the instrument is **armed** (the ARM button on the
instrument). The instrument's own interlock cuts
the laser when the sample compartment is open. *Focus* mode (laser on continuously while the sample distance is
set) also runs with the compartment open when the lid-open accessory is attached, with a red warning: wear laser
goggles. Always use your laboratory's laser precautions.

## Calibration

The program ships with a library of **reference standards**: the ASTM E1840 set (cyclohexane,
naphthalene, polystyrene, sulfur, paracetamol, benzonitrile, toluene/acetonitrile, indene), common
solvents (CCl₄, CHCl₃, CH₂Cl₂, toluene, benzene, acetonitrile, acetone, ethanol, methanol, isopropanol,
DMSO, ethylene glycol) and solids (silicon, diamond, calcite, anatase, rutile, PTFE, BaSO₄).
`LibreRamanCLI standards` lists them. Measure one or more of whatever your lab has and fit:

```
LibreRamanCLI calibrate --standard chloroform --standard ethanol     # guided, live
```

The program finds the peaks, matches them to the reference bands, fits a new pixel → Raman shift
polynomial, prints the residual of every band and, if you accept, stores it for that instrument.
With CCl₄, CHCl₃ and ethanol on the development unit: 19 of 19 bands matched, RMS 1.0 cm⁻¹
(factory calibration: about +2 cm⁻¹ off).

### Factory calibration

The wavelength calibration is instrument-specific. It is read from the vendor software's
`BS_System/BS_Device_Settings.ini` (copy it from the instrument PC) with **Instrument → Load factory
calibration…**; it is stored per serial number (`factory_<serial>.ini` next to the user calibrations) and used
whenever that instrument is connected. Without it, the built-in values of the development instrument
(S/N 99002169, listed in PROTOCOL.md) are used and the log says so.

## License

MIT. The protocol was worked out from USB traffic for interoperability with an instrument we own.

Not affiliated with or endorsed by any instrument manufacturer; product names are used only to state compatibility.
