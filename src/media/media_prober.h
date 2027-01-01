#pragma once

#include "media_info.h"
#include "../utilities/error.h"
#include <cstdint>
#include <filesystem>
#include <vector>

namespace aurora {

struct VideoFrameBgra {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> pixels;
};

class MediaProber {
public:
    static Result<MediaInfo> probe(const std::wstring& pathOrUrl);
    static Result<VideoFrameBgra> extractFrame(const std::wstring& filePath, double seekFractionOrSeconds, bool isFraction = true, int maxWidth = 320);
    static Result<VideoFrameBgra> decodeImageFromUrl(const std::wstring& imageUrl, int maxWidth = 320, int timeoutMs = 6000);
    static VideoFrameBgra cropAndScaleBgra(const VideoFrameBgra& src, int sx, int sy, int sw, int sh, int maxWidth = 220);
    static Result<VideoFrameBgra> extractAlbumArt(const std::wstring& filePath, int targetSize = 220);
    static VoidResult savePngFromBgra(const VideoFrameBgra& frame, const std::filesystem::path& outputPath);
};

}  // namespace aurora
