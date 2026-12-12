# Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
# In the test VM: tools\vm-driver.ps1 runs all tests and drives DeGhoster with the real mouse, under
# OpenCppCoverage. The programs come built from the host (presets windows-x86-coverage and
# windows-x64-coverage). Stores the result in tests\coverage-data\vm.* (tools\coverage-vm-store.ps1)
# for the build server's gate.

[CmdletBinding()]
param([switch]$DpiOnly, [switch]$OnThisDesktop)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot

# The driver moves the real mouse, changes the display scaling and kills
# processes. That is for a throwaway VM, not for a desktop someone works on.
if (-not $OnThisDesktop -and (Get-CimInstance Win32_ComputerSystem).Model -ne 'Virtual Machine') {
    Write-Host "This run takes over mouse and display scaling; run it in the test VM." -ForegroundColor Red
    Write-Host "To run it here anyway, pass -OnThisDesktop." -ForegroundColor Red
    exit 1
}

function Resolve-OpenCppCoverage {
    $c = Get-Command OpenCppCoverage.exe -ErrorAction SilentlyContinue
    if ($c) { return $c.Source }
    $p = "$env:ProgramFiles\OpenCppCoverage\OpenCppCoverage.exe"
    if (Test-Path $p) { return $p }
    throw "OpenCppCoverage not found. Install it with:  choco install opencppcoverage"
}

# DeGhoster is single-instance: started while another copy runs, the measured one
# hands off to it and exits at once, and the run records nothing but startup code
# - which the check "VM test is current" would still accept. So refuse to start.
$running = @(Get-CimInstance Win32_Process -Filter "Name = 'DeGhoster.exe'" -ErrorAction SilentlyContinue)
if ($running.Count) {
    $lines = $running | ForEach-Object {
        $path = if ($_.ExecutablePath) { $_.ExecutablePath } else { '(path not readable)' }
        "  PID $($_.ProcessId): $path"
    }
    $quit = $running | Where-Object { $_.ExecutablePath } | Select-Object -ExpandProperty ExecutablePath -Unique |
            ForEach-Object { "  & `"$_`" --quit" }
    Write-Host "DeGhoster is already running:" -ForegroundColor Red
    $lines | ForEach-Object { Write-Host $_ }
    Write-Host "The measured copy would hand off to it and exit at once. Quit it first, e.g.:" -ForegroundColor Red
    $quit | ForEach-Object { Write-Host $_ }
    exit 1
}

$occ   = Resolve-OpenCppCoverage
$bin   = Join-Path $repo 'build\coverage'
$out   = Join-Path $repo 'build'
if (-not (Test-Path (Join-Path $bin 'DeGhoster.exe'))) { throw "No coverage build in ${bin}: build the coverage presets first." }

# A throwaway settings root, like the integration tests use. The run toggles eyes
# on real windows too (a WhatsApp ghost is listed next to the simulators), and
# against the user's own HKCU\Software\DeGhoster that switched WhatsApp off for
# good. DeGhoster and the driver read the root from DEGHOSTER_SETTINGS_ROOT, which
# every process started below inherits.
$settingsPrefix = 'DeGhoster_VM_'
Get-ChildItem HKCU:\Software -ErrorAction SilentlyContinue |
    Where-Object { $_.PSChildName -like "$settingsPrefix*" } |
    ForEach-Object { Remove-Item -LiteralPath $_.PSPath -Recurse -Force -ErrorAction SilentlyContinue }   # left by an aborted run
$settingsRoot = "Software\$settingsPrefix" + [guid]::NewGuid().ToString('N')
$env:DEGHOSTER_SETTINGS_ROOT = $settingsRoot

Write-Host "==> Starting the unattended run (hands off mouse and keyboard)..." -ForegroundColor Cyan
Write-Host "    Settings for this run: HKCU\$settingsRoot (your own settings stay untouched)"
$driverArgs = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "$repo\tools\vm-driver.ps1", '-Bin', $bin)
if ($DpiOnly) { $driverArgs += '-DpiOnly' }
try {
    & $occ `
        --sources "$repo\src" `
        --modules "$bin" `
        --cover_children --quiet `
        --export_type "cobertura:$out\coverage-vm.xml" `
        -- powershell @driverArgs
    $driverExit = $LASTEXITCODE
} finally {
    Remove-Item -LiteralPath "HKCU:\$settingsRoot" -Recurse -Force -ErrorAction SilentlyContinue
    Remove-Item Env:\DEGHOSTER_SETTINGS_ROOT -ErrorAction SilentlyContinue
}
if ($driverExit -ne 0) { throw "The driver reported failed checks (exit $driverExit); coverage not stored." }

# Commit these two files: the build server merges them into its combined report.
if ($DpiOnly) { return }
& (Join-Path $PSScriptRoot 'coverage-vm-store.ps1') -In "$out\coverage-vm.xml"
