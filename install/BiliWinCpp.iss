; BiliWinCpp 安装包脚本（Inno Setup 6）
; 编译：ISCC.exe BiliWinCpp.iss

#define MyAppName "BiliWinCpp"
#define MyAppVer "1.0.6"
#define MyAppPublisher "BiliWinCpp Studio"
#define MyAppExeName "BiliWinCpp.exe"

[Setup]
AppId={{6A1F3C2E-9B4D-4E7A-9C1F-2D5E8A0B7C34}
AppName={#MyAppName}
AppVersion={#MyAppVer}
AppVerName={#MyAppName} {#MyAppVer}
AppPublisher={#MyAppPublisher}
AppComments=B 站视频 / 音频下载器
AppSupportURL=https://www.bilibili.com/
DefaultDirName={autopf}\{#MyAppName}
DefaultGroupName={#MyAppName}
DisableProgramGroupPage=yes
DisableWelcomePage=no
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=commandline
OutputDir=dist
OutputBaseFilename={#MyAppName}_Setup_{#MyAppVer}
SetupIconFile=assets\app.ico
UninstallDisplayIcon={app}\{#MyAppExeName}
UninstallDisplayName={#MyAppName} {#MyAppVer}
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
CloseApplications=yes
RestartApplications=no
ShowLanguageDialog=no
AllowNoIcons=yes
VersionInfoVersion={#MyAppVer}.0
VersionInfoCompany={#MyAppPublisher}
VersionInfoDescription={#MyAppName} 安装程序
VersionInfoProductName={#MyAppName}
VersionInfoProductVersion={#MyAppVer}

[Languages]
Name: "chinese"; MessagesFile: "ChineseSimplified.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: checkedonce

[Files]
Source: "..\BiliWinCpp.exe"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{group}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"
Name: "{group}\{cm:UninstallProgram,{#MyAppName}}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,{#MyAppName}}"; Flags: nowait postinstall skipifsilent

[UninstallDelete]
Type: filesandordirs; Name: "{app}\downloads"

[Code]
{ WebView2 运行时 GUID，缺它程序无法渲染界面 }
const
  WebView2Guid = '{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}';

function WebView2Installed(): Boolean;
var
  ver: String;
begin
  Result := False;
  if RegQueryStringValue(HKLM, 'SOFTWARE\WOW6432Node\Microsoft\EdgeUpdate\Clients\' + WebView2Guid, 'pv', ver) then
    if ver <> '' then
      Result := True;
  if not Result then
    if RegQueryStringValue(HKCU, 'SOFTWARE\Microsoft\EdgeUpdate\Clients\' + WebView2Guid, 'pv', ver) then
      if ver <> '' then
        Result := True;
end;

function InitializeSetup(): Boolean;
begin
  Result := True;
  if not WebView2Installed() then
  begin
    if SuppressibleMsgBox('未检测到 Microsoft Edge WebView2 运行时。' + #13#10 + #13#10 +
              '本程序的界面由 WebView2 渲染，缺少它时无法启动。' + #13#10 +
              'Windows 11 通常自带，Windows 10 一般随 Edge 一同安装。' + #13#10 + #13#10 +
              '仍要继续安装吗？', mbConfirmation, MB_YESNO, IDYES) = IDNO then
      Result := False;
  end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  cfgDir: String;
begin
  if CurUninstallStep = usPostUninstall then
  begin
    cfgDir := ExpandConstant('{localappdata}\BiliWinCpp');
    if DirExists(cfgDir) then
    begin
      if SuppressibleMsgBox('是否同时删除本程序的配置与登录状态？' + #13#10 + #13#10 +
                cfgDir + #13#10 + #13#10 +
                '已下载的视频 / 音频不会被删除。', mbConfirmation, MB_YESNO, IDNO) = IDYES then
        DelTree(cfgDir, True, True, True);
    end;
  end;
end;
