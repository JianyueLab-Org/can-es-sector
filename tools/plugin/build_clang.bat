@echo off
REM Build JurinasSector.dll with clang-cl (x86: EuroScope is 32-bit) into Data\Plugins\JurinasSector,
REM without Visual Studio: LLVM (winget install LLVM.LLVM) + the MSVC headers/libs of the NuGet package
REM VisualCppTools.Community.VS2017Layout + the Windows 10/11 SDK. Close EuroScope first.
REM Paths overridable: LLVM, VCDIR (the package's lib\native), SDKDIR, SDKVER.
setlocal
cd /d "%~dp0"
REM lld replaces a DLL even while EuroScope has it loaded; the running EuroScope then crashes
REM (0xc0000006 in-page error) the first time it runs plugin code it had not paged in yet
tasklist /fi "imagename eq EuroScope.exe" 2>nul | find /i "EuroScope.exe" >nul && (echo [x] EuroScope is running: close it first & exit /b 1)
if not defined LLVM set "LLVM=C:\Program Files\LLVM\bin"
if not defined VCDIR set "VCDIR=C:\msvc-portable\vc1411\lib\native"
if not defined SDKDIR set "SDKDIR=C:\Program Files (x86)\Windows Kits\10"
if not defined SDKVER set "SDKVER=10.0.22621.0"
if not exist "%LLVM%\clang-cl.exe" (echo [x] clang-cl not found in %LLVM% & exit /b 1)
if not exist "%VCDIR%\include\vector" (echo [x] MSVC headers not found in %VCDIR% & exit /b 1)
if "%OUT%"=="" set "OUT=..\..\Data\Plugins\JurinasSector"
set "INC=%SDKDIR%\Include\%SDKVER%"
set "LIBD=%SDKDIR%\Lib\%SDKVER%"
"%LLVM%\clang-cl.exe" --target=i686-pc-windows-msvc -fuse-ld=lld -fms-compatibility-version=19.11 ^
   /nologo /LD /EHsc /MD /O2 /W3 /utf-8 /DNDEBUG /D_SILENCE_ALL_CXX17_DEPRECATION_WARNINGS ^
   -Wno-microsoft-include -Wno-unused-command-line-argument ^
   /imsvc "%VCDIR%\include" /imsvc "%INC%\ucrt" /imsvc "%INC%\shared" /imsvc "%INC%\um" ^
   /Fe"%OUT%\JurinasSector.dll" JurinasSector.cpp ^
   /link /LIBPATH:"%VCDIR%\lib\x86" /LIBPATH:"%LIBD%\ucrt\x86" /LIBPATH:"%LIBD%\um\x86" ^
   EuroScopePlugInDll.lib gdiplus.lib user32.lib gdi32.lib comctl32.lib /SUBSYSTEM:WINDOWS || (echo [x] build failed & exit /b 1)
del /q "%OUT%\JurinasSector.exp" "%OUT%\JurinasSector.lib" "JurinasSector.obj" >nul 2>&1
echo [ok] %OUT%\JurinasSector.dll
endlocal
