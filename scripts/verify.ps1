#requires -Version 5.1
# Independent verification of a release. No executables are run or extracted.
[CmdletBinding()]
param(
    [Alias('Dist','DistDir')][string]$Directory,
    [string]$Version,
    [ValidateNotNullOrEmpty()][ValidatePattern('\A[0-9a-fA-F]{40}\z')][string]$SignThumbprint,
    [switch]$RequireTimestamp,
    [switch]$SelfSigned
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if ($RequireTimestamp -and !$SignThumbprint) { throw '-RequireTimestamp requires -SignThumbprint' }
if ($SelfSigned -and !$SignThumbprint) { throw '-SelfSigned requires -SignThumbprint' }
. "$PSScriptRoot\signatures.ps1"
$root = Split-Path -Parent $PSScriptRoot
. "$PSScriptRoot\locations.ps1"
$temp = Join-Path $root 'build\release-tmp'
$oldTemp = $env:TEMP
$oldTmp = $env:TMP

function Assert-ReleasePE([string]$Path) {
    $reader = [IO.BinaryReader]::new([IO.File]::OpenRead($Path))
    try {
        if ($reader.ReadUInt16() -ne 0x5A4D) { throw "Missing DOS header: $Path" }
        $reader.BaseStream.Position = 60
        $nt = $reader.ReadInt32()
        if ($nt -lt 64 -or $nt -gt $reader.BaseStream.Length - 96) { throw "Invalid PE offset: $Path" }
        $reader.BaseStream.Position = $nt
        if ($reader.ReadUInt32() -ne 0x4550 -or $reader.ReadUInt16() -ne 0x8664) {
            throw "Not a Windows AMD64 PE: $Path"
        }
        $reader.BaseStream.Position = $nt + 22
        $characteristics = $reader.ReadUInt16()
        if (($characteristics -band 0x2002) -ne 2 -or $reader.ReadUInt16() -ne 0x020B) {
            throw "Not a PE32+ executable: $Path"
        }
        $reader.BaseStream.Position = $nt + 24 + 68
        if ($reader.ReadUInt16() -ne 2) { throw "Expected a Windows GUI executable: $Path" }
    } finally { $reader.Dispose() }

    $info = [Diagnostics.FileVersionInfo]::GetVersionInfo($Path)
    if ($info.ProductName.TrimEnd() -cne 'ICM' -or $info.ProductVersion.TrimEnd() -cne $Version -or
        $info.FileVersion.TrimEnd() -notin @($Version, "$Version.0") -or
        "$($info.FileMajorPart).$($info.FileMinorPart).$($info.FileBuildPart).$($info.FilePrivatePart)" -ne "$Version.0") {
        throw "Expected ICM $Version, got $($info.ProductName) $($info.ProductVersion), file $($info.FileVersion): $Path"
    }
    # Verification needs only the expected signer, never the signing key.
    if ($SignThumbprint) {
        Assert-ICMFileSignature -Path $Path -SignThumbprint $SignThumbprint -RequireTimestamp:$RequireTimestamp -SelfSigned:$SelfSigned
    }
}

function Assert-PortableArchive([string]$Path, [string]$PortableHash) {
    $zip = [IO.Compression.ZipFile]::OpenRead($Path)
    try {
        $expected = @{'ICM.exe' = $PortableHash}
        if ($zip.Entries.Count -eq 2) {
            $guide = Join-Path $root 'installer\Guide.html'
            $expected['Guide.html'] = (Get-FileHash -LiteralPath $guide -Algorithm SHA256).Hash
        }
        if ($zip.Entries.Count -ne $expected.Count) { throw 'Unexpected portable ZIP entry count' }
        foreach ($entry in $zip.Entries) {
            $name = $entry.FullName
            if ($name -cnotin $expected.Keys -or $entry.Length -gt 128MB) {
                throw "Unexpected, oversized or duplicate ZIP entry: $name"
            }
            # Hash the decompressed bytes, including the actual executable we
            # already checked as PE32+. Never write any archive-provided path.
            $stream = $entry.Open()
            try { $digest = (Get-FileHash -InputStream $stream -Algorithm SHA256).Hash }
            finally { $stream.Dispose() }
            if ($digest -ne $expected[$name]) { throw "Different bytes inside ZIP: $name" }
            $expected.Remove($name)
        }
        if ($expected.Count) { throw 'Portable ZIP is incomplete' }
    } finally { $zip.Dispose() }
}

try {
    [void][IO.Directory]::CreateDirectory($temp)
    $env:TEMP = $env:TMP = $temp
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    if (!$Version) { $Version = (Get-Content -LiteralPath (Join-Path $root 'VERSION') -Raw).Trim() }
    if ($Version -cnotmatch '\A(?:0|[1-9][0-9]{0,4})(?:\.(?:0|[1-9][0-9]{0,4})){2}\z') { throw 'Invalid release version' }
    if (!$Directory) { $Directory = Get-ICMDistribution $root }
    $Directory = (Get-Item -LiteralPath $Directory).FullName
    $setup = "ICM-Setup-$Version-x64.exe"
    $portable = "ICM-Portable-$Version-x64.zip"
    $products = @('ICM.exe', $setup, $portable)
    $sums = @(Get-Content -LiteralPath (Join-Path $Directory 'SHA256SUMS.txt'))
    if ($sums.Count -ne 3) { throw 'Expected exactly three SHA-256 entries' }
    $verified = @{}
    foreach ($line in $sums) {
        if ($line -notmatch '\A([0-9a-f]{64})  (.+)\z') { throw 'Malformed SHA256SUMS.txt' }
        $hash = $Matches[1]
        $name = $Matches[2]
        if ($name -cnotin $products -or $verified.ContainsKey($name)) { throw "Unexpected or duplicate filename: $name" }
        $file = Get-Item -LiteralPath (Join-Path $Directory $name)
        if ($file.PSIsContainer -or ($file.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "Expected a regular file: $name"
        }
        $actual = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash
        if ($actual -ne $hash) { throw "SHA-256 mismatch: $name" }
        $verified[$name] = $actual
    }
    Assert-ReleasePE (Join-Path $Directory 'ICM.exe')
    Assert-ReleasePE (Join-Path $Directory $setup)
    Assert-ICMReleaseLabel (Join-Path $Directory $setup)
    Assert-ICMReleaseLabel (Join-Path $Directory 'ICM.exe')
    Assert-PortableArchive (Join-Path $Directory $portable) $verified['ICM.exe']
    if ($SignThumbprint) {
        Write-Host 'PASS  Authenticode signer for portable EXE, identical ZIP copy and installer'
    }
    Write-Host "PASS  ICM $Version x64, PE versions, portable archive contents and all three SHA-256 digests"
} finally {
    $env:TEMP = $oldTemp
    $env:TMP = $oldTmp
}
