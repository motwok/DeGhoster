# Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
  Smoke test of the built MSI: install per user, start, quit, uninstall.

.DESCRIPTION
  Installs dist\*.msi silently for the current user and checks what a user gets:
  the program files, the English MUI, the autostart entry with --taskbar, a
  DeGhoster that starts and quits on --quit, and an uninstall that removes the
  files and the autostart entry again. Uninstalls in any case.

  Needs an interactive desktop (the CI Windows runner has one). DeGhoster must
  not be running.
#>
[CmdletBinding()]
param([string]$Msi)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot

if (-not $Msi) {
    $found = @(Get-ChildItem (Join-Path $repo 'dist') -Filter *.msi)
    if ($found.Count -ne 1) { throw "Expected exactly one MSI in dist\, found $($found.Count)." }
    $Msi = $found[0].FullName
}

Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class SmokeWin {
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindowW(string cls, string title);
}
'@

$dir    = Join-Path $env:LOCALAPPDATA 'Apps\DeGhoster'
$exe    = Join-Path $dir 'DeGhoster.exe'
$runKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
$logDir = Join-Path $repo 'build'
$failed = New-Object System.Collections.Generic.List[string]

function Check([string]$what, [bool]$ok) {
    Write-Host ("  [{0}] {1}" -f $(if ($ok) { 'OK  ' } else { 'FAIL' }), $what)
    if (-not $ok) { $failed.Add($what) }
}
function Wait-For([scriptblock]$cond, [int]$seconds) {
    $deadline = (Get-Date).AddSeconds($seconds)
    while ((Get-Date) -lt $deadline) { if (& $cond) { return $true }; Start-Sleep -Milliseconds 250 }
    & $cond
}
function Invoke-Msi([string[]]$arguments) {
    (Start-Process msiexec.exe -ArgumentList $arguments -Wait -PassThru).ExitCode
}
function Get-RunValue {
    (Get-ItemProperty -Path $runKey -Name DeGhoster -ErrorAction SilentlyContinue) |
        ForEach-Object { $_.DeGhoster }
}

if (Get-Process DeGhoster -ErrorAction SilentlyContinue) { throw 'DeGhoster is running; quit it first.' }
# The uninstall at the end would remove a copy the user installed.
if (Test-Path $exe) { throw "DeGhoster is already installed in $dir; this test is for a clean machine (CI)." }

Write-Host "Installing $Msi"
$installed = $false
try {
    $code = Invoke-Msi @('/i', "`"$Msi`"", '/qn', '/l*v', "`"$logDir\smoke-install.log`"")
    Check "install exit code 0 (got $code)" ($code -eq 0)
    $installed = $code -eq 0
    Check "program installed to $dir" (Test-Path $exe)
    Check 'English MUI installed' (Test-Path (Join-Path $dir 'en-US\DeGhoster.exe.mui'))
    $run = Get-RunValue
    Check 'autostart entry starts the installed exe with --taskbar' ($run -and $run.Contains($exe) -and $run.Contains('--taskbar'))

    if (Test-Path $exe) {
        $p = Start-Process $exe -ArgumentList '--taskbar' -PassThru
        $up = Wait-For { [SmokeWin]::FindWindowW('DeGhosterMainWindow', [NullString]::Value) -ne [IntPtr]::Zero } 15
        Check 'DeGhoster starts and creates its main window' $up
        Check 'DeGhoster keeps running' (-not $p.HasExited)

        & $exe --quit
        $gone = Wait-For { $p.HasExited } 15
        Check 'DeGhoster quits on --quit' $gone
        if (-not $gone) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
    }
} finally {
    if ($installed -or (Test-Path $exe)) {
        Write-Host 'Uninstalling'
        $code = Invoke-Msi @('/x', "`"$Msi`"", '/qn', '/l*v', "`"$logDir\smoke-uninstall.log`"")
        Check "uninstall exit code 0 (got $code)" ($code -eq 0)
        Check 'program files removed' (-not (Test-Path $exe))
        Check 'autostart entry removed' (-not (Get-RunValue))
    }
}

if ($failed.Count) {
    Write-Host "$($failed.Count) check(s) failed; MSI logs: $logDir\smoke-*.log"
    exit 1
}
Write-Host 'MSI smoke test passed.'
