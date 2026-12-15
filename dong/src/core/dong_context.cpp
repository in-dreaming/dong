#include "dong_context.hpp"

#include "../render/glyph_atlas.hpp"
#include "../render/slug/slug_font_cache.hpp"
#include "dong_gpu_driver.h"
#include "log.h"

#include <algorithm>
#include <unordered_map>
#include <vector>

namespace dong {

namespace {

dong::Mutex& driverRegistryMutex() {
    static dong::Mutex m;
    return m;
}

std::unordered_map<DongGPUDriver*, std::vector<std::weak_ptr<DongContext>>>& driverRegistry() {
    static std::unordered_map<DongGPUDriver*, std::vector<std::weak_ptr<DongContext>>> reg;
    return reg;
}

struct DefaultContextStorage {
    dong::Mutex mutex;
    std::shared_ptr<DongContext> ctx;
};

DefaultContextStorage& defaultContextStorage() {
    static DefaultContextStorage storage;
    return storage;
}

void removeFromDriverRegistry(DongGPUDriver* driver, const DongContext* ctx_ptr) {
    if (!driver) return;
    dong::LockGuard<dong::Mutex> reg_lock(driverRegistryMutex());
    auto& reg = driverRegistry();
    auto it = reg.find(driver);
    if (it == reg.end()) return;

    auto& vec = it->second;
    vec.erase(
        std::remove_if(vec.begin(), vec.end(),
                       [ctx_ptr](const std::weak_ptr<DongContext>& w) {
                           auto locked = w.lock();
                           return !locked || locked.get() == ctx_ptr;
                       }),
        vec.end());
    if (vec.empty()) {
        reg.erase(it);
    }
}

} // namespace

DongContext::DongContext() = default;

DongContext::~DongContext() {
    shutdownGlyphAtlas();
    dong::LockGuard<dong::Mutex> lock(mutex_);
    slug_font_cache_.reset();
}

std::shared_ptr<DongContext> DongContext::defaultContext() {
    auto& storage = defaultContextStorage();
    dong::LockGuard<dong::Mutex> lock(storage.mutex);
    if (!storage.ctx) {
        storage.ctx = std::make_shared<DongContext>();
    }
    return storage.ctx;
}

std::shared_ptr<DongContext> DongContext::defaultContextIfCreated() {
    auto& storage = defaultContextStorage();
    dong::LockGuard<dong::Mutex> lock(storage.mutex);
    return storage.ctx;
}

std::shared_ptr<DongContext> DongContext::findForDriver(DongGPUDriver* driver) {
    if (!driver) return nullptr;
    dong::LockGuard<dong::Mutex> lock(driverRegistryMutex());
    auto& reg = driverRegistry();
    auto it = reg.find(driver);
    if (it == reg.end()) return nullptr;

    auto& vec = it->second;
    std::shared_ptr<DongContext> result;
    for (auto rit = vec.rbegin(); rit != vec.rend(); ++rit) {
        if (auto locked = rit->lock()) {
            result = std::move(locked);
            break;
        }
    }
    vec.erase(
        std::remove_if(vec.begin(), vec.end(),
                       [](const std::weak_ptr<DongContext>& w) { return w.expired(); }),
        vec.end());
    if (vec.empty()) {
        reg.erase(it);
    }
    return result;
}

void DongContext::detachDriver(DongGPUDriver* driver) {
    if (!driver) return;

    std::vector<std::shared_ptr<DongContext>> to_detach;
    {
        dong::LockGuard<dong::Mutex> lock(driverRegistryMutex());
        auto& reg = driverRegistry();
        auto it = reg.find(driver);
        if (it != reg.end()) {
            for (const auto& w : it->second) {
                if (auto locked = w.lock()) {
                    to_detach.push_back(std::move(locked));
                }
            }
            reg.erase(it);
        }
    }

    if (auto def_ctx = defaultContextIfCreated()) {
        const bool already_present = std::any_of(
            to_detach.begin(), to_detach.end(),
            [&def_ctx](const std::shared_ptr<DongContext>& c) { return c.get() == def_ctx.get(); });
        if (!already_present) {
            to_detach.push_back(std::move(def_ctx));
        }
    }

    for (auto& ctx : to_detach) {
        if (ctx) {
            ctx->shutdownGlyphAtlasIfDriver(driver);
        }
    }
}

bool DongContext::initializeGlyphAtlas(DongGPUDriver* driver) {
    if (!driver) {
        return false;
    }

    dong::LockGuard<dong::Mutex> lock(mutex_);
    if (atlas_initialized_.load(std::memory_order_acquire)) {
        return gpu_driver_.load(std::memory_order_acquire) == driver;
    }

    struct TierConfig {
        uint32_t bitmap_px;
        float distance_range;
    };
    static constexpr std::array<TierConfig, kGlyphAtlasTierCount> kTiers = {{
        {128u, 16.0f},
        {192u, 14.0f},
        {256u, 11.0f},
        {384u, 12.0f},
    }};

    std::array<GlyphAtlasTier, kGlyphAtlasTierCount> created{};
    for (size_t i = 0; i < kGlyphAtlasTierCount; ++i) {
        const auto& cfg = kTiers[i];
        auto atlas = std::make_unique<render::GlyphAtlas>(driver);
        if (!atlas->initialize(2048, 2048, cfg.bitmap_px, cfg.distance_range)) {
            DONG_LOG_ERROR("DongContext: Failed to initialize shared GlyphAtlas tier %u", cfg.bitmap_px);
            return false;
        }
        created[i] = GlyphAtlasTier{cfg.bitmap_px, cfg.distance_range, std::move(atlas)};
    }

    for (size_t i = 0; i < kGlyphAtlasTierCount; ++i) {
        glyph_atlas_tiers_[i] = std::move(created[i]);
    }
    active_tier_count_ = kGlyphAtlasTierCount;
    gpu_driver_.store(driver, std::memory_order_release);
    atlas_initialized_.store(true, std::memory_order_release);

    if (auto self = weak_from_this().lock()) {
        dong::LockGuard<dong::Mutex> reg_lock(driverRegistryMutex());
        auto& vec = driverRegistry()[driver];
        vec.erase(
            std::remove_if(vec.begin(), vec.end(),
                           [this](const std::weak_ptr<DongContext>& w) {
                               auto locked = w.lock();
                               return !locked || locked.get() == this;
                           }),
            vec.end());
        vec.push_back(self);
    }

    DONG_LOG_INFO("DongContext: Initialized %zu shared GlyphAtlas tiers", active_tier_count_);
    return true;
}

bool DongContext::isGlyphAtlasInitialized() const {
    return atlas_initialized_.load(std::memory_order_acquire);
}

void DongContext::shutdownGlyphAtlasIfDriver(DongGPUDriver* driver) {
    if (!driver) return;
    DongGPUDriver* old_driver = nullptr;
    {
        dong::LockGuard<dong::Mutex> lock(mutex_);
        if (gpu_driver_.load(std::memory_order_acquire) != driver) {
            return;
        }
        old_driver = driver;
        for (size_t i = 0; i < kGlyphAtlasTierCount; ++i) {
            glyph_atlas_tiers_[i] = GlyphAtlasTier{};
        }
        active_tier_count_ = 0;
        gpu_driver_.store(nullptr, std::memory_order_release);
        atlas_initialized_.store(false, std::memory_order_release);
    }
    removeFromDriverRegistry(old_driver, this);
}

void DongContext::shutdownGlyphAtlas() {
    DongGPUDriver* old_driver = nullptr;
    {
        dong::LockGuard<dong::Mutex> lock(mutex_);
        old_driver = gpu_driver_.load(std::memory_order_acquire);
        for (size_t i = 0; i < kGlyphAtlasTierCount; ++i) {
            glyph_atlas_tiers_[i] = GlyphAtlasTier{};
        }
        active_tier_count_ = 0;
        gpu_driver_.store(nullptr, std::memory_order_release);
        atlas_initialized_.store(false, std::memory_order_release);
    }
    removeFromDriverRegistry(old_driver, this);
}

DongContext::GlyphAtlasTier* DongContext::getGlyphAtlasTier(uint32_t bitmap_px) {
    dong::LockGuard<dong::Mutex> lock(mutex_);
    if (active_tier_count_ == 0) {
        return nullptr;
    }

    GlyphAtlasTier* best = nullptr;
    uint32_t best_diff = UINT32_MAX;

    for (size_t i = 0; i < active_tier_count_; ++i) {
        auto& tier = glyph_atlas_tiers_[i];
        if (!tier.atlas) continue;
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
    dong::LockGuard<dong::Mutex> lock(mutex_);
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

    dong::LockGuard<dong::Mutex> lock(mutex_);
    out_stats->glyph_atlas_tier_count = static_cast<uint32_t>(active_tier_count_);
    uint64_t bytes = 0;
    for (size_t i = 0; i < active_tier_count_; ++i) {
        const auto& tier = glyph_atlas_tiers_[i];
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
