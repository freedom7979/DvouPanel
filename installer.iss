#define AppBinary AddBackslash(SourcePath) + "DvouPanel.exe"
#define AppVersion GetFileVersionString(AppBinary)

[Setup]
AppId={{170E4D7B-CF94-4950-A939-A7E096944F40}
AppName=DvouPanel
AppPublisher=Pavel Svoboda
AppVersion={#AppVersion}
VersionInfoVersion={#GetVersionNumbersString(AppBinary)}
DefaultDirName={localappdata}\Programs\DvouPanel
DisableProgramGroupPage=yes
UninstallDisplayIcon={app}\DvouPanel.exe
SetupIconFile=src\DvouPanel.ico
PrivilegesRequired=lowest
MinVersion=10.0
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
RestartApplications=no
WizardStyle=modern
Compression=lzma2
SolidCompression=yes
OutputDir=build\installer
OutputBaseFilename=DvouPanel-Setup-{#AppVersion}

[Languages]
Name: "en"; MessagesFile: "compiler:Default.isl"
Name: "cs"; MessagesFile: "compiler:Languages\Czech.isl"

[Files]
Source: "DvouPanel.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "README.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "README-en.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "README-cz.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "lang\*.lng"; DestDir: "{app}\lang"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\DvouPanel"; Filename: "{app}\DvouPanel.exe"; WorkingDir: "{app}"

[Run]
Filename: "{app}\DvouPanel.exe"; Description: "{cm:LaunchProgram,DvouPanel}"; Flags: postinstall skipifsilent nowait
