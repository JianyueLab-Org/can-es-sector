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
    for /D %%d in (PRC\Z*) do del /Q "%%d\*.rwy" 2>nul
    echo Reset done.
)
REM EuroScope overwrites ipaddr.txt with the VATSIM server list every time it starts: write the CAN
REM servers back and make the file read-only (git and zip downloads do not keep that attribute)
attrib -R ipaddr.txt 2>nul
(
echo fsd.ceruleanavi.net CAN-Tokyo
echo hz.cn.fsd.ceruleanavi.net CAN-Hangzhou
echo bj.cn.fsd.ceruleanavi.net CAN-Beijing
echo hk.cn.fsd.ceruleanavi.net CAN-HongKong
) > ipaddr.txt
attrib +R ipaddr.txt
echo CAN servers written to ipaddr.txt (read-only).
pause
