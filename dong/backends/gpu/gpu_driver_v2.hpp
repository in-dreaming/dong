#pragma once

#include "../../include/dong_gpu_ops_v2.h"
#include "generated_shaders/dong_shaders_embedded.hpp"
#include "shaders/dong_shader_types_v2.h"
#include "../../src/render/render_ir_v2.hpp"
#include "../../src/render/slug/slug_cache_v2.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace dong::gpu_backend::v2 {

using ::DongGpuHandleV2;
inline constexpr DongGpuHandleV2 kInvalidGpuHandleV2 = DONG_INVALID_GPU_HANDLE_V2;

using ::DongShaderTargetV2;
using ::DongGpuBindingKindV2;
using ::DongGpuBufferUsageV2;
using ::DongGpuTextureFormatV2;
using ::DongGpuBlendModeV2;
using ::DongGpuSamplerFilterV2;
using ::DongGpuByteSliceV2;
using ::DongGpuShaderBindingDescV2;
using ::DongGpuBufferDescV2;
using ::DongGpuTextureDescV2;
using ::DongGpuPipelineDescV2;
using ::DongGpuBindingV2;
using ::DongGpuDrawDescV2;
using ::DongGpuScissorV2;
using ::DongGpuUniformsV2;
using ::DongGpuExternalTextureKindV2;
using ::DongGpuExternalTextureDescV2;
using ::DongGpuSurfaceKindV2;
using ::DongGpuSurfaceDescV2;
using ::DongGpuSurfaceOpsV2;
using ::DongGpuOpsV2;

static_assert(sizeof(DongGpuByteSliceV2) == sizeof(embedded_shaders::ByteSlice),
              "DongGpuByteSliceV2 must match embedded_shaders::ByteSlice");
static_assert(sizeof(DongGpuShaderBindingDescV2) == sizeof(embedded_shaders::BindingDesc),
              "DongGpuShaderBindingDescV2 must match embedded_shaders::BindingDesc");
static_assert(offsetof(DongGpuShaderBindingDescV2, name) == offsetof(embedded_shaders::BindingDesc, name),
              "BindingDesc::name offset mismatch");
static_assert(offsetof(DongGpuShaderBindingDescV2, kind) == offsetof(embedded_shaders::BindingDesc, kind),
              "BindingDesc::kind offset mismatch");
static_assert(offsetof(DongGpuShaderBindingDescV2, slot) == offsetof(embedded_shaders::BindingDesc, slot),
              "BindingDesc::slot offset mismatch");
static_assert(offsetof(DongGpuShaderBindingDescV2, space) == offsetof(embedded_shaders::BindingDesc, space),
              "BindingDesc::space offset mismatch");
static_assert(offsetof(DongGpuShaderBindingDescV2, stage_mask) == offsetof(embedded_shaders::BindingDesc, stage_mask),
              "BindingDesc::stage_mask offset mismatch");
static_assert(offsetof(DongGpuShaderBindingDescV2, byte_size) == offsetof(embedded_shaders::BindingDesc, byte_size),
              "BindingDesc::byte_size offset mismatch");

constexpr embedded_shaders::ShaderTarget defaultShaderTargetV2() noexcept {
#if defined(DONG_SHADER_TARGET_MSL) && !defined(DONG_SHADER_TARGET_SPIRV)
    return embedded_shaders::ShaderTarget::Msl;
#elif defined(DONG_SHADER_TARGET_DXIL) && !defined(DONG_SHADER_TARGET_SPIRV)
    return embedded_shaders::ShaderTarget::Dxil;
#elif defined(DONG_SHADER_TARGET_WGSL) && !defined(DONG_SHADER_TARGET_SPIRV)
    return embedded_shaders::ShaderTarget::Wgsl;
#elif defined(__APPLE__) && !defined(DONG_SHADER_TARGET_SPIRV)
    return embedded_shaders::ShaderTarget::Msl;
#elif defined(__wasm__) && !defined(DONG_SHADER_TARGET_SPIRV)
    return embedded_shaders::ShaderTarget::Wgsl;
#else
    return embedded_shaders::ShaderTarget::Spirv;
#endif
}

constexpr embedded_shaders::ShaderTarget toEmbeddedShaderTarget(DongShaderTargetV2 target) noexcept {
    switch (target) {
        case DONG_SHADER_TARGET_V2_SPIRV: return embedded_shaders::ShaderTarget::Spirv;
        case DONG_SHADER_TARGET_V2_DXIL:  return embedded_shaders::ShaderTarget::Dxil;
        case DONG_SHADER_TARGET_V2_MSL:   return embedded_shaders::ShaderTarget::Msl;
        case DONG_SHADER_TARGET_V2_WGSL:  return embedded_shaders::ShaderTarget::Wgsl;
        default:                          return defaultShaderTargetV2();
    }
}

constexpr DongShaderTargetV2 toPublicShaderTarget(embedded_shaders::ShaderTarget target) noexcept {
    switch (target) {
        case embedded_shaders::ShaderTarget::Spirv: return DONG_SHADER_TARGET_V2_SPIRV;
        case embedded_shaders::ShaderTarget::Dxil:  return DONG_SHADER_TARGET_V2_DXIL;
        case embedded_shaders::ShaderTarget::Msl:   return DONG_SHADER_TARGET_V2_MSL;
        case embedded_shaders::ShaderTarget::Wgsl:  return DONG_SHADER_TARGET_V2_WGSL;
    }
    return DONG_SHADER_TARGET_V2_SPIRV;
}

constexpr DongGpuBindingV2 makeGpuBinding(uint32_t slot,
                                          uint32_t space,
                                          embedded_shaders::BindingKind kind,
                                          DongGpuHandleV2 handle,
                                          size_t buffer_offset = 0u,
                                          size_t buffer_size = 0u) noexcept {
    DongGpuBindingV2 b{};
    b.slot = slot;
    b.space = space;
    b.kind = static_cast<DongGpuBindingKindV2>(kind);
    b.handle = handle;
    b.buffer_offset = buffer_offset;
    b.buffer_size = buffer_size;
    return b;
}

struct GpuDriverV2Config {
    embedded_shaders::ShaderTarget shader_target = defaultShaderTargetV2();
    DongGpuTextureFormatV2 color_format = DongGpuTextureFormatV2::RGBA8_UNORM;
    size_t uniform_ring_bytes = 64u * 1024u;
    size_t uber_instance_ring_bytes = 256u * 1024u;
    size_t slug_instance_ring_bytes = 256u * 1024u;
    size_t gradient_stop_ring_bytes = 64u * 1024u;
    size_t nine_slice_ring_bytes = 16u * 1024u;
    size_t clip_ring_bytes = 16u * 1024u;
    size_t video_instance_ring_bytes = 16u * 1024u;
    size_t filter_uniform_ring_bytes = 64u * 1024u;
    size_t buffer_offset_alignment = 256u;

    // Bounded LRU eviction policy for pooled offscreen layer / blur pyramid RTs.
    size_t max_pooled_layer_rts = 24u;
    size_t max_pooled_layer_rt_bytes = 64u * 1024u * 1024u;
    uint64_t layer_rt_idle_frames_before_evict = 16u;
};

struct GpuDriverV2FrameStats {
    uint64_t fence = 0;
    size_t curve_rows_uploaded = 0;
    size_t band_rows_uploaded = 0;
    size_t slug_bytes_uploaded = 0;
    size_t buffer_bytes_uploaded = 0;
    uint32_t copy_passes = 0;
    uint32_t render_passes = 0;
    uint32_t uber_draws = 0;
    uint32_t slug_draws = 0;
    uint32_t layer_composites = 0;
    uint32_t host_views = 0;
    uint32_t retired_buffers_reaped = 0;
    uint32_t retired_textures_reaped = 0;
    uint32_t layer_rts_evicted = 0;
    uint32_t ring_grows = 0;
};

class GpuDriverV2 {
public:
    GpuDriverV2() = default;
    ~GpuDriverV2();

    GpuDriverV2(const GpuDriverV2&) = delete;
    GpuDriverV2& operator=(const GpuDriverV2&) = delete;

    // Initializes precompiled UberQuadV2, SlugTextV2, VideoYuvV2 & FilterBlurV2 pipelines,
    // sampler, default 1x1 white atlas fallback texture, and persistent ring buffers.
    bool init(const DongGpuOpsV2& ops, const GpuDriverV2Config& config = {});
    void shutdown();

    bool isInitialized() const noexcept { return initialized_; }

    // Optional caller-provided image atlas texture for UberQuadV2 slot 4.
    void setImageAtlasTexture(DongGpuHandleV2 atlas_tex) noexcept { image_atlas_tex_ = atlas_tex; }

    // Optional resolver mapping GPUCommandV2::resource_id (image_id) -> GPU texture handle.
    using ResolveTextureFn = DongGpuHandleV2 (*)(void* user, uint32_t resource_id);
    void setTextureResolver(ResolveTextureFn fn, void* user) noexcept {
        resolve_tex_fn_ = fn;
        resolve_tex_user_ = user;
    }

    // Optional resolver mapping video_id -> 3 planar GPU textures (Y, U/UV, V).
    using ResolveVideoPlanesFn = bool (*)(void* user, uint32_t video_id, DongGpuHandleV2 out_planes[3]);
    void setVideoPlanesResolver(ResolveVideoPlanesFn fn, void* user) noexcept {
        resolve_video_fn_ = fn;
        resolve_video_user_ = user;
    }

    // Optional callback invoked for HostView commands inside the stream.
    using HostViewFn = void (*)(void* user, uint32_t host_view_id, const float rect[4]);
    void setHostViewCallback(HostViewFn fn, void* user) noexcept {
        host_view_fn_ = fn;
        host_view_user_ = user;
    }

    // Executes one frame into target_rt (0 = swapchain).
    bool renderFrame(const render::v2::GPUCommandStreamV2& stream,
                     render::slug::SlugCacheV2* slug_cache,
                     uint32_t viewport_w, uint32_t viewport_h,
                     DongGpuHandleV2 target_rt = kInvalidGpuHandleV2,
                     const float clear_color[4] = nullptr,
                     bool clear = true);

    // Convenience wrapper for rendering into an offscreen RT with fence tracking/reaping.
    bool renderFrameOffscreen(const render::v2::GPUCommandStreamV2& stream,
                              render::slug::SlugCacheV2* slug_cache,
                              DongGpuHandleV2 offscreen_rt,
                              uint32_t width, uint32_t height,
                              const float clear_color[4] = nullptr,
                              bool clear = true);

    // Explicitly poll completed fence and reap retired buffers/textures and idle layer RTs.
    void reapCompleted();

    const GpuDriverV2FrameStats& lastFrameStats() const noexcept { return last_stats_; }
    uint64_t lastSubmittedFence() const noexcept { return last_submitted_fence_; }
    size_t pendingRetiredBufferCount() const noexcept { return retired_buffers_.size(); }
    size_t pendingRetiredTextureCount() const noexcept { return retired_textures_.size(); }
    size_t pooledLayerRtCount() const noexcept { return layer_rt_pool_.size(); }
    size_t pooledLayerRtBytes() const noexcept;

private:
    struct RetiredResource {
        DongGpuHandleV2 handle = kInvalidGpuHandleV2;
        uint64_t fence = 0;
    };

    struct RingAllocation {
        DongGpuHandleV2 handle = kInvalidGpuHandleV2;
        size_t offset = 0;
        size_t size = 0;
    };

    struct RingBuffer {
        DongGpuHandleV2 handle = kInvalidGpuHandleV2;
        size_t capacity = 0;
        size_t write_cursor = 0;
        DongGpuBufferUsageV2 usage = DongGpuBufferUsageV2::Storage;
        const char* debug_name = nullptr;

        struct InFlight {
            size_t begin = 0;
            size_t end = 0;
            uint64_t fence = 0;
        };
        std::vector<InFlight> in_flight;
    };

    struct LayerRtEntry {
        DongGpuHandleV2 handle = kInvalidGpuHandleV2;
        uint32_t width = 0;
        uint32_t height = 0;
        size_t byte_size = 0;
        uint64_t last_fence = 0;
        uint64_t last_used_frame = 0;
        bool in_use = false;
    };

    static constexpr uint32_t kMaxKawaseLevels = 6u;

    struct BlurChainPlan {
        uint8_t mode = 0;          // 0 = color-matrix only (1 pass), 1 = 13-tap Gaussian (2 passes), 2 = Dual-Kawase (2*levels passes)
        uint8_t kawase_levels = 0; // 2..kMaxKawaseLevels when mode == 2
        uint8_t pass_count = 0;    // total filter uniform blocks uploaded
        float kawase_scale = 1.0f;
        uint32_t level_w[kMaxKawaseLevels] = {};
        uint32_t level_h[kMaxKawaseLevels] = {};
        size_t uniform_base_offset = 0;
        uint32_t copy_x = 0;
        uint32_t copy_y = 0;
        uint32_t copy_w = 0;
        uint32_t copy_h = 0;
    };

    struct ActiveLayer {
        DongGpuHandleV2 target_rt = kInvalidGpuHandleV2;
        uint32_t width = 0;
        uint32_t height = 0;
        uint64_t layer_id = 0;
        float opacity = 1.0f;
        uint32_t transform_index = 0;
        float origin_x = 0.0f;
        float origin_y = 0.0f;
        float local_to_rt[16] = {
            1.0f, 0.0f, 0.0f, 0.0f,
            0.0f, 1.0f, 0.0f, 0.0f,
            0.0f, 0.0f, 1.0f, 0.0f,
            0.0f, 0.0f, 0.0f, 1.0f,
        };
        bool empty_cull = false;
        bool is_pool_rt = false;
        size_t pool_index = 0;
        size_t composite_uber_offset = 0;
        bool has_filter = false;
        BlurChainPlan filter_plan{};
    };

    bool createPipelines();
    bool initRing(RingBuffer& ring, size_t initial_bytes, DongGpuBufferUsageV2 usage, const char* name);
    void destroyRing(RingBuffer& ring);
    RingAllocation allocateFromRing(RingBuffer& ring, size_t bytes, size_t alignment, uint64_t frame_fence_tag);
    void stampRingFence(RingBuffer& ring, uint64_t temp_tag, uint64_t actual_fence);
    void rollbackRingFence(RingBuffer& ring, uint64_t temp_tag);
    void reapRing(RingBuffer& ring, uint64_t completed_fence);

    void ensureSlugTextures(render::slug::SlugCacheV2& cache, bool& out_copy_open);
    void uploadSlugDirtyRows(render::slug::SlugCacheV2& cache, bool& out_copy_open);
    void ensureCopyPass(bool& copy_open);

    size_t acquireLayerRt(uint32_t width, uint32_t height);
    void releaseLayerRt(size_t pool_idx, uint64_t fence);
    void evictLayerRtPoolLru();

    DongGpuOpsV2 ops_{};
    GpuDriverV2Config cfg_{};
    bool initialized_ = false;

    const embedded_shaders::EmbeddedShader* uber_shader_ = nullptr;
    const embedded_shaders::EmbeddedShader* slug_shader_ = nullptr;
    const embedded_shaders::EmbeddedShader* video_yuv_shader_ = nullptr;
    const embedded_shaders::EmbeddedShader* filter_blur_shader_ = nullptr;
    DongGpuHandleV2 uber_pipeline_ = kInvalidGpuHandleV2;
    DongGpuHandleV2 slug_pipeline_ = kInvalidGpuHandleV2;
    DongGpuHandleV2 video_yuv_pipeline_ = kInvalidGpuHandleV2;
    DongGpuHandleV2 filter_blur_pipeline_ = kInvalidGpuHandleV2;
    DongGpuHandleV2 atlas_sampler_ = kInvalidGpuHandleV2;
    DongGpuHandleV2 white_atlas_tex_ = kInvalidGpuHandleV2;
    DongGpuHandleV2 image_atlas_tex_ = kInvalidGpuHandleV2;

    DongGpuHandleV2 slug_curve_tex_ = kInvalidGpuHandleV2;
    uint32_t slug_curve_tex_w_ = 0;
    uint32_t slug_curve_tex_h_ = 0;
    DongGpuHandleV2 slug_band_tex_ = kInvalidGpuHandleV2;
    uint32_t slug_band_tex_w_ = 0;
    uint32_t slug_band_tex_h_ = 0;
    uint64_t last_slug_epoch_ = 0;

    RingBuffer uniform_ring_;
    RingBuffer uber_ring_;
    RingBuffer slug_ring_;
    RingBuffer stop_ring_;
    RingBuffer nine_slice_ring_;
    RingBuffer clip_ring_;
    RingBuffer video_ring_;
    RingBuffer filter_uniform_ring_;

    // Reusable dummy 1-element storage uploads for empty auxiliary buffers.
    DongGpuHandleV2 dummy_stop_buf_ = kInvalidGpuHandleV2;
    DongGpuHandleV2 dummy_nine_slice_buf_ = kInvalidGpuHandleV2;
    DongGpuHandleV2 dummy_clip_buf_ = kInvalidGpuHandleV2;

    std::vector<RetiredResource> retired_buffers_;
    std::vector<RetiredResource> retired_textures_;
    std::vector<LayerRtEntry> layer_rt_pool_;

    // Reusable CPU staging scratch vectors (0 allocations in steady state).
    std::vector<render::slug::CurveTexelFP16> curve_upload_scratch_;
    std::vector<render::slug::BandTexelU16> band_upload_scratch_;
    std::vector<DongClipRectV2> clip_upload_scratch_;
    std::vector<DongUberQuadInstanceV2> uber_upload_scratch_;

    uint64_t frame_counter_ = 0;
    uint64_t last_submitted_fence_ = 0;
    uint64_t next_temp_fence_tag_ = 0xFFFFFFFF00000001ULL;

    ResolveTextureFn resolve_tex_fn_ = nullptr;
    void* resolve_tex_user_ = nullptr;
    ResolveVideoPlanesFn resolve_video_fn_ = nullptr;
    void* resolve_video_user_ = nullptr;
    HostViewFn host_view_fn_ = nullptr;
    void* host_view_user_ = nullptr;

    GpuDriverV2FrameStats last_stats_{};
};

} // namespace dong::gpu_backend::v2
