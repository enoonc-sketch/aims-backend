<#
.SYNOPSIS
    下线旧版前端 · 第 2 步（1.2.0）：删除 frontend.html 及相关文件，覆盖修改过的文件。
.DESCRIPTION
    前提：已经应用过 step1，并且新前端在现场稳定运行过一个周期。
    1. 检查：仓库是干净的 git 工作区（便于回退）、step1 已应用
    2. 删除 DELETE.txt 里列出的文件
    3. 用 files\ 覆盖修改过的文件
    4. 扫描残留引用，有就报出来
    默认只预览，加 -Apply 才真的执行。回退：git checkout -- . ; git clean -fd（或切回 1.1 分支）
.EXAMPLE
    .\apply_step2.ps1            # 预览
    .\apply_step2.ps1 -Apply     # 执行
#>
[CmdletBinding()]
param([switch]$Apply, [switch]$Force)
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$repo = (Resolve-Path (Join-Path $here '..\..\..')).Path   # aims-web\retire_legacy\step2 → 仓库根
Write-Host "仓库：$repo"

# ---- 前置检查 ----
if (-not (Test-Path (Join-Path $repo 'app\main.py'))) { throw "没找到 app\main.py：请把 aims-web 放在仓库根目录下再运行" }
$main = Get-Content (Join-Path $repo 'app\main.py') -Raw -Encoding UTF8
if ($main -notmatch 'WEB_DIST') { throw "app\main.py 里没有 WEB_DIST：请先应用 step1（1.1）" }
if ((Get-Command git -ErrorAction SilentlyContinue) -and (Test-Path (Join-Path $repo '.git'))) {
    $dirty = git -C $repo status --porcelain
    if ($dirty -and -not $Force) { throw "git 工作区有未提交改动，先提交或 stash（或加 -Force）。这样出问题可以一键回退。" }
} elseif (-not $Force) {
    Write-Host "  ! 不是 git 仓库：执行前请自行备份整个目录（或加 -Force 继续）" -ForegroundColor Yellow
    if ($Apply) { throw "已中止" }
}

# ---- 删除 ----
$dels = Get-Content (Join-Path $here 'DELETE.txt') -Encoding UTF8 | Where-Object { $_.Trim() }
Write-Host "`n将删除 $($dels.Count) 个文件：" -ForegroundColor Cyan
foreach ($d in $dels) {
    $p = Join-Path $repo $d
    $mark = if (Test-Path $p) { '删除' } else { '（已不存在）' }
    Write-Host ("  {0,-8} {1}" -f $mark, $d)
    if ($Apply -and (Test-Path $p)) { Remove-Item -LiteralPath $p -Force }
}

# ---- 覆盖 ----
$src = Join-Path $here 'files'
$files = Get-ChildItem -LiteralPath $src -Recurse -File
Write-Host "`n将覆盖 $($files.Count) 个文件：" -ForegroundColor Cyan
foreach ($f in $files) {
    $rel = $f.FullName.Substring($src.Length + 1)
    $dst = Join-Path $repo $rel
    $mark = if (Test-Path $dst) { '修改' } else { '新增' }
    Write-Host ("  {0,-8} {1}" -f $mark, $rel)
    if ($Apply) {
        New-Item -ItemType Directory -Path (Split-Path $dst) -Force | Out-Null
        Copy-Item -LiteralPath $f.FullName -Destination $dst -Force
    }
}

if (-not $Apply) { Write-Host "`n以上为预览。确认后加 -Apply 执行。" -ForegroundColor Yellow; exit 0 }

# ---- 残留扫描 ----
Write-Host "`n扫描残留引用 ..." -ForegroundColor Cyan
$pattern = 'frontend\.html|FRONTEND_PATH|AIMS_LEGACY_UI|serve_legacy_ui|xlsx\.full\.min|chart\.umd\.min|chartjs-adapter-date-fns\.bundle'
$hits = Get-ChildItem -LiteralPath $repo -Recurse -File -Include *.py, *.ps1, *.iss, *.spec, *.bat, *.sh, *.yml, Dockerfile |
        Where-Object { $_.FullName -notmatch '\\(node_modules|\.git|\.venv|dist|web_dist|aims-web\\retire_legacy)\\' } |
        Select-String -Pattern $pattern
# 允许的残留：安装包里"升级时清理旧文件"的 [InstallDelete] 条目、构建脚本里防止旧文件被带回的检查
$allowed = $hits | Where-Object {
    ($_.Path -match 'AIMS\.iss$'      -and $_.Line -match '^Type: files') -or
    ($_.Path -match 'build_x64\.ps1$' -and $_.Line -match 'frontend\.html') -or
    ($_.Path -match 'install\.sh$'    -and $_.Line -match 'rm -f') -or
    ($_.Path -match 'test_web_ui\.py$')
}
$bad = $hits | Where-Object { $allowed -notcontains $_ }
if ($bad) {
    Write-Host "  仍有引用（请逐个确认）：" -ForegroundColor Yellow
    $bad | ForEach-Object { Write-Host ("    {0}:{1}  {2}" -f $_.Path.Substring($repo.Length + 1), $_.LineNumber, $_.Line.Trim()) }
} else {
    Write-Host "  没有残留（只剩升级清理用的条目）" -ForegroundColor Green
}
Write-Host "`n下一步：pytest -q ; cd aims-web ; npm test ; npm run build ; cd .. ; .\build\build_x64.ps1" -ForegroundColor Green
