# Decisions

## D-001: Use Win32 for the native shell

The specification prefers Qt 6 Widgets, but the audited machine has MSVC, CMake, Ninja, and Windows SDK without a Qt SDK. Native Win32 + Common Controls v6 + Per-Monitor DPI v2 keeps `AuroraPlayer.exe` self-contained and buildable with no external UI SDK prerequisites.

## D-002: Controlled single-instance or multi-instance mode

Multi-instance remains the default, with optional single-instance mode (`WM_COPYDATA` + `Local\AuroraPlayerSingleInstance` mutex) configurable in Preferences.

## D-003: Bundle matching FFmpeg headers/libs and Windows SQLite

Matching FFmpeg headers, MSVC import libraries, `ffmpeg.exe`, and `ffprobe.exe` are bundled under `external/ffmpeg/` matching the `av*-*.dll` already in `external/libmpv/bin/`. Persistent library storage uses Windows 10/11 built-in `winsqlite3` (`<winsqlite/winsqlite3.h>` and `winsqlite3.lib`) to avoid external database binary redistribution.

## D-004: Isolate all playback behind `IPlaybackEngine`

UI and application code communicate only through `PlaybackController` and `IPlaybackEngine`. Legacy uncompiled Phase 1 `MfPlaybackEngine` files were removed from the tree; `MpvPlaybackEngine` is the sole compiled backend.

## D-005: Security-by-default for credentials, resolvers, and plugins

- Network credentials are stored exclusively via Windows Credential Manager (`CredWriteW`/`CredReadW`), never in plaintext INI/SQLite files.
- `Logger` redacts URL userinfo and common credential/token/cookie headers before writing to disk.
- External `yt-dlp`, `ffmpeg`, and plugins execute via `CreateProcessW` with quoted argument arrays (no shell interpolation), explicit timeouts, and cancellation. Plugins are disabled by default until explicitly trusted by the user.
