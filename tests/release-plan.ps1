#requires -Version 5.1
# Offline tests for the release entry points. Import only their pure checks
# and scheduler, keeping all project setup, signing and publishing inactive.
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
foreach ($script in 'release','verify') {
    $source = Join-Path $projectRoot "scripts\$script.ps1"
    $tree = [Management.Automation.Language.Parser]::ParseFile($source, [ref]$null, [ref]$null)
    foreach ($node in $tree.EndBlock.Statements) {
        if ($node -is [Management.Automation.Language.FunctionDefinitionAst] -and
            $node.Name -in 'Build-ICMReleaseProducts','Invoke-UpgradeTest','Test-ICMArtifactRole') {
            . ([scriptblock]::Create($node.Extent.Text))
        }
    }
}
$root = (New-Item -ItemType Directory -Path (Join-Path $projectRoot ('build\plan-' + [guid]::NewGuid().ToString('N')))).FullName
$sample = Join-Path $root 'marker.bin'
$encoding = [Text.Encoding]::Unicode
$prefix = 'x' * 32764
$portable = "ICM.Network.Tray.1.Portable`0ICM.Network.Window.1.Portable`0"
foreach ($channel in 'Portable','Installed','Development','Preview','Portable.TestTag') {
    [IO.File]::WriteAllText($sample, $prefix + $portable.Replace('Portable', $channel), $encoding)
    if ((Test-ICMArtifactRole $sample) -ne ($channel -eq 'Portable') -or (Test-ICMArtifactRole $sample -Installer)) {
        throw "Wrong role for channel $channel"
    }
}
foreach ($marker in "ICM.Network.Tray.1.Preview`0","ICM.Network.Window.1.Preview`0","--preview`0","--soak`0") {
    [IO.File]::WriteAllText($sample, $prefix + $marker + $portable, $encoding)
    if (Test-ICMArtifactRole $sample) { throw "Preview accepted as portable: $marker" }
}
[IO.File]::WriteAllText($sample, $prefix + 'Inno Setup Setup Data (7.0.0)', [Text.Encoding]::ASCII)
if (!(Test-ICMArtifactRole $sample -Installer) -or (Test-ICMArtifactRole $sample)) { throw 'Wrong setup role' }
[IO.File]::Delete($sample)
Write-Host 'PASS  Portable, installed, development, current and legacy preview, tagged and Inno markers across a buffer boundary'

$cache = (New-Item -ItemType Directory -Path (Join-Path $root 'cache')).FullName
$build = (New-Item -ItemType Directory -Path (Join-Path $root 'build')).FullName
$tests = (New-Item -ItemType Directory -Path (Join-Path $root 'tests')).FullName
[IO.File]::WriteAllText("$tests\wizard.ps1", 'param($Compiler)')
foreach ($suite in 'installer','filesystem') {
    [IO.File]::WriteAllText("$tests\$suite.ps1", 'param($Older,$Current,$Tag,$WorkDir)')
}
$version = '1.0.10'
$iscc = 'mock compiler'
$SignThumbprint = $null
$qaFolders = [Collections.Generic.List[string]]::new()
function Export-ICMHistory($Tag) { Join-Path $root "history-$Tag" }
function Assert-ReleaseDirectory($Path) {
    [void][IO.Directory]::CreateDirectory($Path)
    $qaFolders.Add($Path)
}
function New-ICMSetup($Output,$Number,$Tag,[switch]$FilesOnly,$Project) {
    $file = Join-Path $Output "ICMTest$Tag-Setup-$Number-x64.exe"
    [IO.File]::WriteAllText($file, 'test package')
    $file
}
function Invoke-ICMBuild([switch]$Installed, $Project) {
    if ($env:ICM_TEST_TAG) {
        $calls.Add('fixture')
        if ($case -in 'Failure','RestoreFailure' -and $calls.Count -eq 3) { throw 'fixture failure' }
    } else {
        if ($env:ICM_VERSION -cne $version) { throw 'Leaked test version' }
        if ($Installed) {
            $calls.Add('installed')
            if ($case -eq 'RestoreFailure' -and $calls.Count -gt 1) { throw 'restore failure' }
        } else { $calls.Add('portable') }
    }
}
$prior = @($env:ICM_TEST_TAG,$env:ICM_VERSION)
try {
    $env:ICM_TEST_TAG = $null
    $env:ICM_VERSION = $version
    foreach ($case in 'Default','Single','All','Failure','RestoreFailure') {
        $calls = [Collections.Generic.List[string]]::new()
        $WizardTest = $FileTest = $HistoryTest = $case -notin 'Default','Single'
        $Test = $case -ne 'Default'
        $reason = ''
        try { Build-ICMReleaseProducts } catch { $reason = $_.Exception.Message }
        $expected = switch ($case) {
            'Default' { 'installed portable' }
            Single { 'fixture fixture installed portable' }
            All { 'installed fixture fixture fixture fixture fixture fixture installed portable' }
            default { 'installed fixture fixture fixture fixture fixture fixture installed' }
        }
        if (($calls -join ' ') -cne $expected -or $env:ICM_TEST_TAG -or $env:ICM_VERSION -cne $version -or
            ($case -like '*Failure' -and $reason -notmatch 'fixture failure') -or
            ($case -eq 'RestoreFailure' -and $reason -notmatch 'restore failure') -or
            ($case -notlike '*Failure' -and $reason)) {
            throw "Unexpected $case plan: $calls. $reason"
        }
    }
} finally {
    $env:ICM_TEST_TAG, $env:ICM_VERSION = $prior
}
foreach ($folder in $qaFolders) { [IO.Directory]::Delete($folder, $false) }
foreach ($suite in 'installer','filesystem','wizard') { [IO.File]::Delete("$tests\$suite.ps1") }
foreach ($folder in $tests,$build,$cache,$root) { [IO.Directory]::Delete($folder, $false) }
Write-Host 'PASS  Release build counts and one installed build restore, including fixture and restore errors'
