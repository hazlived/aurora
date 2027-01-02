<div align="center">

<img src="docs/images/hero-banner.svg" alt="Aurora Player — Native Windows C++20 Media Player" width="100%">

<br><br>

<a href="https://github.com/hazlived/aurora/releases/latest">
  <img src="docs/images/download-cta.svg" alt="Download Aurora Player for Windows x64 Portable" width="580">
</a>

<br>

<sub>Click above to open the latest Windows x64 release — extract the ZIP and run <code>AuroraPlayer.exe</code> immediately.</sub>

</div>

---

## <img src="docs/images/ico-download.svg" width="24" height="24" align="absmiddle" alt="Download"> Do You Need to Download `libmpv` Separately?

**No — if you download the Release ZIP, everything works out of the box.**

<img src="docs/images/distribution-diagram.svg" alt="Portable Release vs Git Clone Build Comparison" width="100%">

* **End Users (Download Release ZIP):** `AuroraPlayer-1.0.0-win64-portable.zip` already bundles `AuroraPlayer.exe`, `libmpv-2.dll`, every FFmpeg library and CLI tool (`avcodec-63.dll`, `avformat-63.dll`, `avfilter-12.dll`, `avdevice-63.dll`, `avutil-61.dll`, `swresample-7.dll`, `swscale-10.dll`, `ffmpeg.exe`, `ffprobe.exe`), `yt-dlp.exe`, and GLSL shaders. Extract and run directly—nothing else to install.
* **Developers (`git clone` Source Build):** Git tracks all C++20 source files, SDK headers, and `.lib` import libraries, while large runtime binaries (`avcodec-63.dll` at `104.46 MB` exceeds GitHub's `100 MB` file limit) are shipped via Releases. Simply copy those runtime files from the Release ZIP into `external/` before compiling.

Settings, logs, media library database (`library.db`), thumbnails, and profiles are stored cleanly under `%APPDATA%\AuroraPlayer`.

---

## <img src="docs/images/ico-play.svg" width="24" height="24" align="absmiddle" alt="Interface Preview"> Interface Showcase

<table>
  <tr>
    <td width="50%" align="center">
      <img src="docs/images/preview-video.png" alt="Aurora Player Video Playback Interface" width="100%"><br>
      <strong>VIDEO STAGE // DIRECT3D 11 + SIDEBAR DRAWER</strong><br>
      <sub>Chunky 3px black borders, metadata tags, timeline scrubber, control deck, and live thumbnails</sub>
    </td>
    <td width="50%" align="center">
      <img src="docs/images/preview-audio.png" alt="Aurora Player Rotating Audio Stage Interface" width="100%"><br>
      <strong>AUDIO STAGE // ROTATING COVER-ART &amp; DISC VIEW</strong><br>
      <sub>Dedicated rotating platter &amp; geometric disc fallback with live track metadata card</sub>
    </td>
  </tr>
</table>

---

## <img src="docs/images/ico-audio.svg" width="24" height="24" align="absmiddle" alt="Features"> Core Capabilities

<table>
  <tr>
    <td width="50%" valign="top">
      <h3><img src="docs/images/ico-play.svg" width="20" height="20" align="absmiddle" alt=""> Video &amp; Neo-Brutalist Shell</h3>
      <ul>
        <li><strong>Hardware-Accelerated Rendering:</strong> <code>libmpv</code> + Direct3D 11 swap chain with <code>auto-safe</code>, <code>d3d11va</code>, <code>dxva2</code>, and software fallback.</li>
        <li><strong>Layout Modes:</strong> Theater Mode (<code>T</code>), draggable &amp; resizable Picture-in-Picture (<code>P</code>), collapsible resizable Queue/Chapters/Library sidebar (<code>H</code>), and aspect-preserving auto-hide Fullscreen controls (<code>F</code> / <code>F11</code>).</li>
        <li><strong>Color &amp; Shaders:</strong> Aspect-ratio presets (<code>A</code>), rotation, deinterlacing, HDR tone-mapping, <code>spline36</code> scaling, brightness/contrast/hue/gamma, and custom GLSL hook shaders (<code>assets/shaders/</code>).</li>
      </ul>
    </td>
    <td width="50%" valign="top">
      <h3><img src="docs/images/ico-audio.svg" width="20" height="20" align="absmiddle" alt=""> Audio &amp; Dedicated Audio Stage</h3>
      <ul>
        <li><strong>Source-True Output:</strong> Unaltered channel mapping (<code>audio-channels=auto</code>, <code>audio-normalize-downmix=no</code>) plus up to <code>200%</code> Volume Boost and mouse scroll-wheel volume.</li>
        <li><strong>Rotating Audio Stage:</strong> Smooth circular cover-art / Neo-Brutalist geometric disc interface across all audio formats (<code>.mp3</code>, <code>.flac</code>, <code>.wav</code>, <code>.ogg</code>, <code>.opus</code>, <code>.aac</code>, <code>.m4a</code>, and more).</li>
        <li><strong>DSP &amp; Devices:</strong> 10-band equalizer (<code>lavfi</code>), L/R balance, live audio delay, WASAPI output device picker, passthrough codecs, and ReplayGain.</li>
      </ul>
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <h3><img src="docs/images/ico-link.svg" width="20" height="20" align="absmiddle" alt=""> Universal URLs &amp; Streaming</h3>
      <ul>
        <li><strong>Web Pages &amp; Playlists:</strong> Open links via <code>Ctrl+U</code>, <code>+URL</code>, CLI, or drag-and-drop (<code>youtube.com</code>, <code>youtu.be</code>, Twitch, Vimeo, SoundCloud, etc.) with bundled <code>yt-dlp.exe</code>.</li>
        <li><strong>Split DASH Sync:</strong> Automatically binds separate high-bitrate video and audio streams with exact HTTP headers, JS runtime detection, and remote cover art.</li>
        <li><strong>Direct Protocols:</strong> Instant native playback for <code>HTTP/HTTPS</code>, <code>HLS .m3u8</code>, <code>MPEG-DASH .mpd</code>, <code>RTSP</code>, <code>RTMP</code>, <code>UDP</code>, <code>TCP</code>, <code>SRT</code>, plus <code>Content-Type</code> sniffing and Windows Credential Manager auth.</li>
      </ul>
    </td>
    <td width="50%" valign="top">
      <h3><img src="docs/images/ico-sliders.svg" width="20" height="20" align="absmiddle" alt=""> Subtitles, Library &amp; Tools</h3>
      <ul>
        <li><strong>Custom Popups:</strong> Neo-Brutalist Speed slider + custom input popup, and Subtitles &amp; Styling popup (<code>CC</code>) with font, color, border, position, delay, and fuzzy auto-discovery.</li>
        <li><strong>SQLite Media Library:</strong> Background folder scanner, thumbnails, Continue Watching, History, Favorites, Bookmarks (<code>Ctrl+B</code>), and M3U/M3U8/PLS import/export.</li>
        <li><strong>Utilities &amp; OS Polish:</strong> FFmpeg remux/convert, audio extraction, desktop capture, 3x3 PNG contact sheets, snapshots (<code>F12</code>), Command Palette (<code>Ctrl+P</code>), single-instance handoff, and taskbar progress.</li>
      </ul>
    </td>
  </tr>
</table>

---

## <img src="docs/images/ico-keyboard.svg" width="24" height="24" align="absmiddle" alt="Controls"> Controls Quick Reference

| Action | Shortcut / Input | Action | Shortcut / Input |
|---|---|---|---|
| **Open File / URL** | `Ctrl+O` / `Ctrl+U` | **Fullscreen** | `F`, `F11`, or Double-click |
| **Play / Pause** | `Space` or Middle-click | **Theater Mode** | `T` |
| **Stop** | `S` | **Picture-in-Picture** | `P` |
| **Seek ±5s / ±30s** | `Left`/`Right` (`Shift+` for ±30s) | **Toggle Side Drawer** | `H` (drag left edge to resize) |
| **Frame Step** | `.` / `,` | **Cycle Aspect Ratio** | `A` |
| **Speed Step / Custom** | `[` / `]` or click `1X` | **Toggle Subtitles / Styling** | `C` or click `CC` |
| **A-B Repeat / Repeat / Shuffle** | `L` / `R` / `Ctrl+H` | **Snapshot / Bookmarks** | `F12` / `Ctrl+B` |
| **Volume Control** | Drag meter or Scroll Wheel | **Command Palette** | `Ctrl+P` |

Full details in [User Guide](docs/USER_GUIDE.md).

---

## <img src="docs/images/ico-build.svg" width="24" height="24" align="absmiddle" alt="Build"> Building from Source (Windows x64)

**Requirements:** Windows 10/11 (x64), Visual Studio 2022+ (**Desktop development with C++** + Windows 10/11 SDK), CMake 3.24+, and Ninja.

1. Download the latest `AuroraPlayer-*-win64-portable.zip` from [Releases](https://github.com/hazlived/aurora/releases/latest) and copy:
   - `*.dll` into `external/libmpv/bin/`
   - `ffmpeg.exe` &amp; `ffprobe.exe` into `external/ffmpeg/bin/`
   - `yt-dlp.exe` into `external/yt-dlp/` *(optional; Aurora also downloads it into `%LOCALAPPDATA%\AuroraPlayer\tools\` on demand)*
2. Build, test, and package:

```powershell
.\scripts\build.ps1 -Configuration Release
.\scripts\test.ps1 -Configuration Release
.\scripts\package.ps1 -Configuration Release
```

Launch directly from `.\build\windows-msvc-release\AuroraPlayer.exe`.

---

## <img src="docs/images/ico-build.svg" width="24" height="24" align="absmiddle" alt="Linux Build"> Linux Support (Debian / Ubuntu / Kali)

Aurora runs natively on **Debian 12/13**, **Ubuntu 22.04/24.04+**, **Kali Linux**, **Linux Mint**, and **Pop!\_OS** using **GTK 4 + Cairo/Pango**, `libmpv` OpenGL (`GtkGLArea` on Wayland &amp; X11), **MPRIS2** (`GDBus` media keys), and `libsecret`.

```bash
sudo apt update && sudo apt install -y \
  build-essential cmake ninja-build pkg-config debhelper devscripts dpkg-dev \
  libmpv-dev libgtk-4-dev libcairo2-dev libpango1.0-dev libepoxy-dev \
  libavformat-dev libavcodec-dev libavutil-dev libswscale-dev libswresample-dev \
  libsqlite3-dev libcurl4-openssl-dev libsecret-1-dev ffmpeg yt-dlp xvfb

chmod +x scripts/build-linux.sh scripts/test-linux.sh scripts/package-deb.sh debian/rules
./scripts/test-linux.sh Release
./scripts/package-deb.sh release/linux
sudo apt install ./release/linux/aurora-player_*.deb
```

Launch from your desktop launcher (`Aurora`) or run `aurora-player` from the terminal. Full details in [Building Guide](docs/BUILDING.md).

---

## <img src="docs/images/ico-folder.svg" width="24" height="24" align="absmiddle" alt="Structure"> Repository Layout &amp; Docs

```text
aurora/
├── assets/          # Application icon and sample mpv GLSL hook shaders
├── debian/          # Debian/Ubuntu/Kali native .deb packaging rules & control metadata
├── docker/          # Multi-distro Debian/Ubuntu/Kali verification Dockerfiles
├── docs/            # Architecture, building, licensing, testing, screenshots, and user guide
├── external/        # Bundled Windows libmpv & FFmpeg SDK headers and .lib import libraries
├── packaging/       # Portable Windows notes, Inno Setup, Linux .desktop & AppStream metainfo
├── scripts/         # Windows PowerShell & Linux bash build, test, and .deb packaging scripts
├── src/             # C++20 Win32 (D3D11) & Linux (GTK4/Cairo/OpenGL) libmpv codebase
└── tests/           # Unit/integration tests, media fixtures, and HTTP/HLS streaming tests
```

- [Architecture Overview](docs/ARCHITECTURE.md)
- [Building on Windows](docs/BUILDING.md)
- [User Guide](docs/USER_GUIDE.md)
- [Testing &amp; Verification](docs/TESTING.md)
- [Licensing &amp; Third-Party Notices](docs/LICENSING.md) | [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt)
- [Changelog](CHANGELOG.md) | [Release Notes](RELEASE_NOTES.md)
