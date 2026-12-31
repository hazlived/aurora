#include "media_tasks.h"
#include "../media/media_prober.h"
#include "../streaming/ytdlp_resolver.h"
#include "../utilities/logger.h"
#include "../utilities/string_utils.h"

#include <windows.h>
#include <objbase.h>
#include <algorithm>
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
    wchar_t exePath[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    const auto appDir = std::filesystem::path(exePath).parent_path();
    if (std::filesystem::exists(appDir / L"ffmpeg.exe", ec)) return appDir / L"ffmpeg.exe";

#ifdef AURORA_SOURCE_DIR
    const auto devFfmpeg = std::filesystem::path(AURORA_SOURCE_DIR) / L"external" / L"ffmpeg" / L"bin" / L"ffmpeg.exe";
    if (std::filesystem::exists(devFfmpeg, ec)) return devFfmpeg;
#endif

    // Also check relative to appDir (e.g. build/windows-msvc-release/../../external/ffmpeg/bin/ffmpeg.exe)
    const auto relDev = appDir / L".." / L".." / L"external" / L"ffmpeg" / L"bin" / L"ffmpeg.exe";
    if (std::filesystem::exists(relDev, ec)) return relDev.lexically_normal();

    wchar_t found[MAX_PATH]{};
    if (SearchPathW(nullptr, L"ffmpeg.exe", nullptr, MAX_PATH, found, nullptr) > 0) {
        return std::filesystem::path(found);
    }
    return {};
}

std::vector<std::wstring> MediaTaskRunner::buildFfmpegArgs(const MediaTaskRequest& req) {
    std::vector<std::wstring> args;
    args.push_back(req.allowOverwrite ? L"-y" : L"-n");
    args.push_back(L"-nostdin");

    if (req.kind == MediaTaskKind::ScreenCapture) {
        args.push_back(L"-f");
        args.push_back(L"gdigrab");
        args.push_back(L"-framerate");
        args.push_back(std::to_wstring(std::clamp(req.screenFps, 5, 60)));
        args.push_back(L"-i");
        args.push_back(req.inputSource.empty() ? L"desktop" : req.inputSource);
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
            args.push_back(L"-c:v"); args.push_back(L"h264_mf");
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
            args.push_back(L"-vn"); args.push_back(L"-c:a"); args.push_back(L"mp3_mf");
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
    args.push_back(req.outputPath.wstring());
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
        return VoidResult::failure(makeError(MediaErrorCode::FileNotFound, L"Source video not found.", videoFile.wstring()));
    }
    if (!allowOverwrite && std::filesystem::exists(outputPng, ec)) {
        return VoidResult::failure(makeError(MediaErrorCode::AccessDenied, L"Output file already exists.", outputPng.wstring()));
    }

    const int totalTiles = cols * rows;
    std::vector<VideoFrameBgra> tiles;
    tiles.reserve(static_cast<size_t>(totalTiles));
    int tileHeight = 0;

    for (int i = 0; i < totalTiles; ++i) {
        const double frac = (static_cast<double>(i) + 0.5) / static_cast<double>(totalTiles);
        auto frameRes = MediaProber::extractFrame(videoFile.wstring(), frac * 0.92 + 0.04, true, tileWidth);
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
    // Dark background (BGRA: 18, 20, 26, 255)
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
        return VoidResult::failure(makeError(MediaErrorCode::AccessDenied, L"Output file already exists.", req.outputPath.wstring()));
    }

    const auto ffmpegExe = findFfmpegExecutable();
    if (ffmpegExe.empty()) {
        return VoidResult::failure(makeError(
            MediaErrorCode::DependencyMissing,
            L"ffmpeg.exe could not be located.",
            L"Expected ffmpeg.exe alongside AuroraPlayer.exe or on PATH."));
    }

    if (worker_.joinable()) worker_.join();
    cancelRequested_.store(false);
    running_.store(true);

    worker_ = std::thread([this, req, ffmpegExe, onProgress = std::move(onProgress)]() {
        std::error_code dirEc;
        std::filesystem::create_directories(req.outputPath.parent_path(), dirEc);

        const auto args = buildFfmpegArgs(req);
        std::wstring cmdLine = YtdlpResolver::quoteWin32Arg(ffmpegExe.wstring());
        for (const auto& a : args) {
            cmdLine.push_back(L' ');
            cmdLine += YtdlpResolver::quoteWin32Arg(a);
        }

        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        HANDLE outRead = nullptr, outWrite = nullptr;
        if (!CreatePipe(&outRead, &outWrite, &sa, 0)) {
            running_.store(false);
            if (onProgress) {
                MediaTaskProgress p;
                p.finished = true;
                p.error = makeError(MediaErrorCode::Unknown, L"Failed to create FFmpeg pipe.");
                onProgress(p);
            }
            return;
        }
        SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0);

        STARTUPINFOW si{sizeof(si)};
        si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        si.hStdOutput = outWrite;
        si.hStdError = outWrite;
        si.wShowWindow = SW_HIDE;

        PROCESS_INFORMATION pi{};
        // Ensure bundled DLL folder (appDir) is searchable
        const std::wstring workDir = ffmpegExe.parent_path().wstring();
        const BOOL ok = CreateProcessW(ffmpegExe.c_str(), cmdLine.data(), nullptr, nullptr, TRUE,
                                       CREATE_NO_WINDOW, nullptr, workDir.c_str(), &si, &pi);
        CloseHandle(outWrite);

        if (!ok) {
            CloseHandle(outRead);
            running_.store(false);
            if (onProgress) {
                MediaTaskProgress p;
                p.finished = true;
                p.error = makeError(MediaErrorCode::DependencyMissing, L"Failed to launch FFmpeg.", {}, {}, HRESULT_FROM_WIN32(GetLastError()));
                onProgress(p);
            }
            return;
        }

        std::string buffer;
        std::string tailLog;
        bool cancelled = false;
        MediaTaskProgress latest;

        for (;;) {
            if (cancelRequested_.load()) {
                cancelled = true;
                TerminateProcess(pi.hProcess, 1);
                break;
            }
            DWORD avail = 0;
            if (PeekNamedPipe(outRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                char chunk[2048];
                DWORD rd = 0;
                if (ReadFile(outRead, chunk, sizeof(chunk), &rd, nullptr) && rd > 0) {
                    buffer.append(chunk, rd);
                    tailLog.append(chunk, rd);
                    if (tailLog.size() > 2048) tailLog.erase(0, tailLog.size() - 2048);

                    size_t nl = 0;
                    while ((nl = buffer.find('\n')) != std::string::npos) {
                        const std::string line = buffer.substr(0, nl);
                        buffer.erase(0, nl + 1);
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
                }
            }
            if (WaitForSingleObject(pi.hProcess, 60) == WAIT_OBJECT_0) break;
        }

        DWORD exitCode = 1;
        GetExitCodeProcess(pi.hProcess, &exitCode);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        CloseHandle(outRead);

        latest.finished = true;
        latest.cancelled = cancelled;
        if (cancelled) {
            latest.error = makeError(MediaErrorCode::Cancelled, L"Task was cancelled by user.");
        } else if (exitCode != 0) {
            latest.error = makeError(MediaErrorCode::DecoderFailure, L"FFmpeg processing failed.", fromUtf8(tailLog));
        } else {
            latest.progressPercent = 100.0;
        }
        running_.store(false);
        if (onProgress) onProgress(latest);
    });

    return VoidResult::success();
}

}  // namespace aurora
