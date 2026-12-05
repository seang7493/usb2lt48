@echo off
rem Assemble the USB2LT48 firmware extension with ASEM-51 (ASEMW.EXE).
rem Run from the repository root. Output: build\usb2lt48.hex and .lst
setlocal
set ASEMW=third_party\asem51\ASEMW.EXE
if not exist "%ASEMW%" (
    echo ASEM-51 not found: put the Windows version in third_party\asem51\
    exit /b 1
)
if not exist build mkdir build
"%ASEMW%" firmware\usb2lt48.a51 build\usb2lt48.hex build\usb2lt48.lst /INCLUDES:firmware
if errorlevel 1 exit /b %ERRORLEVEL%
rem The CRC the extension checks itself against (CHECK_EXTENSION)
py -I tools\add_crc.py build\usb2lt48.hex
if errorlevel 1 exit /b %ERRORLEVEL%
rem The LT48's own test handlers for the timing sweep: build\lt48_timing.hex
"%ASEMW%" firmware\lt48_test\lt48_timing.a51 build\lt48_timing.hex build\lt48_timing.lst
if errorlevel 1 exit /b %ERRORLEVEL%
rem The LT48-side FPGA bus test handlers (shim\test\test_fpga_bus.c): build\lt48_fpga_bus.hex
"%ASEMW%" firmware\lt48_test\lt48_fpga_bus.a51 build\lt48_fpga_bus.hex build\lt48_fpga_bus.lst
if errorlevel 1 exit /b %ERRORLEVEL%
rem The USB speed switch for tests (tools\usb2lt48_speed): build\usb_speed.hex
"%ASEMW%" firmware\usb_speed\usb_speed.a51 build\usb_speed.hex build\usb_speed.lst /INCLUDES:firmware
exit /b %ERRORLEVEL%
