#requires -Version 7.4
# Explicit opt-in only. This suite uses the real per-user ICM application ID.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Older,
    [Parameter(Mandatory)][string]$Current,
    [Parameter(Mandatory)][ValidatePattern('\A[0-9a-fA-F]{40}\z')][string]$SignThumbprint,
    [Parameter(Mandatory)][ValidatePattern('\A[0-9a-fA-F]{64}\z')][string]$OlderSha256,
    [Parameter(Mandatory)][ValidatePattern('\A[0-9a-fA-F]{64}\z')][string]$CurrentSha256,
    [switch]$RequireSignedOlder
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\scripts\signatures.ps1')
. (Join-Path $PSScriptRoot 'inno-temp.ps1')

function Assert-ReleaseTest([bool]$Ok, [string]$Message) {
    if (!$Ok) { throw $Message }
}
function Assert-LocalPath([string]$Path) {
    Assert-ReleaseTest ($Path -match '^[A-Za-z]:\\' -and $Path.Substring(2) -notmatch '[:*?"<>|]') "Unsafe path: $Path"
    while ($Path) {
        $item = Get-Item -LiteralPath $Path -Force
        Assert-ReleaseTest (!($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) "Unexpected link: $Path"
        $Path = [IO.Path]::GetDirectoryName($Path)
    }
}
function Get-ReleaseHash([string]$Path) {
    Assert-LocalPath $Path
    (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash
}
function Get-ReleaseValue([string]$Path, [string]$Name) {
    $key = Get-Item -LiteralPath $Path
    try { $key.GetValue($Name) } finally { $key.Dispose() }
}
function Assert-ReleaseSigner([string]$Path) {
    Assert-LocalPath $Path
    [void](Assert-ICMFileSignature -Path $Path -SignThumbprint $SignThumbprint -SelfSigned)
    $bytes = [IO.File]::ReadAllBytes($Path)
    $text = [Text.Encoding]::ASCII.GetString($bytes).Replace([string][char]0,'')
    foreach ($localPath in @($env:USERPROFILE,$PSScriptRoot,$env:LOCALAPPDATA)) {
        Assert-ReleaseTest (!$text.Contains($localPath,[StringComparison]::OrdinalIgnoreCase)) 'Local build path in binary'
    }
}
function Test-InstalledTray {
    Assert-ReleaseTest ((Get-ReleaseHash $exe) -eq $appDigest) 'Unexpected executable before startup'
    $tray = Start-Process -FilePath $exe -WorkingDirectory $app -ArgumentList '--tray' -WindowStyle Hidden -PassThru
    try {
        Assert-ReleaseTest (!$tray.WaitForExit(1800) -and $tray.Path -eq $exe -and $tray.Responding) 'Installed tray startup failed'
    } finally {
        if (!$tray.HasExited -and $tray.Path -eq $exe -and (Get-ReleaseHash $exe) -eq $appDigest) {
            $close = Start-Process -FilePath $exe -WorkingDirectory $app -ArgumentList '--exit' -WindowStyle Hidden -PassThru
            try {
                Assert-ReleaseTest ($close.WaitForExit(5000) -and $close.ExitCode -eq 0 -and
                    $tray.WaitForExit(5000) -and $tray.ExitCode -eq 0) 'Installed tray exit failed'
            } finally { $close.Dispose() }
        }
        $tray.Dispose()
    }
    Write-Host 'PASS  Signed installed app started in tray and exited normally'
}
function Get-ReleaseVersion([string]$File, [string]$Digest) {
    Assert-ReleaseTest ((Get-ReleaseHash $File) -eq $Digest) "Package digest mismatch: $File"
    $info = [Diagnostics.FileVersionInfo]::GetVersionInfo($File)
    $number = $info.ProductVersion.TrimEnd()
    Assert-ReleaseTest ($info.ProductName.TrimEnd() -ceq 'ICM' -and $number -match '^\d+\.\d+\.\d+$') "Unexpected package: $File"
    $number
}
function Assert-NoInstall {
    foreach ($entry in @($record, $base, $verb, $desktop, $startLink, $custom, $default)) {
        Assert-ReleaseTest (!(Test-Path -LiteralPath $entry)) "Existing ICM data or uninstall residue: $entry"
    }
}
function Invoke-ReleaseStep([string]$Stage, [string]$File, [string]$Digest, [string]$Options = '',
                            [switch]$Reject, [string]$ExpectedConflict = '') {
    Assert-LocalPath $run
    Assert-LocalPath $scratch
    if (Test-Path -LiteralPath $app) { Assert-LocalPath $app }
    Assert-ReleaseTest ((Get-ReleaseHash $File) -eq $Digest) "Executable changed: $File"
    $log = Join-Path $run "$Stage.log"
    Assert-ReleaseTest (!(Test-Path -LiteralPath $log)) "Log already exists: $log"
    $flags = '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /LOG="{0}"' -f $log
    if ($File -in $Older, $Current) { $flags += " /SP- /NOCLOSEAPPLICATIONS /NORESTARTAPPLICATIONS $Options" }
    if ($Reject) { $flags += ' /LANG=en' }
    $prior = @($env:TEMP, $env:TMP)
    try {
        $env:TEMP = $env:TMP = $scratch
        $proc = Start-Process -FilePath $File -ArgumentList $flags -WorkingDirectory $run -WindowStyle Hidden -Wait -PassThru
        try { $code = $proc.ExitCode } finally { $proc.Dispose() }
    } finally { $env:TEMP, $env:TMP = $prior }
    if ($ExpectedConflict) {
        $blockedExit = if ($File -eq $remover) { 1 } else { 7 }
        Assert-ReleaseTest ($code -eq $blockedExit -and
            (Select-String -LiteralPath $log -SimpleMatch $ExpectedConflict -Quiet)) "Unexpected conflict result, exit $code. See $log"
    }
    elseif ($Reject) {
        Assert-ReleaseTest ($code -in 1,2 -and
            (Select-String -LiteralPath $log -SimpleMatch 'A newer version of ICM is installed' -Quiet)) "Unexpected refusal, exit $code. See $log"
    }
    else { Assert-ReleaseTest ($code -eq 0) "$Stage failed, exit $code. See $log" }
    Clear-ICMTestTemp $scratch $Digest
}
function Assert-RemovalRecord {
    Assert-LocalPath $remover
    Assert-LocalPath ([IO.Path]::ChangeExtension($remover, '.dat'))
    Assert-ReleaseTest ((Get-ReleaseValue $record InstallLocation).TrimEnd('\') -eq $app) 'Unexpected uninstall location'
    $command = Get-ReleaseValue $record UninstallString
    Assert-ReleaseTest ($command -in $remover, ('"{0}"' -f $remover)) 'Unexpected registered uninstall command'
}
function Assert-InstalledRelease([string]$Number, [switch]$WithPrefs) {
    Assert-RemovalRecord
    $digest = Get-ReleaseHash $exe
    if ($Number -eq $newVersion -or $RequireSignedOlder) {
        Assert-ReleaseSigner $exe
        Assert-ReleaseSigner $remover
    }
    if ($Number -eq $newVersion) {
        Assert-ReleaseTest ($digest -eq $appDigest) 'Installed binary differs from signed build'
    }
    $state.RemovalDigest = Get-ReleaseHash $remover
    Assert-ReleaseTest ((Get-ReleaseValue $record DisplayVersion) -eq $Number -and
        (Get-ReleaseValue $setup Version) -eq $Number -and (Get-ReleaseValue $setup Location) -eq $app -and
        [Diagnostics.FileVersionInfo]::GetVersionInfo($exe).ProductVersion.TrimEnd() -eq $Number -and
        (Get-ReleaseValue $setup CoreSHA256) -eq $digest) 'Version, installation location or EXE digest mismatch'
    $guide = Get-ReleaseHash (Join-Path $app 'Guide.html')
    Assert-ReleaseTest ($guide -eq (Get-ReleaseValue $setup GuideSHA256)) 'Guide digest mismatch'
    if ($Number -eq $newVersion) { Assert-ReleaseTest ($guide -eq $guideDigest) 'Installed guide differs from packaged source' }
    foreach ($path in @($startLink, $desktop)) {
        if ($path -eq $desktop -and $app -eq $default) {
            Assert-ReleaseTest (!(Test-Path -LiteralPath $path)) 'Unexpected default desktop shortcut'
            continue
        }
        Assert-LocalPath $path
        $link = $shell.CreateShortcut($path)
        try { Assert-ReleaseTest ($link.TargetPath -eq $exe -and !$link.Arguments) "Wrong shortcut: $path" }
        finally { [void][Runtime.InteropServices.Marshal]::ReleaseComObject($link) }
    }
    if ($app -eq $custom) {
        Assert-ReleaseTest ((Get-ReleaseValue "$verb\command" '') -eq ('"{0}" --inspect "%1"' -f $exe)) 'Incorrect context menu'
    } else {
        Assert-ReleaseTest (!(Test-Path -LiteralPath $verb) -and !(Test-Path -LiteralPath $prefs)) 'Unexpected fresh install state'
    }
    if ($WithPrefs) {
        foreach ($name in $settings.Keys) {
            Assert-ReleaseTest ((Get-ReleaseValue $prefs $name) -eq $settings[$name]) "Lost preference: $name"
        }
        Assert-Markers
    }
}
function Assert-Markers {
    Assert-LocalPath $marker
    Assert-ReleaseTest ([IO.File]::ReadAllText($marker) -ceq $token -and (Get-ReleaseValue $prefs $token) -ceq $token) 'Unrelated data changed'
}
function Remove-Markers {
    if (Test-Path -LiteralPath $marker) {
        Assert-LocalPath $marker
        if ([IO.File]::ReadAllText($marker) -ceq $token) { [IO.File]::Delete($marker) }
    }
    if ((Test-Path -LiteralPath $prefs) -and (Get-ReleaseValue $prefs $token) -ceq $token) {
        Remove-ItemProperty -LiteralPath $prefs -Name $token
        foreach ($path in @($prefs, $base)) {
            $key = Get-Item -LiteralPath $path
            try { $empty = !$key.ValueCount -and !$key.SubKeyCount } finally { $key.Dispose() }
            if ($empty) { Remove-Item -LiteralPath $path }
        }
    }
    if (Test-Path -LiteralPath $custom) {
        Assert-LocalPath $custom
        if (![IO.Directory]::GetFileSystemEntries($custom).Length) { [IO.Directory]::Delete($custom, $false) }
    }
}
function Test-ReleaseInstall([string]$App) {
    Assert-NoInstall
    $exe = Join-Path $app 'ICM.exe'
    $remover = Join-Path $app 'unins000.exe'
    $state = @{ RemovalDigest = $null }
    try {
        if ($app -eq $custom) {
            $flags = '/DIR="{0}" /TASKS=desktopicon,startmenu,contextmenu /COMPONENTS=core,guide' -f $app
            Invoke-ReleaseStep '01-older' $Older $OlderSha256 $flags
            Assert-InstalledRelease $oldVersion
            if ($RequireSignedOlder) { Write-Host "PASS  $oldVersion installer, app and uninstaller match the pinned signer" }
            [void](New-Item -Path $prefs)
            [void](New-ItemProperty -LiteralPath $prefs -Name $token -Value $token -PropertyType String)
            foreach ($name in $settings.Keys) {
                [void](New-ItemProperty -LiteralPath $prefs -Name $name -Value $settings[$name] -PropertyType DWord)
            }
            $stream = [IO.File]::Open($marker, [IO.FileMode]::CreateNew)
            try { $stream.Write([Text.Encoding]::ASCII.GetBytes($token), 0, $token.Length) } finally { $stream.Dispose() }
            Invoke-ReleaseStep '02-upgrade' $Current $CurrentSha256
            Assert-InstalledRelease $newVersion -WithPrefs
            Write-Host "PASS  $oldVersion -> $newVersion, Unicode path, options, shortcuts, preferences, signed app and uninstaller"
            Invoke-ReleaseStep '03-downgrade' $Older $OlderSha256 -Reject
            Assert-InstalledRelease $newVersion -WithPrefs
            Write-Host 'PASS  Downgrade refused without modifying the signed installation'
            # Damage only this exact signed test copy, never write through links.
            Assert-ReleaseTest ((Get-ReleaseHash $exe) -eq $appDigest) 'Unexpected EXE before repair'
            [IO.File]::Delete($exe)
            if ([version]$newVersion -ge [version]'1.0.6') {
                # Never execute this replacement. Only delete the exact bytes we created.
                $stream = [IO.File]::Open($exe, [IO.FileMode]::CreateNew)
                try { $stream.Write([Text.Encoding]::ASCII.GetBytes($token), 0, $token.Length) } finally { $stream.Dispose() }
                try {
                    Invoke-ReleaseStep '03-replaced-image' $Current $CurrentSha256 -ExpectedConflict 'ICM core content differs'
                    Assert-ReleaseTest ((Get-ReleaseHash $exe) -eq (Get-ReleaseHash $marker)) 'Repair overwrote the replacement'
                    Assert-RemovalRecord
                    Assert-Markers
                } finally {
                    if ((Test-Path -LiteralPath $exe) -and (Get-ReleaseHash $exe) -eq (Get-ReleaseHash $marker)) {
                        [IO.File]::Delete($exe)
                    }
                }
                Write-Host 'PASS  Repair refused to overwrite an unrelated nonempty ICM.exe'
            }
            [IO.File]::Open($exe, [IO.FileMode]::CreateNew).Dispose()
            Invoke-ReleaseStep '04-repair' $Current $CurrentSha256
            Assert-InstalledRelease $newVersion -WithPrefs
            Write-Host 'PASS  Repair restored the exact signed bytes, choices and preferences'
            Test-InstalledTray
            if ([version]$newVersion -ge [version]'1.0.6') {
                $guide = Join-Path $app 'Guide.html'
                Assert-ReleaseTest ((Get-ReleaseHash $guide) -eq $guideDigest) 'Unexpected guide before lock test'
                $held = [IO.File]::Open($guide,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::Read)
                try {
                    Invoke-ReleaseStep '04-blocked-remove' $remover $state.RemovalDigest -ExpectedConflict 'ICM file unavailable:'
                } finally { $held.Dispose() }
                Assert-InstalledRelease $newVersion -WithPrefs
                Write-Host 'PASS  Locked guide stopped uninstall without losing settings or uninstaller. Retrying after release'
            }
        } else {
            Invoke-ReleaseStep '06-fresh' $Current $CurrentSha256
            Assert-InstalledRelease $newVersion
            Write-Host 'PASS  Signed fresh default installation, shortcuts, guide and signed uninstaller'
            Test-InstalledTray
        }
        Assert-RemovalRecord
        $stage = if ($app -eq $custom) { '05-remove' } else { '07-remove-fresh' }
        Invoke-ReleaseStep $stage $remover $state.RemovalDigest
        if ($app -eq $custom) {
            Assert-Markers
            $files = [IO.Directory]::GetFileSystemEntries($app)
            Assert-ReleaseTest ($files.Length -eq 1 -and $files[0] -eq $marker) 'Custom uninstall left files'
            foreach ($name in $settings.Keys) {
                Assert-ReleaseTest ($null -eq (Get-ReleaseValue $prefs $name)) "Uninstall left preference: $name"
            }
            Write-Host 'PASS  Only the unrelated file and registry marker survived'
        }
    } finally {
        try {
            if ($state.RemovalDigest -and (Test-Path -LiteralPath $record)) {
                Assert-RemovalRecord
                Invoke-ReleaseStep '98-cleanup' $remover $state.RemovalDigest
            }
        } catch { Write-Warning "Refusing unverified cleanup. See $run. $_" }
        if ($app -eq $custom) { Remove-Markers }
    }
    Assert-NoInstall
    Write-Host 'PASS  No install directory, settings, registration, shortcuts, context menu or scratch residue'
}

$principal = [Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent())
Assert-ReleaseTest (!$principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator) -and
    [Environment]::Is64BitProcess) 'Use a non-elevated x64 PowerShell session'
$oldVersion = Get-ReleaseVersion $Older $OlderSha256
$newVersion = Get-ReleaseVersion $Current $CurrentSha256
Assert-ReleaseTest ([version]$oldVersion -lt [version]$newVersion) 'Expected increasing versions'
if ($RequireSignedOlder) { Assert-ReleaseSigner $Older }
Assert-ReleaseSigner $Current
$project = Split-Path $PSScriptRoot -Parent
$built = Join-Path $project 'build\installed\ICM.exe'
Assert-ReleaseSigner $built
$appDigest = Get-ReleaseHash $built
$guideDigest = Get-ReleaseHash (Join-Path $project 'installer\Guide.html')
$record = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\ICM_is1'
$base = 'HKCU:\Software\ICM'
$prefs = "$base\Preferences"
$setup = "$base\Setup"
$verb = 'HKCU:\Software\Classes\exefile\shell\ICM'
$desktop = Join-Path ([Environment]::GetFolderPath('DesktopDirectory')) 'ICM.lnk'
$startLink = Join-Path ([Environment]::GetFolderPath('Programs')) 'ICM.lnk'
$local = [Environment]::GetFolderPath('LocalApplicationData')
$default = Join-Path $local 'Programs\ICM'
$cache = Join-Path $local 'ICM-Build'
$token = [guid]::NewGuid().ToString('N')
$run = Join-Path $cache "qa-$token\run"
$scratch = Join-Path $run 'Temp'
$custom = Join-Path $run ('ICM ' + [char]0x7F51 + [char]0x7EDC + ' App')
$marker = Join-Path $custom "$token.txt"
$settings = @{ Dark = 1; Accent = 7; Period = 2 }
Assert-LocalPath $cache
if (Test-Path -LiteralPath "$local\Programs") { Assert-LocalPath "$local\Programs" }
Assert-ReleaseTest (!(Test-Path -LiteralPath "$cache\qa-$token")) 'QA path collision'
Assert-NoInstall
[void][IO.Directory]::CreateDirectory($scratch)
Assert-LocalPath $scratch
Write-Host "PASS  Setup and installed build signatures. Private test logs in $run"
$shell = New-Object -ComObject WScript.Shell
try {
    Test-ReleaseInstall $custom
    Test-ReleaseInstall $default
} finally { [void][Runtime.InteropServices.Marshal]::ReleaseComObject($shell) }
