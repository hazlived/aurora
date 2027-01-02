#include "media_tasks.h"
#include "../media/media_prober.h"
#include "../platform/platform.h"
#include "../utilities/logger.h"
#include "../utilities/string_utils.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace aurora {

MediaTaskRunner::~MediaTaskRunner() {
    cancel();
    if (worker_.joinable()) worker_.join();
}

void MediaTaskRunner::cancel() {
    cancelRequested_.store(true);
}

std::filesystem::path MediaTaskRunner::findFfmpegExecutable() {
    std::error_code ec;
    const auto selfExe = platform::executablePath();
    const auto appDir = selfExe.parent_path();

#ifdef _WIN32
    constexpr const wchar_t* kFfmpegBin = L"ffmpeg.exe";
    if (!appDir.empty() && std::filesystem::exists(appDir / kFfmpegBin, ec)) return appDir / kFfmpegBin;
#ifdef AURORA_SOURCE_DIR
    const auto devFfmpeg = std::filesystem::path(AURORA_SOURCE_DIR) / L"external" / L"ffmpeg" / L"bin" / kFfmpegBin;
    if (std::filesystem::exists(devFfmpeg, ec)) return devFfmpeg;
#endif
    const auto relDev = appDir / L".." / L".." / L"external" / L"ffmpeg" / L"bin" / kFfmpegBin;
    if (std::filesystem::exists(relDev, ec)) return relDev.lexically_normal();
#else
    constexpr const wchar_t* kFfmpegBin = L"ffmpeg";
    if (!appDir.empty() && std::filesystem::exists(appDir / kFfmpegBin, ec)) return appDir / kFfmpegBin;
#endif

    return platform::findOnPath(kFfmpegBin);
}

std::vector<std::wstring> MediaTaskRunner::buildFfmpegArgs(const MediaTaskRequest& req) {
    std::vector<std::wstring> args;
    args.push_back(req.allowOverwrite ? L"-y" : L"-n");
    args.push_back(L"-nostdin");

    if (req.kind == MediaTaskKind::ScreenCapture) {
#ifdef _WIN32
        args.push_back(L"-f");
        args.push_back(L"gdigrab");
        args.push_back(L"-framerate");
        args.push_back(std::to_wstring(std::clamp(req.screenFps, 5, 60)));
        args.push_back(L"-i");
        args.push_back(req.inputSource.empty() ? L"desktop" : req.inputSource);
#else
        const char* envDisplay = std::getenv("DISPLAY");
        const std::wstring defaultDisplay = (envDisplay && *envDisplay) ? fromUtf8(envDisplay) : std::wstring(L":0.0");
        args.push_back(L"-f");
        args.push_back(L"x11grab");
        args.push_back(L"-framerate");
        args.push_back(std::to_wstring(std::clamp(req.screenFps, 5, 60)));
        args.push_back(L"-i");
        args.push_back(req.inputSource.empty() ? defaultDisplay : req.inputSource);
#endif
        if (req.maxDurationSec > 0) {
            args.push_back(L"-t");
            args.push_back(std::to_wstring(req.maxDurationSec));
        }
        args.push_back(L"-c:v");
        args.push_back(L"mpeg4");
        args.push_back(L"-q:v");
        args.push_back(L"5");
    } else {
        args.push_back(L"-i");
        args.push_back(req.inputSource);
        if (req.maxDurationSec > 0) {
            args.push_back(L"-t");
            args.push_back(std::to_wstring(req.maxDurationSec));
        }
        switch (req.kind) {
        case MediaTaskKind::ConvertMp4:
            args.push_back(L"-c:v");
#ifdef _WIN32
            args.push_back(L"h264_mf");
#else
            args.push_back(L"libx264");
#endif
            args.push_back(L"-c:a"); args.push_back(L"aac");
            break;
        case MediaTaskKind::RemuxMkv:
            args.push_back(L"-c"); args.push_back(L"copy");
            break;
        case MediaTaskKind::ExtractAudioFlac:
            args.push_back(L"-vn"); args.push_back(L"-c:a"); args.push_back(L"flac");
            break;
        case MediaTaskKind::ExtractAudioAac:
            args.push_back(L"-vn"); args.push_back(L"-c:a"); args.push_back(L"aac");
            break;
        case MediaTaskKind::ExtractAudioMp3:
            args.push_back(L"-vn"); args.push_back(L"-c:a");
#ifdef _WIN32
            args.push_back(L"mp3_mf");
#else
            args.push_back(L"libmp3lame");
#endif
            break;
        case MediaTaskKind::RecordStream:
            args.push_back(L"-c"); args.push_back(L"copy");
            break;
        default:
            break;
        }
    }

    args.push_back(L"-progress");
    args.push_back(L"pipe:1");
    args.push_back(pathToWide(req.outputPath));
    return args;
}

VoidResult MediaTaskRunner::generateContactSheet(const std::filesystem::path& videoFile,
                                                 const std::filesystem::path& outputPng,
                                                 int cols,
                                                 int rows,
                                                 int tileWidth,
                                                 bool allowOverwrite) {
    cols = std::clamp(cols, 1, 8);
    rows = std::clamp(rows, 1, 8);
    tileWidth = std::clamp(tileWidth, 120, 640);

    std::error_code ec;
    if (!std::filesystem::exists(videoFile, ec)) {
        return VoidResult::failure(makeError(MediaErrorCode::FileNotFound, L"Source video not found.", pathToWide(videoFile)));
    }
    if (!allowOverwrite && std::filesystem::exists(outputPng, ec)) {
        return VoidResult::failure(makeError(MediaErrorCode::AccessDenied, L"Output file already exists.", pathToWide(outputPng)));
    }

    const int totalTiles = cols * rows;
    std::vector<VideoFrameBgra> tiles;
    tiles.reserve(static_cast<size_t>(totalTiles));
    int tileHeight = 0;

    for (int i = 0; i < totalTiles; ++i) {
        const double frac = (static_cast<double>(i) + 0.5) / static_cast<double>(totalTiles);
        auto frameRes = MediaProber::extractFrame(pathToWide(videoFile), frac * 0.92 + 0.04, true, tileWidth);
        if (!frameRes.succeeded()) {
            return VoidResult::failure(frameRes.error);
        }
        if (tileHeight == 0) tileHeight = frameRes.value.height;
        tiles.push_back(std::move(frameRes.value));
    }

    if (tiles.empty() || tileHeight <= 0) {
        return VoidResult::failure(makeError(MediaErrorCode::DecoderFailure, L"No video frames could be decoded for the contact sheet."));
    }

    const int pad = 8;
    const int sheetW = cols * tileWidth + (cols + 1) * pad;
    const int sheetH = rows * tileHeight + (rows + 1) * pad;
    VideoFrameBgra sheet;
    sheet.width = sheetW;
    sheet.height = sheetH;
    sheet.pixels.assign(static_cast<size_t>(sheetW) * static_cast<size_t>(sheetH) * 4ULL, 255);
    for (size_t px = 0; px < sheet.pixels.size(); px += 4) {
        sheet.pixels[px + 0] = 26;
        sheet.pixels[px + 1] = 20;
        sheet.pixels[px + 2] = 18;
        sheet.pixels[px + 3] = 255;
    }

    for (int idx = 0; idx < totalTiles; ++idx) {
        const int r = idx / cols;
        const int c = idx % cols;
        const int dstX = pad + c * (tileWidth + pad);
        const int dstY = pad + r * (tileHeight + pad);
        const auto& t = tiles[static_cast<size_t>(idx)];
        const int copyW = (std::min)(tileWidth, t.width);
        const int copyH = (std::min)(tileHeight, t.height);
        for (int y = 0; y < copyH; ++y) {
            const size_t srcOff = static_cast<size_t>(y) * static_cast<size_t>(t.width) * 4ULL;
            const size_t dstOff = (static_cast<size_t>(dstY + y) * static_cast<size_t>(sheetW) + static_cast<size_t>(dstX)) * 4ULL;
            std::memcpy(sheet.pixels.data() + dstOff, t.pixels.data() + srcOff, static_cast<size_t>(copyW) * 4ULL);
        }
    }

    return MediaProber::savePngFromBgra(sheet, outputPng);
}

VoidResult MediaTaskRunner::start(const MediaTaskRequest& req, std::function<void(const MediaTaskProgress&)> onProgress) {
    if (running_.load()) {
        return VoidResult::failure(makeError(MediaErrorCode::Unknown, L"Another media utility task is already running."));
    }
    if (req.outputPath.empty()) {
        return VoidResult::failure(makeError(MediaErrorCode::InvalidSource, L"Output path is required."));
    }
    std::error_code ec;
    if (!req.allowOverwrite && std::filesystem::exists(req.outputPath, ec)) {
        return VoidResult::failure(makeError(MediaErrorCode::AccessDenied, L"Output file already exists.", pathToWide(req.outputPath)));
    }

    const auto ffmpegExe = findFfmpegExecutable();
    if (ffmpegExe.empty()) {
        return VoidResult::failure(makeError(
            MediaErrorCode::DependencyMissing,
            L"ffmpeg could not be located.",
            L"Expected ffmpeg alongside Aurora Player or on PATH."));
    }

    if (worker_.joinable()) worker_.join();
    cancelRequested_.store(false);
    running_.store(true);

    worker_ = std::thread([this, req, ffmpegExe, onProgress = std::move(onProgress)]() {
        std::error_code dirEc;
        if (!req.outputPath.parent_path().empty()) {
            std::filesystem::create_directories(req.outputPath.parent_path(), dirEc);
        }

        const auto args = buildFfmpegArgs(req);
        std::string lineBuf;
        MediaTaskProgress latest;

        platform::ProcessOptions opts;
        opts.timeoutSeconds = 86400;
        opts.cancelFlag = &cancelRequested_;
        opts.workingDirectory = ffmpegExe.parent_path();
        opts.mergeStderrToStdout = true;
        opts.maxStdoutBytes = 512 * 1024;
        opts.onStdoutChunk = [&](const char* data, size_t len) {
            lineBuf.append(data, len);
            size_t nl = 0;
            while ((nl = lineBuf.find('\n')) != std::string::npos) {
                const std::string line = lineBuf.substr(0, nl);
                lineBuf.erase(0, nl + 1);
                if (line.rfind("out_time_us=", 0) == 0) {
                    try {
                        const long long us = std::stoll(line.substr(12));
                        latest.processedSeconds = static_cast<double>(us) / 1000000.0;
                        if (req.expectedDurationSec > 0.0) {
                            latest.progressPercent = std::clamp(latest.processedSeconds * 100.0 / req.expectedDurationSec, 0.0, 99.0);
                        }
                        if (onProgress) onProgress(latest);
                    } catch (...) {}
                }
            }
        };

        const auto procRes = platform::runProcess(ffmpegExe, args, opts);
        latest.finished = true;
        latest.cancelled = procRes.cancelled;
        if (!procRes.started) {
            latest.error = makeError(MediaErrorCode::DependencyMissing, L"Failed to launch FFmpeg.", {}, {}, procRes.osError);
        } else if (procRes.cancelled) {
            latest.error = makeError(MediaErrorCode::Cancelled, L"Task was cancelled by user.");
        } else if (procRes.exitCode != 0) {
            const size_t tailOff = procRes.stdoutData.size() > 2048 ? (procRes.stdoutData.size() - 2048) : 0;
            latest.error = makeError(MediaErrorCode::DecoderFailure, L"FFmpeg processing failed.",
                                     fromUtf8(procRes.stdoutData.substr(tailOff)));
        } else {
            latest.progressPercent = 100.0;
        }
        running_.store(false);
        if (onProgress) onProgress(latest);
    });

    return VoidResult::success();
}

}  // namespace aurora
