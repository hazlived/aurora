# Aurora Player User Guide

## Opening Media
- **File → Open File (`Ctrl+O`)** or drag-and-drop files onto the window.
- **File → Open Folder** queues supported media files in a folder.
- **File → Open Network URL / Stream (`Ctrl+U`)** opens HTTP/HTTPS, HLS, RTSP, RTMP, UDP/TCP/SRT streams, with optional Windows Credential Manager authentication and `yt-dlp` page resolution.

## Playback & Navigation
- **Transport**: `Space` Play/Pause, `S` Stop, `Left`/`Right` ±5s, `Shift+Left`/`Shift+Right` ±30s, `.`/`,` frame step, `[`/`]` speed (or click Speed for slider/custom popup), `PgUp`/`PgDn` prev/next item, `Shift+PgUp`/`Shift+PgDn` prev/next chapter, `R` repeat, `Ctrl+H` shuffle, `L` A-B repeat, `F12` screenshot, `I` OSD stats, `Shift+I` stats dialog, `Ctrl+I` media info.
- **View & Video**: `F` / `F11` Fullscreen (`Esc` exit, overlay controls auto-hide without altering aspect ratio), `P` Picture-in-Picture, `T` Theater Mode, `H` Toggle Side Drawer (drag left edge to resize), `A` Cycle Aspect Ratio, `C` Toggle Subtitles (click `CC` for Subtitles & Styling popup).
- **Mouse & Timecode**: Double-click video for fullscreen, middle-click to play/pause, scroll wheel for volume (or over sidebar to scroll items), click the timecode display to toggle between elapsed time and remaining time.
- **Sidebar**: Switch between **QUEUE**, **CHAPS** (Chapters), and **LIB** (Library); open files, open URLs, scan folders, drag the left splitter edge to resize, or press `Ctrl+B` for Bookmarks.

## Audio, Video, Utilities & Customization
- **Audio**: Track selection, external audio, 10-band Equalizer, L/R balance, delay, output device, channel layout, passthrough, ReplayGain.
- **Subtitles**: Track selection, external subtitle loading, auto-discovery, delay, font/color/outline/position/encoding styling.
- **Video**: Hardware decoding (`auto-safe`, `d3d11va`, `dxva2`, software), scaling filters, color adjustments, crop/rotate/flip, deinterlace, HDR tone mapping, GLSL shaders (sample shaders in `assets/shaders`).
- **Tools**: Media Conversion/Remux/Audio Extraction/Recording/Capture/Contact Sheets, **Command Palette (`Ctrl+P`)**, **Profiles & Plugins**, **Property Inspector**, **Diagnostics & Logs**, and **Preferences & Shortcuts**.
