@echo off
REM Build JurinasSector.dll (x86: EuroScope is 32-bit) into Data\Plugins\JurinasSector.
REM Close EuroScope first: it keeps the DLL locked while running.
setlocal
cd /d "%~dp0"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`call "%VSWHERE%" -latest -products * -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars32.bat" >nul || (echo [x] MSVC not found & exit /b 1)
set OUT=..\..\Data\Plugins\JurinasSector
if not exist obj mkdir obj
cl /nologo /LD /EHsc /MD /O2 /W3 /utf-8 /DNDEBUG /Fo:obj\ /Fe:"%OUT%\JurinasSector.dll" JurinasSector.cpp ^
   /link EuroScopePlugInDll.lib gdiplus.lib user32.lib gdi32.lib comctl32.lib /SUBSYSTEM:WINDOWS || (echo [x] build failed & exit /b 1)
del /q "%OUT%\JurinasSector.exp" "%OUT%\JurinasSector.lib" >nul 2>&1
rmdir /s /q obj
echo [ok] %OUT%\JurinasSector.dll
endlocal
