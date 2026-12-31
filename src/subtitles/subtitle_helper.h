#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace aurora {

std::vector<std::filesystem::path> discoverLocalSubtitles(const std::filesystem::path& mediaFile);

}  // namespace aurora
