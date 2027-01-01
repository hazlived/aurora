param(
    [ValidateSet('Release', 'Debug')]
    [string]$Configuration = 'Release',
    [string]$Version = '1.0.0'
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$preset = if ($Configuration -eq 'Debug') { 'windows-msvc-debug' } else { 'windows-msvc-release' }
$buildDir = Join-Path $root "build\$preset"
$releaseDir = Join-Path $root 'release'
$stageDir = Join-Path $releaseDir "AuroraPlayer-$Version-win64-portable"

if (-not (Test-Path (Join-Path $buildDir 'AuroraPlayer.exe'))) {
    & powershell -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'build.ps1') -Configuration $Configuration
}

if (Test-Path $stageDir) { Remove-Item $stageDir -Recurse -Force }
New-Item -ItemType Directory -Force -Path $releaseDir, $stageDir, (Join-Path $stageDir 'shaders') | Out-Null

$runtimeFiles = @(
    'AuroraPlayer.exe',
    'libmpv-2.dll',
    'avcodec-63.dll',
    'avdevice-63.dll',
    'avfilter-12.dll',
    'avformat-63.dll',
    'avutil-61.dll',
    'swresample-7.dll',
    'swscale-10.dll',
    'ffmpeg.exe',
    'ffprobe.exe'
)
foreach ($f in $runtimeFiles) {
    $src = Join-Path $buildDir $f
    if (-not (Test-Path $src)) { throw "Missing required runtime file: $src" }
    Copy-Item $src -Destination $stageDir -Force
}
$ytdlpSrc = Join-Path $buildDir 'yt-dlp.exe'
if (-not (Test-Path $ytdlpSrc)) { $ytdlpSrc = Join-Path $root 'external\yt-dlp\yt-dlp.exe' }
if (Test-Path $ytdlpSrc) { Copy-Item $ytdlpSrc -Destination $stageDir -Force }

Copy-Item (Join-Path $root 'assets\shaders\*.glsl') -Destination (Join-Path $stageDir 'shaders') -Force
Copy-Item (Join-Path $root 'packaging\portable\README.txt') -Destination (Join-Path $stageDir 'README.txt') -Force
Copy-Item (Join-Path $root 'THIRD_PARTY_NOTICES.txt') -Destination (Join-Path $stageDir 'THIRD_PARTY_NOTICES.txt') -Force
Copy-Item (Join-Path $root 'THIRD_PARTY_NOTICES.txt') -Destination (Join-Path $releaseDir 'THIRD_PARTY_NOTICES.txt') -Force
Copy-Item (Join-Path $root 'RELEASE_NOTES.md') -Destination (Join-Path $releaseDir 'RELEASE_NOTES.md') -Force

$zipPath = Join-Path $releaseDir "AuroraPlayer-$Version-win64-portable.zip"
if (Test-Path $zipPath) { Remove-Item $zipPath -Force }
Compress-Archive -Path "$stageDir\*" -DestinationPath $zipPath -CompressionLevel Optimal

$iscc = Get-Command iscc -ErrorAction SilentlyContinue
if (-not $iscc) {
    $candidate = "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe"
    if (Test-Path $candidate) { $iscc = Get-Item $candidate }
}
if ($iscc) {
    $iss = Join-Path $root 'packaging\installer\AuroraPlayer.iss'
    & $iscc.FullName "/DMyAppVersion=$Version" "/DSourceDir=$stageDir" "/DOutputDir=$releaseDir" $iss
} else {
    Write-Warning 'Inno Setup (ISCC.exe) not installed; skipped setup.exe compilation. Portable ZIP was generated.'
}

$hashLines = [System.Collections.Generic.List[string]]::new()
foreach ($artifact in (Get-ChildItem -Path $releaseDir -File | Where-Object { $_.Name -ne 'SHA256SUMS.txt' } | Sort-Object Name)) {
    $h = (Get-FileHash -Path $artifact.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
    $hashLines.Add("$h  $($artifact.Name)")
}
Set-Content -Path (Join-Path $releaseDir 'SHA256SUMS.txt') -Value ($hashLines -join "`r`n") -Encoding utf8
Write-Output "Packaged release artifacts in $releaseDir"
