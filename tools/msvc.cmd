@echo off
rem msvc.cmd <arch> <command ...>
rem Runs <command> with the MSVC compiler environment for <arch> (x86, x64, ...).
rem Finds the installed Visual Studio / Build Tools via vswhere, so it works from
rem any terminal, not only the "Developer PowerShell / Command Prompt".
setlocal
set "ARCH=%~1"
if "%ARCH%"=="" goto usage
shift

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo msvc.cmd: vswhere.exe not found - are the Build Tools for Visual Studio installed?
    exit /b 1
)
set "VCVARS="
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -find VC\Auxiliary\Build\vcvarsall.bat`) do set "VCVARS=%%i"
if not defined VCVARS (
    echo msvc.cmd: MSVC C++ tools not found - install the "Desktop development with C++" workload.
    exit /b 1
)
call "%VCVARS%" %ARCH% >nul
if errorlevel 1 (
    echo msvc.cmd: vcvarsall.bat %ARCH% failed
    exit /b 1
)

set "CMDLINE="
:collect
if "%~1"=="" goto run
set CMDLINE=%CMDLINE% %1
shift
goto collect

:run
if not defined CMDLINE goto usage
%CMDLINE%
exit /b %errorlevel%

:usage
echo usage: msvc.cmd ^<x86^|x64^> ^<command ...^>
exit /b 2
