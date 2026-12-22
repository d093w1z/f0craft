; The Windows installer (Inno Setup 6), made by .github/workflows/desktop.yml:
;   iscc /DVersion=1.2.3 /DStage=stage /DOut=. desktop\windows\f0craft.iss
; Stage holds F0Craft.exe and the DLLs beside it.
#ifndef Version
  #define Version "0.0.0"
#endif

[Setup]
AppId={{6E0F3C2A-8B4D-4F1E-9A7C-2D5B8E1F0C3A}
AppName=F0Craft
AppVersion={#Version}
AppPublisher=F0Craft
DefaultDirName={autopf}\F0Craft
DefaultGroupName=F0Craft
DisableProgramGroupPage=yes
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir={#Out}
OutputBaseFilename=F0Craft-setup
UninstallDisplayIcon={app}\F0Craft.exe
WizardStyle=modern
Compression=lzma2
SolidCompression=yes

[Tasks]
Name: desktopicon; Description: "A shortcut on the desktop"; Flags: unchecked

[Files]
Source: "{#Stage}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs

[Icons]
Name: "{autoprograms}\F0Craft"; Filename: "{app}\F0Craft.exe"
Name: "{autodesktop}\F0Craft"; Filename: "{app}\F0Craft.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\F0Craft.exe"; Description: "Start F0Craft"; Flags: nowait postinstall skipifsilent
