param(
    [string]$Version = "v1.0.1"
)

$ErrorActionPreference = "Stop"
$ProgressPreference = "SilentlyContinue"

$RepoRoot = Split-Path -Parent $PSScriptRoot
$ExePath = Join-Path $RepoRoot "build\Release\flex-tile.exe"
$PdbPath = Join-Path $RepoRoot "build\Release\flex-tile.pdb"
$ReadmePath = Join-Path $RepoRoot "README.md"
$LicensePath = Join-Path $RepoRoot "LICENSE"

if (-not (Test-Path $ExePath)) {
    throw "Missing Release binary: $ExePath"
}
if (-not (Test-Path $PdbPath)) {
    throw "Missing Release PDB symbol file: $PdbPath"
}

$SymbolDir = Join-Path $RepoRoot ("symbols_archive\" + $Version)
New-Item -ItemType Directory -Force -Path $SymbolDir | Out-Null
$ArchivedPdb = Join-Path $SymbolDir "flex-tile.pdb"
Copy-Item -Path $PdbPath -Destination $ArchivedPdb -Force

$DistDir = Join-Path $RepoRoot "release_dist"
New-Item -ItemType Directory -Force -Path $DistDir | Out-Null
$ZipPath = Join-Path $DistDir ("flex-tile-" + $Version + "-win64.zip")

# Package only exe + README + LICENSE (never include .pdb in public release zip)
Compress-Archive -Path $ExePath, $ReadmePath, $LicensePath -DestinationPath $ZipPath -Force

Write-Host "Release package : $ZipPath ($((Get-Item $ZipPath).Length) bytes)"
Write-Host "Archived symbols: $ArchivedPdb ($((Get-Item $ArchivedPdb).Length) bytes)"
