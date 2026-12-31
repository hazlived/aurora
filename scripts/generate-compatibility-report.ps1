param(
    [Parameter(Mandatory=$true)][string]$Ffprobe,
    [string]$Fixtures,
    [string]$Output
)
if (-not $Fixtures) { $Fixtures = Join-Path $PSScriptRoot '..\tests\fixtures\compatibility' }
if (-not $Output) { $Output = Join-Path $PSScriptRoot '..\docs\COMPATIBILITY_REPORT.md' }
$Ffprobe = (Resolve-Path $Ffprobe).Path
$Fixtures = (Resolve-Path $Fixtures).Path
$rows = [System.Collections.Generic.List[string]]::new()
$rows.Add('| Fixture | Probe result | Container | Duration | Streams |')
$rows.Add('| --- | --- | --- | ---: | --- |')
foreach ($file in (Get-ChildItem -LiteralPath $Fixtures -File | Where-Object { $_.Extension -ne '.srt' } | Sort-Object Name)) {
    $raw = & $Ffprobe -v error -show_entries 'format=format_name,duration:stream=codec_type,codec_name,width,height,avg_frame_rate,sample_rate,channels:stream_tags=language' -of json $file.FullName 2>$null
    if ($LASTEXITCODE -ne 0) {
        $rows.Add("| $($file.Name) | Rejected as malformed or truncated | n/a | n/a | n/a |")
        continue
    }
    $data = ($raw -join "`n") | ConvertFrom-Json
    $container = if ($data.format.format_name) { $data.format.format_name } else { 'unknown' }
    $duration = if ($data.format.duration) { '{0:N2}s' -f [double]$data.format.duration } else { 'unknown' }
    $streams = [System.Collections.Generic.List[string]]::new()
    foreach ($stream in $data.streams) {
        $description = "$($stream.codec_type):$($stream.codec_name)"
        if ($stream.codec_type -eq 'video') { $description += " $($stream.width)x$($stream.height) $($stream.avg_frame_rate)fps" }
        if ($stream.codec_type -eq 'audio') { $description += " $($stream.sample_rate)Hz/$($stream.channels)ch" }
        if ($stream.tags.language) { $description += " [$($stream.tags.language)]" }
        $streams.Add($description)
    }
    $rows.Add("| $($file.Name) | Parsed | $container | $duration | $($streams -join '; ') |")
}
$body = @('# Generated compatibility probe report', '', 'Fixtures use generated test patterns, tones, and subtitles. FFprobe reports the actual container and stream codecs; support is not inferred from file extensions. Playback smoke results are recorded in TESTING.md.', '', "Generated: $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss K')", '', ($rows -join "`n"), '')
Set-Content -LiteralPath $Output -Value $body -Encoding utf8
Write-Output "Wrote $Output"
