# Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
  Stores the coverage of the test VM run in tests\coverage-data for the Coverage job.

.DESCRIPTION
  vm.cobertura.xml: the covered lines of -In per file under src/, paths relative to the repository.
  vm.fingerprint.json: the git blob id of every file under src/ as it was during the run; the Coverage
  job leaves out the lines of every file changed since, and the check "VM test is current" fails then.
#>
[CmdletBinding()]
param([string]$In = 'build\coverage-vm.xml')

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$data = Join-Path $repo 'tests\coverage-data'
New-Item -ItemType Directory -Path $data -Force | Out-Null

$path = if ([IO.Path]::IsPathRooted($In)) { $In } else { Join-Path $repo $In }
[xml]$x = Get-Content -LiteralPath $path -Raw
$hits = @{}
foreach ($cls in $x.SelectNodes('//class')) {
    $name = $cls.GetAttribute('filename').Replace('\', '/')
    $i = $name.LastIndexOf('/src/')
    if ($i -lt 0) { continue }
    $rel = $name.Substring($i + 1)
    if (-not $hits.ContainsKey($rel)) { $hits[$rel] = New-Object 'System.Collections.Generic.SortedSet[int]' }
    foreach ($line in $cls.SelectNodes('lines/line')) {
        if ([int]$line.GetAttribute('hits') -gt 0) { [void]$hits[$rel].Add([int]$line.GetAttribute('number')) }
    }
}

$out = New-Object Text.StringBuilder
[void]$out.AppendLine('<?xml version="1.0" encoding="utf-8"?>')
[void]$out.AppendLine('<coverage version="deghoster-vm"><packages><package name="vm"><classes>')
foreach ($rel in ($hits.Keys | Sort-Object)) {
    [void]$out.AppendLine("<class name=`"$rel`" filename=`"$rel`"><lines>")
    foreach ($n in $hits[$rel]) { [void]$out.AppendLine("<line number=`"$n`" hits=`"1`"/>") }
    [void]$out.AppendLine('</lines></class>')
}
[void]$out.AppendLine('</classes></package></packages></coverage>')
$utf8 = New-Object Text.UTF8Encoding($false)
[IO.File]::WriteAllText((Join-Path $data 'vm.cobertura.xml'), $out.ToString().Replace("`r`n", "`n"), $utf8)

# Untracked files too: a file created for this change may not be added yet.
$files = @(git -C $repo ls-files --cached --others --exclude-standard -- src | Sort-Object -Unique)
if ($LASTEXITCODE -ne 0) { throw 'git ls-files failed.' }
$ids = @(git -C $repo hash-object -- ($files | ForEach-Object { Join-Path $repo $_ }))
if ($LASTEXITCODE -ne 0) { throw 'git hash-object failed.' }
$json = New-Object Text.StringBuilder
[void]$json.AppendLine('{')
for ($i = 0; $i -lt $files.Count; $i++) {
    $comma = if ($i -lt $files.Count - 1) { ',' } else { '' }
    [void]$json.AppendLine("  `"$($files[$i])`": `"$($ids[$i])`"$comma")
}
[void]$json.AppendLine('}')
[IO.File]::WriteAllText((Join-Path $data 'vm.fingerprint.json'), $json.ToString().Replace("`r`n", "`n"), $utf8)
Write-Host "wrote tests\coverage-data\vm.cobertura.xml and vm.fingerprint.json"
