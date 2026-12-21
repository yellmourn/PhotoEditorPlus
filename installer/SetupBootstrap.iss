; The PhotoEditorPlus installer as one file: unpacks the program and its setup window
; (PEPSetup.exe, our own full-window installer) to a temporary folder and runs it.
; Built automatically by .github/workflows/build-windows.yml

#ifndef AppVersion
  #define AppVersion "0.1.0"
#endif
#ifndef SourceDir
  #define SourceDir "..\dist\PhotoEditorPlus"
#endif

[Setup]
AppId={{9A4E2C61-7B3D-4F18-A5C2-6D0E8B1F3A72}
AppName=PhotoEditorPlus
AppVersion={#AppVersion}
AppPublisher=PhotoEditorPlus
CreateAppDir=no
Uninstallable=no
PrivilegesRequired=lowest
DisableWelcomePage=yes
DisableReadyPage=yes
DisableFinishedPage=yes
DisableProgramGroupPage=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
OutputDir=..\dist
OutputBaseFilename=PhotoEditorPlus-Setup-{#AppVersion}
SetupIconFile=..\resources\app.ico
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
WizardSizePercent=80

[Messages]
SetupWindowTitle=PhotoEditorPlus Setup
WizardInstalling=Getting ready
InstallingLabel=Unpacking PhotoEditorPlus Setup, one moment...

[Files]
Source: "{#SourceDir}\*"; DestDir: "{tmp}\pep"; Flags: ignoreversion recursesubdirs createallsubdirs

[Code]
procedure CurStepChanged(CurStep: TSetupStep);
var
  rc: Integer;
begin
  if CurStep = ssPostInstall then
  begin
    WizardForm.Hide;
    if not Exec(ExpandConstant('{tmp}\pep\PEPSetup.exe'), '', ExpandConstant('{tmp}\pep'), SW_SHOW,
                ewWaitUntilTerminated, rc) then
      MsgBox('The setup window could not be started (' + SysErrorMessage(rc) + ').', mbError, MB_OK);
  end;
end;
