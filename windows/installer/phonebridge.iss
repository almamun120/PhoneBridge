; Build: ISCC /DVersion=1.0.0 windows\installer\phonebridge.iss   (expects the collected files in ..\..\dist)
#ifndef Version
  #define Version "1.0.0"
#endif
[Setup]
AppName=PhoneBridge
AppVersion={#Version}
DefaultDirName={autopf}\PhoneBridge
DefaultGroupName=PhoneBridge
PrivilegesRequired=admin
OutputDir=Output
OutputBaseFilename=PhoneBridge-Setup
ArchitecturesInstallIn64BitMode=x64compatible
Compression=lzma2
SolidCompression=yes
UninstallDisplayIcon={app}\phonebridge_gui.exe

[Files]
Source: "..\..\dist\*"; DestDir: "{app}"; Flags: recursesubdirs ignoreversion createallsubdirs

[Icons]
Name: "{autoprograms}\PhoneBridge"; Filename: "{app}\phonebridge_gui.exe"
Name: "{autodesktop}\PhoneBridge"; Filename: "{app}\phonebridge_gui.exe"; Tasks: desktopicon

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut"

[Run]
; Windows 11 virtual camera (registers the Media Foundation source for Frame Server)
Filename: "{sys}\regsvr32.exe"; Parameters: "/s ""{app}\phonebridge_vcam.dll"""; Flags: runhidden
; Windows 10 virtual camera (DirectShow, Softcam)
Filename: "{app}\softcam_installer.exe"; Parameters: "register ""{app}\softcam.dll"""; Flags: runhidden; Check: not IsWin11
Filename: "{app}\phonebridge_gui.exe"; Description: "Start PhoneBridge"; Flags: nowait postinstall skipifsilent

[UninstallRun]
Filename: "{sys}\regsvr32.exe"; Parameters: "/u /s ""{app}\phonebridge_vcam.dll"""; Flags: runhidden; RunOnceId: "vcam"
Filename: "{app}\softcam_installer.exe"; Parameters: "unregister ""{app}\softcam.dll"""; Flags: runhidden; RunOnceId: "softcam"; Check: not IsWin11

[Code]
function IsWin11: Boolean;
var V: TWindowsVersion;
begin
  GetWindowsVersionEx(V);
  Result := V.Build >= 22000;
end;
