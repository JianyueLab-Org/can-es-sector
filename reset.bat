@echo off
REM Put every prf and ASR back to how the build makes them: forgets what EuroScope saved when it
REM closed (last session, ATIS, recent files, opened windows and layers, runway selections).
REM Close EuroScope first.
cd /d "%~dp0"
python -X utf8 tools\build_es.py --clean
pause
