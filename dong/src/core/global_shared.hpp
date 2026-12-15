#pragma once

/**
 * Dong Engine - Global Shared Resources (compatibility facade over DongContext::defaultContext())
 *
 * Delegates shared MSDF GlyphAtlas tiers, selection, and stats directly to
 * DongContext::defaultContext() so process-wide sharing has a single source of truth
 * and automatically responds to DongContext::detachDriver() across multi-session runs.
 */

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>

#include "dong.h"
#include "dong_context.hpp"
#include "dong_threading.hpp"

struct DongGPUDriver;

namespace dong {

class GlobalShared {
public:
    using GlyphAtlasTier = DongContext::GlyphAtlasTier;

    // Get singleton instance (nullptr if never initialized or after shutdown)
    DONG_API static GlobalShared* instance();

    // Initialize shared GlyphAtlas tiers on DongContext::defaultContext()
    DONG_API static bool initialize(DongGPUDriver* driver);

    // Shutdown shared GlyphAtlas tiers on DongContext::defaultContext()
    DONG_API static void shutdown();

    // True when GlobalShared has an active, initialized GlyphAtlas on defaultContext()
    DONG_API static bool isInitialized();

    // Reference counting
    DONG_API void addRef();
    DONG_API void release();
    DONG_API int refCount() const;

    // Shared GlyphAtlas tier access (delegates to DongContext::defaultContext())
    DONG_API GlyphAtlasTier* getGlyphAtlasTier(uint32_t bitmap_px);
    DONG_API GlyphAtlasTier* getGlyphAtlasTierForFontSize(float font_size);

    // Current GPU Driver bound to defaultContext()
    DONG_API DongGPUDriver* gpuDriver() const;

    // Resource statistics
    struct Stats {
        size_t glyph_atlas_memory_bytes = 0;
        size_t image_atlas_memory_bytes = 0;
        size_t total_memory_bytes = 0;
        int view_ref_count = 0;
        int glyph_atlas_tier_count = 0;
    };
    DONG_API Stats getStats() const;

    GlobalShared(const GlobalShared&) = delete;
    GlobalShared& operator=(const GlobalShared&) = delete;

    DONG_API ~GlobalShared();

private:
    explicit GlobalShared(std::shared_ptr<DongContext> context);

    static std::unique_ptr<GlobalShared> s_instance;
    static dong::Mutex s_mutex;

    std::atomic<int> ref_count_{0};
    std::shared_ptr<DongContext> context_;
};

} // namespace dong
