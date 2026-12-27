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

function Invoke-TestSetup([string]$File, [string]$Stage, [string]$Options = '', [switch]$Reject, [switch]$Blocked, [switch]$LateFailure, [switch]$Foreign, [switch]$GuideFailure,
                          [ValidateSet('core','guide')][string]$VerifyFailure) {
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
        if ($VerifyFailure) { $flags += " /ICMVerifyFailure=$VerifyFailure" }
        if ($GuideFailure) { $flags += ' /ICMLockAfterCore=6' }
        elseif ($LateFailure) { $flags += ' /ICMLockAfterCore=1' }
    } else {
        Assert-Check ($File -eq (Get-TestUninstaller)) 'Unverified uninstaller'
        if ($Options) {
            Assert-Check ($Options -in '/ICMTestBusyShortcut=4','/ICMTestBusyShortcut=5') 'Unexpected uninstall test'
            $flags += " $Options"
        }
    }
    $process = Start-Process -FilePath $File -ArgumentList $flags -WorkingDirectory $root -Wait -PassThru -WindowStyle Hidden
    try { $code = $process.ExitCode } finally { $process.Dispose() }
    if ($VerifyFailure) {
        $detail = Get-Content -LiteralPath $log -Raw
        Assert-Check ($code -ne 0 -and $detail.Contains("ICM test verification failure: $VerifyFailure") -and
            !$detail.Contains('Installation process succeeded')) "Expected fatal copy error in $Stage (exit $code). See $log"
    } elseif ($LateFailure -or $GuideFailure) {
        $detail = Get-Content -LiteralPath $log -Raw
        $expected = if ($GuideFailure) { 'ICM retained verified digest for retry: Guide.html' } else { 'ICM restored previous ICM.exe' }
        Assert-Check ($code -ne 0 -and $detail -match 'ICM test lock acquired after core replacement' -and
            $detail -match 'Rolling back changes' -and $detail.Contains($expected)) "Expected a rollback after replacing the core (exit $code). See $log"
    } elseif ($Foreign) {
        Assert-Check ($File -eq $new.Path -and $code -eq 7) "Expected task conflict (exit $code). See $log"
    } elseif ($Blocked) {
        $refused = if ($File -eq $new.Path) { $code -eq 7 } else { $code -ne 0 }
        Assert-Check ($refused -and (Get-Content -LiteralPath $log -Raw) -match 'ICM file unavailable:') "Expected a file conflict (exit $code). See $log"
    } elseif ($Reject) {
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

function Test-TaskConflicts([switch]$EmptyTasks) {
    # Both entries have the usual target but were added after deselection.
    # Refuse to claim them, even if the separate Options value is stale.
    Assert-Check (!(Test-Path -LiteralPath $desktop) -and !(Test-Path -LiteralPath $context)) 'Unexpected task fixture collision'
    $command = '"{0}" --inspect "%1"' -f $exe
    $hash = $null
    $saved = Get-RegValue $setup 'Options'
    try {
        Assert-PlainPath ([IO.Path]::GetDirectoryName($desktop))
        $link = $shell.CreateShortcut($desktop)
        try {
            $link.TargetPath = $exe
            $link.Description = $token
            $link.Save()
        } finally { [void][Runtime.InteropServices.Marshal]::ReleaseComObject($link) }
        Assert-Shortcut $desktop $true
        $hash = (Get-FileHash -LiteralPath $desktop).Hash
        [void](New-Item -Path $context -Value $token)
        [void](New-Item -Path "$context\command" -Value $command)
        Set-ItemProperty -LiteralPath $setup -Name Options -Value 'desktopicon,startmenu,contextmenu'
        if ($EmptyTasks) {
            # An explicit empty selection is valid and wins over stale Options.
            Set-ItemProperty -LiteralPath $uninstall -Name 'Inno Setup: Selected Tasks' -Value ''
            Invoke-TestSetup $new.Path '11-repair-empty' '/MERGETASKS=!desktopicon,!startmenu,!contextmenu'
            Assert-Shortcut $programs $false
            Assert-Check ((Get-RegValue $setup 'Options') -ceq '') 'Repair did not preserve the empty task selection'
            Set-ItemProperty -LiteralPath $uninstall -Name 'Inno Setup: Selected Tasks' -Value ''
            Set-ItemProperty -LiteralPath $setup -Name Options -Value 'desktopicon,startmenu,contextmenu'
            Invoke-TestUninstall '12-uninstall-empty' {}
        } else {
            foreach ($task in 'desktopicon','contextmenu') {
                Invoke-TestSetup $new.Path "04-foreign-$task" "/TASKS=startmenu,$task /COMPONENTS=core" -Foreign
            }
            Invoke-TestSetup $new.Path '04-retain-foreign' '/TASKS=startmenu /COMPONENTS=core'
        }
        Assert-Check ((Get-FileHash -LiteralPath $desktop).Hash -eq $hash) 'Setup changed the manual shortcut'
        Assert-Check ((Get-RegValue $context '') -ceq $token -and (Get-RegValue "$context\command" '') -ceq $command) 'Setup changed the manual menu'
        if ($EmptyTasks) { Write-Host 'PASS  Explicit empty tasks preserved manual items during repair and uninstall despite stale Options' }
        else { Write-Host 'PASS  Same-target manual shortcut and menu survived task conflicts and repair' }
    } finally {
        if ((Test-Path -LiteralPath $setup) -and (Get-RegValue $setup 'Options') -ceq 'desktopicon,startmenu,contextmenu') {
            Set-ItemProperty -LiteralPath $setup -Name Options -Value $saved
        }
        if ($hash -and (Test-Path -LiteralPath $desktop)) {
            Assert-PlainPath $desktop
            if ((Get-FileHash -LiteralPath $desktop).Hash -eq $hash) { [IO.File]::Delete($desktop) }
        }
        foreach ($path in @("$context\command", $context)) {
            if (!(Test-Path -LiteralPath $path)) { continue }
            $expected = if ($path -eq $context) { $token } else { $command }
            $key = Get-Item -LiteralPath $path
            try { $ours = !$key.SubKeyCount -and $key.ValueCount -eq 1 -and $key.GetValue('') -ceq $expected }
            finally { $key.Dispose() }
            if ($ours) { Remove-Item -LiteralPath $path }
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
        foreach ($name in 'core','guide') {
            Invoke-TestSetup $new.Path "00-invalid-$name" ('/DIR="{0}" {1}' -f $app, $allOptions) -VerifyFailure $name
            foreach ($entry in @($setup,$uninstall,$desktop,$programs,$context,$exe,$guide)) {
                Assert-Check (!(Test-Path -LiteralPath $entry)) "Failed first-install verification created $entry"
            }
        }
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

        $remover = Get-TestUninstaller
        $journal = [IO.Path]::ChangeExtension($remover,'.dat')
        $original = @{}
        foreach ($file in @($exe,$guide,$remover,$journal)) { $original[$file] = (Get-FileHash -LiteralPath $file).Hash }
        $record = @{}
        foreach ($field in @('Options','CoreSHA256','GuideSHA256','DesktopSHA256','StartSHA256')) {
            $record[$field] = Get-RegValue $setup $field
        }
        foreach ($file in @($exe,$guide,$remover,$journal,$desktop,$programs)) {
            Assert-PlainPath $file
            $locked = [IO.File]::Open($file,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::Read)
            $name = if ($file -eq $desktop) { 'desktop' } elseif ($file -eq $programs) { 'startmenu' } else { [IO.Path]::GetFileName($file) }
            try { Invoke-TestSetup $new.Path "01-busy-$name" -Blocked }
            finally { $locked.Dispose() }
            Assert-Installed $old.Version $true
            foreach ($prior in $original.Keys) {
                Assert-Check ((Get-FileHash -LiteralPath $prior).Hash -eq $original[$prior]) "Blocked upgrade changed $prior"
            }
        }
        Write-Host 'PASS  Upgrade refused locked program, guide, uninstaller, journal and shortcuts before writing'
        foreach ($name in 'core','guide') {
            Invoke-TestSetup $new.Path "01-invalid-$name" '/TASKS=startmenu /COMPONENTS=core,guide' -VerifyFailure $name
            Assert-Installed $old.Version $true
            foreach ($prior in $original.Keys) {
                Assert-Check ((Get-FileHash -LiteralPath $prior).Hash -eq $original[$prior]) "Failed verification changed $prior"
            }
            foreach ($field in $record.Keys) {
                Assert-Check ((Get-RegValue $setup $field) -ceq $record[$field]) "Failed verification changed $field"
            }
        }
        Write-Host 'PASS  Verification failures stopped setup before committing the installation or changing prior records'
        Invoke-TestSetup $new.Path '01-rollback' '/TASKS=startmenu /COMPONENTS=core' -LateFailure
        Assert-Installed $old.Version $true
        foreach ($prior in $original.Keys) {
            Assert-Check ((Get-FileHash -LiteralPath $prior).Hash -eq $original[$prior]) "Rollback changed $prior"
        }
        foreach ($field in $record.Keys) {
            Assert-Check ((Get-RegValue $setup $field) -ceq $record[$field]) "Rollback changed $field"
        }
        Assert-Check (!(Get-ChildItem -LiteralPath $app -Force -Filter '*.bak')) 'Rollback left a backup'
        Write-Host 'PASS  Late Inno failure restored the old files, registration, options and preferences'

        # No /DIR, /TASKS or /COMPONENTS. Setup must recover all previous choices.
        Invoke-TestSetup $new.Path '02-upgrade'
        Assert-Installed $new.Version $true
        Assert-LinkDigests
        $expected = (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash
        Write-Host "PASS  Upgrade $($old.Version) -> $($new.Version), saved choices and preferences"

        Invoke-TestSetup $old.Path '03-downgrade' -Reject
        Assert-Installed $new.Version $true
        Assert-Check ((Get-FileHash -LiteralPath $exe).Hash -eq $expected) 'Downgrade altered ICM.exe'
        Write-Host 'PASS  Downgrade rejected without replacing the installed executable'

        $priorOptions = Get-RegValue $setup 'Options'
        Assert-PlainPath $desktop
        foreach ($share in @([IO.FileShare]::Read,[IO.FileShare]::None)) {
            $locked = [IO.File]::Open($desktop,[IO.FileMode]::Open,[IO.FileAccess]::Read,$share)
            try {
                Invoke-TestSetup $new.Path "03-locked-keep-$share" $allOptions -Blocked
                Invoke-TestSetup $new.Path "03-locked-choice-$share" '/TASKS=startmenu /COMPONENTS=core' -Blocked
                Invoke-TestSetup (Get-TestUninstaller) "03-locked-uninstall-$share" -Blocked
            } finally { $locked.Dispose() }
            Assert-Installed $new.Version $true
            Assert-Check ((Get-RegValue $setup 'Options') -ceq $priorOptions) 'Blocked operation lost task ownership'
            Write-Host "PASS  Shortcut lock ($share) preserved registration, preferences, menu and options for retry"
        }

        Invoke-TestSetup $new.Path '04-minimal' '/TASKS=startmenu /COMPONENTS=core'
        Assert-Installed $new.Version $false
        Assert-Check ($null -eq (Get-RegValue $setup 'GuideSHA256')) 'Deselection left a stale guide digest'
        Write-Host 'PASS  Disabled optional components and tasks were removed'
        Set-ItemProperty -LiteralPath $uninstall -Name 'Inno Setup: Selected Components' -Value 'core,invalid'
        Set-ItemProperty -LiteralPath $setup -Name GuideSHA256 -Value 'damaged'
        Invoke-TestSetup $new.Path '04-bad-component-and-digest'
        Assert-Installed $new.Version $false
        Assert-Check ($null -eq (Get-RegValue $setup 'GuideSHA256')) 'Repair retained a malformed guide digest'
        Write-Host 'PASS  Two damaged records did not add the optional guide during repair'
        Test-TaskConflicts
        Assert-Installed $new.Version $false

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
        foreach ($field in @('CoreSHA256','GuideSHA256')) {
            Remove-ItemProperty -LiteralPath $setup -Name $field
        }
        Invoke-TestSetup $new.Path '06-rebuild-record'
        Assert-Installed $new.Version $true
        Assert-Check ((Get-RegValue $setup 'CoreSHA256') -eq $expected -and
            (Get-RegValue $setup 'GuideSHA256') -eq (Get-FileHash -LiteralPath $guide).Hash) 'Repair did not restore package digests'
        Write-Host 'PASS  Same-version repair restored both missing registry digests'
        Set-ItemProperty -LiteralPath $setup -Name CoreSHA256 -Value 'damaged'
        Set-ItemProperty -LiteralPath $setup -Name GuideSHA256 -Value ('0'*64)
        Invoke-TestSetup $new.Path '06-recover-corrupt'
        Assert-Installed $new.Version $true
        Assert-Check ((Get-RegValue $setup 'CoreSHA256') -eq $expected -and
            (Get-RegValue $setup 'GuideSHA256') -eq (Get-FileHash -LiteralPath $guide).Hash) 'Repair did not restore corrupt digests'
        Write-Host 'PASS  Same-version repair restored both corrupt registry digests'
        Assert-Check ((Get-RegValue $uninstall 'Inno Setup: Selected Tasks') -ceq (Get-RegValue $setup 'Options')) 'Inno task record mismatch'
        Remove-ItemProperty -LiteralPath $setup -Name 'Options'
        Invoke-TestUninstall '07-uninstall' { Assert-SentinelUninstall }
        Write-Host 'PASS  Missing Options recovered from the Inno task record during uninstall'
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

        # Invalid Inno data must not enable a desktop link or drop the guide.
        # An explicit task override still wins over saved selections.
        Set-ItemProperty -LiteralPath $uninstall -Name 'Inno Setup: Selected Tasks' -Value 'desktopicon,DESKTOPICON'
        Set-ItemProperty -LiteralPath $uninstall -Name 'Inno Setup: Selected Components' -Value 'core,invalid'
        Invoke-TestSetup $new.Path '08-repair-selections'
        Assert-Installed $new.Version $true -DefaultTasks
        Assert-Check ((Get-RegValue $setup 'Options') -ceq 'startmenu') 'Repair introduced unrequested tasks'
        Assert-Check ((Get-RegValue $uninstall 'Inno Setup: Selected Components') -ceq 'core,guide') 'Guide selection not restored'
        Set-ItemProperty -LiteralPath $uninstall -Name 'Inno Setup: Selected Tasks' -Value 'desktopicon,DESKTOPICON'
        Invoke-TestSetup $new.Path '08-merge-corrupt' '/MERGETASKS=contextmenu'
        Assert-Shortcut $desktop $false
        Assert-Shortcut $programs $true
        Assert-Check ((Get-RegValue $setup 'Options') -ceq 'startmenu,contextmenu' -and
            (Test-Path -LiteralPath $context)) 'Merge inherited unexpected options from the corrupt task list'
        Write-Host 'PASS  Merge applied only the requested changes to the verified task selection'
        Invoke-TestSetup $new.Path '08-merge-tasks' '/MERGETASKS=desktopicon,!contextmenu'
        Assert-Shortcut $desktop $true
        Assert-Shortcut $programs $true
        Assert-Check (!(Test-Path -LiteralPath $context)) 'Merge unexpectedly created a menu'
        Invoke-TestSetup $new.Path '08-reset-tasks' '/TASKS=startmenu /ICMTestBusyShortcut=1'
        Assert-Installed $new.Version $true -DefaultTasks
        $retryLog = Get-Content -LiteralPath (Join-Path $root '08-reset-tasks.log') -Raw
        Assert-Check ($retryLog -match 'ICM shortcut deletion failed:' -and
            $retryLog -match 'ICM shortcut removed on retry:') 'Missing late shortcut contention and recovery'
        Write-Host 'PASS  Desktop shortcut recovered from a sharing violation after preflight'
        foreach ($mode in 2,3) {
            Invoke-TestSetup $new.Path "08-add-link-$mode" '/MERGETASKS=desktopicon'
            Assert-LinkDigests
            Invoke-TestSetup $new.Path "08-lock-read-$mode" "/TASKS=startmenu /ICMTestBusyShortcut=$mode"
            Assert-Installed $new.Version $true -DefaultTasks
            $retryLog = Get-Content -LiteralPath (Join-Path $root "08-lock-read-$mode.log") -Raw
            Assert-Check ($retryLog -match 'Shortcut ownership unavailable:' -and
                $retryLog -match 'ICM shortcut removed on retry:' -and
                ($mode -eq 2 -or $retryLog -match 'ICM shortcut deletion failed:')) "Missing retry after exclusive read lock ($mode)"
        }
        Write-Host 'PASS  First read and retry read recovered from exclusive shortcut locks'
        Write-Host 'PASS  Silent repair recovered selected tasks and guide, preserving explicit task overrides'
        $remover = Get-TestUninstaller
        $locked = [IO.File]::Open($remover,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::Read)
        try { Invoke-TestSetup $remover '08-locked-uninstaller' -Blocked }
        finally { $locked.Dispose() }
        Assert-Installed $new.Version $true -DefaultTasks
        Remove-ItemProperty -LiteralPath $setup -Name 'GuideSHA256'
        Set-ItemProperty -LiteralPath $uninstall -Name 'Inno Setup: Selected Tasks' -Value 'desktopicon,DESKTOPICON'
        Invoke-TestUninstall '09-clean-uninstall' { Assert-TestAbsent }
        Write-Host 'PASS  Retry recovered Options after corrupt Inno tasks and removed all items despite a lost guide digest'
        $token = [guid]::NewGuid().ToString('N')
        Invoke-TestSetup $new.Path '10-no-tasks' '/MERGETASKS=!desktopicon,!startmenu,!contextmenu'
        Assert-Shortcut $programs $false
        Test-TaskConflicts -EmptyTasks
        Assert-TestAbsent
    } finally {
        Remove-FailedTestInstall '99-cleanup-default'
    }
}

function Assert-LinkDigests {
    Assert-Check ((Get-RegValue $setup 'DesktopSHA256') -eq (Get-FileHash -LiteralPath $desktop).Hash -and
        (Get-RegValue $setup 'StartSHA256') -eq (Get-FileHash -LiteralPath $programs).Hash) 'Missing shortcut identity'
}

function Test-EditedShortcuts {
    $app = $defaultApp
    $exe = Join-Path $app 'ICM.exe'
    $edits = @{}
    try {
        Invoke-TestSetup $new.Path '13-add-links' '/TASKS=desktopicon,startmenu'
        Assert-LinkDigests
        # Damaged evidence must not be treated as an older installation.
        foreach ($value in 'damaged',('0' * 64)) {
            Set-ItemProperty -LiteralPath $setup -Name DesktopSHA256 -Value $value
            Invoke-TestSetup $new.Path "13-digest-$($value.Length)" -Foreign
        }
        # Simulate a pre-digest installation and verify migration in place.
        Remove-ItemProperty -LiteralPath $setup -Name DesktopSHA256,StartSHA256
        Invoke-TestSetup $new.Path '13-legacy-links'
        Assert-LinkDigests
        foreach ($path in $desktop,$programs) {
            Assert-PlainPath $path
            Assert-Shortcut $path $true
            $previous = (Get-FileHash -LiteralPath $path).Hash
            $link = $shell.CreateShortcut($path)
            try {
                if ($path -eq $desktop) { $link.WorkingDirectory = $root }
                else { $link.Description = "Edited $Tag"; $link.WindowStyle = 7 }
                $link.Save()
            } finally { [void][Runtime.InteropServices.Marshal]::ReleaseComObject($link) }
            $edits[$path] = (Get-FileHash -LiteralPath $path).Hash
            Assert-Check ($edits[$path] -ne $previous) 'Shortcut fixture did not change'
            Assert-Shortcut $path $true
            if ($path -eq $desktop) {
                Invoke-TestSetup $new.Path '13-keep-edited' -Foreign
                Invoke-TestSetup $new.Path '13-deselect-edited' '/TASKS=startmenu'
                Assert-Check ($null -eq (Get-RegValue $setup 'DesktopSHA256')) 'Deselected link retained ownership'
            } else {
                # With no digest, a nonstandard description/style still identifies a user edit.
                Remove-ItemProperty -LiteralPath $setup -Name StartSHA256
                Invoke-TestSetup $new.Path '13-keep-edited-legacy' -Foreign
                Invoke-TestUninstall '13-remove-edited' {}
            }
            foreach ($item in $edits.Keys) {
                Assert-Check ((Get-FileHash -LiteralPath $item).Hash -eq $edits[$item]) "Edited shortcut was not preserved: $item"
            }
        }
        Write-Host 'PASS  Rejected changed digests and recovered standard legacy shortcuts'
        Write-Host 'PASS  Repair, deselection and uninstall preserved custom shortcuts'
    } finally {
        Remove-FailedTestInstall '99-cleanup-edits'
        foreach ($path in $edits.Keys) {
            if (!(Test-Path -LiteralPath $path)) { continue }
            Assert-PlainPath $path
            if ((Get-FileHash -LiteralPath $path).Hash -eq $edits[$path]) { [IO.File]::Delete($path) }
        }
    }
    Assert-TestAbsent
}

function Assert-PendingLink([string]$Name, [string]$Path, [string]$Stage, [string]$Failure) {
    Assert-Shortcut $Path $true
    $hash = (Get-FileHash -LiteralPath $Path).Hash
    Assert-Check ((Get-RegValue $setup $Name) -eq $hash -and
        (Get-RegValue $setup "Pending$Name") -eq $hash) "Missing verified pending digest for $Name"
    $log = Get-Content -LiteralPath (Join-Path $root "$Stage.log") -Raw
    Assert-Check (([regex]::Matches($log,$Failure)).Count -ge 4 -and
        $log -match 'ICM shortcut pending removal:') "Did not exhaust removal retries in $Stage"
}

function Test-PendingShortcuts {
    $app = $defaultApp
    $exe = Join-Path $app 'ICM.exe'
    $edited = $null
    try {
        Invoke-TestSetup $old.Path '14-legacy' '/TASKS=desktopicon,startmenu'
        $original = (Get-FileHash -LiteralPath $desktop).Hash
        Invoke-TestSetup $new.Path '14-locked-upgrade' '/TASKS=startmenu /ICMTestBusyShortcut=4'
        Assert-PendingLink 'DesktopSHA256' $desktop '14-locked-upgrade' 'Shortcut ownership unavailable:'
        Assert-Check ((Get-RegValue $setup 'Options') -ceq 'startmenu' -and
            (Get-RegValue $uninstall 'Inno Setup: Selected Tasks') -ceq 'startmenu') 'Pending link changed selected tasks'
        Invoke-TestSetup $new.Path '14-locked-repair' '/ICMTestBusyShortcut=5'
        Assert-PendingLink 'DesktopSHA256' $desktop '14-locked-repair' 'ICM shortcut deletion failed:'
        Set-ItemProperty -LiteralPath $setup -Name PendingDesktopSHA256 -Value ('0' * 64)
        Invoke-TestSetup $new.Path '14-stale-marker' '/MERGETASKS=desktopicon' -Foreign
        Set-ItemProperty -LiteralPath $setup -Name PendingDesktopSHA256 -Value (Get-RegValue $setup 'DesktopSHA256')
        Invoke-TestSetup $new.Path '14-reselect' '/TASKS=desktopicon /ICMTestBusyShortcut=5'
        Assert-Check ($null -eq (Get-RegValue $setup 'PendingDesktopSHA256') -and
            (Get-RegValue $setup 'DesktopSHA256') -eq $original) 'Reselection did not recover the original shortcut'
        Assert-PendingLink 'StartSHA256' $programs '14-reselect' 'ICM shortcut deletion failed:'
        Invoke-TestSetup $new.Path '14-retry'
        Assert-Shortcut $desktop $true
        Assert-Shortcut $programs $false
        Assert-Check ($null -eq (Get-RegValue $setup 'StartSHA256') -and
            $null -eq (Get-RegValue $setup 'PendingStartSHA256')) 'Retry kept stale shortcut records'
        Write-Host 'PASS  Persistent late locks survived upgrade and repair, then reselection and cleanup succeeded'

        Invoke-TestSetup $new.Path '14-both' '/TASKS=desktopicon,startmenu'
        Invoke-TestSetup $new.Path '14-both-locked' '/MERGETASKS=!desktopicon,!startmenu /ICMTestBusyShortcut=4'
        Assert-PendingLink 'DesktopSHA256' $desktop '14-both-locked' 'Shortcut ownership unavailable:'
        Assert-PendingLink 'StartSHA256' $programs '14-both-locked' 'Shortcut ownership unavailable:'
        Assert-PlainPath $desktop
        $link = $shell.CreateShortcut($desktop)
        try { $link.Description = "Edited $Tag"; $link.Save() }
        finally { [void][Runtime.InteropServices.Marshal]::ReleaseComObject($link) }
        $edited = (Get-FileHash -LiteralPath $desktop).Hash
        Assert-Check ($edited -ne $original) 'Pending shortcut fixture was not edited'
        Invoke-TestSetup $new.Path '14-reselect-edited' '/MERGETASKS=desktopicon' -Foreign
        Invoke-TestUninstall '14-uninstall' {
            Assert-Shortcut $programs $false
            Assert-Check ((Get-FileHash -LiteralPath $desktop).Hash -eq $edited) 'Uninstall deleted or rewrote an edited pending link'
        }
        Write-Host 'PASS  Uninstall retried the unchanged pending link and preserved the edited one'
    } finally {
        Remove-FailedTestInstall '99-cleanup-pending'
        if ($edited -and (Test-Path -LiteralPath $desktop)) {
            Assert-PlainPath $desktop
            if ((Get-FileHash -LiteralPath $desktop).Hash -eq $edited) { [IO.File]::Delete($desktop) }
        }
    }
    Assert-TestAbsent
}

function Test-LateShortcutLocks {
    $app = $defaultApp
    $exe = Join-Path $app 'ICM.exe'
    $edited = ''
    try {
        Invoke-TestSetup $new.Path '16-create-busy' '/TASKS=desktopicon,startmenu /ICMTestBusyShortcut=6'
        Assert-Shortcut $desktop $true
        Assert-Shortcut $programs $true
        $initial = Get-RegValue $setup 'DesktopSHA256'
        Assert-Check ($initial -match '^@\d' -and
            (Get-RegValue $setup 'StartSHA256') -eq (Get-FileHash -LiteralPath $programs).Hash) 'Missing provisional identity or early digest'
        $log = Get-Content -LiteralPath (Join-Path $root '16-create-busy.log') -Raw
        Assert-Check ([regex]::Matches($log,'Shortcut ownership unavailable:').Count -eq 6) 'Expected two persistent read locks during link registration'
        Set-ItemProperty -LiteralPath $setup -Name DesktopSHA256 -Value ($initial+'0')
        Invoke-TestSetup $new.Path '16-tampered-stamp' -Foreign
        Set-ItemProperty -LiteralPath $setup -Name DesktopSHA256 -Value $initial
        Invoke-TestSetup $new.Path '16-repair-busy'
        Assert-LinkDigests
        Write-Host 'PASS  New shortcut registration survived early and late read locks, then repair required matching evidence'
        foreach ($kind in 4,5) {
            $remover = Get-TestUninstaller
            $hash = (Get-FileHash -LiteralPath $remover).Hash
            Invoke-TestSetup $remover "16-remove-busy-$kind" "/ICMTestBusyShortcut=$kind" -Blocked
            Assert-PlainPath $exe
            Assert-LinkDigests
            Assert-Check ((Get-FileHash -LiteralPath (Get-TestUninstaller)).Hash -eq $hash) 'Late lock altered the uninstaller'
            Clear-ICMTestTemp $tempDir $hash
        }
        Invoke-TestUninstall '16-retry-remove' { Assert-TestAbsent }
        Write-Host 'PASS  Uninstall late shortcut locks retained links, application and registration for retry'

        Invoke-TestSetup $new.Path '16-new-edited' '/TASKS=desktopicon /ICMTestBusyShortcut=6'
        Assert-PlainPath $desktop
        $link = $shell.CreateShortcut($desktop)
        try { $link.Description = "Edited $Tag"; $link.Save() }
        finally { [void][Runtime.InteropServices.Marshal]::ReleaseComObject($link) }
        $edited = (Get-FileHash -LiteralPath $desktop).Hash
        Invoke-TestSetup $new.Path '16-refuse-edited' -Foreign
        Invoke-TestUninstall '16-preserve-edited' {
            Assert-Check ((Get-FileHash -LiteralPath $desktop).Hash -eq $edited) 'Adopted an edited shortcut after a registration lock'
        }
        Write-Host 'PASS  Late lock recovery preserved a modified link'
    } finally {
        Remove-FailedTestInstall '99-cleanup-late-lock'
        if ($edited -and (Test-Path -LiteralPath $desktop)) {
            Assert-PlainPath $desktop
            if ((Get-FileHash -LiteralPath $desktop).Hash -eq $edited) { [IO.File]::Delete($desktop) }
        }
    }
    Assert-TestAbsent
}

function Test-PendingGuideUninstall {
    Assert-TestAbsent
    $app = $customApp
    $guide = Join-Path $app 'Guide.html'
    try {
        Invoke-TestSetup $new.Path '17-core-only' ('/DIR="{0}" /TASKS="" /COMPONENTS=core' -f $app)
        Assert-Check (!(Test-Path -LiteralPath $guide) -and $null -eq (Get-RegValue $setup 'GuideSHA256')) 'Unexpected initial guide'
        Invoke-TestSetup $new.Path '17-failed-addition' '/TASKS="" /COMPONENTS=core,guide' -GuideFailure
        Assert-PlainPath $guide
        $digest = (Get-FileHash -LiteralPath $guide).Hash
        Assert-Check ((Get-RegValue $setup 'GuideSHA256') -eq $digest -and
            (Get-RegValue $setup 'PendingGuideSHA256') -eq $digest) 'Guide rollback did not retain verified ownership'
        Invoke-TestUninstall '17-direct-uninstall' { Assert-TestAbsent }
        Write-Host 'PASS  Direct uninstall after a failed guide addition removed the file and both pending values'
    } finally {
        Remove-FailedTestInstall '99-cleanup-pending-guide'
    }
}

function Assert-Menu([string]$Title, [string]$Icon) {
    Assert-Check ((Get-RegValue $context '') -ceq $Title -and (Get-RegValue $context 'Icon') -ceq $Icon -and
        (Get-RegValue "$context\command" '') -ceq ('"{0}" --inspect "%1"' -f $exe)) 'Unexpected change to Explorer menu'
}

function Test-EditedMenus {
    $app = $defaultApp
    $exe = Join-Path $app 'ICM.exe'
    $titles = @{
        en = 'View network connections in ICM'
        zh = -join [char[]](0x5728,32,73,67,77,32,0x4E2D,0x67E5,0x770B,0x7F51,0x7EDC,0x8FDE,0x63A5)
    }
    foreach ($lang in 'en','zh') {
        $other = if ($lang -eq 'en') { 'zh' } else { 'en' }
        foreach ($action in 'deselect','uninstall') {
            $stage = "15-$lang-$action"
            $title = $titles[$lang]
            $icon = '"{0}",0' -f $exe
            try {
                Invoke-TestSetup $old.Path "$stage-install" "/LANG=$lang /TASKS=contextmenu"
                Assert-Menu $title $icon
                Invoke-TestSetup $new.Path "$stage-upgrade" "/LANG=$other"
                Assert-Menu $title $icon
                if ($action -eq 'deselect') {
                    $sameDir = Join-Path (Split-Path -Parent $app) (Split-Path -Leaf $app).ToLowerInvariant()
                    Assert-Check ($sameDir -ieq $app -and $sameDir -cne $app) 'Expected case-only path variation'
                    Invoke-TestSetup $new.Path "$stage-case" ('/DIR="{0}" /TASKS=contextmenu' -f $sameDir)
                    Assert-Menu $title $icon
                }
                if ($lang -eq 'en') {
                    $title = "Edited $Tag"
                    Set-Item -LiteralPath $context -Value $title
                } else {
                    $icon = '"{0}",1' -f $exe
                    Set-ItemProperty -LiteralPath $context -Name Icon -Value $icon
                }
                Assert-Menu $title $icon
                Invoke-TestSetup $new.Path "$stage-repair" -Foreign
                Assert-Menu $title $icon
                if ($action -eq 'deselect') {
                    Invoke-TestSetup $new.Path "$stage-disable" '/MERGETASKS=!contextmenu'
                    Assert-Menu $title $icon
                }
                Invoke-TestUninstall "$stage-remove" { Assert-Menu $title $icon }
            } finally {
                Remove-FailedTestInstall "99-cleanup-$stage"
                # Only the exact two test keys, with no unrelated values or children.
                if (Test-Path -LiteralPath $context) {
                    Assert-Menu $title $icon
                    foreach ($path in @("$context\command", $context)) {
                        $count = if ($path -eq $context) { 2 } else { 1 }
                        $key = Get-Item -LiteralPath $path
                        try { $ours = !$key.SubKeyCount -and $key.ValueCount -eq $count }
                        finally { $key.Dispose() }
                        if ($ours) { Remove-Item -LiteralPath $path }
                    }
                }
            }
            Assert-TestAbsent
        }
    }
    Write-Host 'PASS  Bilingual upgrade, repair, deselection and uninstall preserved custom menu titles and icons'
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
    Assert-TestAbsent
    Test-EditedShortcuts
    Test-PendingShortcuts
    Test-EditedMenus
    Test-LateShortcutLocks
    Test-PendingGuideUninstall
    Write-Host "PASS  Installer tests. Logs in $root"
} finally {
    $env:TEMP, $env:TMP = $prior
    [void][Runtime.InteropServices.Marshal]::ReleaseComObject($shell)
}
