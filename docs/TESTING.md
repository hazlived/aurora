# Testing

## Automated Test Suite (CTest)

1. **`aurora_core_tests`** (`tests/unit/test_main.cpp`):
   - String formatting, URL sanitization, and credential/header redaction
   - Rotating `Logger` and `SettingsStore` round-trip persistence
   - `MediaSource` URI/path validation and rejection of unsafe/missing sources
   - `MediaProber` & WIC thumbnail PNG generation across MP4, MKV (multi-track), AVI, FLAC, OGG Opus, MPEG-TS, Unicode filename, and truncated MP4
   - Headless `MpvPlaybackEngine` playback, seek, rate, audio track switching, EQ, audio delay/balance, subtitle loading (SRT/ASS/VTT) and styling, video adjustments, shader loading & missing-shader recovery, and truncated-media error handling
   - `PlaylistManager` M3U/PLS parsing, repeat/shuffle transitions
   - `discoverLocalSubtitles` auto-discovery
   - `CredentialStore` Windows Credential Manager round-trip & `YtdlpResolver` argument quoting / error paths
   - `Database` (`winsqlite3`) migrations, library queries, favorites, history, resume, bookmarks, playlists, duplicate detection, and background `LibraryScanner`
   - `MediaTaskRunner` contact sheet generation, overwrite protection, background FFmpeg FLAC extraction, `ProfileManager`, and `PluginManager` trust gating
   - `WindowsIntegration` shortcut parser, `HACCEL` builder, `WM_COPYDATA` parsing, and repeated open/close reliability stress loop

2. **`aurora_streaming_tests`** (`tests/streaming/test_streaming.ps1`):
   - Launches a local HTTP server serving faststart MP4 and generated HLS (`.m3u8` + `.ts`) streams and verifies `AuroraPlayer.exe` reaches `Playing` state on both.

3. **`scripts/smoke-playback.ps1`**:
   - Exercises the live `AuroraPlayer.exe` GUI across MP4, MKV, AVI, and FLAC fixtures plus keyboard seek, speed shortcut, and fullscreen transitions.

## Running Tests

```powershell
.\scripts\test.ps1 -Configuration Release
```

## Notes on Interactive Desktop Testing

In headless or sandboxed sessions, desktop screen capture may not show GPU swap-chain frames; run `AuroraPlayer.exe` in an interactive Windows desktop session for final visual HDR/D3D11 inspection.
