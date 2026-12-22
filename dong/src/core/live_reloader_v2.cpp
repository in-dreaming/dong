#include "live_reloader_v2.hpp"

#include <chrono>
#include <filesystem>

namespace dong::core {
namespace {

int64_t steadyNowNs() noexcept {
    using namespace std::chrono;
    return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
}

} // namespace

void LiveReloaderV2::reset() {
    html_path_.clear();
    entries_.clear();
    last_poll_ns_ = 0;
}

bool LiveReloaderV2::statFile(const std::string& path,
                              int64_t& out_mtime_ns,
                              uint64_t& out_size) noexcept {
#if defined(__wasm__)
    (void)path;
    out_mtime_ns = 0;
    out_size = 0;
    return false;
#else
    std::error_code ec;
    const auto st = std::filesystem::status(path, ec);
    if (ec || !std::filesystem::is_regular_file(st)) {
        out_mtime_ns = 0;
        out_size = 0;
        return false;
    }
    const auto wt = std::filesystem::last_write_time(path, ec);
    if (ec) {
        out_mtime_ns = 0;
        out_size = 0;
        return false;
    }
    const auto sz = std::filesystem::file_size(path, ec);
    out_mtime_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(wt.time_since_epoch()).count();
    out_size = ec ? 0u : static_cast<uint64_t>(sz);
    return true;
#endif
}

void LiveReloaderV2::watchHtmlFile(std::string_view html_path) {
    reset();
    if (html_path.empty()) return;
    html_path_.assign(html_path);
    addWatchedAsset(html_path);
    last_poll_ns_ = steadyNowNs();
}

void LiveReloaderV2::addWatchedAsset(std::string_view file_path) {
    if (file_path.empty()) return;
    std::string p(file_path);
    for (const auto& e : entries_) {
        if (e.path == p) return;
    }
    WatchedEntry e{};
    e.path = std::move(p);
    e.existed = statFile(e.path, e.mtime_ns, e.file_size);
    entries_.push_back(std::move(e));
}

bool LiveReloaderV2::pollChanged() {
    if (entries_.empty()) return false;
#if defined(__wasm__)
    return false;
#else
    const int64_t now = steadyNowNs();
    constexpr int64_t kDebounceNs = 150000000LL; // 150ms
    if (last_poll_ns_ > 0 && (now - last_poll_ns_) < kDebounceNs) {
        return false;
    }
    last_poll_ns_ = now;

    bool changed = false;
    for (auto& e : entries_) {
        int64_t mt = 0;
        uint64_t sz = 0;
        const bool exists = statFile(e.path, mt, sz);
        if (exists != e.existed || (exists && (mt != e.mtime_ns || sz != e.file_size))) {
            e.existed = exists;
            e.mtime_ns = mt;
            e.file_size = sz;
            changed = true;
        }
    }
    return changed;
#endif
}

} // namespace dong::core
