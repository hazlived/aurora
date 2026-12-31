# Generated compatibility probe report

Fixtures use generated test patterns, tones, and subtitles. FFprobe reports the actual container and stream codecs; support is not inferred from file extensions. Playback smoke results are recorded in TESTING.md.

Generated: 2026-12-31 22:00:48 +05:30

| Fixture | Probe result | Container | Duration | Streams |
| --- | --- | --- | ---: | --- |
| audio-only.flac | Parsed | flac | 6.00s | audio:flac 44100Hz/1ch |
| audio-opus.ogg | Parsed | ogg | 4.00s | audio:opus 48000Hz/1ch |
| fixture.ass | Parsed | ass | unknown | subtitle:ass |
| fixture.vtt | Parsed | webvtt | unknown | subtitle:webvtt |
| flv-aac.flv | Parsed | flv | 4.02s | audio:aac 44100Hz/1ch; video:flv1 320x180 24/1fps |
| h264-aac.mp4 | Parsed | mov,mp4,m4a,3gp,3g2,mj2 | 4.00s | video:h264 320x180 24/1fps [und]; audio:aac 44100Hz/1ch [und] |
| mpeg2-mp2.ts | Parsed | mpegts | 4.01s | video:mpeg2video 320x180 24/1fps; audio:mp2 44100Hz/1ch |
| mpeg4-aac.mov | Parsed | mov,mp4,m4a,3gp,3g2,mj2 | 4.00s | video:mpeg4 320x180 24/1fps [und]; audio:aac 44100Hz/1ch [und] |
| mpeg4-aac.mp4 | Parsed | mov,mp4,m4a,3gp,3g2,mj2 | 12.00s | video:mpeg4 320x180 15/1fps [und]; audio:aac 44100Hz/1ch [und] |
| mpeg4-pcm.avi | Parsed | avi | 8.00s | video:mpeg4 320x180 12/1fps; audio:pcm_s16le 44100Hz/1ch |
| multi-stream.mkv | Parsed | matroska,webm | 12.02s | video:mpeg4 320x180 15/1fps; audio:aac 44100Hz/1ch [eng]; audio:aac 48000Hz/1ch [fre]; subtitle:subrip |
| truncated.mp4 | Rejected as malformed or truncated | n/a | n/a | n/a |
| unicode-тест-aurora.mp4 | Parsed | mov,mp4,m4a,3gp,3g2,mj2 | 12.00s | video:mpeg4 320x180 15/1fps [und]; audio:aac 44100Hz/1ch [und] |

