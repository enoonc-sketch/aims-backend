@echo off
chcp 65001 >nul
cd /d "%~dp0"
rem Debug mode: the backend EXE is a Windows GUI-subsystem program (no console in release builds),
rem so with AIMS_DEBUG_CONSOLE=1 it attaches to this window (AttachConsole) and prints its log here.
set AIMS_DEBUG_CONSOLE=1
echo Running AIMS-Backend.exe in DEBUG mode (console attached)...
echo.
if not exist "AIMS-Backend.exe" (
  if exist "dist\AIMS-Backend\AIMS-Backend.exe" (
    cd dist\AIMS-Backend
  ) else if exist "dist\AIMS-Backend.exe" (
    cd dist
  ) else (
    echo AIMS-Backend.exe not found. Build first with build_exe.bat
    pause
    exit /b 1
  )
)
AIMS-Backend.exe
echo.
echo Exit code: %ERRORLEVEL%
if exist aims_crash.log (
  echo ---- aims_crash.log ----
  type aims_crash.log
)
pause
