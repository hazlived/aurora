#include "subtitle_helper.h"
#include "../media/media_source.h"
#include "../utilities/string_utils.h"

#include <algorithm>
#include <set>

namespace aurora {

std::vector<std::filesystem::path> discoverLocalSubtitles(const std::filesystem::path& mediaFile) {
    std::vector<std::filesystem::path> found;
    std::error_code ec;
    if (mediaFile.empty() || !std::filesystem::exists(mediaFile, ec) || !std::filesystem::is_regular_file(mediaFile, ec)) {
        return found;
    }

    const std::filesystem::path dir = mediaFile.parent_path();
    const std::wstring stemLower = toLower(mediaFile.stem().wstring());
    if (stemLower.empty()) return found;

    std::set<std::wstring> seen;
    auto scanDir = [&](const std::filesystem::path& folder, bool requireStemPrefix) {
        if (!std::filesystem::exists(folder, ec) || !std::filesystem::is_directory(folder, ec)) return;
        for (const auto& entry : std::filesystem::directory_iterator(folder, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            const std::wstring ext = toLower(entry.path().extension().wstring());
            if (!MediaSource::isSupportedSubtitleExtension(ext)) continue;
            const std::wstring candidateStem = toLower(entry.path().stem().wstring());
            if (requireStemPrefix && candidateStem.rfind(stemLower, 0) != 0) continue;
            const std::wstring canonical = toLower(entry.path().wstring());
            if (seen.insert(canonical).second) {
                found.push_back(entry.path());
            }
        }
    };

    scanDir(dir, true);
    scanDir(dir / L"Subs", false);
    scanDir(dir / L"Subtitles", false);

    std::sort(found.begin(), found.end());
    return found;
}

}  // namespace aurora
