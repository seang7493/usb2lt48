@echo off
rem Build usb2lt48_setup.exe, the installer for the LT48 software with the
rem USB2LT48 shim (32-bit x86). Run from the repository root.
rem   1. the shim DLL (tools\build_shim.cmd, unless --no-shim is given and
rem      build\usb2lt48.dll exists)
rem   2. the windowed launcher build\setup\usb2lt48_launch.exe (the same
rem      source as usb2lt48_run.exe, without a console)
rem   3. build\usb2lt48_setup.exe with both embedded
rem
rem build_setup.cmd --xp [--no-shim]: the same for Windows XP
rem (tools\msvc_xp.cmd), output in build\xp\.
setlocal
set "OUT=build"
set "MSVC=tools\msvc.cmd x86"
set "SUBSYS_WIN=/SUBSYSTEM:WINDOWS"
set "SHIM_ARGS="
if "%~1"=="--xp" (
    set "OUT=build\xp"
    set "MSVC=tools\msvc_xp.cmd"
    set "SUBSYS_WIN=/SUBSYSTEM:WINDOWS,5.01"
    set "SHIM_ARGS=--xp"
    shift
)
if not exist %OUT%\setup mkdir %OUT%\setup
if "%~1"=="--no-shim" if exist %OUT%\usb2lt48.dll goto launcher
call tools\build_shim.cmd %SHIM_ARGS% || exit /b 1

:launcher
set CL_FLAGS=/nologo /W4 /O2 /MT /D_CRT_SECURE_NO_WARNINGS /I tools\common /I tools\usb2lt48_setup /Fo:%OUT%\setup\
copy /y %OUT%\usb2lt48.dll %OUT%\setup\usb2lt48.dll >nul || exit /b 1
rem The version header again: with --no-shim the DLL's build did not write it
if not exist %OUT%\shim mkdir %OUT%\shim
py -I tools\make_version.py build\usb2lt48.hex %OUT%\shim\u48_version.h || exit /b 1
call %MSVC% rc /nologo /D U48_LAUNCHER_WINDOWED /I %OUT%\shim /I tools\common /fo %OUT%\setup\usb2lt48_launch.res shim\launcher\usb2lt48_run.rc || exit /b 1
call %MSVC% cl %CL_FLAGS% /D U48_LAUNCHER_WINDOWED /Fe:%OUT%\setup\usb2lt48_launch.exe shim\launcher\usb2lt48_run.c %OUT%\setup\usb2lt48_launch.res user32.lib /link %SUBSYS_WIN% /ENTRY:mainCRTStartup || exit /b 1
call %MSVC% rc /nologo /I %OUT%\setup /I tools\usb2lt48_setup /I %OUT%\shim /I tools\common /fo %OUT%\setup\usb2lt48_setup.res tools\usb2lt48_setup\usb2lt48_setup.rc || exit /b 1
call %MSVC% cl %CL_FLAGS% /I %OUT%\shim /Fe:%OUT%\usb2lt48_setup.exe tools\usb2lt48_setup\usb2lt48_setup.c tools\common\is3_archive.c tools\common\usb2lpt_dev.c %OUT%\setup\usb2lt48_setup.res setupapi.lib user32.lib shell32.lib ole32.lib uuid.lib comdlg32.lib advapi32.lib /link %SUBSYS_WIN% /ENTRY:mainCRTStartup || exit /b 1
echo %OUT%\usb2lt48_setup.exe
exit /b 0
