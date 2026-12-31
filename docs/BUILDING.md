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
