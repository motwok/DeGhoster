# Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
  Source checks for CI: license header, no raw non-ASCII characters in code, and
  string catalogs that match.

.DESCRIPTION
  - Every C++, resource, C#, PowerShell (script and module) and WiX source names its license
    (SPDX-License-Identifier: AGPL-3.0-or-later) near the top.
  - Code holds no raw non-ASCII character; write it as an escape (\uXXXX). The
    string catalogs (src/DeGhoster/strings_*.rc) are data and may hold UTF-8.
  - Every catalog defines exactly the string ids of strings_en.rc, every id that
    resource.h declares is in strings_en.rc, and every catalog is built
    (cmake/Languages.cmake).

  Runs on Windows PowerShell 5.1 and PowerShell 7. Exit code 1 lists every finding.
#>
[CmdletBinding()]
param()

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot

$spdx       = 'SPDX-License-Identifier: AGPL-3.0-or-later'
$headerExt  = @('.cpp', '.h', '.rc', '.cs', '.ps1', '.psm1', '.wxs')
$codeExt    = $headerExt + @('.in', '.cmake', '.def', '.cmd', '.manifest', '.csproj')
$catalogDir = 'src/DeGhoster/'
$isCatalog  = { param($f) $f.StartsWith($catalogDir) -and ([IO.Path]::GetFileName($f) -like 'strings_*.rc') }

$files = @(git -C $repo ls-files -co --exclude-standard)
if ($LASTEXITCODE -ne 0) { throw 'git ls-files failed.' }
$files = @($files | Where-Object { Test-Path -LiteralPath (Join-Path $repo $_) -PathType Leaf })

$errors = New-Object System.Collections.Generic.List[string]
$utf8 = New-Object Text.UTF8Encoding($false, $true)

foreach ($f in $files) {
    $ext = [IO.Path]::GetExtension($f).ToLowerInvariant()
    $isCode = $codeExt -contains $ext -or [IO.Path]::GetFileName($f) -eq 'CMakeLists.txt'
    if (-not $isCode) { continue }
    $text = [IO.File]::ReadAllText((Join-Path $repo $f))

    if ($headerExt -contains $ext -or $f -eq 'src/Version.h.in') {
        $top = ($text -split "`n" | Select-Object -First 20) -join "`n"
        if (-not $top.Contains($spdx)) { $errors.Add("${f}: no '$spdx' in the first 20 lines") }
    }

    if (-not (& $isCatalog $f)) {
        $lines = $text -split "`n"
        for ($i = 0; $i -lt $lines.Count; $i++) {
            if ($lines[$i] -match '[^\x00-\x7F]') {
                $errors.Add("${f}:$($i + 1): raw non-ASCII character; write it as an escape")
            }
        }
    }
}

# String catalogs.
function Get-Ids([string]$path) {
    $ids = New-Object 'System.Collections.Generic.HashSet[string]'
    foreach ($m in [regex]::Matches([IO.File]::ReadAllText($path), '(?m)^\s*(IDS_\w+)\s')) { [void]$ids.Add($m.Groups[1].Value) }
    , $ids
}
$catalogs = @($files | Where-Object { & $isCatalog $_ })
$en = Get-Ids (Join-Path $repo "${catalogDir}strings_en.rc")
$declared = New-Object 'System.Collections.Generic.HashSet[string]'
foreach ($m in [regex]::Matches([IO.File]::ReadAllText((Join-Path $repo "${catalogDir}resource.h")), '(?m)^#define\s+(IDS_\w+)\s')) {
    [void]$declared.Add($m.Groups[1].Value)
}
foreach ($id in $declared) { if (-not $en.Contains($id)) { $errors.Add("strings_en.rc: $id (declared in resource.h) is missing") } }
$built = [IO.File]::ReadAllText((Join-Path $repo 'cmake/Languages.cmake'))
foreach ($c in $catalogs) {
    $name = [IO.Path]::GetFileName($c)
    if ($name -ne 'strings_en.rc' -and -not $built.Contains("=$name""")) { $errors.Add("${c}: not listed in cmake/Languages.cmake") }
    try { [void]$utf8.GetString([IO.File]::ReadAllBytes((Join-Path $repo $c))) }
    catch { $errors.Add("${c}: not valid UTF-8"); continue }
    $ids = Get-Ids (Join-Path $repo $c)
    foreach ($id in $en)  { if (-not $ids.Contains($id)) { $errors.Add("${c}: $id is missing") } }
    foreach ($id in $ids) { if (-not $en.Contains($id)) { $errors.Add("${c}: $id is not in strings_en.rc") } }
}

if ($errors.Count) {
    $errors | ForEach-Object { Write-Host $_ }
    Write-Host "$($errors.Count) finding(s)."
    exit 1
}
Write-Host "Source checks passed ($($files.Count) files, $($catalogs.Count) catalogs)."
