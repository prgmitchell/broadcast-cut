[Setup]
AppId={{6EAEE426-FAC9-4AC2-B02E-9BCC40F78712}
AppName=Broadcast Cut
AppVersion={#PackageVersion}
AppPublisher=prgmitchell
DefaultDirName={commonappdata}\obs-studio\plugins\broadcast-cut
DisableDirPage=yes
UsePreviousAppDir=no
DisableProgramGroupPage=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
OutputDir={#OutputDir}
OutputBaseFilename={#OutputName}
Compression=lzma2
SolidCompression=yes
LicenseFile={#SourceDir}\LICENSE
VersionInfoVersion={#PackageVersion}.0
CloseApplicationsFilter=broadcast-cut.dll
RestartApplications=no
#ifdef SignedBuild
SignTool=artifact
SignedUninstaller=yes
#endif

[Files]
Source: "{#SourceDir}\broadcast-cut.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\data\*"; DestDir: "{app}\data"; Flags: ignoreversion recursesubdirs
Source: "{#SourceDir}\LICENSE"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\README.md"; DestDir: "{app}"; Flags: ignoreversion

[InstallDelete]
Type: files; Name: "{app}\broadcast-cut.pdb"
Type: files; Name: "{app}\bin\64bit\broadcast-cut.dll"
Type: files; Name: "{app}\bin\64bit\broadcast-cut.pdb"
Type: dirifempty; Name: "{app}\bin\64bit"
Type: dirifempty; Name: "{app}\bin"
