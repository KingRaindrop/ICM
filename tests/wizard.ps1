#requires -Version 5.1
# The Preview build drives its own Next button in the real, non-silent wizard.
# It can only install to an empty ICMTestPreview folder beside that setup.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Compiler)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
. "$PSScriptRoot\inno-temp.ps1"
$root = Split-Path $PSScriptRoot -Parent
$version = (Get-Content -LiteralPath "$root\VERSION" -Raw).Trim()
$dir = Join-Path $root ('build\wizard-' + [guid]::NewGuid().ToString('N'))
$prior = @($env:TEMP, $env:TMP)
function Assert-Local([string]$Path) {
    $item=Get-Item -LiteralPath $Path
    if (!$item.FullName.StartsWith("$dir\", [StringComparison]::OrdinalIgnoreCase) -or
        $item.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Unexpected file $Path" }
}
try {
    if ((Get-Item -LiteralPath "$root\build").Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Unexpected build directory' }
    [void](New-Item -ItemType Directory -Path $dir)
    $env:TEMP=$env:TMP=(New-Item -ItemType Directory -Path "$dir\Temp").FullName
    Write-Host "Wizard test files: $dir"
    & $Compiler -q "-o$dir" '-dPreview=1' "-dAppVersion=$version" "$root\installer\ICM.iss"
    if ($LASTEXITCODE -ne 0) {throw 'Preview compilation failed'}
    $setup="$dir\ICMTestPreview-Setup-$version-x64.exe"
    Assert-Local $setup
    $app="$dir\ICMTestPreview"
    foreach($lang in 'zh','en'){
        $log="$dir\$lang.log"
        $flags='/SP- /NORESTART /LANG={0} /LOG="{1}" /DIR="{2}"' -f $lang,$log,$app
        $p=Start-Process -FilePath $setup -WindowStyle Hidden -PassThru -ArgumentList $flags
        if(!$p.WaitForExit(15000) -or $p.ExitCode -ne 0){throw "Wizard did not complete. See $log"}
        Assert-Local $app
        Assert-Local "$app\unins000.exe"
        Assert-Local "$app\unins000.dat"
        Assert-Local "$app\ICM.exe"
        $uninstallHash = (Get-FileHash -LiteralPath "$app\unins000.exe").Hash
        $p=Start-Process -FilePath "$app\unins000.exe" -ArgumentList ('/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /LOG="{0}\{1}-uninstall.log"' -f $dir,$lang) -WindowStyle Hidden -Wait -PassThru
        if($p.ExitCode -ne 0 -or (Test-Path -LiteralPath $app)){throw "Wizard test uninstall failed: $app"}
        Clear-ICMTestTemp $env:TEMP $uninstallHash
        $contents = Get-Content -LiteralPath $log -Raw
        if ($contents -notmatch 'ICM selected components: core,guide / tasks: desktopicon,contextmenu' -or
            $contents -notmatch 'ICM progress 100%') { throw "Component selection or progress mismatch. See $log" }
        Add-Type -AssemblyName System.Drawing
        foreach($phase in 'install','progress','finished'){
            $name="$dir\$lang-$phase"
            Assert-Local "$name.bmp"
            $bmp=[Drawing.Bitmap]::new("$name.bmp")
            try{$bmp.Save("$name.png",[Drawing.Imaging.ImageFormat]::Png)}finally{$bmp.Dispose()}
            [IO.File]::Delete("$name.bmp")
        }
        Write-Host "PASS  $lang wizard install, task selection, progress, finish and uninstall"
    }
    [IO.File]::Delete($setup)
    [IO.Directory]::Delete($env:TEMP,$false)
} finally {
    $env:TEMP,$env:TMP=$prior
}
