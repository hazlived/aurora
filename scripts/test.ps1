param(
    [ValidateSet('Release', 'Debug')]
    [string]$Configuration = 'Release'
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$preset = if ($Configuration -eq 'Debug') { 'windows-msvc-debug' } else { 'windows-msvc-release' }
$buildDir = Join-Path $root "build\$preset"

& ctest --test-dir $buildDir --output-on-failure
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& powershell -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'smoke-playback.ps1') -Player (Join-Path $buildDir 'AuroraPlayer.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Output 'All automated and smoke tests passed.'
