@echo off
rem Build everything for Windows XP (32-bit) into build\xp\, with
rem tools\msvc_xp.cmd (v141 tools, Windows 7.1A SDK). Run from the repository
rem root. The normal build in build\ is not touched.
rem   the shim DLL, launcher, tests and lt48_debug   (build_shim.cmd --xp)
rem   usb2lt48_setup.exe                             (build_setup.cmd --xp)
rem   usb2lt48_load, usb2lt48_stress, usb2lt48_send, usb2lpt_probe, lt48_extract
rem Then tools\check_xp.py checks every image's imports and header against XP.
setlocal
call tools\build_setup.cmd --xp || exit /b 1
if not exist build\xp\tools mkdir build\xp\tools
set CL_FLAGS=/nologo /W4 /O2 /MT /D_CRT_SECURE_NO_WARNINGS /I tools\common /Fo:build\xp\tools\
set "MSVC=tools\msvc_xp.cmd"
call %MSVC% cl %CL_FLAGS% /Fe:build\xp\usb2lt48_load.exe tools\usb2lt48_load\usb2lt48_load.c tools\common\usb2lpt_dev.c tools\common\u48_ext.c || exit /b 1
call %MSVC% cl %CL_FLAGS% /Fe:build\xp\usb2lt48_stress.exe tools\usb2lt48_stress\usb2lt48_stress.c tools\common\usb2lpt_dev.c || exit /b 1
call %MSVC% cl %CL_FLAGS% /Fe:build\xp\usb2lt48_send.exe tools\usb2lt48_send\usb2lt48_send.c tools\common\usb2lpt_dev.c || exit /b 1
call %MSVC% cl %CL_FLAGS% /Fe:build\xp\usb2lpt_probe.exe tools\usb2lpt_probe\usb2lpt_probe.c tools\common\usb2lpt_dev.c || exit /b 1
call %MSVC% cl %CL_FLAGS% /Fe:build\xp\lt48_extract.exe tools\lt48_extract\lt48_extract.c tools\common\is3_archive.c version.lib || exit /b 1
py -I tools\check_xp.py build\xp || exit /b 1
exit /b 0
