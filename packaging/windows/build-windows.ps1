# Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
# Builds the Windows packages from the release programs: the MSI (per user or per machine, one feature per
# UI language) and the portable ZIP. Both come from one staged payload, so they hold the same files.
# Usage: build-windows.ps1 -BinDir <dir> -Version X.Y.Z -OutDir <dir>
param(
    [Parameter(Mandatory)] [string] $BinDir,
    [Parameter(Mandatory)] [string] $Version,
    [Parameter(Mandatory)] [string] $OutDir
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$root = Resolve-Path "$PSScriptRoot\..\.."
$here = $PSScriptRoot
New-Item -ItemType Directory -Force $OutDir | Out-Null
$OutDir = Resolve-Path $OutDir
$BinDir = Resolve-Path $BinDir

if ($Version -notmatch '^(\d+)\.(\d+)\.(\d+)') { throw "Version '$Version' does not start with X.Y.Z." }
$mmp = "$($Matches[1]).$($Matches[2]).$($Matches[3])"
$versionCsv = "$($Matches[1]),$($Matches[2]),$($Matches[3]),0"

# The programs that ship; the UI languages are added per culture folder.
$payload = @('DeGhoster.exe', 'DeGhoster.Hook64.dll', 'DeGhoster.Hook32.dll', 'DeGhoster.Helper32.exe',
    'DeGhoster.Helper64.exe', 'LICENSE.txt', 'NOTICE.txt')
foreach ($f in $payload) {
    if (-not (Test-Path (Join-Path $BinDir $f))) { throw "Missing $f in ${BinDir}: build the x86 and x64 release presets first." }
}
$cultures = @(Get-ChildItem $BinDir -Directory |
        Where-Object { $_.Name -match '^[A-Za-z]{2,3}(-[A-Za-z0-9]+)*$' -and (Test-Path (Join-Path $_.FullName 'DeGhoster.exe.mui')) } |
        ForEach-Object Name | Sort-Object)
if ($cultures -notcontains 'en-US') { throw "en-US\DeGhoster.exe.mui missing in $BinDir." }

$stage = Join-Path ([IO.Path]::GetTempPath()) "deghoster-stage-$PID"
$work = Join-Path ([IO.Path]::GetTempPath()) "deghoster-wix-$PID"
New-Item -ItemType Directory -Force $stage, $work | Out-Null
Push-Location $root
try {
    foreach ($f in $payload) { Copy-Item (Join-Path $BinDir $f) $stage }
    foreach ($c in $cultures) {
        New-Item -ItemType Directory (Join-Path $stage $c) | Out-Null
        Copy-Item (Join-Path $BinDir "$c\DeGhoster.exe.mui") (Join-Path $stage $c)
    }

    # The portable ZIP: the staged files at the archive root.
    $zip = Join-Path $OutDir "DeGhoster-$Version-win-x64.zip"
    Remove-Item $zip -ErrorAction SilentlyContinue
    Compress-Archive -Path "$stage\*" -DestinationPath $zip -CompressionLevel Optimal

    # The license as RTF for the license page of the installer.
    $sb = [Text.StringBuilder]::new('{\rtf1\ansi\ansicpg1252\deff0{\fonttbl{\f0\fnil\fcharset0 Segoe UI;}}\fs18' + "`r`n")
    foreach ($ch in (Get-Content "$root\LICENSE" -Raw).ToCharArray()) {
        switch ($ch) {
            "`r" { }
            "`n" { [void]$sb.Append('\par ') }
            "`t" { [void]$sb.Append('\tab ') }
            '\' { [void]$sb.Append('\\') }
            '{' { [void]$sb.Append('\{') }
            '}' { [void]$sb.Append('\}') }
            default { if ([int]$ch -gt 127) { [void]$sb.Append("\u$([int]$ch)?") } else { [void]$sb.Append($ch) } }
        }
    }
    [void]$sb.Append('}')
    [IO.File]::WriteAllText("$work\License.rtf", $sb.ToString(), [Text.Encoding]::ASCII)

    # The UI languages: en-US always, every other one a feature of its own.
    $lang = [Text.StringBuilder]::new()
    [void]$lang.AppendLine('<?xml version="1.0" encoding="UTF-8"?>')
    [void]$lang.AppendLine('<Wix xmlns="http://wixtoolset.org/schemas/v4/wxs">')
    [void]$lang.AppendLine('  <Fragment>')
    [void]$lang.AppendLine('    <DirectoryRef Id="APPLICATIONFOLDER">')
    foreach ($c in $cultures) { [void]$lang.AppendLine("      <Directory Id=`"dir_$($c -replace '-', '_')`" Name=`"$c`" />") }
    [void]$lang.AppendLine('    </DirectoryRef>')
    [void]$lang.AppendLine('  </Fragment>')
    [void]$lang.AppendLine('  <Fragment>')
    [void]$lang.AppendLine('    <ComponentGroup Id="CoreLangComponents">')
    [void]$lang.AppendLine('      <Component Directory="dir_en_US" Id="cmp_mui_en_US">')
    [void]$lang.AppendLine("        <File Id=`"fil_mui_en_US`" Source=`"$stage\en-US\DeGhoster.exe.mui`" />")
    [void]$lang.AppendLine('      </Component>')
    [void]$lang.AppendLine('    </ComponentGroup>')
    [void]$lang.AppendLine('  </Fragment>')
    [void]$lang.AppendLine('  <Fragment>')
    [void]$lang.AppendLine('    <FeatureGroup Id="LanguageFeatures">')
    foreach ($c in $cultures | Where-Object { $_ -ne 'en-US' }) {
        $id = $c -replace '-', '_'
        $title = [Security.SecurityElement]::Escape("$([Globalization.CultureInfo]::GetCultureInfo($c).EnglishName) ($c)")
        [void]$lang.AppendLine("      <Feature Id=`"lang_$id`" Title=`"$title`" Level=`"1`" AllowAdvertise=`"no`">")
        [void]$lang.AppendLine("        <Component Directory=`"dir_$id`" Id=`"cmp_mui_$id`">")
        [void]$lang.AppendLine("          <File Id=`"fil_mui_$id`" Source=`"$stage\$c\DeGhoster.exe.mui`" />")
        [void]$lang.AppendLine('        </Component>')
        [void]$lang.AppendLine('      </Feature>')
    }
    [void]$lang.AppendLine('    </FeatureGroup>')
    [void]$lang.AppendLine('  </Fragment>')
    [void]$lang.AppendLine('</Wix>')
    [IO.File]::WriteAllText("$work\Languages.wxs", $lang.ToString(), [Text.UTF8Encoding]::new($false))

    # WiX from dotnet-tools.json, its extensions in the same version.
    dotnet tool restore | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'dotnet tool restore failed.' }
    $wixVersion = ((dotnet tool run wix --version) -split '\+')[0].Trim()
    dotnet tool run wix eula accept wix7 | Out-Null
    $extensions = dotnet tool run wix extension list
    foreach ($extension in 'WixToolset.Util.wixext', 'WixToolset.UI.wixext') {
        if (-not ($extensions -match "$extension $wixVersion")) {
            dotnet tool run wix extension add "$extension/$wixVersion" | Out-Null
            if ($LASTEXITCODE -ne 0) { throw "wix extension add $extension failed." }
        }
    }
    $msi = Join-Path $OutDir "DeGhoster-$Version-win-x64.msi"
    dotnet tool run wix build -arch x64 -ext WixToolset.UI.wixext -ext WixToolset.Util.wixext -pdbtype none `
        -d "Version=$mmp" -d "VersionCsv=$versionCsv" -d "ProductVersion4=$Version" -d "StageDir=$stage" `
        -d "LicenseRtf=$work\License.rtf" -d "AssetsDir=$root\assets" -d 'ProjectUrl=https://github.com/motwok/DeGhoster' `
        -o $msi "$here\DeGhoster.wxs" "$work\Languages.wxs"
    if ($LASTEXITCODE -ne 0) { throw "wix build failed: $msi" }
    Get-ChildItem $OutDir -Filter "DeGhoster-$Version-*" | ForEach-Object Name
}
finally {
    Pop-Location
    Remove-Item -Recurse -Force $stage, $work -ErrorAction SilentlyContinue
}
