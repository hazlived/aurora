# Building on Windows

## Prerequisites

- Windows 10 or Windows 11 (x64)
- Visual Studio 2022 or newer with the **Desktop development with C++** workload and Windows 10/11 SDK
- CMake 3.24+ and Ninja

All `libmpv` and FFmpeg headers, import libraries, runtime DLLs, and `ffmpeg.exe`/`ffprobe.exe` are bundled in `external/libmpv` and `external/ffmpeg`. No developer-specific SDK paths are required.

## Build, Test, and Package

```powershell
# Build Release
.\scripts\build.ps1 -Configuration Release

# Run CTest (unit, integration, streaming) + desktop smoke playback
.\scripts\test.ps1 -Configuration Release

# Create portable ZIP, notices, release notes, checksums (and Inno Setup installer if ISCC.exe is installed)
.\scripts\package.ps1 -Configuration Release
```

Or using CMake presets directly from a Visual Studio Developer PowerShell:

```powershell
cmake --preset windows-msvc-release
cmake --build --preset windows-msvc-release
ctest --test-dir build\windows-msvc-release --output-on-failure
```

---

# Building on Linux (Debian, Ubuntu, Kali, Linux Mint, Pop!\_OS)

## Prerequisites

Install the native GTK 4, Cairo/Pango, `libmpv`, FFmpeg, SQLite, `libcurl`, and `libsecret` development packages:

```bash
sudo apt update && sudo apt install -y \
  build-essential cmake ninja-build pkg-config \
  debhelper devscripts dpkg-dev \
  libmpv-dev libgtk-4-dev libcairo2-dev libpango1.0-dev libepoxy-dev \
  libavformat-dev libavcodec-dev libavutil-dev libswscale-dev libswresample-dev \
  libsqlite3-dev libcurl4-openssl-dev libsecret-1-dev \
  ffmpeg yt-dlp xvfb
```

## Build, Test, and Package (`.deb`)

```bash
chmod +x scripts/build-linux.sh scripts/test-linux.sh scripts/package-deb.sh debian/rules

# Compile Release binary (build/linux-release/aurora-player)
./scripts/build-linux.sh Release

# Run CTest + headless smoke verification
./scripts/test-linux.sh Release

# Build native .deb package into release/linux/
./scripts/package-deb.sh release/linux
sudo apt install ./release/linux/aurora-player_*.deb
```

Settings, logs, library SQLite database (`library.db`), thumbnails, and profiles use standard XDG Base Directories (`~/.config/aurora-player`, `~/.local/share/aurora-player`, `~/.local/state/aurora-player/logs`, `~/.cache/aurora-player/thumbnails`).
