@echo off
setlocal
cd /d "%~dp0"
set "LOG=%~dp0build.log"
echo AIMS single-entry build > "%LOG%"
echo Date: %DATE% %TIME% >> "%LOG%"
echo ============================================================
echo  AIMS Backend - single entry build (SQLite EXE, onedir)
echo  Log: build.log
echo ============================================================

rem ---- 1. pick Python 3.12 / 3.11 / 3.10 (NOT 3.13+) ----
set "PYCMD="
for %%V in (3.12 3.11 3.10) do (
  if not defined PYCMD (
    py -%%V --version >nul 2>&1
    if not errorlevel 1 set "PYCMD=py -%%V"
  )
)
if not defined PYCMD (
  echo ERROR: need Python 3.10-3.12 via the py launcher. 3.13/3.14 are not supported.
  goto :FAIL
)
echo [1/5] Python: %PYCMD%
%PYCMD% --version >> "%LOG%" 2>&1

rem ---- 2. venv + dependencies ----
if not exist .venv\Scripts\python.exe (
  echo [2/5] Creating .venv ...
  %PYCMD% -m venv .venv >> "%LOG%" 2>&1
  if errorlevel 1 goto :FAIL
) else (
  echo [2/5] Reusing .venv
)
set "VPY=%~dp0.venv\Scripts\python.exe"
"%VPY%" -m pip install -U pip setuptools wheel >> "%LOG%" 2>&1
if errorlevel 1 goto :FAIL
if exist requirements-exe.lock ( set "REQ=requirements-exe.lock" ) else ( set "REQ=requirements-exe.txt" )
echo     installing %REQ% + test tools ...
"%VPY%" -m pip install -r %REQ% >> "%LOG%" 2>&1
if errorlevel 1 goto :FAIL
"%VPY%" -m pip install pytest==8.3.3 pytest-asyncio==0.24.0 alembic >> "%LOG%" 2>&1
if errorlevel 1 goto :FAIL

rem ---- 3. gate: compile + init_db on temp SQLite + core tests ----
echo [3/5] Preflight gate ...
"%VPY%" tools\preflight.py >> "%LOG%" 2>&1
if errorlevel 1 (
  echo.
  echo PREFLIGHT FAILED - do not package. Last lines of build.log:
  powershell -NoProfile -Command "Get-Content -Tail 25 '%LOG%'"
  goto :FAIL
)
echo     preflight OK

rem ---- 4. PyInstaller: spec only, NO silent fallback ----
echo [4/5] PyInstaller (build_exe.spec) ...
if exist build\AIMS-Backend rmdir /s /q build\AIMS-Backend
if exist dist rmdir /s /q dist
"%VPY%" -m PyInstaller --noconfirm --clean build_exe.spec >> "%LOG%" 2>&1
if errorlevel 1 (
  echo PyInstaller FAILED. See build.log
  goto :FAIL
)
if not exist dist\AIMS-Backend\AIMS-Backend.exe (
  echo ERROR: dist\AIMS-Backend\AIMS-Backend.exe was not produced.
  goto :FAIL
)

rem ---- 5. verify the module that broke before is really inside the EXE ----
echo [5/5] Verify init_db is bundled ...
findstr /i /c:"app.db.init_db" build\AIMS-Backend\warn-AIMS-Backend.txt >nul 2>&1
if not errorlevel 1 (
  echo ERROR: warn-AIMS-Backend.txt mentions app.db.init_db - it is NOT bundled correctly.
  findstr /i /c:"app.db.init_db" build\AIMS-Backend\warn-AIMS-Backend.txt
  goto :FAIL
)
"%VPY%" -c "import glob,sys;fs=glob.glob('dist/AIMS-Backend/_internal/**/*init_db*',recursive=True);print('init_db artifacts:',fs or 'none found (may be inside the PYZ archive, ok)')" >> "%LOG%" 2>&1

echo.
echo ============================================================
echo  BUILD OK
echo  Run:   dist\AIMS-Backend\AIMS-Backend.exe
echo  URL:   http://127.0.0.1:8000/ui
echo  After first start, check aims_data\logs\aims.log:
echo    must NOT contain "no such table" or "Database auto-init failed"
echo    must contain ONE "Started server process" only
echo ============================================================
pause
exit /b 0

:FAIL
echo.
echo BUILD FAILED. Full log: %LOG%
pause
exit /b 1
