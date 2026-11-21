<#
.SYNOPSIS
    测试环境：开启/关闭默认账号 admin / admin（补丁 1.0.14-p1）。

.DESCRIPTION
    在配置文件 aims.env 里写 TEST_ADMIN_DEFAULT=true（-Off 则删除），然后重启服务。
    开启后后端启动时确保存在 admin / admin 超级管理员，且不强制改密码，页面“功能测试”可直接登录。
    只在 APP_ENV 非 production 且 HOST=127.0.0.1 时生效；否则后端拒绝启动——请勿在正式环境使用。

.EXAMPLE
    .\Enable-TestAdmin.ps1          # 开启并重启
    .\Enable-TestAdmin.ps1 -Off     # 关闭并重启（admin 账号保留，下次登录要求改密码）
#>
[CmdletBinding()]
param([string]$Root, [switch]$Off, [switch]$NoRestart)

. (Join-Path $PSScriptRoot '_AimsCommon.ps1')

$r = Get-AimsRoot -Root $Root
$envFile = Join-Path (Get-AimsDataRoot -Root $r) 'Config\aims.env'
if (-not (Test-Path -LiteralPath $envFile)) { throw "找不到配置文件：$envFile" }
$lines = @(Get-Content -LiteralPath $envFile -Encoding UTF8 | Where-Object { $_ -notmatch '^\s*TEST_ADMIN_DEFAULT\s*=' })
$appEnv = ($lines | Where-Object { $_ -match '^\s*APP_ENV\s*=' } | Select-Object -Last 1) -replace '^\s*APP_ENV\s*=\s*', ''
$hostVal = ($lines | Where-Object { $_ -match '^\s*HOST\s*=' } | Select-Object -Last 1) -replace '^\s*HOST\s*=\s*', ''
if (-not $Off) {
    if ($appEnv -match '^(prod|production)$') { throw "APP_ENV=$appEnv：正式环境不允许开启测试默认账号。" }
    if ($hostVal -and $hostVal -notin @('127.0.0.1', 'localhost', '::1')) { throw "HOST=$hostVal：只有本机回环地址允许开启测试默认账号。" }
    $lines += 'TEST_ADMIN_DEFAULT=true'
}
Set-Content -LiteralPath $envFile -Value $lines -Encoding UTF8
Write-AimsLog ("TEST_ADMIN_DEFAULT " + $(if ($Off) { '已关闭' } else { '已开启（admin / admin，仅本机测试）' })) -Level WARN -Root $r
if (-not $NoRestart) {
    & (Join-Path $PSScriptRoot 'Stop-Aims.ps1') -Root $r -Quiet | Out-Null
    & (Join-Path $PSScriptRoot 'Start-Aims.ps1') -Root $r | Out-Null
}
