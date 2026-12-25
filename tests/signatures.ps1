#requires -Version 7.4
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Directory,
    [Parameter(Mandatory)][ValidatePattern('\A[0-9a-fA-F]{40}\z')][string]$SignThumbprint
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. "$root\scripts\signatures.ps1"
$version = (Get-Content -LiteralPath "$root\VERSION" -Raw).Trim()
& "$root\scripts\verify.ps1" -Directory $Directory -SelfSigned -SignThumbprint $SignThumbprint

function Assert-Rejected([string]$Name,[scriptblock]$Test,[string]$ExpectedError) {
    try { & $Test } catch {
        if ($ExpectedError -and $_.Exception.Message -cne $ExpectedError) { throw }
        Write-Host "PASS  Rejected $Name"
        return
    }
    throw "Accepted $Name"
}

# Work on an in-memory copy and a new disposable file. Never execute it.
$wrong = $(if ($SignThumbprint[0] -eq '0') { '1' } else { '0' }) + $SignThumbprint.Substring(1)
foreach ($name in @('ICM.exe',"ICM-Setup-$version-x64.exe")) {
    $path = Join-Path $Directory $name
    Assert-Rejected "$name with another fingerprint" {
        Assert-ICMFileSignature $path $wrong -SelfSigned
    }
    $original = [IO.File]::ReadAllBytes($path)
    $nt = [BitConverter]::ToInt32($original,60)
    $table = [BitConverter]::ToUInt32($original,($nt+24+112+32))
    foreach ($index in @(1024,($table-16),($table+24))) {
        $copy = [byte[]]$original.Clone()
        $copy[$index] = $copy[$index] -bxor 1
        $temp = Join-Path ([IO.Path]::GetTempPath()) ('ICM-' + [guid]::NewGuid().ToString('N') + '.exe')
        $stream = [IO.File]::Open($temp,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::None)
        try {
            try { $stream.Write($copy,0,$copy.Length) } finally { $stream.Dispose() }
            Assert-Rejected "$name with byte $index changed" {
                Assert-ICMFileSignature $temp $SignThumbprint -SelfSigned
            }
        } finally { [IO.File]::Delete($temp) }
    }
}

# A matching outer checksum must not hide a missing guide. Modify only a private copy.
$scratch = [IO.Directory]::CreateTempSubdirectory('ICM-').FullName
$portable = "ICM-Portable-$version-x64.zip"
$products = @('ICM.exe', "ICM-Setup-$version-x64.exe", $portable)
try {
    foreach ($name in $products) {
        Copy-Item -LiteralPath (Join-Path $Directory $name) -Destination $scratch
    }
    $zip = [IO.Compression.ZipFile]::Open((Join-Path $scratch $portable), [IO.Compression.ZipArchiveMode]::Update)
    try { $zip.GetEntry('Guide.html').Delete() } finally { $zip.Dispose() }
    $sums = foreach ($name in $products) {
        $digest = (Get-FileHash -LiteralPath (Join-Path $scratch $name) -Algorithm SHA256).Hash
        "$digest  $name"
    }
    Set-Content -LiteralPath (Join-Path $scratch 'SHA256SUMS.txt') -Value $sums -Encoding ascii
    Assert-Rejected 'portable ZIP without Guide.html despite matching checksums' {
        & "$root\scripts\verify.ps1" -Directory $scratch -SelfSigned -SignThumbprint $SignThumbprint
    } -ExpectedError 'Unexpected portable ZIP entry count'
} finally {
    foreach ($name in ($products + 'SHA256SUMS.txt')) { [IO.File]::Delete((Join-Path $scratch $name)) }
    [IO.Directory]::Delete($scratch, $false)
}
