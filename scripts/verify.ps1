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

function Test-ICMArtifactRole([string]$Path, [switch]$Installer) {
    # Check loader metadata and application channels without loading either
    # image into the process. Keep enough overlap for a split marker.
    $encoding = if ($Installer) { [Text.Encoding]::ASCII } else { [Text.Encoding]::Unicode }
    $reader = [IO.StreamReader]::new($Path, $encoding, $false)
    try {
        $chunk = [char[]]::new(32768)
        $tail = ''
        $tray = $window = $false
        while (($n = $reader.Read($chunk, 0, $chunk.Length)) -gt 0) {
            $text = $tail + [string]::new($chunk, 0, $n)
            if ($Installer) {
                if ($text.Contains('Inno Setup Setup Data (')) { return $true }
            } else {
                # Older preview builds had the portable channel markers too.
                if ($text -cmatch 'ICM\.Network\.(Tray|Window)\.1\.(Development|Installed|Preview|Portable\.Test)' -or
                    $text.Contains("--preview`0") -or $text.Contains("--soak`0")) {
                    return $false
                }
                $tray = $tray -or $text.Contains("ICM.Network.Tray.1.Portable`0")
                $window = $window -or $text.Contains("ICM.Network.Window.1.Portable`0")
            }
            $tail = $text.Substring([Math]::Max(0, $text.Length - 64))
        }
        return $tray -and $window
    } finally { $reader.Dispose() }
}

function Assert-ReleasePE([string]$Path, [switch]$Installer) {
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
    # Both files have the same version and product name. Check the Inno
    # loader and the untagged portable channel independently of the manifest.
    if ($Installer) {
        if (([string]$info.CompanyName).TrimEnd() -cne 'ICM' -or
            ([string]$info.OriginalFilename).TrimEnd() -ceq 'ICM.exe' -or
            !(Test-ICMArtifactRole $Path -Installer)) {
            throw "Expected the Inno Setup installer: $Path"
        }
    } else {
        if ($info.OriginalFilename -cne 'ICM.exe' -or $info.InternalName -cne 'ICM' -or
            !(Test-ICMArtifactRole $Path)) {
            throw "Expected the portable application: $Path"
        }
    }
    # Verification needs only the expected signer, never the signing key.
    if ($SignThumbprint) {
        Assert-ICMFileSignature -Path $Path -SignThumbprint $SignThumbprint -RequireTimestamp:$RequireTimestamp -SelfSigned:$SelfSigned
    }
}

function Assert-PortableArchive([string]$Path, [string]$PortableHash) {
    $zip = [IO.Compression.ZipFile]::OpenRead($Path)
    try {
        $guide = Join-Path $root 'installer\Guide.html'
        $expected = @{
            'ICM.exe' = $PortableHash
            'Guide.html' = (Get-FileHash -LiteralPath $guide -Algorithm SHA256).Hash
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
    if ($verified['ICM.exe'] -eq $verified[$setup]) { throw 'Installer and application are identical' }
    Assert-ReleasePE (Join-Path $Directory 'ICM.exe')
    Assert-ReleasePE (Join-Path $Directory $setup) -Installer
    Assert-ICMReleaseLabel (Join-Path $Directory $setup)
    Assert-ICMReleaseLabel (Join-Path $Directory 'ICM.exe')
    Assert-PortableArchive (Join-Path $Directory $portable) $verified['ICM.exe']
    if ($SignThumbprint) {
        Write-Host 'PASS  Authenticode signer for portable EXE, identical ZIP copy and installer'
    }
    Write-Host "PASS  ICM $Version x64, PE versions and roles, portable archive contents and all three SHA-256 digests"
} finally {
    $env:TEMP = $oldTemp
    $env:TMP = $oldTmp
}
