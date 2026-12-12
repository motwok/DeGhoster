# Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
# The formerly manual test: tools\manual-driver.ps1 drives DeGhoster with the real mouse under
# OpenCppCoverage. Stores the result in tests\coverage-data\manual.* for the build server's gate.

[CmdletBinding()]
param([switch]$DpiOnly, [switch]$NoBuild, [switch]$OnThisDesktop)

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
# - which the Manual test check would still accept as current. So refuse to start.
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
$out   = Join-Path $repo 'build'

if (-not $NoBuild) {
    Write-Host "==> Building the debug presets (x86 + x64)..." -ForegroundColor Cyan
    foreach ($a in 'x86', 'x64') {
        cmd /c "cd /d `"$repo`" && tools\win-env.cmd $a cmake --preset windows-$a-debug && tools\win-env.cmd $a cmake --build --preset windows-$a-debug"
        if ($LASTEXITCODE -ne 0) { throw "The $a build failed." }
    }
}

# A throwaway settings root, like the integration tests use. The run toggles eyes
# on real windows too (a WhatsApp ghost is listed next to the simulators), and
# against the user's own HKCU\Software\DeGhoster that switched WhatsApp off for
# good. DeGhoster and the driver read the root from DEGHOSTER_SETTINGS_ROOT, which
# every process started below inherits.
$settingsPrefix = 'DeGhoster_Manual_'
Get-ChildItem HKCU:\Software -ErrorAction SilentlyContinue |
    Where-Object { $_.PSChildName -like "$settingsPrefix*" } |
    ForEach-Object { Remove-Item -LiteralPath $_.PSPath -Recurse -Force -ErrorAction SilentlyContinue }   # left by an aborted run
$settingsRoot = "Software\$settingsPrefix" + [guid]::NewGuid().ToString('N')
$env:DEGHOSTER_SETTINGS_ROOT = $settingsRoot

Write-Host "==> Starting the unattended run (hands off mouse and keyboard)..." -ForegroundColor Cyan
Write-Host "    Settings for this run: HKCU\$settingsRoot (your own settings stay untouched)"
$driverArgs = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "$repo\tools\manual-driver.ps1")
if ($DpiOnly) { $driverArgs += '-DpiOnly' }
try {
    & $occ `
        --sources "$repo\src" `
        --modules "$repo\build" `
        --cover_children --quiet `
        --export_type "cobertura:$out\coverage-manual.xml" `
        -- powershell @driverArgs
    $driverExit = $LASTEXITCODE
} finally {
    Remove-Item -LiteralPath "HKCU:\$settingsRoot" -Recurse -Force -ErrorAction SilentlyContinue
    Remove-Item Env:\DEGHOSTER_SETTINGS_ROOT -ErrorAction SilentlyContinue
}
if ($driverExit -ne 0) { throw "The driver reported failed checks (exit $driverExit); coverage not stored." }

# Commit these two files: the build server merges them into its combined report.
Write-Host "==> Storing the manual run's coverage in tests\coverage-data..." -ForegroundColor Cyan
& (Join-Path $PSScriptRoot 'coverage-normalize.ps1') -In "$out\coverage-manual.xml" `
    -Out "$repo\tests\coverage-data\manual.cobertura.xml" `
    -Fingerprint "$repo\tests\coverage-data\manual.fingerprint.json" -CoveredOnly
