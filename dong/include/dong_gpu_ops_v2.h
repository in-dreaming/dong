/**
 * @file dong_gpu_ops_v2.h
 * @brief Public C11/C++20 GPU Hardware Abstraction Layer (HAL), Window Surface,
 *        and Zero-Copy External Texture ABI for Dong v2.
 *
 * Strictly standalone: zero Vulkan, Metal, WebGPU, D3D12, X11, Win32, or C++ stdlib
 * header dependencies. Consumed identically by VulkanOpsV2, MetalOpsV2, WebGpuOpsV2,
 * GpuDriverV2, DongRenderContextV2, and custom host game engines.
 */

#ifndef DONG_GPU_OPS_V2_H
#define DONG_GPU_OPS_V2_H

#include "dong_dom_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

#if defined(__cplusplus)
    #define DONG_GPU_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
#else
    #define DONG_GPU_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
#endif

/** Opaque 64-bit GPU resource handle (buffer, texture, sampler, pipeline). */
typedef uint64_t DongGpuHandleV2;
#define DONG_INVALID_GPU_HANDLE_V2 ((DongGpuHandleV2)0u)

/** Offline-precompiled Slang shader bytecode target selector. */
typedef uint8_t DongShaderTargetV2;
enum {
    DONG_SHADER_TARGET_V2_SPIRV = 0u, /**< Vulkan 1.2+ SPIR-V 1.5 */
    DONG_SHADER_TARGET_V2_DXIL  = 1u, /**< Direct3D 12 DXIL SM 6.0 */
    DONG_SHADER_TARGET_V2_MSL   = 2u, /**< Apple Metal Shading Language (macOS / iOS) */
    DONG_SHADER_TARGET_V2_WGSL  = 3u, /**< WebGPU Shading Language (Native / Browser Wasm) */
    DONG_SHADER_TARGET_V2_AUTO  = 0xFFu
};

/** Reflected shader resource binding category (matches Slang precompiler BindingKind). */
typedef uint8_t DongGpuBindingKindV2;
enum {
    DONG_GPU_BINDING_KIND_TEXTURE         = 0u,
    DONG_GPU_BINDING_KIND_SAMPLER         = 1u,
    DONG_GPU_BINDING_KIND_CONSTANT_BUFFER = 2u,
    DONG_GPU_BINDING_KIND_BUFFER          = 3u,
    DONG_GPU_BINDING_KIND_OTHER           = 4u
};

/** Shader stage visibility bitmask for DongGpuShaderBindingDescV2::stage_mask. */
enum {
    DONG_GPU_STAGE_VERTEX_BIT   = 1u << 0,
    DONG_GPU_STAGE_FRAGMENT_BIT = 1u << 1,
    DONG_GPU_STAGE_COMPUTE_BIT  = 1u << 2
};

#ifdef __cplusplus
enum class DongGpuBufferUsageV2 : uint8_t {
    Uniform = 0u,
    Storage = 1u,
};
inline constexpr DongGpuBufferUsageV2 DONG_GPU_BUFFER_USAGE_UNIFORM = DongGpuBufferUsageV2::Uniform;
inline constexpr DongGpuBufferUsageV2 DONG_GPU_BUFFER_USAGE_STORAGE = DongGpuBufferUsageV2::Storage;

enum class DongGpuTextureFormatV2 : uint8_t {
    RGBA8_UNORM  = 0u,
    RGBA16_FLOAT = 1u,
    RG16_UINT    = 2u,
    R8_UNORM     = 3u,
    RG8_UNORM    = 4u,
    BGRA8_UNORM  = 5u,
};
inline constexpr DongGpuTextureFormatV2 DONG_GPU_TEXTURE_FORMAT_RGBA8_UNORM  = DongGpuTextureFormatV2::RGBA8_UNORM;
inline constexpr DongGpuTextureFormatV2 DONG_GPU_TEXTURE_FORMAT_RGBA16_FLOAT = DongGpuTextureFormatV2::RGBA16_FLOAT;
inline constexpr DongGpuTextureFormatV2 DONG_GPU_TEXTURE_FORMAT_RG16_UINT    = DongGpuTextureFormatV2::RG16_UINT;
inline constexpr DongGpuTextureFormatV2 DONG_GPU_TEXTURE_FORMAT_R8_UNORM     = DongGpuTextureFormatV2::R8_UNORM;
inline constexpr DongGpuTextureFormatV2 DONG_GPU_TEXTURE_FORMAT_RG8_UNORM    = DongGpuTextureFormatV2::RG8_UNORM;
inline constexpr DongGpuTextureFormatV2 DONG_GPU_TEXTURE_FORMAT_BGRA8_UNORM  = DongGpuTextureFormatV2::BGRA8_UNORM;

enum class DongGpuBlendModeV2 : uint8_t {
    PremulAlpha = 0u,
};
inline constexpr DongGpuBlendModeV2 DONG_GPU_BLEND_MODE_PREMUL_ALPHA = DongGpuBlendModeV2::PremulAlpha;

enum class DongGpuSamplerFilterV2 : uint8_t {
    Linear  = 0u,
    Nearest = 1u,
};
inline constexpr DongGpuSamplerFilterV2 DONG_GPU_SAMPLER_FILTER_LINEAR  = DongGpuSamplerFilterV2::Linear;
inline constexpr DongGpuSamplerFilterV2 DONG_GPU_SAMPLER_FILTER_NEAREST = DongGpuSamplerFilterV2::Nearest;
#else
typedef uint8_t DongGpuBufferUsageV2;
enum {
    DONG_GPU_BUFFER_USAGE_UNIFORM = 0u,
    DONG_GPU_BUFFER_USAGE_STORAGE = 1u
};

typedef uint8_t DongGpuTextureFormatV2;
enum {
    DONG_GPU_TEXTURE_FORMAT_RGBA8_UNORM  = 0u,
    DONG_GPU_TEXTURE_FORMAT_RGBA16_FLOAT = 1u,
    DONG_GPU_TEXTURE_FORMAT_RG16_UINT    = 2u,
    DONG_GPU_TEXTURE_FORMAT_R8_UNORM     = 3u,
    DONG_GPU_TEXTURE_FORMAT_RG8_UNORM    = 4u,
    DONG_GPU_TEXTURE_FORMAT_BGRA8_UNORM  = 5u
};

typedef uint8_t DongGpuBlendModeV2;
enum {
    DONG_GPU_BLEND_MODE_PREMUL_ALPHA = 0u
};

typedef uint8_t DongGpuSamplerFilterV2;
enum {
    DONG_GPU_SAMPLER_FILTER_LINEAR  = 0u,
    DONG_GPU_SAMPLER_FILTER_NEAREST = 1u
};
#endif

DONG_GPU_STATIC_ASSERT(sizeof(DongGpuHandleV2) == 8, "DongGpuHandleV2 must be 8 bytes");
DONG_GPU_STATIC_ASSERT(sizeof(DongShaderTargetV2) == 1, "DongShaderTargetV2 must be 1 byte");
DONG_GPU_STATIC_ASSERT(sizeof(DongGpuBindingKindV2) == 1, "DongGpuBindingKindV2 must be 1 byte");
DONG_GPU_STATIC_ASSERT(sizeof(DongGpuBufferUsageV2) == 1, "DongGpuBufferUsageV2 must be 1 byte");
DONG_GPU_STATIC_ASSERT(sizeof(DongGpuTextureFormatV2) == 1, "DongGpuTextureFormatV2 must be 1 byte");
DONG_GPU_STATIC_ASSERT(sizeof(DongGpuBlendModeV2) == 1, "DongGpuBlendModeV2 must be 1 byte");
DONG_GPU_STATIC_ASSERT(sizeof(DongGpuSamplerFilterV2) == 1, "DongGpuSamplerFilterV2 must be 1 byte");

/** Immutable byte slice referencing embedded shader code (SPIR-V, MSL, WGSL, DXIL). */
typedef struct DongGpuByteSliceV2 {
    const uint8_t* data;
    size_t         size;
} DongGpuByteSliceV2;

/** Reflected pipeline resource binding descriptor (ABI-identical to embedded_shaders::BindingDesc). */
typedef struct DongGpuShaderBindingDescV2 {
    const char*          name;
    DongGpuBindingKindV2 kind;
    uint8_t              reserved0[3];
    uint32_t             slot;
    uint32_t             space;
    uint8_t              stage_mask;
    uint8_t              reserved1[3];
    uint32_t             byte_size;
} DongGpuShaderBindingDescV2;

/** GPU buffer creation descriptor. */
typedef struct DongGpuBufferDescV2 {
    size_t               size_bytes;
    DongGpuBufferUsageV2 usage;
    uint8_t              reserved[7];
    const char*          debug_name;
} DongGpuBufferDescV2;

/** GPU 2D texture / offscreen render target creation descriptor. */
typedef struct DongGpuTextureDescV2 {
    uint32_t               width;
    uint32_t               height;
    DongGpuTextureFormatV2 format;
    DongBool               render_target;
    DongBool               enable_mipmaps;
    uint8_t                reserved[5];
    const char*            debug_name;
} DongGpuTextureDescV2;

/** Graphics pipeline creation descriptor consuming precompiled shader blobs. */
typedef struct DongGpuPipelineDescV2 {
    const char*                       name;
    DongGpuByteSliceV2                vs_code;
    DongGpuByteSliceV2                fs_code;
    const char*                       vs_entry;
    const char*                       fs_entry;
    const DongGpuShaderBindingDescV2* bindings;
    size_t                            binding_count;
    DongGpuBlendModeV2                blend_mode;
    DongGpuTextureFormatV2            color_format;
    DongBool                          triangle_strip;
    uint8_t                           reserved[5];
} DongGpuPipelineDescV2;

/** Per-draw resource binding entry. */
typedef struct DongGpuBindingV2 {
    uint32_t             slot;
    uint32_t             space;
    DongGpuBindingKindV2 kind;
    uint8_t              reserved[7];
    DongGpuHandleV2      handle;
    size_t               buffer_offset;
    size_t               buffer_size;
} DongGpuBindingV2;

/** Instanced draw call descriptor (SV_VertexID 0..3 quad strip, zero vertex/index buffers). */
typedef struct DongGpuDrawDescV2 {
    DongGpuHandleV2         pipeline;
    const DongGpuBindingV2* bindings;
    size_t                  binding_count;
    uint32_t                vertex_count;
    uint32_t                instance_count;
    uint32_t                first_instance;
    uint32_t                reserved;
} DongGpuDrawDescV2;

/** Integer pixel scissor rectangle (top-left origin). */
typedef struct DongGpuScissorV2 {
    int32_t  x;
    int32_t  y;
    uint32_t w;
    uint32_t h;
} DongGpuScissorV2;

DONG_GPU_STATIC_ASSERT(sizeof(DongGpuScissorV2) == 16, "DongGpuScissorV2 must be 16 bytes");
DONG_GPU_STATIC_ASSERT(offsetof(DongGpuTextureDescV2, width) == 0, "width offset");
DONG_GPU_STATIC_ASSERT(offsetof(DongGpuTextureDescV2, height) == 4, "height offset");
DONG_GPU_STATIC_ASSERT(offsetof(DongGpuTextureDescV2, format) == 8, "format offset");
DONG_GPU_STATIC_ASSERT(offsetof(DongGpuTextureDescV2, render_target) == 9, "render_target offset");
DONG_GPU_STATIC_ASSERT(offsetof(DongGpuTextureDescV2, enable_mipmaps) == 10, "enable_mipmaps offset");
DONG_GPU_STATIC_ASSERT(offsetof(DongGpuTextureDescV2, debug_name) == 16, "debug_name offset");
DONG_GPU_STATIC_ASSERT(offsetof(DongGpuBindingV2, handle) == 16, "binding handle offset");

/** Root 80-byte view/ortho uniform block (matches UberQuadUniforms & SlugUniformsV2). */
#if defined(_MSC_VER)
__declspec(align(16))
#endif
typedef struct DongGpuUniformsV2 {
    float viewport[4];
    float transform[16];
}
#if !defined(_MSC_VER)
__attribute__((aligned(16)))
#endif
DongGpuUniformsV2;

DONG_GPU_STATIC_ASSERT(sizeof(DongGpuUniformsV2) == 80, "DongGpuUniformsV2 must be 80 bytes");
DONG_GPU_STATIC_ASSERT(offsetof(DongGpuUniformsV2, transform) == 16, "transform offset");

/* ============================================================================
 * External GPU Texture Import / Release ABI (VideoToolbox IOSurface, VkImage,
 * id<MTLTexture>, WGPUTexture, or host engine texture handles)
 * ============================================================================ */

typedef uint32_t DongGpuExternalTextureKindV2;
enum {
    DONG_GPU_EXT_TEX_NONE         = 0u,
    DONG_GPU_EXT_TEX_VULKAN_IMAGE = 1u, /**< native_handle = VkImage, native_view = VkImageView (optional) */
    DONG_GPU_EXT_TEX_METAL_TEX    = 2u, /**< native_handle = (uintptr_t)(__bridge void*)id<MTLTexture> */
    DONG_GPU_EXT_TEX_IOSURFACE    = 3u, /**< native_handle = (uintptr_t)IOSurfaceRef, plane_index = plane */
    DONG_GPU_EXT_TEX_WGPU_TEX     = 4u, /**< native_handle = (uintptr_t)WGPUTexture, native_view = WGPUTextureView */
    DONG_GPU_EXT_TEX_OPAQUE_HOST  = 5u  /**< Host-registered DongGpuHandleV2 or engine-specific ID */
};

/** Optional callback fired when the GPU backend releases an imported external texture. */
typedef void (*DongGpuExternalReleaseFnV2)(void* release_user_data, uint64_t native_handle);

typedef struct DongGpuExternalTextureDescV2 {
    uint32_t                     struct_size;         /**< sizeof(DongGpuExternalTextureDescV2) */
    DongGpuExternalTextureKindV2 kind;                /**< DONG_GPU_EXT_TEX_* */
    uint32_t                     width;               /**< Texture width in texels */
    uint32_t                     height;              /**< Texture height in texels */
    uint32_t                     plane_index;         /**< Plane index for IOSurface (0=Y/RGBA, 1=UV) */
    DongGpuTextureFormatV2       format;              /**< Logical texture format */
    DongBool                     premultiplied_alpha; /**< DONG_TRUE if RGB is already premultiplied */
    DongBool                     flip_y;              /**< DONG_TRUE if vertical flip is required */
    uint8_t                      reserved0;           /**< Must be 0 */
    uint64_t                     native_handle;       /**< Native texture or IOSurface pointer/handle */
    uint64_t                     native_view;         /**< Optional native texture view handle (0 = auto) */
    uint64_t                     sync_value;          /**< Optional timeline semaphore / fence value */
    uint32_t                     native_format;       /**< Optional native API format (0 = infer from format) */
    uint32_t                     native_layout;       /**< Optional VkImageLayout (0 = SHADER_READ_ONLY_OPTIMAL) */
    DongGpuExternalReleaseFnV2   release_callback;    /**< Optional release notification (may be NULL) */
    void*                        release_user_data;   /**< User context passed to release_callback */
} DongGpuExternalTextureDescV2;

DONG_GPU_STATIC_ASSERT(offsetof(DongGpuExternalTextureDescV2, struct_size) == 0, "struct_size offset");
DONG_GPU_STATIC_ASSERT(offsetof(DongGpuExternalTextureDescV2, kind) == 4, "kind offset");
DONG_GPU_STATIC_ASSERT(offsetof(DongGpuExternalTextureDescV2, width) == 8, "width offset");
DONG_GPU_STATIC_ASSERT(offsetof(DongGpuExternalTextureDescV2, height) == 12, "height offset");
DONG_GPU_STATIC_ASSERT(offsetof(DongGpuExternalTextureDescV2, plane_index) == 16, "plane_index offset");
DONG_GPU_STATIC_ASSERT(offsetof(DongGpuExternalTextureDescV2, format) == 20, "format offset");
DONG_GPU_STATIC_ASSERT(offsetof(DongGpuExternalTextureDescV2, native_handle) == 24, "native_handle offset");
DONG_GPU_STATIC_ASSERT(offsetof(DongGpuExternalTextureDescV2, native_view) == 32, "native_view offset");
DONG_GPU_STATIC_ASSERT(offsetof(DongGpuExternalTextureDescV2, sync_value) == 40, "sync_value offset");
DONG_GPU_STATIC_ASSERT(offsetof(DongGpuExternalTextureDescV2, native_format) == 48, "native_format offset");
DONG_GPU_STATIC_ASSERT(offsetof(DongGpuExternalTextureDescV2, native_layout) == 52, "native_layout offset");
DONG_GPU_STATIC_ASSERT(offsetof(DongGpuExternalTextureDescV2, release_callback) == 56, "release_callback offset");

/* ============================================================================
 * Native Window Surface & Swapchain Presentation ABI (DongGpuSurfaceOpsV2)
 * ============================================================================ */

typedef uint32_t DongGpuSurfaceKindV2;
enum {
    DONG_GPU_SURFACE_NONE          = 0u,
    DONG_GPU_SURFACE_WIN32         = 1u, /**< handle_a = HINSTANCE, handle_b = HWND */
    DONG_GPU_SURFACE_XLIB          = 2u, /**< handle_a = Display*,  handle_b = (void*)(uintptr_t)Window */
    DONG_GPU_SURFACE_WAYLAND       = 3u, /**< handle_a = wl_display*, handle_b = wl_surface* */
    DONG_GPU_SURFACE_ANDROID       = 4u, /**< handle_a = ANativeWindow*, handle_b = NULL */
    DONG_GPU_SURFACE_CAMETALLAYER  = 5u, /**< handle_a = (__bridge void*)CAMetalLayer*, handle_b = NULL */
    DONG_GPU_SURFACE_WEBGPU_CANVAS = 6u  /**< handle_a = WGPUSurface, handle_b = NULL */
};

typedef struct DongGpuSurfaceDescV2 {
    uint32_t             struct_size; /**< sizeof(DongGpuSurfaceDescV2) */
    DongGpuSurfaceKindV2 kind;        /**< DONG_GPU_SURFACE_* */
    void*                handle_a;    /**< Display / HINSTANCE / CAMetalLayer* / ANativeWindow* / WGPUSurface */
    void*                handle_b;    /**< HWND / X11 Window / wl_surface* (NULL if unused) */
    uint32_t             width;       /**< Physical drawable width in pixels */
    uint32_t             height;      /**< Physical drawable height in pixels */
    float                dpi_scale;   /**< Backing scale factor (1.0f if default) */
    DongBool             vsync;       /**< DONG_TRUE for FIFO/displaySync, DONG_FALSE for uncapped */
    uint8_t              reserved[3]; /**< Must be 0 */
} DongGpuSurfaceDescV2;

typedef struct DongGpuSurfaceOpsV2 {
    void* user_data;

    DongBool (*attach_surface)(void* ctx, const DongGpuSurfaceDescV2* desc);
    DongBool (*resize_surface)(void* ctx, uint32_t width, uint32_t height, float dpi_scale);
    void     (*set_vsync)(void* ctx, DongBool enabled);
    DongBool (*present_texture)(void* ctx, DongGpuHandleV2 src_rgba_tex);
    void     (*detach_surface)(void* ctx);
    DongBool (*has_surface)(const void* ctx);
} DongGpuSurfaceOpsV2;

DONG_GPU_STATIC_ASSERT(offsetof(DongGpuSurfaceDescV2, struct_size) == 0, "surface struct_size offset");
DONG_GPU_STATIC_ASSERT(offsetof(DongGpuSurfaceDescV2, kind) == 4, "surface kind offset");
DONG_GPU_STATIC_ASSERT(offsetof(DongGpuSurfaceDescV2, handle_a) == 8, "surface handle_a offset");

/* ============================================================================
 * Backend-Agnostic GPU Operations VTable (DongGpuOpsV2)
 * ============================================================================ */

typedef struct DongGpuOpsV2 {
    void* user_data;

    DongGpuHandleV2 (*create_buffer)(void* ctx, const DongGpuBufferDescV2* desc);
    void            (*destroy_buffer)(void* ctx, DongGpuHandleV2 buf);

    DongGpuHandleV2 (*create_texture)(void* ctx, const DongGpuTextureDescV2* desc);
    void            (*destroy_texture)(void* ctx, DongGpuHandleV2 tex);

    DongGpuHandleV2 (*create_sampler)(void* ctx, DongGpuSamplerFilterV2 filter);
    void            (*destroy_sampler)(void* ctx, DongGpuHandleV2 sampler);

    DongGpuHandleV2 (*create_pipeline)(void* ctx, const DongGpuPipelineDescV2* desc);
    void            (*destroy_pipeline)(void* ctx, DongGpuHandleV2 pipe);

    void (*begin_copy_pass)(void* ctx);
    void (*upload_buffer_region)(void* ctx, DongGpuHandleV2 buf, size_t dst_offset,
                                 const void* data, size_t size_bytes);
    void (*upload_texture_subrect)(void* ctx, DongGpuHandleV2 tex,
                                   uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                                   const void* data, size_t row_pitch_bytes);
    /* Optional GPU-to-GPU subrect copy (used for CSS backdrop-filter subrect snapshots). */
    void (*copy_texture_subrect)(void* ctx,
                                 DongGpuHandleV2 src_tex, uint32_t src_x, uint32_t src_y,
                                 DongGpuHandleV2 dst_tex, uint32_t dst_x, uint32_t dst_y,
                                 uint32_t w, uint32_t h);
    void (*end_copy_pass)(void* ctx);

    void (*begin_render_pass)(void* ctx, DongGpuHandleV2 target_rt,
                              const float clear_color[4], DongBool clear,
                              uint32_t width, uint32_t height);
    void (*set_scissor)(void* ctx, const DongGpuScissorV2* scissor);
    void (*draw_instanced)(void* ctx, const DongGpuDrawDescV2* desc);
    void (*end_render_pass)(void* ctx);

    uint64_t (*submit_and_signal)(void* ctx);
    uint64_t (*query_completed_fence)(void* ctx);
    void     (*wait_fence)(void* ctx, uint64_t fence_value);

    /* Optional zero-copy external texture import/release & offscreen RGBA8 readback hooks. */
    DongGpuHandleV2 (*import_external_texture)(void* ctx, const DongGpuExternalTextureDescV2* desc);
    void            (*release_external_texture)(void* ctx, DongGpuHandleV2 tex);
    DongBool        (*readback_texture_rgba8)(void* ctx, DongGpuHandleV2 tex,
                                              uint8_t* out_rgba, size_t capacity_bytes,
                                              uint32_t* out_width, uint32_t* out_height);
} DongGpuOpsV2;

#if defined(UINTPTR_MAX) && UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFULL
DONG_GPU_STATIC_ASSERT(sizeof(DongGpuByteSliceV2) == 16, "DongGpuByteSliceV2 must be 16B on 64-bit");
DONG_GPU_STATIC_ASSERT(sizeof(DongGpuShaderBindingDescV2) == 32, "DongGpuShaderBindingDescV2 must be 32B on 64-bit");
DONG_GPU_STATIC_ASSERT(sizeof(DongGpuBufferDescV2) == 24, "DongGpuBufferDescV2 must be 24B on 64-bit");
DONG_GPU_STATIC_ASSERT(sizeof(DongGpuTextureDescV2) == 24, "DongGpuTextureDescV2 must be 24B on 64-bit");
DONG_GPU_STATIC_ASSERT(sizeof(DongGpuBindingV2) == 40, "DongGpuBindingV2 must be 40B on 64-bit");
DONG_GPU_STATIC_ASSERT(sizeof(DongGpuDrawDescV2) == 40, "DongGpuDrawDescV2 must be 40B on 64-bit");
DONG_GPU_STATIC_ASSERT(sizeof(DongGpuExternalTextureDescV2) == 72, "DongGpuExternalTextureDescV2 must be 72B on 64-bit");
DONG_GPU_STATIC_ASSERT(sizeof(DongGpuSurfaceDescV2) == 40, "DongGpuSurfaceDescV2 must be 40B on 64-bit");
DONG_GPU_STATIC_ASSERT(sizeof(DongGpuSurfaceOpsV2) == 56, "DongGpuSurfaceOpsV2 must be 56B on 64-bit");
DONG_GPU_STATIC_ASSERT(sizeof(DongGpuOpsV2) == 192, "DongGpuOpsV2 must be 192B on 64-bit");
#elif defined(UINTPTR_MAX) && UINTPTR_MAX == 0xFFFFFFFFUL
DONG_GPU_STATIC_ASSERT(sizeof(DongGpuByteSliceV2) == 8, "DongGpuByteSliceV2 must be 8B on 32-bit");
DONG_GPU_STATIC_ASSERT(sizeof(DongGpuShaderBindingDescV2) == 24, "DongGpuShaderBindingDescV2 must be 24B on 32-bit");
DONG_GPU_STATIC_ASSERT(sizeof(DongGpuSurfaceOpsV2) == 28, "DongGpuSurfaceOpsV2 must be 28B on 32-bit");
DONG_GPU_STATIC_ASSERT(sizeof(DongGpuOpsV2) == 96, "DongGpuOpsV2 must be 96B on 32-bit");
#endif

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* DONG_GPU_OPS_V2_H */
