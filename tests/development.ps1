#requires -Version 5.1
# Exercise development and preview builds in a new project with its own prior release.
[CmdletBinding()]
param()
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. "$root\scripts\publication.ps1"
$build = Join-Path $root 'build'
[void][IO.Directory]::CreateDirectory($build)
Assert-ICMReleaseItem $build -Directory
$work = Join-Path $build ('dev-test-' + [guid]::NewGuid().ToString('N'))
[void](New-Item -ItemType Directory -Path $work)
Write-Host "Testing the development build in $work"
$dirs = [Collections.Generic.List[string]]::new()
$dirs.Add($work)
$owned = @{}
$generated = @('ICM.exe', 'icm.res', 'icm_build.h')
function Copy-DevelopmentFile([string]$Source, [string]$Destination) {
    Assert-ICMReleaseItem $Source
    [IO.File]::Copy($Source, $Destination)
    $owned[$Destination] = Get-ICMReleaseHash $Destination
}
foreach ($name in 'build.cmd','VERSION','ICM.rc') {
    Copy-DevelopmentFile (Join-Path $root $name) (Join-Path $work $name)
}
foreach ($name in 'assets','src') {
    $source = Join-Path $root $name
    Assert-ICMReleaseItem $source -Directory
    $dest = (New-Item -ItemType Directory -Path (Join-Path $work $name)).FullName
    $dirs.Add($dest)
    foreach ($item in Get-ChildItem -LiteralPath $source -File) {
        Copy-DevelopmentFile $item.FullName (Join-Path $dest $item.Name)
        if ($name -eq 'src' -and $item.Extension -eq '.cpp') { $generated += ($item.BaseName + '.obj') }
    }
}
$dist = (New-Item -ItemType Directory -Path (Join-Path $work 'dist')).FullName
$dirs.Add($dist)
$version = (Get-Content -Raw -LiteralPath (Join-Path $work 'VERSION')).Trim()
if ($version -cnotmatch '\A[0-9]{1,5}\.[0-9]{1,5}\.[0-9]{1,5}\z') { throw 'Unexpected test version' }
$lines = foreach ($name in 'ICM.exe',"ICM-Setup-$version-x64.exe","ICM-Portable-$version-x64.zip") {
    $file = Join-Path $dist $name
    [IO.File]::WriteAllText($file, "prior release $name")
    $owned[$file] = Get-ICMReleaseHash $file
    "$($owned[$file])  $name"
}
$manifest = Join-Path $dist 'SHA256SUMS.txt'
[IO.File]::WriteAllLines($manifest, [string[]]$lines, [Text.Encoding]::ASCII)
$owned[$manifest] = Get-ICMReleaseHash $manifest
$previous = @($env:ICM_VERSION, $env:ICM_TEST_TAG, $env:TEMP, $env:TMP, $env:_ICM_BUILD_OWNER)
try {
    $env:ICM_VERSION = $env:ICM_TEST_TAG = $env:_ICM_BUILD_OWNER = $null
    $env:TEMP = $env:TMP = $work
    & (Join-Path $work 'build.cmd')
    if ($LASTEXITCODE -ne 0) { throw "Development build failed: $LASTEXITCODE" }
    & (Join-Path $work 'build.cmd') preview
    if ($LASTEXITCODE -ne 0) { throw "Preview build failed: $LASTEXITCODE" }
} finally {
    $env:ICM_VERSION, $env:ICM_TEST_TAG, $env:TEMP, $env:TMP, $env:_ICM_BUILD_OWNER = $previous
}
$dev = Join-Path $work 'build\dev\ICM.exe'
$preview = Join-Path $work 'build\preview.exe'
function Assert-BuildChannel([string]$Path, [string]$Expected) {
    if ([Diagnostics.FileVersionInfo]::GetVersionInfo($Path).ProductVersion -cne $version) {
        throw "Unexpected $Expected version"
    }
    $image = [Text.Encoding]::Unicode.GetString([IO.File]::ReadAllBytes($Path))
    foreach ($prefix in 'ICM.Network.Tray.1','ICM.Network.Window.1','Local\ICM.Network.Tray.Start.1') {
        foreach ($channel in 'Development','Preview','Portable','Installed') {
            if ($image.Contains("$prefix.$channel`0") -ne ($channel -ceq $Expected)) {
                throw "Unexpected $Expected channel for $prefix"
            }
        }
    }
}
Assert-BuildChannel $dev Development
Assert-BuildChannel $preview Preview
Write-Host 'PASS  Isolated development tray class, window class and startup mutex'
Write-Host 'PASS  Preview build has its own tray class, window class and startup mutex'

# Validate the entire fixture before removing a single byte. Never discover
# cleanup candidates by recursively enumerating a directory after a build.
$dirs.Add((Join-Path $work 'build'))
$devDir = Split-Path -Parent $dev
$dirs.Add($devDir)
$previewDir = Join-Path $work 'build\preview'
$dirs.Add($previewDir)
Assert-ICMReleaseItem $build -Directory
foreach ($dir in $dirs) { Assert-ICMReleaseItem $dir -Directory }
$owned[$preview] = Get-ICMReleaseHash $preview
foreach ($name in $generated) {
    $path = Join-Path $devDir $name
    $owned[$path] = Get-ICMReleaseHash $path
    if ($name -ne 'ICM.exe') {
        $path = Join-Path $previewDir $name
        $owned[$path] = Get-ICMReleaseHash $path
    }
}
foreach ($dir in $dirs) {
    foreach ($entry in Get-ChildItem -LiteralPath $dir -Force) {
        if (!$owned.ContainsKey($entry.FullName) -and !$dirs.Contains($entry.FullName)) {
            throw "Unexpected fixture entry, keeping $work. Found $($entry.FullName)"
        }
    }
}
foreach ($path in $owned.Keys) {
    if (!$owned[$path] -or (Get-ICMReleaseHash $path) -ne $owned[$path]) {
        throw "Missing or changed fixture file, keeping $work. Expected $path"
    }
}
Write-Host 'PASS  Default development build preserved the executable, installer, ZIP and manifest'
foreach ($path in $owned.Keys) { [IO.File]::Delete($path) }
$dirs.Reverse()
foreach ($dir in $dirs) { [IO.Directory]::Delete($dir, $false) }
Write-Host 'PASS  Cleaned only this successful development fixture'
