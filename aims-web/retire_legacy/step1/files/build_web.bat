@echo off
REM ============================================================================
REM  AIMS - build the web UI (aims-web -> web_dist\) for the simple build scripts.
REM  Called by build_exe.bat / build_onefile.bat / BUILD_SIMPLE.bat. Returns errorlevel 1 on failure.
REM  Needs Node.js 20+ on the BUILD machine only (target machines just get static files).
REM  Set AIMS_SKIP_WEB_BUILD=1 to reuse an existing web_dist\ (e.g. built in CI) without Node.
REM  Keep this file pure ASCII: cmd.exe reads it with the OEM code page (GBK on Chinese Windows).
REM ============================================================================
setlocal
cd /d "%~dp0"

if "%AIMS_SKIP_WEB_BUILD%"=="1" (
    if exist web_dist\index.html (
        echo [web] AIMS_SKIP_WEB_BUILD=1 - reusing existing web_dist\
        endlocal & exit /b 0
    )
    echo [ERROR] AIMS_SKIP_WEB_BUILD=1 but web_dist\index.html does not exist.
    endlocal & exit /b 1
)

if not exist aims-web\package.json (
    echo [ERROR] aims-web\package.json not found - run this from the project folder.
    endlocal & exit /b 1
)

where npm.cmd >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Node.js / npm not found in PATH.
    echo         Install Node.js 20 LTS from https://nodejs.org/ and re-run,
    echo         or copy a prebuilt web_dist\ here and set AIMS_SKIP_WEB_BUILD=1.
    endlocal & exit /b 1
)

pushd aims-web
if exist package-lock.json (
    echo [web] npm ci ...
    call npm.cmd ci --no-audit --no-fund
) else (
    echo [web] package-lock.json missing - running npm install ^(commit the generated lock file^)
    call npm.cmd install --no-audit --no-fund
)
if errorlevel 1 (
    popd
    echo [ERROR] npm install failed
    endlocal & exit /b 1
)
echo [web] npm run build ...
call npm.cmd run build
if errorlevel 1 (
    popd
    echo [ERROR] web build failed - see the errors above
    endlocal & exit /b 1
)
popd

if not exist web_dist\index.html (
    echo [ERROR] web build finished but web_dist\index.html is missing
    endlocal & exit /b 1
)
echo [web] OK: web_dist\
endlocal & exit /b 0
