@echo off
rem msvc_xp.cmd <command ...>
rem Runs <command> with a compiler environment that builds 32-bit programs for
rem Windows XP: the v141 tools (MSVC 14.16) from a Visual Studio / Build Tools
rem with "C++ Windows XP Support for VS 2017 (v141) tools", and the Windows 7.1A
rem SDK in front of the newer one, as Microsoft documents for command-line XP
rem builds ("Configuring programs for Windows XP").
rem
rem   _USING_V110_SDK71_     the CRT headers know the 7.1A SDK is used
rem   _WIN32_WINNT, WINVER, NTDDI_VERSION   XP SP3: the headers declare only
rem                          what XP has, so a call to a newer function does
rem                          not compile
rem   /we4013                a function used without a declaration is an error
rem   LINK /SUBSYSTEM:...,5.01   XP refuses images that ask for Windows 6.0;
rem                          a command line naming /SUBSYSTEM must add ,5.01
rem
rem Install: Visual Studio Build Tools 2022 with the components
rem Microsoft.VisualStudio.Component.VC.v141.x86.x64 and
rem Microsoft.VisualStudio.Component.WinXP (README, "Building").
setlocal
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo msvc_xp.cmd: vswhere.exe not found - are the Build Tools for Visual Studio installed?
    exit /b 1
)
set "VCVARS="
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.WinXP -find VC\Auxiliary\Build\vcvarsall.bat`) do set "VCVARS=%%i"
if not defined VCVARS (
    echo msvc_xp.cmd: no Visual Studio with "C++ Windows XP Support for VS 2017 (v141) tools" found.
    echo Install Visual Studio Build Tools 2022 with Microsoft.VisualStudio.Component.WinXP.
    exit /b 1
)
set "SDK71=%ProgramFiles(x86)%\Microsoft SDKs\Windows\v7.1A"
if exist "%SDK71%\Include\windows.h" goto have_sdk71
echo msvc_xp.cmd: the Windows 7.1A SDK is missing: "%SDK71%"
exit /b 1
:have_sdk71
call "%VCVARS%" x86 -vcvars_ver=14.16 >nul
if errorlevel 1 (
    echo msvc_xp.cmd: vcvarsall.bat x86 -vcvars_ver=14.16 failed ^(is the v141 toolset installed?^)
    exit /b 1
)
rem The Universal C Runtime of the Windows 10 SDK 10.0.10240 (installed with
rem the XP component) still runs on XP; newer ones import functions XP lacks
rem (FlsAlloc, InitializeCriticalSectionEx). Use it in place of the one
rem vcvarsall chose.
set "UCRT_XP=10.0.10240.0"
if exist "%WindowsSdkDir%Lib\%UCRT_XP%\ucrt\x86\libucrt.lib" goto have_ucrt_xp
echo msvc_xp.cmd: the XP-capable Universal C Runtime is missing: "%WindowsSdkDir%Lib\%UCRT_XP%"
exit /b 1
:have_ucrt_xp
call set "INCLUDE=%%INCLUDE:%UCRTVersion%\ucrt=%UCRT_XP%\ucrt%%"
call set "LIB=%%LIB:%UCRTVersion%\ucrt=%UCRT_XP%\ucrt%%"
set "INCLUDE=%SDK71%\Include;%INCLUDE%"
set "LIB=%SDK71%\Lib;%LIB%"
set "PATH=%SDK71%\Bin;%PATH%"
set "CL=/D_USING_V110_SDK71_ /D_WIN32_WINNT=0x0501 /DWINVER=0x0501 /DNTDDI_VERSION=0x05010300 /we4013 %CL%"
set "LINK=/SUBSYSTEM:CONSOLE,5.01 %LINK%"

rem The command line goes on whole (%*): batch argument parsing would split
rem /SUBSYSTEM:WINDOWS,5.01 at the comma.
if "%~1"=="" goto usage
%*
exit /b %errorlevel%

:usage
echo usage: msvc_xp.cmd ^<command ...^>
exit /b 2
