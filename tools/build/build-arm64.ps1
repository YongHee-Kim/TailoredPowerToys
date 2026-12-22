# Builds Tailored PowerToys for this PC (Windows ARM64, Release).
# Usage: .\build-arm64.ps1 [-Pull] [-Clean] [-Configuration Release|Debug]
param(
    [switch]$Pull,                       # git pull --ff-only before building
    [switch]$Clean,                      # remove previous ARM64 output first
    [string]$Configuration = 'Release'
)
$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
Set-Location $repoRoot

if ($Pull) { git pull --ff-only; if ($LASTEXITCODE) { throw 'git pull failed' } }
if ($Clean -and (Test-Path "$repoRoot\artifacts\bin\ARM64\$Configuration")) { Remove-Item "$repoRoot\artifacts\bin\ARM64\$Configuration" -Recurse -Force }

$sw = [Diagnostics.Stopwatch]::StartNew()
& (Join-Path $PSScriptRoot 'build.ps1') -Platform arm64 -Configuration $Configuration
if ($LASTEXITCODE) { throw "Build failed (exit $LASTEXITCODE). See artifacts\logs\PowerToys\build.$($Configuration.ToLower()).arm64.errors.log" }

Write-Host ("Build OK in {0:mm\:ss}. Output: {1}\artifacts\bin\ARM64\{2}\PowerToys.exe" -f $sw.Elapsed, $repoRoot, $Configuration)
