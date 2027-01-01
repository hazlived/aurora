#ifndef MyAppVersion
  #define MyAppVersion "1.0.0"
#endif
#ifndef SourceDir
  #define SourceDir "..\..\release\AuroraPlayer-1.0.0-win64-portable"
#endif
#ifndef OutputDir
  #define OutputDir "..\..\release"
#endif

[Setup]
AppId={{8D6B4F78-69D7-4D87-8A10-1B6E2A5C4D01}
AppName=Aurora Player
AppVersion={#MyAppVersion}
AppPublisher=Aurora Player Contributors
DefaultDirName={autopf}\Aurora Player
DefaultGroupName=Aurora Player
AllowNoIcons=yes
OutputDir={#OutputDir}
OutputBaseFilename=AuroraPlayer-{#MyAppVersion}-win64-setup
SetupIconFile=..\..\assets\icons\aurora.ico
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
ChangesAssociations=yes
UninstallDisplayIcon={app}\AuroraPlayer.exe

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked
Name: "associate"; Description: "Register file associations for supported media formats"; GroupDescription: "Windows Integration"

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\Aurora Player"; Filename: "{app}\AuroraPlayer.exe"
Name: "{autodesktop}\Aurora Player"; Filename: "{app}\AuroraPlayer.exe"; Tasks: desktopicon

[Registry]
Root: HKA; Subkey: "Software\Classes\AuroraPlayer.Media"; ValueType: string; ValueData: "Aurora Player Media File"; Flags: uninsdeletekey; Tasks: associate
Root: HKA; Subkey: "Software\Classes\AuroraPlayer.Media\DefaultIcon"; ValueType: string; ValueData: """{app}\AuroraPlayer.exe"",0"; Tasks: associate
Root: HKA; Subkey: "Software\Classes\AuroraPlayer.Media\shell\open\command"; ValueType: string; ValueData: """{app}\AuroraPlayer.exe"" ""%1"""; Tasks: associate
Root: HKA; Subkey: "Software\Classes\.mp4\OpenWithProgids"; ValueType: string; ValueName: "AuroraPlayer.Media"; ValueData: ""; Flags: uninsdeletevalue; Tasks: associate
Root: HKA; Subkey: "Software\Classes\.mkv\OpenWithProgids"; ValueType: string; ValueName: "AuroraPlayer.Media"; ValueData: ""; Flags: uninsdeletevalue; Tasks: associate
Root: HKA; Subkey: "Software\Classes\.webm\OpenWithProgids"; ValueType: string; ValueName: "AuroraPlayer.Media"; ValueData: ""; Flags: uninsdeletevalue; Tasks: associate
Root: HKA; Subkey: "Software\Classes\.avi\OpenWithProgids"; ValueType: string; ValueName: "AuroraPlayer.Media"; ValueData: ""; Flags: uninsdeletevalue; Tasks: associate
Root: HKA; Subkey: "Software\Classes\.flac\OpenWithProgids"; ValueType: string; ValueName: "AuroraPlayer.Media"; ValueData: ""; Flags: uninsdeletevalue; Tasks: associate
Root: HKA; Subkey: "Software\Classes\.mp3\OpenWithProgids"; ValueType: string; ValueName: "AuroraPlayer.Media"; ValueData: ""; Flags: uninsdeletevalue; Tasks: associate

[Run]
Filename: "{app}\AuroraPlayer.exe"; Description: "{cm:LaunchProgram,Aurora Player}"; Flags: nowait postinstall skipifsilent
