#pragma once

#include "../utilities/error.h"
#include <atomic>
#include <filesystem>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace aurora {

enum class MediaTaskKind {
    ConvertMp4 = 0,
    RemuxMkv,
    ExtractAudioFlac,
    ExtractAudioAac,
    ExtractAudioMp3,
    RecordStream,
    ScreenCapture
};

struct MediaTaskRequest {
    MediaTaskKind kind = MediaTaskKind::ConvertMp4;
    std::wstring inputSource;
    std::filesystem::path outputPath;
    bool allowOverwrite = false;
    double expectedDurationSec = 0.0;
    int screenFps = 30;
    int maxDurationSec = 0;  // 0 = until user stops
};

struct MediaTaskProgress {
    double progressPercent = 0.0;
    double processedSeconds = 0.0;
    bool finished = false;
    bool cancelled = false;
    MediaError error{};
};

class MediaTaskRunner {
public:
    MediaTaskRunner() = default;
    ~MediaTaskRunner();

    static std::filesystem::path findFfmpegExecutable();
    static std::vector<std::wstring> buildFfmpegArgs(const MediaTaskRequest& req);
    static VoidResult generateContactSheet(const std::filesystem::path& videoFile,
                                           const std::filesystem::path& outputPng,
                                           int cols = 3,
                                           int rows = 3,
                                           int tileWidth = 320,
                                           bool allowOverwrite = false);

    VoidResult start(const MediaTaskRequest& req, std::function<void(const MediaTaskProgress&)> onProgress);
    void cancel();
    bool isRunning() const { return running_.load(); }

private:
    std::atomic_bool running_{false};
    std::atomic_bool cancelRequested_{false};
    std::thread worker_;
};

}  // namespace aurora
