#include "../../src/engine/mpv_playback_engine.h"
#include "../../src/engine/playback_controller.h"
#include "../../src/library/database.h"
#include "../../src/library/library_scanner.h"
#include "../../src/media/media_prober.h"
#include "../../src/media/media_source.h"
#include "../../src/playlist/playlist_manager.h"
#include "../../src/plugins/plugin_manager.h"
#include "../../src/plugins/profile_manager.h"
#include "../../src/settings/settings_store.h"
#include "../../src/streaming/credential_store.h"
#include "../../src/streaming/ytdlp_resolver.h"
#include "../../src/subtitles/subtitle_helper.h"
#include "../../src/ui/theme_tokens.h"
#include "../../src/utilities/error.h"
#include "../../src/utilities/logger.h"
#include "../../src/utilities/media_tasks.h"
#include "../../src/utilities/string_utils.h"
#ifdef _WIN32
#include "../../src/ui/theme.h"
#include "../../src/windows/windows_integration.h"
#include <windows.h>
#endif

#include <algorithm>
#include <clocale>
#include <chrono>
#include <locale>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>

namespace {

int g_failures = 0;

void expect(bool condition, const char* expr, const char* file, int line) {
    if (!condition) {
        std::cerr << "FAIL [" << file << ":" << line << "]: " << expr << "\n";
        ++g_failures;
    }
}

#define EXPECT(cond) expect(static_cast<bool>(cond), #cond, __FILE__, __LINE__)

std::filesystem::path fixturesDir() {
    return aurora::pathFromWide(AURORA_SOURCE_DIR) / "tests" / "fixtures" / "compatibility";
}

void testStringAndRedaction() {
    EXPECT(aurora::formatDuration(65.0) == L"01:05");
    EXPECT(aurora::formatDuration(3661.0) == L"1:01:01");
    EXPECT(aurora::formatBytes(1536) == L"1.50 KB");

    const std::wstring url = L"https://alice:supersecret@example.com/stream.m3u8?token=abc123&x=1";
    const std::wstring sanitized = aurora::sanitizeUrlForLog(url);
    EXPECT(sanitized.find(L"supersecret") == std::wstring::npos);
    EXPECT(sanitized.find(L"abc123") == std::wstring::npos);
    EXPECT(sanitized.find(L"example.com") != std::wstring::npos);

    const std::wstring header = L"Authorization: Bearer secret_jwt_token_value";
    EXPECT(aurora::redactSensitiveText(header).find(L"secret_jwt_token_value") == std::wstring::npos);
}

void testLoggerAndSettings() {
    const auto tempRoot = std::filesystem::temp_directory_path() / L"aurora_test_suite";
    std::error_code ec;
    std::filesystem::remove_all(tempRoot, ec);

    aurora::Logger::initialize(tempRoot / L"logs");
    aurora::Logger::setLevel(aurora::LogLevel::Debug);
    aurora::Logger::info(L"Testing secret redaction password=mysecretpass");
    const auto entries = aurora::Logger::recentEntries();
    EXPECT(!entries.empty());
    EXPECT(entries.back().find(L"mysecretpass") == std::wstring::npos);
    EXPECT(std::filesystem::exists(aurora::Logger::logFilePath(), ec));

    aurora::SettingsStore store(tempRoot / L"settings.ini");
    EXPECT(store.load().theme == aurora::ThemeMode::NeoBrutal);
    EXPECT(store.load().darkMode == false);
    EXPECT((aurora::getThemeTokenPalette(aurora::ThemeMode::NeoBrutal, false).background == aurora::ThemeRgb{242, 239, 233}));
    EXPECT((aurora::getThemeTokenPalette(aurora::ThemeMode::NeoBrutal, true).background == aurora::ThemeRgb{24, 24, 28}));
    EXPECT(aurora::allThemeModes().size() == 4);
    for (aurora::ThemeMode m : aurora::allThemeModes()) {
        const auto& lt = aurora::getThemeTokenPalette(m, false);
        const auto& dk = aurora::getThemeTokenPalette(m, true);
        EXPECT(lt.darkMode == false);
        EXPECT(dk.darkMode == true);
        EXPECT(!(lt.background == dk.background));
#ifdef _WIN32
        for (aurora::ThemeCursorKind k : {aurora::ThemeCursorKind::Arrow, aurora::ThemeCursorKind::Hand, aurora::ThemeCursorKind::SizeWE}) {
            EXPECT(aurora::getThemeCursor(m, false, 96, k) != nullptr);
            EXPECT(aurora::getThemeCursor(m, true, 96, k) != nullptr);
        }
#endif
    }

    aurora::AppSettings s;
    EXPECT(s.theme == aurora::ThemeMode::NeoBrutal);
    EXPECT(s.darkMode == false);
    s.theme = aurora::ThemeMode::LiquidGlass;
    s.darkMode = true;
    EXPECT(store.save(s));
    const auto reloadedGlass = store.load();
    EXPECT(reloadedGlass.theme == aurora::ThemeMode::LiquidGlass);
    EXPECT(reloadedGlass.darkMode == true);
    s.width = 1440;
    s.height = 900;
    s.sidebarVisible = false;
    s.theme = aurora::ThemeMode::NeoBrutal;
    s.darkMode = false;
    s.volume = 64;
    s.equalizerEnabled = true;
    s.equalizerBands[0] = 3.5;
    s.video.brightness = 12;
    s.customShortcuts.push_back({L"CommandTogglePlayback", L"Space"});
    EXPECT(store.save(s));

    const aurora::AppSettings loaded = store.load();
    EXPECT(loaded.width == 1440);
    EXPECT(loaded.height == 900);
    EXPECT(loaded.sidebarVisible == false);
    EXPECT(loaded.theme == aurora::ThemeMode::NeoBrutal);
    EXPECT(loaded.darkMode == false);
    EXPECT(loaded.volume == 64);
    EXPECT(loaded.equalizerEnabled == true);
    EXPECT(loaded.equalizerBands[0] > 3.4 && loaded.equalizerBands[0] < 3.6);
    EXPECT(loaded.video.brightness == 12);
    EXPECT(loaded.customShortcuts.size() == 1);

    std::filesystem::remove_all(tempRoot, ec);
}

void testMediaSourceParsing() {
    EXPECT(!aurora::MediaSource::parse(L"").succeeded());
    const auto js = aurora::MediaSource::parse(L"javascript:alert(1)");
    EXPECT(!js.succeeded());
    EXPECT(js.error.code == aurora::MediaErrorCode::UnsupportedProtocol);

    const auto http = aurora::MediaSource::parse(L"https://example.com/live/stream.m3u8");
    EXPECT(http.succeeded());
    EXPECT(http.value.isNetwork());
    EXPECT(http.value.kind == aurora::MediaSourceKind::DirectUrl);

    const auto directMp4 = aurora::MediaSource::parse(L"https://example.com/video/clip.mp4?token=abc");
    EXPECT(directMp4.succeeded());
    EXPECT(directMp4.value.kind == aurora::MediaSourceKind::DirectUrl);

    const auto yt = aurora::MediaSource::parse(L"https://www.youtube.com/watch?v=jNQXAC9IVRw");
    EXPECT(yt.succeeded());
    EXPECT(yt.value.isNetwork());
    EXPECT(yt.value.kind == aurora::MediaSourceKind::WebsiteUrl);

    const auto bareYt = aurora::MediaSource::parse(L"youtu.be/jNQXAC9IVRw");
    EXPECT(bareYt.succeeded());
    EXPECT(bareYt.value.location == L"https://youtu.be/jNQXAC9IVRw");
    EXPECT(bareYt.value.kind == aurora::MediaSourceKind::WebsiteUrl);

    const auto rtsp = aurora::MediaSource::parse(L"rtsp://127.0.0.1:8554/stream");
    EXPECT(rtsp.succeeded());
    EXPECT(rtsp.value.kind == aurora::MediaSourceKind::StreamProtocol);

    const auto missing = aurora::MediaSource::parse(L"C:\\nonexistent_aurora_file_12345.mp4");
    EXPECT(!missing.succeeded());
    EXPECT(missing.error.code == aurora::MediaErrorCode::FileNotFound);

    const auto localMp4 = aurora::MediaSource::parse(aurora::pathToWide(fixturesDir() / "mpeg4-aac.mp4"));
    EXPECT(localMp4.succeeded());
    EXPECT(localMp4.value.kind == aurora::MediaSourceKind::LocalFile);
}

void testMediaProberCompatibility() {
    const auto dir = fixturesDir();

    const auto mp4 = aurora::MediaProber::probe(aurora::pathToWide(dir / "mpeg4-aac.mp4"));
    EXPECT(mp4.succeeded());
    EXPECT(mp4.value.hasVideo && mp4.value.hasAudio);
    EXPECT(mp4.value.videoCodec == L"mpeg4");
    EXPECT(mp4.value.audioCodec == L"aac");
    EXPECT(mp4.value.videoWidth == 320 && mp4.value.videoHeight == 180);

    const auto mkv = aurora::MediaProber::probe(aurora::pathToWide(dir / "multi-stream.mkv"));
    EXPECT(mkv.succeeded());
    EXPECT(mkv.value.videoTrackCount == 1);
    EXPECT(mkv.value.audioTrackCount == 2);
    EXPECT(mkv.value.subtitleTrackCount == 1);

    const auto flac = aurora::MediaProber::probe(aurora::pathToWide(dir / "audio-only.flac"));
    EXPECT(flac.succeeded());
    EXPECT(!flac.value.hasVideo && flac.value.hasAudio);
    EXPECT(flac.value.audioCodec == L"flac");

    const auto avi = aurora::MediaProber::probe(aurora::pathToWide(dir / "mpeg4-pcm.avi"));
    EXPECT(avi.succeeded());
    EXPECT(avi.value.videoCodec == L"mpeg4");

    const auto ogg = aurora::MediaProber::probe(aurora::pathToWide(dir / "audio-opus.ogg"));
    EXPECT(ogg.succeeded());
    EXPECT(ogg.value.audioCodec == L"opus");

    const auto ts = aurora::MediaProber::probe(aurora::pathToWide(dir / "mpeg2-mp2.ts"));
    EXPECT(ts.succeeded());
    EXPECT(ts.value.videoCodec == L"mpeg2video");

    const auto uni = aurora::MediaProber::probe(aurora::pathToWide(dir / aurora::pathFromWide(L"unicode-тест-aurora.mp4")));
    EXPECT(uni.succeeded());
    EXPECT(uni.value.hasVideo);

    const auto truncated = aurora::MediaProber::probe(aurora::pathToWide(dir / "truncated.mp4"));
    EXPECT(!truncated.succeeded());

    // Thumbnail extraction + PNG save
    const auto frame = aurora::MediaProber::extractFrame(aurora::pathToWide(dir / "mpeg4-aac.mp4"), 0.25, true, 160);
    EXPECT(frame.succeeded());
    EXPECT(frame.value.width == 160 && frame.value.height == 90);
    const auto thumbPath = std::filesystem::temp_directory_path() / "aurora_thumb_test.png";
    const auto saved = aurora::MediaProber::savePngFromBgra(frame.value, thumbPath);
    EXPECT(saved.succeeded());
    std::error_code ec;
    EXPECT(std::filesystem::exists(thumbPath, ec));

    // Sidecar cover art extraction for spinning vinyl audio UI
    const auto artDir = std::filesystem::temp_directory_path() / "aurora_art_test";
    std::filesystem::create_directories(artDir, ec);
    const auto audioCopy = artDir / "track.flac";
    const auto coverCopy = artDir / "cover.png";
    std::filesystem::copy_file(dir / "audio-only.flac", audioCopy, std::filesystem::copy_options::overwrite_existing, ec);
    std::filesystem::copy_file(thumbPath, coverCopy, std::filesystem::copy_options::overwrite_existing, ec);
    const auto artRes = aurora::MediaProber::extractAlbumArt(aurora::pathToWide(audioCopy), 120);
    EXPECT(artRes.succeeded());
    EXPECT(artRes.value.width == 120 && artRes.value.height > 0 && !artRes.value.pixels.empty());
    std::filesystem::remove_all(artDir, ec);
    std::filesystem::remove(thumbPath, ec);
}

void testHeadlessMpvPlayback() {
    aurora::PlaybackController ctrl(std::make_unique<aurora::MpvPlaybackEngine>());
    const auto initRes = ctrl.initialize(nullptr, nullptr);
    if (!initRes.succeeded()) {
        std::wcerr << L"initRes failed: " << initRes.error.formatFull() << L"\n";
    }
    EXPECT(initRes.succeeded());
    if (!initRes.succeeded()) return;

    const auto pumpEvents = [&](int maxMs) {
        for (int elapsed = 0; elapsed < maxMs; elapsed += 25) {
            ctrl.handleEvent(aurora::PlaybackEvent::Other, aurora::StatusOk);
            if (ctrl.state() == aurora::PlaybackState::Playing ||
                ctrl.state() == aurora::PlaybackState::Error ||
                ctrl.state() == aurora::PlaybackState::Ended) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
    };

    // 1. Multi-stream MKV: check tracks, track switching, external sub, seek, rate, pause
    const auto mkvSrc = aurora::MediaSource::parse(aurora::pathToWide(fixturesDir() / "multi-stream.mkv"));
    EXPECT(mkvSrc.succeeded());
    EXPECT(ctrl.openMedia(mkvSrc.value).succeeded());
    pumpEvents(3000);
    EXPECT(ctrl.state() == aurora::PlaybackState::Playing);
    const auto info = ctrl.mediaInfo();
    EXPECT(info.videoTrackCount == 1);
    EXPECT(info.audioTrackCount == 2);
    EXPECT(info.subtitleTrackCount == 1);
    EXPECT(ctrl.seek(3.0).succeeded());
    EXPECT(ctrl.setAudioTrack(2).succeeded());
    EXPECT(ctrl.setAudioDelay(0.15).succeeded());
    EXPECT(ctrl.setAudioBalance(-0.25).succeeded());
    std::array<double, 10> eq{3.0, 2.0, 0.0, 0.0, 0.0, 0.0, 1.0, 2.0, 0.0, 0.0};
    EXPECT(ctrl.setEqualizer(eq, true).succeeded());
    EXPECT(ctrl.setEqualizer(eq, false).succeeded());
    EXPECT(ctrl.setAudioChannelLayout(L"stereo").succeeded());
    EXPECT(ctrl.setReplayGain(L"track").succeeded());
    EXPECT(ctrl.addExternalSubtitle(aurora::pathToWide(fixturesDir() / "fixture.srt")).succeeded());
    EXPECT(ctrl.addExternalSubtitle(aurora::pathToWide(fixturesDir() / "fixture.ass")).succeeded());
    EXPECT(ctrl.addExternalSubtitle(aurora::pathToWide(fixturesDir() / "fixture.vtt")).succeeded());
    EXPECT(ctrl.setSubtitleDelay(-0.2).succeeded());
    aurora::SubtitleStyle subStyle;
    subStyle.fontSize = 36;
    EXPECT(ctrl.setSubtitleStyle(subStyle).succeeded());
    EXPECT(ctrl.disableSubtitles().succeeded());

    // Phase 7: Video adjustments & shader safety
    aurora::VideoAdjustments vadj;
    vadj.brightness = 5;
    vadj.contrast = 10;
    vadj.rotateDegrees = 90;
    vadj.hwdecMode = L"no";
    EXPECT(ctrl.applyVideoAdjustments(vadj).succeeded());
    EXPECT(ctrl.currentHardwareDecoder() == L"no");
    const auto badShader = ctrl.setShaders({L"C:\\nonexistent_shader_1234.glsl"});
    EXPECT(!badShader.succeeded());
    EXPECT(badShader.error.code == aurora::MediaErrorCode::FileNotFound);
    const auto shaderPath = aurora::pathFromWide(AURORA_SOURCE_DIR) / "assets" / "shaders" / "aurora-sharpen.glsl";
    EXPECT(ctrl.setShaders({aurora::pathToWide(shaderPath)}).succeeded());
    EXPECT(ctrl.setShaders({}).succeeded());
    EXPECT(ctrl.setPlaybackRate(1.5).succeeded());
    EXPECT(ctrl.pause().succeeded());
    EXPECT(ctrl.state() == aurora::PlaybackState::Paused);
    ctrl.closeMedia();
    EXPECT(ctrl.state() == aurora::PlaybackState::Idle);

    // 2. Audio-only FLAC: check volume boost (200%) & replay-after-EOF
    const auto flacSrc = aurora::MediaSource::parse(aurora::pathToWide(fixturesDir() / "audio-only.flac"));
    EXPECT(ctrl.openMedia(flacSrc.value).succeeded());
    pumpEvents(3000);
    EXPECT(ctrl.state() == aurora::PlaybackState::Playing);
    EXPECT(!ctrl.mediaInfo().hasVideo);
    EXPECT(ctrl.setVolume(2.0).succeeded());

    const double flacDur = static_cast<double>(ctrl.mediaInfo().duration100ns) / 10000000.0;
    if (flacDur > 0.3) {
        EXPECT(ctrl.seek((std::max)(0.0, flacDur - 0.15)).succeeded());
        for (int elapsed = 0; elapsed < 2500; elapsed += 25) {
            ctrl.handleEvent(aurora::PlaybackEvent::Other, aurora::StatusOk);
            if (ctrl.state() == aurora::PlaybackState::Ended) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
        EXPECT(ctrl.state() == aurora::PlaybackState::Ended);
        EXPECT(ctrl.play().succeeded());
        for (int elapsed = 0; elapsed < 2500; elapsed += 25) {
            ctrl.handleEvent(aurora::PlaybackEvent::Other, aurora::StatusOk);
            if (ctrl.state() == aurora::PlaybackState::Playing) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
        EXPECT(ctrl.state() == aurora::PlaybackState::Playing);
    }

    // 3. Truncated / invalid media produces Error instead of crashing
    aurora::MediaSource badSrc;
    badSrc.location = aurora::pathToWide(fixturesDir() / "truncated.mp4");
    badSrc.kind = aurora::MediaSourceKind::LocalFile;
    EXPECT(ctrl.openMedia(badSrc).succeeded());
    for (int elapsed = 0; elapsed < 2500; elapsed += 25) {
        ctrl.handleEvent(aurora::PlaybackEvent::Other, aurora::StatusOk);
        if (ctrl.state() == aurora::PlaybackState::Error) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    EXPECT(ctrl.state() == aurora::PlaybackState::Error);
    EXPECT(!ctrl.lastError().ok());

    ctrl.shutdown();
}

void testPlaylistManager() {
    aurora::PlaylistManager pm;
    aurora::MediaSource s1{L"a.mp4", L"Track A", aurora::MediaSourceKind::LocalFile};
    aurora::MediaSource s2{L"b.mp4", L"Track B", aurora::MediaSourceKind::LocalFile};
    aurora::MediaSource s3{L"c.mp4", L"Track C", aurora::MediaSourceKind::LocalFile};
    pm.addItem({s1, L"Track A", 10.0});
    pm.addItem({s2, L"Track B", 20.0});
    pm.addItem({s3, L"Track C", 30.0});
    pm.setCurrentIndex(0);
    EXPECT(pm.hasNext());
    EXPECT(pm.next()->displayTitle == L"Track B");
    EXPECT(pm.next()->displayTitle == L"Track C");
    EXPECT(!pm.hasNext());
    pm.setRepeatMode(aurora::RepeatMode::All);
    EXPECT(pm.next()->displayTitle == L"Track A");
    pm.setRepeatMode(aurora::RepeatMode::One);
    EXPECT(pm.next(false)->displayTitle == L"Track A");

    const std::wstring m3u = L"#EXTM3U\n#EXTINF:12,Sample One\none.mp4\n#EXTINF:25,Sample Two\nhttps://example.com/two.mp4\n";
    const auto parsedM3u = aurora::PlaylistManager::parseM3uContent(m3u, L"C:\\Media");
    EXPECT(parsedM3u.succeeded());
    EXPECT(parsedM3u.value.size() == 2);
    EXPECT(parsedM3u.value[0].displayTitle == L"Sample One");
    EXPECT(parsedM3u.value[1].source.isNetwork());

    const std::wstring pls = L"[playlist]\nFile1=x.mp3\nTitle1=Song X\nNumberOfEntries=1\n";
    const auto parsedPls = aurora::PlaylistManager::parsePlsContent(pls, L"C:\\Media");
    EXPECT(parsedPls.succeeded() && parsedPls.value.size() == 1);
    EXPECT(parsedPls.value[0].displayTitle == L"Song X");
}

void testSubtitleDiscovery() {
    const auto tmp = std::filesystem::temp_directory_path() / L"aurora_sub_test";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::create_directories(tmp / L"Subs", ec);

    const auto media = tmp / L"movie.mp4";
    std::ofstream(media) << "stub";
    std::ofstream(tmp / L"movie.en.srt") << "1\n00:00:00,000 --> 00:00:01,000\nHi\n";
    std::ofstream(tmp / L"other.srt") << "ignore";
    std::ofstream(tmp / L"Subs" / L"eng.vtt") << "WEBVTT\n";

    const auto found = aurora::discoverLocalSubtitles(media);
    EXPECT(found.size() == 2);
    std::filesystem::remove_all(tmp, ec);
}

void testStreamingCredentialsAndResolver() {
    const std::wstring key = aurora::CredentialStore::targetKeyForUrl(L"https://media.example.com/private/video.mp4");
    EXPECT(key == L"AuroraPlayer:net:https://media.example.com");
    const auto saved = aurora::CredentialStore::save(key, {L"aurora_test_user", L"aurora_test_secret"});
#ifdef _WIN32
    EXPECT(saved.succeeded());
    const auto loaded = aurora::CredentialStore::load(key);
    EXPECT(loaded.succeeded());
    EXPECT(loaded.value.username == L"aurora_test_user");
    EXPECT(loaded.value.password == L"aurora_test_secret");
    EXPECT(aurora::CredentialStore::remove(key).succeeded());
#else
    if (saved.succeeded()) {
        const auto loaded = aurora::CredentialStore::load(key);
        EXPECT(loaded.succeeded());
        EXPECT(loaded.value.username == L"aurora_test_user");
        EXPECT(loaded.value.password == L"aurora_test_secret");
        EXPECT(aurora::CredentialStore::remove(key).succeeded());
    }
#endif

    EXPECT(aurora::YtdlpResolver::quoteWin32Arg(L"simple") == L"simple");
#ifdef _WIN32
    EXPECT(aurora::YtdlpResolver::quoteWin32Arg(L"hello world") == L"\"hello world\"");
    EXPECT(aurora::YtdlpResolver::quoteWin32Arg(L"a\"b") == L"\"a\\\"b\"");
#else
    EXPECT(aurora::YtdlpResolver::quoteWin32Arg(L"hello world") == L"'hello world'");
    EXPECT(aurora::YtdlpResolver::quoteWin32Arg(L"a\"b") == L"'a\"b'");
#endif

    const auto badUrlRes = aurora::YtdlpResolver::resolve(L"C:\\local.mp4", L"", 5);
    EXPECT(!badUrlRes.succeeded());
    EXPECT(badUrlRes.error.code == aurora::MediaErrorCode::InvalidSource);

#ifdef _WIN32
    const std::wstring nonexistentYtdlp = L"C:\\nonexistent_ytdlp_12345.exe";
#else
    const std::wstring nonexistentYtdlp = L"/tmp/aurora_nonexistent_ytdlp_12345";
#endif
    const auto missingExeRes = aurora::YtdlpResolver::resolve(L"https://example.com/watch?v=1", nonexistentYtdlp, 5);
    EXPECT(!missingExeRes.succeeded());
    EXPECT(missingExeRes.error.code == aurora::MediaErrorCode::DependencyMissing);

    // JSON parsing: split DASH video + audio (YouTube style) with headers & thumbnail
    const std::string dashJson = R"({
        "title": "Sample YouTube Video",
        "uploader": "Aurora Channel",
        "thumbnail": "https://i.ytimg.com/vi/abc/hqdefault.jpg",
        "duration": 125.5,
        "requested_formats": [
            {
                "url": "https://cdn.example.com/videoplayback?itag=137",
                "vcodec": "avc1.640028",
                "acodec": "none",
                "http_headers": {
                    "User-Agent": "Mozilla/5.0 TestAgent",
                    "Referer": "https://www.youtube.com/",
                    "X-Custom": "aurora"
                }
            },
            {
                "url": "https://cdn.example.com/videoplayback?itag=140",
                "vcodec": "none",
                "acodec": "mp4a.40.2"
            }
        ]
    })";
    const auto dashParsed = aurora::YtdlpResolver::parseJsonOutput(dashJson, L"https://www.youtube.com/watch?v=abc");
    EXPECT(dashParsed.succeeded());
    EXPECT(dashParsed.value.title == L"Sample YouTube Video");
    EXPECT(dashParsed.value.source.location == L"https://cdn.example.com/videoplayback?itag=137");
    EXPECT(dashParsed.value.source.audioLocation == L"https://cdn.example.com/videoplayback?itag=140");
    EXPECT(dashParsed.value.source.userAgent == L"Mozilla/5.0 TestAgent");
    EXPECT(dashParsed.value.source.referrer == L"https://www.youtube.com/");
    EXPECT(!dashParsed.value.source.httpHeaders.empty());
    EXPECT(!dashParsed.value.isAudioOnly);

    // JSON parsing: audio-only stream
    const std::string audioJson = R"({
        "title": "SoundCloud Track",
        "thumbnail": "https://cdn.example.com/cover.jpg",
        "vcodec": "none",
        "acodec": "opus",
        "url": "https://cdn.example.com/track.opus"
    })";
    const auto audioParsed = aurora::YtdlpResolver::parseJsonOutput(audioJson, L"https://soundcloud.com/a/b");
    EXPECT(audioParsed.succeeded());
    EXPECT(audioParsed.value.isAudioOnly);
    EXPECT(audioParsed.value.source.isAudioOnly);
    EXPECT(audioParsed.value.source.audioLocation.empty());

    // JSON parsing: multi-entry playlist
    const std::string playlistJson = R"({
        "title": "My Playlist",
        "entries": [
            {"id": "dQw4w9WgXcQ", "url": "dQw4w9WgXcQ", "ie_key": "Youtube", "title": "First Track", "duration": 212},
            {"webpage_url": "https://www.youtube.com/watch?v=jNQXAC9IVRw", "title": "Second Track", "duration": 19}
        ]
    })";
    const auto plParsed = aurora::YtdlpResolver::parseJsonOutput(playlistJson, L"https://www.youtube.com/playlist?list=PL1");
    EXPECT(plParsed.succeeded());
    EXPECT(plParsed.value.playlistEntries.size() == 2);
    EXPECT(plParsed.value.playlistEntries[0].url == L"https://www.youtube.com/watch?v=dQw4w9WgXcQ");
    EXPECT(plParsed.value.playlistEntries[1].title == L"Second Track");

    // Cookie/proxy/UA argument building and bot/DPAPI error diagnostics
    aurora::YtdlpResolveOptions browserOpts;
    browserOpts.cookiesBrowser = L"Firefox";
    browserOpts.proxyUrl = L"http://127.0.0.1:8080";
    browserOpts.userAgent = L"CustomUA/1.0";
    const auto argsBrowser = aurora::YtdlpResolver::buildResolveArgs(
        L"yt-dlp.exe", L"https://www.youtube.com/watch?v=49tQU4oochw", browserOpts);
    auto hasPair = [](const std::vector<std::wstring>& a, const wchar_t* k, const wchar_t* v) {
        for (size_t i = 0; i + 1 < a.size(); ++i) {
            if (a[i] == k && a[i + 1] == v) return true;
        }
        return false;
    };
    EXPECT(hasPair(argsBrowser, L"--cookies-from-browser", L"firefox"));
    EXPECT(hasPair(argsBrowser, L"--proxy", L"http://127.0.0.1:8080"));
    EXPECT(hasPair(argsBrowser, L"--user-agent", L"CustomUA/1.0"));

    // cookies.txt takes precedence over browser name when both set
    browserOpts.cookiesFile = L"C:\\cookies\\yt.txt";
    const auto argsFile = aurora::YtdlpResolver::buildResolveArgs(
        L"yt-dlp.exe", L"https://www.youtube.com/watch?v=49tQU4oochw", browserOpts);
    EXPECT(hasPair(argsFile, L"--cookies", L"C:\\cookies\\yt.txt"));
    EXPECT(!hasPair(argsFile, L"--cookies-from-browser", L"firefox"));

    // CP1252 apostrophe (0x92) decodes cleanly without mojibake & sets clear recovery guidance
    const std::string botRaw = "ERROR: [youtube] 49tQU4oochw: Sign in to confirm you\x92re not a bot. Use --cookies-from-browser or --cookies for the authentication.";
    const auto botErr = aurora::YtdlpResolver::classifyResolveFailure(botRaw);
    EXPECT(botErr.code == aurora::MediaErrorCode::AuthenticationFailed);
    EXPECT(botErr.userMessage.find(L"cookies") != std::wstring::npos);
    EXPECT(botErr.technicalDetails.find(L'\xFFFD') == std::wstring::npos);
    EXPECT(!botErr.suggestedAction.empty());

    const auto dpapiErr = aurora::YtdlpResolver::classifyResolveFailure("ERROR: Could not copy Chrome cookie database");
    EXPECT(dpapiErr.code == aurora::MediaErrorCode::AuthenticationFailed);
    EXPECT(dpapiErr.userMessage.find(L"cookies") != std::wstring::npos);
    EXPECT(dpapiErr.suggestedAction.find(L"Firefox") != std::wstring::npos);

    // JSON edge cases: BOM + warning line containing '{' + Python NaN/Infinity + trailing text
    const std::string trickyJson =
        "\xEF\xBB\xBF"
        "WARNING: {ignore this debug brace\n"
        "{\"title\": \"Test\\u2019s Clip\", \"aspect_ratio\": NaN, \"fps\": Infinity, "
        "\"url\": \"https://cdn.example.com/v.mp4\", \"duration\": 42}\n"
        "[download] trailing log line\n";
    const auto trickyParsed = aurora::YtdlpResolver::parseJsonOutput(trickyJson, L"https://example.com/watch");
    EXPECT(trickyParsed.succeeded());
    EXPECT(trickyParsed.value.title == L"Test\x2019s Clip");
    EXPECT(trickyParsed.value.source.location == L"https://cdn.example.com/v.mp4");

    // Storyboard sprite-sheet selection + crop helper verification
    const std::string sbJson = R"({
        "title": "Long Video",
        "duration": 1207.0,
        "thumbnail": "https://i.ytimg.com/vi/abc/hqdefault.jpg",
        "url": "https://cdn.example.com/video.mp4",
        "formats": [
            {"format_id": "sb3", "format_note": "storyboard", "width": 48, "height": 27, "rows": 10, "columns": 10,
             "fragments": [{"url": "https://i.ytimg.com/sb/abc/M0.jpg", "duration": 1207.0}]},
            {"format_id": "sb0", "format_note": "storyboard", "width": 320, "height": 180, "rows": 3, "columns": 3,
             "fragments": [{"url": "https://i.ytimg.com/sb/abc/L3/M0.jpg", "duration": 89.04},
                           {"url": "https://i.ytimg.com/sb/abc/L3/M1.jpg", "duration": 89.04}]}
        ]
    })";
    const auto sbParsed = aurora::YtdlpResolver::parseJsonOutput(sbJson, L"https://www.youtube.com/watch?v=abc");
    EXPECT(sbParsed.succeeded());
    EXPECT(sbParsed.value.source.storyboard.valid());
    EXPECT(sbParsed.value.source.storyboard.tileWidth == 320);
    EXPECT(sbParsed.value.source.storyboard.rows == 3);
    EXPECT(sbParsed.value.source.storyboard.columns == 3);
    EXPECT(sbParsed.value.source.storyboard.fragments.size() == 2);

    aurora::VideoFrameBgra sheet;
    sheet.width = 20;
    sheet.height = 10;
    sheet.pixels.resize(20 * 10 * 4, 255);
    const auto cropped = aurora::MediaProber::cropAndScaleBgra(sheet, 10, 0, 10, 10, 10);
    EXPECT(cropped.width == 10 && cropped.height == 10);
    EXPECT(cropped.pixels.size() == 10 * 10 * 4);
}

void testDatabaseAndLibraryScanner() {
    const auto tempRoot = std::filesystem::temp_directory_path() / L"aurora_db_test";
    std::error_code ec;
    std::filesystem::remove_all(tempRoot, ec);
    std::filesystem::create_directories(tempRoot, ec);

    aurora::Database db;
    EXPECT(db.open(tempRoot / L"library.db").succeeded());
    EXPECT(db.schemaVersion() == 1);

    const auto mp4Path = aurora::pathToWide(fixturesDir() / "mpeg4-aac.mp4");
    const auto info = aurora::MediaProber::probe(mp4Path);
    EXPECT(info.succeeded());
    EXPECT(db.upsertMediaItem(mp4Path, info.value).succeeded());
    EXPECT(db.setFavorite(mp4Path, true).succeeded());
    EXPECT(db.isFavorite(mp4Path));

    const auto favs = db.queryLibrary(L"", L"", L"title", true);
    EXPECT(favs.size() == 1);
    EXPECT(db.recordPlayback(mp4Path, L"mpeg4-aac", 4.5, 12.0).succeeded());
    EXPECT(db.recentHistory().size() == 1);

    EXPECT(db.saveResumePosition(mp4Path, 5.25, 12.0).succeeded());
    EXPECT(db.loadResumePosition(mp4Path) > 5.0);
    EXPECT(db.continueWatching().size() == 1);

    const auto bm = db.addBookmark(mp4Path, L"mpeg4-aac", 3.0, L"Test Bookmark");
    EXPECT(bm.succeeded());
    EXPECT(db.listBookmarks(mp4Path).size() == 1);
    EXPECT(db.removeBookmark(bm.value).succeeded());
    EXPECT(db.listBookmarks(mp4Path).empty());

    const auto plId = db.createPlaylist(L"Test Playlist");
    EXPECT(plId.succeeded());
    aurora::PlaylistItem pi;
    pi.source = {mp4Path, L"mpeg4-aac", aurora::MediaSourceKind::LocalFile};
    pi.displayTitle = L"mpeg4-aac";
    pi.durationSeconds = 12.0;
    EXPECT(db.setPlaylistItems(plId.value, {pi}).succeeded());
    EXPECT(db.getPlaylistItems(plId.value).size() == 1);

    // Background LibraryScanner over compatibility fixtures
    aurora::LibraryScanner scanner;
    std::atomic_bool done{false};
    scanner.startScan(fixturesDir(), &db, tempRoot / L"thumbs", [&](const aurora::ScanProgress& p) {
        if (p.finished) done.store(true);
    });
    for (int i = 0; i < 100 && !done.load(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    EXPECT(done.load());
    EXPECT(db.queryLibrary().size() >= 6);
    EXPECT(!db.findDuplicates().empty());  // unicode-тест-aurora.mp4 duplicates mpeg4-aac.mp4

    db.close();
    std::filesystem::remove_all(tempRoot, ec);
}

void testUtilitiesProfilesAndPlugins() {
    const auto tempRoot = std::filesystem::temp_directory_path() / L"aurora_util_test";
    std::error_code ec;
    std::filesystem::remove_all(tempRoot, ec);
    std::filesystem::create_directories(tempRoot, ec);

    // 1. Contact sheet generation
    const auto sheetPath = tempRoot / L"contact_sheet.png";
    const auto sheetRes = aurora::MediaTaskRunner::generateContactSheet(
        fixturesDir() / L"mpeg4-aac.mp4", sheetPath, 2, 2, 160, false);
    EXPECT(sheetRes.succeeded());
    EXPECT(std::filesystem::exists(sheetPath, ec));
    // Overwrite protection
    const auto dupSheet = aurora::MediaTaskRunner::generateContactSheet(
        fixturesDir() / L"mpeg4-aac.mp4", sheetPath, 2, 2, 160, false);
    EXPECT(!dupSheet.succeeded());

    // 2. FFmpeg background remux / audio extraction test
    const auto outFlac = tempRoot / L"extracted.flac";
    aurora::MediaTaskRequest req;
    req.kind = aurora::MediaTaskKind::ExtractAudioFlac;
    req.inputSource = aurora::pathToWide(fixturesDir() / "mpeg4-aac.mp4");
    req.outputPath = outFlac;
    req.expectedDurationSec = 12.0;

    aurora::MediaTaskRunner runner;
    std::atomic_bool taskDone{false};
    aurora::MediaTaskProgress finalProg;
    const auto startRes = runner.start(req, [&](const aurora::MediaTaskProgress& p) {
        if (p.finished) {
            finalProg = p;
            taskDone.store(true);
        }
    });
    EXPECT(startRes.succeeded());
    for (int i = 0; i < 120 && !taskDone.load(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    EXPECT(taskDone.load());
    if (!finalProg.error.ok()) {
        std::wcerr << L"FFmpeg task error: " << finalProg.error.formatFull() << L"\n";
    }
    EXPECT(finalProg.error.ok());
    EXPECT(std::filesystem::exists(outFlac, ec));
    const auto probedFlac = aurora::MediaProber::probe(aurora::pathToWide(outFlac));
    EXPECT(probedFlac.succeeded() && probedFlac.value.audioCodec == L"flac");

    // 3. ProfileManager
    aurora::ProfileManager profMgr(tempRoot / L"profiles.ini");
    EXPECT(profMgr.listProfiles().size() >= 4);
    aurora::PlaybackProfile custom;
    custom.name = L"NightMode";
    custom.video.brightness = -15;
    custom.video.scaleAlgorithm = L"lanczos";
    EXPECT(profMgr.saveCustomProfile(custom).succeeded());
    const auto loadedProf = profMgr.getProfile(L"NightMode");
    EXPECT(loadedProf.succeeded() && loadedProf.value.video.brightness == -15);

    // 4. PluginManager security model (disabled by default)
    const auto plugDir = tempRoot / L"plugins" / L"sample_plugin";
    std::filesystem::create_directories(plugDir, ec);
    {
        std::ofstream mf(plugDir / L"manifest.json");
        mf << "{\"name\":\"Sample Plugin\",\"version\":\"1.0.0\",\"api_version\":\"1.0\",\"entry\":\"run.bat\",\"permissions\":\"read-only\"}";
    }
    aurora::PluginManager plugMgr(tempRoot / L"plugins", tempRoot / L"trust.ini");
    const auto foundPlugs = plugMgr.discoverPlugins();
    EXPECT(foundPlugs.size() == 1);
    EXPECT(!foundPlugs[0].enabled && !foundPlugs[0].trusted);
    // Cannot enable without explicit user trust confirmation
    EXPECT(!plugMgr.setPluginEnabled(L"sample_plugin", true, false).succeeded());
    EXPECT(plugMgr.setPluginEnabled(L"sample_plugin", true, true).succeeded());
    EXPECT(plugMgr.discoverPlugins()[0].enabled);

    std::filesystem::remove_all(tempRoot, ec);
}

void testPlatformIntegrationAndReliabilityStress() {
#ifdef _WIN32
    ACCEL a{};
    EXPECT(aurora::WindowsIntegration::parseShortcutString(L"Ctrl+Shift+P", a, 42));
    EXPECT((a.fVirt & FCONTROL) && (a.fVirt & FSHIFT) && a.key == 'P' && a.cmd == 42);
    EXPECT(aurora::WindowsIntegration::parseShortcutString(L"Space", a, 43));
    EXPECT(a.key == VK_SPACE);
    EXPECT(!aurora::WindowsIntegration::parseShortcutString(L"NotAValidKeyNameXYZ", a, 44));

    HACCEL table = aurora::WindowsIntegration::buildAcceleratorTable({});
    EXPECT(table != nullptr);
    if (table) {
        const int count = CopyAcceleratorTableW(table, nullptr, 0);
        std::vector<ACCEL> entries(static_cast<size_t>(count));
        CopyAcceleratorTableW(table, entries.data(), count);
        auto findCmd = [&](WORD key, BYTE modMask) -> WORD {
            for (const auto& e : entries) {
                if (e.key == key && (e.fVirt & (FCONTROL | FSHIFT | FALT)) == modMask) return e.cmd;
            }
            return 0;
        };
        EXPECT(findCmd('F', 0) == 3010);         // CommandFullscreen
        EXPECT(findCmd(VK_F11, 0) == 3010);      // CommandFullscreen
        EXPECT(findCmd('U', FCONTROL) == 3042);  // CommandOpenUrl
        EXPECT(findCmd('B', FCONTROL) == 3043);  // CommandBookmarks
        EXPECT(findCmd('P', FCONTROL) == 3045);  // CommandPalette
        EXPECT(findCmd('P', 0) == 3051);         // CommandTogglePip
        EXPECT(findCmd('T', 0) == 3052);         // CommandToggleTheater
        EXPECT(findCmd('H', 0) == 3053);         // CommandToggleDrawer
        EXPECT(findCmd('C', 0) == 3054);         // CommandToggleSubtitles
        EXPECT(findCmd('A', 0) == 3056);         // CommandCycleAspectRatio
        DestroyAcceleratorTable(table);
    }

    const std::wstring joined = L"C:\\a.mp4\nC:\\b.mkv";
    COPYDATASTRUCT cds{};
    cds.dwData = aurora::AuroraCopyDataSourcesTag;
    cds.cbData = static_cast<DWORD>((joined.size() + 1) * sizeof(wchar_t));
    cds.lpData = const_cast<wchar_t*>(joined.c_str());
    const auto parsedHandoff = aurora::WindowsIntegration::parseHandoffCopyData(&cds);
    EXPECT(parsedHandoff.size() == 2 && parsedHandoff[1] == L"C:\\b.mkv");
#endif

    // Repeated open/close/seek reliability stress loop
    aurora::PlaybackController ctrl(std::make_unique<aurora::MpvPlaybackEngine>());
    EXPECT(ctrl.initialize(nullptr, nullptr).succeeded());
    const auto mp4 = aurora::MediaSource::parse(aurora::pathToWide(fixturesDir() / "mpeg4-aac.mp4")).value;
    const auto mkv = aurora::MediaSource::parse(aurora::pathToWide(fixturesDir() / "multi-stream.mkv")).value;
    for (int iter = 0; iter < 5; ++iter) {
        EXPECT(ctrl.openMedia(iter % 2 == 0 ? mp4 : mkv).succeeded());
        for (int ms = 0; ms < 1500; ms += 25) {
            ctrl.handleEvent(aurora::PlaybackEvent::Other, aurora::StatusOk);
            if (ctrl.state() == aurora::PlaybackState::Playing) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
        EXPECT(ctrl.state() == aurora::PlaybackState::Playing);
        ctrl.seek(1.5);
        ctrl.closeMedia();
        EXPECT(ctrl.state() == aurora::PlaybackState::Idle);
    }
    ctrl.shutdown();
}

}  // namespace

int main() {
#ifndef _WIN32
    if (!std::setlocale(LC_CTYPE, "C.UTF-8")) {
        if (!std::setlocale(LC_CTYPE, "en_US.UTF-8")) {
            std::setlocale(LC_CTYPE, "");
        }
    }
    try {
        std::locale::global(std::locale(std::locale::classic(), "C.UTF-8", std::locale::ctype));
    } catch (...) {
        try {
            std::locale::global(std::locale(std::locale::classic(), "", std::locale::ctype));
        } catch (...) {}
    }
#endif
    std::setlocale(LC_NUMERIC, "C");
#ifdef _WIN32
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
#endif
    testStringAndRedaction();
    testLoggerAndSettings();
    testMediaSourceParsing();
    testMediaProberCompatibility();
    testHeadlessMpvPlayback();
    testPlaylistManager();
    testSubtitleDiscovery();
    testStreamingCredentialsAndResolver();
    testDatabaseAndLibraryScanner();
    testUtilitiesProfilesAndPlugins();
    testPlatformIntegrationAndReliabilityStress();
#ifdef _WIN32
    CoUninitialize();
#endif
    if (g_failures == 0) {
        std::cout << "ALL TESTS PASSED\n";
        return 0;
    }
    std::cerr << g_failures << " test(s) failed.\n";
    return 1;
}
