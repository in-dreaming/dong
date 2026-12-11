#include "dong_context.hpp"

#include "../render/glyph_atlas.hpp"
#include "../render/slug/slug_font_cache.hpp"
#include "dong_gpu_driver.h"
#include "log.h"

#include <algorithm>
#include <unordered_map>

namespace dong {

namespace {

std::mutex& driverRegistryMutex() {
    static std::mutex m;
    return m;
}

std::unordered_map<DongGPUDriver*, std::weak_ptr<DongContext>>& driverRegistry() {
    static std::unordered_map<DongGPUDriver*, std::weak_ptr<DongContext>> reg;
    return reg;
}

} // namespace

DongContext::DongContext() = default;

DongContext::~DongContext() {
    shutdownGlyphAtlas();
    std::lock_guard<std::mutex> lock(mutex_);
    slug_font_cache_.reset();
}

std::shared_ptr<DongContext> DongContext::defaultContext() {
    static std::mutex s_def_mutex;
    static std::shared_ptr<DongContext> s_default;
    std::lock_guard<std::mutex> lock(s_def_mutex);
    if (!s_default) {
        s_default = std::make_shared<DongContext>();
    }
    return s_default;
}

std::shared_ptr<DongContext> DongContext::findForDriver(DongGPUDriver* driver) {
    if (!driver) return nullptr;
    std::lock_guard<std::mutex> lock(driverRegistryMutex());
    auto& reg = driverRegistry();
    auto it = reg.find(driver);
    if (it == reg.end()) return nullptr;
    auto locked = it->second.lock();
    if (!locked) {
        reg.erase(it);
    }
    return locked;
}

bool DongContext::initializeGlyphAtlas(DongGPUDriver* driver) {
    if (!driver) {
        return false;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (atlas_initialized_.load(std::memory_order_acquire)) {
        return gpu_driver_ == driver;
    }

    struct TierConfig {
        uint32_t bitmap_px;
        float distance_range;
    };
    const TierConfig tiers[] = {
        {128u, 16.0f},
        {192u, 14.0f},
        {256u, 11.0f},
        {384u, 12.0f},
    };

    std::vector<GlyphAtlasTier> created;
    created.reserve(4);
    for (const auto& cfg : tiers) {
        auto atlas = std::make_unique<render::GlyphAtlas>(driver);
        if (!atlas->initialize(2048, 2048, cfg.bitmap_px, cfg.distance_range)) {
            DONG_LOG_ERROR("DongContext: Failed to initialize shared GlyphAtlas tier %u", cfg.bitmap_px);
            return false;
        }
        created.push_back(GlyphAtlasTier{cfg.bitmap_px, cfg.distance_range, std::move(atlas)});
    }

    glyph_atlas_tiers_ = std::move(created);
    gpu_driver_ = driver;
    atlas_initialized_.store(true, std::memory_order_release);

    if (auto self = weak_from_this().lock()) {
        std::lock_guard<std::mutex> reg_lock(driverRegistryMutex());
        driverRegistry()[driver] = self;
    }

    DONG_LOG_INFO("DongContext: Initialized %zu shared GlyphAtlas tiers", glyph_atlas_tiers_.size());
    return true;
}

bool DongContext::isGlyphAtlasInitialized() const {
    return atlas_initialized_.load(std::memory_order_acquire);
}

void DongContext::shutdownGlyphAtlas() {
    DongGPUDriver* old_driver = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        old_driver = gpu_driver_;
        glyph_atlas_tiers_.clear();
        gpu_driver_ = nullptr;
        atlas_initialized_.store(false, std::memory_order_release);
    }
    if (old_driver) {
        std::lock_guard<std::mutex> reg_lock(driverRegistryMutex());
        auto& reg = driverRegistry();
        auto it = reg.find(old_driver);
        if (it != reg.end()) {
            auto locked = it->second.lock();
            if (!locked || locked.get() == this) {
                reg.erase(it);
            }
        }
    }
}

DongContext::GlyphAtlasTier* DongContext::getGlyphAtlasTier(uint32_t bitmap_px) {
    std::lock_guard<std::mutex> lock(mutex_);
    GlyphAtlasTier* best = nullptr;
    uint32_t best_diff = UINT32_MAX;

    for (auto& tier : glyph_atlas_tiers_) {
        uint32_t diff = (tier.bitmap_px >= bitmap_px)
            ? (tier.bitmap_px - bitmap_px)
            : (bitmap_px - tier.bitmap_px) * 2u;
        if (diff < best_diff) {
            best_diff = diff;
            best = &tier;
        }
    }
    return best;
}

DongContext::GlyphAtlasTier* DongContext::getGlyphAtlasTierForFontSize(float font_size) {
    const float clamped = std::max(font_size, 6.0f);
    uint32_t target_px = 128u;
    if (clamped <= 14.0f) target_px = 128u;
    else if (clamped <= 22.0f) target_px = 192u;
    else if (clamped <= 36.0f) target_px = 256u;
    else target_px = 384u;
    return getGlyphAtlasTier(target_px);
}

render::slug::SlugFontCache* DongContext::slugFontCache() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!slug_font_cache_) {
        slug_font_cache_ = std::make_unique<render::slug::SlugFontCache>();
    }
    return slug_font_cache_.get();
}

void DongContext::addViewRef() {
    view_count_.fetch_add(1u, std::memory_order_relaxed);
}

void DongContext::releaseViewRef() {
    uint32_t prev = view_count_.load(std::memory_order_relaxed);
    while (prev > 0 && !view_count_.compare_exchange_weak(prev, prev - 1u, std::memory_order_relaxed)) {
    }
}

uint32_t DongContext::viewCount() const {
    return view_count_.load(std::memory_order_relaxed);
}

void DongContext::getStats(dong_context_stats_t* out_stats) const {
    if (!out_stats) return;
    out_stats->view_count = view_count_.load(std::memory_order_relaxed);
    out_stats->glyph_atlas_tier_count = 0;
    out_stats->glyph_atlas_memory_bytes = 0;
    out_stats->total_memory_bytes = 0;

    std::lock_guard<std::mutex> lock(mutex_);
    out_stats->glyph_atlas_tier_count = static_cast<uint32_t>(glyph_atlas_tiers_.size());
    uint64_t bytes = 0;
    for (const auto& tier : glyph_atlas_tiers_) {
        if (tier.atlas) {
            const uint64_t pages = tier.atlas->getPageCount();
            const uint64_t w = tier.atlas->getWidth();
            const uint64_t h = tier.atlas->getHeight();
            bytes += pages * w * h * 4ULL;
        }
    }
    out_stats->glyph_atlas_memory_bytes = bytes;
    out_stats->total_memory_bytes = bytes;
}

} // namespace dong
