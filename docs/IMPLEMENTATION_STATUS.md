# Implementation status

## Phase 0 — Repository and environment audit
- [x] Audited toolchain (MSVC 19.50, CMake 4.2.0-rc2, Ninja 1.13.1, Windows 10 SDK 10.0.26100.0).
- [x] Bundled self-contained `external/libmpv` and matching `external/ffmpeg` headers, import libs, and tools.

## Phase 1 — Native application foundation
- [x] Win32 Per-Monitor DPI v2 entry point, Dark/Light themes, menus, collapsible sidebar, video surface, footer, settings persistence, rotating redacted logs, CLI arguments, drag-and-drop.

## Phase 2 — Playback abstraction and libmpv integration
- [x] `IPlaybackEngine`, `PlaybackController`, `MpvPlaybackEngine` (D3D11 swap chain + render API), async events, typed `MediaError`, clean shutdown.

## Phase 3 — Format compatibility and media probing
- [x] Native `MediaProber` using `libavformat`/`libavcodec`/`libswscale`, WIC PNG thumbnail extraction, compatibility fixtures, and `docs/COMPATIBILITY_REPORT.md`.

## Phase 4 — Core playback experience
- [x] Click/drag seekbar, elapsed/total time, volume/mute, speed presets, fullscreen auto-hide, frame stepping, playlist prev/next, repeat/shuffle, A-B repeat, chapter menu, mouse controls, OSD feedback, stats dialog, screenshots (`F12`), resume playback.

## Phase 5 & 6 — Audio and subtitle subsystems
- [x] Embedded/external audio & subtitle track enumeration and switching, local subtitle auto-discovery, 10-band equalizer, L/R balance, audio/subtitle delay, output device/channel layout/passthrough/ReplayGain, subtitle styling, persisted preferences.

## Phase 7 — Video rendering and image processing
- [x] Hardware decoding selection & software fallback observability (`hwdec-current`), scaling filters, brightness/contrast/saturation/gamma/hue, aspect/crop/rotate/flip, deinterlace, sharpen/denoise, HDR tone mapping, GLSL shaders with safe recovery.

## Phase 8 — Network streaming and external media
- [x] Typed `MediaSource` validation, Open URL dialog, Windows Credential Manager (`CredentialStore`), cache/proxy/UA/Referer/timeout, transient reconnect policy, isolated `YtdlpResolver`, automated local HTTP & HLS streaming test (`aurora_streaming_tests`).

## Phase 9 — Playlists and media library
- [x] SQLite `Database` (`winsqlite3`) with schema migrations, cancellable `LibraryScanner`, embedded browser views (Home/Continue Watching, Library, Videos, Music, Playlists, History, Favorites), search/sort, duplicate detection, missing-file verification, Bookmarks, M3U/M3U8/PLS import/export.

## Phase 10 — VLC-style utility features
- [x] Background `MediaTaskRunner` (MP4 transcode, MKV remux, FLAC/AAC/MP3 extraction, stream recording, `gdigrab` screen capture) with progress, cancellation, and overwrite guard; native 3x3 PNG contact sheet generator.

## Phase 11 — MPV-style customization and extensibility
- [x] `ProfileManager` (built-in & custom profiles, export/import), Command Palette (`Ctrl+P`), custom keyboard shortcuts editor, safe engine property inspector, `PluginManager` (manifest validation, disabled by default, trust prompt, isolated process execution).

## Phase 12 — Windows integration
- [x] Custom `.ico` & `.rc` version info, `app.manifest`, optional single-instance `WM_COPYDATA` handoff, per-user file associations (`HKCU`), `ITaskbarList3` progress, `WM_APPCOMMAND` media keys, system tray icon, opt-in crash minidumps, opt-in manual update check.

## Phase 13 & 14 — Reliability, diagnostics & automated testing
- [x] Structured `MediaErrorCode`, rotating redacted logs, Diagnostics & Logs viewer, `aurora_core_tests` & `aurora_streaming_tests` passing via CTest, `smoke-playback.ps1` passing.

## Phase 15 — Packaging and release
- [x] `scripts/build.ps1`, `scripts/test.ps1`, `scripts/package.ps1`, `packaging/installer/AuroraPlayer.iss`, `THIRD_PARTY_NOTICES.txt`, `docs/SBOM.json`, `RELEASE_NOTES.md`, portable ZIP & `SHA256SUMS.txt`.
- [ ] Optional: Install Inno Setup (`iscc.exe`) and provide a code-signing certificate if building `AuroraPlayer-1.0.0-win64-setup.exe` for public distribution, and rebuild `libmpv` with `-Dgpl=false` if strict LGPL redistribution is required (see [LICENSING.md](LICENSING.md)).
