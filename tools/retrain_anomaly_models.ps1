# 补丁 1.0.14-p1 升级后执行：重训并签名异常检测模型
# 用法（管理员 PowerShell，在 AIMS 安装目录下）：
#   .\tools\retrain_anomaly_models.ps1            # 先 dry-run 预览，确认后执行
#   .\tools\retrain_anomaly_models.ps1 -Yes       # 直接执行
param([int]$Days = 30, [switch]$All, [switch]$Yes, [switch]$PurgeBackups)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root
$py = if (Test-Path "$root\python\python.exe") { "$root\python\python.exe" } else { "python" }
$common = @("-m","app.cli","retrain-anomaly","--days",$Days)
if ($All) { $common += "--all" }
& $py @common --dry-run
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
if (-not $Yes) {
  $ans = Read-Host "确认执行重训？(y/N)"
  if ($ans -ne "y") { Write-Host "已取消"; exit 0 }
}
if ($PurgeBackups) { $common += "--purge-backups" }
& $py @common
exit $LASTEXITCODE
