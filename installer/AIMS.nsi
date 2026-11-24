; ============================================================================
;  AIMS 设备智能运维系统 —— Windows x64 离线安装程序（NSIS 版）
;
;  本脚本镜像 installer/AIMS.iss（Inno Setup 6）的安装布局与行为：
;        程序  $INSTDIR                = C:\Program Files\AIMS
;        数据  $APPDATA\AIMS（全用户） = C:\ProgramData\AIMS
;  覆盖升级只替换程序目录，数据目录不动；卸载默认保留数据。
;
;  与 Inno 版的差异（详见 aims-nsis-installer-report.md）：
;   * 无内置 PostgreSQL 时跳过 deploy provision/doctor（provision 无 PG 必失败），
;     改由安装程序写入最小 aims.env（SQLite 落 ProgramData），后端首次启动自初始化。
;   * 卸载注册表键与 Inno 不同（HKLM\...\Uninstall\AIMS，无 _is1 后缀），
;     Inno↔NSIS 互装时互不识别旧版本。
;   * 无 AppMutex 检测，改用 tasklist 进程检测；无磁盘空间预检；无降级回滚的
;     数据库备份（无 PG 时 deploy backup 不可用，仅保留旧程序副本到 rollback\）。
;
;  编译：makensis AIMS.nsi（在 installer 目录下执行，产物到 ..\installer_output）
; ============================================================================

Unicode True
SetCompressor /SOLID lzma

!include "MUI2.nsh"
!include "LogicLib.nsh"
!include "WordFunc.nsh"
!include "StrFunc.nsh"
${StrStr}
!include "x64.nsh"

!define APPNAME "AIMS 设备智能运维系统"
!define SHORTNAME "AIMS"
!define VERSION "1.0.14"
!define PUBLISHER "AIMS"
!define UNINSTALL_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\AIMS"
!define APP_KEY "Software\AIMS"
!define LAUNCHER_EXE "AIMS.exe"
!define BACKEND_EXE "AIMS-Backend\AIMS-Backend.exe"

Name "${APPNAME} ${VERSION}"
OutFile "..\installer_output\AIMS-${VERSION}-x64-Setup.exe"
InstallDir "$PROGRAMFILES64\AIMS"
InstallDirRegKey HKLM "${APP_KEY}" "InstallDir"
RequestExecutionLevel admin
ShowInstDetails show
ShowUnInstDetails show

VIProductVersion "1.0.14.0"
VIAddVersionKey "ProductName" "${APPNAME}"
VIAddVersionKey "FileDescription" "${APPNAME} 离线安装程序"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "CompanyName" "${PUBLISHER}"

!define MUI_ICON "..\assets\aims.ico"
!define MUI_UNICON "..\assets\aims.ico"
!define MUI_ABORTWARNING
!define MUI_FINISHPAGE_RUN "$INSTDIR\${LAUNCHER_EXE}"
!define MUI_FINISHPAGE_RUN_TEXT "立即启动 AIMS"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_LICENSE "..\installer\LICENSE.rtf"
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "SimpChinese"

Var OldVersion
Var UpgradeMode
Var PgMode
Var PurgeData

; --------------------------------------------------------------------------- ;
;  安装前检查（镜像 .iss InitializeSetup / PrepareToInstall）
; --------------------------------------------------------------------------- ;
Function .onInit
  StrCpy $PgMode "process"
  StrCpy $UpgradeMode "0"
  StrCpy $OldVersion ""

  ${IfNot} ${RunningX64}
    MessageBox MB_ICONSTOP "AIMS 需要 64 位 Windows 系统（Windows 10 1809 及以上或 Windows 11）。$\n当前系统为 32 位，无法安装。" /SD IDOK
    Abort
  ${EndIf}

  ; 覆盖升级检测（NSIS 自有卸载键；Inno 版的 _is1 键互不识别，见报告）
  ReadRegStr $OldVersion HKLM "${UNINSTALL_KEY}" "DisplayVersion"
  ${If} $OldVersion != ""
    StrCpy $UpgradeMode "1"
    ; 降级防护：已安装版本更新时必须用户确认
    ${VersionCompare} $OldVersion "${VERSION}" $R0
    ${If} $R0 == 1
      MessageBox MB_ICONEXCLAMATION|MB_YESNO "本机已安装 AIMS $OldVersion，比本次安装包版本 ${VERSION} 更新。$\n用旧版安装包覆盖会回退程序文件并可能引发数据库结构不兼容。$\n$\n确实要用旧版覆盖吗？（普通用户请选“否”并获取新版安装包）" /SD IDNO IDYES +2
      Abort
    ${EndIf}
  ${EndIf}

  ; AIMS 正在运行 → 提示关闭（.iss 用 AppMutex，这里用进程名检测）
  nsExec::ExecToStack 'tasklist /FI "IMAGENAME eq AIMS.exe" /NH'
  Pop $R1
  Pop $R2
  ${If} $R2 != ""
    ${StrStr} $R3 $R2 "AIMS.exe"
    ${If} $R3 != ""
      MessageBox MB_ICONEXCLAMATION|MB_YESNO "AIMS 正在运行。安装程序需要先退出 AIMS 才能替换程序文件。$\n$\n点击“是”由安装程序自动关闭 AIMS（数据不会丢失），点击“否”请手动退出后重试。" /SD IDYES IDYES stop_aims
      Abort
      stop_aims:
      ReadRegStr $R4 HKLM "${APP_KEY}" "InstallDir"
      ${If} $R4 == ""
        StrCpy $R4 $INSTDIR
      ${EndIf}
      IfFileExists "$R4\tools\Stop-Aims.ps1" 0 +2
        ExecWait 'powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$R4\tools\Stop-Aims.ps1" -Quiet -Force'
      Sleep 1500
    ${EndIf}
  ${EndIf}
FunctionEnd

; --------------------------------------------------------------------------- ;
;  主程序（必选）
; --------------------------------------------------------------------------- ;
Section "AIMS 主程序" SecMain
  SectionIn RO
  SetShellVarContext all

  ; ---- 覆盖升级：保留旧程序副本（自检失败时回滚用；数据库备份仅 PG 模式可用）
  ${If} $UpgradeMode == "1"
    IfFileExists "$INSTDIR\${BACKEND_EXE}" 0 upgrade_done
    DetailPrint "覆盖升级：保留旧版本副本到 rollback\$OldVersion ……"
    CreateDirectory "$INSTDIR\rollback\$OldVersion"
    CopyFiles "$INSTDIR\AIMS-Backend\*.*" "$INSTDIR\rollback\$OldVersion\AIMS-Backend"
    upgrade_done:
  ${EndIf}

  ; ---- 数据目录（所有用户可写，卸载保留）
  CreateDirectory "$APPDATA\AIMS"
  CreateDirectory "$APPDATA\AIMS\Config"
  CreateDirectory "$APPDATA\AIMS\Database"
  CreateDirectory "$APPDATA\AIMS\Models"
  CreateDirectory "$APPDATA\AIMS\Logs"
  CreateDirectory "$APPDATA\AIMS\Uploads"
  CreateDirectory "$APPDATA\AIMS\Backup"
  ; Users 组（S-1-5-32-545）修改权限，与 .iss 的 users-modify 等价；失败不中止
  ExecWait 'icacls "$APPDATA\AIMS" /grant *S-1-5-32-545:(OI)(CI)M /T /Q'

  ; ---- 程序文件
  SetOutPath "$INSTDIR"
  File /r /x *.pdb /x __pycache__ "..\dist\launcher\*"
  SetOutPath "$INSTDIR\AIMS-Backend"
  File /r /x *.pdb /x __pycache__ "..\dist\backend\AIMS-Backend\*"
  SetOutPath "$INSTDIR"
  File "..\frontend.html"
  SetOutPath "$INSTDIR\cores"
  File /r /x *.gguf /x *.part "..\cores\*"
  SetOutPath "$INSTDIR\cores\models"
  File /nonfatal "..\cores\models\*.gguf"
  ; 内置 PostgreSQL：源缺失时跳过（与 .iss skipifsourcedoesntexist 等价，SQLite 默认）
  SetOutPath "$INSTDIR\pgsql"
  File /nonfatal /r "..\vendor\pgsql\*"
  SetOutPath "$INSTDIR\tools"
  File "..\tools\*.ps1"
  File "..\tools\*.vbs"
  SetOutPath "$INSTDIR\docs"
  File /nonfatal /r "..\docs\*"
  File /nonfatal "..\LICENSES.txt"
  SetOutPath "$INSTDIR\assets"
  File "..\assets\aims.ico"
  CreateDirectory "$INSTDIR\rollback"
  ; SQLite 模式下后端日志/数据回退目录（Program Files 默认只读，需放行）
  CreateDirectory "$INSTDIR\aims_data"
  ExecWait 'icacls "$INSTDIR\aims_data" /grant *S-1-5-32-545:(OI)(CI)M /T /Q'

  ; ---- 开始菜单快捷方式
  CreateDirectory "$SMPROGRAMS\AIMS"
  CreateShortcut "$SMPROGRAMS\AIMS\AIMS.lnk" "$INSTDIR\${LAUNCHER_EXE}" "" "$INSTDIR\assets\aims.ico" 0 "" "" "启动 AIMS 设备智能运维系统"
  CreateShortcut "$SMPROGRAMS\AIMS\AIMS 调试模式（控制台）.lnk" "$INSTDIR\${LAUNCHER_EXE}" "--debug-console" "$INSTDIR\assets\aims.ico"
  CreateShortcut "$SMPROGRAMS\AIMS\AIMS 诊断报告.lnk" "$INSTDIR\${LAUNCHER_EXE}" "--diagnose" "$INSTDIR\assets\aims.ico"
  CreateShortcut "$SMPROGRAMS\AIMS\AIMS 数据目录.lnk" "$APPDATA\AIMS"
  CreateShortcut "$SMPROGRAMS\AIMS\AIMS 首次登录凭据.lnk" "$SYSDIR\notepad.exe" '"$APPDATA\AIMS\Config\first-login.txt"' "" 0 "" "" "查看管理员初始密码（修改密码后可删除该文件）"
  CreateShortcut "$SMPROGRAMS\AIMS\AIMS 备份与恢复.lnk" "$SYSDIR\wscript.exe" '"$INSTDIR\tools\run-hidden.vbs" backup.ps1 -Notify' "$INSTDIR\assets\aims.ico" 0 "" "" "立即备份数据库与配置到数据目录 Backup\"
  CreateShortcut "$SMPROGRAMS\AIMS\卸载 AIMS.lnk" "$INSTDIR\Uninstall.exe"

  ; ---- 注册表：版本信息 + 卸载项
  WriteRegStr HKLM "${APP_KEY}" "InstalledVersion" "${VERSION}"
  WriteRegStr HKLM "${APP_KEY}" "InstallDir" "$INSTDIR"
  WriteRegStr HKLM "${APP_KEY}" "DataDir" "$APPDATA\AIMS"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "DisplayName" "${APPNAME}"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "Publisher" "${PUBLISHER}"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "DisplayIcon" "$INSTDIR\${LAUNCHER_EXE}"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegDWORD HKLM "${UNINSTALL_KEY}" "NoModify" 1
  WriteRegDWORD HKLM "${UNINSTALL_KEY}" "NoRepair" 1

  WriteUninstaller "$INSTDIR\Uninstall.exe"
SectionEnd

; --------------------------------------------------------------------------- ;
;  可选组件（镜像 .iss [Tasks]）
; --------------------------------------------------------------------------- ;
Section "创建桌面快捷方式" SecDesktop
  SetShellVarContext all
  CreateShortcut "$DESKTOP\AIMS.lnk" "$INSTDIR\${LAUNCHER_EXE}" "" "$INSTDIR\assets\aims.ico"
SectionEnd

Section /o "创建快速启动栏图标" SecQuickLaunch
  SetShellVarContext current
  CreateShortcut "$APPDATA\Microsoft\Internet Explorer\Quick Launch\AIMS.lnk" "$INSTDIR\${LAUNCHER_EXE}" "" "$INSTDIR\assets\aims.ico"
  SetShellVarContext all
SectionEnd

Section /o "开机自动启动 AIMS（登录后最小化到托盘）" SecAutostart
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Run" "AIMS" '"$INSTDIR\${LAUNCHER_EXE}" --minimized'
SectionEnd

Section "把内置数据库注册为 Windows 服务（推荐，启动更快）" SecPgService
  StrCpy $PgMode "service"
SectionEnd

; --------------------------------------------------------------------------- ;
;  安装后初始化（镜像 .iss [Run] + CurStepChanged）
; --------------------------------------------------------------------------- ;
Section "-PostInstall" SecPost
  SetShellVarContext all

  ; 开机启动未勾选时清掉旧的 Run 项（与 .iss 一致）
  SectionGetFlags ${SecAutostart} $R0
  IntOp $R0 $R0 & ${SF_SELECTED}
  ${If} $R0 == 0
    DeleteRegValue HKCU "Software\Microsoft\Windows\CurrentVersion\Run" "AIMS"
  ${EndIf}

  IfFileExists "$INSTDIR\pgsql\bin\pg_ctl.exe" has_pg no_pg

  has_pg:
    DetailPrint "正在初始化本地数据库与 AI 引擎（约 1-3 分钟）……"
    ExecWait '"$INSTDIR\${BACKEND_EXE}" deploy --root "$INSTDIR" provision --mode $PgMode --json "$APPDATA\AIMS\Logs\install-report.json"' $R0
    DetailPrint "provision 退出码：$R0"
    DetailPrint "正在执行安装后健康检查……"
    ExecWait '"$INSTDIR\${BACKEND_EXE}" deploy --root "$INSTDIR" doctor --api-port 8000 --json "$APPDATA\AIMS\Logs\post-install-doctor.json"' $R1
    DetailPrint "doctor 退出码：$R1"
    IfFileExists "$APPDATA\AIMS\Logs\post-install-doctor.json" post_done
    MessageBox MB_ICONSTOP "健康检查没有产生报告，安装可能未完成。$\n请运行「AIMS 诊断报告」或查看：$\n$APPDATA\AIMS\Logs" /SD IDOK
    Goto post_done

  no_pg:
    ; SQLite 模式：provision 无 PG 必失败，跳过。写最小 aims.env 把数据落到
    ; ProgramData（后端首次启动自建表并生成 first-login.txt）。已有配置不覆盖。
    DetailPrint "未内置 PostgreSQL：使用 SQLite 模式，跳过 provision/doctor。"
    IfFileExists "$INSTDIR\config\aims.env" post_done
    CreateDirectory "$INSTDIR\config"
    ${WordReplace} "$APPDATA" "\" "/" "+" $R5
    FileOpen $R6 "$INSTDIR\config\aims.env" w
    FileWrite $R6 "# AIMS configuration (SQLite mode, written by installer)$\r$\n"
    FileWrite $R6 "DATABASE_URL=sqlite:///$R5/AIMS/aims.db$\r$\n"
    FileWrite $R6 "AIMS_DATA_ROOT=$APPDATA\AIMS$\r$\n"
    FileWrite $R6 "HOST=127.0.0.1$\r$\n"
    FileWrite $R6 "PORT=8000$\r$\n"
    FileWrite $R6 "AUTO_INIT_DB=true$\r$\n"
    FileClose $R6

  post_done:
SectionEnd

; --------------------------------------------------------------------------- ;
;  卸载（镜像 .iss [UninstallRun]/[UninstallDelete]/[Code] 卸载段）
; --------------------------------------------------------------------------- ;
Function un.onInit
  StrCpy $PurgeData "0"
  MessageBox MB_ICONQUESTION|MB_YESNO "是否同时删除本机保存的业务数据？$\n$\n数据目录：$APPDATA\AIMS$\n（数据库、模型、配置、日志、上传文件、备份）$\n$\n点击“否”= 保留数据（下次安装可直接继续使用，推荐）$\n点击“是”= 彻底删除全部数据（不可恢复，请先自行备份）" /SD IDNO IDNO un_keep
  MessageBox MB_ICONEXCLAMATION|MB_YESNO "最后一次确认：删除后无法恢复。$\n确定要删除全部数据吗？" /SD IDNO IDNO un_keep
  StrCpy $PurgeData "1"
  un_keep:
FunctionEnd

Section "Uninstall"
  SetShellVarContext all

  ; 停后端/数据库服务（脚本不存在或失败都不中止卸载）
  IfFileExists "$INSTDIR\tools\Stop-Aims.ps1" 0 +2
    ExecWait 'powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$INSTDIR\tools\Stop-Aims.ps1" -Quiet -StopDatabase'
  IfFileExists "$INSTDIR\${BACKEND_EXE}" 0 +4
    ${If} $PurgeData == "1"
      ExecWait '"$INSTDIR\${BACKEND_EXE}" deploy --root "$INSTDIR" uninstall --purge --yes'
    ${Else}
      ExecWait '"$INSTDIR\${BACKEND_EXE}" deploy --root "$INSTDIR" uninstall'
    ${EndIf}

  ; 计划任务与开机启动项一律清掉
  ExecWait 'schtasks.exe /Delete /TN "AIMS Backup" /F'
  DeleteRegValue HKCU "Software\Microsoft\Windows\CurrentVersion\Run" "AIMS"
  DeleteRegKey HKLM "${APP_KEY}"
  DeleteRegKey HKLM "${UNINSTALL_KEY}"

  ; 快捷方式
  RMDir /r "$SMPROGRAMS\AIMS"
  Delete "$DESKTOP\AIMS.lnk"
  SetShellVarContext current
  Delete "$APPDATA\Microsoft\Internet Explorer\Quick Launch\AIMS.lnk"
  SetShellVarContext all

  ; 程序文件（镜像 .iss [UninstallDelete]）
  RMDir /r "$INSTDIR\AIMS-Backend"
  RMDir /r "$INSTDIR\cores"
  RMDir /r "$INSTDIR\pgsql"
  RMDir /r "$INSTDIR\rollback"
  RMDir /r "$INSTDIR\tools"
  RMDir /r "$INSTDIR\docs"
  RMDir /r "$INSTDIR\assets"
  RMDir /r "$INSTDIR\config"
  RMDir /r "$INSTDIR\aims_data"
  RMDir /r "$INSTDIR\_internal"
  Delete "$INSTDIR\frontend.html"
  Delete "$INSTDIR\${LAUNCHER_EXE}"
  Delete "$INSTDIR\Uninstall.exe"
  RMDir "$INSTDIR"

  ${If} $PurgeData == "1"
    RMDir /r "$APPDATA\AIMS"
    MessageBox MB_ICONINFORMATION "已删除全部数据。" /SD IDOK
  ${Else}
    IfFileExists "$APPDATA\AIMS\*.*" 0 un_done
    MessageBox MB_ICONINFORMATION "程序已卸载，数据已保留：$\n$APPDATA\AIMS$\n$\n如需彻底清理，请手动删除该目录。" /SD IDOK
  ${EndIf}
  un_done:
SectionEnd

; 组件说明
!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
  !insertmacro MUI_DESCRIPTION_TEXT ${SecMain} "AIMS 启动器、后端服务与前端资源（必选）。"
  !insertmacro MUI_DESCRIPTION_TEXT ${SecDesktop} "在桌面创建 AIMS 快捷方式（推荐）。"
  !insertmacro MUI_DESCRIPTION_TEXT ${SecQuickLaunch} "在快速启动栏创建 AIMS 图标。"
  !insertmacro MUI_DESCRIPTION_TEXT ${SecAutostart} "登录 Windows 后自动启动 AIMS 并最小化到托盘。"
  !insertmacro MUI_DESCRIPTION_TEXT ${SecPgService} "把内置 PostgreSQL 注册为 Windows 服务（仅内置数据库版本生效）。"
!insertmacro MUI_FUNCTION_DESCRIPTION_END
