@echo off
rem Build Tab & Power Shortcuts with Visual Studio 2019/2022 or the free
rem "Build Tools for Visual Studio" (C++ workload). Double-click or run from a
rem command prompt. Output: build\TabPowerShortcuts.exe
setlocal
cd /d "%~dp0"

where cl >nul 2>nul && goto build
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto novs
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSINSTALL=%%i"
if not defined VSINSTALL goto novs
call "%VSINSTALL%\VC\Auxiliary\Build\vcvars64.bat" >nul
where cl >nul 2>nul || goto novs

:build
if not exist build mkdir build
rem /MT links the C runtime statically: no Visual C++ Redistributable needed.
set "CFLAGS=/nologo /O2 /W3 /MT /DUNICODE /D_UNICODE /D_WIN32_WINNT=0x0A00 /DWIN32_LEAN_AND_MEAN /D_CRT_SECURE_NO_WARNINGS"
set "LIBS=user32.lib shell32.lib advapi32.lib powrprof.lib gdi32.lib wtsapi32.lib ole32.lib cfgmgr32.lib"
rem CI sets TPS_VER_PATCH (the number of commits on main) to stamp the version.
set "VERFLAGS="
set "RCVERFLAGS="
if defined TPS_VER_PATCH set "VERFLAGS=/DTPS_VER_PATCH=%TPS_VER_PATCH%"
if defined TPS_VER_PATCH set "RCVERFLAGS=/d TPS_VER_PATCH=%TPS_VER_PATCH%"

rc /nologo /i src %RCVERFLAGS% /fo build\app.res res\app.rc || goto fail
cl %CFLAGS% %VERFLAGS% /Fobuild\ /Febuild\TabPowerShortcuts.exe src\main.c src\settings.c src\hook.c src\power.c src\core.c src\bluetooth.c src\batteryicon.c src\icons.c build\app.res /link /SUBSYSTEM:WINDOWS /MANIFEST:NO %LIBS% || goto fail
cl %CFLAGS% /Fobuild\ /Febuild\hooktest.exe tests\hooktest.c src\hook.c src\core.c /link /SUBSYSTEM:CONSOLE user32.lib || goto fail
cl /nologo /O2 /W3 /MT /D_CRT_SECURE_NO_WARNINGS /Fobuild\ /Febuild\test_core.exe tests\test_core.c src\core.c src\icons.c || goto fail

echo.
echo Built build\TabPowerShortcuts.exe
exit /b 0

:novs
echo Could not find the Visual Studio C++ compiler.
echo Install "Build Tools for Visual Studio" with the "Desktop development with C++"
echo workload, or build with MinGW-w64 (see README.md).
exit /b 1

:fail
echo Build failed.
exit /b 1
