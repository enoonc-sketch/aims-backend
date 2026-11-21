# AIMS 全功能测试一键入口（补丁 1.0.14-p1）
# 1) 离线：pytest 全量单元/集成测试  2) 在线：对运行中实例跑全功能测试模式
param(
  [string]$Base = "https://127.0.0.1:8000",
  [string]$User = "admin",
  [string]$Password = "",
  [string]$NormalUser = "", [string]$NormalPassword = "",
  [switch]$SkipPytest, [switch]$Insecure
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root
$stamp = Get-Date -Format "yyyyMMdd_HHmmss"
New-Item -ItemType Directory -Force -Path "test_reports" | Out-Null
$fail = 0
if (-not $SkipPytest) {
  Write-Host "== [1/2] pytest 全量 ==" -ForegroundColor Cyan
  python -m pytest -q --junitxml "test_reports/pytest_$stamp.xml"
  if ($LASTEXITCODE -ne 0) { $fail = 1 }
}
Write-Host "== [2/2] 全功能测试模式（联通性/安全性/稳定性）==" -ForegroundColor Cyan
if (-not $Password) {
  Write-Host "未提供密码：跳过命令行全功能测试。联通性/稳定性测试可直接在页面 系统设置 → 功能测试 里运行，无需任何设置。"
  exit $fail
}
$args = @("tools/full_function_test.py","--base",$Base,"--user",$User,"--password",$Password,
          "--report","test_reports/full_function_$stamp.json")
if ($NormalUser) { $args += @("--normal-user",$NormalUser,"--normal-password",$NormalPassword) }
if ($Insecure) { $args += "--insecure" }
python @args
if ($LASTEXITCODE -ne 0) { $fail = 1 }
Write-Host ("结果：" + $(if ($fail) {"存在失败项，见 test_reports/"} else {"全部通过"}))
exit $fail
