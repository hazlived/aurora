# Aurora Player

Aurora Player is a native C++20 Windows desktop media player (`AuroraPlayer.exe`) built directly on **Win32**, **Direct3D 11**, **`libmpv`**, **FFmpeg**, and **Windows SQLite (`winsqlite3`)** — with zero Electron, browser, or WebView dependencies.

---

## Download & Run (Windows x64)

1. Download **`AuroraPlayer-0.2.0-win64-portable.zip`** from the [Releases](../../releases) page.
2. *(Optional)* Verify the archive SHA-256 hash against **`SHA256SUMS.txt`**.
3. Extract the ZIP to any folder and launch **`AuroraPlayer.exe`**.

Settings, media library (`library.db`), logs, thumbnails, and profiles are stored cleanly per user under `%APPDATA%\AuroraPlayer`.

---

## Features

- **Neo-Brutalist Shell & Flexible Layouts**: High-contrast desktop interface (`AURORA`) with zero-flicker custom menus (`FILE`, `PLAY`, `AUDIO`, `SUBS`, `VIDEO`, `TOOLS`, `SIDEBAR`), resizable Queue/Chapters/Library drawer (`H`), Theater Mode (`T`), draggable & resizable Picture-in-Picture (`P`), and fullscreen auto-hide overlay controls (`F` / `F11`) that keep video aspect ratio intact.
- **Direct3D 11 Video & Shaders**: Hardware-accelerated playback via `libmpv` (`auto-safe`, `d3d11va`, `dxva2`, software fallback), HDR tone-mapping, aspect ratio cycling (`A`), rotation, deinterlacing, scaling filters (`spline36`), color adjustments, and custom GLSL hook shaders (`assets/shaders/`).
- **Audio & Rotating Audio Stage**: Dedicated rotating cover-art / geometric disc stage for all audio formats (`.mp3`, `.flac`, `.wav`, `.ogg`, `.opus`, `.aac`, `.m4a`, etc.), passthrough-clean audio (`audio-channels=auto`, `audio-normalize-downmix=no`), up to `200%` Volume Boost, mouse scroll-wheel volume control, 10-band equalizer (`lavfi`), L/R balance, audio delay, output device selection, and ReplayGain.
- **Universal URL & YouTube Playback**: Open direct streams (`HTTP/HTTPS`, `HLS .m3u8`, `MPEG-DASH .mpd`, `RTSP`, `RTMP`, `UDP`, `TCP`, `SRT`) as well as web video/audio links and playlists (`youtube.com`, `youtu.be`, Twitch, Vimeo, SoundCloud, etc.) via `Ctrl+U`, `+URL`, drag-and-drop, or CLI arguments — powered by bundled `yt-dlp.exe`, automatic split video+audio track binding, HTTP `Content-Type` sniffing, cover-art loading, and Windows Credential Manager (`wincred`) authentication.
- **Subtitles, Timeline & Playback Controls**: Custom Speed slider & preset popup, custom Subtitles & Styling popup (`CC`), external subtitle loading & fuzzy auto-discovery, subtitle delay, seekbar hover preview with estimated frame number (`F#<frame>`), clickable elapsed/remaining timecode toggle, A-B repeat (`L`), shuffle/repeat, replay after end-of-file, and PNG snapshots (`F12`).
- **Library & Media Utilities**: SQLite (`winsqlite3`) library with background folder scanning, thumbnails, search/sort, Continue Watching, History, Favorites, Bookmarks (`Ctrl+B`), M3U/M3U8/PLS playlists, FFmpeg conversion/remuxing, audio extraction, stream recording, desktop capture, and 3x3 PNG contact sheets.
- **Windows Integration**: Per-Monitor DPI v2, single-instance `WM_COPYDATA` handoff, per-user file associations (`HKCU\Software\Classes`), taskbar progress (`ITaskbarList3`), global media keys, system tray icon, Command Palette (`Ctrl+P`), custom keybinds, and opt-in crash minidumps.

---

## Quick Controls

| Action | Shortcut / Input |
|---|---|
| Open File / Network URL | `Ctrl+O` / `Ctrl+U` |
| Play / Pause / Stop | `Space` (or Middle-click) / `S` |
| Seek (`±5s` / `±30s`) | `Left` / `Right` (`Shift+Left` / `Shift+Right`) |
| Frame Step | `.` / `,` |
| Volume / Scroll Wheel | Drag volume meter or scroll wheel over stage |
| Fullscreen / Theater / PiP | `F` or `F11` (or Double-click) / `T` / `P` |
| Toggle / Resize Sidebar | `H` / Drag left splitter edge of sidebar |
| Speed / Aspect Ratio / Subtitles | `[` or `]` / `A` / `C` |
| Screenshot / Bookmarks / Command Palette | `F12` / `Ctrl+B` / `Ctrl+P` |

See [User Guide](docs/USER_GUIDE.md) for the complete control reference.

---

## Building from Source (Windows x64)

### Prerequisites

- Windows 10 or Windows 11 (x64)
- Visual Studio 2022 or newer with **Desktop development with C++** and Windows 10/11 SDK
- CMake 3.24+ and Ninja

### Runtime Dependencies Note

The repository tracks C++ sources, SDK headers, and `.lib` import libraries under `external/libmpv/` and `external/ffmpeg/`. Large runtime binaries (`avcodec-63.dll` at ~104 MB, `avformat-63.dll`, `avfilter-12.dll`, `libmpv-2.dll`, `ffmpeg.exe`, `ffprobe.exe`, `yt-dlp.exe`) exceed GitHub's 100 MB single-file limit and are distributed in the **GitHub Release portable archive** rather than committed directly to Git.

To build and run locally from a fresh clone:

1. Download the latest portable archive from [Releases](../../releases) and copy:
   - `*.dll` into `external/libmpv/bin/`
   - `ffmpeg.exe` & `ffprobe.exe` into `external/ffmpeg/bin/`
   - `yt-dlp.exe` into `external/yt-dlp/` *(optional — Aurora also auto-downloads `yt-dlp.exe` on first web URL playback if absent)*
2. Build, test, and package:

```powershell
.\scripts\build.ps1 -Configuration Release
.\scripts\test.ps1 -Configuration Release
.\scripts\package.ps1 -Configuration Release
```

Or launch directly after building:

```powershell
.\build\windows-msvc-release\AuroraPlayer.exe
```

---

## Project Layout

```text
aurora/
├── assets/          # App icon and sample mpv GLSL shaders
├── docs/            # Architecture, building, licensing, testing, and user guide
├── external/        # Bundled libmpv & FFmpeg SDK headers and import libs
├── packaging/       # Portable README and Inno Setup installer script
├── scripts/         # PowerShell build, test, smoke-playback, and packaging scripts
├── src/             # C++20 Win32 / D3D11 / libmpv / FFmpeg / SQLite implementation
└── tests/           # C++ unit/integration tests, fixtures, and HTTP/HLS test harness
```

---

## Documentation & Notices

- [Architecture Overview](docs/ARCHITECTURE.md)
- [Building on Windows](docs/BUILDING.md)
- [User Guide](docs/USER_GUIDE.md)
- [Testing & Verification](docs/TESTING.md)
- [Licensing & Third-Party Notices](docs/LICENSING.md) | [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt)
- [Changelog](CHANGELOG.md) | [Release Notes](RELEASE_NOTES.md)
