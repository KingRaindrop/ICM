#requires -Version 5.1
# Both release.ps1 and the offline failure tests use this publication path.
function Test-ICMReleaseVersion([string]$Value) {
    if ($Value -cnotmatch '\A(?:0|[1-9][0-9]{0,4})(?:\.(?:0|[1-9][0-9]{0,4})){2}\z') { return $false }
    $parts = [version]$Value
    return $parts.Major -le 65535 -and $parts.Minor -le 65535 -and $parts.Build -le 65535
}

function Assert-ICMReleaseItem([string]$Path, [switch]$Directory) {
    $item = Get-Item -LiteralPath $Path -Force -ErrorAction Stop
    if ($item.PSIsContainer -ne $Directory.IsPresent -or
        ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Unexpected item type or reparse point in release: $Path"
    }
}

function Enter-ICMReleaseLock([string]$Directory, [switch]$Project) {
    Assert-ICMReleaseItem $Directory -Directory
    $path = Join-Path $Directory '.icm-release.lock'
    try {
        # CreateNew never opens, truncates or removes a pre-existing file.
        # The OS also closes and removes our own lock on process exit.
        $share = if ($Project) { [IO.FileShare]::Read } else { [IO.FileShare]::None }
        $handle = [IO.FileStream]::new($path, [IO.FileMode]::CreateNew, [IO.FileAccess]::ReadWrite,
            $share, 4096, [IO.FileOptions]::DeleteOnClose)
    } catch [IO.IOException] {
        throw "Release lock unavailable (another build or existing file): $path. $_"
    }
    try {
        if ($Project) {
            $handle.Write([BitConverter]::GetBytes([int]$PID), 0, 4)
            $handle.Flush()
        }
        return $handle
    } catch { $handle.Dispose(); throw }
}

# A release keeps the project lock across all builds, tests and publication.
# A direct build.cmd release/installed invocation owns it for one build.
function Invoke-ICMProjectBuild([ValidateSet('release','installed')]$Mode, [IO.FileStream]$ProjectLock) {
    $project = Split-Path -Parent $PSScriptRoot
    $build = Join-Path $project 'build'
    $previousOwner = $env:_ICM_BUILD_OWNER
    $standalone = !$ProjectLock
    if ($standalone) {
        [void][IO.Directory]::CreateDirectory($build)
        $ProjectLock = Enter-ICMReleaseLock $build -Project
    }
    try {
        $env:_ICM_BUILD_OWNER = [string]$PID
        & "$project\build.cmd" $Mode
        if ($LASTEXITCODE -ne 0) { throw "build.cmd failed with exit code $LASTEXITCODE" }
    } finally {
        $env:_ICM_BUILD_OWNER = $previousOwner
        if ($standalone) { $ProjectLock.Dispose() }
    }
}

function Assert-ICMProjectLock {
    $path = Join-Path (Split-Path -Parent $PSScriptRoot) 'build\.icm-release.lock'
    Assert-ICMReleaseItem $path
    $handle = [IO.FileStream]::new($path, [IO.FileMode]::Open, [IO.FileAccess]::Read,
        ([IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete))
    try {
        $data = [byte[]]::new(4)
        if ($handle.Read($data, 0, 4) -ne 4 -or $env:_ICM_BUILD_OWNER -cne [string][BitConverter]::ToInt32($data, 0)) {
            throw "Build owner mismatch for $path"
        }
    } finally { $handle.Dispose() }
}

function Get-ICMReleaseHash([string]$Path) {
    if (Test-Path -LiteralPath $Path) {
        Assert-ICMReleaseItem $Path
        return (Get-FileHash -LiteralPath $Path -Algorithm SHA256 -ErrorAction Stop).Hash
    }
}

function Remove-ICMUnchangedFile([string]$Path, [string]$ExpectedHash) {
    if (!$ExpectedHash -or (Get-ICMReleaseHash $Path) -ne $ExpectedHash) {
        Write-Warning "Keeping changed file $Path"
        return
    }
    # Never delete by the public name after a check. Move the occupant to a
    # private name on the same volume, then verify the actual bytes moved.
    $retired = Join-Path (Split-Path -Parent $Path) ('.icm-retired-' + [guid]::NewGuid().ToString('N'))
    [IO.File]::Move($Path, $retired)
    try {
        Assert-ICMReleaseItem $retired
        $stream = [IO.File]::Open($retired, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::Delete)
        try {
            if ((Get-FileHash -InputStream $stream -Algorithm SHA256 -ErrorAction Stop).Hash -ne $ExpectedHash) {
                throw "File changed during cleanup: $Path"
            }
            [IO.File]::Delete($retired)
        } finally { $stream.Dispose() }
    } catch {
        $reason = $_
        # Move never overwrites a new arrival. Keep both on a second conflict.
        try { [IO.File]::Move($retired, $Path) }
        catch { Write-Warning "Keeping $Path and recovery file $retired. $reason. $_"; return }
        Write-Warning "Restored file $Path. $reason"
    }
}

function Restore-ICMReleaseBackup($Entry, [string]$Stage, [switch]$Replace) {
    # Claim the actual occupant of .old under a single-use name. A writer
    # may have replaced it after the initial rollback check.
    $source = [IO.Path]::Combine($Stage, [guid]::NewGuid().ToString('N'))
    [IO.File]::Move($Entry.Backup, $source)
    try {
        if ((Get-ICMReleaseHash $source) -ne $Entry.Original -or (Test-Path -LiteralPath $Entry.Backup)) {
            throw "Backup changed during rollback: $($Entry.Backup)"
        }
        if ($Replace) {
            # Incoming may also have reappeared after its check.
            $capture = [IO.Path]::Combine($Stage, [guid]::NewGuid().ToString('N'))
            [IO.File]::Replace($source, $Entry.Target, $capture)
            [IO.File]::Move($capture, $Entry.Incoming)
        } else {
            [IO.File]::Move($source, $Entry.Target)
        }
        if ((Get-ICMReleaseHash $Entry.Target) -ne $Entry.Original) {
            throw "Restored output changed during rollback: $($Entry.Target)"
        }
    } catch {
        # Do not overwrite a second arrival. The caller retains this stage.
        if (Test-Path -LiteralPath $source) {
            try { [IO.File]::Move($source, $Entry.Backup) }
            catch { Write-Warning "Keeping recovery file $source. $_" }
        }
        throw
    }
}

function Publish-ICMRelease {
    param(
        [Parameter(Mandatory)][string]$Directory,
        [Parameter(Mandatory)][ValidateScript({ Test-ICMReleaseVersion $_ })][string]$Version,
        [Parameter(Mandatory)][scriptblock]$Prepare,
        [Parameter(Mandatory)][scriptblock]$Verify,
        [scriptblock]$AfterCommit
    )
    $ErrorActionPreference = 'Stop'
    $outputLock = Enter-ICMReleaseLock $Directory
    try {
        Invoke-ICMReleaseTransaction $Directory $Version $Prepare $Verify
        if ($AfterCommit) { & $AfterCommit }
    } finally { $outputLock.Dispose() }
}

function Invoke-ICMReleaseTransaction($Directory, $Version, $Prepare, $Verify) {
    $products = @('ICM.exe', "ICM-Setup-$Version-x64.exe", "ICM-Portable-$Version-x64.zip")
    $names = $products + 'SHA256SUMS.txt'
    # Snapshot before any tests, compilation, signing or packaging. The lock
    # serializes ICM writers, but other tools need not honor that lock.
    $originals = @{}
    foreach ($name in $names) {
        $originals[$name] = Get-ICMReleaseHash (Join-Path $Directory $name)
    }
    # Keep incoming files and backups on the destination volume, even when
    # the compiler cache and the distribution directory are on different drives.
    $stage = Join-Path $Directory ('.icm-stage-' + [guid]::NewGuid().ToString('N'))
    $journal = [Collections.Generic.Stack[object]]::new()
    $candidates = @{}
    $committed = $false
    $preserve = $false
    [void](New-Item -ItemType Directory -Path $stage)
    try {
        Assert-ICMReleaseItem $stage -Directory
        # Prepare records files as they are created, so partial failures
        # never authorize deletion of a stranger's file by name alone.
        & $Prepare $stage $products $candidates $originals['SHA256SUMS.txt']
        foreach ($name in $names) {
            if (!$candidates.ContainsKey($name)) { throw "Unregistered staged file: $name" }
            if (!$candidates[$name]) { throw "Missing staged file: $name" }
        }
        & $Verify $stage

        # Replace each existing file in one operation, retaining its original
        # until verification of the entire published set has also succeeded.
        # The checksum manifest is always the last name to change.
        foreach ($name in $names) {
            $incoming = Join-Path $stage $name
            $backup = "$incoming.old"
            $target = Join-Path $Directory $name
            Assert-ICMReleaseItem $Directory -Directory
            Assert-ICMReleaseItem $stage -Directory
            if ((Get-ICMReleaseHash $incoming) -ne $candidates[$name]) {
                $preserve = $true
                throw "Staged file changed externally: $incoming"
            }
            if (Test-Path -LiteralPath $backup) { throw "Unexpected backup file: $backup" }
            if ((Get-ICMReleaseHash $target) -ne $originals[$name]) {
                $preserve = $true
                throw "Output changed externally before replacement: $target"
            }
            $exists = $null -ne $originals[$name]
            # Record the operation before Replace. A failing Windows replace
            # can already have moved the old destination to its backup name.
            $change = [pscustomobject]@{
                Incoming = $incoming
                Target = $target
                Backup = $backup
                Existing = $exists
                Completed = $false
                Hash = $candidates[$name]
                Original = $originals[$name]
            }
            $journal.Push($change)
            if ($exists) {
                # Replace silently overwrites its backup. Capture under an
                # unpublished, single-use name, then claim .old by a Move
                # that cannot overwrite a competing file, even after checks.
                $change.Backup = [IO.Path]::Combine($stage, [guid]::NewGuid().ToString('N'))
                [IO.File]::Replace($incoming, $target, $change.Backup)
            }
            else { [IO.File]::Move($incoming, $target) }
            $change.Completed = $true
            if ($exists) {
                # Replace captures the actual previous bytes, including any
                # write between our last check and the Windows rename.
                $change.Original = Get-ICMReleaseHash $change.Backup
                if ($change.Original -ne $originals[$name]) {
                    $preserve = $true
                    throw "Output changed externally during replacement: $target"
                }
                try { [IO.File]::Move($change.Backup, $backup) }
                catch { $preserve = $true; throw }
                $change.Backup = $backup
            }
        }
        & $Verify $Directory
        # Pin every output and original together through the commit decision.
        # The project lock alone cannot exclude unrelated writers. Release
        # these readers before either rollback or removal of the backups.
        $readers = [Collections.Generic.List[IO.FileStream]]::new()
        try {
            foreach ($entry in $journal) {
                Assert-ICMReleaseItem $entry.Target
                $readers.Add([IO.File]::OpenRead($entry.Target))
                if ($entry.Existing) {
                    Assert-ICMReleaseItem $entry.Backup
                    $readers.Add([IO.File]::OpenRead($entry.Backup))
                }
            }
            foreach ($entry in $journal) {
                if ((Get-ICMReleaseHash $entry.Target) -ne $entry.Hash -or
                    ($entry.Existing -and (Get-ICMReleaseHash $entry.Backup) -ne $entry.Original)) {
                    $preserve = $true
                    throw "Output or backup changed externally during verification: $($entry.Target)"
                }
            }
            $committed = $true
        } finally {
            foreach ($reader in $readers) { $reader.Dispose() }
        }
    } catch {
        $failure = $_
        foreach ($entry in $journal) {
            try {
                Assert-ICMReleaseItem $Directory -Directory
                Assert-ICMReleaseItem $stage -Directory
                if (!$entry.Completed -and !(Test-Path -LiteralPath $entry.Backup)) {
                    # A competing create can make Move fail, or a removal can
                    # make Replace fail before it has created the backup.
                    if ((Test-Path -LiteralPath $entry.Target) -ne $entry.Existing) {
                        throw "Output appeared or disappeared during replacement: $($entry.Target)"
                    }
                    continue
                }
                if ($entry.Existing) {
                    if (!$entry.Original -or (Get-ICMReleaseHash $entry.Backup) -ne $entry.Original) {
                        throw "Missing or changed backup. Preserving $($entry.Backup)"
                    }
                } elseif (!$entry.Completed) { throw "Unexpected backup: $($entry.Backup)" }

                if (Test-Path -LiteralPath $entry.Target) {
                    Assert-ICMReleaseItem $entry.Target
                    if ((Test-Path -LiteralPath $entry.Incoming) -or
                        (Get-FileHash -LiteralPath $entry.Target -Algorithm SHA256).Hash -ne $entry.Hash) {
                        throw "Output changed externally. Preserving $($entry.Target)"
                    }
                    if ($entry.Existing) {
                        Restore-ICMReleaseBackup $entry $stage -Replace
                    } else {
                        [IO.File]::Move($entry.Target, $entry.Incoming)
                    }
                    if ((Get-ICMReleaseHash $entry.Incoming) -ne $entry.Hash) {
                        throw "Output changed during rollback. Preserving $($entry.Incoming)"
                    }
                } elseif ($entry.Completed) {
                    throw "Output removed externally. Preserving recovery files for $($entry.Target)"
                } elseif ($entry.Existing) {
                    Restore-ICMReleaseBackup $entry $stage
                }
            } catch {
                $preserve = $true
                Write-Warning "Could not restore $($entry.Target). $_"
            }
        }
        if ($preserve) { throw "Publication conflict or incomplete rollback. Recovery files: $stage. $failure" }
        throw
    } finally {
        if (!$preserve) {
            try {
                Assert-ICMReleaseItem $Directory -Directory
                Assert-ICMReleaseItem $stage -Directory
                # Only a successful replacement created a backup. An output
                # first published by Move never gives us ownership of .old.
                if ($committed) {
                    foreach ($entry in $journal) {
                        if ($entry.Existing) { Remove-ICMUnchangedFile $entry.Backup $entry.Original }
                    }
                } else {
                    foreach ($name in $names) {
                        $path = Join-Path $stage $name
                        if ($candidates[$name] -and (Test-Path -LiteralPath $path)) {
                            Remove-ICMUnchangedFile $path $candidates[$name]
                        }
                    }
                }
                # An unregistered or edited file intentionally leaves this
                # directory non-empty. Report its exact recovery location.
                [IO.Directory]::Delete($stage, $false)
            } catch {
                Write-Warning "Preserving unfinished release work. Recovery files: $stage. $_"
            }
        }
    }
}
