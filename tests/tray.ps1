param([ValidateRange(5,120)][int] $Seconds = 15)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. (Join-Path $root 'scripts\locations.ps1')
$exe = (Resolve-Path -LiteralPath (Join-Path (Get-ICMDistribution $root) 'ICM.exe')).Path
if (Get-Process -Name ICM -ErrorAction SilentlyContinue) {
    throw 'Exit all ICM instances before measuring. No applications were closed.'
}
$hostProcess = Start-Process -FilePath $exe -ArgumentList '--tray' -PassThru -WindowStyle Hidden
try {
    Start-Sleep -Seconds 3
    $hostProcess.Refresh()
    if ($hostProcess.HasExited) { throw "Tray startup failed, exit code $($hostProcess.ExitCode)." }
    $startTime = $hostProcess.TotalProcessorTime
    $clock = [System.Diagnostics.Stopwatch]::StartNew()
    Start-Sleep -Seconds $Seconds
    $hostProcess.Refresh()
    $elapsed = $clock.Elapsed.TotalSeconds
    $cpu = ($hostProcess.TotalProcessorTime - $startTime).TotalMilliseconds
    [pscustomobject]@{
        Seconds = [math]::Round($elapsed, 2)
        CpuTime_ms = $cpu
        PctOfOneCore = [math]::Round($cpu / ($elapsed * 10), 4)
        PrivateCommit_MiB = [math]::Round($hostProcess.PrivateMemorySize64 / 1MB, 2)
        WorkingSet_MiB = [math]::Round($hostProcess.WorkingSet64 / 1MB, 2)
        ThreadCount = $hostProcess.Threads.Count
        ICMProcesses = @(Get-Process -Name ICM).Count
        RendererModules = @($hostProcess.Modules | Where-Object { $_.ModuleName -in 'd2d1.dll','dwrite.dll','msedgewebview2.exe','libcef.dll' }).Count
    } | Format-List
} finally {
    if (!$hostProcess.HasExited) {
        Start-Process -FilePath $exe -ArgumentList '--exit' -Wait -WindowStyle Hidden
        if (!$hostProcess.WaitForExit(4000)) {throw 'ICM did not exit in time.'}
    }
    $hostProcess.Dispose()
}
