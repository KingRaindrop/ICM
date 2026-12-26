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

function Invoke-FileTest([string]$Stage, $Package, [string]$Components = 'core,guide', [switch]$Reject, [switch]$RejectFolder, [switch]$Blocked, [int]$LateFailure = 0, [switch]$GuideBusy) {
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
        $flags += ' /SP- /NOCLOSEAPPLICATIONS /NORESTARTAPPLICATIONS /DIR="{0}" /TASKS=""' -f $app
        if ($Components) { $flags += " /COMPONENTS=$Components" }
        if ($LateFailure) { $flags += " /ICMLockAfterCore=$LateFailure" }
        if ($GuideBusy) { $flags += ' /ICMGuideBusy=1' }
    } else {
        $path = Get-TestUninstaller
        $uninstallHash = (Get-FileHash -LiteralPath $path).Hash
    }
    $proc = Start-Process -FilePath $path -ArgumentList $flags -WorkingDirectory $root -WindowStyle Hidden -Wait -PassThru
    try { $code = $proc.ExitCode } finally { $proc.Dispose() }
    if (!$Package -and $code -eq 0) {Clear-ICMTestTemp $tempDir $uninstallHash}
    if ($LateFailure) {
        $detail = Get-Content -LiteralPath $log -Raw
        $expected = if ($LateFailure -eq 1) { 'ICM restored previous ICM.exe' } else { 'ICM retained verified digest for retry: ICM.exe' }
        Assert-Check ($code -ne 0 -and $detail -match 'ICM test lock acquired after core replacement' -and
            $detail -match 'Rolling back changes' -and $detail -match $expected) "Expected a rollback after replacing the core (exit $code). See $log"
        if ($LateFailure -eq 3) {
            Assert-Check ($detail -match 'ICM retained post-copy identity during sharing violation') 'Exclusive read lock was not exercised'
        }
        Write-Host "PASS  $Stage handled the post-write error with exit code $code"
    } elseif ($Blocked) {
        $refused = if ($Package) { $code -eq 7 } else { $code -ne 0 }
        Assert-Check ($refused -and (Get-Content -LiteralPath $log -Raw) -match 'ICM file unavailable:') "Expected a file conflict (exit $code). See $log"
        Write-Host "PASS  $Stage refused with exit code $code"
        if (!$Package) { Clear-ICMTestTemp $tempDir $uninstallHash }
    } elseif ($RejectFolder) {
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

function Test-ReplacedCore([string]$Stage, $Package) {
    Assert-PlainPath $exe
    $prior = [IO.File]::ReadAllBytes($exe)
    $state = (Get-FileHash -LiteralPath $ini).Hash
    $text = "FileTest $Stage $token"
    [IO.File]::Delete($exe)
    New-Fixture $exe $text
    try {
        Invoke-FileTest $Stage $Package -RejectFolder
        Assert-PlainPath $exe
        Assert-Check ([IO.File]::ReadAllText($exe) -ceq $text -and (Get-FileHash -LiteralPath $ini).Hash -eq $state) 'Setup replaced foreign content or changed state'
        Assert-Check ((Get-Content -LiteralPath (Join-Path $root "$Stage.log") -Raw) -match 'ICM core content differs') 'Expected a core conflict'
    } finally {
        Assert-PlainPath $exe
        if ([IO.File]::ReadAllText($exe) -ceq $text) {
            [IO.File]::Delete($exe)
            $restore = [IO.File]::Open($exe,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write)
            try { $restore.Write($prior,0,$prior.Length) } finally { $restore.Dispose() }
        }
    }
    Write-Host "PASS  $Stage preserved the replacement executable and installation state"
}

function Test-OccupiedTarget([string]$Stage, [string]$Target, [string]$Kind) {
    Assert-PlainPath $Target
    $saved = Join-Path $root "$Stage.original"
    [IO.File]::Move($Target, $saved)
    try {
        if ($Kind -eq 'directory') {
            [void](New-Item -Path $Target -ItemType Directory)
            $fixture = Join-Path $Target 'keep.txt'
            New-Fixture $fixture $token
        } else {
            $fixture = $Target
            if ($Kind -eq 'other-product') { [IO.File]::Copy($exe, $Target, $false) }
            else { New-Fixture $fixture $token }
        }
        $expected = (Get-FileHash -LiteralPath $fixture).Hash
        Invoke-FileTest $Stage $new -RejectFolder
        Assert-PlainPath $fixture
        Assert-Check ((Get-FileHash -LiteralPath $fixture).Hash -eq $expected) "$Stage changed the replacement"
        [IO.File]::Delete($fixture)
        if ($Kind -eq 'directory') { [IO.Directory]::Delete($Target, $false) }
    } finally {
        # Keep unexpected content for diagnosis. Never launch it as an uninstaller.
        if (!(Test-Path -LiteralPath $Target)) { [IO.File]::Move($saved, $Target) }
    }
}

function Set-TestComponents([string]$Components, [string]$InvalidGuideHash = '') {
    Assert-PlainPath $ini
    $original = [IO.File]::ReadAllText($ini)
    $edited = $original -replace '(?im)^Components=[^\r\n]*', "Components=$Components"
    Assert-Check ($edited -cne $original) 'Could not corrupt the component fixture'
    if ($InvalidGuideHash) {
        Assert-Check ($edited -notmatch 'GuideSHA256=') 'Expected a core-only fixture'
        $edited += "`r`nGuideSHA256=$InvalidGuideHash`r`n"
    }
    [IO.File]::Delete($ini)
    New-Fixture $ini $edited
}

function Remove-TestDigests([switch]$Damage) {
    Assert-PlainPath $ini
    $lines = [IO.File]::ReadAllLines($ini)
    $remaining = @($lines | Where-Object { $_ -notmatch '^\s*(Core|Guide)SHA256\s*=' })
    Assert-Check ($lines.Count -eq $remaining.Count + 2) 'Expected both test digests'
    if ($Damage) { $remaining += 'CoreSHA256=broken', ('GuideSHA256=' + '0'*64) }
    # Recreate only the isolated INI, never write through an existing link.
    [IO.File]::Delete($ini)
    New-Fixture $ini (($remaining -join "`r`n") + "`r`n")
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

    Test-ReplacedCore '01-replaced-upgrade' $new
    $remover = Get-TestUninstaller
    $journal = [IO.Path]::ChangeExtension($remover,'.dat')
    $original = @{}
    foreach ($file in @($exe,$guide,$ini,$remover,$journal)) { $original[$file] = (Get-FileHash -LiteralPath $file).Hash }
    # Disable automatic uninstall until the original files have been restored.
    $installed = $false
    Test-OccupiedTarget '01-core-directory' $exe 'directory'
    Test-OccupiedTarget '01-guide-directory' $guide 'directory'
    Test-OccupiedTarget '01-uninstaller-text' $remover 'text'
    Test-OccupiedTarget '01-uninstaller-other' $remover 'other-product'
    if ([IO.DriveInfo]::new([IO.Path]::GetPathRoot($journal)).DriveFormat -eq 'NTFS') {
        $link = Join-Path $root 'journal-copy.dat'
        [void](New-Item -ItemType HardLink -Path $link -Target $journal)
        Invoke-FileTest '01-shared-journal' $new -Blocked
        Assert-PlainPath $link
        Assert-Check ((Get-FileHash -LiteralPath $link).Hash -eq $original[$journal]) 'A backup changed through a hard link'
        [IO.File]::Delete($link)
    }
    foreach ($prior in $original.Keys) {
        Assert-Check ((Get-FileHash -LiteralPath $prior).Hash -eq $original[$prior]) "Preflight changed $prior"
    }
    $installed = $true
    Assert-Marker
    Write-Host 'PASS  Upgrade preserved conflicting directories, replacement uninstallers and original files'
    foreach ($file in @($exe,$guide,$remover,$journal)) {
        $locked = [IO.File]::Open($file,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::Read)
        try { Invoke-FileTest "01-busy-$([IO.Path]::GetFileName($file))" $new -Blocked }
        finally { $locked.Dispose() }
        Assert-Contents $old.Version $true
        foreach ($prior in $original.Keys) {
            Assert-Check ((Get-FileHash -LiteralPath $prior).Hash -eq $original[$prior]) "Blocked upgrade changed $prior"
        }
    }
    # Inno itself needs exclusive access to its log before it starts Pascal
    # Script. It can therefore exit before the requested /LOG file exists.
    $locked = [IO.File]::Open($journal,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::ReadWrite)
    try {
        $flags = '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /LOG="{0}\01-journal-uninstall.log"' -f $root
        $attempt = Start-Process -FilePath $remover -ArgumentList $flags -WorkingDirectory $root -WindowStyle Hidden -Wait -PassThru
        try { Assert-Check ($attempt.ExitCode -ne 0) 'Uninstall succeeded while its journal was locked' }
        finally { $attempt.Dispose() }
    } finally { $locked.Dispose() }
    Clear-ICMTestTemp $tempDir $original[$remover]
    Assert-Contents $old.Version $true
    Assert-Marker
    foreach ($prior in $original.Keys) {
        Assert-Check ((Get-FileHash -LiteralPath $prior).Hash -eq $original[$prior]) "Locked journal uninstall changed $prior"
    }
    Write-Host 'PASS  Locked journal prevented uninstall and preserved all five files'
    # Inno may reorder entries when undoing an update to a subset of the keys.
    $priorValues = ([IO.File]::ReadAllLines($ini) | Sort-Object) -join '|'
    Invoke-FileTest '01-rollback' $new 'core' -LateFailure 1
    Assert-Contents $old.Version $true
    Assert-Marker
    Assert-Check ((([IO.File]::ReadAllLines($ini) | Sort-Object) -join '|') -ceq $priorValues) 'Rollback changed setup values'
    foreach ($prior in @($exe,$guide,$remover,$journal)) {
        Assert-Check ((Get-FileHash -LiteralPath $prior).Hash -eq $original[$prior]) "Rollback changed $prior"
    }
    Assert-Check (!(Get-ChildItem -LiteralPath $app -Force -Filter '*.bak')) 'Rollback left a backup'
    Invoke-FileTest '01-busy-rollback' $new -LateFailure 2
    Assert-PlainPath $exe
    Assert-Check ([IO.File]::ReadAllText($ini) -match (Get-FileHash -LiteralPath $exe).Hash) 'Busy rollback lost track of the current image'
    Assert-Check (!(Get-ChildItem -LiteralPath $app -Force -Filter '*.bak')) 'Busy rollback left a backup'
    Assert-Marker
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

    Test-ReplacedCore '03-replaced-repair' $new
    $locked = [IO.File]::Open($guide,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::Read)
    try {
        Invoke-FileTest '03-busy-guide' $new 'core' -Blocked
        Invoke-FileTest '03-busy-uninstall' $null -Blocked
    } finally { $locked.Dispose() }
    Assert-Contents $new.Version $true
    foreach ($file in $before.Keys) {
        Assert-Check ((Get-FileHash -LiteralPath $file).Hash -eq $before[$file]) "Blocked operation changed $file"
    }
    Write-Host 'PASS  Locked guide prevented removal and uninstall without losing state'

    $remover = Get-TestUninstaller
    $locked = [IO.File]::Open($remover,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::Read)
    try {
        Invoke-FileTest '03-locked-remover' $null -Blocked
    } finally { $locked.Dispose() }
    Assert-Contents $new.Version $true
    Assert-Marker
    Write-Host 'PASS  Locked uninstaller left its data and the app available for retry'

    Remove-TestDigests
    Test-ReplacedCore '03-replaced-no-digest' $new
    Invoke-FileTest '03-no-digest-repair' $new
    Assert-Contents $new.Version $true
    foreach ($file in @($exe,$guide)) {
        Assert-Check ((Get-FileHash -LiteralPath $file).Hash -eq $before[$file]) "Digest repair changed $file"
        Assert-Check ([IO.File]::ReadAllText($ini) -match $before[$file]) "Missing restored digest for $file"
    }
    Write-Host 'PASS  Same-version repair restored lost digests and rejected an unknown replacement'

    Remove-TestDigests -Damage
    Test-ReplacedCore '03-replaced-damaged-digest' $new
    Invoke-FileTest '03-damaged-digest-repair' $new
    Assert-Contents $new.Version $true
    foreach ($file in @($exe,$guide)) {
        Assert-Check ([IO.File]::ReadAllText($ini) -match $before[$file]) "Corrupt digest not restored for $file"
    }
    Write-Host 'PASS  Same-version repair restored malformed and incorrect digests only for verified content'

    Assert-PlainPath $exe
    [IO.File]::Delete($exe)
    Invoke-FileTest '03-missing-repair' $new
    Assert-Contents $new.Version $true
    Assert-Check ((Get-FileHash -LiteralPath $exe).Hash -eq $before[$exe]) 'Missing executable was not restored'
    Write-Host 'PASS  Missing executable restored after the lock was released'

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

    foreach ($action in 'retry','edited','reselect') {
        Invoke-FileTest "05-busy-$action" $new 'core' -GuideBusy
        $pending = [IO.File]::ReadAllText($ini)
        Assert-PlainPath $guide
        Assert-Check ($pending -match "(?im)^PendingGuideSHA256=$($before[$guide])\s*$" -and
            $pending -match "(?im)^GuideSHA256=$($before[$guide])\s*$" -and
            $pending -match '(?im)^Components=core\s*$') 'Guide lock lost identity or changed selection'
        if ($action -eq 'edited') {
            [IO.File]::Delete($guide)
            New-Fixture $guide $token
            Invoke-FileTest '05-foreign-guide' $new -RejectFolder
            Invoke-FileTest '05-preserve-guide' $new 'core'
            Assert-Check ([IO.File]::ReadAllText($guide) -ceq $token) 'Edited guide was not preserved'
            Assert-PlainPath $guide
            [IO.File]::Delete($guide)
        } elseif ($action -eq 'retry') {
            Invoke-FileTest '05-retry-guide' $new 'core'
            Assert-Contents $new.Version $false
        }
        if ($action -ne 'reselect') {
            Assert-Check ([IO.File]::ReadAllText($ini) -notmatch 'GuideSHA256=') 'Unexpected retained guide identity'
        }
        Invoke-FileTest "05-restore-$action" $new
        Assert-Contents $new.Version $true
        Assert-Check ([IO.File]::ReadAllText($ini) -notmatch 'PendingGuideSHA256=') 'Guide recovery left a pending marker'
        Assert-Marker
    }
    Write-Host 'PASS  Guide late locks, retry, edits and reselection'

    Remove-TestDigests
    Invoke-FileTest '06-uninstall' $null
    $installed = $false
    Assert-Marker
    $left = @(Get-ChildItem -LiteralPath $app -Force)
    Assert-Check ($left.Count -eq 1 -and $left[0].FullName -eq $marker) 'Files left behind by uninstaller'
    [IO.File]::Delete($marker)
    Write-Host 'PASS  Without digest fields uninstall retained only the sentinel'

    Invoke-FileTest '06-old-for-exclusive' $old
    $installed = $true
    Assert-Contents $old.Version $true
    Invoke-FileTest '06-exclusive-rollback' $new -LateFailure 3
    Assert-Check ([IO.File]::ReadAllText($ini) -match (Get-FileHash -LiteralPath $exe).Hash) 'Lost the verified update digest'
    Assert-Check (!(Get-ChildItem -LiteralPath $app -Force -Filter '*.bak')) 'Exclusive rollback left a backup'
    Test-ReplacedCore '06-exclusive-foreign' $new
    Invoke-FileTest '06-exclusive-retry' $new
    Assert-Contents $new.Version $true
    Invoke-FileTest '06-exclusive-remove' $null
    $installed = $false
    Write-Host 'PASS  An exclusive rollback lock retained only the verified update identity and a retry succeeded'

    # The user can place a copy of the public guide next to a core-only install.
    # Even an exact hash match must not transfer ownership to the uninstaller.
    $guideSource = Join-Path $workspace 'installer\Guide.html'
    Assert-PlainPath $guideSource
    Assert-Check ((Get-FileHash -LiteralPath $guideSource).Hash -eq $before[$guide]) 'Guide source differs from packaged guide'
    Invoke-FileTest '06-core-only' $new 'core'
    $installed = $true
    Assert-Contents $new.Version $false
    Set-TestComponents 'core,invalid' 'damaged'
    Invoke-FileTest '06-core-bad-record' $new ''
    Assert-Contents $new.Version $false
    [IO.File]::Copy($guideSource,$guide,$false)
    Set-TestComponents 'core,invalid' ('Z' * 64)
    Invoke-FileTest '06-core-nonhex-record' $new ''
    Assert-Check ([IO.File]::ReadAllText($ini) -notmatch 'GuideSHA256=') 'Repair claimed an unowned guide'
    Invoke-FileTest '06-core-remove' $null
    $installed = $false
    Assert-PlainPath $guide
    Assert-Check ((Get-FileHash -LiteralPath $guide).Hash -eq $before[$guide]) 'User-provided guide changed'
    [IO.File]::Delete($guide)
    Write-Host 'PASS  Core-only uninstall preserved a separately added identical guide'

    Invoke-FileTest '06-damaged-full' $new
    $installed = $true
    Assert-Contents $new.Version $true
    New-Fixture $marker $token
    Set-TestComponents 'core,invalid'
    Invoke-FileTest '06-repair-full-record' $new ''
    Assert-Contents $new.Version $true
    Set-TestComponents 'core,invalid'
    Invoke-FileTest '06-damaged-full-remove' $null
    $installed = $false
    Assert-Check (!(Test-Path -LiteralPath $guide)) 'A damaged list lost ownership of the installed guide'
    Assert-Marker
    [IO.File]::Delete($marker)
    Invoke-FileTest '06-damaged-core' $new 'core'
    $installed = $true
    Assert-Contents $new.Version $false
    [IO.File]::Copy($guideSource,$guide,$false)
    Set-TestComponents 'guide,invalid'
    Invoke-FileTest '06-damaged-core-remove' $null
    $installed = $false
    Assert-PlainPath $guide
    Assert-Check ((Get-FileHash -LiteralPath $guide).Hash -eq $before[$guide]) 'A damaged list claimed a user guide'
    [IO.File]::Delete($guide)
    Write-Host 'PASS  Corrupt component lists neither abandoned the installed guide nor claimed a separate copy'

    Invoke-FileTest '06-change-guide' $new
    $installed = $true
    Assert-Contents $new.Version $true
    Assert-Check ((Get-FileHash -LiteralPath $guide).Hash -eq $before[$guide]) 'Unexpected guide before replacement'
    [IO.File]::Delete($guide)
    $editedFiles[$guide] = "Edited guide $token"
    New-Fixture $guide $editedFiles[$guide]
    Invoke-FileTest '06-cancel-guide' $new 'core'
    Assert-PlainPath $guide
    Assert-Check ([IO.File]::ReadAllText($guide) -ceq $editedFiles[$guide]) 'Deselecting the guide changed user content'
    Assert-Check ([IO.File]::ReadAllText($ini) -notmatch 'GuideSHA256=') 'Stale ownership of deselected guide'
    [IO.File]::Delete($guide)
    [IO.File]::Copy($guideSource,$guide,$false)
    # Simulate the stale digest left by earlier installers on deselection.
    Assert-PlainPath $ini
    $saved = [IO.File]::ReadAllText($ini)
    [IO.File]::Delete($ini)
    New-Fixture $ini ($saved + "`r`nGuideSHA256=$($before[$guide])`r`n")
    Invoke-FileTest '06-detached-remove' $null
    $installed = $false
    Assert-PlainPath $guide
    Assert-Check ((Get-FileHash -LiteralPath $guide).Hash -eq $before[$guide]) 'Detached guide was removed'
    Assert-Check (@(Get-ChildItem -LiteralPath $app -Force).Count -eq 1) 'Detached guide uninstall left unexpected files'
    [IO.File]::Delete($guide)
    Write-Host 'PASS  Deselecting an edited guide relinquished ownership, even after adding a matching copy'

    Invoke-FileTest '07-fresh-current' $new
    $installed = $true
    Assert-Contents $new.Version $true
    Save-InstalledSize $new.Version
    Remove-TestDigests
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
