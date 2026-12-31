; Windows installer, built by the Windows workflow with Inno Setup 6:
;   ISCC.exe /DVersion=1.2.3 /DGameFolder=C:\path\to\package\tanks /Ooutput tools\installer.iss
; It installs for one person, which needs no administrator and lets the game save
; its screenshots beside itself.
[Setup]
; Identifies the game to later versions, which replace it. Never change it.
AppId={{6E0B7C52-3C1D-4B0E-9D55-6B1F4A7C2E90}
AppName=Tanks
AppVersion={#Version}
AppPublisher=Luke Sparey
AppPublisherURL=https://github.com/lsparey/tanks
AppSupportURL=https://github.com/lsparey/tanks/issues
AppUpdatesURL=https://github.com/lsparey/tanks/releases
AppCopyright=(C) 2026 Luke Sparey
VersionInfoVersion={#Version}
DefaultDirName={localappdata}\Programs\Tanks
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
DisableProgramGroupPage=yes
; Written by cmake/Licences.cmake.
LicenseFile={#GameFolder}\licenses\agreement.txt
OutputBaseFilename=tanks-setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
DisableWelcomePage=no
WizardImageFile=installer\side.bmp
WizardSmallImageFile=installer\corner.bmp
SetupIconFile=icon\tanks.ico
UninstallDisplayIcon={app}\tanks.exe

[Messages]
WelcomeLabel1=Welcome to Tanks
WelcomeLabel2=A turn-based duel between two tanks, against the computer or a friend.%n%nThis installs version {#Version} for you alone and needs no administrator. It asks for a graphics card that can trace rays, such as an NVIDIA RTX, AMD RX 6000 or Intel Arc.
FinishedHeadingLabel=Tanks is ready

[Tasks]
Name: desktopicon; Description: "Create a &desktop shortcut"

[InstallDelete]
; Nothing from an older version is left to be picked up.
Type: filesandordirs; Name: "{app}\shaders"
Type: filesandordirs; Name: "{app}\assets"
Type: filesandordirs; Name: "{app}\licenses"
Type: files; Name: "{app}\nvngx_dlss.dll"

[UninstallDelete]
; NVIDIA's files, if the player had the game download them, and what their library writes.
Type: filesandordirs; Name: "{localappdata}\Tanks\nvidia-dlss"
Type: files; Name: "{localappdata}\Tanks\sl.log"

[Files]
Source: "{#GameFolder}\*"; DestDir: "{app}"; Flags: recursesubdirs ignoreversion

[Icons]
Name: "{userprograms}\Tanks"; Filename: "{app}\tanks.exe"
Name: "{userdesktop}\Tanks"; Filename: "{app}\tanks.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\tanks.exe"; Description: "Play Tanks"; Flags: nowait postinstall skipifsilent
