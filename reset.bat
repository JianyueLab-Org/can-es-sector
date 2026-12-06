@echo off
REM Put every prf and ASR back to how the build makes them: forgets what EuroScope saved when it
REM closed (last session, ATIS, recent files, opened windows and layers, runway selections).
REM Close EuroScope first.
cd /d "%~dp0"
tasklist /FI "IMAGENAME eq EuroScope.exe" /NH | find /I "EuroScope.exe" >nul
if not errorlevel 1 (
    echo EuroScope is running: close it first.
    pause
    exit /b 1
)
if exist tools\build_es.py (
    python -X utf8 tools\build_es.py --clean
) else (
    REM the release has no tools\: copy back the clean prfs and ASRs kept in Data\Reset
    xcopy /E /Y /Q "Data\Reset\*" ".\" >nul
    for /D %%d in (Z*) do del /Q "%%d\*.rwy" 2>nul
    echo Reset done.
)
pause
