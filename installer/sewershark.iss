; Sewer Shark (3DO) - PC native: installer
; Build: ./build.sh, then ISCC installer\sewershark.iss -> installer\Output\Sewer-Shark-PC-Native-Setup.exe
; The player supplies their own copy of the game: the Sewer Shark (Europe) 3DO disc image (.cue/.bin or .iso).
; Setup has the game build its folder from that (SewerShark.exe --import, rt/hle_dev.c disc_import):
; game.img = the disc's own program, made ready to run, and sewershark.bin = the disc itself.
; Silent install: Sewer-Shark-PC-Native-Setup.exe /VERYSILENT /GAMECOPY="C:\path\Sewer Shark (Europe).cue"

#define AppName "Sewer Shark - PC native"
#define AppVersion "1.0"

[Setup]
AppId={{8E3B6F21-4C7A-4D19-A2E5-3F9C1B7D6A48}
AppName={#AppName}
AppVersion={#AppVersion}
AppPublisher=kingzmanh
DefaultDirName={autopf}\Sewer Shark - PC native
DefaultGroupName=Sewer Shark - PC native
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
OutputBaseFilename=Sewer-Shark-PC-Native-Setup
SetupIconFile=..\res\sewershark.ico
UninstallDisplayIcon={app}\SewerShark.exe
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
DisableProgramGroupPage=yes
; the disc image is copied into the game folder
ExtraDiskSpaceRequired=777218400

[Tasks]
Name: desktopicon; Description: "Create a desktop shortcut"; GroupDescription: "Shortcuts:"

[Files]
Source: "..\build\sewershark.exe"; DestDir: "{app}"; DestName: "SewerShark.exe"; Flags: ignoreversion
Source: "..\README.md"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{group}\Sewer Shark"; Filename: "{app}\SewerShark.exe"; IconFilename: "{app}\SewerShark.exe"
Name: "{group}\Read me"; Filename: "{app}\README.md"
Name: "{group}\Uninstall"; Filename: "{uninstallexe}"
Name: "{autodesktop}\Sewer Shark"; Filename: "{app}\SewerShark.exe"; IconFilename: "{app}\SewerShark.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\SewerShark.exe"; Description: "Play Sewer Shark now"; Flags: nowait postinstall skipifsilent

[UninstallDelete]
; files the game folder was built from your disc
Type: files; Name: "{app}\game.img"
Type: files; Name: "{app}\sewershark.bin"
Type: files; Name: "{app}\sewershark.log"

[Code]
var
  CopyPage: TInputFileWizardPage;

function InitializeSetup: Boolean;
begin
  Result := True;
  { a silent install must be told where the game is, or it stops here }
  if WizardSilent and not FileExists(ExpandConstant('{param:GAMECOPY|}')) then begin
    Log('Silent install needs /GAMECOPY= (the Sewer Shark disc image).');
    Result := False;
  end;
end;

procedure InitializeWizard;
begin
  CopyPage := CreateInputFilePage(wpSelectDir,
    'Your copy of the game',
    'The game runs from your own Sewer Shark 3DO disc.',
    'Pick the disc image of Sewer Shark (Europe): the .cue (or its .bin), or an .iso.' + #13#10 +
    'Setup copies it into the game folder (about 780 MB), so the image is never needed again.');
  CopyPage.Add('Disc image:', 'Sewer Shark 3DO disc (*.cue;*.bin;*.iso)|*.cue;*.bin;*.iso|All files|*.*', '.cue');
  CopyPage.Values[0] := ExpandConstant('{param:GAMECOPY|}');
end;

function NextButtonClick(CurPageID: Integer): Boolean;
begin
  Result := True;
  if (CurPageID = CopyPage.ID) and not FileExists(CopyPage.Values[0]) then begin
    MsgBox('Please pick your Sewer Shark 3DO disc image (.cue, .bin or .iso).', mbError, MB_OK);
    Result := False;
  end;
end;

function ImportError(Code: Integer): String;
begin
  case Code of
    2: Result := 'That file could not be read as a 3DO disc image.';
    3: Result := 'That is not the Sewer Shark (Europe) 3DO disc.';
    4: Result := 'The game folder could not be written (is the disk full?).';
  else
    Result := 'The game could not be copied (error ' + IntToStr(Code) + ').';
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  Code: Integer;
  App: String;
begin
  if CurStep = ssPostInstall then begin
    App := ExpandConstant('{app}');
    Log('Game copy: [' + CopyPage.Values[0] + ']');
    WizardForm.StatusLabel.Caption := 'Building the game folder from your disc...';
    if not Exec(App + '\SewerShark.exe', '--import "' + CopyPage.Values[0] + '"',
                App, SW_HIDE, ewWaitUntilTerminated, Code) then
      Code := -1;
    if Code <> 0 then
      SuppressibleMsgBox(ImportError(Code) + #13#10 + '(details in sewershark.log)' + #13#10 +
             'The game will ask for your disc again when it starts.', mbError, MB_OK, IDOK);
  end;
end;
