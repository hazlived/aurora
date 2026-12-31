param(
    [string]$Player = (Join-Path $PSScriptRoot '..\build\windows-msvc-release\AuroraPlayer.exe'),
    [string]$Fixtures = (Join-Path $PSScriptRoot '..\tests\fixtures\compatibility')
)
$Player = (Resolve-Path $Player).Path
$Fixtures = (Resolve-Path $Fixtures).Path
$native = @'
using System;
using System.Text;
using System.Runtime.InteropServices;
public static class AuroraProbe {
 [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr h, int id);
 [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowText(IntPtr h, StringBuilder text, int count);
 [DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr h, uint message, UIntPtr wparam, IntPtr lparam);
 [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint message, IntPtr wparam, IntPtr lparam);
 [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT rect);
 [DllImport("user32.dll")] public static extern int GetSystemMetrics(int index);
 [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
}
'@
Add-Type $native
function Read-Label([IntPtr]$window, [int]$id) {
    $control = [AuroraProbe]::GetDlgItem($window, $id)
    $text = [Text.StringBuilder]::new(512)
    if ($control -ne [IntPtr]::Zero) { [void][AuroraProbe]::GetWindowText($control, $text, $text.Capacity) }
    return $text.ToString()
}
function Send-Key([IntPtr]$window, [int]$key) {
    [void][AuroraProbe]::PostMessage($window, 0x0100, [IntPtr]$key, [IntPtr]::Zero)
}
$results = [System.Collections.Generic.List[object]]::new()
foreach ($fixture in @('mpeg4-aac.mp4', 'multi-stream.mkv', 'mpeg4-pcm.avi', 'audio-only.flac')) {
    $path = Join-Path $Fixtures $fixture
    $process = Start-Process -FilePath $Player -ArgumentList $path -PassThru
    try {
        for ($i = 0; $i -lt 40; $i++) {
            $process.Refresh()
            if ($process.MainWindowHandle -ne 0) { break }
            Start-Sleep -Milliseconds 100
        }
        Start-Sleep -Seconds 2
        $window = $process.MainWindowHandle
        $status = Read-Label $window 2006
        $timeBefore = Read-Label $window 2007
        if ($fixture -eq 'mpeg4-aac.mp4') {
            Send-Key $window 0x27
            Start-Sleep -Milliseconds 1200
            $seekTest = Read-Label $window 2007
            Send-Key $window 0xDD
            Start-Sleep -Milliseconds 250
            $speedTest = Read-Label $window 2006
            Send-Key $window 0x7A
            Start-Sleep -Milliseconds 250
            $full = [AuroraProbe+RECT]::new()
            [void][AuroraProbe]::GetWindowRect($window, [ref]$full)
            $fullScreen = (($full.Right - $full.Left) -ge ([AuroraProbe]::GetSystemMetrics(0) - 4))
            Send-Key $window 0x1B
            Start-Sleep -Milliseconds 250
            $results.Add([pscustomobject]@{Fixture=$fixture; Status=$status; Time=$timeBefore; SeekAfterRight=$seekTest; SpeedShortcut=$speedTest; Fullscreen=$fullScreen})
        } else {
            $results.Add([pscustomobject]@{Fixture=$fixture; Status=$status; Time=$timeBefore})
        }
    } finally {
        if (-not $process.HasExited) { $process.CloseMainWindow() | Out-Null; Start-Sleep -Milliseconds 300; if (-not $process.HasExited) { Stop-Process -Id $process.Id -Force } }
    }
}
$results | Format-Table -AutoSize

