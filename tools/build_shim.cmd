@echo off
rem Build the USB2LT48 shim DLL, its tests and its launcher (32-bit x86).
rem Run from the repository root. Output in build\:
rem   usb2lt48.dll       the shim DLL
rem   usb2lt48_run.exe   starts LT48WDR.exe with the shim (shim mode)
rem   test_shim.exe      layer 1/2 tests: core and session against a reference
rem                      model of the old driver (no hardware)
rem   test_shim_hw.exe   talks to the LT48 through the DLL (normal-DLL mode)
rem   test_shim_stress.exe  LT48 stress test through the DLL (test plan 7.2)
rem   test_shim_fpga.exe FPGA loopback stress test through the DLL (no pin driven)
rem   test_timing.exe    pin timing test with the LT48's own test handlers
rem                      (tools\timing_sweep.py)
rem   lt48_debug.exe     LT48 hardware debugging tool (DACs, supply routing)
rem The DLL carries the firmware extension: build\usb2lt48.hex (assembled
rem first if missing) becomes build\shim\u48_bundled.h.
setlocal
if not exist build\shim mkdir build\shim
if not exist build\usb2lt48.hex call tools\build_firmware.cmd || exit /b 1
py -I tools\embed_hex.py build\usb2lt48.hex build\shim\u48_bundled.h || exit /b 1
set CL_FLAGS=/nologo /W4 /O2 /MT /D_CRT_SECURE_NO_WARNINGS /I tools\common /I build\shim /Fo:build\shim\
set CORE=shim\u48_core.c shim\u48_session.c

call tools\msvc.cmd x86 cl %CL_FLAGS% /LD /Fe:build\usb2lt48.dll %CORE% shim\u48_usb.c shim\u48_notice.c shim\u48_driver_if.c shim\u48_hook.c tools\common\usb2lpt_dev.c tools\common\u48_ext.c /link /DEF:shim\usb2lt48.def setupapi.lib user32.lib || exit /b 1
call tools\msvc.cmd x86 cl %CL_FLAGS% /Fe:build\test_shim.exe shim\test\test_shim.c %CORE% || exit /b 1
call tools\msvc.cmd x86 cl %CL_FLAGS% /Fe:build\test_shim_hw.exe shim\test\test_shim_hw.c || exit /b 1
call tools\msvc.cmd x86 cl %CL_FLAGS% /Fe:build\test_shim_stress.exe shim\test\test_shim_stress.c || exit /b 1
call tools\msvc.cmd x86 cl %CL_FLAGS% /Fe:build\test_shim_fpga.exe shim\test\test_shim_fpga.c || exit /b 1
call tools\msvc.cmd x86 cl %CL_FLAGS% /Fe:build\test_timing.exe shim\test\test_timing.c || exit /b 1
call tools\msvc.cmd x86 cl %CL_FLAGS% /Fe:build\lt48_debug.exe tools\lt48_debug\lt48_debug.c || exit /b 1
call tools\msvc.cmd x86 cl %CL_FLAGS% /Fe:build\usb2lt48_run.exe shim\launcher\usb2lt48_run.c user32.lib || exit /b 1
exit /b 0
