; ============================================================================
;  AIMS 设备智能运维系统 —— C++ / Qt 重写版 Windows x64 离线安装程序（Inno Setup 6）
;
;  与 Python 版 installer\AIMS.iss 的关系（布局一致、程序不同）：
;  ---------------------------------------------------------------------------
;  * 相同：AppId（同一产品，覆盖升级）、安装目录 {autopf}\AIMS、数据目录
;    {commonappdata}\AIMS（Config / Database / Models / Logs / Uploads /
;    Backup，卸载默认保留）、AppMutex（单实例互斥体名不变）、桌面快捷方式、
;    开机启动任务、降级防护、升级前备份、卸载保留数据的默认行为。
;  * 不同：程序是单进程 C++ 二进制 AIMS.exe（Qt 前端 + 同进程内 Drogon
;    后端，阶段 6），不是 PyInstaller 的 launcher + AIMS-Backend 两个进程；
;    没有内置 PostgreSQL（C++ 默认用 SQLite，见 Database\aims.db；已有
;    PostgreSQL 部署见 cpp/docs/migration.md）；没有 frontend.html（登录
;    在桌面应用内，不走浏览器）；没有 tools\*.ps1 的 Python 运维脚本
;    （Stop-Aims/备份等调用的是已不存在的后端 deploy 命令）。
;  * 安装流程：写 Config\aims.env（全新安装时生成随机 SECRET_KEY 与管理
;    员口令，见 tools\Write-AimsConfig.ps1；升级时绝不重写）→ 跑
;    AIMS.exe --init-only 做 provision（建表/迁移/建管理员，写
;    Logs\install-report.json）→ 读报告做最终裁决（[Run] 的非 0 退出码
;    不会中断安装，所以必须像 Python 版一样自己判断）。
;
;  编译：ISCC.exe /DAppVersion=0.1.0 cpp\installer\AIMS-Qt.iss
;       （cpp\installer\package-windows.ps1 会自动调用，并把构建产物、
;       windeployqt 依赖与 cores/docs 摆好）
;  注意：本脚本未在 Windows 上跑过（Linux 沙箱无 Inno/windeployqt，只做
;  了静态核查，见阶段 6 报告）；首个 Windows 构建与 T 真机验收在阶段 7。
; ============================================================================

#define MyAppName "AIMS 设备智能运维系统"
#define MyAppShortName "AIMS"
#define MyAppPublisher "AIMS"
#ifndef AppVersion
  #define AppVersion "0.1.0"
#endif
#ifndef BuildArch
  #define BuildArch "x64"
#endif
#define LauncherExe "AIMS.exe"

[Setup]
; 与 Python 版同一 AppId：C++ 版是同一产品的换代，不是并行产品；
; 覆盖安装同一目录、同一数据目录，切换靠停一版、起另一版（方案 §6.4）。
AppId={{8C1F2A64-3B7D-4E52-9A11-6E2D5C0B7F31}
AppName={#MyAppName}
AppVersion={#AppVersion}
AppVerName={#MyAppName} {#AppVersion} (C++ Qt)
AppPublisher={#MyAppPublisher}
VersionInfoVersion={#AppVersion}
VersionInfoDescription={#MyAppName} C++ Qt 版离线安装程序
DefaultDirName={autopf}\AIMS
DefaultGroupName={#MyAppShortName}
DisableProgramGroupPage=yes
; 程序运行时持有同名互斥体，安装/升级/卸载据此判断"是否正在使用"
AppMutex=Global\AIMS.Desktop.Launcher.7f3c1a2b
PrivilegesRequired=admin
PrivilegesRequiredOverridesAllowed=dialog
OutputDir=..\..\installer_output
OutputBaseFilename=AIMS-Qt-{#AppVersion}-{#BuildArch}-Setup
Compression=lzma2/max
SolidCompression=yes
LZMAUseSeparateProcess=yes
WizardStyle=modern
SetupIconFile=..\assets\aims.ico
UninstallDisplayIcon={app}\{#LauncherExe}
UninstallDisplayName={#MyAppName} (C++ Qt)
; C++ 版安装约 200-400 MB（含 Qt / ONNX Runtime 依赖），不含内置数据库
ExtraDiskSpaceRequired=524288000
CloseApplications=yes
RestartApplications=no
Uninstallable=yes
CreateUninstallRegKey=yes
UsePreviousAppDir=yes
UsePreviousTasks=yes
UsePreviousSetupType=yes
AllowNoIcons=yes
#ifdef BuildArch
  #if BuildArch == "arm64"
ArchitecturesAllowed=arm64
ArchitecturesInstallIn64BitMode=arm64
  #else
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
  #endif
#endif

[Languages]
Name: "chs"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "创建桌面快捷方式（推荐）"; GroupDescription: "快捷方式:"
Name: "quicklaunchicon"; Description: "创建快速启动栏图标"; GroupDescription: "快捷方式:"; Flags: unchecked
Name: "autostart"; Description: "开机自动启动 AIMS（登录后最小化到托盘）"; GroupDescription: "启动选项:"; Flags: unchecked

[Dirs]
; 数据目录：所有用户可写（多用户共用一台机器时不必各自为政），卸载保留。
Name: "{commonappdata}\AIMS"; Permissions: users-readexec admins-full system-full; Flags: uninsneveruninstall
Name: "{commonappdata}\AIMS\Config"; Permissions: users-readexec admins-full system-full; Flags: uninsneveruninstall
Name: "{commonappdata}\AIMS\Database"; Permissions: users-modify; Flags: uninsneveruninstall
Name: "{commonappdata}\AIMS\Models"; Permissions: users-modify; Flags: uninsneveruninstall
Name: "{commonappdata}\AIMS\Logs"; Permissions: users-modify; Flags: uninsneveruninstall
Name: "{commonappdata}\AIMS\Uploads"; Permissions: users-modify; Flags: uninsneveruninstall
Name: "{commonappdata}\AIMS\Backup"; Permissions: users-modify; Flags: uninsneveruninstall
; 程序目录下的可写子目录只有"回滚副本"，其余保持只读
Name: "{app}\rollback"; Flags: uninsalwaysuninstall

[Files]
; ---- 单进程应用 + windeployqt / vcpkg 依赖（package-windows.ps1 摆好） ----
Source: "..\..\installer_output\qt-staging\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs; Excludes: "*.pdb,__pycache__\*"
; ---- 规则包 / 模型（与 Python 版同源；GGUF 按需裁剪） ----
Source: "..\..\cores\*"; DestDir: "{app}\cores"; Flags: ignoreversion recursesubdirs createallsubdirs; Excludes: "models\*.gguf,models\*.part"
Source: "..\..\cores\models\*.gguf"; DestDir: "{app}\cores\models"; Flags: ignoreversion skipifsourcedoesntexist
; ---- 安装期配置脚本与文档 ----
Source: "tools\Write-AimsConfig.ps1"; DestDir: "{app}\tools"; Flags: ignoreversion
Source: "..\docs\*"; DestDir: "{app}\docs"; Flags: ignoreversion recursesubdirs createallsubdirs skipifsourcedoesntexist
Source: "..\..\docs\*"; DestDir: "{app}\docs"; Flags: ignoreversion recursesubdirs createallsubdirs skipifsourcedoesntexist
Source: "..\..\LICENSES.txt"; DestDir: "{app}\docs"; Flags: ignoreversion skipifsourcedoesntexist
Source: "..\..\assets\aims.ico"; DestDir: "{app}\assets"; Flags: ignoreversion
; ---- 许可协议（安装向导第一页）----
Source: "..\..\installer\LICENSE.rtf"; DestDir: "{tmp}"; Flags: dontcopy deleteafterinstall skipifsourcedoesntexist

[Icons]
Name: "{group}\AIMS"; Filename: "{app}\{#LauncherExe}"; WorkingDir: "{app}"; IconFilename: "{app}\assets\aims.ico"; Comment: "启动 AIMS 设备智能运维系统"
Name: "{group}\AIMS 数据目录"; Filename: "{commonappdata}\AIMS"
Name: "{group}\AIMS 首次登录凭据"; Filename: "{sys}\notepad.exe"; Parameters: """{commonappdata}\AIMS\Config\first-login.txt"""; Comment: "查看管理员初始密码（修改密码后可删除该文件）"
Name: "{group}\卸载 AIMS"; Filename: "{uninstallexe}"
Name: "{autodesktop}\AIMS"; Filename: "{app}\{#LauncherExe}"; WorkingDir: "{app}"; IconFilename: "{app}\assets\aims.ico"; Tasks: desktopicon
Name: "{userappdata}\Microsoft\Internet Explorer\Quick Launch\AIMS"; Filename: "{app}\{#LauncherExe}"; WorkingDir: "{app}"; Tasks: quicklaunchicon

[Run]
; 0) 全新安装：生成 Config\aims.env（随机 SECRET_KEY + 管理员口令）与
;    Config\first-login.txt；升级时脚本直接退出，什么都不改。
Filename: "powershell.exe"; Parameters: "-NoProfile -ExecutionPolicy Bypass -File ""{app}\tools\Write-AimsConfig.ps1"" -DataDir ""{commonappdata}\AIMS"""; Flags: runhidden waituntilterminated; StatusMsg: "正在生成首次安装配置……"
; 1) 初始化/升级本地部署（建表、迁移、建管理员），写安装报告。
Filename: "{app}\{#LauncherExe}"; Parameters: "--init-only --report ""{commonappdata}\AIMS\Logs\install-report.json"""; Flags: runhidden waituntilterminated; StatusMsg: "正在初始化本地数据库（约数秒）……"
; 2) 启动（以登录用户身份，避免数据文件变成管理员所有）
Filename: "{app}\{#LauncherExe}"; Description: "立即启动 AIMS"; Flags: nowait postinstall skipifsilent runasoriginaluser
; 3) 让用户在完成页直接打开凭据文件抄下密码
Filename: "{sys}\notepad.exe"; Parameters: """{commonappdata}\AIMS\Config\first-login.txt"""; Description: "查看首次登录凭据（用户名与初始密码，务必记下）"; Flags: postinstall skipifsilent runasoriginaluser skipifdoesntexist

[UninstallRun]
; 停掉正在运行的 AIMS（数据目录不动）；找不到进程也不报错。
Filename: "powershell.exe"; Parameters: "-NoProfile -Command ""Get-Process AIMS -ErrorAction SilentlyContinue | Stop-Process -Force"""; Flags: runhidden waituntilterminated

[UninstallDelete]
Type: filesandordirs; Name: "{app}\cores"
Type: filesandordirs; Name: "{app}\rollback"
Type: filesandordirs; Name: "{app}\platforms"
Type: filesandordirs; Name: "{app}\imageformats"
Type: filesandordirs; Name: "{app}\styles"
Type: filesandordirs; Name: "{app}\iconengines"
Type: filesandordirs; Name: "{app}\tls"
Type: filesandordirs; Name: "{app}\networkinformation"

[Code]
{ ------------------------------------------------------------------------ }
{  常量与工具                                                               }
{ ------------------------------------------------------------------------ }
const
  DataRoot = '{commonappdata}\AIMS';
  UninstallKey = 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{#SetupSetting("AppId")}_is1';

var
  OldVersion: String;
  UpgradeMode: Boolean;
  InstallLogDir: String;

function Quote(const S: String): String;
begin
  Result := '"' + S + '"';
end;

{ 版本号比较（沿用 Python 版 AIMS.iss 的实现）。返回 <0 / 0 / >0。 }
function CompareVersionStrings(const A, B: String): Integer;
var
  I, NA, NB, VA, VB: Integer;

  function Seg(const V: String; const Idx: Integer): String;
  var
    Tmp: String;
    K, SegCount: Integer;
  begin
    Tmp := V;
    SegCount := 0;
    Result := '0';
    while Tmp <> '' do
    begin
      if Pos('.', Tmp) > 0 then
      begin
        if SegCount = Idx then
        begin
          Result := Copy(Tmp, 1, Pos('.', Tmp) - 1);
          exit;
        end;
        Tmp := Copy(Tmp, Pos('.', Tmp) + 1, MaxInt);
      end
      else
      begin
        if SegCount = Idx then
          Result := Tmp;
        Tmp := '';
      end;
      SegCount := SegCount + 1;
    end;
    if SegCount <= Idx then
      Result := '0';
  end;

  function ToInt(const S: String): Integer;
  var
    Clean: String;
    K: Integer;
  begin
    Clean := '';
    for K := 1 to Length(S) do
      if (S[K] >= '0') and (S[K] <= '9') then
        Clean := Clean + S[K];
    if Clean = '' then
      Result := 0
    else
      Result := StrToInt(Clean);
  end;

begin
  NA := 1;
  for I := 1 to Length(A) do
    if A[I] = '.' then
      NA := NA + 1;
  if NA > 8 then
    NA := 8;
  NB := 1;
  for I := 1 to Length(B) do
    if B[I] = '.' then
      NB := NB + 1;
  if NB > 8 then
    NB := 8;
  if NA > NB then
    I := NA
  else
    I := NB;
  Result := 0;
  NA := I;
  for I := 0 to NA - 1 do
  begin
    VA := ToInt(Seg(A, I));
    VB := ToInt(Seg(B, I));
    if VA <> VB then
    begin
      if VA > VB then
        Result := 1
      else
        Result := -1;
      exit;
    end;
  end;
end;

{ 执行一个外部程序，把输出写进安装日志。返回退出码。 }
function RunLogged(const Exe, Params, WorkDir: String): Integer;
var
  Code: Integer;
begin
  Log('RUN: ' + Quote(Exe) + ' ' + Params);
  if not Exec(Exe, Params, WorkDir, SW_HIDE, ewWaitUntilTerminated, Code) then
  begin
    Log('  -> 无法执行（文件不存在或被占用）');
    Result := -1;
    Exit;
  end;
  Log('  -> exit=' + IntToStr(Code));
  Result := Code;
end;

{ ------------------------------------------------------------------------ }
{  安装前检查                                                               }
{ ------------------------------------------------------------------------ }
function InitializeSetup(): Boolean;
var
  FreeMB, TotalMB: Cardinal;
  Drive: String;
begin
  Result := True;
  InstallLogDir := ExpandConstant('{commonappdata}\AIMS\Logs');

  { Windows 版本：产品支持 Windows 10 1809+ / Windows 11 }
  if not IsWin64 then
  begin
    MsgBox('AIMS 需要 64 位 Windows 系统（Windows 10 1809 及以上或 Windows 11）。' + #13#10 +
           '当前系统为 32 位，无法安装。', mbCriticalError, MB_OK);
    Result := False;
    Exit;
  end;

  { 磁盘空间：C++ 版程序约 200-400 MB，数据目录另需空间做备份 }
  Drive := ExtractFileDrive(ExpandConstant('{autopf}'));
  if GetSpaceOnDisk(Drive, FreeMB, TotalMB, True) then
  begin
    if FreeMB < 1500 then
    begin
      if MsgBox('安装盘剩余空间只有 ' + IntToStr(FreeMB) + ' MB。' + #13#10 +
                'AIMS C++ 版安装约需 400 MB，另建议预留 1 GB 用于数据库备份。' + #13#10#13#10 +
                '仍要继续吗？', mbConfirmation, MB_YESNO) = IDNO then
      begin
        Result := False;
        Exit;
      end;
    end;
  end;

  { 覆盖升级：记录旧版本，后续据此决定"升级"还是"全新安装" }
  if RegQueryStringValue(HKLM, UninstallKey, 'DisplayVersion', OldVersion) then
  begin
    if OldVersion <> '' then
    begin
      UpgradeMode := True;
      Log('检测到已安装版本 ' + OldVersion + '，本次为覆盖升级到 {#AppVersion}');
    end;
  end;
  if not UpgradeMode and RegQueryStringValue(HKCU, UninstallKey, 'DisplayVersion', OldVersion) then
  begin
    if OldVersion <> '' then
    begin
      UpgradeMode := True;
      Log('检测到当前用户安装的旧版本 ' + OldVersion);
    end;
  end;
  if UpgradeMode and (OldVersion <> '{#AppVersion}') then
  begin
    { Python 版（1.x）→ C++ 版（0.1.0）：版本号变小不是降级，是换代。
      确认一次再继续，数据目录原样保留。 }
    if Copy(OldVersion, 1, 2) = '1.' then
    begin
      if MsgBox(
          Format('本机已安装 Python 版 AIMS %s。' + #13#10 +
                 '本次安装将把程序替换为 C++ Qt 版 %s，业务数据（数据库、模型、' +
                 '配置、上传文件、备份）原样保留，可随时用 Python 版安装包回退。' + #13#10#13#10 +
                 '继续安装吗？', [OldVersion, '{#AppVersion}']),
          mbConfirmation, MB_YESNO) = IDNO then
      begin
        Result := False;
        exit;
      end;
    end
    { C++ 版内部降级防护：新版本号必须 >= 已安装版本 }
    else if CompareVersionStrings(OldVersion, '{#AppVersion}') > 0 then
    begin
      if MsgBox(
          Format('本机已安装 AIMS C++ 版 %s，比本次安装包版本 %s 更新。' + #13#10 +
                 '用旧版安装包覆盖会回退程序文件并可能引发数据库结构不兼容。' + #13#10#13#10 +
                 '确实要用旧版覆盖吗？（普通用户请选"否"并获取新版安装包）',
                 [OldVersion, '{#AppVersion}']),
          mbConfirmation, MB_YESNO) = IDNO then
      begin
        Result := False;
        exit;
      end;
    end;
  end;
end;

{ ------------------------------------------------------------------------ }
{  安装过程：准备 → 复制 → provision → 自检                                  }
{ ------------------------------------------------------------------------ }
function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Code: Integer;
  BackupFile: String;
begin
  Result := '';
  { 1) 程序正在运行 → 让用户先关掉（比"文件正在使用"的原始错误友好得多） }
  if CheckForMutexes('Global\AIMS.Desktop.Launcher.7f3c1a2b') then
  begin
    if MsgBox('AIMS 正在运行。安装程序需要先退出 AIMS 才能替换程序文件。' + #13#10#13#10 +
              '点击"是"由安装程序自动关闭 AIMS（数据不会丢失），点击"否"请手动退出后重试。',
              mbConfirmation, MB_YESNO) = IDYES then
    begin
      Code := RunLogged('powershell.exe',
        '-NoProfile -Command "Get-Process AIMS -ErrorAction SilentlyContinue | Stop-Process -Force"', '');
      Sleep(1500);
    end else
    begin
      Result := '请先退出 AIMS 再继续安装。';
      Exit;
    end;
  end;

  { 2) 覆盖升级：先备份 SQLite 数据库，再保留旧程序副本（自检失败时回滚用）。
      C++ 版没有 Python 版的 deploy backup 命令：直接复制库文件（安装前
      程序已停，库文件处于静止状态，复制即一致备份）。 }
  if UpgradeMode then
  begin
    if FileExists(ExpandConstant('{commonappdata}\AIMS\Database\aims.db')) then
    begin
      WizardForm.StatusLabel.Caption := '正在备份现有数据……';
      BackupFile := ExpandConstant('{commonappdata}\AIMS\Backup\aims-pre-upgrade-' + OldVersion + '.db');
      if not FileCopy(ExpandConstant('{commonappdata}\AIMS\Database\aims.db'), BackupFile, False) then
      begin
        if MsgBox('升级前的数据库备份失败。' + #13#10 +
                  '继续升级有可能丢失数据，建议先联系技术支持。' + #13#10#13#10 +
                  '仍要继续吗？', mbError, MB_YESNO) = IDNO then
        begin
          Result := '升级已取消（备份失败）。';
          Exit;
        end;
      end;
    end;
    if FileExists(ExpandConstant('{app}\{#LauncherExe}')) then
    begin
      WizardForm.StatusLabel.Caption := '正在保留旧版本副本（可回滚）……';
      RunLogged('powershell.exe',
                '-NoProfile -ExecutionPolicy Bypass -Command "Copy-Item -Force ' +
                Quote(ExpandConstant('{app}\{#LauncherExe}')) + ' ' +
                Quote(ExpandConstant('{app}\rollback\' + OldVersion + '\{#LauncherExe}')) + '"',
                ExpandConstant('{app}'));
    end;
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  Report: String;
  ReportText: String;
  Msg: String;
begin
  if CurStep = ssPostInstall then
  begin
    { provision 已在 [Run] 里跑过；这里只读结果做最终裁决。
      Inno 的 [Run] 不因非 0 退出码中断安装，所以必须自己判断——这正是
      "不允许用假成功状态代替真实健康检查"的落点。 }
    Report := ExpandConstant('{commonappdata}\AIMS\Logs\install-report.json');
    if not FileExists(Report) then
    begin
      Msg := '数据库初始化没有产生报告，安装可能未完成。' + #13#10 +
             '请查看：' + #13#10 + InstallLogDir;
      MsgBox(Msg, mbError, MB_OK);
      Exit;
    end;
    LoadStringFromFile(Report, ReportText);
    if Pos('"status": "ok"', ReportText) = 0 then
    begin
      MsgBox('数据库初始化报告异常（status 不是 ok），请查看：' + #13#10 + Report,
             mbError, MB_OK);
      Exit;
    end;
    if not FileExists(ExpandConstant('{app}\{#LauncherExe}')) then
    begin
      MsgBox('安装不完整：缺少启动器 ' + ExpandConstant('{app}\{#LauncherExe}'), mbError, MB_OK);
      Exit;
    end;
    { 注册"开机启动"（HKCU：对当前用户生效，不需要再提权） }
    if WizardIsTaskSelected('autostart') then
    begin
      RegWriteStringValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Run', 'AIMS',
                          Quote(ExpandConstant('{app}\{#LauncherExe}')) + ' --minimized');
    end
    else
    begin
      RegDeleteValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Run', 'AIMS');
    end;
    { 版本信息写进注册表，升级/卸载/技术支持都靠它 }
    RegWriteStringValue(HKLM, 'Software\AIMS', 'InstalledVersion', '{#AppVersion}');
    RegWriteStringValue(HKLM, 'Software\AIMS', 'InstallDir', ExpandConstant('{app}'));
    RegWriteStringValue(HKLM, 'Software\AIMS', 'DataDir', ExpandConstant('{commonappdata}\AIMS'));
    RegWriteStringValue(HKLM, 'Software\AIMS', 'InstalledAt', GetDateTimeString('yyyy-mm-dd hh:nn:ss', '-', ':'));
    Log('安装完成：' + '{#AppVersion}' + '（旧版本：' + OldVersion + '）');
  end;
end;

{ ------------------------------------------------------------------------ }
{  卸载：默认保留数据；用户可显式勾选彻底删除                                 }
{ ------------------------------------------------------------------------ }
var
  PurgeData: Boolean;

function InitializeUninstall(): Boolean;
begin
  Result := True;
  PurgeData := False;
  if CheckForMutexes('Global\AIMS.Desktop.Launcher.7f3c1a2b') then
  begin
    if MsgBox('AIMS 正在运行，卸载程序将先关闭它。继续？', mbConfirmation, MB_YESNO) = IDYES then
      RunLogged('powershell.exe',
        '-NoProfile -Command "Get-Process AIMS -ErrorAction SilentlyContinue | Stop-Process -Force"', '')
    else
    begin
      Result := False;
      Exit;
    end;
  end;
  { 默认"保留"：这是数据安全的默认值，删除是不可逆操作 }
  if MsgBox('是否同时删除本机保存的业务数据？' + #13#10#13#10 +
            '数据目录：' + DataRoot + #13#10 +
            '（数据库、模型、配置、日志、上传文件、备份）' + #13#10#13#10 +
            '点击"否"= 保留数据（下次安装可直接继续使用，推荐）' + #13#10 +
            '点击"是"= 彻底删除全部数据（不可恢复，请先自行备份）',
            mbConfirmation, MB_YESNO) = IDYES then
  begin
    if MsgBox('最后一次确认：删除后无法恢复。' + #13#10 + '确定要删除全部数据吗？',
              mbError, MB_YESNO) = IDNO then
      PurgeData := False
    else
      PurgeData := True;
  end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usPostUninstall then
  begin
    { 计划任务与开机启动项一律清掉（属于"程序"范畴，不是用户数据） }
    RegDeleteValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Run', 'AIMS');
    RegDeleteKeyIfEmpty(HKLM, 'Software\AIMS');
    if PurgeData then
    begin
      DelTree(DataRoot, True, True, True);
      MsgBox('已删除全部数据。', mbInformation, MB_OK);
    end
    else if DirExists(DataRoot) then
      MsgBox('程序已卸载，数据已保留：' + #13#10 + DataRoot + #13#10#13#10 +
             '如需彻底清理，请手动删除该目录。', mbInformation, MB_OK);
  end;
end;
