@echo off
rem Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
rem The local run: every test under coverage, including those that need a visible mouse cursor and real
rem clicks, stored in tests\coverage-data\local.* for the build server, which merges it into its gate.
rem Run it in the test VM; with DEGHOSTER_NO_BUILD=1 it uses the programs already in build\.
setlocal
cd /d "%~dp0.."
call tools\coverage-windows.cmd all || exit /b 1
powershell -NoProfile -ExecutionPolicy Bypass -File tools\coverage-normalize.ps1 -In build\coverage-windows.xml ^
  -Out tests\coverage-data\local.cobertura.xml -Fingerprint tests\coverage-data\local.fingerprint.json -CoveredOnly || exit /b 1
echo stored tests\coverage-data\local.cobertura.xml
