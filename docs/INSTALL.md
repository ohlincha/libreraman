# Installing LibreRaman

Every package has the program `LibreRaman` and the command line `LibreRamanCLI`: on Windows both are in the installation folder, on macOS in
`LibreRaman.app/Contents/MacOS/`, on Linux in `/usr/bin`.

## Windows

The installer asks for administrator rights because it installs the USB drivers for the Cora 5000. It uses Microsoft's WinUSB driver, set up
by [libwdi](https://github.com/pbatard/libwdi). Nothing has to be downloaded separately.

- **Spectrometers** (`BA8C:1688`): always, also when the instrument is not connected yet.
- **I/O board** (Prolific PL2303, `067B:2303`): only if it is connected and Prolific's own driver refuses it ("PL2303HXA PHASED OUT").
  Ordinary USB-to-serial cables use the same ID and keep their driver. With several connected, unplug the others first.
- **ARM button and compartment** (MCP2200, `04D8:00DF`): Windows' own driver is used.

If the instrument was not connected during the installation, or Windows Update has put Prolific's driver back, use
*Instrument ▸ Repair USB drivers…*. The log is `%ProgramData%\LibreRaman\drivers.log`.

The manufacturer's software no longer works on that PC afterwards.

## macOS

The app is not notarised by Apple, so macOS refuses the first start.

- **macOS 15**: *System Settings ▸ Privacy & Security ▸ Open Anyway*.
- **macOS 12 to 14**: right-click the app ▸ **Open**.
- **In Terminal**: `xattr -dr com.apple.quarantine /Applications/LibreRaman.app`

No drivers are needed.

## Linux

The `.deb` gives the person at the desktop access to the spectrometers and the ARM button. The I/O board's serial port needs one more step:
`sudo usermod -aG dialout $USER`, then log in again.

With the AppImage, make it executable (`chmod +x`) and install the [access rule](../70-cora.rules) yourself:

```
sudo cp 70-cora.rules /etc/udev/rules.d/ && sudo udevadm control --reload && sudo udevadm trigger
```

The command line is inside the image: `./LibreRaman-*.AppImage --appimage-extract`, then `squashfs-root/usr/bin/LibreRamanCLI`.
