<#
.SYNOPSIS
    本机打 AIMS 客户端安装包（Tauri）。
.EXAMPLE
    .\build-client.ps1             # 当前系统的桌面安装包（Windows：exe + msi）
    .\build-client.ps1 -Android    # 安卓 APK（需要 Android Studio / SDK / NDK、JDK 17）
    .\build-client.ps1 -Dev        # 开发模式：热更新调试
    .\build-client.ps1 -AllowUnsigned  # 没配签名密钥时本地试装（装出的客户端不能自动更新）
    .\build-client.ps1 -AllowUnsigned  # 没配签名密钥时本地试装（装出的客户端不能自动更新）
#>
[CmdletBinding()]
param([switch]$Android, [switch]$Dev, [switch]$AllowUnsigned)
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
function Need($cmd, $hint) { if (-not (Get-Command $cmd -ErrorAction SilentlyContinue)) { throw "缺少 $cmd：$hint" } }
Need node 'Node.js 20+  https://nodejs.org/'
Need cargo 'Rust  https://rustup.rs/ （Windows 还需要 Visual Studio Build Tools 的"使用 C++ 的桌面开发"）'
$npm = (Get-Command npm.cmd -ErrorAction SilentlyContinue).Source; if (-not $npm) { $npm = 'npm' }
if (Test-Path package-lock.json) { & $npm ci --no-audit --no-fund } else { & $npm install --no-audit --no-fund }
if ($LASTEXITCODE) { throw 'npm 安装失败' }

if ($Android) {
    if (-not $env:ANDROID_HOME) { throw '没有 ANDROID_HOME：装 Android Studio，并在 SDK Manager 里装 NDK' }
    if (-not $env:NDK_HOME) {
        $ndk = Get-ChildItem (Join-Path $env:ANDROID_HOME 'ndk') -Directory -ErrorAction SilentlyContinue | Sort-Object Name -Descending | Select-Object -First 1
        if (-not $ndk) { throw '没找到 NDK：在 Android Studio › SDK Manager › SDK Tools 里勾选 NDK' }
        $env:NDK_HOME = $ndk.FullName
    }
    rustup target add aarch64-linux-android armv7-linux-androideabi x86_64-linux-android i686-linux-android
    if (-not (Test-Path 'src-tauri\gen\android')) { & $npm run android:init; if ($LASTEXITCODE) { throw 'android init 失败' } }
    node scripts/android-cleartext.mjs
    if ($Dev) { & $npm run android:dev } else { & $npm run android:build }
    if ($LASTEXITCODE) { throw '安卓构建失败' }
    Get-ChildItem 'src-tauri\gen\android\app\build\outputs' -Recurse -Include *.apk, *.aab | ForEach-Object { Write-Host "产物：$($_.FullName)" -ForegroundColor Green }
    exit 0
}

if ($Dev) { & $npm run app:dev; exit $LASTEXITCODE }
$chk = @('scripts/check-release.mjs'); if ($AllowUnsigned) { $chk += '--allow-unsigned' }
node @chk; if ($LASTEXITCODE) { throw '发版前检查未通过（见上方提示）' }
& $npm run typecheck; if ($LASTEXITCODE) { throw '类型检查失败' }
& $npm test; if ($LASTEXITCODE) { throw '单元测试失败' }
& $npm run app:build; if ($LASTEXITCODE) { throw '客户端构建失败' }
Get-ChildItem 'src-tauri\target\release\bundle' -Recurse -Include *.exe, *.msi, *.dmg, *.deb, *.rpm, *.AppImage |
    ForEach-Object { Write-Host "产物：$($_.FullName)  ($([math]::Round($_.Length / 1MB, 1)) MB)" -ForegroundColor Green }
