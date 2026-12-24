#requires -Version 5.1
[CmdletBinding()]
param(
    [string]$Compiler,
    [switch]$Bootstrap,
    [switch]$Test,
    [switch]$FileTest,
    [switch]$WizardTest,
    [switch]$StageOnly,
    [switch]$SelfSigned,
    [ValidateNotNullOrEmpty()][ValidatePattern('\A[0-9a-fA-F]{40}\z')][string]$SignThumbprint,
    [ValidateNotNullOrEmpty()][string]$TimestampUrl
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\signatures.ps1"
if ($SelfSigned -and !$SignThumbprint) { throw '-SelfSigned requires an explicit -SignThumbprint' }
if ($SelfSigned -and $TimestampUrl) { throw 'Pinned self-signed builds do not use a timestamp service.' }

# Fail before any build, optional bootstrap or output changes. Only literal
# HTTPS endpoints can enter the Inno command, which has its own $ substitutions.
if ($TimestampUrl) {
    if (!$SignThumbprint) { throw '-TimestampUrl requires -SignThumbprint' }
    if ($TimestampUrl -cnotmatch '\Ahttps://[a-zA-Z0-9.-]+(?::[0-9]{1,5})?(?:/[a-zA-Z0-9._~/-]*)?\z' -or
        ![uri]::IsWellFormedUriString($TimestampUrl, [UriKind]::Absolute) -or ([uri]$TimestampUrl).Port -lt 1) {
        throw 'Expected a plain HTTPS timestamp URL with an optional port and path'
    }
}
if ($SignThumbprint) {
    $SignThumbprint = $SignThumbprint.ToUpperInvariant()
    $certs = @(Get-ChildItem -LiteralPath Cert:\CurrentUser\My -CodeSigningCert |
        Where-Object { $_.Thumbprint -ceq $SignThumbprint })
    $now = [DateTime]::Now
    if ($certs.Count -ne 1 -or !$certs[0].HasPrivateKey -or $now -lt $certs[0].NotBefore -or
        $now -gt $certs[0].NotAfter) {
        throw 'Expected one current code-signing certificate with a private key in CurrentUser\My'
    }
    if ($SelfSigned) { Assert-ICMSelfSigner $certs[0] $SignThumbprint }
    elseif (!$certs[0].Verify()) { throw 'The signing certificate is not trusted' }
}
$root = Split-Path -Parent $PSScriptRoot
. "$PSScriptRoot\locations.ps1"
$cache = Join-Path ([Environment]::GetFolderPath('LocalApplicationData')) 'ICM-Build'
$temp = Join-Path $cache 'stage'
$dist = if ($StageOnly) { Join-Path $cache ('candidate-' + [guid]::NewGuid().ToString('N')) }
        else { Get-ICMDistribution $root }
$tools = Join-Path $cache 'Inno7'
$definition = Join-Path $root 'installer\ICM.iss'
$previous = @{
    TEMP = $env:TEMP
    TMP = $env:TMP
    ICM_VERSION = $env:ICM_VERSION
    ICM_TEST_TAG = $env:ICM_TEST_TAG
}

function Assert-ReleaseDirectory([string]$Path) {
    [void][IO.Directory]::CreateDirectory($Path)
    $item = Get-Item -LiteralPath $Path -Force
    if (!$item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Expected an ordinary directory: $Path"
    }
}

function Find-ICMSignTool {
    # Never invoke a PATH or project-local copy when using a private key.
    $base = [Environment]::GetFolderPath('ProgramFilesX86')
    $kits = Join-Path $base 'Windows Kits'
    $sdk = Join-Path $kits '10'
    $bin = Join-Path $sdk 'bin'
    $versions = Get-ChildItem -LiteralPath $bin -Directory |
        Where-Object { $_.Name -cmatch '\A10\.0\.[0-9]{1,5}\.[0-9]{1,5}\z' } |
        Sort-Object { [version]$_.Name } -Descending
    foreach ($v in $versions) {
        $arch = Join-Path $v.FullName 'x64'
        $file = Join-Path $arch 'signtool.exe'
        if (!(Test-Path -LiteralPath $file -PathType Leaf)) { continue }
        foreach ($item in @($base, $kits, $sdk, $bin, $v.FullName, $arch, $file)) {
            if ((Get-Item -LiteralPath $item -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) {
                throw "Unexpected link in Windows SDK path: $item"
            }
        }
        Assert-ICMReleaseLabel $file
        $sig = Get-AuthenticodeSignature -LiteralPath $file
        if ($sig.Status -ne 'Valid' -or !$sig.SignerCertificate -or
            $sig.SignerCertificate.GetNameInfo([Security.Cryptography.X509Certificates.X509NameType]::SimpleName, $false) -cne 'Microsoft Corporation' -or
            [Diagnostics.FileVersionInfo]::GetVersionInfo($file).OriginalFilename -ine 'signtool.exe') {
            throw "Windows SDK SignTool verification failed: $file"
        }
        return $file
    }
    throw 'Install the x64 Windows SDK Signing Tools in the standard Windows Kits\10 directory'
}

function Assert-ICMSignature([string]$Path) {
    Assert-ICMFileSignature -Path $Path @signatureChecks
}

function Set-ICMAppSignature([string]$Path) {
    $item = Get-Item -LiteralPath $Path -Force
    if ($env:ICM_TEST_TAG -or $item.PSIsContainer -or
        (($item.Attributes -bor $item.Directory.Attributes) -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Refusing to sign a fixture or linked build output: $Path"
    }
    & $signTool @signArguments $item.FullName | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "SignTool failed for $Path with exit code $LASTEXITCODE" }
    Assert-ICMSignature $item.FullName
}

function Install-PortableCompiler {
    $url = 'https://github.com/jrsoftware/issrc/releases/download/is-7_1_1/innosetup-7.1.1-x64.exe'
    $sha = '8A5A6711C3766A6E5FB74F280BA0E3551E719CE94538D901FDBD1F8F9920B3F0'
    $file = Join-Path $temp ('innosetup-' + [guid]::NewGuid().ToString('N') + '.exe')
    Assert-ReleaseDirectory $cache
    Assert-ReleaseDirectory $tools
    if (Get-ChildItem -LiteralPath $tools -Force) { throw "Refusing to overwrite an incomplete toolchain: $tools" }
    Write-Host 'Downloading the pinned Inno Setup 7.1.1 x64 portable toolchain'
    try {
        $tls = [Net.ServicePointManager]::SecurityProtocol
        try {
            [Net.ServicePointManager]::SecurityProtocol = $tls -bor [Net.SecurityProtocolType]::Tls12
            Invoke-WebRequest -UseBasicParsing -Uri $url -OutFile $file
        } finally { [Net.ServicePointManager]::SecurityProtocol = $tls }
        if ((Get-FileHash -Algorithm SHA256 -LiteralPath $file).Hash -ne $sha) {
            throw 'Inno Setup download does not match the pinned SHA-256'
        }
        $signature = Get-AuthenticodeSignature -LiteralPath $file
        if ($signature.Status -ne 'Valid' -or !$signature.SignerCertificate -or
            $signature.SignerCertificate.GetNameInfo([Security.Cryptography.X509Certificates.X509NameType]::SimpleName, $false) -cne 'Pyrsys B.V.') {
            throw 'Inno Setup Authenticode verification failed'
        }
        $flags = '/CURRENTUSER /PORTABLE=1 /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /NOICONS /DIR="{0}"' -f $tools
        $process = Start-Process -FilePath $file -ArgumentList $flags -WorkingDirectory $temp -WindowStyle Hidden -Wait -PassThru
        try { if ($process.ExitCode -ne 0) { throw "Portable extraction failed with exit code $($process.ExitCode)" } }
        finally { $process.Dispose() }
    } finally {
        if ([IO.File]::Exists($file)) { [IO.File]::Delete($file) }
    }
}

function Test-Compiler([string]$Path) {
    if (!(Test-Path -LiteralPath $Path -PathType Leaf)) { return $false }
    $file = Get-Item -LiteralPath $Path
    # ISCC.exe ships with a zero version resource. Inno 7 includes the
    # native 64-bit setup loader, required by the ICM installer.
    return (!([ICM.Build.Locations]::Low($file.FullName)) -and $file.Name -ieq 'ISCC.exe' -and $file.VersionInfo.ProductName -eq 'Inno Setup' -and
        (Test-Path -LiteralPath (Join-Path $file.DirectoryName 'SetupLdr.e64') -PathType Leaf))
}

function Find-Compiler {
    if ($Compiler) {
        if (!(Test-Compiler $Compiler)) { throw "Expected an Inno Setup 7 ISCC.exe: $Compiler" }
        return (Get-Item -LiteralPath $Compiler).FullName
    }
    $local = Join-Path $tools 'ISCC.exe'
    $candidates = @($local, (Join-Path $root 'build\toolchain\Inno7\ISCC.exe'))
    $x86 = [Environment]::GetEnvironmentVariable('ProgramFiles(x86)')
    foreach ($base in @($env:ProgramW6432, $env:ProgramFiles, $x86, "$env:LOCALAPPDATA\Programs")) {
        if ($base) { $candidates += Join-Path $base 'Inno Setup 7\ISCC.exe' }
    }
    $external = Get-Command -Name ISCC.exe -CommandType Application -ErrorAction SilentlyContinue
    if ($external) { $candidates += $external.Source }
    foreach ($path in $candidates) {
        if (Test-Compiler $path) { return $path }
    }
    if (!$Bootstrap) { throw 'Inno Setup 7 was not found. Supply -Compiler path\ISCC.exe or explicitly use -Bootstrap.' }
    Install-PortableCompiler
    if (!(Test-Compiler $local)) { throw 'Portable Inno Setup 7 compiler not found after extraction' }
    return $local
}

function Invoke-ICMBuild([switch]$Installed) {
    if ($Installed) { & "$root\build.cmd" installed }
    else { & "$root\build.cmd" release }
    if ($LASTEXITCODE -ne 0) { throw "build.cmd failed with exit code $LASTEXITCODE" }
    $exe = if ($Installed) { Join-Path $root 'build\installed\ICM.exe' } else { Join-Path $root 'build\portable\ICM.exe' }
    if ([Diagnostics.FileVersionInfo]::GetVersionInfo($exe).ProductVersion -cne $env:ICM_VERSION) {
        throw "Unexpected executable version: $exe"
    }
}

function New-ICMSetup([string]$Output, [string]$Number, [string]$Tag, [switch]$FilesOnly) {
    $name = 'ICM'
    $arguments = @('-q', "-dAppVersion=$Number")
    if ($Tag) {
        $name += "Test$Tag"
        $arguments += "-dTestTag=$Tag"
        if ($FilesOnly) { $arguments += '-dFileTest=1' }
    } elseif ($SignThumbprint) {
        # $q quotes the executable and $f expands to the quoted target path.
        # Inno signs both its setup loader and the embedded uninstaller.
        $command = '-Sicmsign=$q{0}$q {1} $f' -f $signTool.Replace('$','$$'), ($signArguments -join ' ')
        $arguments += @('-ni', '-dICMSignRelease=1', $command)
    }
    $arguments += @("-o$Output", $definition)
    $result = Join-Path $Output "$name-Setup-$Number-x64.exe"
    if (Test-Path -LiteralPath $result) { throw "Unexpected existing staged installer: $result" }
    & $iscc @arguments | Out-Host
    if ($LASTEXITCODE -ne 0 -or !(Test-Path -LiteralPath $result -PathType Leaf)) {
        throw "ISCC failed or did not create $result"
    }
    if (!$Tag -and $SignThumbprint) { Assert-ICMSignature $result }
    return $result
}

function Invoke-UpgradeTest([switch]$FilesOnly) {
    if ([version]$version -le [version]'0.0.1') { throw 'Upgrade testing needs a version newer than 0.0.1' }
    $parsed = [version]$version
    $previousVersion = if ($parsed.Build -gt 0) {
        "$($parsed.Major).$($parsed.Minor).$($parsed.Build - 1)"
    } elseif ($parsed -gt [version]'1.0.0') { '1.0.0' } else { '0.0.1' }
    $tag = [guid]::NewGuid().ToString('N')
    $qaRoot = if ($FilesOnly) { Join-Path $root 'build' } else { $cache }
    $qa = Join-Path $qaRoot "qa-$tag"
    if (Test-Path -LiteralPath $qa) { throw 'Unexpected QA directory collision' }
    Assert-ReleaseDirectory $qa
    $suite = if ($FilesOnly) { 'filesystem' } else { 'installer' }
    $fixtures = @{}
    Write-Host "Building isolated $suite fixtures in $qa"
    try {
        $env:ICM_TEST_TAG = $tag
        $env:ICM_VERSION = $previousVersion
        Invoke-ICMBuild -Installed
        $older = New-ICMSetup $qa $previousVersion $tag -FilesOnly:$FilesOnly
        $fixtures[$older] = (Get-FileHash -LiteralPath $older -Algorithm SHA256).Hash
        $env:ICM_VERSION = $version
        Invoke-ICMBuild -Installed
        $current = New-ICMSetup $qa $version $tag -FilesOnly:$FilesOnly
        $fixtures[$current] = (Get-FileHash -LiteralPath $current -Algorithm SHA256).Hash
        & "$root\tests\$suite.ps1" -Older $older -Current $current -Tag $tag -WorkDir (Join-Path $qa 'run')
    } finally {
        $env:ICM_TEST_TAG = $null
        $env:ICM_VERSION = $version
        try {
            # Never enumerate or recursively delete test output. Keep the logs
            # and remove only the two exact, unchanged fixtures created here.
            foreach ($number in @($previousVersion, $version)) {
                $file = Join-Path $qa "ICMTest$tag-Setup-$number-x64.exe"
                if (!$fixtures.ContainsKey($file) -or !(Test-Path -LiteralPath $file -PathType Leaf)) { continue }
                foreach ($part in @($qaRoot, $qa, $file)) {
                    if ((Get-Item -LiteralPath $part -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) {
                        throw "Unexpected link in test output: $part"
                    }
                }
                if ((Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -ne $fixtures[$file]) {
                    throw "Test package changed, preserving $file"
                }
                Remove-Item -LiteralPath $file
            }
        } finally { Invoke-ICMBuild -Installed }
    }
}

function New-PortableArchive([string]$Path) {
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $archive = [IO.Compression.ZipFile]::Open($Path, 'Create')
    try {
        $level = [IO.Compression.CompressionLevel]::Optimal
        [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive, "$dist\ICM.exe", 'ICM.exe', $level)
        [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive, "$root\installer\Guide.html", 'Guide.html', $level)
    } finally { $archive.Dispose() }
}

function Remove-OldReleasePackages {
    # Only exact versioned ICM package names in this dist directory.
    $pattern = '\AICM-(?:Setup-(?<v>[0-9]{1,5}\.[0-9]{1,5}\.[0-9]{1,5})-x64\.exe|Portable-(?<v>[0-9]{1,5}\.[0-9]{1,5}\.[0-9]{1,5})-x64\.zip)\z'
    foreach ($item in Get-ChildItem -LiteralPath $dist -File) {
        if ($item.DirectoryName -eq $dist -and !($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -and
            $item.Name -cmatch $pattern -and [version]$Matches.v -lt [version]$version) {
            Remove-Item -LiteralPath $item.FullName
        }
    }
}

Push-Location -LiteralPath $root
try {
    $signatureChecks = @{}
    if ($SignThumbprint) {
        $signTool = Find-ICMSignTool
        # /sha1 selects the certificate thumbprint. The file digest is SHA-256.
        $signArguments = @('sign', '/s', 'My', '/sha1', $SignThumbprint, '/fd', 'SHA256')
        $signatureChecks.SignThumbprint = $SignThumbprint
        if ($SelfSigned) { $signatureChecks.SelfSigned = $true }
        if ($TimestampUrl) {
            $signArguments += @('/tr', $TimestampUrl, '/td', 'SHA256')
            $signatureChecks.RequireTimestamp = $true
        }
    }
    Assert-ReleaseDirectory (Join-Path $root 'build')
    Assert-ReleaseDirectory $cache
    Assert-ReleaseDirectory $temp
    Assert-ReleaseDirectory $dist
    foreach ($path in @($cache,$temp,$dist)) { Assert-ICMReleaseLabel $path }
    if ($StageOnly) {
        Write-Host "Staging a candidate without modifying prior releases: $dist"
    } elseif ($dist -ne (Join-Path $root 'dist')) {
        Write-Host "Low integrity workspace. Using the per-user Downloads folder for this release: $dist"
    }
    $version = (Get-Content -Raw -LiteralPath (Join-Path $root 'VERSION')).Trim()
    if ($version -cnotmatch '\A(?:0|[1-9][0-9]{0,4})(?:\.(?:0|[1-9][0-9]{0,4})){2}\z' -or
        ([version]$version).Major -gt 65535 -or ([version]$version).Minor -gt 65535 -or ([version]$version).Build -gt 65535) {
        throw 'VERSION must be X.Y.Z with each part in 0..65535'
    }
    $env:ICM_TEST_TAG = $null
    $env:ICM_VERSION = $version
    $iscc = Find-Compiler
    $archiveName = "ICM-Portable-$version-x64.zip"
    $setupName = "ICM-Setup-$version-x64.exe"
    $products = @('ICM.exe', $setupName, $archiveName)
    foreach ($name in ($products + 'SHA256SUMS.txt')) {
        $path = Join-Path $dist $name
        if (Test-Path -LiteralPath $path) {
            $existing = Get-Item -LiteralPath $path -Force
            if ($existing.PSIsContainer -or ($existing.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
                throw "Refusing to overwrite a directory or reparse point: $path"
            }
        }
    }
    Write-Host "Building ICM $version, using $iscc"
    # Each suite is independent. Try all requested suites, then gate the
    # entire release, including the standalone portable executable.
    $failures = @()
    if ($WizardTest) {
        try {
            Invoke-ICMBuild -Installed
            & "$root\tests\wizard.ps1" -Compiler $iscc
        } catch { $failures += "Wizard test failed: $_" }
    }
    if ($FileTest) {
        try { Invoke-UpgradeTest -FilesOnly }
        catch { $failures += "Filesystem test failed: $_" }
    }
    if ($Test) {
        try { Invoke-UpgradeTest }
        catch { $failures += "Installer test failed: $_" }
    }
    if ($failures.Count) { throw ($failures -join [Environment]::NewLine) }
    Invoke-ICMBuild
    Invoke-ICMBuild -Installed
    if ($SignThumbprint) {
        Set-ICMAppSignature (Join-Path $root 'build\portable\ICM.exe')
        Set-ICMAppSignature (Join-Path $root 'build\installed\ICM.exe')
    }
    $stage = Join-Path $temp ([guid]::NewGuid().ToString('N'))
    Assert-ReleaseDirectory $stage
    $package = New-ICMSetup $stage $version ''
    Assert-ICMReleaseLabel $package
    [IO.File]::Copy((Join-Path $root 'build\portable\ICM.exe'), (Join-Path $dist 'ICM.exe'), $true)
    $archive = Join-Path $stage $archiveName
    New-PortableArchive $archive
    [IO.File]::Copy($package, (Join-Path $dist $setupName), $true)
    [IO.File]::Copy($archive, (Join-Path $dist $archiveName), $true)
    $sums = foreach ($name in $products) {
        $digest = (Get-FileHash -LiteralPath (Join-Path $dist $name) -Algorithm SHA256).Hash
        '{0}  {1}' -f $digest.ToLowerInvariant(), $name
    }
    [IO.File]::WriteAllLines((Join-Path $dist 'SHA256SUMS.txt'), [string[]]$sums, [Text.Encoding]::ASCII)
    & "$PSScriptRoot\verify.ps1" -Directory $dist -Version $version @signatureChecks
    [IO.File]::Delete($archive)
    [IO.File]::Delete($package)
    if (!(Get-ChildItem -LiteralPath $stage -Force)) { [IO.Directory]::Delete($stage, $false) }
    Remove-OldReleasePackages
    Write-Host "Release ready in $dist"
} finally {
    foreach ($entry in $previous.GetEnumerator()) {
        [Environment]::SetEnvironmentVariable($entry.Key, $entry.Value, 'Process')
    }
    Pop-Location
}
