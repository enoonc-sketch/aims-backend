#Requires -Version 5.1
<#
.SYNOPSIS
    AIMS C++ build: build the single-process app, stage it with windeployqt,
    and compile the Inno installer (cpp/installer/AIMS-Qt.iss).

.DESCRIPTION
    Steps (run on Windows, MSVC 2022 + vcpkg + Qt 6.8 LTS + Inno Setup 6):
      1. cmake configure + build (unless -SkipBuild) with the vcpkg
         toolchain in manifest mode (cpp/vcpkg.json — NOT modified).
      2. Stage: copy build\Release\AIMS.exe + the vcpkg runtime DLLs CMake
         already placed next to it into installer_output\qt-staging\.
      3. windeployqt: collect the Qt runtime (Widgets/Network/Charts,
         platforms/imageformats plugins) into the staging dir.
      4. Verify: onnxruntime.dll must be present (the L3 scorer links it;
         a missing DLL means the app does not start at all). Qt6Core.dll
         must be present (windeployqt sanity check).
      5. ISCC.exe compiles cpp/installer/AIMS-Qt.iss ->
         installer_output\AIMS-Qt-<version>-x64-Setup.exe.

    Local LLM (llama.cpp) is NOT bundled yet: the backend dlopens the
    llama runtime at runtime (AIMS_LLAMA_LIB) and degrades gracefully
    without it (local chat/embedding unavailable, everything else works).
    Pass -LlamaDir <dir with llama DLLs> to copy them into staging when a
    llama.cpp Windows build is available; otherwise a warning is printed
    and the installer is still produced. Resolving the Windows llama
    runtime is a stage-7 packaging item (see stage 6 report §6).

    This script has NOT been run on Windows yet (Linux sandbox has no
    windeployqt/Inno); the CI workflow cpp-stage6-windows.yml runs it.
#>
param(
    [string]$Configuration = "Release",
    [string]$BuildDir = "cpp\build",
    [string]$QtDir = $env:Qt6_DIR,
    [string]$Windeployqt = "",
    [string]$IsccPath = "",
    [string]$LlamaDir = "",
    [string]$AppVersion = "0.1.0",
    [switch]$SkipBuild
)

$ErrorActionPreference = "Stop"
$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$Staging = Join-Path $RepoRoot "installer_output\qt-staging"
$OutputDir = Join-Path $RepoRoot "installer_output"

if (-not $SkipBuild) {
    $toolchain = Join-Path $env:VCPKG_INSTALLATION_ROOT "scripts\buildsystems\vcpkg.cmake"
    if (-not (Test-Path $toolchain)) { throw "vcpkg toolchain not found: $toolchain (set VCPKG_INSTALLATION_ROOT)" }
    if (-not $QtDir) { throw "Qt6_DIR is not set (aqtinstall step in CI sets it)" }
    cmake -S "$RepoRoot\cpp" -B "$RepoRoot\$BuildDir" `
        -DCMAKE_TOOLCHAIN_FILE="$toolchain" `
        -DCMAKE_BUILD_TYPE=$Configuration `
        "-DQt6_DIR=$QtDir"
    if ($LASTEXITCODE -ne 0) { throw "cmake configure failed" }
    cmake --build "$RepoRoot\$BuildDir" --config $Configuration -j 4
    if ($LASTEXITCODE -ne 0) { throw "cmake build failed" }
}

$exe = Join-Path $RepoRoot "$BuildDir\$Configuration\AIMS.exe"
if (-not $exe) { $exe = Join-Path $RepoRoot "$BuildDir\app\$Configuration\AIMS.exe" }
if (-not (Test-Path $exe)) { throw "AIMS.exe not found under $BuildDir (tried $exe)" }

if (Test-Path $Staging) { Remove-Item $Staging -Recurse -Force }
New-Item -ItemType Directory -Force -Path $Staging | Out-Null
$buildOutDir = Split-Path $exe -Parent
Copy-Item (Join-Path $buildOutDir "AIMS.exe") $Staging
Copy-Item (Join-Path $buildOutDir "*.dll") $Staging -ErrorAction SilentlyContinue
Write-Host "Staged AIMS.exe + $((Get-ChildItem $Staging -Filter *.dll).Count) DLLs from $buildOutDir"

if (-not $Windeployqt) {
    # Qt6_DIR = <qt>\6.8.3\msvc2022_64\lib\cmake\Qt6 -> windeployqt is in <qt>\6.8.3\msvc2022_64\bin
    $qtBin = Join-Path (Split-Path (Split-Path (Split-Path $QtDir -Parent) -Parent) -Parent) "bin\windeployqt.exe"
    if (Test-Path $qtBin) { $Windeployqt = $qtBin }
}
if (-not $Windeployqt -or -not (Test-Path $Windeployqt)) { throw "windeployqt.exe not found (set -Windeployqt or Qt6_DIR)" }
& $Windeployqt --release --no-translations --no-system-d3d-compiler --no-opengl-sw (Join-Path $Staging "AIMS.exe")
if ($LASTEXITCODE -ne 0) { throw "windeployqt failed" }

if (-not (Test-Path (Join-Path $Staging "Qt6Core.dll"))) { throw "windeployqt did not produce Qt6Core.dll" }
if (-not (Test-Path (Join-Path $Staging "onnxruntime.dll"))) {
    throw "onnxruntime.dll missing from staging (vcpkg runtime DLLs must sit next to AIMS.exe)"
}
if ($LlamaDir -and (Test-Path $LlamaDir)) {
    Copy-Item (Join-Path $LlamaDir "*.dll") $Staging -ErrorAction SilentlyContinue
    Write-Host "Copied llama.cpp DLLs from $LlamaDir"
} else {
    Write-Warning "No llama.cpp runtime staged (-LlamaDir not given): local LLM chat/embedding will be unavailable until the llama DLLs are added (stage-7 item)."
}

if (-not $IsccPath) {
    $candidates = @("C:\Program Files (x86)\Inno Setup 6\ISCC.exe", "C:\Program Files\Inno Setup 6\ISCC.exe")
    foreach ($c in $candidates) { if (Test-Path $c) { $IsccPath = $c; break } }
    if (-not $IsccPath) { $isccCmd = Get-Command ISCC.exe -ErrorAction SilentlyContinue; if ($isccCmd) { $IsccPath = $isccCmd.Source } }
}
if (-not $IsccPath -or -not (Test-Path $IsccPath)) { throw "ISCC.exe not found (install Inno Setup 6 or set -IsccPath)" }
& $IsccPath "/DAppVersion=$AppVersion" (Join-Path $RepoRoot "cpp\installer\AIMS-Qt.iss")
if ($LASTEXITCODE -ne 0) { throw "ISCC failed" }

$installer = Join-Path $OutputDir "AIMS-Qt-$AppVersion-x64-Setup.exe"
if (-not (Test-Path $installer)) { throw "installer not produced: $installer" }
Write-Host "OK: $installer"
