# LibreRaman

Open software for Raman spectrometers: it measures single spectra and time series, identifies and analyses them, and calibrates against
common standards.

![LibreRaman: three solvents measured on the simulator](docs/screenshot-browser.png)

## Install

**[Download the latest release](https://github.com/ohlincha/libreraman/releases/latest)**

| System | File |
|---|---|
| Windows 10 (1809 or later), 11 | `LibreRaman-…-Windows-x64-Setup.exe`. It also installs the USB drivers |
| Windows 7 SP1 (64-bit) | `LibreRaman-…-Windows7-x64-Setup.exe` |
| macOS 12 or later | `LibreRaman-…-macOS-universal.dmg` |
| Debian 13, Ubuntu 24.04 | `.deb`, or `sudo apt install libreraman` from the [APT repository](https://ohlincha.github.io/apt) |
| Other Linux | `LibreRaman-…-Linux-x86_64.AppImage` |

**Read before installing on the Cora's own Windows PC:** the USB driver that LibreRaman needs stops the manufacturer's software from working.

First start on macOS, access rights on Linux, repairing the USB drivers: [docs/INSTALL.md](docs/INSTALL.md).

To try the program without an instrument, choose *Simulator* in the instrument menu, or start `LibreRaman --sim`.

## Instruments

| Instrument | Laser | Connection |
|---|---|---|
| Anton Paar Cora 5000 | 532 nm and 1064 nm | USB |
| Molly, a handheld spectrometer | 785 nm and 852 nm | Network |

## Use

1. **Sign in** with your name, choose the instrument and press **Connect**.
2. Put the sample in, close the compartment and press the **ARM** button on the instrument.
3. Type the sample's name, set the exposure and press **MEASURE**. For a time series, set the interval and the number of spectra and press
   **START SERIES**.

| Area | For |
|---|---|
| Measure | Spectra, time series, focusing the sample |
| Data | Overlay, waterfall and heat map; baseline, smoothing, peak fitting; export to CSV, JCAMP-DX and SPC |
| Library | Reference spectra, and which of them match yours |
| Analysis | Peak trends with kinetics, PCA, EFA, MCR-ALS; calculated spectra from Gaussian, ORCA, xtb and others |
| Calibration | A guided calibration with standards |

A processed spectrum is marked with a pencil, and LibreRaman asks before it replaces recorded raw data.

Read the [quick start](docs/QUICKSTART.md) ([PDF](docs/LibreRaman-QuickStart.pdf)) first. The [manual](docs/MANUAL.md)
([PDF](docs/LibreRaman-Manual.pdf)) has the details. Both are in the program under *Help*.

**Used a version before 0.7.7?** Some reference spectra in its library showed another material. Check old library hits against
[the list](docs/MANUAL.md#withdrawn-reference-spectra).

## Laser safety

- LibreRaman switches the laser on only when the instrument is armed.
- On the Cora, the instrument's own interlock cuts the laser when the compartment is open. With the lid-open accessory, *Focus* runs with
  the compartment open: wear laser goggles.
- Always follow your laboratory's rules for lasers.

## Calibration

Measure one or more standards that you have, for example ethanol, toluene, polystyrene or silicon. LibreRaman finds the bands, fits a new
wavenumber scale and shows how far each band is off. You decide whether to use it.

Each Cora also has a factory calibration of its own. Load it once with *Instrument ▸ Load factory calibration…*: it is the file
`BS_System/BS_Device_Settings.ini` on the PC with the manufacturer's software. Without it, LibreRaman uses the values of another
instrument, and says so in the log.

## What has been tried

| | Tried | Not yet |
|---|---|---|
| Cora 5000, 532 nm | Measured on Windows 11, macOS 12 and Linux | |
| Cora 5000, 1064 nm | | On an instrument: this channel was faulty on the one used for development |
| Molly | The simulator | The instrument |
| Windows 7 version | | A real Windows 7 PC |

## From the command line

```
LibreRamanCLI status
LibreRamanCLI acquire -e 1 -n 3 -o s.csv       # 532 nm, 3 × 1 s
LibreRamanCLI series -e 1 -n 1 --interval 10 --count 60 --background once
LibreRamanCLI calibrate --standard chloroform --standard ethanol
LibreRamanCLI --remote ...                     # operates the open window
```

`--sim` uses the simulator and `--json` prints JSON. There is also an MCP server for AI assistants.

## Build

CMake and Qt 6: see [cpp/README.md](cpp/README.md).

[What is new](CHANGELOG.md) · [Methods and their sources](docs/METHODS.md) · Protocols: [Cora 5000](PROTOCOL.md),
[Molly](docs/protocols/molly.md)

C. André Ohlin, Umeå University. MIT licence.

Not affiliated with or endorsed by any instrument manufacturer; product names are used only to state compatibility. The protocol was worked
out from USB traffic for interoperability with an instrument we own.
