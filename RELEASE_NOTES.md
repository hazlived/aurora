# Aurora Player 0.2.0 Release Notes

## Highlights
- Native C++20 Windows desktop application (Win32, Direct3D 11, Per-Monitor DPI v2) with no browser, Electron, or WebView dependencies.
- Neo-Brutalist desktop UI (`AURORA`) with zero-flicker custom menus (`FILE`, `PLAY`, `AUDIO`, `SUBS`, `VIDEO`, `TOOLS`, `SIDEBAR`), resizable Queue/Chapters/Library sidebar (`H`), Theater Mode (`T`), draggable & resizable Picture-in-Picture (`P`), and fullscreen auto-hide overlay controls (`F` / `F11`) that preserve aspect ratio.
- `libmpv` Direct3D 11 rendering backend with hardware decoding (`auto-safe`, `d3d11va`, `dxva2`, software fallback), HDR tone-mapping, aspect-ratio cycling (`A`), rotation, and GLSL shaders.
- Universal URL & YouTube streaming: bundled `yt-dlp.exe`, automatic webpage/playlist extraction, dual split-stream video+audio binding, HTTP `Content-Type` sniffing, audio cover-art fetching, and Windows Credential Manager support (`http`, `https`, `hls`, `rtsp`, `rtmp`, `udp`, `tcp`, `srt`).
- Full audio & subtitle subsystems: rotating cover-art / geometric disc stage for all audio formats, passthrough-clean audio, up to `200%` Volume Boost, scroll-wheel volume, 10-band equalizer, balance, audio/subtitle delay, track switching, custom Speed & Subtitles popups, and local subtitle auto-discovery.
- SQLite media library (`winsqlite3`) with cancellable folder scanning, thumbnails, search/sort, Continue Watching, History, Favorites, Bookmarks, M3U/M3U8/PLS playlists, FFmpeg conversion/capture/contact sheets, Command Palette (`Ctrl+P`), custom keybinds, single-instance handoff, per-user file associations, taskbar progress, global media keys, and system tray integration.
