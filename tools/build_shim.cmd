@echo off
rem Build the USB2LT48 shim DLL, its tests and its launcher (32-bit x86).
rem Run from the repository root. Output in build\:
rem   usb2lt48.dll       the shim DLL
rem   usb2lt48_run.exe   starts LT48WDR.exe with the shim (shim mode)
rem   test_shim.exe      layer 1/2 tests: core and session against a reference
rem                      model of the old driver (no hardware)
rem   test_adapters.exe  which adapter the shim uses, with simulated adapters
rem   test_guard.exe     which commands the 48XP's software may send to an LT48
rem                      (no hardware; with "hw": on the LT48 through the DLL)
rem   test_capture.exe   the pass-through capture in both LtTransfer_t layouts
rem                      (no hardware; read by shim\test\test_capture.py)
rem   test_shim_hw.exe   talks to the LT48 through the DLL (normal-DLL mode)
rem   test_shim_stress.exe  LT48 stress test through the DLL (test plan 7.2)
rem   test_shim_fpga.exe FPGA loopback stress test through the DLL (no pin driven)
rem   test_timing.exe    pin timing test with the LT48's own test handlers
rem                      (tools\timing_sweep.py)
rem   test_fpga_bus.exe  the FPGA reached from the LT48's MCU (F000h) vs the port
rem   lt48_debug.exe     LT48 hardware debugging tool (DACs, supply routing)
rem The DLL carries the firmware extension: build\usb2lt48.hex (assembled
rem first if missing) becomes build\shim\u48_bundled.h.
rem
rem build_shim.cmd --xp: the same for Windows XP (tools\msvc_xp.cmd: v141
rem tools, Windows 7.1A SDK), output in build\xp\.
setlocal
set "OUT=build"
set "MSVC=tools\msvc.cmd x86"
set "SUBSYS_WIN=/SUBSYSTEM:WINDOWS"
if "%~1"=="--xp" (
    set "OUT=build\xp"
    set "MSVC=tools\msvc_xp.cmd"
    set "SUBSYS_WIN=/SUBSYSTEM:WINDOWS,5.01"
)
if not exist %OUT%\shim mkdir %OUT%\shim
if not exist build\usb2lt48.hex call tools\build_firmware.cmd || exit /b 1
py -I tools\embed_hex.py build\usb2lt48.hex %OUT%\shim\u48_bundled.h || exit /b 1
rem Version header (base version, git commit count and commit, extension)
py -I tools\make_version.py build\usb2lt48.hex %OUT%\shim\u48_version.h || exit /b 1
call %MSVC% rc /nologo /I %OUT%\shim /I tools\common /fo %OUT%\shim\usb2lt48.res shim\usb2lt48.rc || exit /b 1
call %MSVC% rc /nologo /I %OUT%\shim /I tools\common /fo %OUT%\shim\usb2lt48_run.res shim\launcher\usb2lt48_run.rc || exit /b 1
set CL_FLAGS=/nologo /W4 /O2 /MT /D_CRT_SECURE_NO_WARNINGS /I tools\common /I %OUT%\shim /Fo:%OUT%\shim\
set CORE=shim\u48_core.c shim\u48_session.c

rem The DLL: the USB back end, and the remote one (an LT48 server: server\u48_client.c, Winsock)
call %MSVC% cl %CL_FLAGS% /I shim /I server /LD /Fe:%OUT%\usb2lt48.dll %CORE% shim\u48_guard.c shim\u48_usb.c shim\u48_notice.c shim\u48_driver_if.c shim\u48_capture.c shim\u48_hook.c tools\common\usb2lpt_dev.c tools\common\u48_ext.c server\u48_client.c tools\common\u48_msgpack.c %OUT%\shim\usb2lt48.res /link /DEF:shim\usb2lt48.def %SUBSYS_WIN% setupapi.lib user32.lib ws2_32.lib || exit /b 1
call %MSVC% cl %CL_FLAGS% /Fe:%OUT%\test_shim.exe shim\test\test_shim.c %CORE% || exit /b 1
call %MSVC% cl %CL_FLAGS% /Fe:%OUT%\test_adapters.exe shim\test\test_adapters.c advapi32.lib || exit /b 1
call %MSVC% cl %CL_FLAGS% /Fe:%OUT%\test_guard.exe shim\test\test_guard.c shim\u48_guard.c %CORE% || exit /b 1
call %MSVC% cl %CL_FLAGS% /Fe:%OUT%\test_capture.exe shim\test\test_capture.c || exit /b 1
call %MSVC% cl %CL_FLAGS% /Fe:%OUT%\test_shim_hw.exe shim\test\test_shim_hw.c || exit /b 1
call %MSVC% cl %CL_FLAGS% /Fe:%OUT%\test_shim_stress.exe shim\test\test_shim_stress.c || exit /b 1
call %MSVC% cl %CL_FLAGS% /Fe:%OUT%\test_shim_fpga.exe shim\test\test_shim_fpga.c || exit /b 1
call %MSVC% cl %CL_FLAGS% /Fe:%OUT%\test_timing.exe shim\test\test_timing.c || exit /b 1
call %MSVC% cl %CL_FLAGS% /Fe:%OUT%\test_fpga_bus.exe shim\test\test_fpga_bus.c || exit /b 1
call %MSVC% cl %CL_FLAGS% /Fe:%OUT%\lt48_debug.exe tools\lt48_debug\lt48_debug.c || exit /b 1
call %MSVC% cl %CL_FLAGS% /Fe:%OUT%\usb2lt48_run.exe shim\launcher\usb2lt48_run.c %OUT%\shim\usb2lt48_run.res user32.lib || exit /b 1
exit /b 0
