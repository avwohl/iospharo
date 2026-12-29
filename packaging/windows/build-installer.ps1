# build-installer.ps1 - Stage, sign, and package the iospharo Windows VM.
#
#   powershell -ExecutionPolicy Bypass -File packaging\windows\build-installer.ps1
#   ... -NoSign            # skip Authenticode signing (local test builds)
#   ... -SigningKit <dir>  # Azure Trusted Signing kit (default: env
#                          #   IOSPHARO_SIGNING_KIT, else the z80cpmw kit at
#                          #   C:\temp\in\z80cpmw-signing-kit)
#
# The x64 fallback consumes the same runtime as the MSIX packager.
# Its uninstaller deletes only the staged filenames listed at build time.

[CmdletBinding()]
param(
    [string]$SigningKit = $(if ($env:IOSPHARO_SIGNING_KIT) { $env:IOSPHARO_SIGNING_KIT } else { 'C:\temp\in\z80cpmw-signing-kit' }),
    [switch]$NoSign,
    [int]$VersionMajor = 0,
    [int]$VersionMinor = 1,
    [int]$VersionBuild = 0
)

$ErrorActionPreference = 'Stop'
$RepoRoot = Resolve-Path (Join-Path $PSScriptRoot '..\..')
$BuildWin = Join-Path $RepoRoot 'build\win'
$Staging  = Join-Path $BuildWin 'staging'
$Dist     = Join-Path $RepoRoot 'build\dist'
$Version  = "$VersionMajor.$VersionMinor.$VersionBuild"

$runtime = Join-Path $BuildWin 'runtime\x64'
if (!(Test-Path "$runtime\iospharo.exe") -or !(Test-Path "$runtime\iospharo-cli.exe")) {
    throw 'Build the x64 desktop runtime with scripts/build-windows.sh first.'
}
New-Item -ItemType Directory -Force $Dist | Out-Null
Remove-Item -Recurse -Force $Staging -ErrorAction SilentlyContinue
New-Item -ItemType Directory $Staging | Out-Null
$delete = foreach ($item in Get-ChildItem $runtime -File) {
    if ($item.Name -notmatch '^[a-zA-Z0-9_+.-]+\.(exe|dll|txt)$') { throw "Unexpected file $item" }
    Copy-Item -LiteralPath $item.FullName -Destination $Staging
    'Delete "$INSTDIR\' + $item.Name + '"'
}
$delete | Set-Content (Join-Path $Staging 'uninstall.nsh') -Encoding ASCII

$signScript = Join-Path $SigningKit 'sign.ps1'
if (-not $NoSign) {
    if (-not (Test-Path $signScript)) { throw "signing kit not found: $signScript" }
    Write-Host '== Signing inner binaries (Azure Trusted Signing)' -ForegroundColor Cyan
    # One invocation per file: passing two positional paths makes sign.ps1's
    # parameter binder shove the second into -Verify (observed 2026-07-04).
    foreach ($f in @('iospharo.exe', 'iospharo-cli.exe')) {
        & powershell -ExecutionPolicy Bypass -File $signScript (Join-Path $Staging $f)
        if ($LASTEXITCODE -ne 0) { throw "signing $f failed ($LASTEXITCODE)" }
    }
}

# ---- 3. Build installer -----------------------------------------------------
Write-Host '== makensis' -ForegroundColor Cyan
$makensis = "${env:ProgramFiles(x86)}\NSIS\makensis.exe"
if (-not (Test-Path $makensis)) { $makensis = 'makensis.exe' }
& $makensis /DVERSIONMAJOR=$VersionMajor /DVERSIONMINOR=$VersionMinor /DVERSIONBUILD=$VersionBuild `
    (Join-Path $PSScriptRoot 'iospharo.nsi')
if ($LASTEXITCODE -ne 0) { throw "makensis failed ($LASTEXITCODE)" }

$setup = Join-Path $Dist "iospharo-$Version-setup.exe"
if (-not (Test-Path $setup)) { throw "expected installer not found: $setup" }

# ---- 4. Sign + verify the installer -----------------------------------------
if (-not $NoSign) {
    Write-Host '== Signing installer' -ForegroundColor Cyan
    & powershell -ExecutionPolicy Bypass -File $signScript $setup
    if ($LASTEXITCODE -ne 0) { throw "installer signing failed ($LASTEXITCODE)" }

    Write-Host '== Verifying signatures' -ForegroundColor Cyan
    & powershell -ExecutionPolicy Bypass -File $signScript -Verify $setup
    if ($LASTEXITCODE -ne 0) { throw "installer signature verify failed" }
    & powershell -ExecutionPolicy Bypass -File $signScript -Verify (Join-Path $Staging 'iospharo.exe')
    if ($LASTEXITCODE -ne 0) { throw "inner exe signature verify failed" }
}

Write-Host "== Done: $setup" -ForegroundColor Green
Get-FileHash -Algorithm SHA256 $setup | Format-List
