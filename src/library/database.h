#pragma once

#include "../media/media_info.h"
#include "../playlist/playlist_manager.h"
#include "../utilities/error.h"
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

struct sqlite3;

namespace aurora {

struct LibraryItemRecord {
    std::int64_t id = 0;
    std::wstring path;
    std::wstring filename;
    std::wstring title;
    std::wstring mediaType;  // "video" or "audio"
    std::wstring container;
    std::wstring videoCodec;
    std::wstring audioCodec;
    int width = 0;
    int height = 0;
    double durationSeconds = 0.0;
    std::uint64_t fileSize = 0;
    std::wstring addedAt;
    std::wstring lastPlayedAt;
    int playCount = 0;
    bool isFavorite = false;
    bool isMissing = false;
    std::wstring thumbnailPath;
};

struct HistoryRecord {
    std::int64_t id = 0;
    std::wstring location;
    std::wstring title;
    std::wstring playedAt;
    double positionSeconds = 0.0;
    double durationSeconds = 0.0;
};

struct BookmarkRecord {
    std::int64_t id = 0;
    std::wstring location;
    std::wstring title;
    double positionSeconds = 0.0;
    std::wstring note;
    std::wstring createdAt;
};

struct NamedPlaylistRecord {
    std::int64_t id = 0;
    std::wstring name;
    bool isSmart = false;
    std::wstring smartQuery;
};

class Database {
public:
    Database() = default;
    ~Database();
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    VoidResult open(const std::filesystem::path& dbPath = {});
    void close();
    bool isOpen() const { return db_ != nullptr; }
    int schemaVersion() const;

    // Media items & streams
    Result<std::int64_t> upsertMediaItem(const std::wstring& path, const MediaInfo& info, const std::wstring& thumbPath = {});
    std::vector<LibraryItemRecord> queryLibrary(const std::wstring& filterType = L"",
                                                const std::wstring& search = L"",
                                                const std::wstring& sortBy = L"title",
                                                bool favoritesOnly = false) const;
    std::vector<LibraryItemRecord> findDuplicates() const;
    VoidResult setFavorite(const std::wstring& path, bool favorite);
    bool isFavorite(const std::wstring& path) const;
    VoidResult verifyMissingFiles();

    // History & resume
    VoidResult recordPlayback(const std::wstring& location, const std::wstring& title, double positionSec, double durationSec);
    std::vector<HistoryRecord> recentHistory(int limit = 100) const;
    std::vector<HistoryRecord> continueWatching(int limit = 30) const;
    VoidResult clearHistory();

    VoidResult saveResumePosition(const std::wstring& location, double positionSec, double durationSec);
    double loadResumePosition(const std::wstring& location) const;
    VoidResult clearResumePosition(const std::wstring& location);

    // Stream history
    VoidResult recordStreamHistory(const std::wstring& url, const std::wstring& title);

    // Bookmarks
    Result<std::int64_t> addBookmark(const std::wstring& location, const std::wstring& title, double positionSec, const std::wstring& note);
    std::vector<BookmarkRecord> listBookmarks(const std::wstring& locationFilter = L"") const;
    VoidResult removeBookmark(std::int64_t id);

    // Named playlists
    Result<std::int64_t> createPlaylist(const std::wstring& name, bool isSmart = false, const std::wstring& smartQuery = L"");
    std::vector<NamedPlaylistRecord> listPlaylists() const;
    VoidResult setPlaylistItems(std::int64_t playlistId, const std::vector<PlaylistItem>& items);
    std::vector<PlaylistItem> getPlaylistItems(std::int64_t playlistId) const;
    VoidResult deletePlaylist(std::int64_t playlistId);

private:
    VoidResult runMigrations();
    VoidResult exec(const char* sql) const;

    sqlite3* db_ = nullptr;
    std::filesystem::path dbPath_;
};

}  // namespace aurora
