/**
 * @file dong_gpu_wgpu_ops_v2.hpp
 * @brief Self-contained C11 / C++20 WebGPU adapter for Dong v2 (DongGpuOpsV2 + DongGpuSurfaceOpsV2).
 *
 * Consumes embedded Slang ShaderTarget::Wgsl directly via a portable C11 function pointer
 * table (DongWgpuProcTableV2) matching standard webgpu.h / Dawn / wgpu-native / Browser JS-bridge
 * semantics with ZERO hard link dependency, compiling cleanly on native x86_64/arm64 and wasm32-wasi.
 */

#ifndef DONG_GPU_WGPU_OPS_V2_HPP
#define DONG_GPU_WGPU_OPS_V2_HPP

#include "../../include/dong_gpu_ops_v2.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct DongWgpuDeviceImpl*            DongWgpuDevice;
typedef struct DongWgpuQueueImpl*             DongWgpuQueue;
typedef struct DongWgpuBufferImpl*            DongWgpuBuffer;
typedef struct DongWgpuTextureImpl*           DongWgpuTexture;
typedef struct DongWgpuTextureViewImpl*       DongWgpuTextureView;
typedef struct DongWgpuSamplerImpl*           DongWgpuSampler;
typedef struct DongWgpuShaderModuleImpl*      DongWgpuShaderModule;
typedef struct DongWgpuBindGroupLayoutImpl*   DongWgpuBindGroupLayout;
typedef struct DongWgpuBindGroupImpl*         DongWgpuBindGroup;
typedef struct DongWgpuPipelineLayoutImpl*    DongWgpuPipelineLayout;
typedef struct DongWgpuRenderPipelineImpl*    DongWgpuRenderPipeline;
typedef struct DongWgpuCommandEncoderImpl*    DongWgpuCommandEncoder;
typedef struct DongWgpuRenderPassEncoderImpl* DongWgpuRenderPassEncoder;
typedef struct DongWgpuCommandBufferImpl*     DongWgpuCommandBuffer;
typedef struct DongWgpuSurfaceImpl*           DongWgpuSurface;

typedef uint32_t DongWgpuBufferUsageFlags;
enum {
    DONG_WGPU_BUFFER_USAGE_COPY_SRC = 0x0004u,
    DONG_WGPU_BUFFER_USAGE_COPY_DST = 0x0008u,
    DONG_WGPU_BUFFER_USAGE_UNIFORM  = 0x0040u,
    DONG_WGPU_BUFFER_USAGE_STORAGE  = 0x0080u
};

typedef uint32_t DongWgpuTextureUsageFlags;
enum {
    DONG_WGPU_TEXTURE_USAGE_COPY_SRC          = 0x0001u,
    DONG_WGPU_TEXTURE_USAGE_COPY_DST          = 0x0002u,
    DONG_WGPU_TEXTURE_USAGE_TEXTURE_BINDING   = 0x0004u,
    DONG_WGPU_TEXTURE_USAGE_RENDER_ATTACHMENT = 0x0010u
};

typedef uint32_t DongWgpuTextureFormat;
enum {
    DONG_WGPU_FORMAT_RGBA8_UNORM  = 0x0012u,
    DONG_WGPU_FORMAT_BGRA8_UNORM  = 0x0017u,
    DONG_WGPU_FORMAT_R8_UNORM     = 0x0001u,
    DONG_WGPU_FORMAT_RG8_UNORM    = 0x0009u,
    DONG_WGPU_FORMAT_RG16_UINT    = 0x000Eu,
    DONG_WGPU_FORMAT_RGBA16_FLOAT = 0x001Fu
};

typedef uint32_t DongWgpuSampleType;
enum {
    DONG_WGPU_SAMPLE_TYPE_FLOAT              = 1u,
    DONG_WGPU_SAMPLE_TYPE_UNFILTERABLE_FLOAT = 2u,
    DONG_WGPU_SAMPLE_TYPE_UINT               = 5u
};

typedef uint32_t DongWgpuBufferBindingType;
enum {
    DONG_WGPU_BUFFER_BINDING_UNIFORM           = 1u,
    DONG_WGPU_BUFFER_BINDING_READ_ONLY_STORAGE = 3u
};

typedef struct DongWgpuBindGroupLayoutEntryV2 {
    uint32_t             binding;
    uint32_t             visibility; /* bit0=Vertex, bit1=Fragment, bit2=Compute */
    DongGpuBindingKindV2 kind;
    uint8_t              sample_type;       /* DongWgpuSampleType when kind==TEXTURE */
    uint8_t              buffer_bind_type;  /* DongWgpuBufferBindingType when kind==BUFFER/CBUFFER */
    uint8_t              non_filtering_sampler;
} DongWgpuBindGroupLayoutEntryV2;

typedef struct DongWgpuBindGroupEntryV2 {
    uint32_t            binding;
    DongWgpuBuffer      buffer;
    uint64_t            offset;
    uint64_t            size;
    DongWgpuTextureView texture_view;
    DongWgpuSampler     sampler;
} DongWgpuBindGroupEntryV2;

typedef struct DongWgpuRenderPipelineDescV2 {
    const char*              label;
    DongWgpuPipelineLayout   layout;
    DongWgpuShaderModule     vs_module;
    const char*              vs_entry;
    DongWgpuShaderModule     fs_module;
    const char*              fs_entry;
    DongWgpuTextureFormat    color_format;
    DongBool                 premultiplied_blend;
    DongBool                 triangle_strip;
    uint8_t                  reserved[2];
} DongWgpuRenderPipelineDescV2;

typedef struct DongWgpuTextureDescV2 {
    const char*               label;
    uint32_t                  width;
    uint32_t                  height;
    uint32_t                  mip_level_count;
    DongWgpuTextureFormat     format;
    DongWgpuTextureUsageFlags usage;
} DongWgpuTextureDescV2;

/** Portable C11 WebGPU dispatch table (compatible with Dawn, wgpu-native, and Wasm JS bridges). */
typedef struct DongWgpuProcTableV2 {
    void* user_data;

    DongWgpuBuffer (*device_create_buffer)(DongWgpuDevice dev, uint64_t size,
                                           DongWgpuBufferUsageFlags usage, const char* label);
    void (*buffer_release)(DongWgpuBuffer buf);

    DongWgpuTexture (*device_create_texture)(DongWgpuDevice dev, const DongWgpuTextureDescV2* desc);
    DongWgpuTextureView (*texture_create_view)(DongWgpuTexture tex, DongWgpuTextureFormat fmt,
                                               uint32_t base_mip, uint32_t mip_count);
    void (*texture_view_release)(DongWgpuTextureView view);
    void (*texture_release)(DongWgpuTexture tex);

    DongWgpuSampler (*device_create_sampler)(DongWgpuDevice dev, DongBool linear_filter);
    void (*sampler_release)(DongWgpuSampler sampler);

    DongWgpuShaderModule (*device_create_wgsl_module)(DongWgpuDevice dev, const char* wgsl_cstr, const char* label);
    void (*shader_module_release)(DongWgpuShaderModule mod);

    DongWgpuBindGroupLayout (*device_create_bind_group_layout)(
        DongWgpuDevice dev, const DongWgpuBindGroupLayoutEntryV2* entries, size_t entry_count);
    void (*bind_group_layout_release)(DongWgpuBindGroupLayout bgl);

    DongWgpuPipelineLayout (*device_create_pipeline_layout)(
        DongWgpuDevice dev, DongWgpuBindGroupLayout bgl);
    void (*pipeline_layout_release)(DongWgpuPipelineLayout pl);

    DongWgpuRenderPipeline (*device_create_render_pipeline)(
        DongWgpuDevice dev, const DongWgpuRenderPipelineDescV2* desc);
    void (*render_pipeline_release)(DongWgpuRenderPipeline pipe);

    DongWgpuBindGroup (*device_create_bind_group)(
        DongWgpuDevice dev, DongWgpuBindGroupLayout bgl,
        const DongWgpuBindGroupEntryV2* entries, size_t entry_count);
    void (*bind_group_release)(DongWgpuBindGroup bg);

    void (*queue_write_buffer)(DongWgpuQueue queue, DongWgpuBuffer buf, uint64_t offset,
                               const void* data, size_t size);
    void (*queue_write_texture)(DongWgpuQueue queue, DongWgpuTexture tex,
                                uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                                const void* data, size_t bytes_per_row, size_t data_size);

    DongWgpuCommandEncoder (*device_create_command_encoder)(DongWgpuDevice dev);
    void (*encoder_copy_texture_to_texture)(
        DongWgpuCommandEncoder enc,
        DongWgpuTexture src_tex, uint32_t src_x, uint32_t src_y,
        DongWgpuTexture dst_tex, uint32_t dst_x, uint32_t dst_y,
        uint32_t w, uint32_t h);
    DongWgpuRenderPassEncoder (*encoder_begin_render_pass)(
        DongWgpuCommandEncoder enc, DongWgpuTextureView target_view,
        const float clear_color[4], DongBool clear);
    void (*render_pass_set_pipeline)(DongWgpuRenderPassEncoder pass, DongWgpuRenderPipeline pipe);
    void (*render_pass_set_bind_group)(DongWgpuRenderPassEncoder pass, uint32_t group_index, DongWgpuBindGroup bg);
    void (*render_pass_set_viewport)(DongWgpuRenderPassEncoder pass, float x, float y, float w, float h);
    void (*render_pass_set_scissor)(DongWgpuRenderPassEncoder pass, uint32_t x, uint32_t y, uint32_t w, uint32_t h);
    void (*render_pass_draw)(DongWgpuRenderPassEncoder pass, uint32_t vertex_count, uint32_t instance_count,
                             uint32_t first_vertex, uint32_t first_instance);
    void (*render_pass_end)(DongWgpuRenderPassEncoder pass);
    void (*render_pass_release)(DongWgpuRenderPassEncoder pass);
    DongWgpuCommandBuffer (*encoder_finish)(DongWgpuCommandEncoder enc);
    void (*command_encoder_release)(DongWgpuCommandEncoder enc);

    void (*queue_submit)(DongWgpuQueue queue, DongWgpuCommandBuffer cmd);
    void (*command_buffer_release)(DongWgpuCommandBuffer cmd);

    /* Optional async/polled fence & canvas surface hooks (may be NULL in synchronous Wasm bridges). */
    uint64_t (*query_completed_work_serial)(void* user_data, DongWgpuQueue queue);
    void     (*wait_work_serial)(void* user_data, DongWgpuQueue queue, uint64_t serial);
    DongBool (*readback_texture_rgba8)(void* user_data, DongWgpuDevice dev, DongWgpuQueue queue,
                                       DongWgpuTexture tex, uint32_t w, uint32_t h,
                                       uint8_t* out_rgba, size_t capacity_bytes);

    DongBool (*surface_configure)(void* user_data, DongWgpuDevice dev, DongWgpuSurface surface,
                                  DongWgpuTextureFormat format, uint32_t width, uint32_t height, DongBool vsync);
    DongWgpuTextureView (*surface_acquire_view)(void* user_data, DongWgpuSurface surface, DongWgpuTexture* out_tex);
    DongBool (*surface_present)(void* user_data, DongWgpuSurface surface);
    void     (*surface_unconfigure)(void* user_data, DongWgpuSurface surface);
} DongWgpuProcTableV2;

typedef struct DongWgpuAdapterV2 DongWgpuAdapterV2;

/** Pure C11 WebGPU adapter lifecycle (usable from both C11 and C++20). */
DongWgpuAdapterV2*  dong_wgpu_adapter_v2_create(DongWgpuDevice device,
                                                DongWgpuQueue queue,
                                                const DongWgpuProcTableV2* procs);
void                dong_wgpu_adapter_v2_destroy(DongWgpuAdapterV2* adapter);
DongGpuOpsV2        dong_wgpu_adapter_v2_get_ops(DongWgpuAdapterV2* adapter);
DongGpuSurfaceOpsV2 dong_wgpu_adapter_v2_get_surface_ops(DongWgpuAdapterV2* adapter);
uint64_t            dong_wgpu_adapter_v2_submit_count(const DongWgpuAdapterV2* adapter);

#ifdef __cplusplus
} /* extern "C" */

namespace dong::gpu_backend::v2 {

struct WebGpuOpsV2LiveCounts {
    size_t buffers = 0;
    size_t textures = 0;
    size_t samplers = 0;
    size_t pipelines = 0;
    uint64_t queue_submits = 0;
};

class WebGpuOpsV2 {
public:
    WebGpuOpsV2() = default;
    ~WebGpuOpsV2();

    WebGpuOpsV2(const WebGpuOpsV2&) = delete;
    WebGpuOpsV2& operator=(const WebGpuOpsV2&) = delete;

    bool init(DongWgpuDevice device, DongWgpuQueue queue, const DongWgpuProcTableV2& procs);
    void shutdown();

    bool isInitialized() const noexcept { return adapter_ != nullptr; }

    DongGpuOpsV2 ops() noexcept;
    DongGpuSurfaceOpsV2 surfaceOps() noexcept;

    DongGpuHandleV2 createOffscreenTarget(uint32_t width, uint32_t height,
                                          DongGpuTextureFormatV2 format = DongGpuTextureFormatV2::RGBA8_UNORM);
    void destroyOffscreenTarget(DongGpuHandleV2 handle);

    WebGpuOpsV2LiveCounts liveCounts() const noexcept;
    uint64_t queueSubmitCount() const noexcept;

private:
    DongWgpuAdapterV2* adapter_ = nullptr;
};

} // namespace dong::gpu_backend::v2
#endif

#endif /* DONG_GPU_WGPU_OPS_V2_HPP */
