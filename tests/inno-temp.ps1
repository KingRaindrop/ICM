# Read-only check after each uninstall. Keep the original signature for all
# callers. Only the uninstaller is responsible for removing its temporary copy.
function Clear-ICMTestTemp([string]$TempPath,[string]$UninstallerHash) {
    $parent = (Get-Item -LiteralPath $TempPath -Force)
    $buildRoot = [IO.Path]::GetFullPath((Join-Path (Split-Path $PSScriptRoot -Parent) 'build'))
    $cache = Join-Path ([Environment]::GetFolderPath('LocalApplicationData')) 'ICM-Build'
    if ($parent.FullName.StartsWith("$cache\qa-", [StringComparison]::OrdinalIgnoreCase)) { $buildRoot = $cache }
    $prefix = [regex]::Escape($buildRoot)
    if($parent.FullName -notmatch ("^" + $prefix + '\\(?:qa-[0-9a-f]{32}\\run|wizard-[0-9a-f]{32})\\Temp$')){throw "Unexpected test TEMP directory: $TempPath"}
    for($item=$parent; $item -and $item.FullName.Length -ge $buildRoot.Length; $item=$item.Parent){
        if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) {throw 'Linked test TEMP'}
    }
    $timer = [Diagnostics.Stopwatch]::StartNew()
    while ($true) {
        # Include hidden files and directories without traversing child links.
        $entries = [IO.Directory]::GetFileSystemEntries($parent.FullName)
        if ($entries.Length -eq 0) { return }
        $remaining = 15000 - $timer.ElapsedMilliseconds
        if ($remaining -le 0) {
            throw "Uninstaller left test TEMP entries after 15 seconds: $($entries -join ', ')"
        }
        Start-Sleep -Milliseconds ([Math]::Min([long]100, $remaining))
    }
}
