#ifndef Version
  #error Pass /DVersion=1.2.3 and /DSource=folder
#endif

[Setup]
AppId={{6B3C5B0E-3E0B-4B7C-9B0D-6C1E7B1E9A52}
AppName=BloodEtcher
AppVersion={#Version}
AppPublisher=Mouhand-Kaddo
AppPublisherURL=https://github.com/Mouhand-Kaddo/bloodetcher
AppSupportURL=https://github.com/Mouhand-Kaddo/bloodetcher/issues
LicenseFile=..\..\LICENSE
DefaultDirName={autopf}\BloodEtcher
DisableProgramGroupPage=yes
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
ChangesEnvironment=yes
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
UninstallDisplayIcon={app}\bloodetcher.exe
OutputDir=..\..\dist\release
OutputBaseFilename=BloodEtcher-{#Version}-windows-x64-setup
SetupIconFile=..\..\app\icon.ico
VersionInfoVersion={#Version}
VersionInfoCopyright=Copyright (c) 2026 Mouhand-Kaddo. MIT licence.

[Tasks]
Name: path; Description: "Add the bloodetcher command to PATH"

[Files]
Source: "{#Source}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs

[Icons]
Name: "{autoprograms}\BloodEtcher"; Filename: "{app}\bloodetcher.exe"

[Registry]
Root: HKLM; Subkey: "SYSTEM\CurrentControlSet\Control\Session Manager\Environment"; ValueType: expandsz; ValueName: "Path"; ValueData: "{olddata};{app}"; Tasks: path; Check: IsMissingFromPath

[Run]
Filename: "{app}\bloodetcher.exe"; Description: "Open BloodEtcher"; Flags: nowait postinstall skipifsilent runasoriginaluser

[Code]
const
  EnvironmentKey = 'SYSTEM\CurrentControlSet\Control\Session Manager\Environment';

function SystemPath(): String;
begin
  if not RegQueryStringValue(HKEY_LOCAL_MACHINE, EnvironmentKey, 'Path', Result) then
    Result := '';
end;

function IsMissingFromPath(): Boolean;
begin
  Result := Pos(';' + Uppercase(ExpandConstant('{app}')) + ';', ';' + Uppercase(SystemPath()) + ';') = 0;
end;

procedure CurUninstallStepChanged(Step: TUninstallStep);
var
  Path, Folder: String;
  At: Integer;
begin
  if Step <> usUninstall then
    exit;
  Path := SystemPath();
  Folder := ExpandConstant('{app}');
  At := Pos(';' + Uppercase(Folder) + ';', ';' + Uppercase(Path) + ';');
  if At = 0 then
    exit;
  if At > 1 then
    At := At - 1;
  Delete(Path, At, Length(Folder) + 1);
  RegWriteExpandStringValue(HKEY_LOCAL_MACHINE, EnvironmentKey, 'Path', Path);
end;