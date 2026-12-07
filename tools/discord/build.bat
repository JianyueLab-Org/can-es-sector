@echo off
REM Build CANDiscord.dll (x86: EuroScope is 32-bit) into Data\Plugins\CANDiscord.
REM Needs Visual Studio 2022 (or its Build Tools) with the C++ workload. Close EuroScope first.
setlocal
cd /d "%~dp0"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`call "%VSWHERE%" -latest -products * -property installationPath`) do set "VS=%%i"
if not defined VS (echo [x] Visual Studio C++ tools not found & exit /b 1)
call "%VS%\VC\Auxiliary\Build\vcvars32.bat" >nul || (echo [x] MSVC not found & exit /b 1)
set OUT=..\..\Data\Plugins\CANDiscord
if not exist "%OUT%" mkdir "%OUT%"
if not exist obj mkdir obj
cl /nologo /LD /EHsc /MD /O2 /W3 /utf-8 /std:c++17 /DNDEBUG /Fo:obj\ /Fe:"%OUT%\CANDiscord.dll" CANDiscord.cpp ^
   /link ..\plugin\EuroScopePlugInDll.lib user32.lib /SUBSYSTEM:WINDOWS || (echo [x] build failed & exit /b 1)
del /q "%OUT%\CANDiscord.exp" "%OUT%\CANDiscord.lib" >nul 2>&1
rmdir /s /q obj
echo [ok] %OUT%\CANDiscord.dll
endlocal
