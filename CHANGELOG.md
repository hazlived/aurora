# Changelog

## 1.0.0 — First Official Release

- Graduated to official v1.0.0 production release (`AURORA_VERSION_STRING=1.0.0`).
- Added **Liquid Glass** (Light & Dark), **Restrained Skeuomorphic** (Light & Dark), and **Minimal Studio** (Light & Dark) themes with unified Dark Mode toggle across all 4 themes and matching custom theme cursors, while keeping Neo-Brutalist Light as default.
- Added sanctioned `yt-dlp` session authentication support (**Browser cookies** `--cookies-from-browser` and Netscape `cookies.txt` `--cookies`), proxy/User-Agent forwarding, guided retry prompt when YouTube requests session verification, hardened JSON metadata parsing (`NaN`/`Infinity`, UTF-8 BOM, line-start object scan, bounded playlists), and clean UTF-8/Windows-1252 error decoding.
- Added YouTube storyboard sprite-sheet downloading/caching for instant seekbar hover previews, rapid-scrub catch-up, and Queue/audio thumbnail decoding via WinHTTP + WIC + in-memory FFmpeg fallback for WebP/AVIF artwork.

## 0.2.1 — Neo-Brutalist Shell, Rotating Audio Stage & UX Enhancements

- Added universal URL & YouTube playback (`yt-dlp.exe` bundled + auto-bootstrap fallback, auto-resolved YouTube/Twitch/Vimeo/generic web pages and playlists across `Ctrl+U`, `+URL`, CLI/Open With, and playlists, dual video+audio stream & HTTP header wiring in `libmpv`, Content-Type sniffing for direct extensionless URLs, and cover-art fetching for audio streams).
- Renamed display branding to `AURORA` and rebuilt the desktop shell in high-contrast Neo-Brutalism with custom-painted zero-flicker toolbar menus (`FILE`, `PLAY`, `AUDIO`, `SUBS`, `VIDEO`, `TOOLS`, `SIDEBAR`) featuring live inline controls (audio delay, subtitle delay, volume/boost, speed presets, A-B repeat, aspect ratio, orientation).
- Fixed audio quality (passthrough-clean `audio-channels=auto`, `audio-normalize-downmix=no`, `replaygain=no`), added up to `200%` Volume Boost toggle (`BOOST`), and enabled mouse scroll wheel volume control across the entire player stage.
- Fixed replay-after-EOF (`keep-open=yes`, `eof-reached` state handling) so finished media plays cleanly again from the beginning on Play without closing the window.
- Added fullscreen auto-hide control overlay (zero aspect-ratio change, returns on mouse movement, hides after 2.5s idle), draggable/resizable Picture-in-Picture with hideable `MAX` / Play overlay buttons, and persistent resizable sidebar visibility saved immediately.
- Added rotating circular cover-art / Neo-Brutalist geometric disc interface for all audio formats, seekbar hover preview with estimated frame number (`F#<frame>`), custom Speed & Subtitles popups, clickable elapsed/remaining timecode, and Control Deck `A->B`, `SHUF`, `RPT`, and `SNAP` buttons.

## 0.2.0 — Phases 2–15 Implementation

- Completed `MpvPlaybackEngine` with Direct3D 11 swap chain rendering, typed `MediaError` diagnostics, track/chapter/device enumeration, audio EQ & balance, subtitle styling, video adjustments, HDR tone-mapping, GLSL shader loading with safe recovery, screenshots, and OSD feedback.
- Added `MediaProber` and `VideoFrameBgra` thumbnail/contact-sheet extraction using FFmpeg `libavformat`/`libavcodec`/`libswscale` and WIC PNG encoding.
- Added `PlaylistManager` (M3U/M3U8/PLS, repeat, shuffle), `MainWindow` responsive seekbar, A-B repeat, frame stepping, mouse controls, and Dark/Light themes.
- Added `CredentialStore` (Windows Credential Manager) and isolated `YtdlpResolver` for network streams and optional website URL resolution, plus transient reconnect handling.
- Added `Database` (`winsqlite3`) with schema migrations, `LibraryScanner`, embedded sidebar browser views (Home, Library, Videos, Music, Playlists, History, Favorites), and Bookmarks.
- Added `MediaTaskRunner` for background conversion, remuxing, audio extraction, stream recording, screen capture, and 3x3 PNG contact sheets.
- Added `ProfileManager`, `PluginManager` (disabled by default with explicit trust confirmation), Command Palette (`Ctrl+P`), custom keyboard shortcuts editor, and safe property inspector.
- Added `WindowsIntegration` (single-instance handoff, per-user file associations, taskbar progress, system tray, media keys, opt-in crash minidumps), automated CTest suite (`aurora_core_tests` & `aurora_streaming_tests`), and portable/installer packaging scripts.

## 0.1.0 — Phase 1 foundation

- Added a native Windows desktop shell with dark styling, menus, sidebar, source area, and status bar.
- Added file/folder selection, command-line source handling, and drag-and-drop source identification.
- Added local settings persistence and file logging.
