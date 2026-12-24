#requires -Version 5.1
# Only for the two trusted, isolated Inno test builds. Never launch ICM itself.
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
$uninstall = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\$($id)_is1"
$base = "HKCU:\Software\$id"
$prefs = "$base\Preferences"
$setup = "$base\Setup"
$context = "HKCU:\Software\Classes\exefile\shell\$id"
$desktop = Join-Path ([Environment]::GetFolderPath('DesktopDirectory')) "$id.lnk"
$programs = Join-Path ([Environment]::GetFolderPath('Programs')) "$id.lnk"

function Assert-Check([bool]$Condition, [string]$Message) {
    if (!$Condition) { throw $Message }
}

function Assert-PlainPath([string]$Path) {
    # Only local, existing files/directories. Reject junctions in ancestors too.
    Assert-Check ($Path -match '^[A-Za-z]:\\' -and $Path.Substring(2) -notmatch '[:*?"<>|]') "Unsafe path: $Path"
    while ($Path) {
        $item = Get-Item -LiteralPath $Path -Force
        Assert-Check (!($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) "Unexpected link: $Path"
        $Path = [IO.Path]::GetDirectoryName($Path)
    }
}

function Get-TestPackage([string]$Path) {
    $file = Get-Item -LiteralPath $Path
    Assert-PlainPath $file.FullName
    $info = [Diagnostics.FileVersionInfo]::GetVersionInfo($file.FullName)
    $version = $info.ProductVersion.TrimEnd()
    Assert-Check ($info.ProductName.TrimEnd() -ceq $id -and $version -match '^\d+\.\d+\.\d+(\.\d+)?$' -and
        $file.Name -ceq "$id-Setup-$version-x64.exe") "Refusing non-test package or mismatched tag: $Path"
    [pscustomobject]@{ Path = $file.FullName; Version = $version; Hash = (Get-FileHash -LiteralPath $file.FullName).Hash }
}

function Get-RegValue([string]$Path, [string]$Name) {
    $key = Get-Item -LiteralPath $Path
    try { $key.GetValue($Name) } finally { $key.Dispose() }
}

function Get-TestUninstaller {
    Assert-Check ($app -eq $customApp -or $app -eq $defaultApp) "Unexpected test destination: $app"
    Assert-PlainPath $app
    $location = Get-RegValue $uninstall 'InstallLocation'
    Assert-Check ($location -and $location.TrimEnd('\') -eq $app) "Unexpected InstallLocation: $location"
    $files = @(Get-ChildItem -LiteralPath $app -File -Force | Where-Object Name -Match '^unins\d{3}\.exe$')
    Assert-Check ($files.Count -eq 1) "Expected one test uninstaller in $app"
    $path = $files[0].FullName
    Assert-PlainPath $path
    Assert-PlainPath ([IO.Path]::ChangeExtension($path, '.dat'))
    $registered = Get-RegValue $uninstall 'UninstallString'
    Assert-Check ($registered -eq $path -or $registered -eq ('"{0}"' -f $path)) 'Unexpected uninstall command'
    # Return the validated local filename, never execute text from the registry.
    $path
}

function Invoke-TestSetup([string]$File, [string]$Stage, [string]$Options = '', [switch]$Reject) {
    Assert-PlainPath $root
    Assert-PlainPath $tempDir
    if (Test-Path -LiteralPath $app) { Assert-PlainPath $app }
    $log = Join-Path $root "$Stage.log"
    Assert-Check (!(Test-Path -LiteralPath $log)) "Log already exists: $log"
    $flags = '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /LOG="{0}"' -f $log
    if ($File -eq $old.Path -or $File -eq $new.Path) {
        Assert-PlainPath $File
        $package = if ($File -eq $old.Path) { $old } else { $new }
        Assert-Check ((Get-FileHash -LiteralPath $File).Hash -eq $package.Hash) 'Test package changed'
        $flags += " /SP- /NOCLOSEAPPLICATIONS /NORESTARTAPPLICATIONS $Options"
    } else {
        Assert-Check ($File -eq (Get-TestUninstaller)) 'Unverified uninstaller'
    }
    $process = Start-Process -FilePath $File -ArgumentList $flags -WorkingDirectory $root -Wait -PassThru -WindowStyle Hidden
    try { $code = $process.ExitCode } finally { $process.Dispose() }
    if ($Reject) {
        Assert-Check ($code -in 1,2) "Downgrade was not rejected at initialization (exit $code). See $log"
    } else {
        Assert-Check ($code -eq 0) "$Stage failed (exit $code). See $log"
    }
}

function Invoke-TestUninstall([string]$Stage, [scriptblock]$Verify) {
    $file = Get-TestUninstaller
    $hash = (Get-FileHash -LiteralPath $file).Hash
    Invoke-TestSetup $file $Stage
    # Verify the actual removal before touching the private Inno scratch area.
    try {
        & $Verify
        if ($Stage -in '07-uninstall','09-clean-uninstall') {
            $log = Get-Content -LiteralPath (Join-Path $root "$Stage.log") -Raw
            Assert-Check ($log -match 'ICM rule review fixture PASS without launch') "Rule viewer preflight failed. See $Stage.log"
            Write-Host 'PASS  Verified rule viewer path, digest and simulated outcomes without elevation'
        }
    } catch {
        $original = $_
        try { Clear-ICMTestTemp $tempDir $hash }
        catch { Write-Warning "Temporary files remain in $tempDir. $_" }
        throw $original
    }
    Clear-ICMTestTemp $tempDir $hash
}

function Remove-FailedTestInstall([string]$Stage) {
    if (Test-Path -LiteralPath $uninstall) {
        try { Invoke-TestUninstall $Stage {} }
        catch { Write-Warning "Test cleanup failed. Inspect $root. $_" }
    }
}

function Assert-Shortcut([string]$Path, [bool]$Expected) {
    Assert-Check ((Test-Path -LiteralPath $Path -PathType Leaf) -eq $Expected) "Shortcut selection mismatch: $Path"
    if (!$Expected) { return }
    $link = $shell.CreateShortcut($Path)
    try {
        Assert-Check ($link.TargetPath -eq $exe -and !$link.Arguments) "Shortcut target mismatch: $Path"
    } finally { [void][Runtime.InteropServices.Marshal]::ReleaseComObject($link) }
}

function Assert-Installed([string]$Version, [bool]$Full, [switch]$DefaultTasks) {
    Assert-PlainPath $exe
    [void](Get-TestUninstaller)
    Assert-Check ((Get-RegValue $uninstall 'DisplayVersion') -eq $Version) 'Wrong DisplayVersion'
    Assert-Check (([Diagnostics.FileVersionInfo]::GetVersionInfo($exe)).ProductVersion.TrimEnd() -eq $Version) 'Wrong installed ProductVersion'
    Assert-Check (Test-Path -LiteralPath $setup) 'Missing isolated setup state'
    Assert-Check ((Get-RegValue $setup 'Version') -eq $Version) 'Incorrect setup state version'
    Assert-Check ((Get-RegValue $setup 'Location') -eq $app) 'Incorrect setup state destination'
    Assert-Check ((Test-Path -LiteralPath $guide -PathType Leaf) -eq $Full) 'Guide selection mismatch'
    if ($Full) {
        Assert-PlainPath $guide
        Assert-Check ((Get-Item -LiteralPath $guide).Length -gt 0) 'Empty guide'
    }
    $extras = $Full -and !$DefaultTasks
    Assert-Shortcut $programs $true
    Assert-Shortcut $desktop $extras
    Assert-Check ((Test-Path -LiteralPath $context) -eq $extras) 'Context-menu selection mismatch'
    if ($extras) {
        $command = Get-RegValue "$context\command" ''
        Assert-Check ($command -eq ('"{0}" --inspect "%1"' -f $exe)) "Invalid context command: $command"
    }
    if ($seeded) {
        foreach ($name in $settings.Keys) {
            Assert-Check ((Get-RegValue $prefs $name) -eq $settings[$name]) "Preference changed: $name"
        }
        Assert-Sentinels
    }
}

function Assert-Sentinels {
    Assert-PlainPath $sentinel
    Assert-Check ([IO.File]::ReadAllText($sentinel) -ceq $token) 'An unrelated user file was changed'
    Assert-Check ((Get-RegValue $prefs 'UnrelatedValue') -ceq $token) 'An unrelated preference was changed'
}

function Assert-TestAbsent {
    # LocalAppData\Programs is shared. Never remove or enumerate that folder.
    Assert-PlainPath $local
    if (Test-Path -LiteralPath $appParent) { Assert-PlainPath $appParent }
    foreach ($path in @($uninstall, $base, $context, $desktop, $programs, $customApp, $defaultApp)) {
        Assert-Check (!(Test-Path -LiteralPath $path)) "Test namespace in use or uninstall residue: $path"
    }
}

function Assert-SentinelUninstall {
    Assert-Sentinels
    foreach ($path in @($uninstall, $setup, $context, $desktop, $programs)) {
        Assert-Check (!(Test-Path -LiteralPath $path)) "Uninstall left a test artifact: $path"
    }
    foreach ($name in $settings.Keys) {
        Assert-Check ($null -eq (Get-RegValue $prefs $name)) "Uninstall left a preference: $name"
    }
    $prefKey = Get-Item -LiteralPath $prefs
    try {
        Assert-Check ($prefKey.ValueCount -eq 1 -and !$prefKey.SubKeyCount) 'Unexpected preference leftovers'
    } finally { $prefKey.Dispose() }
    $rootKey = Get-Item -LiteralPath $base
    try {
        Assert-Check (!$rootKey.ValueCount -and $rootKey.SubKeyCount -eq 1) 'Unexpected registry leftovers'
    } finally { $rootKey.Dispose() }
    $files = @(Get-ChildItem -LiteralPath $app -Force)
    Assert-Check ($files.Count -eq 1 -and $files[0].FullName -eq $sentinel) 'Unexpected uninstall leftovers'
}

function Remove-SentinelFixtures {
    Assert-Check ($app -eq $customApp) 'Fixture cleanup is only valid for the custom destination'
    # Remove only fixtures bearing this run's unique token. No recursive deletes.
    if (Test-Path -LiteralPath $sentinel) {
        Assert-PlainPath $sentinel
        if ([IO.File]::ReadAllText($sentinel) -ceq $token) { [IO.File]::Delete($sentinel) }
    }
    if (Test-Path -LiteralPath $app) {
        Assert-PlainPath $app
        if (!(Get-ChildItem -LiteralPath $app -Force)) { [IO.Directory]::Delete($app, $false) }
    }
    if ((Test-Path -LiteralPath $prefs) -and (Get-RegValue $prefs 'UnrelatedValue') -ceq $token) {
        # If the uninstall check failed, remove only the exact test values
        # that still match, never other values or any nonempty key.
        foreach ($name in $settings.Keys) {
            if ((Get-RegValue $prefs $name) -eq $settings[$name]) {
                Remove-ItemProperty -LiteralPath $prefs -Name $name
            }
        }
        Remove-ItemProperty -LiteralPath $prefs -Name UnrelatedValue
        foreach ($path in @($prefs, $base)) {
            $key = Get-Item -LiteralPath $path
            try { $empty = !$key.ValueCount -and !$key.SubKeyCount } finally { $key.Dispose() }
            if ($empty) { Remove-Item -LiteralPath $path }
        }
    }
}

function Test-UpgradeLifecycle {
    $app = $customApp
    $exe = Join-Path $app 'ICM.exe'
    $guide = Join-Path $app 'Guide.html'
    $token = [guid]::NewGuid().ToString('N')
    $sentinel = Join-Path $app "$token.txt"
    $settings = @{ Dark = 1; Period = 2; Accent = 2 }
    $seeded = $false
    $allOptions = '/TASKS=desktopicon,startmenu,contextmenu /COMPONENTS=core,guide'
    try {
        Invoke-TestSetup $old.Path '01-install' ('/DIR="{0}" {1}' -f $app, $allOptions)
        Assert-Installed $old.Version $true
        Write-Host 'PASS  Initial install, Unicode destination, shortcuts, shell command and guide'

        if (!(Test-Path -LiteralPath $prefs)) { [void](New-Item -Path $prefs) }
        [void](New-ItemProperty -LiteralPath $prefs -Name UnrelatedValue -Value $token -PropertyType String)
        foreach ($name in $settings.Keys) {
            [void](New-ItemProperty -LiteralPath $prefs -Name $name -Value $settings[$name] -PropertyType DWord -Force)
        }
        [IO.File]::WriteAllText($sentinel, $token)
        $seeded = $true

        # No /DIR, /TASKS or /COMPONENTS. Setup must recover all previous choices.
        Invoke-TestSetup $new.Path '02-upgrade'
        Assert-Installed $new.Version $true
        $expected = (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash
        Write-Host "PASS  Upgrade $($old.Version) -> $($new.Version), saved choices and preferences"

        Invoke-TestSetup $old.Path '03-downgrade' -Reject
        Assert-Installed $new.Version $true
        Assert-Check ((Get-FileHash -LiteralPath $exe).Hash -eq $expected) 'Downgrade altered ICM.exe'
        Write-Host 'PASS  Downgrade rejected without replacing the installed executable'

        Invoke-TestSetup $new.Path '04-minimal' '/TASKS=startmenu /COMPONENTS=core'
        Assert-Installed $new.Version $false
        Write-Host 'PASS  Disabled optional components and tasks were removed'

        # Replace just this test copy with a zero-length file, without writing
        # through an existing file handle, symlink or hard link.
        Assert-PlainPath $exe
        Assert-Sentinels
        [IO.File]::Delete($exe)
        [IO.File]::Open($exe, [IO.FileMode]::CreateNew).Dispose()
        Invoke-TestSetup $new.Path '05-repair'
        Assert-Installed $new.Version $false
        Assert-Check ((Get-FileHash -LiteralPath $exe).Hash -eq $expected) 'Repair did not restore the original bytes'
        Write-Host 'PASS  Same-version repair restored the executable and preserved minimal choices'

        Invoke-TestSetup $new.Path '06-full' $allOptions
        Assert-Installed $new.Version $true
        Invoke-TestUninstall '07-uninstall' { Assert-SentinelUninstall }
        Write-Host 'PASS  Uninstall preserved the unrelated file and registry value'
    } finally {
        Remove-FailedTestInstall '98-cleanup-custom'
        Remove-SentinelFixtures
    }
}

function Test-CleanLifecycle {
    # No manual removal from LocalAppData or its shared parent. A directory
    # left by Setup, even when empty, must be reported as an uninstall failure.
    $app = $defaultApp
    $exe = Join-Path $app 'ICM.exe'
    $guide = Join-Path $app 'Guide.html'
    $seeded = $false
    try {
        # Omit /DIR, /TASKS and /COMPONENTS. Expect only Start and the guide.
        Invoke-TestSetup $new.Path '08-default'
        Assert-Installed $new.Version $true -DefaultTasks
        Assert-Check (!(Test-Path -LiteralPath $prefs)) 'Fresh setup unexpectedly wrote application preferences'
        Assert-Check ((Get-RegValue $setup 'Options') -eq 'startmenu') 'Incorrect default task list'
        Write-Host 'PASS  Default destination, Start menu only, guide included'
        Invoke-TestUninstall '09-clean-uninstall' { Assert-TestAbsent }
        Write-Host 'PASS  Clean uninstall removed the directory, shortcuts, menu and registration'
    } finally {
        Remove-FailedTestInstall '99-cleanup-default'
    }
}

# Keep the collision check outside all cleanup scopes. Only use release.ps1's
# random test namespace and the corresponding private qa-<tag>\run directory.
Assert-Check ($Tag -match '\A[0-9a-fA-F]{32}\z') 'Expected a generated test tag (GUID in N format)'
$old = Get-TestPackage $Older
$new = Get-TestPackage $Current
Assert-Check ([version]$old.Version -lt [version]$new.Version) 'Expected two increasing versions'
$root = [IO.Path]::GetFullPath($ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($WorkDir)).TrimEnd('\')
Assert-Check ($root -match '^[A-Za-z]:\\' -and $root.Substring(2) -notmatch '[:*?"<>|\[\]]|[. ]$' -and
    $root.EndsWith("\qa-$Tag\run", [StringComparison]::OrdinalIgnoreCase)) 'Expected a new qa-<tag>\run directory'
Assert-PlainPath ([IO.Path]::GetDirectoryName($root))
Assert-Check (!(Test-Path -LiteralPath $root)) "WorkDir must be new: $root"

$local = [Environment]::GetFolderPath('LocalApplicationData').TrimEnd('\')
Assert-Check ($local -and $env:LOCALAPPDATA -and $local -eq $env:LOCALAPPDATA.TrimEnd('\')) 'Conflicting LocalAppData locations'
$appParent = Join-Path $local 'Programs'
$defaultApp = Join-Path $appParent $id
# ASCII source for Windows PowerShell 5.1, Chinese characters in the actual path.
$customApp = Join-Path $root ("$id " + [char]0x7F51 + [char]0x7EDC + ' App')
Assert-TestAbsent
[void](New-Item -Path $root -ItemType Directory)
Assert-PlainPath $root
$tempDir = (New-Item -ItemType Directory -Path "$root\Temp").FullName
Assert-PlainPath $tempDir
$prior = @($env:TEMP, $env:TMP)
$shell = New-Object -ComObject WScript.Shell
try {
    $env:TEMP = $tempDir
    $env:TMP = $tempDir
    Test-UpgradeLifecycle
    # A failed upgrade, failed cleanup, or any collision skips the second run.
    Assert-TestAbsent
    Test-CleanLifecycle
    Write-Host "PASS  Installer tests. Logs in $root"
} finally {
    $env:TEMP, $env:TMP = $prior
    [void][Runtime.InteropServices.Marshal]::ReleaseComObject($shell)
}
