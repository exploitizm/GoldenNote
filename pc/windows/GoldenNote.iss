; GoldenNote - Per-user Windows installer.
; Copyright (C) 2026 GoldenNote contributors
; SPDX-License-Identifier: GPL-3.0-or-later

[Setup]
AppId={{65133A0A-6594-4F5B-9F57-1214D31D0061}
AppName=GoldenNote
AppVersion={#GameVersion}
AppPublisher=GoldenNote contributors
VersionInfoVersion={#GameVersion}.0
DefaultDirName={localappdata}\Programs\GoldenNote
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
DisableProgramGroupPage=yes
SetupIconFile=GoldenNote.ico
UninstallDisplayIcon={app}\GoldenNote.exe
WizardStyle=modern
WizardSmallImageFile=GoldenNote\assets\branding\icon.png
OutputDir=.
OutputBaseFilename=GoldenNote-{#GameVersion}-Setup-x64
Compression=lzma2/normal
SolidCompression=yes

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; Flags: unchecked

[Files]
Source: "GoldenNote\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs

[Icons]
Name: "{userprograms}\GoldenNote"; Filename: "{app}\GoldenNote.exe"; WorkingDir: "{app}"
Name: "{userdesktop}\GoldenNote"; Filename: "{app}\GoldenNote.exe"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
Filename: "{app}\GoldenNote.exe"; Description: "{cm:LaunchProgram,GoldenNote}"; Flags: nowait postinstall skipifsilent
