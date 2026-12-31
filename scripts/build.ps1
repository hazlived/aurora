param(
    [ValidateSet('Release', 'Debug')]
    [string]$Configuration = 'Release'
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$preset = if ($Configuration -eq 'Debug') { 'windows-msvc-debug' } else { 'windows-msvc-release' }

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vsPath = if (Test-Path $vswhere) { (& $vswhere -latest -products * -property installationPath | Select-Object -First 1) } else { $null }
if (-not $vsPath) { throw 'Visual Studio 2022 or newer with C++ tools was not found.' }

$devCmd = Join-Path $vsPath 'Common7\Tools\VsDevCmd.bat'
& cmd.exe /c "`"$devCmd`" -arch=amd64 -host_arch=amd64 >nul && cd /d `"$root`" && cmake --preset $preset && cmake --build --preset $preset"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Write-Output "Build succeeded ($preset)."
