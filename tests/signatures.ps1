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

function Assert-Rejected([string]$Name,[scriptblock]$Test) {
    try { & $Test } catch { Write-Host "PASS  Rejected $Name"; return }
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
