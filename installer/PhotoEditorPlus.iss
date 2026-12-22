; The classic (Inno Setup) installer, kept as a fallback beside the new setup (SetupBootstrap.iss).
; Built automatically by .github/workflows/build-windows.yml

#ifndef AppVersion
  #define AppVersion "0.1.0"
#endif
#ifndef SourceDir
  #define SourceDir "..\dist\PhotoEditorPlus"
#endif

[Setup]
AppId={{6C1E7B52-3F7A-4C35-9B7E-2E5B3C9A1F40}
AppName=PhotoEditorPlus
AppVersion={#AppVersion}
AppPublisher=PhotoEditorPlus
DefaultDirName={autopf}\PhotoEditorPlus
DefaultGroupName=PhotoEditorPlus
DisableProgramGroupPage=yes
; Installs for the current user only, so no administrator prompt is needed.
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
OutputDir=..\dist
OutputBaseFilename=PhotoEditorPlus-Setup-Classic-{#AppVersion}
SetupIconFile=..\resources\app.ico
UninstallDisplayIcon={app}\PhotoEditorPlus.exe
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
CloseApplications=yes

[Tasks]
Name: "desktopicon"; Description: "Create a &desktop shortcut"; GroupDescription: "Additional shortcuts:"

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Excludes: "ai\*,PhotoEditorPlus.AIWorker.exe"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\PhotoEditorPlus"; Filename: "{app}\PhotoEditorPlus.exe"
Name: "{autodesktop}\PhotoEditorPlus"; Filename: "{app}\PhotoEditorPlus.exe"; Tasks: desktopicon

[Registry]
; Adds PhotoEditorPlus to the "Open with" list for common image types.
Root: HKA; Subkey: "Software\Classes\Applications\PhotoEditorPlus.exe\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\PhotoEditorPlus.exe"" ""%1"""; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\Applications\PhotoEditorPlus.exe\SupportedTypes"; ValueType: string; ValueName: ".png"; ValueData: ""
Root: HKA; Subkey: "Software\Classes\Applications\PhotoEditorPlus.exe\SupportedTypes"; ValueType: string; ValueName: ".jpg"; ValueData: ""
Root: HKA; Subkey: "Software\Classes\Applications\PhotoEditorPlus.exe\SupportedTypes"; ValueType: string; ValueName: ".jpeg"; ValueData: ""
Root: HKA; Subkey: "Software\Classes\Applications\PhotoEditorPlus.exe\SupportedTypes"; ValueType: string; ValueName: ".bmp"; ValueData: ""
Root: HKA; Subkey: "Software\Classes\Applications\PhotoEditorPlus.exe\SupportedTypes"; ValueType: string; ValueName: ".tif"; ValueData: ""
Root: HKA; Subkey: "Software\Classes\Applications\PhotoEditorPlus.exe\SupportedTypes"; ValueType: string; ValueName: ".webp"; ValueData: ""
Root: HKA; Subkey: "Software\Classes\.png\OpenWithList\PhotoEditorPlus.exe"; ValueType: string; ValueName: ""; ValueData: ""; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\.jpg\OpenWithList\PhotoEditorPlus.exe"; ValueType: string; ValueName: ""; ValueData: ""; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\.jpeg\OpenWithList\PhotoEditorPlus.exe"; ValueType: string; ValueName: ""; ValueData: ""; Flags: uninsdeletekey

[Run]
Filename: "{app}\PhotoEditorPlus.exe"; Description: "Launch PhotoEditorPlus"; Flags: nowait postinstall skipifsilent
