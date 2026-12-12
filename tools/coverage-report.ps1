# Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
  Builds the two coverage reports: the CI's own tests, and the same combined with
  the tests that cannot run on the build server.

.DESCRIPTION
  Some tests need a real desktop with a mouse cursor (category InteractiveInput)
  or the unattended "manual" run (tools\coverage-manual.ps1). They run locally, and their results are
  committed under tests\coverage-data (tools\coverage.ps1 and coverage-manual.ps1
  write them). This script

    * normalizes the CI report (-Ci) with coverage-normalize.ps1,
    * leaves out the committed results for every source file that has changed since
      they were recorded (its line numbers would no longer fit) and says which,
    * writes coverage\report-ci (CI tests only) and coverage\report-combined (CI +
      local + manual) with ReportGenerator, and
    * adds both totals to the GitHub job summary when run in Actions.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Ci,
    [string]$OutDir = 'coverage',
    # Fail below 100 % (the CI's Coverage job).
    [switch]$Gate
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$out = [IO.Path]::GetFullPath($(if ([IO.Path]::IsPathRooted($OutDir)) { $OutDir } else { Join-Path (Get-Location) $OutDir }))
New-Item -ItemType Directory -Path $out -Force | Out-Null

Import-Module (Join-Path $PSScriptRoot 'CodeTokens.psm1') -Force

$ciNorm = Join-Path $out 'ci.cobertura.xml'
& (Join-Path $PSScriptRoot 'coverage-normalize.ps1') -In $Ci -Out $ciNorm

# The committed results, without the files that changed since.
$extras = @()
$notes = @()
$dataDir = Join-Path $repo 'tests\coverage-data'
foreach ($report in @(Get-ChildItem $dataDir -Filter '*.cobertura.xml' -ErrorAction SilentlyContinue)) {
    $name = $report.Name -replace '\.cobertura\.xml$', ''
    $fpFile = Join-Path $dataDir "$name.fingerprint.json"
    if (-not (Test-Path $fpFile)) { $notes += "* ``$name``: no fingerprint, left out"; continue }
    $fp = Get-Content $fpFile -Raw | ConvertFrom-Json
    $stale = New-Object 'System.Collections.Generic.HashSet[string]'
    foreach ($p in $fp.PSObject.Properties) {
        $path = Join-Path $repo $p.Name
        $now = if (Test-Path $path) { git -C $repo hash-object -- $path } else { '' }
        if ($now -ne $p.Value) { [void]$stale.Add($p.Name) }
    }
    # Changed in comments or formatting only: the hits move to the new line numbers.
    $maps = @{}
    foreach ($file in @($stale)) {
        $path = Join-Path $repo $file
        if (-not (Test-Path $path)) { continue }
        $old = Get-GitBlobText $repo $fp.$file
        if ($null -eq $old) { continue }
        $map = Get-CodeLineMap $old ([IO.File]::ReadAllText($path)) $file
        if ($null -ne $map) { $maps[$file] = $map; [void]$stale.Remove($file) }
    }
    [xml]$x = Get-Content $report.FullName -Raw
    foreach ($cls in @($x.SelectNodes('//class'))) {
        $file = $cls.GetAttribute('filename')
        if ($stale.Contains($file)) { [void]$cls.ParentNode.RemoveChild($cls); continue }
        if (-not $maps.ContainsKey($file)) { continue }
        $map = $maps[$file]
        $hits = @{}
        foreach ($line in @($cls.SelectNodes('lines/line'))) {
            $from = [int]$line.GetAttribute('number')
            if (-not $map.ContainsKey($from)) { continue }
            foreach ($n in $map[$from]) { $hits[$n] = [Math]::Max([int]$hits[$n], [int]$line.GetAttribute('hits')) }
        }
        $lines = $cls.SelectSingleNode('lines')
        $lines.RemoveAll()
        foreach ($n in ($hits.Keys | Sort-Object)) {
            $e = $x.CreateElement('line')
            $e.SetAttribute('number', [string]$n)
            $e.SetAttribute('hits', [string]$hits[$n])
            [void]$lines.AppendChild($e)
        }
        foreach ($m in @($cls.SelectNodes('methods/method'))) { [void]$m.ParentNode.RemoveChild($m) }
    }
    $filtered = Join-Path $out "$name.cobertura.xml"
    $x.Save($filtered)
    $extras += $filtered
    if ($stale.Count) {
        $notes += "* ``$name``: left out for changed files (re-run the local coverage): " + (($stale | Sort-Object) -join ', ')
    } elseif ($maps.Count) {
        $notes += "* ``$name``: included (line numbers moved for files changed in comments or formatting only)"
    } else {
        $notes += "* ``$name``: included"
    }
}

function New-Report([string[]]$reports, [string]$dir, [string]$title) {
    Push-Location $repo
    try {
        dotnet tool run reportgenerator "-reports:$($reports -join ';')" "-targetdir:$dir" `
            "-reporttypes:Html;TextSummary" "-sourcedirs:$repo" "-title:$title" "-verbosity:Warning"
        if ($LASTEXITCODE -ne 0) { throw "ReportGenerator failed for $title." }
    } finally { Pop-Location }
    $summary = Get-Content (Join-Path $dir 'Summary.txt') -Raw
    if ($summary -match 'Line coverage:\s*([\d.,]+%)') { return $Matches[1] }
    return '?'
}

$ciPct = New-Report @($ciNorm) (Join-Path $out 'report-ci') 'DeGhoster - CI tests'
$allPct = New-Report (@($ciNorm) + $extras) (Join-Path $out 'report-combined') 'DeGhoster - CI + local + manual tests'

# The gate: every report merged per file and line (x86 and x64 builds of a file
# count as one file), a line is covered if any run covered it. Lines holding only
# closing brackets are not code: the compiler attributes function epilogues and
# cleanup to them, there is no behaviour to test. There are no other exceptions.
$braces = '^\s*[})\]]+;?\s*(//.*)?$'
$valid = @{}
$covered = @{}
foreach ($r in @($ciNorm) + $extras) {
    [xml]$x = Get-Content $r -Raw
    foreach ($cls in @($x.SelectNodes('//class'))) {
        $file = $cls.GetAttribute('filename')
        foreach ($line in @($cls.SelectNodes('lines/line'))) {
            $key = "${file}:$($line.GetAttribute('number'))"
            $valid[$key] = $true
            if ([int]$line.GetAttribute('hits') -gt 0) { $covered[$key] = $true }
        }
    }
}
$text = @{}
$missing = @()
$codeLines = 0
foreach ($key in $valid.Keys) {
    $i = $key.LastIndexOf(':')
    $file = $key.Substring(0, $i)
    $n = [int]$key.Substring($i + 1)
    if (-not $text.ContainsKey($file)) {
        $path = Join-Path $repo $file
        $text[$file] = if (Test-Path $path) { [IO.File]::ReadAllLines($path) } else { @() }
    }
    $src = if ($n -ge 1 -and $n -le $text[$file].Count) { $text[$file][$n - 1] } else { '' }
    if ($src -match $braces) { continue }
    $codeLines++
    if (-not $covered.ContainsKey($key)) { $missing += [pscustomobject]@{ File = $file; Line = $n; Code = $src.Trim() } }
}
# A source file no run loaded at all would not show up as missing lines.
$measured = @{}
foreach ($key in $valid.Keys) { $measured[$key.Substring(0, $key.LastIndexOf(':'))] = $true }
# (A file of comments only, like the resource DLL stub, has no code to measure.)
$unmeasured = @(git -C $repo ls-files -- 'src/*.cpp' | Where-Object {
        -not $measured.ContainsKey($_) -and
        (([IO.File]::ReadAllText((Join-Path $repo $_)) -replace '//[^\n]*', '') -replace '\s', '').Length -gt 0
    })
$mergedPct = if ($codeLines) { [Math]::Floor(1000 * ($codeLines - $missing.Count) / $codeLines) / 10 } else { 0 }
$gateOk = ($missing.Count -eq 0) -and ($unmeasured.Count -eq 0)

$md = @(
    '### Coverage',
    '',
    '| Report | Line coverage |',
    '|---|---|',
    "| CI tests only (``report-ci``) | $ciPct |",
    "| CI + local + manual tests (``report-combined``) | $allPct |",
    "| **Gate:** all runs merged per line, closing-bracket lines not counted | **$mergedPct%** ($($codeLines - $missing.Count) of $codeLines lines) |",
    ''
) + $(if ($notes) { @('Committed local results (tests/coverage-data):', '') + $notes } else { @('No committed local results in tests/coverage-data.') })
if ($missing.Count) {
    $md += @('', "Lines not covered ($($missing.Count)):", '')
    $md += $missing | Sort-Object File, Line | ForEach-Object { "* ``$($_.File):$($_.Line)`` ``$($_.Code -replace '`', "'")``" }
}
if ($unmeasured.Count) {
    $md += @('', 'Source files no run measured:', '') + ($unmeasured | ForEach-Object { "* ``$_``" })
}
$md | ForEach-Object { Write-Host $_ }
if ($env:GITHUB_STEP_SUMMARY) { $md | Out-File -FilePath $env:GITHUB_STEP_SUMMARY -Append -Encoding utf8 }
if ($Gate -and -not $gateOk) { throw "Coverage gate: $mergedPct% - every line of src\ has to be covered." }
