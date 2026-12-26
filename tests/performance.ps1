#requires -Version 5.1
# Measure a portable or development build without changing preferences or network state.
# Leave the live connections window open and untouched until the test exits.
[CmdletBinding()]
param(
    [string]$Exe,
    [ValidateRange(5,600)][int]$Seconds = 30,
    [Alias('Warmup')][ValidateRange(0,60)][int]$WarmupSeconds = 3,
    [string]$Output
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if (!$Exe) {
    . "$PSScriptRoot\..\scripts\locations.ps1"
    $Exe = Join-Path (Get-ICMDistribution (Split-Path -Parent $PSScriptRoot)) 'ICM.exe'
}
$file = Get-Item -LiteralPath $Exe -ErrorAction Stop
$Exe = $file.FullName
if ($file.Name -ine 'ICM.exe' -or $file.VersionInfo.ProductName -ne 'ICM' -or
    [Text.Encoding]::Unicode.GetString([IO.File]::ReadAllBytes($Exe)) -cnotmatch 'ICM\.Network\.Tray\.1\.(Portable|Development)\x00') {
    throw 'Choose a portable or development Windows x64 ICM.exe.'
}
$preferences = Join-Path $file.DirectoryName 'ICM.settings.ini'
if (Test-Path -LiteralPath $preferences) {
    throw 'ICM.settings.ini exists. Use a clean portable copy. No preferences were changed.'
}
if ($Output) {
    $Output = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Output)
    if ([IO.Path]::GetExtension($Output) -ine '.json' -or ![IO.Directory]::Exists([IO.Path]::GetDirectoryName($Output))) {
        throw 'Choose a .json output file in an existing directory.'
    }
}

$cores = [Environment]::ProcessorCount
$identity = (Get-FileHash -LiteralPath $Exe -Algorithm SHA256).Hash
$session = [Diagnostics.Process]::GetCurrentProcess().SessionId
$tray = $null
$window = $null

function Get-ICMInstances {
    Get-Process -Name ICM -ErrorAction SilentlyContinue | Where-Object { $_.SessionId -eq $session }
}

function Assert-ICMAlive([Diagnostics.Process]$Instance) {
    $Instance.Refresh()
    if ($Instance.HasExited) {
        throw "ICM PID $($Instance.Id) exited (code $($Instance.ExitCode)) or was minimized. Measurement interrupted."
    }
    if ($Instance.Path -ine $Exe) { throw "Unexpected image for ICM PID $($Instance.Id)." }
}

function Get-ICMSample([Diagnostics.Process[]]$Instances) {
    if (Test-Path -LiteralPath $preferences) { throw 'Preferences changed during measurement.' }
    $active = @(Get-ICMInstances)
    try {
        if ($active.Count -ne $Instances.Count) {
            # Preserve the exit code before reporting an unexpected process count.
            foreach ($expected in $Instances) { Assert-ICMAlive $expected }
            throw "Expected $($Instances.Count) ICM processes, found $($active.Count). The window may have been closed or minimized."
        }
    } finally {
        foreach ($item in $active) { $item.Dispose() }
    }
    $ws = $privateBytes = $handles = $cpu = 0L
    foreach ($item in $Instances) {
        Assert-ICMAlive $item
        if ($item.Id -ne $tray.Id -and $item.MainWindowHandle -eq [IntPtr]::Zero) {
            throw 'The live connections window disappeared or was minimized during measurement.'
        }
        $cpu += $item.TotalProcessorTime.Ticks
        $ws += $item.WorkingSet64
        $privateBytes += $item.PrivateMemorySize64
        $handles += $item.HandleCount
    }
    [pscustomobject]@{
        CpuTicks = $cpu
        WorkingSet_MiB = [math]::Round($ws / 1MB, 3)
        PrivateCommit_MiB = [math]::Round($privateBytes / 1MB, 3)
        Handles = $handles
    }
}

function Measure-ICMPhase([string]$Phase, [Diagnostics.Process[]]$Instances) {
    Write-Host "$Phase - warm-up $WarmupSeconds s, sampling $Seconds s. Please leave ICM untouched."
    Start-Sleep -Seconds $WarmupSeconds
    $baseline = Get-ICMSample $Instances
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $points = for ($i = 1; $i -le $Seconds; $i++) {
        # Anchor to the initial timestamp rather than accumulating sample overhead.
        $wait = 1000 * $i - $clock.ElapsedMilliseconds
        if ($wait -gt 0) { Start-Sleep -Milliseconds $wait }
        $sample = Get-ICMSample $Instances
        $elapsed = $clock.Elapsed.TotalSeconds
        $cpuMs = ($sample.CpuTicks - $baseline.CpuTicks) / 10000.0
        [pscustomobject]@{
            Elapsed_s = [math]::Round($elapsed, 4)
            CumulativeCpu_ms = $cpuMs
            WorkingSet_MiB = $sample.WorkingSet_MiB
            PrivateCommit_MiB = $sample.PrivateCommit_MiB
            Handles = $sample.Handles
        }
    }
    $clock.Stop()
    $oneCore = $cpuMs / (10.0 * $elapsed)
    $ws = $points | Measure-Object -Property WorkingSet_MiB -Average -Maximum
    $bytes = $points | Measure-Object -Property PrivateCommit_MiB -Average -Maximum
    $handles = $points | Measure-Object -Property Handles -Average -Maximum
    [pscustomobject]@{
        Phase = $Phase
        Pids = @($Instances | ForEach-Object { $_.Id })
        ProcessCount = $Instances.Count
        Seconds = [math]::Round($elapsed, 4)
        CpuTime_ms = $cpuMs
        PctOfOneCore = [math]::Round($oneCore, 4)
        PctOfMachine = [math]::Round($oneCore / $cores, 4)
        AvgWorkingSet_MiB = [math]::Round($ws.Average, 2)
        PeakWorkingSet_MiB = [math]::Round($ws.Maximum, 2)
        AvgPrivateCommit_MiB = [math]::Round($bytes.Average, 2)
        PeakPrivateCommit_MiB = [math]::Round($bytes.Maximum, 2)
        AvgHandles = [math]::Round($handles.Average, 1)
        PeakHandles = [int]$handles.Maximum
        Samples = $points
    }
}

if (Get-ICMInstances) { throw 'An ICM instance already exists in this session. Nothing was launched or closed.' }
$started = [DateTime]::UtcNow.ToString('o')
try {
    $tray = Start-Process -FilePath $Exe -ArgumentList '--tray' -WindowStyle Hidden -PassThru
    $background = Measure-ICMPhase 'Tray' @($tray)
    Assert-ICMAlive $tray

    # The existing host launches a visible UI child. The short-lived forwarding
    # process exits before sampling and is not charged to either steady state.
    $forward = Start-Process -FilePath $Exe -WindowStyle Hidden -PassThru
    try {
        if (!$forward.WaitForExit(5000) -or $forward.ExitCode -ne 0) { throw 'ICM activation failed.' }
    } finally { $forward.Dispose() }
    $startup = [Diagnostics.Stopwatch]::StartNew()
    while (!$window -and $startup.Elapsed.TotalSeconds -lt 10) {
        Assert-ICMAlive $tray
        $others = @(Get-ICMInstances | Where-Object { $_.Id -ne $tray.Id })
        if ($others.Count -gt 1) { throw 'Unexpected additional ICM process during startup.' }
        if ($others.Count) {
            $candidate = $others[0]
            Assert-ICMAlive $candidate
            if ($candidate.MainWindowHandle -ne [IntPtr]::Zero) {
                $window = $candidate
                break
            }
            $candidate.Dispose()
        }
        Start-Sleep -Milliseconds 100
    }
    if (!$window) { throw 'No visible ICM window after 10 seconds. It may have been closed or minimized.' }
    $foreground = Measure-ICMPhase 'LiveConnections' @($tray, $window)
} finally {
    # --exit targets this build channel. Never issue it after losing our
    # original process handle, and never terminate arbitrary PIDs.
    try {
        if ($tray -and !$tray.HasExited -and $tray.Path -ieq $Exe) {
            $quit = Start-Process -FilePath $Exe -ArgumentList '--exit' -WindowStyle Hidden -PassThru
            try {
                if (!$quit.WaitForExit(5000) -or !$tray.WaitForExit(5000)) { throw 'The tray did not exit in time.' }
                if ($window -and !$window.WaitForExit(5000)) { throw 'The UI did not exit in time.' }
            } finally { $quit.Dispose() }
        }
    } finally {
        if ($window) { $window.Dispose() }
        if ($tray) { $tray.Dispose() }
    }
}

$report = [pscustomobject]@{
    StartedUtc = $started
    ProductVersion = $file.VersionInfo.ProductVersion
    SHA256 = $identity
    LogicalProcessors = $cores
    RefreshSeconds = 2
    WarmupSeconds = $WarmupSeconds
    SampleIntervalSeconds = 1
    Phases = @($background, $foreground)
}
if ($Output) {
    [IO.File]::WriteAllText($Output, ($report | ConvertTo-Json -Depth 5), [Text.UTF8Encoding]::new($false))
}
$report.Phases | Select-Object -Property * -ExcludeProperty Samples | Format-List
