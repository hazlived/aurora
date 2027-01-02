#include "library_scanner.h"
#include "../media/media_prober.h"
#include "../media/media_source.h"
#include "../utilities/logger.h"
#include "../utilities/string_utils.h"

#ifdef _WIN32
#include <objbase.h>
#endif
#include <cstdint>
#include <cwchar>
#include <vector>

namespace aurora {
namespace {

std::wstring thumbFileNameForPath(const std::wstring& path) {
    std::uint64_t h = 14695981039346656037ULL;
    for (wchar_t c : path) {
        h ^= static_cast<std::uint64_t>(c);
        h *= 1099511628211ULL;
    }
    wchar_t buf[40]{};
    std::swprintf(buf, std::size(buf), L"%016llX.png", static_cast<unsigned long long>(h));
    return buf;
}

}  // namespace

LibraryScanner::~LibraryScanner() {
    cancel();
    if (worker_.joinable()) worker_.join();
}

void LibraryScanner::cancel() {
    cancelRequested_.store(true);
}

void LibraryScanner::startScan(const std::filesystem::path& folder,
                               Database* db,
                               const std::filesystem::path& thumbDir,
                               std::function<void(const ScanProgress&)> onProgress) {
    cancel();
    if (worker_.joinable()) worker_.join();

    cancelRequested_.store(false);
    running_.store(true);

    worker_ = std::thread([this, folder, db, thumbDir, onProgress = std::move(onProgress)]() {
#ifdef _WIN32
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
#endif
        ScanProgress prog;
        std::vector<std::filesystem::path> files;
        std::error_code ec;

        if (std::filesystem::exists(folder, ec) && std::filesystem::is_directory(folder, ec)) {
            for (auto it = std::filesystem::recursive_directory_iterator(
                     folder, std::filesystem::directory_options::skip_permission_denied, ec);
                 it != std::filesystem::recursive_directory_iterator(); ++it) {
                if (cancelRequested_.load()) break;
                if (!it->is_regular_file(ec)) continue;
                const std::wstring ext = toLower(pathToWide(it->path().extension()));
                if (MediaSource::isSupportedMediaExtension(ext)) {
                    files.push_back(it->path());
                }
            }
        }

        prog.totalFound = static_cast<int>(files.size());
        if (onProgress) onProgress(prog);

        for (const auto& file : files) {
            if (cancelRequested_.load()) {
                prog.cancelled = true;
                break;
            }
            const auto probed = MediaProber::probe(pathToWide(file));
            if (probed.succeeded()) {
                std::wstring thumbPath;
                if (probed.value.hasVideo && !thumbDir.empty()) {
                    const auto targetThumb = thumbDir / pathFromWide(thumbFileNameForPath(pathToWide(file)));
                    if (!std::filesystem::exists(targetThumb, ec)) {
                        const auto frame = MediaProber::extractFrame(pathToWide(file), 0.2, true, 320);
                        if (frame.succeeded() && MediaProber::savePngFromBgra(frame.value, targetThumb).succeeded()) {
                            thumbPath = pathToWide(targetThumb);
                        }
                    } else {
                        thumbPath = pathToWide(targetThumb);
                    }
                }
                if (db && db->isOpen()) {
                    db->upsertMediaItem(pathToWide(file), probed.value, thumbPath);
                }
                ++prog.indexed;
            } else {
                ++prog.failed;
            }
            ++prog.processed;
            if (onProgress && (prog.processed % 5 == 0 || prog.processed == prog.totalFound)) {
                onProgress(prog);
            }
        }

        prog.finished = true;
        running_.store(false);
        if (onProgress) onProgress(prog);
#ifdef _WIN32
        CoUninitialize();
#endif
    });
}

}  // namespace aurora
