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
Source: "agreement.txt"; Flags: dontcopy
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

; The same agreement as in our own setup (setup/SetupWindow.cpp): nothing is installed before both boxes are ticked.
[Code]
var
  AgreementPage: TOutputMsgMemoWizardPage;
  AgreeBox, AdultBox: TNewCheckBox;

function InitializeSetup: Boolean;
begin
  { An install without windows would skip the agreement. }
  Result := not WizardSilent;
  if not Result then
    Log('Silent installs are not possible: the user agreement has to be accepted.');
end;

function Agreed: Boolean;
begin
  Result := AgreeBox.Checked and AdultBox.Checked;
end;

procedure BoxClick(Sender: TObject);
begin
  if WizardForm.CurPageID = AgreementPage.ID then
    WizardForm.NextButton.Enabled := Agreed;
end;

function AddBox(const Text: String; Top: Integer): TNewCheckBox;
begin
  Result := TNewCheckBox.Create(AgreementPage);
  Result.Parent := AgreementPage.Surface;
  Result.SetBounds(0, Top, AgreementPage.SurfaceWidth, ScaleY(20));
  Result.Anchors := [akLeft, akRight, akBottom];
  Result.Caption := Text;
  Result.OnClick := @BoxClick;
end;

procedure InitializeWizard;
var
  Text: AnsiString;
begin
  ExtractTemporaryFile('agreement.txt');
  if not LoadStringFromFile(ExpandConstant('{tmp}\agreement.txt'), Text) then
    RaiseException('The user agreement could not be read.');
  AgreementPage := CreateOutputMsgMemoPage(wpWelcome, 'User agreement', 'Please read this before you install PhotoEditorPlus.',
    'Setup installs nothing until you have agreed.', Text);
  AgreementPage.RichEditViewer.Height := AgreementPage.SurfaceHeight - AgreementPage.RichEditViewer.Top - ScaleY(56);
  AgreeBox := AddBox('I have read this agreement and I agree to it.', AgreementPage.SurfaceHeight - ScaleY(48));
  AdultBox := AddBox('I am at least 18 years old.', AgreementPage.SurfaceHeight - ScaleY(24));
end;

procedure CurPageChanged(CurPageID: Integer);
begin
  if CurPageID = AgreementPage.ID then
    WizardForm.NextButton.Enabled := Agreed;
end;

function NextButtonClick(CurPageID: Integer): Boolean;
begin
  Result := (CurPageID <> AgreementPage.ID) or Agreed;
end;
