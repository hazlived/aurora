# Licensing and Bundled Dependencies

See [THIRD_PARTY_NOTICES.txt](../THIRD_PARTY_NOTICES.txt) and [SBOM.json](SBOM.json) for the full component inventory.

## Summary

- **libmpv (`libmpv-2.dll`, v0.42.0-322-g19b9da241)**: Built via Media Autobuild Suite with D3D11, DXVA2, Media Foundation, and `libplacebo` v7.420.0; Lua, JavaScript, and VapourSynth disabled. Because `-Dgpl=false` was not passed when building `libmpv`, treat the bundled `libmpv-2.dll` as GPL-2.0-or-later for public redistribution unless rebuilt with LGPL-only flags.
- **FFmpeg (`av*-*.dll`, `ffmpeg.exe`, `ffprobe.exe`, N-131237-g702ee0d52)**: Built with LGPL configuration (`--disable-static --enable-shared --disable-autodetect --enable-d3d11va --enable-dxva2 --enable-mediafoundation --enable-schannel`).
- **Windows SQLite (`winsqlite3`)**: Uses Windows 10/11 system library and Windows SDK 10.0.26100.0 (Public Domain).
- **yt-dlp (`yt-dlp.exe`, Unlicense)**: Bundled alongside the portable package (and auto-downloaded into `%LOCALAPPDATA%\AuroraPlayer\tools\` if absent) to resolve web video/audio URLs.
