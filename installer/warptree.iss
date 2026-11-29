; WarpTree installer (Inno Setup 6). Per-user: no admin rights needed to install or update.
#ifndef AppVersion
#define AppVersion "0.2.0"
#endif

[Setup]
AppId={{6F3C1B2E-5A7D-4C38-9E61-2B7F0A4D9C15}
AppName=WarpTree
AppVersion={#AppVersion}
AppVerName=WarpTree {#AppVersion}
VersionInfoVersion={#AppVersion}.0
AppPublisher=So2K
AppPublisherURL=https://github.com/So2K/WarpTree
AppSupportURL=https://github.com/So2K/WarpTree/issues
AppUpdatesURL=https://github.com/So2K/WarpTree/releases
DefaultDirName={localappdata}\Programs\WarpTree
DefaultGroupName=WarpTree
DisableProgramGroupPage=yes
DisableDirPage=auto
UninstallDisplayIcon={app}\WarpTree.exe
UninstallDisplayName=WarpTree
SetupIconFile=..\res\warptree.ico
OutputDir=..\build\release
OutputBaseFilename=WarpTree-{#AppVersion}-Setup-x64
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
CloseApplications=yes
RestartApplications=no
ChangesAssociations=no

[Languages]
Name: "russian"; MessagesFile: "compiler:Languages\Russian.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

[CustomMessages]
russian.ContextMenu=Пункт «WarpTree» в меню проводника (папки и диски)
english.ContextMenu=“WarpTree” entry in the Explorer menu (folders and drives)
russian.RunNow=Запустить WarpTree
english.RunNow=Run WarpTree

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"
Name: "contextmenu"; Description: "{cm:ContextMenu}"; GroupDescription: "{cm:AdditionalIcons}"

[Files]
Source: "..\build\WarpTree.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\README.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\LICENSE"; DestDir: "{app}"; DestName: "LICENSE.txt"; Flags: ignoreversion

[Icons]
; --elevate asks for administrator rights once at start, so drives are read straight from the MFT
Name: "{autoprograms}\WarpTree"; Filename: "{app}\WarpTree.exe"; Parameters: "--elevate"; WorkingDir: "{app}"
Name: "{autodesktop}\WarpTree"; Filename: "{app}\WarpTree.exe"; Parameters: "--elevate"; WorkingDir: "{app}"; Tasks: desktopicon

[Registry]
Root: HKCU; Subkey: "Software\Classes\Directory\shell\WarpTree"; ValueType: string; ValueName: ""; ValueData: "WarpTree"; Flags: uninsdeletekey; Tasks: contextmenu
Root: HKCU; Subkey: "Software\Classes\Directory\shell\WarpTree"; ValueType: string; ValueName: "Icon"; ValueData: """{app}\WarpTree.exe"",0"; Tasks: contextmenu
Root: HKCU; Subkey: "Software\Classes\Directory\shell\WarpTree"; ValueType: string; ValueName: "HasLUAShield"; ValueData: ""; Tasks: contextmenu
Root: HKCU; Subkey: "Software\Classes\Directory\shell\WarpTree\command"; ValueType: string; ValueName: ""; ValueData: """{app}\WarpTree.exe"" --elevate --scan ""%1"""; Tasks: contextmenu
Root: HKCU; Subkey: "Software\Classes\Drive\shell\WarpTree"; ValueType: string; ValueName: ""; ValueData: "WarpTree"; Flags: uninsdeletekey; Tasks: contextmenu
Root: HKCU; Subkey: "Software\Classes\Drive\shell\WarpTree"; ValueType: string; ValueName: "Icon"; ValueData: """{app}\WarpTree.exe"",0"; Tasks: contextmenu
Root: HKCU; Subkey: "Software\Classes\Drive\shell\WarpTree"; ValueType: string; ValueName: "HasLUAShield"; ValueData: ""; Tasks: contextmenu
Root: HKCU; Subkey: "Software\Classes\Drive\shell\WarpTree\command"; ValueType: string; ValueName: ""; ValueData: """{app}\WarpTree.exe"" --elevate --scan %1"; Tasks: contextmenu
Root: HKCU; Subkey: "Software\Classes\Directory\Background\shell\WarpTree"; ValueType: string; ValueName: ""; ValueData: "WarpTree"; Flags: uninsdeletekey; Tasks: contextmenu
Root: HKCU; Subkey: "Software\Classes\Directory\Background\shell\WarpTree"; ValueType: string; ValueName: "Icon"; ValueData: """{app}\WarpTree.exe"",0"; Tasks: contextmenu
Root: HKCU; Subkey: "Software\Classes\Directory\Background\shell\WarpTree"; ValueType: string; ValueName: "HasLUAShield"; ValueData: ""; Tasks: contextmenu
Root: HKCU; Subkey: "Software\Classes\Directory\Background\shell\WarpTree\command"; ValueType: string; ValueName: ""; ValueData: """{app}\WarpTree.exe"" --elevate --scan ""%V"""; Tasks: contextmenu

[Run]
Filename: "{app}\WarpTree.exe"; Parameters: "--elevate"; WorkingDir: "{app}"; Description: "{cm:RunNow}"; Flags: nowait postinstall skipifsilent shellexec
; silent install = an update started from inside WarpTree: bring it back up
Filename: "{app}\WarpTree.exe"; WorkingDir: "{app}"; Flags: nowait; Check: WizardSilent

[UninstallDelete]
Type: files; Name: "{app}\crash.txt"
