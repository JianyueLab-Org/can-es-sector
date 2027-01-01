@echo off
REM Build CANMetarProbe.dll (x86: EuroScope is 32-bit) into tools\metar\out and run its test.
REM Needs Visual Studio 2022 (or its Build Tools) with the C++ workload.
setlocal
cd /d "%~dp0"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`call "%VSWHERE%" -latest -products * -property installationPath`) do set "VS=%%i"
if not defined VS (echo [x] Visual Studio C++ tools not found & exit /b 1)
call "%VS%\VC\Auxiliary\Build\vcvars32.bat" >nul || (echo [x] MSVC not found & exit /b 1)
if not exist out mkdir out
if not exist obj mkdir obj
set FLAGS=/nologo /EHsc /MD /O2 /W3 /utf-8 /std:c++17 /DNDEBUG /Fo:obj\
cl %FLAGS% /LD /Fe:obj\libcurl.dll fake_curl.cpp || exit /b 1
cl %FLAGS% /Fe:obj\http_probe_test.exe http_probe_test.cpp /link obj\libcurl.lib wininet.lib winhttp.lib ws2_32.lib || exit /b 1
obj\http_probe_test.exe || (echo [x] test failed & exit /b 1)
cl %FLAGS% /LD /Fe:out\CANMetarProbe.dll CANMetarProbe.cpp ^
   /link ..\plugin\EuroScopePlugInDll.lib user32.lib version.lib /IMPLIB:obj\CANMetarProbe.lib /SUBSYSTEM:WINDOWS || (echo [x] build failed & exit /b 1)
dumpbin /nologo /headers out\CANMetarProbe.dll | findstr /i "machine"
dumpbin /nologo /exports out\CANMetarProbe.dll | findstr /i "EuroScopePlugIn"
dumpbin /nologo /dependents out\CANMetarProbe.dll | findstr /i ".dll"
rmdir /s /q obj
echo [ok] out\CANMetarProbe.dll
endlocal
