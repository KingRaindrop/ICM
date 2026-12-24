#requires -Version 5.1
# Test the Inno FileTest build only. No shell integration or live registry checks.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Older,
    [Parameter(Mandatory)][string]$Current,
    [Parameter(Mandatory)][ValidatePattern('\A[A-Za-z0-9]+\z')][string]$Tag,
    [Parameter(Mandatory)][string]$WorkDir
)
Set-StrictMode -Version Latest
. "$PSScriptRoot\inno-temp.ps1"
$ErrorActionPreference = 'Stop'
$id = "ICMTest$Tag"
$workspace = [IO.Path]::GetFullPath((Split-Path -Parent $PSScriptRoot)).TrimEnd('\')

function Assert-Check([bool]$Condition, [string]$Message) {
    if (!$Condition) { throw $Message }
}

function Get-WorkspacePath([string]$Path) {
    $full = [IO.Path]::GetFullPath($ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Path)).TrimEnd('\')
    Assert-Check ($full.StartsWith($workspace + '\', [StringComparison]::OrdinalIgnoreCase) -and
        $full -match '^[A-Za-z]:\\' -and $full.Substring(2) -notmatch '[:*?"<>|\[\]]|[. ](\\|$)') "Unsafe path: $full"
    $full
}

function Assert-PlainPath([string]$Path) {
    $name = Get-WorkspacePath $Path
    while ($name) {
        $item = Get-Item -LiteralPath $name -Force
        Assert-Check (!($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) "Link in test path: $name"
        $name = [IO.Path]::GetDirectoryName($name)
    }
}

function Get-FileTestPackage([string]$Path) {
    $full = Get-WorkspacePath $Path
    Assert-PlainPath $full
    $info = [Diagnostics.FileVersionInfo]::GetVersionInfo($full)
    $version = $info.ProductVersion.TrimEnd()
    Assert-Check ($info.ProductName.TrimEnd() -ceq "$id.FileTest" -and
        $version -match '^\d+\.\d+\.\d+$' -and
        [IO.Path]::GetFileName($full) -ceq "$id-Setup-$version-x64.exe") "Expected isolated FileTest installer for $id"
    [pscustomobject]@{ Path = $full; Version = $version; Hash = (Get-FileHash -LiteralPath $full).Hash }
}

function Get-TestUninstaller {
    Assert-PlainPath $app
    $files = @(Get-ChildItem -LiteralPath $app -Force -File | Where-Object Name -Match '^unins\d{3}\.exe$')
    Assert-Check ($files.Count -eq 1) "Expected a single uninstaller in $app"
    $path = $files[0].FullName
    Assert-PlainPath $path
    Assert-PlainPath ([IO.Path]::ChangeExtension($path, '.dat'))
    $path
}

function Invoke-FileTest([string]$Stage, $Package, [string]$Components = 'core,guide', [switch]$Reject, [switch]$RejectFolder) {
    Assert-PlainPath $root
    Assert-PlainPath $tempDir
    Assert-PlainPath $app
    foreach ($file in (Get-ChildItem -LiteralPath $app -Force)) {
        Assert-Check (!($file.Attributes -band [IO.FileAttributes]::ReparsePoint)) "Link found: $($file.FullName)"
    }
    $log = Join-Path $root "$Stage.log"
    Assert-Check (!(Test-Path -LiteralPath $log)) "Refusing to overwrite $log"
    $flags = '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /LOG="{0}"' -f $log
    if ($Package) {
        $path = $Package.Path
        Assert-PlainPath $path
        Assert-Check ((Get-FileHash -LiteralPath $path).Hash -eq $Package.Hash) 'Test package changed'
        $flags += ' /SP- /NOCLOSEAPPLICATIONS /NORESTARTAPPLICATIONS /DIR="{0}" /TASKS="" /COMPONENTS={1}' -f $app, $Components
    } else {
        $path = Get-TestUninstaller
        $uninstallHash = (Get-FileHash -LiteralPath $path).Hash
    }
    $proc = Start-Process -FilePath $path -ArgumentList $flags -WorkingDirectory $root -WindowStyle Hidden -Wait -PassThru
    try { $code = $proc.ExitCode } finally { $proc.Dispose() }
    if (!$Package -and $code -eq 0) {Clear-ICMTestTemp $tempDir $uninstallHash}
    if ($RejectFolder) {
        # CheckLocation rejects occupied destinations from PrepareToInstall.
        Assert-Check ($code -eq 7) "Expected a rejected destination (exit $code). See $log"
    } elseif ($Reject) {
        Assert-Check ($code -in 1,2) "Downgrade not rejected during initialization (exit $code). See $log"
    } else {
        Assert-Check ($code -eq 0) "$Stage failed (exit $code). See $log"
    }
}

function Assert-Contents([string]$Version, [bool]$WithGuide) {
    Assert-PlainPath $exe
    Assert-PlainPath $ini
    [void](Get-TestUninstaller)
    Assert-Check (([Diagnostics.FileVersionInfo]::GetVersionInfo($exe)).ProductVersion.TrimEnd() -eq $Version) 'Wrong executable version'
    $pattern = '(?im)^\s*Version\s*=\s*"?{0}"?\s*$' -f [regex]::Escape($Version)
    Assert-Check ([IO.File]::ReadAllText($ini) -match $pattern) "Incorrect FileTest state. Expected $Version"
    Assert-Check ((Test-Path -LiteralPath $guide) -eq $WithGuide) 'Guide component selection mismatch'
    if ($WithGuide) {
        Assert-PlainPath $guide
        Assert-Check ((Get-Item -LiteralPath $guide).Length -gt 0) 'Empty guide'
    }
}

function Assert-Marker {
    Assert-PlainPath $marker
    Assert-Check ([IO.File]::ReadAllText($marker) -ceq $token) 'An unrelated file changed'
}

function Save-InstalledSize([string]$Version) {
    # Both fresh installs are measured before creating any test fixtures.
    # File lengths are logical bytes, independent of disk cluster size.
    $files = @(Get-ChildItem -LiteralPath $app -Force | Sort-Object Name)
    $items = [ordered]@{}
    [long]$total = 0
    foreach ($file in $files) {
        Assert-PlainPath $file.FullName
        Assert-Check (!$file.PSIsContainer) "Unexpected subdirectory: $($file.Name)"
        $items[$file.Name] = $file.Length
        $total += $file.Length
    }
    $report = [ordered]@{ version = $Version; totalBytes = $total; files = $items }
    $report | ConvertTo-Json | Out-File -LiteralPath (Join-Path $root "size-$Version.json") -Encoding utf8 -NoClobber
    Write-Host ('SIZE  {0}: {1} files, {2} bytes ({3:F2} MiB)' -f $Version, $files.Count, $total, ($total/1MB))
}

function New-Fixture([string]$Path, [string]$Text) {
    Assert-PlainPath $app
    $stream = [IO.File]::Open($Path, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write)
    try {
        $bytes = [Text.Encoding]::UTF8.GetBytes($Text)
        $stream.Write($bytes, 0, $bytes.Length)
    } finally { $stream.Dispose() }
}

$old = Get-FileTestPackage $Older
$new = Get-FileTestPackage $Current
Assert-Check ([version]$old.Version -lt [version]$new.Version) 'Expected two increasing versions'
$root = Get-WorkspacePath $WorkDir
$parent = [IO.Path]::GetDirectoryName($root)
if ($parent -ne $workspace) { Assert-PlainPath $parent }
Assert-Check (!(Test-Path -LiteralPath $root)) "WorkDir must be new: $root"
[void](New-Item -Path $root -ItemType Directory)
Assert-PlainPath $root
# ASCII source for Windows PowerShell 5.1, Chinese characters in the actual path.
$app = Join-Path $root ($id + ' ' + [char]0x7F51 + [char]0x7EDC + ' App')
$tempDir = Join-Path $root 'Temp'
[void](New-Item -Path $app,$tempDir -ItemType Directory)
$exe = Join-Path $app 'ICM.exe'
$guide = Join-Path $app 'Guide.html'
$ini = Join-Path $app 'ICM.test.ini'
$token = [guid]::NewGuid().ToString('N')
$marker = Join-Path $app "$token.txt"
$editedFiles = @{}
$savedTemp = $env:TEMP
$savedTmp = $env:TMP
$installed = $false
try {
    $env:TEMP = $tempDir
    $env:TMP = $tempDir
    New-Fixture $marker $token
    Invoke-FileTest '00-occupied' $old -RejectFolder
    Assert-Marker
    $left = @(Get-ChildItem -LiteralPath $app -Force)
    Assert-Check ($left.Count -eq 1 -and $left[0].FullName -eq $marker) 'Rejected install changed the occupied directory'
    [IO.File]::Delete($marker)
    Write-Host 'PASS  Fresh install rejected a nonempty directory and preserved its contents'

    Invoke-FileTest '01-install' $old
    $installed = $true
    Assert-Contents $old.Version $true
    Save-InstalledSize $old.Version
    New-Fixture $marker $token
    Write-Host 'PASS  FileTest install in a Unicode path with spaces'

    Invoke-FileTest '02-upgrade' $new
    Assert-Contents $new.Version $true
    Assert-Marker
    $before = @{}
    foreach ($file in @($exe, $ini, $guide)) { $before[$file] = (Get-FileHash -LiteralPath $file).Hash }
    Write-Host "PASS  Upgrade $($old.Version) -> $($new.Version)"

    Invoke-FileTest '03-downgrade' $old -Reject
    Assert-Contents $new.Version $true
    Assert-Marker
    foreach ($file in $before.Keys) {
        Assert-Check ((Get-FileHash -LiteralPath $file).Hash -eq $before[$file]) "Downgrade changed $file"
    }
    Write-Host 'PASS  Downgrade blocked, program, guide and INI unchanged'

    # Replace only the verified test copy. Never truncate an existing hard link.
    Assert-PlainPath $exe
    [IO.File]::Delete($exe)
    [IO.File]::Open($exe, [IO.FileMode]::CreateNew).Dispose()
    Invoke-FileTest '04-repair' $new 'core'
    Assert-Contents $new.Version $false
    Assert-Check ((Get-FileHash -LiteralPath $exe).Hash -eq $before[$exe]) 'Executable was not repaired'
    Assert-Marker
    Write-Host 'PASS  Same-version repair restored original bytes and removed the guide'

    Invoke-FileTest '05-full' $new
    Assert-Contents $new.Version $true
    Assert-Check ((Get-FileHash -LiteralPath $guide).Hash -eq $before[$guide]) 'Guide was not restored'
    Assert-Marker
    Write-Host 'PASS  Optional guide restored'

    Invoke-FileTest '06-uninstall' $null
    $installed = $false
    Assert-Marker
    $left = @(Get-ChildItem -LiteralPath $app -Force)
    Assert-Check ($left.Count -eq 1 -and $left[0].FullName -eq $marker) 'Files left behind by uninstaller'
    [IO.File]::Delete($marker)
    Write-Host 'PASS  Uninstall retained only the sentinel'

    Invoke-FileTest '07-fresh-current' $new
    $installed = $true
    Assert-Contents $new.Version $true
    Save-InstalledSize $new.Version
    foreach ($file in @($guide, $exe)) {
        Assert-PlainPath $file
        Assert-Check ((Get-FileHash -LiteralPath $file).Hash -eq $before[$file]) "Unexpected test file before editing: $file"
    }
    # The replacement ICM.exe is inert UTF-8 text. Never launch it.
    $editedFiles[$guide] = [IO.File]::ReadAllText($guide) + "<!-- FileTest edit $token -->"
    $editedFiles[$exe] = "FileTest replacement $token"
    foreach ($file in $editedFiles.Keys) {
        Assert-PlainPath $file
        [IO.File]::Delete($file)
        New-Fixture $file $editedFiles[$file]
    }
    Invoke-FileTest '08-uninstall-edited' $null
    $installed = $false
    foreach ($file in $editedFiles.Keys) {
        Assert-PlainPath $file
        $expected = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($editedFiles[$file]))
        Assert-Check ([Convert]::ToBase64String([IO.File]::ReadAllBytes($file)) -ceq $expected) "Uninstaller changed $file"
    }
    $left = @(Get-ChildItem -LiteralPath $app -Force)
    Assert-Check ($left.Count -eq 2 -and $guide -in $left.FullName -and $exe -in $left.FullName) 'Unexpected uninstall leftovers'
    Write-Host "PASS  Uninstall preserved the edited guide and replacement ICM.exe byte-for-byte. FileTest logs in $root"
} finally {
    try {
        if ($installed) {
            try { Invoke-FileTest '99-cleanup' $null }
            catch { Write-Warning "Test uninstall failed. Inspect $root. $_" }
        }
        if (Test-Path -LiteralPath $marker) {
            Assert-PlainPath $marker
            if ([IO.File]::ReadAllText($marker) -ceq $token) { [IO.File]::Delete($marker) }
        }
        foreach ($file in $editedFiles.Keys) {
            if (!(Test-Path -LiteralPath $file -PathType Leaf)) { continue }
            Assert-PlainPath $file
            $text = $editedFiles[$file]
            $expected = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($text))
            if ($text.Contains($token) -and [Convert]::ToBase64String([IO.File]::ReadAllBytes($file)) -ceq $expected) {
                [IO.File]::Delete($file)
            }
        }
        foreach ($dir in @($app, $tempDir)) {
            if (Test-Path -LiteralPath $dir) {
                Assert-PlainPath $dir
                if (!(Get-ChildItem -LiteralPath $dir -Force)) { [IO.Directory]::Delete($dir, $false) }
            }
        }
    } finally {
        $env:TEMP = $savedTemp
        $env:TMP = $savedTmp
    }
}
