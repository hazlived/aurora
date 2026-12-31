#pragma once

#include "database.h"
#include <atomic>
#include <filesystem>
#include <functional>
#include <thread>

namespace aurora {

struct ScanProgress {
    int totalFound = 0;
    int processed = 0;
    int indexed = 0;
    int failed = 0;
    bool finished = false;
    bool cancelled = false;
};

class LibraryScanner {
public:
    LibraryScanner() = default;
    ~LibraryScanner();

    void startScan(const std::filesystem::path& folder,
                   Database* db,
                   const std::filesystem::path& thumbDir,
                   std::function<void(const ScanProgress&)> onProgress);
    void cancel();
    bool isRunning() const { return running_.load(); }

private:
    std::atomic_bool running_{false};
    std::atomic_bool cancelRequested_{false};
    std::thread worker_;
};

}  // namespace aurora
