<#
.SYNOPSIS
    AIMS Windows real-machine acceptance checks (Stage F).

.DESCRIPTION
    Read-only acceptance script for an installed AIMS on Windows:
      1. Program dir and data dir are physically separated.
      2. Data dir ACL: BUILTIN\Users must not have Write/Modify/FullControl.
      3. Uploads dir carries an explicit Deny ExecuteFile ACL (when it exists).
      4. Backup directory exists (upgrade rollback depends on it).
      5. Backend health probe: GET /health returns status "ok".
      6. No duplicate backend process (more than one AIMS-Backend = zombie).
    Writes a JSON report and exits 1 when any check fails.
    Paths come from _AimsCommon.ps1 (same resolution as upgrade.ps1).

.EXAMPLE
    .\windows_acceptance.ps1
    .\windows_acceptance.ps1 -ReportOut C:\Temp\aims_acceptance.json
#>
[CmdletBinding()]
param(
    [string]$Root,
    [int]$ApiPort = 0,
    [string]$ReportOut = ".\aims_windows_acceptance_report.json"
)

. (Join-Path $PSScriptRoot '_AimsCommon.ps1')

$ErrorActionPreference = "Stop"
$Results = @()

function Add-CheckResult {
    param([string]$Item, [bool]$Passed, [string]$Detail)
    $script:Results += [PSCustomObject]@{
        CheckItem = $Item
        Passed    = $Passed
        Detail    = $Detail
        CheckedAt = (Get-Date).ToUniversalTime().ToString("o")
    }
    if ($Passed) {
        Write-Host "[PASS] $Item - $Detail" -ForegroundColor Green
    } else {
        Write-Host "[FAIL] $Item - $Detail" -ForegroundColor Red
    }
}

$AppDir = Get-AimsRoot -Root $Root
$DataDir = Get-AimsDataRoot -Root $Root
if ($ApiPort -le 0) { $ApiPort = Get-AimsApiPort -Root $Root }

# 1. Program/data directory separation
$AppExists = Test-Path -LiteralPath $AppDir
$DataExists = Test-Path -LiteralPath $DataDir
Add-CheckResult -Item "DirectorySeparation" `
    -Passed ($AppExists -and $DataExists -and ($AppDir -ne $DataDir)) `
    -Detail "AppDir=$AppDir (Exists=$AppExists), DataDir=$DataDir (Exists=$DataExists)"

# 2. Data dir ACL hardening (ordinary Users must not write)
if ($DataExists) {
    $Acl = Get-Acl -LiteralPath $DataDir
    $UnsafeUserRule = $Acl.Access | Where-Object {
        $_.IdentityReference -match "BUILTIN\\Users" -and
        $_.AccessControlType -eq "Allow" -and
        ($_.FileSystemRights -match "Write|Modify|FullControl")
    }
    Add-CheckResult -Item "DataDirAclHardening" `
        -Passed ($null -eq $UnsafeUserRule) `
        -Detail $(if ($null -eq $UnsafeUserRule) { "BUILTIN\Users has no write access to DataDir" } else { "Unsafe ACL found: $($UnsafeUserRule.FileSystemRights)" })
} else {
    Add-CheckResult -Item "DataDirAclHardening" -Passed $false -Detail "DataDir does not exist: $DataDir"
}

# 3. Uploads dir no-execute policy (product: <DataDir>\Uploads, portable: <DataDir>\uploads)
$UploadsCandidates = @((Join-Path $DataDir "Uploads"), (Join-Path $DataDir "uploads"))
$UploadsDir = $UploadsCandidates | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
if ($UploadsDir) {
    $UploadAcl = Get-Acl -LiteralPath $UploadsDir
    $DenyExec = $UploadAcl.Access | Where-Object {
        $_.AccessControlType -eq "Deny" -and ($_.FileSystemRights -match "ExecuteFile")
    }
    Add-CheckResult -Item "UploadsNoExecutePolicy" `
        -Passed ($null -ne $DenyExec) `
        -Detail $(if ($null -ne $DenyExec) { "Deny ExecuteFile present on $UploadsDir" } else { "Missing Deny ExecuteFile ACL on $UploadsDir" })
} else {
    Add-CheckResult -Item "UploadsNoExecutePolicy" -Passed $true -Detail "Uploads dir not created yet (lazy creation)"
}

# 4. Backup directory (product: <DataDir>\Backup, portable: <DataDir>\backups)
$BackupCandidates = @((Join-Path $DataDir "Backup"), (Join-Path $DataDir "backups"))
$BackupDir = $BackupCandidates | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
Add-CheckResult -Item "UpgradeBackupDirectory" `
    -Passed ($null -ne $BackupDir) `
    -Detail $(if ($BackupDir) { "Backup dir: $BackupDir" } else { "No backup dir under $DataDir" })

# 5. Backend health probe (GET /health -> {"status":"ok"})
try {
    $HealthResp = Invoke-RestMethod -Uri "http://127.0.0.1:$ApiPort/health" -Method Get -TimeoutSec 10
    Add-CheckResult -Item "ServiceHealthEndpoint" `
        -Passed ($HealthResp.status -eq "ok") `
        -Detail "GET /health status=$($HealthResp.status) version=$($HealthResp.version)"
} catch {
    Add-CheckResult -Item "ServiceHealthEndpoint" `
        -Passed $false `
        -Detail "Health probe failed: $($_.Exception.Message)"
}

# 6. No duplicate backend process (single-instance / zombie check)
$BackendProcs = @(Get-Process -Name "AIMS-Backend" -ErrorAction SilentlyContinue)
Add-CheckResult -Item "NoDuplicateBackendProcess" `
    -Passed ($BackendProcs.Count -le 1) `
    -Detail "AIMS-Backend process count: $($BackendProcs.Count)"

# Summary + JSON report
$FailedCount = ($Results | Where-Object { -not $_.Passed }).Count
$Summary = [PSCustomObject]@{
    Version     = "AIMS Stage F acceptance"
    MachineName = $env:COMPUTERNAME
    OSVersion   = [System.Environment]::OSVersion.VersionString
    AppDir      = $AppDir
    DataDir     = $DataDir
    ApiPort     = $ApiPort
    TotalChecks = $Results.Count
    FailedCount = $FailedCount
    OverallPass = ($FailedCount -eq 0)
    Checks      = $Results
}

$ReportDir = Split-Path -Parent $ReportOut
if ($ReportDir -and -not (Test-Path -LiteralPath $ReportDir)) {
    New-Item -ItemType Directory -Path $ReportDir -Force | Out-Null
}
$Summary | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $ReportOut -Encoding UTF8

Write-Host "`nAcceptance report saved: $ReportOut (failed: $FailedCount)" -ForegroundColor Cyan
if ($FailedCount -gt 0) {
    exit 1
}
exit 0
