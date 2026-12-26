; LibreRaman Windows installer (Inno Setup 6). Built by CI:
;   C++:    iscc /DAppVersion=x.y.z installer\windows\libreraman.iss
;           expects dist-cpp\LibreRaman (LibreRaman.exe and LibreRamanCLI.exe with their DLLs, one folder),
;           dist-cpp\libreraman.ico
;   C++ for Windows 7 SP1: iscc /DAppVersion=x.y.z /DWin7 installer\windows\libreraman.iss (community-patched
;           Qt, see the cpp-windows7 job in build.yml) -> LibreRaman-x.y.z-Windows7-x64-Setup.exe
; Expects dist\drivers\wdi-simple.exe and dist\drivers\LIBWDI-LICENSE.txt (artifact of wdi.yml).
; The AppId is that of the first version (Python, until 0.7.11): installing replaces it, its leftovers are deleted.

#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif
  #define AppSource "..\..\dist-cpp\LibreRaman"
  #define IconFile "..\..\dist-cpp\libreraman.ico"
  #ifdef Win7
    #define OutputName "LibreRaman-" + AppVersion + "-Windows7-x64-Setup"
    #define MinWin "6.1.7601"
  #else
    #define OutputName "LibreRaman-" + AppVersion + "-Windows-x64-Setup"
  #endif

[Setup]
AppId={{6C1F3B7E-5A0D-4C47-9E1B-3F2A8D5C9B10}
AppName=LibreRaman
AppVersion={#AppVersion}
AppPublisher=LibreRaman contributors
AppPublisherURL=https://github.com/ohlincha/libreraman
DefaultDirName={autopf}\LibreRaman
DefaultGroupName=LibreRaman
DisableProgramGroupPage=yes
; administrator rights: needed for the USB drivers
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
; Windows 10 1809 or later (Qt 6); the /DWin7 build: Windows 7 SP1
#ifndef MinWin
  #define MinWin "10.0.17763"
#endif
MinVersion={#MinWin}
OutputDir=..\..\dist
OutputBaseFilename={#OutputName}
SetupIconFile={#IconFile}
UninstallDisplayIcon={app}\LibreRaman.exe
LicenseFile=..\..\LICENSE
Compression=lzma2
SolidCompression=yes
WizardStyle=modern

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"
Name: "drivers"; Description: "Install the USB drivers for the instrument (WinUSB)"; GroupDescription: "Instrument:"

[InstallDelete]
; the program under its old name (LibreRamen, until 0.3.9): its icons went on starting the old version
Type: files; Name: "{app}\LibreRamen.exe"
Type: files; Name: "{app}\LibreRamenCLI.exe"
Type: files; Name: "{app}\LibreRamenMCP.exe"
Type: files; Name: "{autodesktop}\LibreRamen.lnk"
Type: files; Name: "{group}\LibreRamen.lnk"
Type: files; Name: "{autoprograms}\LibreRamen\LibreRamen.lnk"
; files of the Python version (until 0.7.11)
Type: filesandordirs; Name: "{app}\_internal"
Type: filesandordirs; Name: "{app}\cli"

[Files]
Source: "{#AppSource}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "..\..\dist\drivers\wdi-simple.exe"; DestDir: "{app}\drivers"; Flags: ignoreversion
Source: "install-drivers.ps1"; DestDir: "{app}\drivers"; Flags: ignoreversion
Source: "..\..\dist\drivers\LIBWDI-LICENSE.txt"; DestDir: "{app}\drivers"; Flags: ignoreversion

[Icons]
Name: "{group}\LibreRaman"; Filename: "{app}\LibreRaman.exe"
Name: "{group}\Repair USB drivers"; Filename: "powershell.exe"; Parameters: "-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File ""{app}\drivers\install-drivers.ps1"""; IconFilename: "{app}\LibreRaman.exe"
Name: "{autodesktop}\LibreRaman"; Filename: "{app}\LibreRaman.exe"; Tasks: desktopicon

[Run]
Filename: "powershell.exe"; Parameters: "-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File ""{app}\drivers\install-drivers.ps1"""; StatusMsg: "Installing the USB drivers for the instrument..."; Flags: runhidden waituntilterminated; Tasks: drivers; Check: not WizardSilent
Filename: "powershell.exe"; Parameters: "-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File ""{app}\drivers\install-drivers.ps1"" -Quiet"; StatusMsg: "Installing the USB drivers for the instrument..."; Flags: runhidden waituntilterminated; Tasks: drivers; Check: WizardSilent
Filename: "{app}\LibreRaman.exe"; Description: "{cm:LaunchProgram,LibreRaman}"; Flags: nowait postinstall skipifsilent
