#include "text_shaper.hpp"

#include "embedded_fallback_font.hpp"
#include "font_metrics.hpp"
#include "font_resolver.hpp"
#include "dong_platform.h"
#include "dong_host_text.h"

#include <hb-ft.h>
#include <hb.h>
#include <ft2build.h>
#include FT_FREETYPE_H

#include "../core/log.h"
#include "../core/dong_threading.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <list>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#if !defined(__wasm__)
#include <condition_variable>
#include <mutex>
#include <thread>
#endif

namespace dong::render {

namespace {

// Approximate CSS `line-height: normal` as ~1.2 * font-size.
constexpr float kDefaultLineHeightMultiplier = 1.2f;
constexpr uint32_t kHostUnitsPerEm = 1000u;
constexpr float kHostMeasureRefPx = 64.0f;

size_t encodeUtf8Codepoint(uint32_t cp, char out[4]) {
    if (cp >= 0xD800u && cp <= 0xDFFFu) {
        out[0] = '?';
        return 1;
    }
    if (cp <= 0x7Fu) {
        out[0] = static_cast<char>(cp);
        return 1;
    }
    if (cp <= 0x7FFu) {
        out[0] = static_cast<char>(0xC0u | (cp >> 6));
        out[1] = static_cast<char>(0x80u | (cp & 0x3Fu));
        return 2;
    }
    if (cp <= 0xFFFFu) {
        out[0] = static_cast<char>(0xE0u | (cp >> 12));
        out[1] = static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu));
        out[2] = static_cast<char>(0x80u | (cp & 0x3Fu));
        return 3;
    }
    if (cp <= 0x10FFFFu) {
        out[0] = static_cast<char>(0xF0u | (cp >> 18));
        out[1] = static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu));
        out[2] = static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu));
        out[3] = static_cast<char>(0x80u | (cp & 0x3Fu));
        return 4;
    }
    out[0] = '?';
    return 1;
}

// Helper function to set language on HarfBuzz buffer
void setHbLanguage(hb_buffer_t* buffer, const std::string& lang) {
    if (lang.empty()) {
        return;  // Use default language guessing
    }

    // HarfBuzz expects BCP 47 language tags (e.g., "en-US", "tr")
    // The lang attribute already follows BCP 47 format
    hb_language_t hb_lang = hb_language_from_string(lang.c_str(), -1);
    if (hb_lang != HB_LANGUAGE_INVALID) {
        hb_buffer_set_language(buffer, hb_lang);
    }
}

struct Utf8DecodeResult {
    uint32_t codepoint = 0;
    uint8_t length = 0;
    bool ok = false;
};

Utf8DecodeResult decodeUtf8At(const std::string& text, size_t byte_index) {
    Utf8DecodeResult r{};
    if (byte_index >= text.size()) {
        return r;
    }

    const uint8_t b0 = static_cast<uint8_t>(text[byte_index]);
    if ((b0 & 0x80u) == 0u) {
        r.codepoint = b0;
        r.length = 1;
        r.ok = true;
        return r;
    }

    int needed = 0;
    uint32_t cp = 0;
    uint32_t min_cp = 0;
    if ((b0 & 0xE0u) == 0xC0u) {
        needed = 2;
        cp = (b0 & 0x1Fu);
        min_cp = 0x80u;
    } else if ((b0 & 0xF0u) == 0xE0u) {
        needed = 3;
        cp = (b0 & 0x0Fu);
        min_cp = 0x800u;
    } else if ((b0 & 0xF8u) == 0xF0u) {
        needed = 4;
        cp = (b0 & 0x07u);
        min_cp = 0x10000u;
    } else {
        // Invalid leading byte.
        r.length = 1;
        return r;
    }

    if (byte_index + static_cast<size_t>(needed) > text.size()) {
        // Truncated sequence.
        r.length = 1;
        return r;
    }

    for (int i = 1; i < needed; ++i) {
        const uint8_t bx = static_cast<uint8_t>(text[byte_index + static_cast<size_t>(i)]);
        if ((bx & 0xC0u) != 0x80u) {
            r.length = 1;
            return r;
        }
        cp = (cp << 6) | (bx & 0x3Fu);
    }

    // Reject overlong encodings, UTF-16 surrogates (U+D800..U+DFFF), and codepoints > U+10FFFF.
    if (cp < min_cp || (cp >= 0xD800u && cp <= 0xDFFFu) || cp > 0x10FFFFu) {
        r.length = 1;
        return r;
    }

    r.codepoint = cp;
    r.length = static_cast<uint8_t>(needed);
    r.ok = true;
    return r;
}

uint32_t extractCodepoint(const std::string& text, size_t byte_index) {
    Utf8DecodeResult r = decodeUtf8At(text, byte_index);
    return r.ok ? r.codepoint : 0;
}

struct ShaperDebugFlags {
    bool glyphs = false;
    bool ft = false;
};

ShaperDebugFlags getDebugFlags() {
    static const ShaperDebugFlags kFlags = []() {
        ShaperDebugFlags f{};
        f.glyphs = (std::getenv("DONG_DEBUG_TEXT_SHAPER_GLYPHS") != nullptr);
        f.ft = (std::getenv("DONG_DEBUG_TEXT_SHAPER_FT") != nullptr);
        return f;
    }();
    return kFlags;
}

struct ShapedCacheKey {
    std::string text;
    std::string font_family;
    std::string font_weight;
    std::string font_style;
    float font_size;
    std::string lang;

    bool operator==(const ShapedCacheKey& o) const {
        return text == o.text && font_family == o.font_family &&
               font_weight == o.font_weight && font_style == o.font_style &&
               font_size == o.font_size && lang == o.lang;
    }
};

struct ShapedCacheKeyHash {
    std::size_t operator()(const ShapedCacheKey& k) const {
        std::size_t h = std::hash<std::string>{}(k.text);
        h ^= std::hash<std::string>{}(k.font_family) + 0x9e3779b9 + (h << 6) + (h >> 2);
        h ^= std::hash<std::string>{}(k.font_weight) + 0x9e3779b9 + (h << 6) + (h >> 2);
        h ^= std::hash<std::string>{}(k.font_style)  + 0x9e3779b9 + (h << 6) + (h >> 2);
        h ^= std::hash<float>{}(k.font_size)         + 0x9e3779b9 + (h << 6) + (h >> 2);
        h ^= std::hash<std::string>{}(k.lang)        + 0x9e3779b9 + (h << 6) + (h >> 2);
        return h;
    }
};

struct ShapedLruCache {
    using Entry = std::pair<ShapedCacheKey, ShapedText>;
    using List = std::list<Entry>;
    List lru_list;
    std::unordered_map<ShapedCacheKey, List::iterator, ShapedCacheKeyHash> index;

    bool get(const ShapedCacheKey& key, ShapedText& out_text) {
        auto it = index.find(key);
        if (it == index.end()) {
            return false;
        }
        lru_list.splice(lru_list.begin(), lru_list, it->second);
        out_text = it->second->second;
        return true;
    }

    bool contains(const ShapedCacheKey& key) const {
        return index.find(key) != index.end();
    }

    void put(const ShapedCacheKey& key, const ShapedText& value, size_t max_entries) {
        if (max_entries == 0) {
            return;
        }
        auto it = index.find(key);
        if (it != index.end()) {
            it->second->second = value;
            lru_list.splice(lru_list.begin(), lru_list, it->second);
            return;
        }
        while (index.size() >= max_entries && !lru_list.empty()) {
            index.erase(lru_list.back().first);
            lru_list.pop_back();
        }
        lru_list.emplace_front(key, value);
        index[lru_list.front().first] = lru_list.begin();
    }

    void clear() {
        index.clear();
        lru_list.clear();
    }

    size_t size() const {
        return index.size();
    }
};

dong::Mutex& getShapeMutex() {
    static dong::Mutex s_shape_mutex;
    return s_shape_mutex;
}

ShapedLruCache& getShapedCache() {
    static ShapedLruCache s_cache;
    return s_cache;
}

// Wasm-side C++ glyph-width & coverage cache for DongHostTextProvider ("host://...").
// Avoids repeated Wasm->JS crossings for recurring ASCII & CJK glyphs.
struct HostFontMetricsEntry {
    float ascent_units = 820.0f;
    float descent_units = -200.0f;
    float line_height_units = 1200.0f;
};

struct HostGlyphCacheKey {
    std::string host_path;
    uint32_t codepoint = 0;

    bool operator==(const HostGlyphCacheKey& o) const {
        return codepoint == o.codepoint && host_path == o.host_path;
    }
};

struct HostGlyphCacheKeyHash {
    std::size_t operator()(const HostGlyphCacheKey& k) const {
        std::size_t h = std::hash<std::string>{}(k.host_path);
        h ^= std::hash<uint32_t>{}(k.codepoint) + 0x9e3779b9 + (h << 6) + (h >> 2);
        return h;
    }
};

struct HostTextCache {
    static constexpr size_t kMaxFontMetricsEntries = 512;
    static constexpr size_t kMaxGlyphEntries = 8192;
    std::unordered_map<std::string, HostFontMetricsEntry> font_metrics;
    std::unordered_map<HostGlyphCacheKey, float, HostGlyphCacheKeyHash> glyph_advances;
    std::unordered_map<HostGlyphCacheKey, bool, HostGlyphCacheKeyHash> codepoint_support;

    void clear() {
        font_metrics.clear();
        glyph_advances.clear();
        codepoint_support.clear();
    }
};

HostTextCache& getHostTextCache() {
    static HostTextCache s_cache;
    return s_cache;
}

bool hostProviderHandlesCodepointLocked(DongHostTextProvider* provider,
                                        const std::string& host_path,
                                        const std::string& family,
                                        uint32_t codepoint) {
    if (!provider || !provider->vtable) {
        return false;
    }
    auto& cache = getHostTextCache();
    HostGlyphCacheKey key{host_path, codepoint};
    auto it = cache.codepoint_support.find(key);
    if (it != cache.codepoint_support.end()) {
        return it->second;
    }
    const bool ok = dong_host_text_can_handle(provider, codepoint, family.c_str()) != 0;
    if (cache.codepoint_support.size() >= HostTextCache::kMaxGlyphEntries) {
        cache.codepoint_support.clear();
    }
    cache.codepoint_support.emplace(std::move(key), ok);
    return ok;
}

HostFontMetricsEntry getHostFontMetricsLocked(DongHostTextProvider* provider,
                                              const std::string& host_path,
                                              const std::string& family,
                                              int weight,
                                              bool italic) {
    auto& cache = getHostTextCache();
    auto it = cache.font_metrics.find(host_path);
    if (it != cache.font_metrics.end()) {
        return it->second;
    }
    HostFontMetricsEntry entry{};
    DongHostTextMetrics m{};
    if (dong_host_text_measure(provider, "Hg", 2, family.c_str(), weight, italic ? 1 : 0, kHostMeasureRefPx, &m)) {
        const float px_to_units = static_cast<float>(kHostUnitsPerEm) / kHostMeasureRefPx;
        if (std::isfinite(m.ascent_px) && m.ascent_px > 0.0f) {
            entry.ascent_units = m.ascent_px * px_to_units;
        }
        if (std::isfinite(m.descent_px)) {
            const float signed_desc = (m.descent_px > 0.0f) ? -m.descent_px : m.descent_px;
            if (signed_desc < 0.0f) {
                entry.descent_units = signed_desc * px_to_units;
            }
        }
        if (std::isfinite(m.line_height_px) && m.line_height_px > 0.0f) {
            entry.line_height_units = m.line_height_px * px_to_units;
        } else {
            entry.line_height_units = (entry.ascent_units - entry.descent_units) * 1.15f;
        }
    }
    if (cache.font_metrics.size() >= HostTextCache::kMaxFontMetricsEntries) {
        cache.font_metrics.clear();
    }
    cache.font_metrics.emplace(host_path, entry);
    return entry;
}

float getHostGlyphAdvanceUnitsLocked(DongHostTextProvider* provider,
                                     const std::string& host_path,
                                     const std::string& family,
                                     int weight,
                                     bool italic,
                                     uint32_t codepoint) {
    auto& cache = getHostTextCache();
    HostGlyphCacheKey key{host_path, codepoint};
    auto it = cache.glyph_advances.find(key);
    if (it != cache.glyph_advances.end()) {
        return it->second;
    }

    char utf8[4];
    const size_t utf8_len = encodeUtf8Codepoint(codepoint, utf8);
    float adv_units = (codepoint >= 0x2E80u) ? 1000.0f : 600.0f;
    DongHostTextMetrics m{};
    if (dong_host_text_measure(provider, utf8, utf8_len, family.c_str(), weight, italic ? 1 : 0, kHostMeasureRefPx, &m) &&
        std::isfinite(m.width_px) && m.width_px >= 0.0f) {
        adv_units = m.width_px * (static_cast<float>(kHostUnitsPerEm) / kHostMeasureRefPx);
    }

    if (cache.glyph_advances.size() >= HostTextCache::kMaxGlyphEntries) {
        cache.glyph_advances.clear();
    }
    cache.glyph_advances.emplace(std::move(key), adv_units);
    return adv_units;
}

#if !defined(__wasm__)
class SharedBackgroundShaperWorker {
public:
    static SharedBackgroundShaperWorker& instance() {
        static SharedBackgroundShaperWorker s_worker;
        return s_worker;
    }

    ~SharedBackgroundShaperWorker() {
        stop();
    }

    void submit(std::vector<TextShapeRequest> requests) {
        std::lock_guard<std::mutex> lock(mutex_);
        requests_.insert(requests_.end(),
                         std::make_move_iterator(requests.begin()),
                         std::make_move_iterator(requests.end()));
        cv_.notify_one();
    }

    void start() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (running_) return;
        running_ = true;
        thread_ = std::thread([this]() { run(); });
    }

    void stop() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!running_) return;
            running_ = false;
        }
        cv_.notify_one();
        if (thread_.joinable()) {
            thread_.join();
        }
    }

    bool isRunning() const {
        return running_.load();
    }

private:
    void run() {
        TextShaper shaper;
        ShapedText dummy;
        while (running_) {
            std::vector<TextShapeRequest> batch;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                cv_.wait(lock, [this]() {
                    return !requests_.empty() || !running_;
                });
                if (!running_) break;
                batch = std::move(requests_);
                requests_.clear();
            }
            for (const auto& req : batch) {
                if (!running_) break;
                shaper.shape(req, dummy);
            }
        }
    }

    std::mutex mutex_;
    std::condition_variable cv_;
    std::vector<TextShapeRequest> requests_;
    std::thread thread_;
    std::atomic<bool> running_{false};
};
#endif

struct CachedFontInfo {
    ScopedFTFace scoped_face;
    FT_Face face = nullptr;
    hb_font_t* hb_font = nullptr;
    uint32_t units_per_em = 0;

    CachedFontInfo() = default;
    CachedFontInfo(const CachedFontInfo&) = delete;
    CachedFontInfo& operator=(const CachedFontInfo&) = delete;

    CachedFontInfo(CachedFontInfo&& other) noexcept
        : scoped_face(std::move(other.scoped_face))
        , face(other.face)
        , hb_font(other.hb_font)
        , units_per_em(other.units_per_em) {
        other.face = nullptr;
        other.hb_font = nullptr;
        other.units_per_em = 0;
    }

    CachedFontInfo& operator=(CachedFontInfo&& other) noexcept {
        if (this != &other) {
            reset();
            scoped_face = std::move(other.scoped_face);
            face = other.face;
            hb_font = other.hb_font;
            units_per_em = other.units_per_em;
            other.face = nullptr;
            other.hb_font = nullptr;
            other.units_per_em = 0;
        }
        return *this;
    }

    ~CachedFontInfo() {
        reset();
    }

    void reset() noexcept {
        if (hb_font) {
            dong::LockGuard<dong::Mutex> ft_lock(getSharedFreeTypeMutex());
            hb_font_destroy(hb_font);
            hb_font = nullptr;
        }
        face = nullptr;
        scoped_face.reset();
        units_per_em = 0;
    }
};

using FontCache = std::unordered_map<std::string, CachedFontInfo>;

FontCache& getFontCache() {
    (void)getSharedFreeTypeMutex();
    static FontCache s_font_cache;
    return s_font_cache;
}

CachedFontInfo* getOrCreateFontInfo(const std::string& font_path) {
    if (font_path.empty() || isHostVirtualFontPath(font_path)) {
        return nullptr;
    }
    FontCache& font_cache = getFontCache();
    auto it = font_cache.find(font_path);
    if (it != font_cache.end()) {
        return &it->second;
    }

    ScopedFTFace scoped_face = acquireDesignUnitsFace(font_path);
    if (!scoped_face) {
        return nullptr;
    }

    hb_font_t* hb_font = nullptr;
    uint32_t units_per_em = 0;
    {
        dong::LockGuard<dong::Mutex> ft_lock(getSharedFreeTypeMutex());
        hb_font = hb_ft_font_create_referenced(scoped_face.get());
        if (!hb_font) {
            return nullptr;
        }

        units_per_em = scoped_face->units_per_EM;
        if (units_per_em == 0 && scoped_face->size && scoped_face->size->metrics.y_ppem > 0) {
            units_per_em = static_cast<uint32_t>(scoped_face->size->metrics.y_ppem);
        }
        if (units_per_em > 0) {
            hb_font_set_scale(hb_font, static_cast<int>(units_per_em), static_cast<int>(units_per_em));
        }
    }

    CachedFontInfo info;
    info.face = scoped_face.get();
    info.scoped_face = std::move(scoped_face);
    info.hb_font = hb_font;
    info.units_per_em = units_per_em;

    auto [inserted_it, _] = font_cache.emplace(font_path, std::move(info));
    return &inserted_it->second;
}

struct HbBufferHolder {
    hb_buffer_t* buffer = nullptr;
    HbBufferHolder() {
        buffer = hb_buffer_create();
    }
    ~HbBufferHolder() {
        if (buffer) {
            hb_buffer_destroy(buffer);
            buffer = nullptr;
        }
    }
};

hb_buffer_t* getThreadLocalHbBuffer() {
#if DONG_SINGLE_THREADED_WASM
    static hb_buffer_t* s_buffer = nullptr;
    if (!s_buffer) {
        s_buffer = hb_buffer_create();
    }
    hb_buffer_reset(s_buffer);
    return s_buffer;
#elif defined(__wasm__)
    // Shared-memory wasm32-wasi with atomics: POD thread_local pointer avoids __cxa_thread_atexit
    // while giving each worker thread its own HarfBuzz buffer.
    static thread_local hb_buffer_t* tl_buffer = nullptr;
    if (!tl_buffer) {
        tl_buffer = hb_buffer_create();
    }
    hb_buffer_reset(tl_buffer);
    return tl_buffer;
#else
    thread_local HbBufferHolder tl_buffer;
    hb_buffer_t* buffer = tl_buffer.buffer;
    hb_buffer_reset(buffer);
    return buffer;
#endif
}

void addUtf8SpanToHbBuffer(hb_buffer_t* buffer, const char* ptr, int span_len) {
    hb_buffer_add_utf8(buffer, ptr, span_len, 0, span_len);
    hb_buffer_guess_segment_properties(buffer);
}

bool hbHasAnyNonZeroAdvance(const hb_glyph_position_t* positions, unsigned glyph_count) {
    for (unsigned i = 0; i < glyph_count; ++i) {
        if (positions[i].x_advance != 0 || positions[i].y_advance != 0) {
            return true;
        }
    }
    return false;
}

bool shouldFallbackToFreeTypePositions(const hb_glyph_position_t* positions,
                                      unsigned glyph_count,
                                      uint32_t primary_units_per_em,
                                      uint32_t seg_units_per_em) {
    if (glyph_count == 0) {
        return false;
    }

    const bool any_nonzero_adv = hbHasAnyNonZeroAdvance(positions, glyph_count);
    const bool use_ft_positions = !any_nonzero_adv;
    if (!use_ft_positions) {
        return false;
    }

    static bool s_warned = false;
    if (!s_warned) {
        DONG_LOG_WARN("[shapeSpan] HarfBuzz produced zero advances; falling back to FreeType NO_SCALE metrics (primary_upem=%u seg_upem=%u)",
                      primary_units_per_em, seg_units_per_em);
        s_warned = true;
    }
    return true;
}

float computeUnitsScale(uint32_t primary_units_per_em, uint32_t seg_units_per_em) {
    if (seg_units_per_em == 0 || primary_units_per_em == 0) {
        return 1.0f;
    }
    return static_cast<float>(primary_units_per_em) / static_cast<float>(seg_units_per_em);
}

uint32_t mapEmojiCodepointToOutlineFallback(uint32_t codepoint) {
    // For engines without COLR/bitmap emoji rendering, map a few common emoji
    // to outline-capable symbols so UI remains legible and interactive.
    switch (codepoint) {
        case 0x1F525: return 0x2668; // FIRE -> HOT SPRINGS
        case 0x1F480: return 0x2620; // SKULL -> SKULL AND CROSSBONES
        default: return codepoint;
    }
}

bool hasOutlineGlyph(FT_Face face, FT_UInt glyph_id) {
    if (!face || glyph_id == 0) return false;

    // Color fonts (COLR v0/v1, CBDT, sbix) are handled by bitmap fallback in renderer
    if (FT_HAS_COLOR(face)) {
        return true;
    }

    if (FT_Load_Glyph(face, glyph_id, FT_LOAD_NO_BITMAP | FT_LOAD_NO_SCALE) != 0 || !face->glyph) {
        return false;
    }
    return face->glyph->format == FT_GLYPH_FORMAT_OUTLINE;
}

uint32_t chooseGlyphIdForFreeType(CachedFontInfo* font_info, uint32_t hb_gid, uint32_t unicode_codepoint) {
    if (!font_info || !font_info->face) {
        return hb_gid;
    }

    uint32_t glyph_id = hb_gid;

    if (unicode_codepoint != 0) {
        // Skip emoji-to-outline fallback for COLR fonts - they render natively via layers
        const bool font_has_colr = FT_HAS_COLOR(font_info->face);

        if (!font_has_colr) {
            const uint32_t mapped = mapEmojiCodepointToOutlineFallback(unicode_codepoint);
            if (mapped != unicode_codepoint) {
                const FT_UInt mapped_gid = FT_Get_Char_Index(font_info->face, mapped);
                if (mapped_gid != 0 && hasOutlineGlyph(font_info->face, mapped_gid)) {
                    glyph_id = static_cast<uint32_t>(mapped_gid);
                }
            }
        }

        const FT_UInt ft_gid = FT_Get_Char_Index(font_info->face, unicode_codepoint);
        if (glyph_id == hb_gid && ft_gid != 0 && hasOutlineGlyph(font_info->face, ft_gid)) {
            glyph_id = static_cast<uint32_t>(ft_gid);
        }
    }

    if (glyph_id >= static_cast<uint32_t>(font_info->face->num_glyphs)) {
        glyph_id = 0;
    }

    return glyph_id;
}

float computeFreeTypeAdvanceXUnits(CachedFontInfo* font_info, uint32_t glyph_id, float units_scale, const ShaperDebugFlags& dbg) {
    if (!font_info || !font_info->face || glyph_id == 0) {
        return 0.0f;
    }

    // With FT_LOAD_NO_SCALE, FreeType reports advances in font units (not 26.6).
    if (FT_Load_Glyph(font_info->face, glyph_id, FT_LOAD_NO_SCALE) != 0 || !font_info->face->glyph) {
        return 0.0f;
    }

    if (dbg.ft) {
        DONG_LOG_DEBUG("[shapeSpan] FT_LOAD_NO_SCALE raw advance.x=%ld", (long)font_info->face->glyph->advance.x);
    }

    return static_cast<float>(font_info->face->glyph->advance.x) * units_scale;
}

ShapedGlyph makeShapedGlyph(uint32_t glyph_id,
                            float pen_x_units,
                            float pen_y_units,
                            float x_offset_units,
                            float y_offset_units,
                            float x_advance_units,
                            uint32_t cluster_byte_index,
                            uint16_t font_path_index,
                            uint32_t units_per_em) {
    ShapedGlyph glyph{};
    glyph.glyph_id = glyph_id;
    glyph.pen_x_units = pen_x_units + x_offset_units;
    glyph.pen_y_units = pen_y_units - y_offset_units;
    glyph.advance_x_units = x_advance_units;
    glyph.cluster = cluster_byte_index;
    glyph.font_path_index = font_path_index;
    glyph.units_per_em = units_per_em;
    return glyph;
}

void appendHbGlyphRun(const std::string& text,
                      size_t byte_start,
                      const hb_glyph_info_t* infos,
                      const hb_glyph_position_t* positions,
                      unsigned glyph_count,
                      CachedFontInfo* font_info,
                      uint16_t font_path_index,
                      bool use_ft_positions,
                      float units_scale,
                      const ShaperDebugFlags& dbg,
                      float& pen_x_units,
                      float& pen_y_units,
                      std::vector<ShapedGlyph>& out_glyphs) {
    for (unsigned i = 0; i < glyph_count; ++i) {
        const hb_glyph_info_t& info = infos[i];
        const hb_glyph_position_t& pos = positions[i];

        const uint32_t unicode_codepoint = extractCodepoint(text, byte_start + info.cluster);

        uint32_t glyph_id = chooseGlyphIdForFreeType(font_info, info.codepoint, unicode_codepoint);
        const float x_offset_units = static_cast<float>(pos.x_offset) * units_scale;
        const float y_offset_units = static_cast<float>(pos.y_offset) * units_scale;
        const float y_advance_units = static_cast<float>(pos.y_advance) * units_scale;

        float x_advance_units = 0.0f;
        if (!use_ft_positions) {
            x_advance_units = static_cast<float>(pos.x_advance) * units_scale;
        } else {
            x_advance_units = computeFreeTypeAdvanceXUnits(font_info, glyph_id, units_scale, dbg);
        }

        if (dbg.glyphs) {
            DONG_LOG_DEBUG("[shapeSpan] glyph_id=%u unicode=U+%04X cluster=%u adv=%.2f",
                           glyph_id, unicode_codepoint, info.cluster, x_advance_units);
        }

        if (x_advance_units > 100000.0f || x_advance_units < -100000.0f) {
            DONG_LOG_INFO("[shapeSpan] WARN: glyph_id=%u x_advance_units=%.1f (raw=%d scale=%.3f)",
                          glyph_id, x_advance_units, pos.x_advance, units_scale);
        }

        out_glyphs.push_back(makeShapedGlyph(
            glyph_id,
            pen_x_units,
            pen_y_units,
            x_offset_units,
            y_offset_units,
            x_advance_units,
            static_cast<uint32_t>(byte_start + info.cluster),
            font_path_index,
            font_info->units_per_em));

        pen_x_units += x_advance_units;
        pen_y_units -= y_advance_units;
    }
}

// Shape a UTF-8 byte span using a single HarfBuzz call.
// primary_units_per_em: the primary font units-per-em for mapping fallback font advances into a unified unit space.
bool shapeSpan(const std::string& text,
               size_t byte_start,
               size_t byte_end,
               CachedFontInfo* font_info,
               uint16_t font_path_index,
               uint32_t primary_units_per_em,
               float& pen_x_units,
               float& pen_y_units,
               std::vector<ShapedGlyph>& out_glyphs,
               const std::string& lang = "") {
    if (!font_info || !font_info->hb_font) {
        return false;
    }
    if (byte_end <= byte_start) {
        return true;
    }

    const int span_len = static_cast<int>(byte_end - byte_start);
    hb_buffer_t* buffer = getThreadLocalHbBuffer();
    addUtf8SpanToHbBuffer(buffer, text.c_str() + byte_start, span_len);

    // Set language for HarfBuzz shaping
    setHbLanguage(buffer, lang);

    hb_shape(font_info->hb_font, buffer, nullptr, 0);

    unsigned glyph_count = 0;
    const hb_glyph_info_t* infos = hb_buffer_get_glyph_infos(buffer, &glyph_count);
    const hb_glyph_position_t* positions = hb_buffer_get_glyph_positions(buffer, &glyph_count);

    if (glyph_count > 0) {
        out_glyphs.reserve(out_glyphs.size() + static_cast<size_t>(glyph_count));
    }

    const ShaperDebugFlags dbg = getDebugFlags();
    const bool use_ft_positions = shouldFallbackToFreeTypePositions(positions, glyph_count, primary_units_per_em, font_info->units_per_em);
    const float units_scale = computeUnitsScale(primary_units_per_em, font_info->units_per_em);

    appendHbGlyphRun(text,
                     byte_start,
                     infos,
                     positions,
                     glyph_count,
                     font_info,
                     font_path_index,
                     use_ft_positions,
                     units_scale,
                     dbg,
                     pen_x_units,
                     pen_y_units,
                     out_glyphs);

    return true;
}

bool shapeHostSpan(const std::string& text,
                   size_t byte_start,
                   size_t byte_end,
                   std::string_view host_path,
                   uint16_t font_path_index,
                   uint32_t primary_units_per_em,
                   float& pen_x_units,
                   float& pen_y_units,
                   std::vector<ShapedGlyph>& out_glyphs) {
    DongHostTextProvider* provider = DONG_HOST_TEXT();
    if (!provider || byte_end <= byte_start) {
        return false;
    }

    std::string family;
    int weight = 400;
    bool italic = false;
    parseHostVirtualFontPath(host_path, family, weight, italic);
    const std::string host_path_str(host_path);
    const float units_scale = computeUnitsScale(primary_units_per_em, kHostUnitsPerEm);

    size_t i = byte_start;
    while (i < byte_end) {
        const Utf8DecodeResult dec = decodeUtf8At(text, i);
        const uint32_t cp = dec.ok ? dec.codepoint : static_cast<uint32_t>('?');
        const size_t step = dec.length > 0 ? static_cast<size_t>(dec.length) : 1u;

        const float adv_units = getHostGlyphAdvanceUnitsLocked(
            provider, host_path_str, family, weight, italic, cp) * units_scale;

        out_glyphs.push_back(makeShapedGlyph(
            cp, // For "host://" virtual fonts, glyph_id IS the Unicode codepoint
            pen_x_units,
            pen_y_units,
            0.0f,
            0.0f,
            adv_units,
            static_cast<uint32_t>(i),
            font_path_index,
            kHostUnitsPerEm));
        pen_x_units += adv_units;
        i += step;
    }
    return true;
}

struct FontChoice {
    std::string_view path;
    CachedFontInfo* info = nullptr;
    bool is_host = false;
};

class FontChooser {
public:
    FontChooser(const std::string& primary_path,
                CachedFontInfo* primary_font,
                const std::vector<std::pair<std::string, CachedFontInfo*>>& fallbacks,
                std::vector<std::string>& out_font_paths,
                const std::string& host_fallback_path,
                const std::string& host_fallback_family,
                DongHostTextProvider* host_provider)
        : primary_path_(primary_path)
        , primary_font_(primary_font)
        , primary_is_host_(isHostVirtualFontPath(primary_path))
        , fallbacks_(fallbacks)
        , out_font_paths_(out_font_paths)
        , host_fallback_path_(host_fallback_path)
        , host_fallback_family_(host_fallback_family)
        , host_provider_(host_provider) {}

    FontChoice choose(uint32_t codepoint) {
        if (primary_is_host_) {
            if (host_provider_ &&
                hostProviderHandlesCodepointLocked(host_provider_, primary_path_, host_fallback_family_, codepoint)) {
                return {std::string_view(primary_path_), nullptr, true};
            }
            for (const auto& [fallback_path, fallback_font] : fallbacks_) {
                if (fallback_font && fallback_font->face &&
                    FT_Get_Char_Index(fallback_font->face, codepoint) != 0) {
                    return {std::string_view(fallback_path), fallback_font, false};
                }
            }
            return {std::string_view(primary_path_), nullptr, true};
        }

        if (!primary_font_ || !primary_font_->face) {
            return {std::string_view(primary_path_), primary_font_, false};
        }

        if (codepoint <= 127 && FT_Get_Char_Index(primary_font_->face, codepoint) != 0) {
            return {std::string_view(primary_path_), primary_font_, false};
        }

        const FT_UInt glyph_index = FT_Get_Char_Index(primary_font_->face, codepoint);
        if (glyph_index != 0) {
            return {std::string_view(primary_path_), primary_font_, false};
        }

        for (const auto& [fallback_path, fallback_font] : fallbacks_) {
            if (!fallback_font || !fallback_font->face) {
                continue;
            }
            const FT_UInt fallback_glyph = FT_Get_Char_Index(fallback_font->face, codepoint);
            if (fallback_glyph != 0) {
                return {std::string_view(fallback_path), fallback_font, false};
            }
        }

        // Fallback to 0-KB HostTextProvider (e.g. CJK inside a custom English @font-face).
        if (host_provider_ && !host_fallback_path_.empty() &&
            hostProviderHandlesCodepointLocked(host_provider_, host_fallback_path_, host_fallback_family_, codepoint)) {
            return {std::string_view(host_fallback_path_), nullptr, true};
        }

        return {std::string_view(primary_path_), primary_font_, false};
    }

    uint16_t indexFor(std::string_view path) {
        for (uint16_t idx = 0; idx < static_cast<uint16_t>(out_font_paths_.size()); ++idx) {
            if (out_font_paths_[idx] == path) {
                return idx;
            }
        }
        out_font_paths_.push_back(std::string(path));
        return static_cast<uint16_t>(out_font_paths_.size() - 1);
    }

private:
    const std::string& primary_path_;
    CachedFontInfo* primary_font_ = nullptr;
    bool primary_is_host_ = false;
    const std::vector<std::pair<std::string, CachedFontInfo*>>& fallbacks_;
    std::vector<std::string>& out_font_paths_;
    const std::string& host_fallback_path_;
    const std::string& host_fallback_family_;
    DongHostTextProvider* host_provider_ = nullptr;
};

void shapeByFontSegments(const std::string& text,
                         FontChooser& chooser,
                         uint32_t primary_units_per_em,
                         float& pen_x_units,
                         float& pen_y_units,
                         std::vector<ShapedGlyph>& out_glyphs,
                         const std::string& lang = "") {
    size_t seg_start = 0;
    size_t i = 0;

    FontChoice seg_choice = chooser.choose(extractCodepoint(text, 0));
    uint16_t seg_font_index = chooser.indexFor(seg_choice.path);

    auto flushSegment = [&](size_t start, size_t end, const FontChoice& choice, uint16_t font_idx) {
        if (end <= start) return;
        if (choice.is_host) {
            (void)shapeHostSpan(text, start, end, choice.path, font_idx, primary_units_per_em,
                                pen_x_units, pen_y_units, out_glyphs);
        } else {
            (void)shapeSpan(text, start, end, choice.info, font_idx, primary_units_per_em,
                            pen_x_units, pen_y_units, out_glyphs, lang);
        }
    };

    while (i < text.size()) {
        const Utf8DecodeResult dec = decodeUtf8At(text, i);
        const size_t char_len = dec.length > 0 ? static_cast<size_t>(dec.length) : 1u;
        const size_t char_end = std::min(i + char_len, text.size());
        const uint32_t codepoint = dec.ok ? dec.codepoint : 0u;

        FontChoice choice = chooser.choose(codepoint);
        if (choice.path != seg_choice.path) {
            flushSegment(seg_start, i, seg_choice, seg_font_index);
            seg_start = i;
            seg_choice = choice;
            seg_font_index = chooser.indexFor(seg_choice.path);
        }

        i = char_end;
    }

    flushSegment(seg_start, i, seg_choice, seg_font_index);
}

void applyPrimaryFontMetrics(CachedFontInfo* primary_font, const std::string& primary_font_path, ShapedText& out_text) {
    UnifiedFontMetrics font_metrics;
    if (primary_font && primary_font->face && getFontMetrics(primary_font->face, font_metrics)) {
        out_text.ascent_units = font_metrics.ascent_units;
        out_text.descent_units = font_metrics.descent_units;
        out_text.line_height_units = font_metrics.height_units;

        DONG_LOG_DEBUG("[TextShaper] font='%s' units_per_em=%u ascent=%.1f descent=%.1f line_height=%.1f",
                       primary_font_path.c_str(),
                       font_metrics.units_per_em,
                       font_metrics.ascent_units,
                       font_metrics.descent_units,
                       font_metrics.height_units);
    }

    const uint32_t fallback_upem = (out_text.units_per_em > 0) ? out_text.units_per_em : 1000u;
    if (out_text.line_height_units <= 0.0f && primary_font) {
        out_text.line_height_units = static_cast<float>(fallback_upem) * kDefaultLineHeightMultiplier;
    }

    if (out_text.ascent_units <= 0.0f && primary_font) {
        out_text.ascent_units = static_cast<float>(fallback_upem);
    }
}

} // namespace

bool TextShaper::shape(const TextShapeRequest& request, ShapedText& out_text) {
    out_text = {};
    if (request.text.empty()) {
        return false;
    }

    ShapedCacheKey cache_key{request.text, request.font_family, request.font_weight,
                            request.font_style, request.font_size, request.lang};

    {
        dong::LockGuard<dong::Mutex> lock(getShapeMutex());
        if (getShapedCache().get(cache_key, out_text)) {
            return true;
        }
    }

    // Resolve font path outside shape mutex (FontResolver has its own memoization cache).
    const std::string primary_font_path = resolveFontPath(request.font_family, request.font_weight, request.font_style);
    if (primary_font_path.empty()) {
        DONG_LOG_INFO("TextShaper: failed to resolve font family '%s'", request.font_family.c_str());
        return false;
    }

    dong::LockGuard<dong::Mutex> lock(getShapeMutex());
    if (getShapedCache().get(cache_key, out_text)) {
        return true;
    }

    DongHostTextProvider* host_provider = DONG_HOST_TEXT();
    const bool primary_is_host = isHostVirtualFontPath(primary_font_path);

    CachedFontInfo* primary_font = nullptr;
    if (!primary_is_host) {
        primary_font = getOrCreateFontInfo(primary_font_path);
        if (!primary_font) {
            DONG_LOG_INFO("TextShaper: failed to load primary font '%s'", primary_font_path.c_str());
            return false;
        }
    }

    out_text.font_paths.clear();
    out_text.font_path = primary_font_path;
    out_text.font_paths.push_back(primary_font_path);

    const uint32_t effective_upem = primary_is_host
        ? kHostUnitsPerEm
        : ((primary_font && primary_font->units_per_em > 0) ? primary_font->units_per_em : 1000u);

    out_text.units_per_em = effective_upem;
    out_text.scale_to_pixels = computeScaleToPixels(request.font_size, effective_upem);
    out_text.glyphs.clear();

    float pen_x_units = 0.0f;
    float pen_y_units = 0.0f;

    std::vector<std::string> fallback_fonts = getEmojiFallbackFonts();
    const std::vector<std::string>& cjk_fallbacks = getCJKFallbackFonts();
    fallback_fonts.insert(fallback_fonts.end(), cjk_fallbacks.begin(), cjk_fallbacks.end());
    const std::vector<std::string> mem_fallbacks = getRegisteredMemoryFontPaths();
    for (const auto& mp : mem_fallbacks) {
        if (mp != primary_font_path) {
            fallback_fonts.push_back(mp);
        }
    }
    if (primary_font_path != kEmbeddedFallbackFontPath) {
        fallback_fonts.push_back(kEmbeddedFallbackFontPath);
    }

    // Pre-open all FreeType fallback faces before acquiring getSharedFreeTypeMutex().
    std::vector<std::pair<std::string, CachedFontInfo*>> resolved_fallbacks;
    resolved_fallbacks.reserve(fallback_fonts.size());
    for (const auto& fb_path : fallback_fonts) {
        CachedFontInfo* fb_info = getOrCreateFontInfo(fb_path);
        if (fb_info && fb_info->face) {
            resolved_fallbacks.emplace_back(fb_path, fb_info);
        }
    }

    std::string host_fallback_path;
    std::string host_fallback_family;
    int host_weight = 400;
    bool host_italic = false;
    if (primary_is_host) {
        host_fallback_path = primary_font_path;
        parseHostVirtualFontPath(primary_font_path, host_fallback_family, host_weight, host_italic);
    } else if (host_provider) {
        host_fallback_family = request.font_family.empty() ? "sans-serif" : request.font_family;
        host_weight = normalizeCssFontWeight(request.font_weight);
        host_italic = isCssFontStyleItalic(request.font_style);
        host_fallback_path = makeHostVirtualFontPath(host_fallback_family, host_weight, host_italic);
    }

    {
        dong::LockGuard<dong::Mutex> ft_lock(getSharedFreeTypeMutex());
        FontChooser chooser(primary_font_path, primary_font, resolved_fallbacks, out_text.font_paths,
                            host_fallback_path, host_fallback_family, host_provider);
        shapeByFontSegments(request.text, chooser, effective_upem, pen_x_units, pen_y_units, out_text.glyphs, request.lang);
        if (primary_is_host) {
            const HostFontMetricsEntry hm = getHostFontMetricsLocked(
                host_provider, primary_font_path, host_fallback_family, host_weight, host_italic);
            out_text.ascent_units = hm.ascent_units;
            out_text.descent_units = hm.descent_units;
            out_text.line_height_units = hm.line_height_units;
        } else {
            applyPrimaryFontMetrics(primary_font, primary_font_path, out_text);
        }
    }

    out_text.width_units = pen_x_units;
    getShapedCache().put(cache_key, out_text, kMaxShapedCacheEntries);
    return true;
}

size_t TextShaper::prewarmCache(const std::vector<TextShapeRequest>& requests) {
    size_t misses = 0;
    ShapedText dummy;
    for (const auto& req : requests) {
        ShapedCacheKey key{req.text, req.font_family, req.font_weight, req.font_style, req.font_size, req.lang};
        {
            dong::LockGuard<dong::Mutex> lock(getShapeMutex());
            if (getShapedCache().contains(key)) continue;
        }
        if (shape(req, dummy)) {
            ++misses;
        }
    }
    return misses;
}

void TextShaper::submitBackgroundRequests(std::vector<TextShapeRequest> requests) {
#if !defined(__wasm__)
    SharedBackgroundShaperWorker::instance().submit(std::move(requests));
#else
    (void)requests;
#endif
}

void TextShaper::startBackgroundThread() {
#if !defined(__wasm__)
    SharedBackgroundShaperWorker::instance().start();
#endif
}

void TextShaper::stopBackgroundThread() {
#if !defined(__wasm__)
    SharedBackgroundShaperWorker::instance().stop();
#endif
}

bool TextShaper::isBackgroundThreadRunning() const {
#if !defined(__wasm__)
    return SharedBackgroundShaperWorker::instance().isRunning();
#else
    return false;
#endif
}

void TextShaper::clearShapedCache() {
    dong::LockGuard<dong::Mutex> lock(getShapeMutex());
    getShapedCache().clear();
    getHostTextCache().clear();
}

void TextShaper::clearAllCaches() {
    {
        dong::LockGuard<dong::Mutex> lock(getShapeMutex());
        getShapedCache().clear();
        getHostTextCache().clear();
        getFontCache().clear();
    }
    TextMeasureCache::instance().clear();
}

size_t TextShaper::shapedCacheSize() const {
    dong::LockGuard<dong::Mutex> lock(getShapeMutex());
    return getShapedCache().size();
}

float TextShaper::computeScaleToPixels(float font_size, uint32_t units_per_em) noexcept {
    if (!std::isfinite(font_size) || font_size <= 0.0f) {
        return 0.0f;
    }
    const uint32_t safe_upem = (units_per_em > 0) ? units_per_em : 1000u;
    return font_size / static_cast<float>(safe_upem);
}

} // namespace dong::render
