# Build one beta from two outputs of stage.py. The default is an unsigned
# rehearsal. Signing is opt-in and always applies to the outer bundle only.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][version]$Version,
    [Parameter(Mandatory)][string]$Staging,
    [string]$Out = (Join-Path $PSScriptRoot '..\..\build\dist'),
    [string]$Icon = (Join-Path $PSScriptRoot '..\..\iospharo\Assets.xcassets\AppIcon.appiconset\icon_256x256.png'),
    [string]$Publisher = $env:IOSPHARO_PUBLISHER,
    [string]$SigningKit = $env:IOSPHARO_SIGNING_KIT,
    [switch]$Sign
)
$ErrorActionPreference = 'Stop'
if ($Version.Revision -lt 0) { throw 'Supply a four-component version.' }
$stem = "iospharo-$Version-beta"
if (!$Sign) {
    $stem += '-unsigned'
    if (!$Publisher) { $Publisher = 'CN=iospharo Development' }
} elseif (!$Publisher) {
    throw 'Pass the certificate subject via -Publisher or IOSPHARO_PUBLISHER.'
}
New-Item -ItemType Directory -Force $Out | Out-Null
$bundle = Join-Path $Out "$stem.msixbundle"
if (Test-Path $bundle) { throw "$bundle already exists. Use a new version or output directory." }
if ($Sign) {
    if (!$SigningKit) { throw 'Set IOSPHARO_SIGNING_KIT or pass -SigningKit.' }
    $signer = Join-Path $SigningKit 'sign.ps1'
    if (!(Test-Path $signer)) { throw 'Signing kit not found.' }
}
$hostArch = if ($env:PROCESSOR_ARCHITECTURE -eq 'ARM64') { 'arm64' } else { 'x64' }
$tool = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\*\$hostArch\makeappx.exe" |
    Sort-Object { [version]$_.Directory.Parent.Name } -Descending | Select-Object -First 1
if (!$tool) { throw 'Install the Windows SDK with MakeAppx.' }

function Test-DesktopMachine([string]$Path, [string]$Arch) {
    $reader = [IO.BinaryReader]::new([IO.File]::OpenRead($Path))
    try {
        $reader.BaseStream.Position = 60
        $reader.BaseStream.Position = $reader.ReadUInt32()
        if ($reader.ReadUInt32() -ne 0x4550) { throw "Invalid PE header in $Path" }
        $expected = if ($Arch -eq 'arm64') { 0xaa64 } else { 0x8664 }
        if ($reader.ReadUInt16() -ne $expected) { throw "Wrong architecture for $Path" }
    } finally { $reader.Dispose() }
}

Add-Type -AssemblyName System.Drawing
$tmp = Join-Path $env:TEMP ([guid]::NewGuid().ToString())
$packages = Join-Path $tmp 'packages'
New-Item -ItemType Directory $packages | Out-Null
try {
    foreach ($arch in 'x64','arm64') {
        $src = Join-Path $Staging $arch
        $dir = Join-Path $tmp $arch
        $assets = Join-Path $dir 'Assets'
        New-Item -ItemType Directory $assets | Out-Null
        foreach ($exe in 'iospharo.exe','iospharo-cli.exe') {
            Test-DesktopMachine (Join-Path $src $exe) $arch
        }
        foreach ($item in Get-ChildItem -LiteralPath $src -File) {
            if ($item.Extension -notin '.exe','.dll','.txt') { throw "Unexpected file $item" }
            Copy-Item -LiteralPath $item.FullName -Destination $dir
        }
        [xml]$manifest = Get-Content (Join-Path $PSScriptRoot 'AppxManifest.xml') -Raw
        $manifest.Package.Identity.Version = $Version.ToString()
        $manifest.Package.Identity.Publisher = $Publisher
        $manifest.Package.Identity.ProcessorArchitecture = $arch
        $manifest.Save((Join-Path $dir 'AppxManifest.xml'))
        $image = [Drawing.Image]::FromFile((Resolve-Path $Icon).Path)
        try {
            foreach ($size in 44,50,150) {
                $name = if ($size -eq 50) { 'StoreLogo.png' } else { "Square$size.png" }
                $bmp = [Drawing.Bitmap]::new($image, $size, $size)
                try { $bmp.Save((Join-Path $assets $name), [Drawing.Imaging.ImageFormat]::Png) }
                finally { $bmp.Dispose() }
            }
        } finally { $image.Dispose() }
        & $tool.FullName pack /d $dir /p (Join-Path $packages "$arch.msix")
        if ($LASTEXITCODE) { throw "Cannot pack $arch" }
    }
    $candidate = Join-Path $tmp "$stem.msixbundle"
    & $tool.FullName bundle /d $packages /p $candidate /bv $Version.ToString()
    if ($LASTEXITCODE) { throw 'Cannot create the bundle.' }
    if ($Sign) {
        & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $signer $candidate
        if ($LASTEXITCODE) { throw 'Signing failed.' }
        & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $signer -Verify $candidate
        if ($LASTEXITCODE) { throw 'Signature verification failed.' }
        $signature = Get-AuthenticodeSignature $candidate
        if ($signature.Status -ne 'Valid' -or !$signature.TimeStamperCertificate) {
            throw 'Expected a valid timestamped signature.'
        }
    }
    [IO.File]::Copy($candidate, [IO.Path]::GetFullPath($bundle), $false)
    Get-FileHash -Algorithm SHA256 $bundle
} finally {
    Remove-Item -LiteralPath $tmp -Recurse -Force
}
