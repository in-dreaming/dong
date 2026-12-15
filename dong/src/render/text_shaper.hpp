#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <list>
#include <unordered_map>
#include <functional>
#include <utility>
#include "../core/dong_threading.hpp"

namespace dong::render {

struct TextShapeRequest {
    std::string text;
    std::string font_family;
    std::string font_weight;
    std::string font_style;        // CSS font-style: normal/italic/oblique
    float font_size = 16.0f;       // 目标像素字号
    std::string lang;              // HTML lang attribute (e.g., "en", "zh", "tr")

    float origin_x = 0.0f;
    float origin_y = 0.0f;
};

struct ShapedGlyph {
    uint32_t glyph_id = 0;
    float pen_x_units = 0.0f;       // design units，基线起点 x
    float pen_y_units = 0.0f;       // design units，基线起点 y
    float advance_x_units = 0.0f;   // design units，水平方向 advance
    uint32_t cluster = 0;           // 输入文本中的 UTF-8 字节偏移
    uint16_t font_path_index = 0;   // 指向 ShapedText::font_paths 的索引（支持字体回退）
    uint32_t units_per_em = 0;      // 该字体的 units_per_em
};

struct ShapedText {
    // 字体路径表：索引 0 为主字体；后续为回退字体。
    std::vector<std::string> font_paths;

    // 为了兼容旧代码：主字体路径（等价于 font_paths[0]）。
    std::string font_path;

    uint32_t units_per_em = 0;      // 主字体的 EM 单位
    float scale_to_pixels = 1.0f;   // font_size / units_per_em（用于下游缩放）
    
    float ascent_units = 0.0f;     // design units
    float descent_units = 0.0f;    // design units
    float line_height_units = 0.0f;// design units
    float width_units = 0.0f;      // design units
    
    std::vector<ShapedGlyph> glyphs;
};

// Lightweight handle for HarfBuzz text shaping.
// Holds no per-instance threads or mutexes so stack-local construction is free.
class TextShaper {
public:
    TextShaper() = default;
    ~TextShaper() = default;

    bool shape(const TextShapeRequest& request, ShapedText& out_text);

    // Pre-warm the shared shaped-text LRU cache with multiple requests.
    // Returns the number of cache misses (newly shaped texts).
    size_t prewarmCache(const std::vector<TextShapeRequest>& requests);

    // Optional shared background shaping worker (lazily started on demand).
    void submitBackgroundRequests(std::vector<TextShapeRequest> requests);
    void startBackgroundThread();
    void stopBackgroundThread();
    bool isBackgroundThreadRunning() const;

    void clearShapedCache();
    static void clearAllCaches();
    size_t shapedCacheSize() const;

    // Safely compute font_size / units_per_em, guarding units_per_em == 0 (e.g. bitmap-only fonts)
    // and non-finite/non-positive font sizes so callers never receive Inf or NaN.
    static float computeScaleToPixels(float font_size, uint32_t units_per_em) noexcept;

private:
    static constexpr size_t kMaxShapedCacheEntries = 2048;
};

// 优化策略4：文本测量缓存
// 用于缓存 layout 阶段的文本宽度/高度测量结果，避免重复 shaping
struct TextMeasureCacheKey {
    std::string text;
    std::string font_family;
    std::string font_weight;
    std::string font_style;
    float font_size;
    float letter_spacing_em;
    float word_spacing_px;
    
    bool operator==(const TextMeasureCacheKey& other) const {
        return text == other.text &&
               font_family == other.font_family &&
               font_weight == other.font_weight &&
               font_style == other.font_style &&
               font_size == other.font_size &&
               letter_spacing_em == other.letter_spacing_em &&
               word_spacing_px == other.word_spacing_px;
    }
};

struct TextMeasureCacheKeyHash {
    std::size_t operator()(const TextMeasureCacheKey& k) const {
        std::size_t h = std::hash<std::string>{}(k.text);
        h ^= std::hash<std::string>{}(k.font_family) << 1;
        h ^= std::hash<std::string>{}(k.font_weight) << 2;
        h ^= std::hash<std::string>{}(k.font_style) << 3;
        h ^= std::hash<float>{}(k.font_size) << 4;
        h ^= std::hash<float>{}(k.letter_spacing_em) << 5;
        h ^= std::hash<float>{}(k.word_spacing_px) << 6;
        return h;
    }
};

struct TextMeasureResult {
    float content_width_px = 0.0f;
    float line_height_px = 0.0f;
    float baseline_from_top_px = 0.0f;
    float ascent_units = 0.0f;
    float descent_units = 0.0f;
    float line_height_units = 0.0f;
    float scale_to_pixels = 1.0f;
    size_t glyph_count = 0;
    int space_count = 0;
    bool valid = false;
};

class TextMeasureCache {
public:
    static TextMeasureCache& instance() {
        static TextMeasureCache cache;
        return cache;
    }
    
    // 查找缓存，如果命中返回 true 并填充 result（并更新 LRU 顺序）
    bool lookup(const TextMeasureCacheKey& key, TextMeasureResult& result) const {
        dong::LockGuard<dong::Mutex> lock(mutex_);
        auto it = cache_.find(key);
        if (it != cache_.end()) {
            lru_list_.splice(lru_list_.begin(), lru_list_, it->second);
            result = it->second->second;
            ++hit_count_;
            return true;
        }
        ++miss_count_;
        return false;
    }
    
    // 插入缓存（有界 O(1) LRU 淘汰，避免整表清空抖动）
    void insert(const TextMeasureCacheKey& key, const TextMeasureResult& result) {
        dong::LockGuard<dong::Mutex> lock(mutex_);
        if (max_entries_ == 0) {
            return;
        }
        auto it = cache_.find(key);
        if (it != cache_.end()) {
            it->second->second = result;
            lru_list_.splice(lru_list_.begin(), lru_list_, it->second);
            return;
        }
        while (cache_.size() >= max_entries_ && !lru_list_.empty()) {
            cache_.erase(lru_list_.back().first);
            lru_list_.pop_back();
        }
        lru_list_.emplace_front(key, result);
        cache_[lru_list_.front().first] = lru_list_.begin();
    }
    
    // 清空缓存
    void clear() {
        dong::LockGuard<dong::Mutex> lock(mutex_);
        cache_.clear();
        lru_list_.clear();
    }
    
    // 统计信息
    size_t size() const {
        dong::LockGuard<dong::Mutex> lock(mutex_);
        return cache_.size();
    }
    size_t hitCount() const {
        dong::LockGuard<dong::Mutex> lock(mutex_);
        return hit_count_;
    }
    size_t missCount() const {
        dong::LockGuard<dong::Mutex> lock(mutex_);
        return miss_count_;
    }
    float hitRate() const {
        dong::LockGuard<dong::Mutex> lock(mutex_);
        size_t total = hit_count_ + miss_count_;
        return total > 0 ? static_cast<float>(hit_count_) / total : 0.0f;
    }
    
    void setMaxEntries(size_t max) {
        dong::LockGuard<dong::Mutex> lock(mutex_);
        max_entries_ = max;
        while (cache_.size() > max_entries_ && !lru_list_.empty()) {
            cache_.erase(lru_list_.back().first);
            lru_list_.pop_back();
        }
    }
    
private:
    TextMeasureCache() = default;

    using LruEntry = std::pair<TextMeasureCacheKey, TextMeasureResult>;
    using LruList = std::list<LruEntry>;

    mutable dong::Mutex mutex_;
    mutable LruList lru_list_;
    std::unordered_map<TextMeasureCacheKey, LruList::iterator, TextMeasureCacheKeyHash> cache_;
    size_t max_entries_ = 10000;
    mutable size_t hit_count_ = 0;
    mutable size_t miss_count_ = 0;
};

} // namespace dong::render
