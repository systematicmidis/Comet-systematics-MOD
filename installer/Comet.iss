; Comet Systematics MOD - Inno Setup 6 installer script.
;
; Same features as the original Comet setup, but as its own product:
;   - own AppId and its own folder ({autopf}\Comet Systematics MOD), so it can
;     be installed next to the original Comet and upgrades only itself
;   - Start Menu and desktop shortcuts named "Comet Systematics MOD"
;   - optional "Open with" entries for .mid and .midi files, under its own
;     ProgID (CometSystematicsMOD.MIDIFile) so the original Comet's entries
;     stay untouched
;   - uninstaller in Apps & features
;   - Welcome page after the install-mode choice, as in the original setup
;   - "Launch Comet Systematics MOD" check box on the finished page
;   - Discord and donation links on the finished page
;   - the colors folder is shipped in installer\stage (see build_installer.bat)
;     so the app starts from Program Files without admin rights
;
; Build it with tools\build_installer.bat, which fills installer\stage from a
; Release build and then runs ISCC.exe on this file.

#define AppName "Comet Systematics MOD"
; Keep in sync with COMET_VERSION in Comet.h. The release workflow passes the tag
; version with /DAppVersion=<version>, which overrides this value.
#ifndef AppVersion
  #define AppVersion "2.0.7"
#endif
#define AppPublisher "systematicmidis"

[Setup]
AppId={{1875AACD-BF95-4E27-BDDB-440FA8CF6BD6}
AppName={#AppName}
AppVersion={#AppVersion}
AppPublisher={#AppPublisher}
DefaultDirName={autopf}\{#AppName}
DefaultGroupName={#AppName}
UninstallDisplayName={#AppName}
OutputDir=..\dist
OutputBaseFilename=Comet-Systematics-MOD-{#AppVersion}_Setup
Compression=lzma
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequiredOverridesAllowed=dialog
; Show the Welcome page after the install-mode choice, like the original Comet setup.
DisableWelcomePage=no
DisableDirPage=auto
DisableProgramGroupPage=auto
ChangesAssociations=yes
ShowLanguageDialog=yes
WizardStyle=modern light
WizardImageFile=wizard-image.bmp
WizardSmallImageFile=wizard-small.png

[Languages]
Name: "default"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "midiassoc"; Description: "Show {#AppName} in the ""Open with"" menu for .mid / .midi files"; Flags: checkedonce

[Files]
Source: "stage\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\{#AppName}"; Filename: "{app}\Comet.exe"
Name: "{autodesktop}\{#AppName}"; Filename: "{app}\Comet.exe"

[Run]
Filename: "{app}\Comet.exe"; Description: "Launch {#AppName}"; Flags: postinstall skipifsilent runasoriginaluser nowait

[Registry]
Root: HKA; Subkey: "Software\Classes\CometSystematicsMOD.MIDIFile"; ValueType: string; ValueData: "{#AppName}"; Tasks: midiassoc; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\CometSystematicsMOD.MIDIFile\DefaultIcon"; ValueType: string; ValueData: "{app}\Comet.exe,0"; Tasks: midiassoc
Root: HKA; Subkey: "Software\Classes\CometSystematicsMOD.MIDIFile\shell\open\command"; ValueType: string; ValueData: """{app}\Comet.exe"" ""%1"""; Tasks: midiassoc
Root: HKA; Subkey: "Software\Classes\.mid\OpenWithProgids"; ValueName: "CometSystematicsMOD.MIDIFile"; ValueType: string; Tasks: midiassoc; Flags: uninsdeletevalue
Root: HKA; Subkey: "Software\Classes\.midi\OpenWithProgids"; ValueName: "CometSystematicsMOD.MIDIFile"; ValueType: string; Tasks: midiassoc; Flags: uninsdeletevalue

[Code]
var
  StayConnectedPanel: TPanel;

procedure OpenURL(const URL: String);
var
  ErrorCode: Integer;
begin
  ShellExec('open', URL, '', '', SW_SHOWNORMAL, ewNoWait, ErrorCode);
end;

procedure DiscordClick(Sender: TObject);
begin
  OpenURL('https://discord.gg/3QGMZuNpTf');
end;

procedure DonateClick(Sender: TObject);
begin
  OpenURL('https://ko-fi.com/ponluxime');
end;

procedure CreateStayConnectedPanel;
var
  Heading: TNewStaticText;
  DiscordButton, DonateButton: TNewButton;
begin
  if StayConnectedPanel <> nil then
    Exit;

  { Sit below the "Launch Comet Systematics MOD" check box, which is the
    first line of RunList. }
  StayConnectedPanel := TPanel.Create(WizardForm);
  StayConnectedPanel.Parent := WizardForm.FinishedPage;
  StayConnectedPanel.Left := WizardForm.FinishedLabel.Left;
  StayConnectedPanel.Top := WizardForm.RunList.Top + ScaleY(22) + ScaleY(12);
  StayConnectedPanel.Width := WizardForm.FinishedLabel.Width;
  StayConnectedPanel.Height := ScaleY(66);
  StayConnectedPanel.BevelOuter := bvNone;
  StayConnectedPanel.ParentBackground := False;
  StayConnectedPanel.Color := WizardForm.Color;

  Heading := TNewStaticText.Create(WizardForm);
  Heading.Parent := StayConnectedPanel;
  Heading.Left := 0;
  Heading.Top := 0;
  Heading.Caption := 'Stay connected';
  Heading.Font.Size := 10;
  Heading.Font.Style := [fsBold];

  DiscordButton := TNewButton.Create(WizardForm);
  DiscordButton.Parent := StayConnectedPanel;
  DiscordButton.Left := 0;
  DiscordButton.Top := ScaleY(24);
  DiscordButton.Width := ScaleX(124);
  DiscordButton.Height := ScaleY(26);
  DiscordButton.Caption := 'Join our Discord';
  DiscordButton.OnClick := @DiscordClick;

  DonateButton := TNewButton.Create(WizardForm);
  DonateButton.Parent := StayConnectedPanel;
  DonateButton.Left := DiscordButton.Left + DiscordButton.Width + ScaleX(8);
  DonateButton.Top := DiscordButton.Top;
  DonateButton.Width := ScaleX(160);
  DonateButton.Height := ScaleY(26);
  DonateButton.Caption := 'Buy ponluxime a coffee';
  DonateButton.OnClick := @DonateClick;
end;

procedure CurPageChanged(CurPageID: Integer);
begin
  if CurPageID = wpFinished then
    CreateStayConnectedPanel;
end;
