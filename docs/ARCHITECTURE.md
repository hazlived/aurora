# Architecture

## Overview

Aurora Player uses C++20 and a layered Windows desktop architecture with zero browser or WebView components.

```text
Win32 UI (src/app, src/ui)
   │  commands / settings / view state
   ▼
Application & Playback Core (src/engine/PlaybackController, src/playlist, src/settings)
   │  IPlaybackEngine
   ▼
Engine & Media Services (MpvPlaybackEngine, MediaProber, MediaSource, MediaTaskRunner)
   │
   ├── libmpv + Direct3D 11 (playback, D3D11 swap chain, tracks, filters, GLSL shaders)
   ├── FFmpeg (libavformat/libavcodec/libswscale probing, thumbnails, ffmpeg.exe tasks)
   ├── Windows SQLite (winsqlite3 library, history, resume positions, playlists, bookmarks)
   ├── Streaming Security (CredentialStore via WinCred, isolated YtdlpResolver subprocess)
   └── Windows Integration (Per-Monitor DPI v2, HKCU associations, ITaskbarList3, Tray, DbgHelp)
```

## Threading & Ownership

- **UI & Engine Thread**: Win32 window messages, `MainWindow`, `PlaybackController`, and `mpv` client calls run on the main STA thread. `libmpv` signals wakeups and D3D11 render updates via `PostMessageW` (`WM_APP + 1`, `WM_APP + 2`) without calling GUI APIs from worker threads.
- **Background Workers**: `LibraryScanner`, `MediaTaskRunner`, and `YtdlpResolver` execute in isolated worker threads / child processes (`CreateProcessW` with quoted argument arrays, timeouts, and cancellation flags) and post results back to the UI thread via `PostMessageW`.
- **Storage & Logs**: Settings (`settings.ini`), profiles (`profiles.ini`), plugin trust (`plugins_trust.ini`), SQLite database (`library.db`), thumbnails, and rotating redacted logs (`logs/aurora.log`) live under `%APPDATA%\AuroraPlayer`.
