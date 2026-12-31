param(
    [string]$Player = (Join-Path $PSScriptRoot '..\..\build\windows-msvc-release\AuroraPlayer.exe'),
    [string]$Ffmpeg = (Join-Path $PSScriptRoot '..\..\build\windows-msvc-release\ffmpeg.exe'),
    [string]$Fixtures = (Join-Path $PSScriptRoot '..\fixtures\compatibility')
)
$ErrorActionPreference = 'Stop'
$Player = (Resolve-Path $Player).Path
$Ffmpeg = (Resolve-Path $Ffmpeg).Path
$Fixtures = (Resolve-Path $Fixtures).Path

$tempRoot = Join-Path ([IO.Path]::GetTempPath()) ("aurora-stream-test-" + [guid]::NewGuid().ToString('N').Substring(0,8))
New-Item -ItemType Directory -Force -Path $tempRoot | Out-Null

$native = @'
using System;
using System.Text;
using System.Runtime.InteropServices;
public static class AuroraStreamProbe {
 [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr h, int id);
 [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowText(IntPtr h, StringBuilder text, int count);
}
'@
Add-Type $native

function Read-Ctrl([IntPtr]$w, [int]$id) {
    $c = [AuroraStreamProbe]::GetDlgItem($w, $id)
    $sb = [Text.StringBuilder]::new(512)
    if ($c -ne [IntPtr]::Zero) { [void][AuroraStreamProbe]::GetWindowText($c, $sb, $sb.Capacity) }
    return $sb.ToString()
}

try {
    $ErrorActionPreference = 'Continue'
    & $Ffmpeg -y -i (Join-Path $Fixtures 'mpeg4-aac.mp4') -c copy -movflags +faststart (Join-Path $tempRoot 'sample.mp4') *> $null
    if ($LASTEXITCODE -ne 0) { throw "Failed to prepare faststart MP4 fixture." }
    & $Ffmpeg -y -i (Join-Path $tempRoot 'sample.mp4') -c copy -hls_time 2 -hls_list_size 0 -f hls (Join-Path $tempRoot 'stream.m3u8') *> $null
    $ffCode = $LASTEXITCODE
    $ErrorActionPreference = 'Stop'
    if ($ffCode -ne 0) { throw "Failed to generate local HLS test fixture." }

    # Pick a free TCP port and launch a tiny Python HTTP server
    $port = python -c "import socket; s=socket.socket(); s.bind(('127.0.0.1',0)); print(s.getsockname()[1]); s.close()"
    $serverProc = Start-Process -FilePath python -ArgumentList @('-m', 'http.server', $port, '--bind', '127.0.0.1', '--directory', $tempRoot) -WindowStyle Hidden -PassThru
    Start-Sleep -Milliseconds 600

    foreach ($path in @('sample.mp4', 'stream.m3u8')) {
        $url = "http://127.0.0.1:$port/$path"
        $p = Start-Process -FilePath $Player -ArgumentList $url -PassThru
        try {
            for ($i = 0; $i -lt 40; $i++) {
                $p.Refresh()
                if ($p.MainWindowHandle -ne 0) { break }
                Start-Sleep -Milliseconds 100
            }
            Start-Sleep -Seconds 2
            $status = Read-Ctrl $p.MainWindowHandle 2006
            $timeLbl = Read-Ctrl $p.MainWindowHandle 2007
            Write-Output "$url => Status='$status', Time='$timeLbl'"
            if ($status -notmatch 'Playing') {
                throw "Expected Playing state for $url, got '$status'"
            }
        } finally {
            if (-not $p.HasExited) {
                $p.CloseMainWindow() | Out-Null
                Start-Sleep -Milliseconds 300
                if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force }
            }
        }
    }
    Write-Output 'STREAMING TESTS PASSED'
} finally {
    if ($serverProc -and -not $serverProc.HasExited) { Stop-Process -Id $serverProc.Id -Force }
    Remove-Item -Path $tempRoot -Recurse -Force -ErrorAction SilentlyContinue
}
