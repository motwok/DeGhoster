@echo off
rem Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
rem Builds the debug presets (x86 and x64), runs the tests under OpenCppCoverage and writes build\coverage-windows.xml.
rem   tools\coverage-windows.cmd        the tests the build server runs (without the label "interactive")
rem   tools\coverage-windows.cmd all    every test (needs a desktop with a visible mouse cursor)
rem With DEGHOSTER_NO_BUILD=1 it uses the programs already in build\ (the test VM has no compiler).
setlocal
cd /d "%~dp0.."
if not "%DEGHOSTER_NO_BUILD%"=="1" (
    for %%a in (x86 x64) do (
        call tools\win-env.cmd %%a cmake --preset windows-%%a-debug >nul || exit /b 1
        call tools\win-env.cmd %%a cmake --build --preset windows-%%a-debug || exit /b 1
    )
)
set "LABELS=-LE interactive"
if /i "%~1"=="all" set "LABELS="
set "OCC=%ProgramFiles%\OpenCppCoverage\OpenCppCoverage.exe"
"%OCC%" --quiet --sources "%CD%\src" --modules "%CD%\build" --cover_children ^
  --export_type "cobertura:build\coverage-windows.xml" --working_dir "%CD%" ^
  -- ctest --test-dir build\windows-x64-debug --output-on-failure %LABELS% || exit /b 1
echo wrote build\coverage-windows.xml
