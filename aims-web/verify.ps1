<#
.SYNOPSIS
    一键验证新前端 + 下线旧版的全部步骤，按顺序执行，第一个失败就停下，所有输出写进日志。
.DESCRIPTION
    把 aims-web 放在仓库根目录下，在仓库根目录运行：
        .\aims-web\verify.ps1                 # 1.1 状态：应用 step1 → 前端 → 后端测试
        .\aims-web\verify.ps1 -Step2          # 再应用 step2（1.2 删除）并重跑
        .\aims-web\verify.ps1 -Build          # 额外跑 build_x64.ps1 打安装包
        .\aims-web\verify.ps1 -E2E -User admin -Password <密码>   # 额外起后端跑端到端测试
    出错时把 aims-web\verify-logs\ 里最新的日志文件发出来即可。
#>
[CmdletBinding()]
param(
    [switch]$Step2,
    [switch]$Build,
    [switch]$E2E,
    [string]$User = 'admin',
    [string]$Password = '',
    [int]$Port = 8000,
    [switch]$SkipApply      # 已经手动应用过补丁时用
)
$ErrorActionPreference = 'Stop'
$web  = $PSScriptRoot
$repo = (Resolve-Path (Join-Path $web '..')).Path
$logDir = Join-Path $web 'verify-logs'
New-Item -ItemType Directory -Path $logDir -Force | Out-Null
$log = Join-Path $logDir ("verify-{0}.log" -f (Get-Date -Format 'yyyyMMdd-HHmmss'))
Start-Transcript -Path $log -Force | Out-Null
$started = Get-Date
$results = [System.Collections.Generic.List[object]]::new()

function Step([string]$name, [scriptblock]$body) {
    Write-Host ""
    Write-Host ("=" * 70) -ForegroundColor Cyan
    Write-Host "  $name" -ForegroundColor Cyan
    Write-Host ("=" * 70) -ForegroundColor Cyan
    $t0 = Get-Date
    try {
        & $body
        if ($LASTEXITCODE -and $LASTEXITCODE -ne 0) { throw "退出码 $LASTEXITCODE" }
        $results.Add([pscustomobject]@{ 步骤 = $name; 结果 = 'OK'; 秒 = [int]((Get-Date) - $t0).TotalSeconds })
    } catch {
        $results.Add([pscustomobject]@{ 步骤 = $name; 结果 = 'FAIL'; 秒 = [int]((Get-Date) - $t0).TotalSeconds })
        Write-Host "`n[FAIL] $name：$($_.Exception.Message)" -ForegroundColor Red
        Summary
        Write-Host "`n把这个日志发出来：$log" -ForegroundColor Yellow
        Stop-Transcript | Out-Null
        exit 1
    }
}
function Summary {
    Write-Host "`n----------------------------- 汇总 -----------------------------"
    $results | Format-Table -AutoSize | Out-String | Write-Host
    Write-Host ("总用时 {0:N0} 秒" -f ((Get-Date) - $started).TotalSeconds)
}
function Npm([string[]]$a) {
    $npm = (Get-Command npm.cmd -ErrorAction SilentlyContinue).Source
    if (-not $npm) { $npm = 'npm' }
    & $npm @a
    if ($LASTEXITCODE -ne 0) { throw "npm $($a -join ' ') 失败（退出码 $LASTEXITCODE）" }
}
function Py { if (Get-Command py -ErrorAction SilentlyContinue) { 'py' } else { 'python' } }

Write-Host "仓库：$repo"
Write-Host "日志：$log"

Step '环境' {
    if (-not (Test-Path (Join-Path $repo 'app\main.py'))) { throw "没找到 app\main.py：aims-web 要放在仓库根目录下" }
    $nv = (& node --version) 2>$null
    if (-not $nv) { throw "没有 Node.js（需要 20+）" }
    Write-Host "Node $nv / npm $(& npm.cmd --version)"
    & (Py) --version
    if (Test-Path (Join-Path $repo '.git')) { git -C $repo status --short | Select-Object -First 20 | Write-Host }
}

if (-not $SkipApply) {
    Step '应用 step1（1.1：/ui → 新前端，旧版可回退）' {
        Copy-Item -Recurse -Force (Join-Path $web 'retire_legacy\step1\files\*') $repo
        Write-Host "已覆盖 $((Get-ChildItem (Join-Path $web 'retire_legacy\step1\files') -Recurse -File).Count) 个文件"
    }
}

Push-Location $web
try {
    Step '前端：安装依赖' { if (Test-Path 'package-lock.json') { Npm @('ci', '--no-audit', '--no-fund') } else { Npm @('install', '--no-audit', '--no-fund') } }
    Step '前端：类型检查（vue-tsc）' { Npm @('run', 'typecheck') }
    Step '前端：单元测试（vitest）' { Npm @('test') }
    Step '前端：构建 → web_dist' {
        Npm @('run', 'build')
        if (-not (Test-Path (Join-Path $repo 'web_dist\index.html'))) { throw "web_dist\index.html 没生成" }
        Write-Host ("web_dist {0:N1} MB" -f ((Get-ChildItem (Join-Path $repo 'web_dist') -Recurse -File | Measure-Object Length -Sum).Sum / 1MB))
    }
} finally { Pop-Location }

Push-Location $repo
try {
    Step '接口覆盖检查' { & (Py) (Join-Path $web 'tools\coverage.py') }
    Step '后端测试（pytest，1.1）' { & (Py) -m pytest -q -x --no-header -p no:cacheprovider }

    if ($Step2) {
        Step '应用 step2（1.2：删除旧版）' {
            & (Join-Path $web 'retire_legacy\step2\apply_step2.ps1') -Apply -Force
        }
        Step '前端：重新构建（1.2）' { Push-Location $web; try { Npm @('run', 'build') } finally { Pop-Location } }
        Step '后端测试（pytest，1.2）' { & (Py) -m pytest -q -x --no-header -p no:cacheprovider }
    }

    if ($Build) {
        Step '打安装包（build_x64.ps1）' { & (Join-Path $repo 'build\build_x64.ps1') }
    }

    if ($E2E) {
        if (-not $Password) { throw "-E2E 需要 -Password（一个已改过密码的管理员）" }
        $proc = $null
        Step "启动后端（127.0.0.1:$Port）" {
            $env:AIMS_E2E_URL = "http://127.0.0.1:$Port/app/"
            $env:AIMS_E2E_USER = $User
            $env:AIMS_E2E_PASS = $Password
            $script:proc = Start-Process -FilePath (Py) -ArgumentList @('-m', 'uvicorn', 'app.main:app', '--host', '127.0.0.1', '--port', "$Port") `
                -WorkingDirectory $repo -PassThru -NoNewWindow -RedirectStandardOutput (Join-Path $logDir 'backend.out.log') -RedirectStandardError (Join-Path $logDir 'backend.err.log')
            $ok = $false
            foreach ($i in 1..60) { try { if ((Invoke-WebRequest "http://127.0.0.1:$Port/health" -UseBasicParsing -TimeoutSec 2).StatusCode -eq 200) { $ok = $true; break } } catch {}; Start-Sleep 1 }
            if (-not $ok) { Get-Content (Join-Path $logDir 'backend.err.log') -Tail 60 | Write-Host; throw "后端 60 秒内没起来" }
            $r = Invoke-WebRequest "http://127.0.0.1:$Port/ui" -UseBasicParsing -TimeoutSec 5
            if ($r.Content -notmatch '<div id="app">') { throw "/ui 没有返回新前端" }
        }
        try {
            Push-Location $web
            Step '端到端：安装浏览器' { Npm @('run', 'e2e:install') }
            Step '端到端测试（Playwright）' { Npm @('run', 'e2e') }
        } finally {
            Pop-Location
            if ($script:proc -and -not $script:proc.HasExited) { Stop-Process -Id $script:proc.Id -Force }
        }
    }
} finally { Pop-Location }

Summary
Write-Host "`n全部通过。日志：$log" -ForegroundColor Green
Stop-Transcript | Out-Null
