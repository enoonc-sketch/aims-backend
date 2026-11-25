#Requires -Version 5.1
<#
.SYNOPSIS
    AIMS C++ build: build the single-process app, stage it with windeployqt,
    and compile the Inno installer (cpp/installer/AIMS-Qt.iss).

.DESCRIPTION
    Steps (run on Windows, MSVC 2022 + vcpkg + Qt 6.8 LTS + Inno Setup 6):
      1. cmake configure + build (unless -SkipBuild) with the vcpkg
         toolchain in manifest mode (cpp/vcpkg.json — NOT modified).
         NOTE: while microsoft/onnxruntime returns 404 upstream, this
         in-script build path still fails at manifest install — CI avoids
         it with -SkipBuild and configures via the workflow instead (classic
         vcpkg install + NuGet onnxruntime, see cpp-stage6-windows.yml).
      2. Stage: copy build\Release\AIMS.exe + the vcpkg runtime DLLs CMake
         already placed next to it into installer_output\qt-staging\.
      3. windeployqt: collect the Qt runtime (Widgets/Network/Charts,
         platforms/imageformats plugins) into the staging dir.
      4. Verify: onnxruntime.dll must be present (the L3 scorer links it;
         a missing DLL means the app does not start at all). Qt6Core.dll
         must be present (windeployqt sanity check).
      5. ISCC.exe compiles cpp/installer/AIMS-Qt.iss ->
         installer_output\AIMS-Qt-<version>-x64-Setup.exe.

    Local LLM (llama.cpp) — decision 2026-11-25 (was a stage-7 open item):
    the installer BUNDLES the official llama.cpp Windows CPU release
    binaries by default: package-windows.ps1 downloads
    llama-<release>-bin-win-cpu-x64.zip from github.com/ggerganov/llama.cpp
    (pinned release, see -LlamaRelease; verified 2026-11-25: b12686 ships
    llama.dll + ggml.dll/ggml-base.dll/ggml-cpu.dll + libomp.dll) and
    stages the DLLs next to AIMS.exe, where the backend finds llama.dll
    (see llm_engine.cpp find_llama_lib). Only the DLLs are staged:
    llama-server.exe / llama-cli.exe are NOT bundled — the backend dlopens
    llama.dll directly and never shells out to llama-server. Pass
    -LlamaDir <dir with llama DLLs> to use a local copy instead, or
    -NoLlama to skip bundling (installer still builds; local chat/embedding
    stays unavailable until the DLLs are added). A failed download FAILS
    the packaging step instead of warning and continuing — a silent
    missing runtime used to be the default, and it shipped broken local LLM.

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
    [string]$LlamaRelease = "b12686",
    [string]$AppVersion = "0.1.0",
    [switch]$SkipBuild,
    [switch]$NoLlama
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
if (-not (Test-Path $exe)) { $exe = Join-Path $RepoRoot "$BuildDir\app\$Configuration\AIMS.exe" }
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
    # Explicit local copy wins over the download.
    Copy-Item (Join-Path $LlamaDir "*.dll") $Staging -ErrorAction SilentlyContinue
    Write-Host "Copied llama.cpp DLLs from $LlamaDir"
} elseif ($NoLlama) {
    Write-Warning "llama.cpp runtime NOT staged (-NoLlama): local LLM chat/embedding will be unavailable until the llama DLLs are added."
} else {
    # Default: fetch the official llama.cpp Windows CPU release binaries.
    # The zip (~25 MB) is cached under installer_output so re-runs do not
    # re-download; delete the zip to force a fresh download.
    $llamaZip = Join-Path $OutputDir "llama-$LlamaRelease-bin-win-cpu-x64.zip"
    $llamaExtract = Join-Path $OutputDir "llama-$LlamaRelease"
    if (-not (Test-Path $llamaZip)) {
        $llamaUrl = "https://github.com/ggerganov/llama.cpp/releases/download/$LlamaRelease/llama-$LlamaRelease-bin-win-cpu-x64.zip"
        Write-Host "Downloading llama.cpp $LlamaRelease ..."
        Invoke-WebRequest -Uri $llamaUrl -OutFile $llamaZip -UseBasicParsing
    }
    if (Test-Path $llamaExtract) { Remove-Item $llamaExtract -Recurse -Force }
    Expand-Archive -Path $llamaZip -DestinationPath $llamaExtract -Force
    foreach ($dll in @("llama.dll", "ggml.dll", "ggml-base.dll", "ggml-cpu.dll", "libomp.dll")) {
        $src = Join-Path $llamaExtract $dll
        if (Test-Path $src) { Copy-Item $src $Staging }
    }
    # ggml also ships per-arch CPU DLLs (ggml-cpu-haswell.dll, ...);
    # llama.dll loads the one matching the host CPU, so stage them all.
    Copy-Item (Join-Path $llamaExtract "ggml-cpu-*.dll") $Staging -ErrorAction SilentlyContinue
    if (-not (Test-Path (Join-Path $Staging "llama.dll"))) {
        throw "llama.dll missing after staging llama.cpp $LlamaRelease (checked $llamaExtract)"
    }
    Write-Host "Staged llama.cpp $LlamaRelease DLLs (llama.dll + ggml/libomp)"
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
