; LuminousPlayer.iss — Windows 安装程序（Inno Setup 6.7+）
; 由 scripts/windows/package.ps1 在生成 dist/windows/staging 后调用。

#define MyAppName "Luminous Player"
; 版本号由 scripts/windows/package.ps1 通过 /DMyAppVersion=<version> 传入；直接编译本文件时回退到默认值
#ifndef MyAppVersion
  #define MyAppVersion "0.2.3"
#endif
#define MyAppPublisher "Luminous Player"
#define MyAppExeName "Luminous Player.exe"
#ifndef MyStagingDir
  #define MyStagingDir "..\..\dist\windows\staging"
#endif
#ifndef MyOutputDir
  #define MyOutputDir "..\..\dist\windows"
#endif

[Setup]
AppId={{A4C8F3B1-8D2E-4E19-9B4A-6F7D3C2E1A90}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppPublisher={#MyAppPublisher}
DefaultDirName={localappdata}\Programs\Luminous Player
DefaultGroupName=Luminous Player
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
OutputDir={#MyOutputDir}
OutputBaseFilename=LuminousPlayer-Setup-x64
SetupIconFile=..\..\dist\windows\lp_setup.ico
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
UninstallDisplayIcon={app}\{#MyAppExeName}
CloseApplications=yes
RestartApplications=no
VersionInfoVersion={#MyAppVersion}.0
VersionInfoProductName={#MyAppName}
VersionInfoDescription=Luminous Player Installer

[Tasks]
Name: "desktopicon"; Description: "创建桌面快捷方式"; GroupDescription: "快捷方式:"

[Files]
Source: "{#MyStagingDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\Luminous Player"; Filename: "{app}\{#MyAppExeName}"
Name: "{autodesktop}\Luminous Player"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "启动 Luminous Player"; Flags: nowait postinstall skipifsilent

[UninstallDelete]
Type: filesandordirs; Name: "{app}\fonts"
Type: filesandordirs; Name: "{app}\licenses"
Type: filesandordirs; Name: "{app}\swgl"