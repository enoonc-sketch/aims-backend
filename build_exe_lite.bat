@echo off
REM ============================================================================
REM  AIMS Backend - lite EXE build (report item 8, 2026-11-09)
REM  Identical to build_exe.bat except that it skips the optional AI stack (llama / sklearn /
REM  statsmodels, about 240MB), so the EXE is about 149MB. In the lite build the local LLM,
REM  anomaly detection and trend forecasting are unavailable; import / diagnosis / rule mode work as usual.
REM  Lite is the default; for the full build run  set AIMS_BUILD_AI=1  first, then build_exe.bat.
REM ============================================================================
set "AIMS_BUILD_AI=0"
call "%~dp0build_exe.bat"
