#requires -Version 5.1
# Read-only. A RUN row or an interrupted run must never be reported as a pass.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Path)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
$file=Get-Item -LiteralPath $Path
if($file.Name -cne 'metrics.csv' -or $file.Length -gt 10MB){throw 'Expected a small ICM metrics.csv'}
$rows=@(Import-Csv -LiteralPath $file.FullName)
if(!$rows.Count -or $rows[0].status -ne 'START'){throw 'Missing START'}
$last=$rows[-1]
$target=[int64]$rows[0].target_s
if($target -lt 1 -or $target -gt 86400){throw 'Invalid target'}
$previous=$rows[0]
foreach($row in $rows){
    if($row.status -notin @('START','RUN','FINISH','PASS','FAIL') -or [int64]$row.target_s -ne $target -or
        [int64]$row.awake_ms -lt [int64]$previous.awake_ms -or [int]$row.rounds -lt [int]$previous.rounds -or
        [int64]$row.cpu_ms -lt [int64]$previous.cpu_ms){throw 'Corrupt or incomplete sample'}
    if($row.status -eq 'FAIL' -or $row.error -ne 'none'){throw "Test failure at $($row.awake_ms) ms ($($row.error))"}
    $previous=$row
}
$points=@($rows | Where-Object { $_.status -in @('RUN','FINISH') })
if(!$points.Count){throw 'No activity samples yet'}
$lastActive=$points[-1]
if($last.status -eq 'PASS'){
    if($rows.Count -lt 4 -or $rows[-2].status -ne 'FINISH' -or [int64]$last.awake_ms -lt $target*1000 -or
       [int]$last.rounds -eq 0 -or [int]$last.comparisons -ne 2*[int]$last.rounds -or
       ($target -ge 60 -and ($last.themes -ne 32 -or $last.dpis -ne 5 -or !$last.empty_snapshots -or [int]$last.empty_snapshots -lt 1))){
      throw 'Completion or coverage check failed'
    }
    $state='PASS (log)'
} else {
    $state='INCOMPLETE'
    if($file.Directory.Name -match '-([0-9]+)$'){
        $worker=Get-Process -Id ([int]$Matches[1]) -ErrorAction SilentlyContinue
        if($worker -and $worker.Path -and (Split-Path $worker.Path -Parent) -eq $file.Directory.Parent.Parent.FullName -and
          $worker.Name -in @('preview','ICM-RenderTest')){
            $state='RUNNING'
        }
    }
}
function Measure-ICMRange([string]$Name, [double]$Unit=1){
    $stats=$points | ForEach-Object { [int64]$_.$Name / $Unit } | Measure-Object -Minimum -Maximum
    '{0:0.##} .. {1:0.##}' -f $stats.Minimum,$stats.Maximum
}
[pscustomobject]@{
    State=$state
    TargetSeconds=$target
    ActiveSeconds=[math]::Round([int64]$last.awake_ms/1000,1)
    Rounds=[int]$last.rounds
    FrameComparisons=[int]$last.comparisons
    ThemeModes=[int]$last.themes
    DpiLevels=[int]$last.dpis
    GraphicsRebuilds=[int]$last.targets
    PageTurns=[int]$last.page_turns
    EmptySnapshots=[int]$last.empty_snapshots
    SampledPrivateMiB=Measure-ICMRange 'private_bytes' 1MB
    Handles=Measure-ICMRange 'handles'
    GDI=Measure-ICMRange 'gdi'
    USER=Measure-ICMRange 'user'
    LastSample=$file.LastWriteTime
}
if ($state -eq 'INCOMPLETE'){throw 'Missing PASS and no matching live test process'}
