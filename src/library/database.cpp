#include "database.h"
#include "../platform/platform.h"
#include "../utilities/logger.h"
#include "../utilities/string_utils.h"

#ifdef _WIN32
#include <winsqlite/winsqlite3.h>
#else
#include <sqlite3.h>
#endif
#include <chrono>
#include <cstdint>
#include <ctime>
#include <cwchar>
#include <filesystem>
#include <unordered_map>

namespace aurora {
namespace {

struct StmtGuard {
    sqlite3_stmt* stmt = nullptr;
    ~StmtGuard() {
        if (stmt) sqlite3_finalize(stmt);
    }
};

std::wstring utcNowIso8601() {
    const std::time_t tt = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm tmUtc{};
#ifdef _WIN32
    gmtime_s(&tmUtc, &tt);
#else
    gmtime_r(&tt, &tmUtc);
#endif
    wchar_t buf[32]{};
    std::swprintf(buf, std::size(buf), L"%04d-%02d-%02dT%02d:%02d:%02d",
                  tmUtc.tm_year + 1900, tmUtc.tm_mon + 1, tmUtc.tm_mday,
                  tmUtc.tm_hour, tmUtc.tm_min, tmUtc.tm_sec);
    return buf;
}

void bindText(sqlite3_stmt* stmt, int idx, const std::wstring& val) {
    const std::string utf8 = toUtf8(val);
    sqlite3_bind_text(stmt, idx, utf8.c_str(), static_cast<int>(utf8.size()), SQLITE_TRANSIENT);
}

std::wstring colText(sqlite3_stmt* stmt, int col) {
    const unsigned char* txt = sqlite3_column_text(stmt, col);
    return txt ? fromUtf8(reinterpret_cast<const char*>(txt)) : std::wstring{};
}

}  // namespace

Database::~Database() { close(); }

VoidResult Database::open(const std::filesystem::path& dbPath) {
    close();
    std::filesystem::path target = dbPath;
    if (target.empty()) {
        target = platform::dataDir() / L"library.db";
    }
    std::error_code ec;
    std::filesystem::create_directories(target.parent_path(), ec);

    const std::string utf8Path = toUtf8(pathToWide(target));
    if (sqlite3_open_v2(utf8Path.c_str(), &db_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK) {
        const std::wstring errMsg = db_ ? fromUtf8(sqlite3_errmsg(db_)) : L"Unknown SQLite open error";
        close();
        return VoidResult::failure(makeError(MediaErrorCode::DatabaseError, L"Failed to open media library database.", errMsg));
    }
    dbPath_ = target;
    sqlite3_busy_timeout(db_, 3000);
    exec("PRAGMA foreign_keys = ON;");
    exec("PRAGMA journal_mode = WAL;");
    return runMigrations();
}

void Database::close() {
    if (db_) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
}

VoidResult Database::exec(const char* sql) const {
    if (!db_) return VoidResult::failure(makeError(MediaErrorCode::DatabaseError, L"Database is not open."));
    char* errMsg = nullptr;
    const int rc = sqlite3_exec(db_, sql, nullptr, nullptr, &errMsg);
    if (rc != SQLITE_OK) {
        const std::wstring msg = errMsg ? fromUtf8(errMsg) : L"sqlite3_exec failed";
        if (errMsg) sqlite3_free(errMsg);
        return VoidResult::failure(makeError(MediaErrorCode::DatabaseError, L"Database operation failed.", msg));
    }
    return VoidResult::success();
}

int Database::schemaVersion() const {
    if (!db_) return 0;
    StmtGuard st;
    if (sqlite3_prepare_v2(db_, "SELECT COALESCE(MAX(version), 0) FROM schema_migrations;", -1, &st.stmt, nullptr) != SQLITE_OK) {
        return 0;
    }
    if (sqlite3_step(st.stmt) == SQLITE_ROW) return sqlite3_column_int(st.stmt, 0);
    return 0;
}

VoidResult Database::runMigrations() {
    auto res = exec(
        "CREATE TABLE IF NOT EXISTS schema_migrations ("
        "  version INTEGER PRIMARY KEY,"
        "  applied_at TEXT NOT NULL"
        ");");
    if (!res.succeeded()) return res;

    const int ver = schemaVersion();
    if (ver < 1) {
        const char* v1Sql =
            "BEGIN IMMEDIATE;"
            "CREATE TABLE IF NOT EXISTS media_items ("
            "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "  path TEXT NOT NULL UNIQUE,"
            "  filename TEXT NOT NULL,"
            "  title TEXT NOT NULL,"
            "  media_type TEXT NOT NULL,"
            "  container TEXT,"
            "  video_codec TEXT,"
            "  audio_codec TEXT,"
            "  width INTEGER DEFAULT 0,"
            "  height INTEGER DEFAULT 0,"
            "  duration_sec REAL DEFAULT 0,"
            "  file_size INTEGER DEFAULT 0,"
            "  added_at TEXT NOT NULL,"
            "  last_played_at TEXT,"
            "  play_count INTEGER DEFAULT 0,"
            "  is_favorite INTEGER DEFAULT 0,"
            "  is_missing INTEGER DEFAULT 0"
            ");"
            "CREATE TABLE IF NOT EXISTS media_streams ("
            "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "  media_item_id INTEGER NOT NULL REFERENCES media_items(id) ON DELETE CASCADE,"
            "  stream_index INTEGER NOT NULL,"
            "  stream_type TEXT NOT NULL,"
            "  codec TEXT,"
            "  language TEXT,"
            "  title TEXT,"
            "  width INTEGER DEFAULT 0,"
            "  height INTEGER DEFAULT 0,"
            "  sample_rate INTEGER DEFAULT 0,"
            "  channels INTEGER DEFAULT 0"
            ");"
            "CREATE TABLE IF NOT EXISTS playback_history ("
            "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "  media_item_id INTEGER REFERENCES media_items(id) ON DELETE SET NULL,"
            "  location TEXT NOT NULL,"
            "  title TEXT NOT NULL,"
            "  played_at TEXT NOT NULL,"
            "  position_sec REAL DEFAULT 0,"
            "  duration_sec REAL DEFAULT 0"
            ");"
            "CREATE TABLE IF NOT EXISTS resume_positions ("
            "  location TEXT PRIMARY KEY,"
            "  position_sec REAL NOT NULL,"
            "  duration_sec REAL NOT NULL,"
            "  updated_at TEXT NOT NULL"
            ");"
            "CREATE TABLE IF NOT EXISTS playlists ("
            "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "  name TEXT NOT NULL UNIQUE,"
            "  is_smart INTEGER DEFAULT 0,"
            "  smart_query TEXT,"
            "  created_at TEXT NOT NULL"
            ");"
            "CREATE TABLE IF NOT EXISTS playlist_items ("
            "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "  playlist_id INTEGER NOT NULL REFERENCES playlists(id) ON DELETE CASCADE,"
            "  position INTEGER NOT NULL,"
            "  location TEXT NOT NULL,"
            "  title TEXT NOT NULL,"
            "  duration_sec REAL DEFAULT 0"
            ");"
            "CREATE TABLE IF NOT EXISTS bookmarks ("
            "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "  location TEXT NOT NULL,"
            "  title TEXT NOT NULL,"
            "  position_sec REAL NOT NULL,"
            "  note TEXT,"
            "  created_at TEXT NOT NULL"
            ");"
            "CREATE TABLE IF NOT EXISTS user_preferences ("
            "  key TEXT PRIMARY KEY,"
            "  value TEXT NOT NULL"
            ");"
            "CREATE TABLE IF NOT EXISTS stream_history ("
            "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "  url TEXT NOT NULL UNIQUE,"
            "  title TEXT,"
            "  last_opened_at TEXT NOT NULL"
            ");"
            "CREATE TABLE IF NOT EXISTS thumbnail_cache ("
            "  location TEXT PRIMARY KEY,"
            "  thumb_path TEXT NOT NULL,"
            "  updated_at TEXT NOT NULL"
            ");"
            "CREATE INDEX IF NOT EXISTS idx_media_items_type ON media_items(media_type);"
            "CREATE INDEX IF NOT EXISTS idx_media_items_title ON media_items(title);"
            "CREATE INDEX IF NOT EXISTS idx_history_played ON playback_history(played_at DESC);"
            "CREATE INDEX IF NOT EXISTS idx_bookmarks_loc ON bookmarks(location);"
            "CREATE INDEX IF NOT EXISTS idx_playlist_items_pid ON playlist_items(playlist_id, position);"
            "INSERT INTO schema_migrations(version, applied_at) VALUES(1, datetime('now'));"
            "COMMIT;";
        res = exec(v1Sql);
        if (!res.succeeded()) {
            exec("ROLLBACK;");
            return res;
        }
    }
    return VoidResult::success();
}

Result<std::int64_t> Database::upsertMediaItem(const std::wstring& path, const MediaInfo& info, const std::wstring& thumbPath) {
    if (!db_) return Result<std::int64_t>::failure(makeError(MediaErrorCode::DatabaseError, L"Database is not open."));
    const std::filesystem::path fsPath = pathFromWide(path);
    const std::wstring filename = pathToWide(fsPath.filename());
    const std::wstring title = !info.title.empty() ? info.title : pathToWide(fsPath.stem());
    const std::wstring mediaType = info.hasVideo ? L"video" : L"audio";
    const double durationSec = static_cast<double>(info.duration100ns) / 10000000.0;
    const std::wstring now = utcNowIso8601();

    {
        StmtGuard st;
        const char* sql =
            "INSERT INTO media_items(path, filename, title, media_type, container, video_codec, audio_codec, "
            "  width, height, duration_sec, file_size, added_at, is_missing) "
            "VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12, 0) "
            "ON CONFLICT(path) DO UPDATE SET "
            "  filename=excluded.filename, title=excluded.title, media_type=excluded.media_type, "
            "  container=excluded.container, video_codec=excluded.video_codec, audio_codec=excluded.audio_codec, "
            "  width=excluded.width, height=excluded.height, duration_sec=excluded.duration_sec, "
            "  file_size=excluded.file_size, is_missing=0;";
        if (sqlite3_prepare_v2(db_, sql, -1, &st.stmt, nullptr) != SQLITE_OK) {
            return Result<std::int64_t>::failure(makeError(MediaErrorCode::DatabaseError, L"Failed to prepare upsertMediaItem."));
        }
        bindText(st.stmt, 1, path);
        bindText(st.stmt, 2, filename);
        bindText(st.stmt, 3, title);
        bindText(st.stmt, 4, mediaType);
        bindText(st.stmt, 5, info.container);
        bindText(st.stmt, 6, info.videoCodec);
        bindText(st.stmt, 7, info.audioCodec);
        sqlite3_bind_int(st.stmt, 8, info.videoWidth);
        sqlite3_bind_int(st.stmt, 9, info.videoHeight);
        sqlite3_bind_double(st.stmt, 10, durationSec);
        sqlite3_bind_int64(st.stmt, 11, static_cast<sqlite3_int64>(info.fileSizeBytes));
        bindText(st.stmt, 12, now);
        if (sqlite3_step(st.stmt) != SQLITE_DONE) {
            return Result<std::int64_t>::failure(makeError(MediaErrorCode::DatabaseError, L"Failed to save media item."));
        }
    }

    std::int64_t itemId = 0;
    {
        StmtGuard idSt;
        if (sqlite3_prepare_v2(db_, "SELECT id FROM media_items WHERE path=?1;", -1, &idSt.stmt, nullptr) == SQLITE_OK) {
            bindText(idSt.stmt, 1, path);
            if (sqlite3_step(idSt.stmt) == SQLITE_ROW) itemId = sqlite3_column_int64(idSt.stmt, 0);
        }
    }

    if (itemId > 0) {
        StmtGuard delSt;
        if (sqlite3_prepare_v2(db_, "DELETE FROM media_streams WHERE media_item_id=?1;", -1, &delSt.stmt, nullptr) == SQLITE_OK) {
            sqlite3_bind_int64(delSt.stmt, 1, itemId);
            sqlite3_step(delSt.stmt);
        }
        for (const auto& s : info.streams) {
            StmtGuard insSt;
            if (sqlite3_prepare_v2(db_,
                    "INSERT INTO media_streams(media_item_id, stream_index, stream_type, codec, language, title, width, height, sample_rate, channels) "
                    "VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10);",
                    -1, &insSt.stmt, nullptr) == SQLITE_OK) {
                sqlite3_bind_int64(insSt.stmt, 1, itemId);
                sqlite3_bind_int(insSt.stmt, 2, s.index);
                const wchar_t* stype = s.type == TrackType::Video ? L"video" : (s.type == TrackType::Audio ? L"audio" : L"subtitle");
                bindText(insSt.stmt, 3, stype);
                bindText(insSt.stmt, 4, s.codec);
                bindText(insSt.stmt, 5, s.language);
                bindText(insSt.stmt, 6, s.title);
                sqlite3_bind_int(insSt.stmt, 7, s.width);
                sqlite3_bind_int(insSt.stmt, 8, s.height);
                sqlite3_bind_int(insSt.stmt, 9, s.sampleRate);
                sqlite3_bind_int(insSt.stmt, 10, s.channels);
                sqlite3_step(insSt.stmt);
            }
        }
    }

    if (!thumbPath.empty()) {
        StmtGuard thSt;
        if (sqlite3_prepare_v2(db_,
                "INSERT INTO thumbnail_cache(location, thumb_path, updated_at) VALUES(?1,?2,?3) "
                "ON CONFLICT(location) DO UPDATE SET thumb_path=excluded.thumb_path, updated_at=excluded.updated_at;",
                -1, &thSt.stmt, nullptr) == SQLITE_OK) {
            bindText(thSt.stmt, 1, path);
            bindText(thSt.stmt, 2, thumbPath);
            bindText(thSt.stmt, 3, now);
            sqlite3_step(thSt.stmt);
        }
    }
    return Result<std::int64_t>::success(itemId);
}

std::vector<LibraryItemRecord> Database::queryLibrary(const std::wstring& filterType,
                                                      const std::wstring& search,
                                                      const std::wstring& sortBy,
                                                      bool favoritesOnly) const {
    std::vector<LibraryItemRecord> out;
    if (!db_) return out;

    std::string orderClause = "m.title COLLATE NOCASE ASC";
    if (sortBy == L"recent") orderClause = "m.added_at DESC";
    else if (sortBy == L"duration") orderClause = "m.duration_sec DESC";
    else if (sortBy == L"size") orderClause = "m.file_size DESC";

    std::string sql =
        "SELECT m.id, m.path, m.filename, m.title, m.media_type, m.container, m.video_codec, m.audio_codec, "
        "       m.width, m.height, m.duration_sec, m.file_size, m.added_at, COALESCE(m.last_played_at,''), "
        "       m.play_count, m.is_favorite, m.is_missing, COALESCE(t.thumb_path,'') "
        "FROM media_items m "
        "LEFT JOIN thumbnail_cache t ON t.location = m.path "
        "WHERE 1=1 ";
    if (!filterType.empty()) sql += "AND m.media_type = ?1 ";
    if (favoritesOnly) sql += "AND m.is_favorite = 1 ";
    if (!search.empty()) sql += "AND (m.title LIKE ?2 OR m.filename LIKE ?2 OR m.path LIKE ?2) ";
    sql += "ORDER BY " + orderClause + " LIMIT 1000;";

    StmtGuard st;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &st.stmt, nullptr) != SQLITE_OK) return out;
    if (!filterType.empty()) bindText(st.stmt, 1, filterType);
    if (!search.empty()) bindText(st.stmt, 2, L"%" + search + L"%");

    while (sqlite3_step(st.stmt) == SQLITE_ROW) {
        LibraryItemRecord r;
        r.id = sqlite3_column_int64(st.stmt, 0);
        r.path = colText(st.stmt, 1);
        r.filename = colText(st.stmt, 2);
        r.title = colText(st.stmt, 3);
        r.mediaType = colText(st.stmt, 4);
        r.container = colText(st.stmt, 5);
        r.videoCodec = colText(st.stmt, 6);
        r.audioCodec = colText(st.stmt, 7);
        r.width = sqlite3_column_int(st.stmt, 8);
        r.height = sqlite3_column_int(st.stmt, 9);
        r.durationSeconds = sqlite3_column_double(st.stmt, 10);
        r.fileSize = static_cast<std::uint64_t>(sqlite3_column_int64(st.stmt, 11));
        r.addedAt = colText(st.stmt, 12);
        r.lastPlayedAt = colText(st.stmt, 13);
        r.playCount = sqlite3_column_int(st.stmt, 14);
        r.isFavorite = sqlite3_column_int(st.stmt, 15) != 0;
        r.isMissing = sqlite3_column_int(st.stmt, 16) != 0;
        r.thumbnailPath = colText(st.stmt, 17);
        out.push_back(std::move(r));
    }
    return out;
}

std::vector<LibraryItemRecord> Database::findDuplicates() const {
    std::vector<LibraryItemRecord> out;
    if (!db_) return out;
    const char* sql =
        "SELECT m.id, m.path, m.filename, m.title, m.media_type, m.container, m.video_codec, m.audio_codec, "
        "       m.width, m.height, m.duration_sec, m.file_size, m.added_at, COALESCE(m.last_played_at,''), "
        "       m.play_count, m.is_favorite, m.is_missing, '' "
        "FROM media_items m "
        "WHERE m.file_size > 0 AND EXISTS ("
        "  SELECT 1 FROM media_items m2 WHERE m2.id != m.id AND m2.file_size = m.file_size AND ABS(m2.duration_sec - m.duration_sec) < 0.5"
        ") ORDER BY m.file_size DESC, m.path ASC;";
    StmtGuard st;
    if (sqlite3_prepare_v2(db_, sql, -1, &st.stmt, nullptr) != SQLITE_OK) return out;
    while (sqlite3_step(st.stmt) == SQLITE_ROW) {
        LibraryItemRecord r;
        r.id = sqlite3_column_int64(st.stmt, 0);
        r.path = colText(st.stmt, 1);
        r.filename = colText(st.stmt, 2);
        r.title = colText(st.stmt, 3);
        r.mediaType = colText(st.stmt, 4);
        r.durationSeconds = sqlite3_column_double(st.stmt, 10);
        r.fileSize = static_cast<std::uint64_t>(sqlite3_column_int64(st.stmt, 11));
        out.push_back(std::move(r));
    }
    return out;
}

VoidResult Database::setFavorite(const std::wstring& path, bool favorite) {
    if (!db_) return VoidResult::failure(makeError(MediaErrorCode::DatabaseError, L"Database is not open."));
    StmtGuard st;
    if (sqlite3_prepare_v2(db_, "UPDATE media_items SET is_favorite=?1 WHERE path=?2;", -1, &st.stmt, nullptr) != SQLITE_OK) {
        return VoidResult::failure(makeError(MediaErrorCode::DatabaseError, L"Failed to update favorite."));
    }
    sqlite3_bind_int(st.stmt, 1, favorite ? 1 : 0);
    bindText(st.stmt, 2, path);
    sqlite3_step(st.stmt);
    return VoidResult::success();
}

bool Database::isFavorite(const std::wstring& path) const {
    if (!db_) return false;
    StmtGuard st;
    if (sqlite3_prepare_v2(db_, "SELECT is_favorite FROM media_items WHERE path=?1;", -1, &st.stmt, nullptr) != SQLITE_OK) {
        return false;
    }
    bindText(st.stmt, 1, path);
    if (sqlite3_step(st.stmt) == SQLITE_ROW) return sqlite3_column_int(st.stmt, 0) != 0;
    return false;
}

VoidResult Database::verifyMissingFiles() {
    if (!db_) return VoidResult::failure(makeError(MediaErrorCode::DatabaseError, L"Database is not open."));
    const auto items = queryLibrary();
    std::error_code ec;
    for (const auto& item : items) {
        const bool exists = std::filesystem::exists(item.path, ec);
        if (exists == item.isMissing) {
            StmtGuard st;
            if (sqlite3_prepare_v2(db_, "UPDATE media_items SET is_missing=?1 WHERE id=?2;", -1, &st.stmt, nullptr) == SQLITE_OK) {
                sqlite3_bind_int(st.stmt, 1, exists ? 0 : 1);
                sqlite3_bind_int64(st.stmt, 2, item.id);
                sqlite3_step(st.stmt);
            }
        }
    }
    return VoidResult::success();
}

VoidResult Database::recordPlayback(const std::wstring& location, const std::wstring& title, double positionSec, double durationSec) {
    if (!db_ || location.empty()) return VoidResult::success();
    const std::wstring now = utcNowIso8601();
    const std::wstring safeLoc = (location.find(L"://") != std::wstring::npos) ? sanitizeUrlForLog(location) : location;

    StmtGuard st;
    if (sqlite3_prepare_v2(db_,
            "INSERT INTO playback_history(media_item_id, location, title, played_at, position_sec, duration_sec) "
            "VALUES((SELECT id FROM media_items WHERE path=?1), ?1, ?2, ?3, ?4, ?5);",
            -1, &st.stmt, nullptr) != SQLITE_OK) {
        return VoidResult::failure(makeError(MediaErrorCode::DatabaseError, L"Failed to record playback history."));
    }
    bindText(st.stmt, 1, safeLoc);
    bindText(st.stmt, 2, title.empty() ? pathToWide(pathFromWide(safeLoc).filename()) : title);
    bindText(st.stmt, 3, now);
    sqlite3_bind_double(st.stmt, 4, positionSec);
    sqlite3_bind_double(st.stmt, 5, durationSec);
    sqlite3_step(st.stmt);

    StmtGuard up;
    if (sqlite3_prepare_v2(db_, "UPDATE media_items SET last_played_at=?1, play_count=play_count+1 WHERE path=?2;", -1, &up.stmt, nullptr) == SQLITE_OK) {
        bindText(up.stmt, 1, now);
        bindText(up.stmt, 2, safeLoc);
        sqlite3_step(up.stmt);
    }
    return VoidResult::success();
}

std::vector<HistoryRecord> Database::recentHistory(int limit) const {
    std::vector<HistoryRecord> out;
    if (!db_) return out;
    StmtGuard st;
    if (sqlite3_prepare_v2(db_,
            "SELECT id, location, title, played_at, position_sec, duration_sec FROM playback_history ORDER BY id DESC LIMIT ?1;",
            -1, &st.stmt, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_int(st.stmt, 1, limit);
    while (sqlite3_step(st.stmt) == SQLITE_ROW) {
        HistoryRecord h;
        h.id = sqlite3_column_int64(st.stmt, 0);
        h.location = colText(st.stmt, 1);
        h.title = colText(st.stmt, 2);
        h.playedAt = colText(st.stmt, 3);
        h.positionSeconds = sqlite3_column_double(st.stmt, 4);
        h.durationSeconds = sqlite3_column_double(st.stmt, 5);
        out.push_back(std::move(h));
    }
    return out;
}

std::vector<HistoryRecord> Database::continueWatching(int limit) const {
    std::vector<HistoryRecord> out;
    if (!db_) return out;
    StmtGuard st;
    if (sqlite3_prepare_v2(db_,
            "SELECT 0, r.location, COALESCE(m.title, r.location), r.updated_at, r.position_sec, r.duration_sec "
            "FROM resume_positions r LEFT JOIN media_items m ON m.path = r.location "
            "WHERE r.position_sec > 3.0 AND r.duration_sec > 10.0 "
            "ORDER BY r.updated_at DESC LIMIT ?1;",
            -1, &st.stmt, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_int(st.stmt, 1, limit);
    while (sqlite3_step(st.stmt) == SQLITE_ROW) {
        HistoryRecord h;
        h.location = colText(st.stmt, 1);
        h.title = colText(st.stmt, 2);
        h.playedAt = colText(st.stmt, 3);
        h.positionSeconds = sqlite3_column_double(st.stmt, 4);
        h.durationSeconds = sqlite3_column_double(st.stmt, 5);
        out.push_back(std::move(h));
    }
    return out;
}

VoidResult Database::clearHistory() {
    return exec("DELETE FROM playback_history;");
}

VoidResult Database::saveResumePosition(const std::wstring& location, double positionSec, double durationSec) {
    if (!db_ || location.empty()) return VoidResult::success();
    StmtGuard st;
    if (sqlite3_prepare_v2(db_,
            "INSERT INTO resume_positions(location, position_sec, duration_sec, updated_at) VALUES(?1,?2,?3,?4) "
            "ON CONFLICT(location) DO UPDATE SET position_sec=excluded.position_sec, duration_sec=excluded.duration_sec, updated_at=excluded.updated_at;",
            -1, &st.stmt, nullptr) != SQLITE_OK) {
        return VoidResult::failure(makeError(MediaErrorCode::DatabaseError, L"Failed to save resume position."));
    }
    bindText(st.stmt, 1, location);
    sqlite3_bind_double(st.stmt, 2, positionSec);
    sqlite3_bind_double(st.stmt, 3, durationSec);
    bindText(st.stmt, 4, utcNowIso8601());
    sqlite3_step(st.stmt);
    return VoidResult::success();
}

double Database::loadResumePosition(const std::wstring& location) const {
    if (!db_ || location.empty()) return 0.0;
    StmtGuard st;
    if (sqlite3_prepare_v2(db_, "SELECT position_sec FROM resume_positions WHERE location=?1;", -1, &st.stmt, nullptr) != SQLITE_OK) {
        return 0.0;
    }
    bindText(st.stmt, 1, location);
    if (sqlite3_step(st.stmt) == SQLITE_ROW) return sqlite3_column_double(st.stmt, 0);
    return 0.0;
}

VoidResult Database::clearResumePosition(const std::wstring& location) {
    if (!db_ || location.empty()) return VoidResult::success();
    StmtGuard st;
    if (sqlite3_prepare_v2(db_, "DELETE FROM resume_positions WHERE location=?1;", -1, &st.stmt, nullptr) == SQLITE_OK) {
        bindText(st.stmt, 1, location);
        sqlite3_step(st.stmt);
    }
    return VoidResult::success();
}

VoidResult Database::recordStreamHistory(const std::wstring& url, const std::wstring& title) {
    if (!db_ || url.empty()) return VoidResult::success();
    StmtGuard st;
    if (sqlite3_prepare_v2(db_,
            "INSERT INTO stream_history(url, title, last_opened_at) VALUES(?1,?2,?3) "
            "ON CONFLICT(url) DO UPDATE SET title=excluded.title, last_opened_at=excluded.last_opened_at;",
            -1, &st.stmt, nullptr) == SQLITE_OK) {
        bindText(st.stmt, 1, sanitizeUrlForLog(url));
        bindText(st.stmt, 2, title);
        bindText(st.stmt, 3, utcNowIso8601());
        sqlite3_step(st.stmt);
    }
    return VoidResult::success();
}

Result<std::int64_t> Database::addBookmark(const std::wstring& location, const std::wstring& title, double positionSec, const std::wstring& note) {
    if (!db_) return Result<std::int64_t>::failure(makeError(MediaErrorCode::DatabaseError, L"Database is not open."));
    StmtGuard st;
    if (sqlite3_prepare_v2(db_,
            "INSERT INTO bookmarks(location, title, position_sec, note, created_at) VALUES(?1,?2,?3,?4,?5);",
            -1, &st.stmt, nullptr) != SQLITE_OK) {
        return Result<std::int64_t>::failure(makeError(MediaErrorCode::DatabaseError, L"Failed to add bookmark."));
    }
    bindText(st.stmt, 1, location);
    bindText(st.stmt, 2, title);
    sqlite3_bind_double(st.stmt, 3, positionSec);
    bindText(st.stmt, 4, note);
    bindText(st.stmt, 5, utcNowIso8601());
    if (sqlite3_step(st.stmt) != SQLITE_DONE) {
        return Result<std::int64_t>::failure(makeError(MediaErrorCode::DatabaseError, L"Failed to store bookmark."));
    }
    return Result<std::int64_t>::success(sqlite3_last_insert_rowid(db_));
}

std::vector<BookmarkRecord> Database::listBookmarks(const std::wstring& locationFilter) const {
    std::vector<BookmarkRecord> out;
    if (!db_) return out;
    const std::string sql = locationFilter.empty()
        ? "SELECT id, location, title, position_sec, COALESCE(note,''), created_at FROM bookmarks ORDER BY id DESC LIMIT 500;"
        : "SELECT id, location, title, position_sec, COALESCE(note,''), created_at FROM bookmarks WHERE location=?1 ORDER BY position_sec ASC;";
    StmtGuard st;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &st.stmt, nullptr) != SQLITE_OK) return out;
    if (!locationFilter.empty()) bindText(st.stmt, 1, locationFilter);
    while (sqlite3_step(st.stmt) == SQLITE_ROW) {
        BookmarkRecord b;
        b.id = sqlite3_column_int64(st.stmt, 0);
        b.location = colText(st.stmt, 1);
        b.title = colText(st.stmt, 2);
        b.positionSeconds = sqlite3_column_double(st.stmt, 3);
        b.note = colText(st.stmt, 4);
        b.createdAt = colText(st.stmt, 5);
        out.push_back(std::move(b));
    }
    return out;
}

VoidResult Database::removeBookmark(std::int64_t id) {
    if (!db_) return VoidResult::success();
    StmtGuard st;
    if (sqlite3_prepare_v2(db_, "DELETE FROM bookmarks WHERE id=?1;", -1, &st.stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(st.stmt, 1, id);
        sqlite3_step(st.stmt);
    }
    return VoidResult::success();
}

Result<std::int64_t> Database::createPlaylist(const std::wstring& name, bool isSmart, const std::wstring& smartQuery) {
    if (!db_) return Result<std::int64_t>::failure(makeError(MediaErrorCode::DatabaseError, L"Database is not open."));
    StmtGuard st;
    if (sqlite3_prepare_v2(db_,
            "INSERT INTO playlists(name, is_smart, smart_query, created_at) VALUES(?1,?2,?3,?4) "
            "ON CONFLICT(name) DO UPDATE SET is_smart=excluded.is_smart, smart_query=excluded.smart_query;",
            -1, &st.stmt, nullptr) != SQLITE_OK) {
        return Result<std::int64_t>::failure(makeError(MediaErrorCode::DatabaseError, L"Failed to create playlist."));
    }
    bindText(st.stmt, 1, name);
    sqlite3_bind_int(st.stmt, 2, isSmart ? 1 : 0);
    bindText(st.stmt, 3, smartQuery);
    bindText(st.stmt, 4, utcNowIso8601());
    if (sqlite3_step(st.stmt) != SQLITE_DONE) {
        return Result<std::int64_t>::failure(makeError(MediaErrorCode::DatabaseError, L"Failed to save playlist."));
    }
    StmtGuard sel;
    if (sqlite3_prepare_v2(db_, "SELECT id FROM playlists WHERE name=?1;", -1, &sel.stmt, nullptr) == SQLITE_OK) {
        bindText(sel.stmt, 1, name);
        if (sqlite3_step(sel.stmt) == SQLITE_ROW) return Result<std::int64_t>::success(sqlite3_column_int64(sel.stmt, 0));
    }
    return Result<std::int64_t>::success(sqlite3_last_insert_rowid(db_));
}

std::vector<NamedPlaylistRecord> Database::listPlaylists() const {
    std::vector<NamedPlaylistRecord> out;
    if (!db_) return out;
    StmtGuard st;
    if (sqlite3_prepare_v2(db_, "SELECT id, name, is_smart, COALESCE(smart_query,'') FROM playlists ORDER BY is_smart DESC, name ASC;", -1, &st.stmt, nullptr) != SQLITE_OK) {
        return out;
    }
    while (sqlite3_step(st.stmt) == SQLITE_ROW) {
        NamedPlaylistRecord p;
        p.id = sqlite3_column_int64(st.stmt, 0);
        p.name = colText(st.stmt, 1);
        p.isSmart = sqlite3_column_int(st.stmt, 2) != 0;
        p.smartQuery = colText(st.stmt, 3);
        out.push_back(std::move(p));
    }
    return out;
}

VoidResult Database::setPlaylistItems(std::int64_t playlistId, const std::vector<PlaylistItem>& items) {
    if (!db_) return VoidResult::failure(makeError(MediaErrorCode::DatabaseError, L"Database is not open."));
    exec("BEGIN IMMEDIATE;");
    {
        StmtGuard del;
        if (sqlite3_prepare_v2(db_, "DELETE FROM playlist_items WHERE playlist_id=?1;", -1, &del.stmt, nullptr) == SQLITE_OK) {
            sqlite3_bind_int64(del.stmt, 1, playlistId);
            sqlite3_step(del.stmt);
        }
    }
    for (size_t i = 0; i < items.size(); ++i) {
        StmtGuard ins;
        if (sqlite3_prepare_v2(db_,
                "INSERT INTO playlist_items(playlist_id, position, location, title, duration_sec) VALUES(?1,?2,?3,?4,?5);",
                -1, &ins.stmt, nullptr) == SQLITE_OK) {
            sqlite3_bind_int64(ins.stmt, 1, playlistId);
            sqlite3_bind_int(ins.stmt, 2, static_cast<int>(i));
            bindText(ins.stmt, 3, items[i].source.location);
            bindText(ins.stmt, 4, items[i].displayTitle);
            sqlite3_bind_double(ins.stmt, 5, items[i].durationSeconds);
            sqlite3_step(ins.stmt);
        }
    }
    return exec("COMMIT;");
}

std::vector<PlaylistItem> Database::getPlaylistItems(std::int64_t playlistId) const {
    std::vector<PlaylistItem> out;
    if (!db_) return out;
    StmtGuard st;
    if (sqlite3_prepare_v2(db_,
            "SELECT location, title, duration_sec FROM playlist_items WHERE playlist_id=?1 ORDER BY position ASC;",
            -1, &st.stmt, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_int64(st.stmt, 1, playlistId);
    while (sqlite3_step(st.stmt) == SQLITE_ROW) {
        PlaylistItem item;
        const std::wstring loc = colText(st.stmt, 0);
        const auto parsed = MediaSource::parse(loc);
        if (parsed.succeeded()) item.source = parsed.value;
        else {
            item.source.location = loc;
            item.source.kind = (loc.find(L"://") != std::wstring::npos) ? MediaSourceKind::DirectUrl : MediaSourceKind::LocalFile;
        }
        item.displayTitle = colText(st.stmt, 1);
        item.durationSeconds = sqlite3_column_double(st.stmt, 2);
        out.push_back(std::move(item));
    }
    return out;
}

VoidResult Database::deletePlaylist(std::int64_t playlistId) {
    if (!db_) return VoidResult::success();
    StmtGuard st;
    if (sqlite3_prepare_v2(db_, "DELETE FROM playlists WHERE id=?1;", -1, &st.stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(st.stmt, 1, playlistId);
        sqlite3_step(st.stmt);
    }
    return VoidResult::success();
}

}  // namespace aurora
