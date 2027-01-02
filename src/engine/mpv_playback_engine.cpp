#include "mpv_playback_engine.h"
#include "../utilities/logger.h"
#include "../utilities/string_utils.h"

#ifdef _WIN32
#include <mpv/render_d3d11.h>
#else
#include <mpv/render_gl.h>
#endif
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <set>
#include <sstream>

namespace aurora {
namespace {

#ifdef _WIN32
constexpr UINT WakeupMessage = WM_APP + 1;
constexpr UINT RenderMessage = WM_APP + 2;
#endif
constexpr PlatformStatus StatusInvalidArg = static_cast<PlatformStatus>(0x80070057);
constexpr PlatformStatus StatusOutOfMemory = static_cast<PlatformStatus>(0x8007000E);
constexpr PlatformStatus StatusUnexpected = static_cast<PlatformStatus>(0x8000FFFF);

#ifndef _WIN32
struct GlLoaderBox {
    std::function<void*(const char*)> fn;
};
void* mpvGlGetProc(void* ctx, const char* name) {
    auto* box = static_cast<GlLoaderBox*>(ctx);
    return (box && box->fn && name) ? box->fn(name) : nullptr;
}
#endif

std::wstring stringProperty(mpv_handle* player, const char* name) {
    if (!player) return {};
    char* value = mpv_get_property_string(player, name);
    if (!value) return {};
    std::wstring result = fromUtf8(value);
    mpv_free(value);
    return result;
}

int intProperty(mpv_handle* player, const char* name) {
    if (!player) return 0;
    int64_t value = 0;
    return mpv_get_property(player, name, MPV_FORMAT_INT64, &value) >= 0
        ? static_cast<int>((std::clamp<int64_t>)(value, 0, 1000000))
        : 0;
}

int64_t int64Property(mpv_handle* player, const char* name) {
    if (!player) return 0;
    int64_t value = 0;
    return mpv_get_property(player, name, MPV_FORMAT_INT64, &value) >= 0 ? value : 0;
}

double doubleProperty(mpv_handle* player, const char* name) {
    if (!player) return 0.0;
    double value = 0.0;
    return mpv_get_property(player, name, MPV_FORMAT_DOUBLE, &value) >= 0 && std::isfinite(value) ? value : 0.0;
}

std::string mapGetString(const mpv_node& mapNode, const char* key) {
    if (mapNode.format != MPV_FORMAT_NODE_MAP || !mapNode.u.list) return {};
    for (int i = 0; i < mapNode.u.list->num; ++i) {
        if (mapNode.u.list->keys[i] && std::strcmp(mapNode.u.list->keys[i], key) == 0) {
            const mpv_node& v = mapNode.u.list->values[i];
            if (v.format == MPV_FORMAT_STRING && v.u.string) return v.u.string;
            return {};
        }
    }
    return {};
}

int64_t mapGetInt64(const mpv_node& mapNode, const char* key, int64_t fallback = 0) {
    if (mapNode.format != MPV_FORMAT_NODE_MAP || !mapNode.u.list) return fallback;
    for (int i = 0; i < mapNode.u.list->num; ++i) {
        if (mapNode.u.list->keys[i] && std::strcmp(mapNode.u.list->keys[i], key) == 0) {
            const mpv_node& v = mapNode.u.list->values[i];
            if (v.format == MPV_FORMAT_INT64) return v.u.int64;
            return fallback;
        }
    }
    return fallback;
}

double mapGetDouble(const mpv_node& mapNode, const char* key, double fallback = 0.0) {
    if (mapNode.format != MPV_FORMAT_NODE_MAP || !mapNode.u.list) return fallback;
    for (int i = 0; i < mapNode.u.list->num; ++i) {
        if (mapNode.u.list->keys[i] && std::strcmp(mapNode.u.list->keys[i], key) == 0) {
            const mpv_node& v = mapNode.u.list->values[i];
            if (v.format == MPV_FORMAT_DOUBLE) return v.u.double_;
            if (v.format == MPV_FORMAT_INT64) return static_cast<double>(v.u.int64);
            return fallback;
        }
    }
    return fallback;
}

bool mapGetBool(const mpv_node& mapNode, const char* key, bool fallback = false) {
    if (mapNode.format != MPV_FORMAT_NODE_MAP || !mapNode.u.list) return fallback;
    for (int i = 0; i < mapNode.u.list->num; ++i) {
        if (mapNode.u.list->keys[i] && std::strcmp(mapNode.u.list->keys[i], key) == 0) {
            const mpv_node& v = mapNode.u.list->values[i];
            if (v.format == MPV_FORMAT_FLAG) return v.u.flag != 0;
            return fallback;
        }
    }
    return fallback;
}

bool isSafeExposedProperty(const std::string& name) {
    static const std::set<std::string> allowed = {
        "pause", "volume", "mute", "speed", "sub-delay", "audio-delay", "hwdec",
        "deinterlace", "brightness", "contrast", "saturation", "gamma", "hue",
        "video-aspect-override", "video-rotate", "scale", "cscale", "dscale",
        "tone-mapping", "target-trc", "target-prim", "glsl-shaders", "sub-pos",
        "sub-font-size", "sub-font", "sub-color", "audio-channels", "replaygain",
        "cache-secs", "demuxer-max-bytes", "aid", "sid", "vid", "keep-open"
    };
    return allowed.find(name) != allowed.end();
}

std::string formatColorArgbToMpv(const std::wstring& hex) {
    std::string s = toUtf8(hex);
    if (!s.empty() && s[0] != '#') s = "#" + s;
    if (s.size() == 7 || s.size() == 9) return s;
    return "#FFFFFFFF";
}

}  // namespace

MpvPlaybackEngine::~MpvPlaybackEngine() { shutdown(); }

PlaybackResult MpvPlaybackEngine::initialize(void* videoWindow, void* eventWindow) {
    EngineRenderHost h;
    h.nativeVideoWindow = videoWindow;
    h.nativeEventWindow = eventWindow;
#ifndef _WIN32
    h.useOpenGl = (videoWindow != nullptr || eventWindow != nullptr);
#endif
    return initializeHost(h);
}

PlaybackResult MpvPlaybackEngine::initializeHost(const EngineRenderHost& host) {
    if (player_) return PlaybackResult::success();
    host_ = host;
#ifdef _WIN32
    videoWindow_ = static_cast<HWND>(host_.nativeVideoWindow);
    eventWindow_ = static_cast<HWND>(host_.nativeEventWindow);
    headlessMode_ = (videoWindow_ == nullptr);

    if (!headlessMode_) {
        PlaybackResult deviceResult = createD3DDevice();
        if (!deviceResult.succeeded()) return deviceResult;
        PlaybackResult swapResult = createSwapChain();
        if (!swapResult.succeeded()) {
            releaseVideoResources();
            return swapResult;
        }
    }
#else
    headlessMode_ = (!host_.useOpenGl && host_.nativeVideoWindow == nullptr);
#endif

    player_ = mpv_create();
    if (!player_) {
        releaseVideoResources();
        return PlaybackResult::failure(makeError(
            MediaErrorCode::RendererFailure,
            L"libmpv could not create a playback instance.",
            L"mpv_create() returned null.",
            {},
            StatusOutOfMemory));
    }

    const char* voValue = headlessMode_ ? "null" : "libmpv";
#ifdef _WIN32
    const char* aoValue = headlessMode_ ? "null" : "wasapi";
#else
    const char* aoValue = headlessMode_ ? "null" : "pipewire,pulse,alsa";
#endif
    const struct {
        const char* name;
        const char* value;
    } options[] = {
        {"config", "no"},
        {"terminal", "no"},
        {"msg-level", "all=warn"},
        {"vo", voValue},
        {"ao", aoValue},
        {"hwdec", "auto-safe"},
        {"keep-open", "yes"},
        {"keep-open-pause", "yes"},
        {"audio-channels", "auto"},
        {"audio-buffer", "0.2"},
        {"audio-normalize-downmix", "no"},
        {"audio-pitch-correction", "yes"},
        {"volume-max", "200"},
        {"replaygain", "no"},
        {"osd-level", "1"},
        {"osd-duration", "2000"},
        {"sub-auto", "fuzzy"},
        {"screenshot-format", "png"},
        {"cache", "auto"},
        {"demuxer-seekable-cache", "yes"}
    };
    for (const auto& option : options) {
        const int code = mpv_set_option_string(player_, option.name, option.value);
        if (code < 0 && std::strcmp(option.name, "ao") != 0) {
            MediaError err = mapMpvError(code, L"Option " + fromUtf8(option.name));
            shutdown();
            return PlaybackResult::failure(std::move(err));
        }
    }

    const int initCode = mpv_initialize(player_);
    if (initCode < 0) {
        MediaError err = mapMpvError(initCode, L"mpv_initialize");
        shutdown();
        return PlaybackResult::failure(std::move(err));
    }

    mpv_request_log_messages(player_, "warn");

#ifdef _WIN32
    if (!headlessMode_) {
        char api[] = MPV_RENDER_API_TYPE_D3D11;
        mpv_d3d11_init_params d3dParams{device_.Get()};
        mpv_render_param params[] = {
            {MPV_RENDER_PARAM_API_TYPE, api},
            {MPV_RENDER_PARAM_D3D11_INIT_PARAMS, &d3dParams},
            {MPV_RENDER_PARAM_INVALID, nullptr}
        };
        const int renderCode = mpv_render_context_create(&renderContext_, player_, params);
        if (renderCode < 0) {
            MediaError err = mapMpvError(renderCode, L"mpv_render_context_create (D3D11)");
            shutdown();
            return PlaybackResult::failure(std::move(err));
        }
        mpv_render_context_set_update_callback(renderContext_, &MpvPlaybackEngine::onRenderUpdate, this);
    }

    if (eventWindow_ || host_.onWakeupCallback) {
        mpv_set_wakeup_callback(player_, &MpvPlaybackEngine::onWakeup, this);
    }
#else
    if (host_.onWakeupCallback) {
        mpv_set_wakeup_callback(player_, &MpvPlaybackEngine::onWakeup, this);
    }
#endif
    mpv_observe_property(player_, 1, "pause", MPV_FORMAT_FLAG);
    mpv_observe_property(player_, 2, "paused-for-cache", MPV_FORMAT_FLAG);
    mpv_observe_property(player_, 3, "track-list/count", MPV_FORMAT_INT64);
    mpv_observe_property(player_, 4, "eof-reached", MPV_FORMAT_FLAG);
    state_ = PlaybackState::Idle;
    return PlaybackResult::success();
}

PlaybackResult MpvPlaybackEngine::initializeOpenGl(const std::function<void*(const char*)>& getProcAddress) {
#ifdef _WIN32
    (void)getProcAddress;
    return PlaybackResult::success();
#else
    if (!player_) {
        return PlaybackResult::failure(makeError(MediaErrorCode::InvalidSource, L"Playback engine is not initialized.", {}, {}, StatusUnexpected));
    }
    if (renderContext_) return PlaybackResult::success();
    GlLoaderBox box{getProcAddress};
    mpv_opengl_init_params glParams{mpvGlGetProc, &box};
    mpv_render_param params[] = {
        {MPV_RENDER_PARAM_API_TYPE, const_cast<char*>(MPV_RENDER_API_TYPE_OPENGL)},
        {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &glParams},
        {MPV_RENDER_PARAM_INVALID, nullptr}
    };
    const int rc = mpv_render_context_create(&renderContext_, player_, params);
    if (rc < 0) {
        return PlaybackResult::failure(mapMpvError(rc, L"mpv_render_context_create (OpenGL)"));
    }
    mpv_render_context_set_update_callback(renderContext_, &MpvPlaybackEngine::onRenderUpdate, this);
    return PlaybackResult::success();
#endif
}

void MpvPlaybackEngine::releaseOpenGl() {
#ifndef _WIN32
    if (renderContext_) {
        mpv_render_context_set_update_callback(renderContext_, nullptr, nullptr);
        mpv_render_context_free(renderContext_);
        renderContext_ = nullptr;
    }
#endif
}

PlaybackResult MpvPlaybackEngine::renderOpenGlFrame(int fboId, int width, int height, bool flipY) {
#ifdef _WIN32
    (void)fboId; (void)width; (void)height; (void)flipY;
    return PlaybackResult::success();
#else
    renderPending_.store(false);
    if (!renderContext_ || width <= 0 || height <= 0) return PlaybackResult::success();
    mpv_render_context_update(renderContext_);
    mpv_opengl_fbo fbo{fboId, width, height, 0};
    int flip = flipY ? 1 : 0;
    mpv_render_param params[] = {
        {MPV_RENDER_PARAM_OPENGL_FBO, &fbo},
        {MPV_RENDER_PARAM_FLIP_Y, &flip},
        {MPV_RENDER_PARAM_INVALID, nullptr}
    };
    const int rc = mpv_render_context_render(renderContext_, params);
    if (rc < 0) {
        return PlaybackResult::failure(mapMpvError(rc, L"mpv_render_context_render (OpenGL)"));
    }
    return PlaybackResult::success();
#endif
}

#ifdef _WIN32
PlaybackResult MpvPlaybackEngine::createD3DDevice() {
    const D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0
    };
    D3D_FEATURE_LEVEL obtained{};
    HRESULT hr = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
        &device_, &obtained, &deviceContext_);
    if (hr == E_INVALIDARG) {
        hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels + 1, ARRAYSIZE(levels) - 1,
            D3D11_SDK_VERSION, &device_, &obtained, &deviceContext_);
    }
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_WARP, nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels + 1, ARRAYSIZE(levels) - 1,
            D3D11_SDK_VERSION, &device_, &obtained, &deviceContext_);
    }
    if (FAILED(hr)) {
        return PlaybackResult::failure(makeError(
            MediaErrorCode::RendererFailure,
            L"Direct3D 11 could not create a rendering device.",
            L"D3D11CreateDevice failed.",
            L"Update graphics drivers or restart the application.",
            hr));
    }
    return PlaybackResult::success();
}

PlaybackResult MpvPlaybackEngine::createSwapChain() {
    RECT rect{};
    GetClientRect(videoWindow_, &rect);
    surfaceWidth_ = static_cast<UINT>((std::max)(1L, rect.right - rect.left));
    surfaceHeight_ = static_cast<UINT>((std::max)(1L, rect.bottom - rect.top));

    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
    HRESULT hr = device_.As(&dxgiDevice);
    if (FAILED(hr)) {
        return PlaybackResult::failure(makeError(MediaErrorCode::RendererFailure, L"Direct3D 11 did not provide a DXGI device.", {}, {}, hr));
    }
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    hr = dxgiDevice->GetAdapter(&adapter);
    if (FAILED(hr)) {
        return PlaybackResult::failure(makeError(MediaErrorCode::RendererFailure, L"Direct3D 11 did not provide a graphics adapter.", {}, {}, hr));
    }
    Microsoft::WRL::ComPtr<IDXGIFactory2> factory;
    hr = adapter->GetParent(IID_PPV_ARGS(&factory));
    if (FAILED(hr)) {
        return PlaybackResult::failure(makeError(MediaErrorCode::RendererFailure, L"Direct3D 11 could not access the DXGI factory.", {}, {}, hr));
    }

    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = surfaceWidth_;
    desc.Height = surfaceHeight_;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    hr = factory->CreateSwapChainForHwnd(device_.Get(), videoWindow_, &desc, nullptr, nullptr, &swapChain_);
    if (FAILED(hr)) {
        return PlaybackResult::failure(makeError(MediaErrorCode::RendererFailure, L"Direct3D 11 could not attach the swap chain to the video surface.", {}, {}, hr));
    }
    factory->MakeWindowAssociation(videoWindow_, DXGI_MWA_NO_ALT_ENTER);
    return PlaybackResult::success();
}

PlaybackResult MpvPlaybackEngine::resizeSwapChain(UINT width, UINT height) {
    if (!swapChain_ || width == 0 || height == 0) return PlaybackResult::success();
    if (width == surfaceWidth_ && height == surfaceHeight_) return PlaybackResult::success();
    const HRESULT hr = swapChain_->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0);
    if (SUCCEEDED(hr)) {
        surfaceWidth_ = width;
        surfaceHeight_ = height;
        return PlaybackResult::success();
    }
    return PlaybackResult::failure(makeError(MediaErrorCode::RendererFailure, L"The video surface could not be resized.", {}, {}, hr));
}
#endif

PlaybackResult MpvPlaybackEngine::runCommand(const char** args, const wchar_t* userMessage) {
    if (!player_) {
        return PlaybackResult::failure(makeError(MediaErrorCode::InvalidSource, L"Playback engine is not initialized.", {}, {}, StatusUnexpected));
    }
    const int code = headlessMode_ ? mpv_command(player_, args) : mpv_command_async(player_, 0, args);
    if (code < 0) {
        MediaError err = mapMpvError(code, userMessage ? userMessage : L"mpv_command", recentMpvLogs());
        if (userMessage && *userMessage) err.userMessage = userMessage;
        return PlaybackResult::failure(std::move(err));
    }
    return PlaybackResult::success();
}

PlaybackResult MpvPlaybackEngine::setPropertyStr(const char* name, const std::string& value, const wchar_t* userMessage) {
    if (!player_) {
        return PlaybackResult::failure(makeError(MediaErrorCode::InvalidSource, L"Playback engine is not initialized.", {}, {}, StatusUnexpected));
    }
    int code = 0;
    if (headlessMode_) {
        code = mpv_set_property_string(player_, name, value.c_str());
    } else {
        const char* cstr = value.c_str();
        code = mpv_set_property_async(player_, 0, name, MPV_FORMAT_STRING, const_cast<char**>(&cstr));
    }
    if (code < 0) {
        MediaError err = mapMpvError(code, fromUtf8(name) + L"=" + fromUtf8(value), recentMpvLogs());
        if (userMessage && *userMessage) err.userMessage = userMessage;
        return PlaybackResult::failure(std::move(err));
    }
    return PlaybackResult::success();
}

PlaybackResult MpvPlaybackEngine::setPropertyStringList(const char* name, const std::vector<std::string>& items) {
    if (!player_) {
        return PlaybackResult::failure(makeError(MediaErrorCode::InvalidSource, L"Playback engine is not initialized.", {}, {}, StatusUnexpected));
    }
    std::vector<mpv_node> nodes;
    nodes.reserve(items.size());
    for (const auto& s : items) {
        mpv_node n{};
        n.format = MPV_FORMAT_STRING;
        n.u.string = const_cast<char*>(s.c_str());
        nodes.push_back(n);
    }
    mpv_node_list list{};
    list.num = static_cast<int>(nodes.size());
    list.values = nodes.empty() ? nullptr : nodes.data();

    mpv_node root{};
    root.format = MPV_FORMAT_NODE_ARRAY;
    root.u.list = &list;

    const int code = headlessMode_
        ? mpv_set_property(player_, name, MPV_FORMAT_NODE, &root)
        : mpv_set_property_async(player_, 0, name, MPV_FORMAT_NODE, &root);
    if (code < 0) {
        return PlaybackResult::failure(mapMpvError(code, fromUtf8(name), recentMpvLogs()));
    }
    return PlaybackResult::success();
}

PlaybackResult MpvPlaybackEngine::openMedia(const MediaSource& source) {
    if (!player_) {
        return PlaybackResult::failure(makeError(MediaErrorCode::RendererFailure, L"The playback engine is not initialized."));
    }
    if (source.location.empty()) {
        return PlaybackResult::failure(makeError(MediaErrorCode::InvalidSource, L"No media source was selected."));
    }

    const std::string utf8 = toUtf8(source.location);
    if (utf8.empty()) {
        return PlaybackResult::failure(makeError(MediaErrorCode::InvalidSource, L"The media path could not be converted to UTF-8."));
    }

    // Apply or clear companion external audio track (used by YouTube/DASH split streams)
    if (!source.audioLocation.empty()) {
        const std::string audioUtf8 = toUtf8(source.audioLocation);
        if (!audioUtf8.empty()) setPropertyStringList("audio-files", {audioUtf8});
    } else {
        setPropertyStringList("audio-files", {});
    }

    // Apply or clear network options & headers so state never leaks across sources
    if (source.isNetwork()) {
        configureNetwork(source.networkCacheMs, 20, source.proxy, source.userAgent, source.referrer);
        std::vector<std::string> hdrs;
        hdrs.reserve(source.httpHeaders.size());
        for (const auto& h : source.httpHeaders) {
            const std::string u = toUtf8(h);
            if (!u.empty()) hdrs.push_back(u);
        }
        setPropertyStringList("http-header-fields", hdrs);
    } else {
        setPropertyStringList("http-header-fields", {});
        setPropertyStr("referrer", "", L"");
    }

    cachedInfo_ = {};
    lastError_ = {};
    mpvLogTail_.clear();
    eofReached_ = false;
    lastOpenedSource_ = source;

    // Reset pause before loading so playback begins cleanly
    setPropertyStr("pause", "no", L"");

    const char* args[] = {"loadfile", utf8.c_str(), "replace", nullptr};
    const int code = headlessMode_ ? mpv_command(player_, args) : mpv_command_async(player_, 0, args);
    if (code < 0) {
        state_ = PlaybackState::Error;
        lastError_ = mapMpvError(code, L"loadfile: " + sanitizeUrlForLog(source.location), recentMpvLogs());
        return PlaybackResult::failure(lastError_);
    }
    state_ = PlaybackState::Loading;
    return PlaybackResult::success();
}

void MpvPlaybackEngine::closeMedia() {
    if (!player_) return;
    eofReached_ = false;
    const char* args[] = {"stop", nullptr};
    if (headlessMode_) mpv_command(player_, args);
    else mpv_command_async(player_, 0, args);
    cachedInfo_ = {};
    lastError_ = {};
    state_ = PlaybackState::Idle;
}

PlaybackResult MpvPlaybackEngine::play() {
    if (!player_) {
        return PlaybackResult::failure(makeError(MediaErrorCode::InvalidSource, L"Playback engine is not initialized."));
    }
    int eofFlag = 0;
    const bool atEof = (state_ == PlaybackState::Ended) || eofReached_ ||
                       (headlessMode_ && mpv_get_property(player_, "eof-reached", MPV_FORMAT_FLAG, &eofFlag) >= 0 && eofFlag != 0);
    if (atEof) {
        eofReached_ = false;
        const char* seekArgs[] = {"seek", "0", "absolute+exact", nullptr};
        const int seekCode = headlessMode_ ? mpv_command(player_, seekArgs) : mpv_command_async(player_, 0, seekArgs);
        if (seekCode < 0 && !lastOpenedSource_.location.empty()) {
            return openMedia(lastOpenedSource_);
        }
    } else if (state_ == PlaybackState::Stopped && !lastOpenedSource_.location.empty()) {
        return openMedia(lastOpenedSource_);
    }
    const char* args[] = {"set", "pause", "no", nullptr};
    PlaybackResult result = runCommand(args, L"Playback could not start.");
    if (result.succeeded() && state_ != PlaybackState::Loading) state_ = PlaybackState::Playing;
    return result;
}

PlaybackResult MpvPlaybackEngine::pause() {
    const char* args[] = {"set", "pause", "yes", nullptr};
    PlaybackResult result = runCommand(args, L"Playback could not pause.");
    if (result.succeeded()) state_ = PlaybackState::Paused;
    return result;
}

PlaybackResult MpvPlaybackEngine::stop() {
    eofReached_ = false;
    const char* args[] = {"stop", nullptr};
    PlaybackResult result = runCommand(args, L"Playback could not stop.");
    if (result.succeeded()) state_ = PlaybackState::Stopped;
    return result;
}

PlaybackResult MpvPlaybackEngine::seek(double seconds) {
    if (!player_) return PlaybackResult::failure(makeError(MediaErrorCode::InvalidSource, L"No media is open."));
    if (!std::isfinite(seconds) || seconds < 0.0) {
        return PlaybackResult::failure(makeError(MediaErrorCode::InvalidSource, L"Seek position must be a non-negative time."));
    }
    eofReached_ = false;
    const std::string position = std::to_string(seconds);
    const char* args[] = {"seek", position.c_str(), headlessMode_ ? "absolute+exact" : "absolute+keyframes", nullptr};
    return runCommand(args, L"The requested seek failed.");
}

PlaybackResult MpvPlaybackEngine::frameStepForward() {
    const char* args[] = {"frame-step", nullptr};
    PlaybackResult res = runCommand(args, L"Frame step forward failed.");
    if (res.succeeded()) state_ = PlaybackState::Paused;
    return res;
}

PlaybackResult MpvPlaybackEngine::frameStepBackward() {
    const char* args[] = {"frame-back-step", nullptr};
    PlaybackResult res = runCommand(args, L"Frame step backward failed.");
    if (res.succeeded()) state_ = PlaybackState::Paused;
    return res;
}

PlaybackResult MpvPlaybackEngine::setVolume(double volume) {
    if (!std::isfinite(volume) || volume < 0.0 || volume > 2.0) {
        return PlaybackResult::failure(makeError(MediaErrorCode::InvalidSource, L"Volume must be between 0.0 and 2.0."));
    }
    if (!player_) return PlaybackResult::success();
    const std::string value = std::to_string(volume * 100.0);
    return setPropertyStr("volume", value, L"Volume could not be changed.");
}

PlaybackResult MpvPlaybackEngine::setPlaybackRate(double rate) {
    if (!std::isfinite(rate) || rate <= 0.0 || rate > 16.0) {
        return PlaybackResult::failure(makeError(MediaErrorCode::InvalidSource, L"Playback rate must be between 0.1x and 16x."));
    }
    if (!player_) return PlaybackResult::success();
    return setPropertyStr("speed", std::to_string(rate), L"The playback rate could not be changed.");
}

MediaInfo MpvPlaybackEngine::mediaInfo() const {
    MediaInfo info = cachedInfo_;
    if (!player_) return info;
    double position = 0.0, duration = 0.0;
    if (mpv_get_property(player_, "time-pos", MPV_FORMAT_DOUBLE, &position) >= 0 && std::isfinite(position) && position > 0.0)
        info.position100ns = static_cast<std::uint64_t>(position * 10000000.0);
    if (mpv_get_property(player_, "duration", MPV_FORMAT_DOUBLE, &duration) >= 0 && std::isfinite(duration) && duration > 0.0)
        info.duration100ns = static_cast<std::uint64_t>(duration * 10000000.0);
    int64_t videoTrack = 0;
    if (mpv_get_property(player_, "vid", MPV_FORMAT_INT64, &videoTrack) >= 0) {
        if (videoTrack <= 0) info.hasVideo = false;
    }
    int seekableFlag = 1;
    if (mpv_get_property(player_, "seekable", MPV_FORMAT_FLAG, &seekableFlag) >= 0) {
        info.isSeekable = seekableFlag != 0;
    }
    return info;
}

PlaybackStats MpvPlaybackEngine::playbackStats() const {
    PlaybackStats stats;
    if (!player_) return stats;
    stats.videoFps = doubleProperty(player_, "estimated-vf-fps");
    if (stats.videoFps <= 0.0) stats.videoFps = doubleProperty(player_, "container-fps");
    stats.estimatedDisplayFps = doubleProperty(player_, "display-fps");
    stats.droppedFrames = int64Property(player_, "frame-drop-count");
    stats.decoderDroppedFrames = int64Property(player_, "decoder-frame-drop-count");
    stats.avSyncSeconds = doubleProperty(player_, "avsync");
    stats.cacheDurationSeconds = doubleProperty(player_, "demuxer-cache-duration");
    stats.cacheUsedBytes = int64Property(player_, "demuxer-cache-state/fw-bytes");
    stats.hwdecCurrent = stringProperty(player_, "hwdec-current");
    if (stats.hwdecCurrent.empty()) stats.hwdecCurrent = L"no (software)";
    stats.videoCodec = stringProperty(player_, "video-codec");
    stats.audioCodec = stringProperty(player_, "audio-codec");
    stats.pixelFormat = stringProperty(player_, "video-params/pixelformat");
    stats.colorPrimaries = stringProperty(player_, "video-params/primaries");
    stats.colorTransfer = stringProperty(player_, "video-params/gamma");
    stats.width = intProperty(player_, "width");
    stats.height = intProperty(player_, "height");
    stats.outWidth = intProperty(player_, "osd-width");
    stats.outHeight = intProperty(player_, "osd-height");
    stats.audioSampleRate = intProperty(player_, "audio-params/samplerate");
    stats.audioChannels = intProperty(player_, "audio-params/channel-count");
    return stats;
}

std::vector<TrackInfo> MpvPlaybackEngine::tracks() const {
    std::vector<TrackInfo> list;
    if (!player_) return list;
    mpv_node node{};
    if (mpv_get_property(player_, "track-list", MPV_FORMAT_NODE, &node) < 0) return list;
    if (node.format == MPV_FORMAT_NODE_ARRAY && node.u.list) {
        for (int i = 0; i < node.u.list->num; ++i) {
            const mpv_node& item = node.u.list->values[i];
            if (item.format != MPV_FORMAT_NODE_MAP) continue;
            const std::string typeStr = mapGetString(item, "type");
            TrackInfo t;
            t.id = mapGetInt64(item, "id", 0);
            if (typeStr == "video") t.type = TrackType::Video;
            else if (typeStr == "audio") t.type = TrackType::Audio;
            else if (typeStr == "sub") t.type = TrackType::Subtitle;
            else continue;

            t.title = fromUtf8(mapGetString(item, "title"));
            t.language = fromUtf8(mapGetString(item, "lang"));
            t.codec = fromUtf8(mapGetString(item, "codec"));
            t.selected = mapGetBool(item, "selected", false);
            t.external = mapGetBool(item, "external", false);
            t.externalFilename = fromUtf8(mapGetString(item, "external-filename"));
            t.width = static_cast<int>(mapGetInt64(item, "demux-w", 0));
            t.height = static_cast<int>(mapGetInt64(item, "demux-h", 0));
            t.fps = mapGetDouble(item, "demux-fps", 0.0);
            t.sampleRate = static_cast<int>(mapGetInt64(item, "demux-samplerate", 0));
            t.channels = static_cast<int>(mapGetInt64(item, "demux-channel-count", 0));
            list.push_back(std::move(t));
        }
    }
    mpv_free_node_contents(&node);
    return list;
}

std::vector<ChapterInfo> MpvPlaybackEngine::chapters() const {
    std::vector<ChapterInfo> list;
    if (!player_) return list;
    mpv_node node{};
    if (mpv_get_property(player_, "chapter-list", MPV_FORMAT_NODE, &node) < 0) return list;
    if (node.format == MPV_FORMAT_NODE_ARRAY && node.u.list) {
        for (int i = 0; i < node.u.list->num; ++i) {
            const mpv_node& item = node.u.list->values[i];
            if (item.format != MPV_FORMAT_NODE_MAP) continue;
            ChapterInfo ch;
            ch.index = i;
            ch.title = fromUtf8(mapGetString(item, "title"));
            if (ch.title.empty()) ch.title = L"Chapter " + std::to_wstring(i + 1);
            ch.startSeconds = mapGetDouble(item, "time", 0.0);
            list.push_back(std::move(ch));
        }
    }
    mpv_free_node_contents(&node);
    return list;
}

PlaybackResult MpvPlaybackEngine::setAudioTrack(std::int64_t trackId) {
    return setPropertyStr("aid", std::to_string(trackId), L"Could not switch audio track.");
}

PlaybackResult MpvPlaybackEngine::setSubtitleTrack(std::int64_t trackId) {
    return setPropertyStr("sid", std::to_string(trackId), L"Could not select subtitle track.");
}

PlaybackResult MpvPlaybackEngine::disableSubtitles() {
    return setPropertyStr("sid", "no", L"Could not disable subtitles.");
}

PlaybackResult MpvPlaybackEngine::addExternalAudio(const std::wstring& path) {
    const std::string utf8 = toUtf8(path);
    if (utf8.empty()) return PlaybackResult::failure(makeError(MediaErrorCode::InvalidSource, L"Invalid external audio path."));
    const char* args[] = {"audio-add", utf8.c_str(), "select", nullptr};
    return runCommand(args, L"Could not load the external audio file.");
}

PlaybackResult MpvPlaybackEngine::addExternalSubtitle(const std::wstring& path) {
    const std::string utf8 = toUtf8(path);
    if (utf8.empty()) return PlaybackResult::failure(makeError(MediaErrorCode::InvalidSource, L"Invalid external subtitle path."));
    const char* args[] = {"sub-add", utf8.c_str(), "select", nullptr};
    return runCommand(args, L"Could not load the subtitle file.");
}

PlaybackResult MpvPlaybackEngine::jumpToChapter(int chapterIndex) {
    if (chapterIndex < 0) return PlaybackResult::failure(makeError(MediaErrorCode::InvalidSource, L"Invalid chapter index."));
    return setPropertyStr("chapter", std::to_string(chapterIndex), L"Could not jump to chapter.");
}

std::vector<AudioDeviceInfo> MpvPlaybackEngine::audioDevices() const {
    std::vector<AudioDeviceInfo> list;
    if (!player_) return list;
    mpv_node node{};
    if (mpv_get_property(player_, "audio-device-list", MPV_FORMAT_NODE, &node) < 0) return list;
    if (node.format == MPV_FORMAT_NODE_ARRAY && node.u.list) {
        for (int i = 0; i < node.u.list->num; ++i) {
            const mpv_node& item = node.u.list->values[i];
            if (item.format != MPV_FORMAT_NODE_MAP) continue;
            AudioDeviceInfo dev;
            dev.name = fromUtf8(mapGetString(item, "name"));
            dev.description = fromUtf8(mapGetString(item, "description"));
            if (!dev.name.empty()) list.push_back(std::move(dev));
        }
    }
    mpv_free_node_contents(&node);
    return list;
}

PlaybackResult MpvPlaybackEngine::setAudioDevice(const std::wstring& deviceName) {
    return setPropertyStr("audio-device", deviceName.empty() ? "auto" : toUtf8(deviceName), L"Could not switch audio output device.");
}

PlaybackResult MpvPlaybackEngine::setAudioDelay(double seconds) {
    return setPropertyStr("audio-delay", std::to_string(seconds), L"Could not adjust audio delay.");
}

PlaybackResult MpvPlaybackEngine::setAudioBalance(double balance) {
    audioBalance_ = std::clamp(balance, -1.0, 1.0);
    return rebuildAudioFilters();
}

PlaybackResult MpvPlaybackEngine::setEqualizer(const std::array<double, 10>& bandGainsDb, bool enabled) {
    eqBands_ = bandGainsDb;
    eqEnabled_ = enabled;
    return rebuildAudioFilters();
}

PlaybackResult MpvPlaybackEngine::rebuildAudioFilters() {
    if (!player_) return PlaybackResult::success();
    std::vector<std::string> filters;
    if (std::abs(audioBalance_) > 0.01) {
        const double leftGain = audioBalance_ <= 0.0 ? 1.0 : std::max(0.0, 1.0 - audioBalance_);
        const double rightGain = audioBalance_ >= 0.0 ? 1.0 : std::max(0.0, 1.0 + audioBalance_);
        char buf[128]{};
        std::snprintf(buf, sizeof(buf), "lavfi=[pan=stereo|c0=%.3f*c0|c1=%.3f*c1]", leftGain, rightGain);
        filters.emplace_back(buf);
    }
    if (eqEnabled_) {
        static constexpr int freqs[10] = {31, 62, 125, 250, 500, 1000, 2000, 4000, 8000, 16000};
        std::ostringstream eq;
        bool anyNonZero = false;
        for (size_t i = 0; i < 10; ++i) {
            const double g = std::clamp(eqBands_[i], -12.0, 12.0);
            if (std::abs(g) > 0.05) {
                if (anyNonZero) eq << ",";
                eq << "equalizer=f=" << freqs[i] << ":t=q:w=1.41:g=" << g;
                anyNonZero = true;
            }
        }
        if (anyNonZero) {
            filters.emplace_back("lavfi=[" + eq.str() + "]");
        }
    }
    std::string combined;
    for (size_t i = 0; i < filters.size(); ++i) {
        if (i > 0) combined += ",";
        combined += filters[i];
    }
    return setPropertyStr("af", combined, L"Could not apply audio filters.");
}

PlaybackResult MpvPlaybackEngine::setAudioChannelLayout(const std::wstring& layout) {
    return setPropertyStr("audio-channels", layout.empty() ? "auto-safe" : toUtf8(layout), L"Could not set audio channel layout.");
}

PlaybackResult MpvPlaybackEngine::setAudioPassthrough(const std::wstring& codecs) {
    return setPropertyStr("audio-spdif", toUtf8(codecs), L"Could not configure audio passthrough.");
}

PlaybackResult MpvPlaybackEngine::setReplayGain(const std::wstring& mode) {
    return setPropertyStr("replaygain", mode.empty() ? "no" : toUtf8(mode), L"Could not configure ReplayGain.");
}

PlaybackResult MpvPlaybackEngine::setSubtitleDelay(double seconds) {
    return setPropertyStr("sub-delay", std::to_string(seconds), L"Could not adjust subtitle delay.");
}

PlaybackResult MpvPlaybackEngine::setSubtitleStyle(const SubtitleStyle& style) {
    if (!player_) return PlaybackResult::success();
    setPropertyStr("sub-font", toUtf8(style.fontName), L"Invalid subtitle font.");
    setPropertyStr("sub-font-size", std::to_string(std::clamp(style.fontSize, 12, 120)), L"Invalid subtitle size.");
    setPropertyStr("sub-color", formatColorArgbToMpv(style.colorHex), L"Invalid subtitle color.");
    setPropertyStr("sub-border-size", std::to_string(std::clamp(style.borderSize, 0.0, 10.0)), L"Invalid subtitle border.");
    setPropertyStr("sub-shadow-offset", std::to_string(std::clamp(style.shadowOffset, 0.0, 10.0)), L"Invalid subtitle shadow.");
    setPropertyStr("sub-pos", std::to_string(std::clamp(style.positionY, 0, 100)), L"Invalid subtitle position.");
    setPropertyStr("sub-codepage", style.codepage.empty() ? "auto" : toUtf8(style.codepage), L"Invalid subtitle encoding.");
    return PlaybackResult::success();
}

PlaybackResult MpvPlaybackEngine::applyVideoAdjustments(const VideoAdjustments& adj) {
    videoAdj_ = adj;
    if (!player_) return PlaybackResult::success();
    setPropertyStr("brightness", std::to_string(std::clamp(adj.brightness, -100, 100)), L"Invalid brightness.");
    setPropertyStr("contrast", std::to_string(std::clamp(adj.contrast, -100, 100)), L"Invalid contrast.");
    setPropertyStr("saturation", std::to_string(std::clamp(adj.saturation, -100, 100)), L"Invalid saturation.");
    setPropertyStr("gamma", std::to_string(std::clamp(adj.gamma, -100, 100)), L"Invalid gamma.");
    setPropertyStr("hue", std::to_string(std::clamp(adj.hue, -100, 100)), L"Invalid hue.");
    setPropertyStr("deinterlace", adj.deinterlace ? "yes" : "no", L"Invalid deinterlace setting.");
    setPropertyStr("video-rotate", std::to_string((adj.rotateDegrees % 360 + 360) % 360), L"Invalid rotation.");
    setPropertyStr("video-aspect-override", adj.aspectOverride.empty() ? "-1" : toUtf8(adj.aspectOverride), L"Invalid aspect ratio.");
    setPropertyStr("scale", adj.scaleAlgorithm.empty() ? "spline36" : toUtf8(adj.scaleAlgorithm), L"Invalid scale algorithm.");
    setPropertyStr("hwdec", adj.hwdecMode.empty() ? "auto-safe" : toUtf8(adj.hwdecMode), L"Invalid hardware decoding mode.");
    setPropertyStr("tone-mapping", adj.toneMapping.empty() ? "auto" : toUtf8(adj.toneMapping), L"Invalid tone-mapping setting.");
    setPropertyStr("target-trc", adj.targetTrc.empty() ? "auto" : toUtf8(adj.targetTrc), L"Invalid target-trc.");
    setPropertyStr("target-prim", adj.targetPrim.empty() ? "auto" : toUtf8(adj.targetPrim), L"Invalid target-prim.");
    return rebuildVideoFilters();
}

PlaybackResult MpvPlaybackEngine::rebuildVideoFilters() {
    if (!player_) return PlaybackResult::success();
    std::vector<std::string> filters;
    if (!videoAdj_.cropRect.empty()) {
        filters.emplace_back("lavfi=[crop=" + toUtf8(videoAdj_.cropRect) + "]");
    }
    if (videoAdj_.hflip) filters.emplace_back("lavfi=[hflip]");
    if (videoAdj_.vflip) filters.emplace_back("lavfi=[vflip]");
    if (videoAdj_.sharpen > 0) {
        const double amount = std::clamp(videoAdj_.sharpen / 50.0, 0.05, 2.0);
        char buf[96]{};
        std::snprintf(buf, sizeof(buf), "lavfi=[unsharp=5:5:%.2f:5:5:0.0]", amount);
        filters.emplace_back(buf);
    }
    if (videoAdj_.denoise > 0) {
        const double strength = std::clamp(videoAdj_.denoise / 100.0, 0.01, 0.30);
        char buf[96]{};
        std::snprintf(buf, sizeof(buf), "lavfi=[atadenoise=0a=%.3f:0b=%.3f]", strength, strength * 1.5);
        filters.emplace_back(buf);
    }
    std::string combined;
    for (size_t i = 0; i < filters.size(); ++i) {
        if (i > 0) combined += ",";
        combined += filters[i];
    }
    return setPropertyStr("vf", combined, L"Could not apply video filters.");
}

std::wstring MpvPlaybackEngine::currentHardwareDecoder() const {
    const std::wstring cur = stringProperty(player_, "hwdec-current");
    return cur.empty() ? L"no" : cur;
}

PlaybackResult MpvPlaybackEngine::setShaders(const std::vector<std::wstring>& shaderPaths) {
    if (!player_) return PlaybackResult::success();
    std::string joined;
    for (const auto& path : shaderPaths) {
        std::error_code ec;
        if (path.empty() || !std::filesystem::exists(path, ec)) {
            return PlaybackResult::failure(makeError(
                MediaErrorCode::FileNotFound,
                L"Shader file not found: " + path,
                L"Missing shader path before applying glsl-shaders."));
        }
        if (!joined.empty()) joined += ";";
        joined += toUtf8(path);
    }
    int code = 0;
    if (headlessMode_) {
        code = mpv_set_property_string(player_, "glsl-shaders", joined.c_str());
        if (code < 0) {
            mpv_set_property_string(player_, "glsl-shaders", "");
            return PlaybackResult::failure(mapMpvError(code, L"glsl-shaders", recentMpvLogs()));
        }
    } else {
        const char* cstr = joined.c_str();
        code = mpv_set_property_async(player_, 0, "glsl-shaders", MPV_FORMAT_STRING, const_cast<char**>(&cstr));
        if (code < 0) {
            return PlaybackResult::failure(mapMpvError(code, L"glsl-shaders", recentMpvLogs()));
        }
    }
    return PlaybackResult::success();
}

PlaybackResult MpvPlaybackEngine::takeScreenshot(const std::wstring& outputFilePath) {
    if (!player_) return PlaybackResult::failure(makeError(MediaErrorCode::InvalidSource, L"No media is open."));
    const std::string utf8 = toUtf8(outputFilePath);
    if (utf8.empty()) return PlaybackResult::failure(makeError(MediaErrorCode::InvalidSource, L"Invalid screenshot output path."));
    const char* args[] = {"screenshot-to-file", utf8.c_str(), "subtitles", nullptr};
    return runCommand(args, L"Could not capture screenshot.");
}

PlaybackResult MpvPlaybackEngine::showOsdMessage(const std::wstring& text, int durationMs) {
    if (!player_ || headlessMode_) return PlaybackResult::success();
    const std::string msg = toUtf8(text);
    const std::string dur = std::to_string(std::clamp(durationMs, 300, 10000));
    const char* args[] = {"show-text", msg.c_str(), dur.c_str(), "1", nullptr};
    mpv_command_async(player_, 0, args);
    return PlaybackResult::success();
}

PlaybackResult MpvPlaybackEngine::configureNetwork(int cacheMs, int timeoutSeconds, const std::wstring& proxy,
                                                   const std::wstring& userAgent, const std::wstring& referrer) {
    if (!player_) return PlaybackResult::success();
    if (cacheMs > 0) {
        const double secs = std::clamp(cacheMs / 1000.0, 0.5, 60.0);
        setPropertyStr("cache", "yes", L"");
        setPropertyStr("cache-secs", std::to_string(secs), L"");
    }
    if (timeoutSeconds > 0) {
        setPropertyStr("network-timeout", std::to_string(std::clamp(timeoutSeconds, 2, 120)), L"");
    }
    setPropertyStr("http-proxy", toUtf8(proxy), L"");
    setPropertyStr("user-agent", userAgent.empty() ? "libmpv" : toUtf8(userAgent), L"");
    setPropertyStr("referrer", toUtf8(referrer), L"");
    return PlaybackResult::success();
}

PlaybackResult MpvPlaybackEngine::setSafeProperty(const std::wstring& name, const std::wstring& value) {
    const std::string utf8Name = toUtf8(name);
    if (!isSafeExposedProperty(utf8Name)) {
        return PlaybackResult::failure(makeError(
            MediaErrorCode::AccessDenied,
            L"Property '" + name + L"' is not in the safe editable property list.",
            L"Rejected property: " + name));
    }
    return setPropertyStr(utf8Name.c_str(), toUtf8(value), L"Could not update property.");
}

std::wstring MpvPlaybackEngine::getSafeProperty(const std::wstring& name) const {
    const std::string utf8Name = toUtf8(name);
    if (!isSafeExposedProperty(utf8Name)) return {};
    return stringProperty(player_, utf8Name.c_str());
}

void MpvPlaybackEngine::refreshMediaDetails() {
    if (!player_) return;
    cachedInfo_ = {};
    cachedInfo_.container = stringProperty(player_, "file-format");
    cachedInfo_.videoCodec = stringProperty(player_, "video-codec");
    cachedInfo_.audioCodec = stringProperty(player_, "audio-codec");
    cachedInfo_.videoWidth = intProperty(player_, "width");
    cachedInfo_.videoHeight = intProperty(player_, "height");
    cachedInfo_.frameRate = doubleProperty(player_, "container-fps");
    cachedInfo_.audioSampleRate = intProperty(player_, "audio-params/samplerate");
    cachedInfo_.audioChannels = intProperty(player_, "audio-params/channel-count");
    cachedInfo_.title = stringProperty(player_, "media-title");
    if (!lastOpenedSource_.title.empty() &&
        (cachedInfo_.title.empty() ||
         cachedInfo_.title.find(L"videoplayback") != std::wstring::npos ||
         cachedInfo_.title.find(L"://") != std::wstring::npos ||
         cachedInfo_.title.find(L'?') != std::wstring::npos)) {
        cachedInfo_.title = lastOpenedSource_.title;
    }

    double duration = 0.0;
    if (mpv_get_property(player_, "duration", MPV_FORMAT_DOUBLE, &duration) >= 0 && std::isfinite(duration) && duration > 0.0) {
        cachedInfo_.duration100ns = static_cast<std::uint64_t>(duration * 10000000.0);
    }

    mpv_node node{};
    if (mpv_get_property(player_, "track-list", MPV_FORMAT_NODE, &node) >= 0) {
        if (node.format == MPV_FORMAT_NODE_ARRAY && node.u.list) {
            for (int i = 0; i < node.u.list->num; ++i) {
                const mpv_node& item = node.u.list->values[i];
                if (item.format != MPV_FORMAT_NODE_MAP) continue;
                const std::string typeStr = mapGetString(item, "type");
                if (typeStr == "video") {
                    const bool isAlbumArt = mapGetBool(item, "albumart", false);
                    if (!isAlbumArt) {
                        ++cachedInfo_.videoTrackCount;
                        if (mapGetBool(item, "selected", false)) cachedInfo_.hasVideo = true;
                    }
                } else if (typeStr == "audio") {
                    ++cachedInfo_.audioTrackCount;
                    cachedInfo_.hasAudio = true;
                } else if (typeStr == "sub") {
                    ++cachedInfo_.subtitleTrackCount;
                }
            }
        }
        mpv_free_node_contents(&node);
    }
    cachedInfo_.chapters = chapters();
}

void MpvPlaybackEngine::onWakeup(void* context) {
    auto* self = static_cast<MpvPlaybackEngine*>(context);
    if (!self || self->wakeupPending_.exchange(true)) return;
#ifdef _WIN32
    if (self->eventWindow_) {
        PostMessageW(self->eventWindow_, WakeupMessage, static_cast<WPARAM>(PlaybackEvent::Other), 0);
        return;
    }
#endif
    if (self->host_.onWakeupCallback) self->host_.onWakeupCallback();
}

void MpvPlaybackEngine::onRenderUpdate(void* context) {
    auto* self = static_cast<MpvPlaybackEngine*>(context);
    if (!self || self->renderPending_.exchange(true)) return;
#ifdef _WIN32
    if (self->eventWindow_) {
        PostMessageW(self->eventWindow_, RenderMessage, 0, 0);
        return;
    }
#endif
    if (self->host_.onRenderCallback) self->host_.onRenderCallback();
}

std::wstring MpvPlaybackEngine::recentMpvLogs() const {
    std::wstring joined;
    for (const auto& l : mpvLogTail_) {
        if (!joined.empty()) joined += L"\n";
        joined += l;
    }
    return joined;
}

void MpvPlaybackEngine::handleEvent(PlaybackEvent, PlatformStatus) {
    wakeupPending_.store(false);
    if (!player_) return;
    for (;;) {
        mpv_event* event = mpv_wait_event(player_, 0.0);
        if (!event || event->event_id == MPV_EVENT_NONE) break;
        switch (event->event_id) {
        case MPV_EVENT_LOG_MESSAGE: {
            const auto* msg = static_cast<const mpv_event_log_message*>(event->data);
            if (msg && msg->text) {
                std::wstring line = L"[mpv:" + fromUtf8(msg->prefix) + L"] " + trim(fromUtf8(msg->text));
                Logger::debug(line);
                mpvLogTail_.push_back(line);
                if (mpvLogTail_.size() > 12) mpvLogTail_.pop_front();
            }
            break;
        }
        case MPV_EVENT_START_FILE:
            eofReached_ = false;
            state_ = PlaybackState::Loading;
            break;
        case MPV_EVENT_FILE_LOADED:
            eofReached_ = false;
            state_ = PlaybackState::Playing;
            refreshMediaDetails();
            break;
        case MPV_EVENT_END_FILE: {
            const auto* end = static_cast<const mpv_event_end_file*>(event->data);
            if (end && end->reason == MPV_END_FILE_REASON_EOF) {
                eofReached_ = true;
                state_ = PlaybackState::Ended;
            } else if (end && end->reason == MPV_END_FILE_REASON_ERROR) {
                eofReached_ = false;
                state_ = PlaybackState::Error;
                lastError_ = mapMpvError(end->error, L"Playback aborted", recentMpvLogs());
                Logger::error(L"libmpv playback error: " + lastError_.formatFull());
            } else if (state_ != PlaybackState::Idle) {
                eofReached_ = false;
                state_ = PlaybackState::Stopped;
            }
            break;
        }
        case MPV_EVENT_PROPERTY_CHANGE: {
            const auto* property = static_cast<const mpv_event_property*>(event->data);
            if (property && property->name && std::strcmp(property->name, "pause") == 0 &&
                property->format == MPV_FORMAT_FLAG && property->data) {
                const bool isPaused = *static_cast<const int*>(property->data) != 0;
                if (state_ == PlaybackState::Playing || state_ == PlaybackState::Paused || state_ == PlaybackState::Buffering) {
                    state_ = isPaused ? PlaybackState::Paused : PlaybackState::Playing;
                }
            } else if (property && property->name && std::strcmp(property->name, "paused-for-cache") == 0 &&
                       property->format == MPV_FORMAT_FLAG && property->data) {
                const bool buffering = *static_cast<const int*>(property->data) != 0;
                if (buffering && state_ == PlaybackState::Playing) state_ = PlaybackState::Buffering;
                else if (!buffering && state_ == PlaybackState::Buffering) state_ = PlaybackState::Playing;
            } else if (property && property->name && std::strcmp(property->name, "eof-reached") == 0 &&
                       property->format == MPV_FORMAT_FLAG && property->data) {
                const bool eof = *static_cast<const int*>(property->data) != 0;
                eofReached_ = eof;
                if (eof && state_ != PlaybackState::Idle && state_ != PlaybackState::Stopped && state_ != PlaybackState::Error) {
                    state_ = PlaybackState::Ended;
                } else if (!eof && state_ == PlaybackState::Ended) {
                    state_ = PlaybackState::Playing;
                }
            } else if (property && property->name && std::strcmp(property->name, "track-list/count") == 0) {
                if (state_ == PlaybackState::Playing || state_ == PlaybackState::Paused) refreshMediaDetails();
            }
            break;
        }
        default:
            break;
        }
    }
}

void MpvPlaybackEngine::updateVideo(bool forceRedraw) {
    renderPending_.store(false);
#ifdef _WIN32
    if (!renderContext_ || !swapChain_ || !videoWindow_) return;
    RECT rect{};
    GetClientRect(videoWindow_, &rect);
    const UINT width = static_cast<UINT>((std::max)(0L, rect.right - rect.left));
    const UINT height = static_cast<UINT>((std::max)(0L, rect.bottom - rect.top));
    if (width == 0 || height == 0) return;

    const bool resized = (width != surfaceWidth_ || height != surfaceHeight_);
    if (resized) {
        if (!resizeSwapChain(width, height).succeeded()) return;
    }

    const uint64_t updateFlags = mpv_render_context_update(renderContext_);
    const bool needsRender = forceRedraw || resized || ((updateFlags & MPV_RENDER_UPDATE_FRAME) != 0);
    if (!needsRender) return;

    Microsoft::WRL::ComPtr<ID3D11Texture2D> target;
    if (FAILED(swapChain_->GetBuffer(0, IID_PPV_ARGS(&target)))) return;
    mpv_d3d11_fbo fbo{target.Get()};
    mpv_render_param params[] = {
        {MPV_RENDER_PARAM_D3D11_FBO, &fbo},
        {MPV_RENDER_PARAM_INVALID, nullptr}
    };
    if (mpv_render_context_render(renderContext_, params) >= 0) {
        // Non-blocking flip present so the Win32 UI thread and window resize never stall on VSync
        swapChain_->Present(0, 0);
        mpv_render_context_report_swap(renderContext_);
    }
#else
    (void)forceRedraw;
    if (renderContext_) {
        mpv_render_context_update(renderContext_);
    }
#endif
}

void MpvPlaybackEngine::releaseVideoResources() {
#ifdef _WIN32
    swapChain_.Reset();
    deviceContext_.Reset();
    device_.Reset();
    surfaceWidth_ = 0;
    surfaceHeight_ = 0;
#endif
}

void MpvPlaybackEngine::shutdown() {
    state_ = PlaybackState::ShuttingDown;
    if (renderContext_) {
        mpv_render_context_set_update_callback(renderContext_, nullptr, nullptr);
        mpv_render_context_free(renderContext_);
        renderContext_ = nullptr;
    }
    if (player_) {
        mpv_set_wakeup_callback(player_, nullptr, nullptr);
        mpv_terminate_destroy(player_);
        player_ = nullptr;
    }
    releaseVideoResources();
#ifdef _WIN32
    videoWindow_ = nullptr;
    eventWindow_ = nullptr;
#endif
    host_ = {};
    state_ = PlaybackState::Idle;
}

}  // namespace aurora
