#define AppName "Nax Game Restoration - Birthright"
#define AppShortName "Birthright"
#define AppVersion "1.4.2"
#define AppExe "Birthright.exe"
#ifndef BuildDir
  #define BuildDir "..\build\birthright"
#endif

[Setup]
AppId={{8F9C4D1E-5B6A-47D2-9A3E-1C7B8E2D4F6A}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher=Naxterra
VersionInfoVersion={#AppVersion}.0
PrivilegesRequired=lowest
DefaultDirName={autopf}\Nax Game Restoration\Birthright
UsePreviousAppDir=yes
DisableProgramGroupPage=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
UninstallDisplayIcon={app}\{#AppExe}
UninstallDisplayName={#AppName}
WizardStyle=modern dynamic
Compression=lzma2
SolidCompression=yes
OutputDir=..\artifacts\installer
OutputBaseFilename=Nax-Birthright-{#AppVersion}-setup

[Languages]
Name: "german"; MessagesFile: "compiler:Languages\German.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "{#BuildDir}\Birthright.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#BuildDir}\BirthrightEngine.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#BuildDir}\NXGDI.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\README.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\LICENSE"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\THIRD-PARTY-NOTICES.txt"; DestDir: "{app}"; Flags: ignoreversion

[INI]
Filename: "{app}\Birthright.ini"; Section: "Game"; Key: "Data"; String: "{app}\game"

[Icons]
Name: "{autoprograms}\{#AppShortName}"; Filename: "{app}\{#AppExe}"; WorkingDir: "{app}"
Name: "{autodesktop}\{#AppShortName}"; Filename: "{app}\{#AppExe}"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
Filename: "{app}\{#AppExe}"; Description: "{cm:LaunchProgram,{#AppShortName}}"; Flags: nowait postinstall skipifsilent
