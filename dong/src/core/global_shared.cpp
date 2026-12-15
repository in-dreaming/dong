#include "global_shared.hpp"

#include "dong_gpu_driver.h"
#include "log.h"

namespace dong {

std::unique_ptr<GlobalShared> GlobalShared::s_instance;
dong::Mutex GlobalShared::s_mutex;

GlobalShared::GlobalShared(std::shared_ptr<DongContext> context)
    : context_(std::move(context)) {}

GlobalShared::~GlobalShared() = default;

GlobalShared* GlobalShared::instance() {
    dong::LockGuard<dong::Mutex> lock(s_mutex);
    return s_instance.get();
}

bool GlobalShared::initialize(DongGPUDriver* driver) {
    if (!driver) {
        DONG_LOG_ERROR("GlobalShared::initialize: driver is required");
        return false;
    }

    dong::LockGuard<dong::Mutex> lock(s_mutex);
    auto ctx = DongContext::defaultContext();
    if (!ctx) {
        return false;
    }

    if (ctx->isGlyphAtlasInitialized()) {
        if (ctx->gpuDriver() == driver) {
            if (!s_instance) {
                s_instance.reset(new GlobalShared(std::move(ctx)));
            }
            return true;
        }
        DONG_LOG_WARN("GlobalShared::initialize: defaultContext already bound to a different GPU driver");
        return false;
    }

    if (!ctx->initializeGlyphAtlas(driver)) {
        return false;
    }

    if (!s_instance) {
        s_instance.reset(new GlobalShared(std::move(ctx)));
    } else {
        s_instance->context_ = std::move(ctx);
    }

    DONG_LOG_INFO("GlobalShared initialized successfully (via DongContext::defaultContext)");
    return true;
}

void GlobalShared::shutdown() {
    std::shared_ptr<DongContext> ctx_to_shutdown;
    {
        dong::LockGuard<dong::Mutex> lock(s_mutex);
        if (!s_instance) {
            return;
        }

        if (s_instance->ref_count_.load(std::memory_order_relaxed) > 0) {
            DONG_LOG_WARN("GlobalShared::shutdown called with %d active references",
                          s_instance->ref_count_.load(std::memory_order_relaxed));
        }

        ctx_to_shutdown = std::move(s_instance->context_);
        s_instance.reset();
    }

    if (ctx_to_shutdown) {
        ctx_to_shutdown->shutdownGlyphAtlas();
    }
    DONG_LOG_INFO("GlobalShared shutdown");
}

bool GlobalShared::isInitialized() {
    dong::LockGuard<dong::Mutex> lock(s_mutex);
    return s_instance && s_instance->context_ && s_instance->context_->isGlyphAtlasInitialized();
}

void GlobalShared::addRef() {
    const int next = ref_count_.fetch_add(1, std::memory_order_relaxed) + 1;
    DONG_LOG_DEBUG("GlobalShared addRef: %d", next);
}

void GlobalShared::release() {
    const int prev = ref_count_.fetch_sub(1, std::memory_order_relaxed);
    DONG_LOG_DEBUG("GlobalShared release: %d -> %d", prev, prev - 1);
    if (prev <= 0) {
        DONG_LOG_ERROR("GlobalShared::release called with ref_count <= 0");
    }
}

int GlobalShared::refCount() const {
    return ref_count_.load(std::memory_order_relaxed);
}

GlobalShared::GlyphAtlasTier* GlobalShared::getGlyphAtlasTier(uint32_t bitmap_px) {
    return context_ ? context_->getGlyphAtlasTier(bitmap_px) : nullptr;
}

GlobalShared::GlyphAtlasTier* GlobalShared::getGlyphAtlasTierForFontSize(float font_size) {
    return context_ ? context_->getGlyphAtlasTierForFontSize(font_size) : nullptr;
}

DongGPUDriver* GlobalShared::gpuDriver() const {
    return context_ ? context_->gpuDriver() : nullptr;
}

GlobalShared::Stats GlobalShared::getStats() const {
    Stats stats;
    stats.view_ref_count = ref_count_.load(std::memory_order_relaxed);
    if (context_) {
        dong_context_stats_t cs{};
        context_->getStats(&cs);
        stats.glyph_atlas_tier_count = static_cast<int>(cs.glyph_atlas_tier_count);
        stats.glyph_atlas_memory_bytes = static_cast<size_t>(cs.glyph_atlas_memory_bytes);
        stats.total_memory_bytes = static_cast<size_t>(cs.total_memory_bytes);
    }
    return stats;
}

} // namespace dong
