#pragma once

#include "../media/media_source.h"
#include "../utilities/error.h"
#include <filesystem>
#include <string>
#include <vector>

namespace aurora {

enum class RepeatMode { Off = 0, One = 1, All = 2 };

struct PlaylistItem {
    MediaSource source;
    std::wstring displayTitle;
    double durationSeconds = 0.0;
};

class PlaylistManager {
public:
    void clear();
    void addItem(PlaylistItem item);
    void insertItem(size_t index, PlaylistItem item);
    void removeItem(size_t index);
    void moveItem(size_t fromIndex, size_t toIndex);

    size_t count() const { return items_.size(); }
    bool empty() const { return items_.empty(); }
    const std::vector<PlaylistItem>& items() const { return items_; }

    int currentIndex() const { return currentIndex_; }
    void setCurrentIndex(int index);
    const PlaylistItem* currentItem() const;

    bool hasNext() const;
    bool hasPrevious() const;
    const PlaylistItem* next(bool manualStep = false);
    const PlaylistItem* previous();

    RepeatMode repeatMode() const { return repeatMode_; }
    void setRepeatMode(RepeatMode mode);
    RepeatMode cycleRepeatMode();

    bool shuffle() const { return shuffle_; }
    void setShuffle(bool enabled);

    static Result<std::vector<PlaylistItem>> loadFromFile(const std::filesystem::path& path);
    static VoidResult saveToFile(const std::vector<PlaylistItem>& items, const std::filesystem::path& path);
    static Result<std::vector<PlaylistItem>> parseM3uContent(const std::wstring& content, const std::filesystem::path& baseDir = {});
    static Result<std::vector<PlaylistItem>> parsePlsContent(const std::wstring& content, const std::filesystem::path& baseDir = {});

private:
    void rebuildShuffleOrder();

    std::vector<PlaylistItem> items_;
    int currentIndex_ = -1;
    RepeatMode repeatMode_ = RepeatMode::Off;
    bool shuffle_ = false;
    std::vector<int> shuffleOrder_;
    int shufflePos_ = -1;
};

}  // namespace aurora
