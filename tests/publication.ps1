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

function Test-PreviousManifest([string]$Fault) {
    # Use the real cleanup functions without evaluating release.ps1's entry
    # point. All fixtures and the transaction live in this test's own dist.
    $source = Join-Path $root 'scripts\release.ps1'
    $tree = [Management.Automation.Language.Parser]::ParseFile($source, [ref]$null, [ref]$null)
    foreach ($node in $tree.EndBlock.Statements) {
        if ($node -is [Management.Automation.Language.FunctionDefinitionAst] -and
            $node.Name -in 'Get-OldReleasePackages','Remove-OldReleasePackages') {
            . ([scriptblock]::Create($node.Extent.Text))
        }
    }
    $dist = (New-Item -ItemType Directory -Path (Join-Path $run "manifest-$Fault")).FullName
    $oldPackages = @{}
    $legacy = @('ICM.exe','ICM-Setup-1.0.10-x64.exe','ICM-Portable-1.0.10-x64.zip')
    # Both names and the manifest hashes agree, but these versions cannot
    # have come from a valid release. Keep both files.
    if ($Fault -eq 'LeadingZero') { $legacy = $legacy -replace '1\.0\.10','01.0.10' }
    if ($Fault -eq 'OutOfRange') { $legacy = $legacy -replace '1\.0\.10','0.65536.10' }
    $other = Join-Path $dist 'ICM-Portable-1.0.9-x64.zip'
    [IO.File]::WriteAllText($other, 'unregistered')
    $lines = foreach ($item in $legacy) {
        $path = Join-Path $dist $item
        [IO.File]::WriteAllText($path, "old $item")
        '{0}  {1}' -f (Get-ICMReleaseHash $path).ToLowerInvariant(), $item
    }
    $setup = Join-Path $dist $legacy[1]
    $zip = Join-Path $dist $legacy[2]
    $manifest = Join-Path $dist 'SHA256SUMS.txt'
    if ($Fault -eq 'Duplicate') { $lines[0] = $lines[1] }
    if ($Fault -eq 'Mixed') { $lines[2] = $lines[2].Replace('1.0.10','1.0.8') }
    if ($Fault -eq 'Incomplete') { $lines = $lines[0..1] }
    if ($Fault -ne 'Absent') { [IO.File]::WriteAllLines($manifest, [string[]]$lines) }
    if ($Fault -eq 'Mismatch') { [IO.File]::WriteAllText($zip, 'unowned zip') }
    $WarningPreference = 'SilentlyContinue'
    Publish-ICMRelease $dist $number -Prepare {
        param($scratch, $items, $created, $previous)
        if ($Fault -eq 'Swapped') {
            [IO.File]::WriteAllLines($manifest, [string[]]$lines[2..0])
        }
        Get-OldReleasePackages $previous
        if ($Fault -eq 'Swapped') { [IO.File]::WriteAllLines($manifest, [string[]]$lines) }
        if ($Fault -eq 'Later') { [IO.File]::WriteAllText($zip, 'later change') }
        foreach ($product in ($items + 'SHA256SUMS.txt')) {
            $candidate = Join-Path $scratch $product
            [IO.File]::WriteAllText($candidate, "new $product")
            $created[$product] = Get-ICMReleaseHash $candidate
        }
    } -Verify {} -AfterCommit { Remove-OldReleasePackages }
    $valid = $Fault -in 'Clean','Mismatch','Later'
    if ([IO.File]::Exists($setup) -eq $valid -or [IO.File]::Exists($zip) -eq ($Fault -eq 'Clean') -or
        [IO.File]::ReadAllText($other) -cne 'unregistered' -or
        ($Fault -eq 'Mismatch' -and [IO.File]::ReadAllText($zip) -cne 'unowned zip') -or
        ($Fault -eq 'Later' -and [IO.File]::ReadAllText($zip) -cne 'later change')) {
        throw "Wrong cleanup for $Fault"
    }
    foreach ($file in $files) { [IO.File]::Delete((Join-Path $dist $file)) }
    foreach ($path in $setup,$zip,$other) { [IO.File]::Delete($path) }
    [IO.Directory]::Delete($dist, $false)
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
    if ($Fault -in 'Race','RaceCreate','RaceRemove','RaceBackup','RollbackBackup','Lock','FinalWrite') {
        # Inject a competing write after the destination was read but before
        # the real File.Replace. Its backup must reveal the actual occupant.
        $hashFunction = (Get-Command Get-ICMReleaseHash).ScriptBlock
        $raceTarget = Join-Path $output $files[$LockIndex]
        $race = @{ Fired = $false }
        function Get-ICMReleaseHash([string]$Path) {
            $value = & $hashFunction $Path
            if ($Fault -eq 'FinalWrite') {
                if ($checks.Count -eq 2 -and !$race.Fired -and $Path -eq $raceTarget) {
                    # The hash was just read. A non-cooperating writer may
                    # still try to edit this file while other hashes are read.
                    $race.Fired = $true
                    foreach ($file in $files) {
                        foreach ($p in (Join-Path $output $file), (Join-Path $checks[0] ($file + '.old'))) {
                            if (!(Test-Path -LiteralPath $p)) { continue }
                            try { [IO.File]::WriteAllText($p, 'external change') }
                            catch [IO.IOException] { continue }
                            throw "File remained writable during final verification: $p"
                        }
                    }
                }
            } elseif ($Fault -eq 'RollbackBackup') {
                if ($checks.Count -eq 2 -and !$race.Fired -and
                    $Path -eq (Join-Path $checks[0] ($files[$LockIndex] + '.old'))) {
                    $race.Fired = $true
                    [IO.File]::WriteAllText($Path, 'external change')
                }
            } elseif ($checks.Count -eq 1 -and $Path -eq $raceTarget -and !$race.Fired) {
                $race.Fired = $true
                if ($Fault -eq 'Lock') { $handles.Add([IO.File]::Open($Path, 'Open', 'Read', 'None')) }
                elseif ($Fault -eq 'RaceRemove') { [IO.File]::Delete($Path) }
                elseif ($Fault -eq 'RaceBackup') {
                    [IO.File]::WriteAllText((Join-Path $checks[0] ($files[$LockIndex] + '.old')), 'unexpected backup')
                }
                else { [IO.File]::WriteAllText($Path, 'external change') }
            }
            return $value
        }
    }
    $earlyConflict = $Fault -in 'Changed','Created','Deleted','Race','RaceCreate','RaceRemove','RaceBackup'
    $lateConflict = $Fault -in 'External','PostCheck','Removed','Backup','RollbackBackup'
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
                if ($Fault -eq 'RollbackBackup') { throw 'Injected verification failure' }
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
    if ($Fault -in 'Success','FinalWrite') {
        if ($reason) { throw $reason }
        if ($Fault -eq 'FinalWrite' -and !$race.Fired) { throw 'Missed final write injection' }
    } elseif ($earlyConflict -or $lateConflict) {
        $work = $checks[0]
        $target = Join-Path $output $files[$LockIndex]
        $saved = Join-Path $work ($files[$LockIndex] + '.old')
        if (!$reason -or !$reason.Message.Contains("Recovery files: $work")) {
            throw "Missing recovery path in $output. $reason"
        }
        if ($Fault -in 'Deleted','Removed','RaceRemove') {
            if (Test-Path -LiteralPath $target) { throw "Did not preserve external removal in $output" }
        } elseif ($Fault -eq 'RaceBackup') {
            if ([IO.File]::ReadAllText($saved) -cne 'unexpected backup' -or
                (Get-ICMReleaseHash $target) -ne $before[$files[$LockIndex]]) {
                throw "Did not preserve late competing backup and restore original in $output"
            }
        } elseif ($Fault -in 'Backup','RollbackBackup') {
            if ([IO.File]::ReadAllText($saved) -cne 'external change' -or
                [IO.File]::ReadAllText($target) -cne "new $($files[$LockIndex])") {
                throw "Did not preserve changed backup and published candidate in $output"
            }
        } elseif ([IO.File]::ReadAllText($target) -cne 'external change') {
            throw "Did not preserve external write in $output"
        }
        if ($lateConflict -and $Fault -notin 'Backup','RollbackBackup' -and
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
        if ($Fault -in 'Success','FinalWrite') {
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
foreach ($fault in 'Clean','Absent','Incomplete','Duplicate','Mixed','Mismatch','Later','Swapped','LeadingZero','OutOfRange') {
    Test-PreviousManifest $fault
}
Write-Host 'PASS  Only older packages matching the original, complete manifest are removed'
foreach ($fault in 'RejectedCandidate','UnknownBackup','UnknownCandidate','MissingRegistration') { Test-StageOwnership $fault }
Write-Host 'PASS  Stage cleanup preserves changed and unregistered candidates and unexpected backups'
foreach ($i in 0..3) { Test-Publication 15 Lock $i }
Write-Host 'PASS  Exclusive file locks at all four publication positions'
foreach ($mask in 0..15) {
    Test-Publication $mask After
    Test-Publication $mask Success
}
Write-Host 'PASS  Final verification rollback and success for all 16 previous-file combinations'
foreach ($i in 0..3) {
    Test-Publication 15 FinalWrite $i
    Test-Publication 0 FinalWrite $i
}
Write-Host 'PASS  All outputs and backups remain read-only through the commit decision'
Test-Publication 15 Prepare
Test-Publication 15 Before
foreach ($i in 0..3) {
    foreach ($fault in 'Changed','Deleted','Race','RaceRemove','RaceBackup','External','PostCheck','Removed','Backup','RollbackBackup') {
        Test-Publication 15 $fault $i
    }
    Test-Publication (15 -bxor (1 -shl $i)) Created $i
    Test-Publication (15 -bxor (1 -shl $i)) RaceCreate $i
}
Write-Host 'PASS  All four outputs preserve competing writes, removals and recovery files before, during and after replacement'
[IO.Directory]::Delete($run, $false)
Write-Host 'PASS  Build and staging failures, unrelated files and temporary work cleanup'
