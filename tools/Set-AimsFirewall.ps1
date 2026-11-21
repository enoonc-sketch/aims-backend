<#
.SYNOPSIS
    Windows 防火墙：放行 / 撤销 AIMS 的局域网访问端口（补丁 1.0.14-p1）。

.DESCRIPTION
    网络配置里把监听地址改成 0.0.0.0（局域网）后，还需要在 Windows 防火墙放行端口，
    其他电脑才能访问。规则名 "AIMS Web (TCP <端口>)"，默认只对“专用 / 域”网络放行，
    不对“公用”网络（咖啡馆、机场 Wi-Fi）放行。需要管理员权限。

.EXAMPLE
    .\Set-AimsFirewall.ps1                 # 按 aims.env 里的 PORT 放行
    .\Set-AimsFirewall.ps1 -Port 8080
    .\Set-AimsFirewall.ps1 -Remove         # 撤销
    .\Set-AimsFirewall.ps1 -AllowPublic    # 连“公用”网络也放行（不推荐）
#>
[CmdletBinding()]
param([string]$Root, [int]$Port = 0, [switch]$Remove, [switch]$AllowPublic)

. (Join-Path $PSScriptRoot '_AimsCommon.ps1')

if (-not (Test-AimsElevated)) { throw "需要管理员权限：请右键“以管理员身份运行” PowerShell 后重试。" }
$r = Get-AimsRoot -Root $Root
if ($Port -le 0) { $Port = Get-AimsApiPort -Root $r }
$name = "AIMS Web (TCP $Port)"
Get-NetFirewallRule -DisplayName 'AIMS Web (TCP *' -ErrorAction SilentlyContinue | Remove-NetFirewallRule -ErrorAction SilentlyContinue
if ($Remove) { Write-AimsLog "已撤销防火墙规则：AIMS Web" -Root $r; exit 0 }
$profiles = if ($AllowPublic) { 'Domain,Private,Public' } else { 'Domain,Private' }
New-NetFirewallRule -DisplayName $name -Direction Inbound -Action Allow -Protocol TCP -LocalPort $Port -Profile $profiles | Out-Null
Write-AimsLog "已放行防火墙：$name（网络类型：$profiles）" -Root $r
