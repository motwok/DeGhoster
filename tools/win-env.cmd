@echo off
rem Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
rem Runs a command in the MSVC environment of one target bitness: tools\win-env.cmd x64|x86 <command...>
rem DeGhoster builds both: the x64 host and the x86 hook and helper for 32-bit programs.
setlocal EnableDelayedExpansion
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`"!VSWHERE!" -latest -prerelease -products * -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR (
    echo Visual Studio not found 1>&2
    exit /b 1
)
if /i "%~1"=="x64" (
    set "VCVARS=vcvars64.bat"
) else if /i "%~1"=="x86" (
    set "VCVARS=vcvarsamd64_x86.bat"
) else (
    echo usage: tools\win-env.cmd x64^|x86 ^<command...^> 1>&2
    exit /b 2
)
call "%VSDIR%\VC\Auxiliary\Build\%VCVARS%" >nul 2>&1 || exit /b 1
if not defined VCPKG_ROOT set "VCPKG_ROOT=%VSDIR%\VC\vcpkg"
rem The command is everything after the bitness.
set "ARGS=%*"
call set "REST=%%ARGS:*%~1 =%%"
%REST%
