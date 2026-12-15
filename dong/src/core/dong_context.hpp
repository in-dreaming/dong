#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>

#include "dong.h"
#include "dong_threading.hpp"

namespace dong::render {
class GlyphAtlas;
namespace slug {
class SlugFontCache;
} // namespace slug
} // namespace dong::render

namespace dong {

/// Explicit per-context shared engine resources (`dong_context_t`).
///
/// Owns shared MSDF GlyphAtlas tiers and a lazy SlugFontCache so multiple
/// EngineView instances bound to the same context share GPU font resources
/// while remaining isolated from views belonging to other contexts.
class DongContext : public std::enable_shared_from_this<DongContext> {
public:
    static constexpr size_t kGlyphAtlasTierCount = 4;

    struct GlyphAtlasTier {
        uint32_t bitmap_px = 0;
        float distance_range = 0.0f;
        std::unique_ptr<render::GlyphAtlas> atlas;
    };

    DONG_API DongContext();
    DONG_API ~DongContext();

    DongContext(const DongContext&) = delete;
    DongContext& operator=(const DongContext&) = delete;

    /// Process-default fallback context used when `dong_engine_desc_t::context == NULL`.
    DONG_API static std::shared_ptr<DongContext> defaultContext();

    /// Look up the most recently attached context for a GPU driver (if any).
    /// Used by `dong_gpu_backend` (`GpuGPUDriverImpl`) to adopt context-owned shared atlases.
    DONG_API static std::shared_ptr<DongContext> findForDriver(DongGPUDriver* driver);

    /// Detach a GPU driver before it is destroyed: shuts down any GlyphAtlas tiers
    /// bound to `driver` across registered contexts and the process-default context,
    /// clearing `gpu_driver_` and `atlas_initialized_` so subsequent sessions can re-init.
    DONG_API static void detachDriver(DongGPUDriver* driver);

    /// Initialize shared MSDF GlyphAtlas tiers for `driver` (idempotent).
    DONG_API bool initializeGlyphAtlas(DongGPUDriver* driver);
    DONG_API bool isGlyphAtlasInitialized() const;
    DONG_API void shutdownGlyphAtlas();

    DONG_API GlyphAtlasTier* getGlyphAtlasTier(uint32_t bitmap_px);
    DONG_API GlyphAtlasTier* getGlyphAtlasTierForFontSize(float font_size);
    DongGPUDriver* gpuDriver() const { return gpu_driver_.load(std::memory_order_acquire); }

    /// Per-context shared SlugFontCache (lazy-created on first call).
    DONG_API render::slug::SlugFontCache* slugFontCache();

    /// View lifetime tracking (called by EngineView ctor/dtor).
    DONG_API void addViewRef();
    DONG_API void releaseViewRef();
    DONG_API uint32_t viewCount() const;

    /// Populate public C ABI stats struct.
    DONG_API void getStats(dong_context_stats_t* out_stats) const;

private:
    static std::shared_ptr<DongContext> defaultContextIfCreated();
    void shutdownGlyphAtlasIfDriver(DongGPUDriver* driver);

    mutable dong::Mutex mutex_;
    std::atomic<uint32_t> view_count_{0};
    std::atomic<bool> atlas_initialized_{false};

    std::atomic<DongGPUDriver*> gpu_driver_{nullptr};
    std::array<GlyphAtlasTier, kGlyphAtlasTierCount> glyph_atlas_tiers_{};
    size_t active_tier_count_ = 0;
    std::unique_ptr<render::slug::SlugFontCache> slug_font_cache_;
};

/// Internal bridge from opaque C handle `dong_context_t*` to its `std::shared_ptr<DongContext>`.
std::shared_ptr<DongContext> unwrapDongContext(const dong_context_t* ctx);

} // namespace dong
