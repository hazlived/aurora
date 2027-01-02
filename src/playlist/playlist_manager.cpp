#include "playlist_manager.h"
#include "../utilities/string_utils.h"

#include <algorithm>
#include <fstream>
#include <numeric>
#include <random>
#include <sstream>

namespace aurora {
namespace {

std::wstring resolveEntryPath(const std::wstring& entry, const std::filesystem::path& baseDir) {
    const std::wstring trimmed = trim(entry);
    if (trimmed.empty()) return {};
    if (trimmed.find(L"://") != std::wstring::npos) return trimmed;
    const std::filesystem::path p = pathFromWide(trimmed);
    if (p.is_absolute() || baseDir.empty()) return pathToWide(p);
    return pathToWide((baseDir / p).lexically_normal());
}

}  // namespace

void PlaylistManager::clear() {
    items_.clear();
    currentIndex_ = -1;
    shuffleOrder_.clear();
    shufflePos_ = -1;
}

void PlaylistManager::addItem(PlaylistItem item) {
    if (item.displayTitle.empty()) {
        item.displayTitle = item.source.title.empty() ? item.source.location : item.source.title;
    }
    items_.push_back(std::move(item));
    if (shuffle_) rebuildShuffleOrder();
}

void PlaylistManager::insertItem(size_t index, PlaylistItem item) {
    if (index >= items_.size()) {
        addItem(std::move(item));
        return;
    }
    if (item.displayTitle.empty()) {
        item.displayTitle = item.source.title.empty() ? item.source.location : item.source.title;
    }
    items_.insert(items_.begin() + static_cast<std::ptrdiff_t>(index), std::move(item));
    if (currentIndex_ >= static_cast<int>(index)) ++currentIndex_;
    if (shuffle_) rebuildShuffleOrder();
}

void PlaylistManager::removeItem(size_t index) {
    if (index >= items_.size()) return;
    items_.erase(items_.begin() + static_cast<std::ptrdiff_t>(index));
    if (items_.empty()) {
        currentIndex_ = -1;
    } else if (currentIndex_ == static_cast<int>(index)) {
        if (currentIndex_ >= static_cast<int>(items_.size())) currentIndex_ = static_cast<int>(items_.size()) - 1;
    } else if (currentIndex_ > static_cast<int>(index)) {
        --currentIndex_;
    }
    if (shuffle_) rebuildShuffleOrder();
}

void PlaylistManager::moveItem(size_t fromIndex, size_t toIndex) {
    if (fromIndex >= items_.size() || toIndex >= items_.size() || fromIndex == toIndex) return;
    PlaylistItem moved = std::move(items_[fromIndex]);
    items_.erase(items_.begin() + static_cast<std::ptrdiff_t>(fromIndex));
    items_.insert(items_.begin() + static_cast<std::ptrdiff_t>(toIndex), std::move(moved));
    if (currentIndex_ == static_cast<int>(fromIndex)) {
        currentIndex_ = static_cast<int>(toIndex);
    } else if (fromIndex < static_cast<size_t>(currentIndex_) && toIndex >= static_cast<size_t>(currentIndex_)) {
        --currentIndex_;
    } else if (fromIndex > static_cast<size_t>(currentIndex_) && toIndex <= static_cast<size_t>(currentIndex_)) {
        ++currentIndex_;
    }
    if (shuffle_) rebuildShuffleOrder();
}

void PlaylistManager::setCurrentIndex(int index) {
    if (index < -1 || index >= static_cast<int>(items_.size())) return;
    currentIndex_ = index;
    if (shuffle_) {
        auto it = std::find(shuffleOrder_.begin(), shuffleOrder_.end(), currentIndex_);
        if (it != shuffleOrder_.end()) {
            shufflePos_ = static_cast<int>(std::distance(shuffleOrder_.begin(), it));
        }
    }
}

const PlaylistItem* PlaylistManager::currentItem() const {
    if (currentIndex_ < 0 || currentIndex_ >= static_cast<int>(items_.size())) return nullptr;
    return &items_[static_cast<size_t>(currentIndex_)];
}

bool PlaylistManager::hasNext() const {
    if (items_.empty()) return false;
    if (repeatMode_ == RepeatMode::All || repeatMode_ == RepeatMode::One) return true;
    if (shuffle_) return shufflePos_ + 1 < static_cast<int>(shuffleOrder_.size());
    return currentIndex_ + 1 < static_cast<int>(items_.size());
}

bool PlaylistManager::hasPrevious() const {
    if (items_.empty()) return false;
    if (repeatMode_ == RepeatMode::All || repeatMode_ == RepeatMode::One) return true;
    if (shuffle_) return shufflePos_ > 0;
    return currentIndex_ > 0;
}

const PlaylistItem* PlaylistManager::next(bool manualStep) {
    if (items_.empty()) return nullptr;
    if (!manualStep && repeatMode_ == RepeatMode::One && currentIndex_ >= 0) {
        return &items_[static_cast<size_t>(currentIndex_)];
    }
    if (shuffle_) {
        if (shuffleOrder_.size() != items_.size()) rebuildShuffleOrder();
        if (shufflePos_ + 1 < static_cast<int>(shuffleOrder_.size())) {
            ++shufflePos_;
            currentIndex_ = shuffleOrder_[static_cast<size_t>(shufflePos_)];
            return currentItem();
        }
        if (repeatMode_ == RepeatMode::All && !shuffleOrder_.empty()) {
            rebuildShuffleOrder();
            shufflePos_ = 0;
            currentIndex_ = shuffleOrder_[0];
            return currentItem();
        }
        return nullptr;
    }

    if (currentIndex_ + 1 < static_cast<int>(items_.size())) {
        ++currentIndex_;
        return currentItem();
    }
    if (repeatMode_ == RepeatMode::All) {
        currentIndex_ = 0;
        return currentItem();
    }
    return nullptr;
}

const PlaylistItem* PlaylistManager::previous() {
    if (items_.empty()) return nullptr;
    if (shuffle_) {
        if (shuffleOrder_.size() != items_.size()) rebuildShuffleOrder();
        if (shufflePos_ > 0) {
            --shufflePos_;
            currentIndex_ = shuffleOrder_[static_cast<size_t>(shufflePos_)];
            return currentItem();
        }
        if (repeatMode_ == RepeatMode::All && !shuffleOrder_.empty()) {
            shufflePos_ = static_cast<int>(shuffleOrder_.size()) - 1;
            currentIndex_ = shuffleOrder_[static_cast<size_t>(shufflePos_)];
            return currentItem();
        }
        return nullptr;
    }

    if (currentIndex_ > 0) {
        --currentIndex_;
        return currentItem();
    }
    if (repeatMode_ == RepeatMode::All) {
        currentIndex_ = static_cast<int>(items_.size()) - 1;
        return currentItem();
    }
    return nullptr;
}

void PlaylistManager::setRepeatMode(RepeatMode mode) {
    repeatMode_ = mode;
}

RepeatMode PlaylistManager::cycleRepeatMode() {
    switch (repeatMode_) {
    case RepeatMode::Off: repeatMode_ = RepeatMode::All; break;
    case RepeatMode::All: repeatMode_ = RepeatMode::One; break;
    case RepeatMode::One: repeatMode_ = RepeatMode::Off; break;
    }
    return repeatMode_;
}

void PlaylistManager::setShuffle(bool enabled) {
    shuffle_ = enabled;
    if (shuffle_) rebuildShuffleOrder();
}

void PlaylistManager::rebuildShuffleOrder() {
    shuffleOrder_.resize(items_.size());
    std::iota(shuffleOrder_.begin(), shuffleOrder_.end(), 0);
    if (shuffleOrder_.size() > 1) {
        std::random_device rd;
        std::mt19937 gen(rd());
        std::shuffle(shuffleOrder_.begin(), shuffleOrder_.end(), gen);
        if (currentIndex_ >= 0) {
            auto it = std::find(shuffleOrder_.begin(), shuffleOrder_.end(), currentIndex_);
            if (it != shuffleOrder_.end()) std::iter_swap(shuffleOrder_.begin(), it);
            shufflePos_ = 0;
        } else {
            shufflePos_ = -1;
        }
    } else {
        shufflePos_ = shuffleOrder_.empty() ? -1 : 0;
    }
}

Result<std::vector<PlaylistItem>> PlaylistManager::parseM3uContent(const std::wstring& content, const std::filesystem::path& baseDir) {
    std::vector<PlaylistItem> out;
    std::wstringstream ss(content);
    std::wstring line;
    std::wstring pendingTitle;
    double pendingDuration = 0.0;

    while (std::getline(ss, line)) {
        line = trim(line);
        if (line.empty()) continue;
        if (line.rfind(L"#EXTM3U", 0) == 0) continue;
        if (line.rfind(L"#EXTINF:", 0) == 0) {
            const size_t comma = line.find(L',');
            if (comma != std::wstring::npos) {
                try {
                    pendingDuration = std::stod(line.substr(8, comma - 8));
                } catch (...) {
                    pendingDuration = 0.0;
                }
                pendingTitle = trim(line.substr(comma + 1));
            }
            continue;
        }
        if (line.front() == L'#') continue;

        const std::wstring resolved = resolveEntryPath(line, baseDir);
        const auto parsed = MediaSource::parse(resolved);
        PlaylistItem item;
        if (parsed.succeeded()) {
            item.source = parsed.value;
        } else {
            item.source.location = resolved;
            item.source.kind = (resolved.find(L"://") != std::wstring::npos)
                ? MediaSourceKind::DirectUrl
                : MediaSourceKind::LocalFile;
        }
        item.displayTitle = !pendingTitle.empty() ? pendingTitle : pathToWide(pathFromWide(resolved).filename());
        item.durationSeconds = std::max(0.0, pendingDuration);
        out.push_back(std::move(item));
        pendingTitle.clear();
        pendingDuration = 0.0;
    }
    return Result<std::vector<PlaylistItem>>::success(std::move(out));
}

Result<std::vector<PlaylistItem>> PlaylistManager::parsePlsContent(const std::wstring& content, const std::filesystem::path& baseDir) {
    std::vector<std::wstring> files;
    std::vector<std::wstring> titles;
    std::wstringstream ss(content);
    std::wstring line;
    while (std::getline(ss, line)) {
        line = trim(line);
        const size_t eq = line.find(L'=');
        if (eq == std::wstring::npos) continue;
        const std::wstring key = toLower(line.substr(0, eq));
        const std::wstring val = trim(line.substr(eq + 1));
        if (key.rfind(L"file", 0) == 0 && key.size() > 4) {
            try {
                const size_t idx = std::stoul(key.substr(4));
                if (idx >= 1 && idx <= 10000) {
                    if (files.size() < idx) files.resize(idx);
                    files[idx - 1] = val;
                }
            } catch (...) {}
        } else if (key.rfind(L"title", 0) == 0 && key.size() > 5) {
            try {
                const size_t idx = std::stoul(key.substr(5));
                if (idx >= 1 && idx <= 10000) {
                    if (titles.size() < idx) titles.resize(idx);
                    titles[idx - 1] = val;
                }
            } catch (...) {}
        }
    }

    std::vector<PlaylistItem> out;
    for (size_t i = 0; i < files.size(); ++i) {
        if (files[i].empty()) continue;
        const std::wstring resolved = resolveEntryPath(files[i], baseDir);
        const auto parsed = MediaSource::parse(resolved);
        PlaylistItem item;
        if (parsed.succeeded()) item.source = parsed.value;
        else {
            item.source.location = resolved;
            item.source.kind = (resolved.find(L"://") != std::wstring::npos)
                ? MediaSourceKind::DirectUrl
                : MediaSourceKind::LocalFile;
        }
        item.displayTitle = (i < titles.size() && !titles[i].empty())
            ? titles[i]
            : pathToWide(pathFromWide(resolved).filename());
        out.push_back(std::move(item));
    }
    return Result<std::vector<PlaylistItem>>::success(std::move(out));
}

Result<std::vector<PlaylistItem>> PlaylistManager::loadFromFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return Result<std::vector<PlaylistItem>>::failure(makeError(
            MediaErrorCode::FileNotFound, L"Could not open playlist file.", pathToWide(path)));
    }
    std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (raw.size() >= 3 && static_cast<unsigned char>(raw[0]) == 0xEF &&
        static_cast<unsigned char>(raw[1]) == 0xBB && static_cast<unsigned char>(raw[2]) == 0xBF) {
        raw.erase(0, 3);
    }
    const std::wstring content = fromUtf8(raw);
    const std::wstring ext = toLower(pathToWide(path.extension()));
    if (ext == L".pls") {
        return parsePlsContent(content, path.parent_path());
    }
    return parseM3uContent(content, path.parent_path());
}

VoidResult PlaylistManager::saveToFile(const std::vector<PlaylistItem>& items, const std::filesystem::path& path) {
    std::ofstream out(path, std::ios::binary);
    if (!out) {
        return VoidResult::failure(makeError(
            MediaErrorCode::AccessDenied, L"Could not write playlist file.", pathToWide(path)));
    }
    const std::wstring ext = toLower(pathToWide(path.extension()));
    std::ostringstream ss;
    if (ext == L".pls") {
        ss << "[playlist]\r\n";
        for (size_t i = 0; i < items.size(); ++i) {
            ss << "File" << (i + 1) << "=" << toUtf8(items[i].source.location) << "\r\n";
            ss << "Title" << (i + 1) << "=" << toUtf8(items[i].displayTitle) << "\r\n";
            if (items[i].durationSeconds > 0.0) {
                ss << "Length" << (i + 1) << "=" << static_cast<int>(items[i].durationSeconds) << "\r\n";
            }
        }
        ss << "NumberOfEntries=" << items.size() << "\r\nVersion=2\r\n";
    } else {
        ss << "#EXTM3U\r\n";
        for (const auto& item : items) {
            ss << "#EXTINF:" << static_cast<int>(item.durationSeconds) << "," << toUtf8(item.displayTitle) << "\r\n";
            ss << toUtf8(item.source.location) << "\r\n";
        }
    }
    const std::string data = ss.str();
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    return VoidResult::success();
}

}  // namespace aurora
