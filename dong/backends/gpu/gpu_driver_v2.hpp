#pragma once

#include "generated_shaders/dong_shaders_embedded.hpp"
#include "shaders/dong_shader_types_v2.h"
#include "../../src/render/render_ir_v2.hpp"
#include "../../src/render/slug/slug_cache_v2.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace dong::gpu_backend::v2 {

using DongGpuHandleV2 = uint64_t;
inline constexpr DongGpuHandleV2 kInvalidGpuHandleV2 = 0;

enum class DongGpuBufferUsageV2 : uint8_t {
    Uniform = 0,
    Storage = 1,
};

enum class DongGpuTextureFormatV2 : uint8_t {
    RGBA8_UNORM  = 0,
    RGBA16_FLOAT = 1,
    RG16_UINT    = 2,
    R8_UNORM     = 3,
    RG8_UNORM    = 4,
};

enum class DongGpuBlendModeV2 : uint8_t {
    // Premultiplied alpha: src = One, dst = InvSrcAlpha, op = Add (color & alpha).
    PremulAlpha = 0,
};

enum class DongGpuSamplerFilterV2 : uint8_t {
    Linear  = 0,
    Nearest = 1,
};

struct DongGpuBufferDescV2 {
    size_t size_bytes = 0;
    DongGpuBufferUsageV2 usage = DongGpuBufferUsageV2::Storage;
    const char* debug_name = nullptr;
};

struct DongGpuTextureDescV2 {
    uint32_t width = 0;
    uint32_t height = 0;
    DongGpuTextureFormatV2 format = DongGpuTextureFormatV2::RGBA8_UNORM;
    bool render_target = false;
    const char* debug_name = nullptr;
};

struct DongGpuPipelineDescV2 {
    const char* name = nullptr;
    embedded_shaders::ByteSlice vs_code{};
    embedded_shaders::ByteSlice fs_code{};
    const char* vs_entry = "vsMain";
    const char* fs_entry = "fsMain";
    const embedded_shaders::BindingDesc* bindings = nullptr;
    size_t binding_count = 0;
    DongGpuBlendModeV2 blend_mode = DongGpuBlendModeV2::PremulAlpha;
    DongGpuTextureFormatV2 color_format = DongGpuTextureFormatV2::RGBA8_UNORM;
    // Always true for v2 instanced quad pipelines (SV_VertexID 0..3, 0 index buffers).
    bool triangle_strip = true;
};

struct DongGpuBindingV2 {
    uint32_t slot = 0;
    uint32_t space = 0;
    embedded_shaders::BindingKind kind = embedded_shaders::BindingKind::Buffer;
    DongGpuHandleV2 handle = kInvalidGpuHandleV2;
    size_t buffer_offset = 0;
    size_t buffer_size = 0;
};

struct DongGpuDrawDescV2 {
    DongGpuHandleV2 pipeline = kInvalidGpuHandleV2;
    const DongGpuBindingV2* bindings = nullptr;
    size_t binding_count = 0;
    uint32_t vertex_count = 4;
    uint32_t instance_count = 1;
    uint32_t first_instance = 0;
};

struct DongGpuScissorV2 {
    int32_t x = 0;
    int32_t y = 0;
    uint32_t w = 0;
    uint32_t h = 0;
};

// Matches UberQuadUniforms and SlugUniformsV2 (80 bytes, column_major mat4).
struct alignas(16) DongGpuUniformsV2 {
    float viewport[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    float transform[16] = {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    };
};
static_assert(sizeof(DongGpuUniformsV2) == 80, "DongGpuUniformsV2 must be 80 bytes");

// Backend-agnostic GPU operations vtable (zero SDL3, zero slang-compiler, zero DXC).
struct DongGpuOpsV2 {
    void* user_data = nullptr;

    DongGpuHandleV2 (*create_buffer)(void* ctx, const DongGpuBufferDescV2* desc) = nullptr;
    void (*destroy_buffer)(void* ctx, DongGpuHandleV2 buf) = nullptr;

    DongGpuHandleV2 (*create_texture)(void* ctx, const DongGpuTextureDescV2* desc) = nullptr;
    void (*destroy_texture)(void* ctx, DongGpuHandleV2 tex) = nullptr;

    DongGpuHandleV2 (*create_sampler)(void* ctx, DongGpuSamplerFilterV2 filter) = nullptr;
    void (*destroy_sampler)(void* ctx, DongGpuHandleV2 sampler) = nullptr;

    DongGpuHandleV2 (*create_pipeline)(void* ctx, const DongGpuPipelineDescV2* desc) = nullptr;
    void (*destroy_pipeline)(void* ctx, DongGpuHandleV2 pipe) = nullptr;

    void (*begin_copy_pass)(void* ctx) = nullptr;
    void (*upload_buffer_region)(void* ctx, DongGpuHandleV2 buf, size_t dst_offset,
                                 const void* data, size_t size_bytes) = nullptr;
    void (*upload_texture_subrect)(void* ctx, DongGpuHandleV2 tex,
                                   uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                                   const void* data, size_t row_pitch_bytes) = nullptr;
    // Optional GPU-to-GPU subrect copy (used for CSS backdrop-filter snapshots).
    void (*copy_texture_subrect)(void* ctx,
                                 DongGpuHandleV2 src_tex, uint32_t src_x, uint32_t src_y,
                                 DongGpuHandleV2 dst_tex, uint32_t dst_x, uint32_t dst_y,
                                 uint32_t w, uint32_t h) = nullptr;
    void (*end_copy_pass)(void* ctx) = nullptr;

    void (*begin_render_pass)(void* ctx, DongGpuHandleV2 target_rt,
                              const float clear_color[4], bool clear,
                              uint32_t width, uint32_t height) = nullptr;
    void (*set_scissor)(void* ctx, const DongGpuScissorV2* scissor) = nullptr;
    void (*draw_instanced)(void* ctx, const DongGpuDrawDescV2* desc) = nullptr;
    void (*end_render_pass)(void* ctx) = nullptr;

    uint64_t (*submit_and_signal)(void* ctx) = nullptr;
    uint64_t (*query_completed_fence)(void* ctx) = nullptr;
    void (*wait_fence)(void* ctx, uint64_t fence_value) = nullptr;
};

constexpr embedded_shaders::ShaderTarget defaultShaderTargetV2() noexcept {
#if defined(DONG_SHADER_TARGET_MSL)
    return embedded_shaders::ShaderTarget::Msl;
#elif defined(DONG_SHADER_TARGET_DXIL)
    return embedded_shaders::ShaderTarget::Dxil;
#elif defined(DONG_SHADER_TARGET_WGSL)
    return embedded_shaders::ShaderTarget::Wgsl;
#else
    return embedded_shaders::ShaderTarget::Spirv;
#endif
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
    size_t filter_uniform_ring_bytes = 32u * 1024u;
    size_t buffer_offset_alignment = 256u;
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
    uint32_t ring_grows = 0;
};

class GpuDriverV2 {
public:
    GpuDriverV2() = default;
    ~GpuDriverV2();

    GpuDriverV2(const GpuDriverV2&) = delete;
    GpuDriverV2& operator=(const GpuDriverV2&) = delete;

    // Initializes precompiled UberQuadV2 & SlugTextV2 pipelines, sampler,
    // default 1x1 white atlas fallback texture, and persistent ring buffers.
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
    // Performs dirty Slug curve/band row-subrect uploads + ring-buffer uploads
    // in a single CopyPass before UIMain, then emits 1 uninterrupted render pass
    // whenever no BeginLayer/EndLayer commands interrupt the stream.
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
        uint64_t last_fence = 0;
        bool in_use = false;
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
        bool is_pool_rt = false;
        size_t pool_index = 0;
        size_t composite_uber_offset = 0; // pre-allocated in frame uber upload slice
        bool has_filter = false;
        bool filter_has_blur = false;
        size_t filter_pass1_offset = 0;
        size_t filter_pass2_offset = 0;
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
