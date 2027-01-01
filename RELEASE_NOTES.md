# Aurora Player v1.0.0 — Official Release Notes

Aurora Player **v1.0.0** is the first official production release of our native C++20 Windows desktop media player.

## Highlights
- **Native Windows C++20 Architecture**: Pure Win32, Direct3D 11 (`libmpv`), Direct2D / DirectWrite, and Per-Monitor DPI v2 with zero browser, Electron, or WebView dependencies.
- **Four Complete Themes (Light & Dark Modes + Custom Cursors)**:
  - **Neo-Brutalist (Default)**: High-contrast `3px` black borders, flat offset shadows, safety yellow / acid lime / electric blue palette, plus dark mode toggle (`Theme` menu or single Light/Dark toggle across every theme).
  - **Liquid Glass (iOS 26 Inspired)**: Layered Direct2D translucency, Windows acrylic backdrop materials, specular edge highlights, ambient background aura sampling, smooth seekbar hover glow, frosted popups/menus/dialogs, and smooth fullscreen overlay fade.
  - **Restrained Skeuomorphic**: Brushed silver aluminium (Light) and deep graphite studio hardware (Dark) surfaces, recessed control wells, raised tactile keycaps, status LED indicators, chamfered fader seekbar, and a calibrated rotary volume knob with graduated LED arc and level readout.
  - **Minimal Studio**: Precision NLE-inspired light (`#F4F5F7`) and deep charcoal (`#16171B`) workspaces with thin `1px` borders, quiet monochrome iconography, slim slider tracks, and a single restrained cobalt accent.
- **Playback Engine & Video Pipeline**: `libmpv` Direct3D 11 swapchain backend with hardware decoding (`auto-safe`, `d3d11va`, `dxva2`, software fallback), HDR tone-mapping, aspect-ratio cycling (`A`), orientation rotation, deinterlacing, `spline36` scaling, and GLSL shaders.
- **YouTube, Web Streams & Live Previews**:
  - Bundled `yt-dlp.exe` webpage/playlist resolution, dual split-stream video+audio binding, proxy/User-Agent forwarding, optional **Browser cookies** (`--cookies-from-browser` for Firefox, Edge, Chrome, Brave, Opera, Vivaldi) & **Netscape `cookies.txt`** (`--cookies`) selector in `Ctrl+U` (**Open Network Stream / URL**) and **Preferences**, plus guided retry prompts when YouTube requests session cookies.
  - Hardened JSON metadata parsing (line-start object scanning, BOM stripping, Python `NaN`/`Infinity` tolerance, bounded playlist items) and clean UTF-8 / Windows-1252 output decoding.
  - **Instant Seekbar Hover Previews & Queue Thumbnails**: YouTube storyboard sprite-sheet downloading/caching and frame-accurate cell cropping, FFmpeg HTTP/local frame seeking with rapid-scrub catch-up, and WinHTTP + WIC thumbnail decoding with an in-memory FFmpeg fallback for WebP/AVIF covers and queue thumbnails.
- **Audio, Subtitles, Library & Utilities**: Rotating cover-art / geometric disc stage for all audio formats, up to `200%` Volume Boost, scroll-wheel volume, 10-band equalizer, balance, A→B repeat, audio/subtitle delay, custom Speed & Subtitle popups, SQLite media library (`winsqlite3`) with cancellable folder scanning, History, Favorites, Bookmarks, M3U/M3U8/PLS playlists, FFmpeg conversion/capture utilities, Command Palette (`Ctrl+P`), custom keybinds, per-user file associations, taskbar progress, global media keys, and tray support.

## Portable Release Contents
- Ready to run directly after extracting `AuroraPlayer-1.0.0-win64-portable.zip` (bundles `AuroraPlayer.exe`, `libmpv-2.dll`, FFmpeg runtime DLLs & `ffmpeg.exe`/`ffprobe.exe`, `yt-dlp.exe`, GLSL shaders, and notices — no separate runtime install needed).
