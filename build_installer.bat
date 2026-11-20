@echo off
REM ============================================================================
REM  AIMS Backend - build the installer locally (Windows)
REM    1) calls build_exe.bat  -> dist\AIMS-Backend
REM    2) compiles installer\AIMS-Backend.iss with Inno Setup's ISCC.exe
REM       -> installer_output\AIMS-Backend-Setup.exe
REM  Needs Inno Setup 6 (https://jrsoftware.org/isdl.php  or:  winget install JRSoftware.InnoSetup).
REM  ISCC.exe is looked for in: %AIMS_ISCC%, PATH, Program Files, %LOCALAPPDATA%\Programs
REM  (per-user installs such as winget's), and the registry.
REM  Keep this file pure ASCII: cmd.exe reads it with the OEM code page (GBK on Chinese Windows),
REM  and UTF-8 bytes can turn into ^ or | characters that silently eat the next command.
REM ============================================================================
cd /d "%~dp0"
call "%~dp0build_exe.bat"
if not exist "dist\AIMS-Backend\AIMS-Backend.exe" (
    echo [ERROR] dist\AIMS-Backend\AIMS-Backend.exe not found, build_exe.bat failed?
    pause
    exit /b 1
)

set "ISCC="
if defined AIMS_ISCC if exist "%AIMS_ISCC%" set "ISCC=%AIMS_ISCC%"
if not defined ISCC for /f "delims=" %%I in ('where ISCC.exe 2^>nul') do if not defined ISCC set "ISCC=%%I"
if not defined ISCC if exist "%ProgramFiles(x86)%\Inno Setup 6\ISCC.exe" set "ISCC=%ProgramFiles(x86)%\Inno Setup 6\ISCC.exe"
if not defined ISCC if exist "%ProgramFiles%\Inno Setup 6\ISCC.exe" set "ISCC=%ProgramFiles%\Inno Setup 6\ISCC.exe"
if not defined ISCC if exist "%LOCALAPPDATA%\Programs\Inno Setup 6\ISCC.exe" set "ISCC=%LOCALAPPDATA%\Programs\Inno Setup 6\ISCC.exe"
if not defined ISCC call :FIND_ISCC_REG "HKLM\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\Inno Setup 6_is1"
if not defined ISCC call :FIND_ISCC_REG "HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Inno Setup 6_is1"
if not defined ISCC call :FIND_ISCC_REG "HKCU\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Inno Setup 6_is1"
if not defined ISCC (
    echo [ERROR] Inno Setup 6 ^(ISCC.exe^) not found.
    echo   Searched: %%AIMS_ISCC%%, PATH, Program Files, %%LOCALAPPDATA%%\Programs, the registry.
    echo   Install it from https://jrsoftware.org/isdl.php  or:  winget install JRSoftware.InnoSetup
    echo   Already installed somewhere else? set AIMS_ISCC=full\path\to\ISCC.exe and run this again.
    pause
    exit /b 1
)
echo Building installer with "%ISCC%" ...
"%ISCC%" "%~dp0installer\AIMS-Backend.iss"
if errorlevel 1 (
    echo [ERROR] ISCC failed. Scroll up to the first "Error on line N" message:
    echo   - "Source file ... does not exist"  : dist\AIMS-Backend was not built, run build_exe.bat first.
    echo   - an invalid [Setup] directive value: Inno Setup is older than 6.0, please upgrade it.
    pause
    exit /b 1
)
echo.
echo ============================================================
echo  INSTALLER OK
echo  installer_output\AIMS-Backend-Setup.exe
echo ============================================================
pause
exit /b 0

:FIND_ISCC_REG
for /f "tokens=2,*" %%A in ('reg query %1 /v InstallLocation 2^>nul ^| findstr /i InstallLocation') do if exist "%%B\ISCC.exe" set "ISCC=%%B\ISCC.exe"
exit /b 0
