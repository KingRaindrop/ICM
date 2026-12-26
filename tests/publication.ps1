#requires -Version 5.1
# Transaction tests using ordinary text fixtures in a fresh build directory.
# Does not invoke the compiler, installer, signing tools or the real dist.
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. "$root\scripts\publication.ps1"
$number = '1.2.3'
$files = @('ICM.exe', "ICM-Setup-$number-x64.exe", "ICM-Portable-$number-x64.zip", 'SHA256SUMS.txt')
$build = Join-Path $root 'build'
[void][IO.Directory]::CreateDirectory($build)
Assert-ICMReleaseItem $build -Directory
$run = Join-Path $build ('publication-' + [guid]::NewGuid().ToString('N'))
[void](New-Item -ItemType Directory -Path $run)
Assert-ICMReleaseItem $run -Directory

function Test-ReleaseLocks {
    $marker = Join-Path $run '.icm-release.lock'
    [IO.File]::WriteAllText($marker, 'existing file')
    try {
        $unexpected = Enter-ICMReleaseLock $run
        $unexpected.Dispose()
        throw 'Pre-existing lock file was reused'
    } catch { if ($_.Exception.Message -notlike 'Release lock unavailable*') { throw } }
    if ([IO.File]::ReadAllText($marker) -cne 'existing file') { throw 'Changed pre-existing lock file' }
    [IO.File]::Delete($marker)

    # Two independent publication calls must never enter Prepare together.
    $held = Enter-ICMReleaseLock $run
    try {
        Publish-ICMRelease -Directory $run -Version $number -Prepare { throw 'Overlapping publication' } -Verify {}
        throw 'Unexpected publication success'
    } catch { if ($_.Exception.Message -notlike 'Release lock unavailable*') { throw } }
    finally { $held.Dispose() }
    if (Test-Path -LiteralPath $marker) { throw 'Release lock was not removed' }

    # Exercise both real batch entry points in a separate checkout. Even if
    # locking regresses the invalid version prevents compilation or packaging.
    $scripts = (New-Item -ItemType Directory -Path (Join-Path $run 'scripts')).FullName
    $work = (New-Item -ItemType Directory -Path (Join-Path $run 'build')).FullName
    $batch = Join-Path $run 'build.cmd'
    $helper = Join-Path $scripts 'publication.ps1'
    [IO.File]::Copy((Join-Path $root 'build.cmd'), $batch)
    [IO.File]::Copy((Join-Path $root 'scripts\publication.ps1'), $helper)
    $prior = @($env:ICM_VERSION, $env:_ICM_BUILD_OWNER, $env:PSModulePath)
    $held = Enter-ICMReleaseLock $work -Project
    try {
        $env:ICM_VERSION = 'invalid'
        $env:_ICM_BUILD_OWNER = $null
        $env:PSModulePath = "$env:SystemRoot\System32\WindowsPowerShell\v1.0\Modules"
        foreach ($mode in 'release','installed') {
            $report = & {
                $ErrorActionPreference = 'Continue'
                & $batch $mode 2>&1 | Out-String -Width 4096
            }
            if (!$LASTEXITCODE -or $report -notmatch 'Release lock unavailable' -or
                @(Get-ChildItem -LiteralPath $work -Directory -Force).Count) {
                throw "Competing $mode build was not blocked before output creation. $report"
            }
        }
    } finally {
        $held.Dispose()
        $env:ICM_VERSION, $env:_ICM_BUILD_OWNER, $env:PSModulePath = $prior
    }
    $next = Enter-ICMReleaseLock $work -Project
    $next.Dispose()
    [IO.File]::Delete($batch)
    [IO.File]::Delete($helper)
    [IO.Directory]::Delete($scripts, $false)
    [IO.Directory]::Delete($work, $false)
}

function Test-PreviousPackage([string]$Fault) {
    $legacy = Join-Path $run 'ICM-Portable-1.0.0-x64.zip'
    [IO.File]::WriteAllText($legacy, 'previous')
    $expected = Get-ICMReleaseHash $legacy
    $readHash = (Get-Command Get-ICMReleaseHash).ScriptBlock
    $assertItem = (Get-Command Assert-ICMReleaseItem).ScriptBlock
    function Get-ICMReleaseHash([string]$Path) {
        $value = & $readHash $Path
        if ($Fault -in 'Late','Double' -and $Path -eq $legacy) {
            [IO.File]::WriteAllText($legacy, 'external')
        }
        return $value
    }
    function Assert-ICMReleaseItem([string]$Path) {
        & $assertItem $Path
        if ($Fault -eq 'Double' -and (Split-Path -Leaf $Path) -like '.icm-retired-*') {
            [IO.File]::WriteAllText($legacy, 'another writer')
        }
    }
    if ($Fault -eq 'Early') { [IO.File]::WriteAllText($legacy, 'external') }
    $WarningPreference = 'SilentlyContinue'
    Remove-ICMUnchangedFile $legacy $expected
    $retired = @(Get-ChildItem -LiteralPath $run -File -Force -Filter '.icm-retired-*')
    if ($Fault -eq 'Double') {
        if ($retired.Count -ne 1 -or [IO.File]::ReadAllText($retired[0].FullName) -cne 'external' -or
            [IO.File]::ReadAllText($legacy) -cne 'another writer') { throw 'Lost an old-package conflict' }
        [IO.File]::Delete($retired[0].FullName)
    } elseif ($retired.Count) { throw 'Unexpected old-package recovery file' }
    elseif ($Fault -eq 'Clean') {
        if (Test-Path -LiteralPath $legacy) { throw 'Unchanged old package was not removed' }
    } elseif ([IO.File]::ReadAllText($legacy) -cne 'external') { throw 'Lost changed old package' }
    [IO.File]::Delete($legacy)
}

function Test-StageOwnership([string]$Fault) {
    $output = (New-Item -ItemType Directory -Path (Join-Path $run $Fault)).FullName
    $state = @{ Stage = ''; External = '' }
    $warnings = @()
    $reason = ''
    try {
        Publish-ICMRelease $output $number -WarningVariable warnings -WarningAction SilentlyContinue -Prepare {
            param($scratch, $items, $created)
            $state.Stage = $scratch
            if ($Fault -eq 'UnknownCandidate') {
                $state.External = Join-Path $scratch $items[0]
                [IO.File]::WriteAllText($state.External, 'external')
                throw 'Injected prepare failure'
            }
            foreach ($name in ($items + 'SHA256SUMS.txt')) {
                $file = Join-Path $scratch $name
                if ($Fault -eq 'MissingRegistration' -and $name -eq $items[0]) {
                    $state.External = $file
                    [IO.File]::WriteAllText($file, 'external')
                    continue
                }
                [IO.File]::WriteAllText($file, 'new')
                $created[$name] = Get-ICMReleaseHash $file
            }
        } -Verify {
            param($folder)
            if ($Fault -eq 'RejectedCandidate' -and $folder -eq $state.Stage) {
                $state.External = Join-Path $folder $files[0]
                [IO.File]::WriteAllText($state.External, 'external')
                throw 'Injected verification failure'
            }
            if ($Fault -eq 'UnknownBackup' -and $folder -eq $output) {
                $state.External = Join-Path $state.Stage ($files[0] + '.old')
                [IO.File]::WriteAllText($state.External, 'external')
            }
        }
    } catch { $reason = $_.Exception.Message }
    if (($Fault -eq 'UnknownBackup' -and $reason) -or
        ($Fault -eq 'MissingRegistration' -and $reason -ne 'Unregistered staged file: ICM.exe') -or
        ($Fault -notin 'UnknownBackup','MissingRegistration' -and $reason -notlike 'Injected * failure') -or
        !($warnings -join ' ').Contains($state.Stage) -or
        [IO.File]::ReadAllText($state.External) -cne 'external') {
        throw "Unexpected stage ownership or missing recovery warning for $Fault. $reason $warnings"
    }
    [IO.File]::Delete($state.External)
    [IO.Directory]::Delete($state.Stage, $false)
    if ($Fault -eq 'UnknownBackup') {
        foreach ($file in $files) { [IO.File]::Delete((Join-Path $output $file)) }
    }
    [IO.Directory]::Delete($output, $false)
}

function Test-Publication([int]$Mask, [string]$Fault, [int]$LockIndex = -1) {
    $output = Join-Path $run "case $Mask $Fault $LockIndex"
    [void](New-Item -ItemType Directory -Path $output)
    $before = @{}
    for ($i = 0; $i -lt $files.Count; $i++) {
        if ($Mask -band (1 -shl $i)) {
            $path = Join-Path $output $files[$i]
            [IO.File]::WriteAllText($path, "old $($files[$i])")
            $before[$files[$i]] = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash
        }
    }
    $other = Join-Path $output 'keep.txt'
    [IO.File]::WriteAllText($other, 'unrelated')
    $handles = [Collections.Generic.List[IO.FileStream]]::new()
    $checks = [Collections.Generic.List[string]]::new()
    $reason = $null
    if ($Fault -in 'Race','RaceCreate','RaceRemove','Lock') {
        # Inject a competing write after the destination was read but before
        # the real File.Replace. Its backup must reveal the actual occupant.
        $hashFunction = (Get-Command Get-ICMReleaseHash).ScriptBlock
        $raceTarget = Join-Path $output $files[$LockIndex]
        $race = @{ Fired = $false }
        function Get-ICMReleaseHash([string]$Path) {
            $value = & $hashFunction $Path
            if ($checks.Count -eq 1 -and $Path -eq $raceTarget -and !$race.Fired) {
                $race.Fired = $true
                if ($Fault -eq 'Lock') { $handles.Add([IO.File]::Open($Path, 'Open', 'Read', 'None')) }
                elseif ($Fault -eq 'RaceRemove') { [IO.File]::Delete($Path) }
                else { [IO.File]::WriteAllText($Path, 'external change') }
            }
            return $value
        }
    }
    $earlyConflict = $Fault -in 'Changed','Created','Deleted','Race','RaceCreate','RaceRemove'
    $lateConflict = $Fault -in 'External','PostCheck','Removed','Backup'
    if ($earlyConflict -or $lateConflict) { $WarningPreference = 'SilentlyContinue' }
    try {
        Publish-ICMRelease -Directory $output -Version $number -Prepare {
            param($scratch, $items, $created)
            if ($Fault -eq 'Changed') {
                [IO.File]::WriteAllText((Join-Path $output $files[$LockIndex]), 'external change')
            }
            foreach ($file in ($items + 'SHA256SUMS.txt')) {
                [IO.File]::WriteAllText((Join-Path $scratch $file), "new $file")
                $created[$file] = Get-ICMReleaseHash (Join-Path $scratch $file)
                if ($Fault -eq 'Prepare') { throw 'Injected build failure' }
            }
        } -Verify {
            param($folder)
            $checks.Add($folder)
            foreach ($file in $files) {
                if ([IO.File]::ReadAllText((Join-Path $folder $file)) -cne "new $file") {
                    throw "Did not receive a complete candidate: $file"
                }
            }
            if ($Fault -eq 'Before' -and $folder -ne $output) { throw 'Injected staging failure' }
            if ($Fault -eq 'After' -and $folder -eq $output) { throw 'Injected verification failure' }
            if ($folder -ne $output -and $LockIndex -ge 0) {
                $path = Join-Path $output $files[$LockIndex]
                if ($Fault -eq 'Created') { [IO.File]::WriteAllText($path, 'external change') }
                if ($Fault -eq 'Deleted') { [IO.File]::Delete($path) }
            }
            if ($lateConflict -and $folder -eq $output) {
                $path = Join-Path $folder $files[$LockIndex]
                if ($Fault -eq 'Removed') { [IO.File]::Delete($path) }
                elseif ($Fault -eq 'Backup') {
                    [IO.File]::WriteAllText((Join-Path $checks[0] ($files[$LockIndex] + '.old')), 'external change')
                } else { [IO.File]::WriteAllText($path, 'external change') }
                if ($Fault -eq 'External') { throw 'Injected external change' }
            }
        }
    } catch {
        $reason = $_.Exception.GetBaseException()
    } finally {
        foreach ($handle in $handles) { $handle.Dispose() }
    }
    $expectedChecks = switch ($Fault) {
        Prepare { 0 }
        Before { 1 }
        Lock { 1 }
        { $earlyConflict } { 1 }
        default { 2 }
    }
    if ($checks.Count -ne $expectedChecks -or
        ($checks.Count -gt 0 -and $checks[0] -eq $output) -or
        ($checks.Count -eq 2 -and $checks[1] -ne $output)) {
        throw "Unexpected verification order in $output. $reason"
    }
    if ($Fault -eq 'Success') {
        if ($reason) { throw $reason }
    } elseif ($earlyConflict -or $lateConflict) {
        $work = $checks[0]
        $target = Join-Path $output $files[$LockIndex]
        $saved = Join-Path $work ($files[$LockIndex] + '.old')
        if (!$reason -or !$reason.Message.Contains("Recovery files: $work")) {
            throw "Missing recovery path in $output. $reason"
        }
        if ($Fault -in 'Deleted','Removed','RaceRemove') {
            if (Test-Path -LiteralPath $target) { throw "Did not preserve external removal in $output" }
        } elseif ($Fault -eq 'Backup') {
            if ([IO.File]::ReadAllText($saved) -cne 'external change' -or
                [IO.File]::ReadAllText($target) -cne "new $($files[$LockIndex])") {
                throw "Did not preserve changed backup and published candidate in $output"
            }
        } elseif ([IO.File]::ReadAllText($target) -cne 'external change') {
            throw "Did not preserve external write in $output"
        }
        if ($lateConflict -and $Fault -ne 'Backup' -and
            (Get-FileHash -LiteralPath $saved -Algorithm SHA256).Hash -ne $before[$files[$LockIndex]]) {
            throw "Missing recovery backup in $output"
        }
        if ($earlyConflict) {
            foreach ($file in $files) {
                if ([IO.File]::ReadAllText((Join-Path $work $file)) -cne "new $file") {
                    throw "Missing recovery candidate in $output"
                }
            }
        }
        [IO.File]::Delete($saved)
        foreach ($file in $files) { [IO.File]::Delete((Join-Path $work $file)) }
        [IO.Directory]::Delete($work, $false)
    } elseif (!$reason -or ($Fault -eq 'Lock' -and $reason -isnot [IO.IOException]) -or
        ($Fault -ne 'Lock' -and $reason.Message -notlike 'Injected * failure')) {
        throw "Expected fault $Fault in $output. $reason"
    }
    foreach ($file in $files) {
        $path = Join-Path $output $file
        if (($earlyConflict -or $lateConflict) -and $file -eq $files[$LockIndex]) { continue }
        if ($Fault -eq 'Success') {
            if ([IO.File]::ReadAllText($path) -cne "new $file") { throw "Missing new file: $path" }
        } elseif ($before.ContainsKey($file)) {
            if ((Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash -ne $before[$file]) {
                throw "Changed original: $path"
            }
        } elseif (Test-Path -LiteralPath $path) { throw "Unexpected new file: $path" }
    }
    if ([IO.File]::ReadAllText($other) -cne 'unrelated') { throw 'Unrelated output changed' }
    # Delete only the named fixtures. Non-recursive removal also verifies
    # that no stage, backup or unrelated additional file was left behind.
    foreach ($file in ($files + 'keep.txt')) { [IO.File]::Delete((Join-Path $output $file)) }
    [IO.Directory]::Delete($output, $false)
}

Test-ReleaseLocks
& "$PSScriptRoot\release-plan.ps1"
Write-Host 'PASS  Exclusive output and project locks, standalone build entry points and release after disposal'
foreach ($fault in 'Clean','Early','Late','Double') { Test-PreviousPackage $fault }
Write-Host 'PASS  Old package cleanup preserves concurrent writers and both sides of a second conflict'
foreach ($fault in 'RejectedCandidate','UnknownBackup','UnknownCandidate','MissingRegistration') { Test-StageOwnership $fault }
Write-Host 'PASS  Stage cleanup preserves changed and unregistered candidates and unexpected backups'
foreach ($i in 0..3) { Test-Publication 15 Lock $i }
Write-Host 'PASS  Exclusive file locks at all four publication positions'
foreach ($mask in 0..15) {
    Test-Publication $mask After
    Test-Publication $mask Success
}
Write-Host 'PASS  Final verification rollback and success for all 16 previous-file combinations'
Test-Publication 15 Prepare
Test-Publication 15 Before
foreach ($i in 0..3) {
    foreach ($fault in 'Changed','Deleted','Race','RaceRemove','External','PostCheck','Removed','Backup') {
        Test-Publication 15 $fault $i
    }
    Test-Publication (15 -bxor (1 -shl $i)) Created $i
    Test-Publication (15 -bxor (1 -shl $i)) RaceCreate $i
}
Write-Host 'PASS  All four outputs preserve competing writes, removals and recovery files before, during and after replacement'
[IO.Directory]::Delete($run, $false)
Write-Host 'PASS  Build and staging failures, unrelated files and temporary work cleanup'
