@echo off
rem Build usb2lt48_setup.exe, the installer for the LT48 software with the
rem USB2LT48 shim (32-bit x86). Run from the repository root.
rem   1. the shim DLL (tools\build_shim.cmd, unless --no-shim is given and
rem      build\usb2lt48.dll exists)
rem   2. the windowed launcher build\setup\usb2lt48_launch.exe (the same
rem      source as usb2lt48_run.exe, without a console)
rem   3. build\usb2lt48_setup.exe with both embedded
setlocal
if not exist build\setup mkdir build\setup
if "%~1"=="--no-shim" if exist build\usb2lt48.dll goto launcher
call tools\build_shim.cmd || exit /b 1

:launcher
set CL_FLAGS=/nologo /W4 /O2 /MT /D_CRT_SECURE_NO_WARNINGS /I tools\common /I tools\usb2lt48_setup /Fo:build\setup\
copy /y build\usb2lt48.dll build\setup\usb2lt48.dll >nul || exit /b 1
call tools\msvc.cmd x86 cl %CL_FLAGS% /Fe:build\setup\usb2lt48_launch.exe shim\launcher\usb2lt48_run.c user32.lib /link /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup || exit /b 1
call tools\msvc.cmd x86 rc /nologo /I build\setup /I tools\usb2lt48_setup /fo build\setup\usb2lt48_setup.res tools\usb2lt48_setup\usb2lt48_setup.rc || exit /b 1
call tools\msvc.cmd x86 cl %CL_FLAGS% /Fe:build\usb2lt48_setup.exe tools\usb2lt48_setup\usb2lt48_setup.c tools\common\is3_archive.c tools\common\usb2lpt_dev.c build\setup\usb2lt48_setup.res setupapi.lib user32.lib shell32.lib ole32.lib uuid.lib comdlg32.lib advapi32.lib /link /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup || exit /b 1
echo build\usb2lt48_setup.exe
exit /b 0
