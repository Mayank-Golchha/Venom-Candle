#define AppName "VenomCandle"
#ifndef AppVersion
  #define AppVersion "0.1.1"
#endif
#define PayloadDir "..\v" + AppVersion + "\payload"
#define OutputDir "..\v" + AppVersion

[Setup]
AppId={{A05E42E7-2540-4D0A-8E36-594B4FEAC190}
AppName={#AppName}
AppVersion={#AppVersion}
AppPublisher=VenomCandle
DefaultDirName={autopf64}\VenomCandle
DefaultGroupName=VenomCandle
DisableProgramGroupPage=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=lowest
OutputDir={#OutputDir}
OutputBaseFilename=VenomCandle-Setup
SetupIconFile={#PayloadDir}\assets\appImages\venom-candle.ico
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
UninstallDisplayIcon={app}\VenomTerminal.exe
CloseApplications=yes
RestartApplications=no

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut"; GroupDescription: "Additional shortcuts:"; Flags: unchecked

[Files]
Source: "{#PayloadDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\VenomCandle"; Filename: "{app}\VenomTerminal.exe"; WorkingDir: "{app}"
Name: "{autodesktop}\VenomCandle"; Filename: "{app}\VenomTerminal.exe"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
Filename: "{app}\VenomTerminal.exe"; Description: "Launch VenomCandle"; Flags: postinstall nowait skipifsilent

