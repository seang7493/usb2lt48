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
exit /b %ERRORLEVEL%
