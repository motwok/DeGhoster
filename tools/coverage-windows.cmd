@echo off
rem Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
rem Builds the coverage presets (x86 and x64), runs the tests under OpenCppCoverage and writes
rem build\coverage-windows.xml. Without the interactive tests: they need a visible mouse cursor and
rem real input; the test VM runs them (tools\coverage-vm.ps1). DEGHOSTER_NO_BUILD=1 skips the build.
setlocal
cd /d "%~dp0.."
if not "%DEGHOSTER_NO_BUILD%"=="1" (
    for %%a in (x86 x64) do (
        call tools\win-env.cmd %%a cmake --preset windows-%%a-coverage >nul || exit /b 1
        call tools\win-env.cmd %%a cmake --build --preset windows-%%a-coverage || exit /b 1
    )
)
set "OCC=%ProgramFiles%\OpenCppCoverage\OpenCppCoverage.exe"
"%OCC%" --quiet --sources "%CD%\src" --modules "%CD%\build\coverage" --cover_children ^
  --export_type "cobertura:build\coverage-windows.xml" --working_dir "%CD%" ^
  -- ctest --test-dir build\windows-x64-coverage --output-on-failure -LE interactive || exit /b 1
echo wrote build\coverage-windows.xml
