#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace dong::core {

// Lightweight file-mtime watcher for Dong v2 HTML + linked CSS live reload.
// Zero threads, zero global state; Wasm builds degrade cleanly to a no-op.
class LiveReloaderV2 {
public:
    LiveReloaderV2() = default;

    void reset();
    void watchHtmlFile(std::string_view html_path);
    void addWatchedAsset(std::string_view file_path);

    bool isEnabled() const noexcept { return !html_path_.empty(); }
    const std::string& htmlPath() const noexcept { return html_path_; }

    // Polls watched files (debounced to >= 150ms). Returns true when any watched
    // file's modification time or size changed since the last check.
    bool pollChanged();

private:
    struct WatchedEntry {
        std::string path;
        int64_t mtime_ns = 0;
        uint64_t file_size = 0;
        bool existed = false;
    };

    static bool statFile(const std::string& path, int64_t& out_mtime_ns, uint64_t& out_size) noexcept;

    std::string html_path_;
    std::vector<WatchedEntry> entries_;
    int64_t last_poll_ns_ = 0;
};

} // namespace dong::core
