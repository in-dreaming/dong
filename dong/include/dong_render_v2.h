/**
 * @file dong_render_v2.h
 * @brief Public C11/C++20 API for the shared Dong v2 GPU/Font/Text/Image render context.
 *
 * Strictly standalone: no SDL, QuickJS, Lexbor, Yoga, FreeType, or C++ stdlib deps.
 * One DongRenderContextV2 may be shared across arbitrarily many DongView instances
 * (e.g. 20+ 3D screens + HUD overlays), sharing a single Slug curve/band atlas,
 * FontResolverV2, ColorEmojiAtlasV2, ImageAtlasV2, GpuDriverV2, and GPU device.
 */

#ifndef DONG_RENDER_V2_H
#define DONG_RENDER_V2_H

#include "dong_gpu_ops_v2.h"
#include "dong_view_v2.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct DongRenderContextV2 DongRenderContextV2;

/** Opaque GPU offscreen render target handle (matches DongGpuHandleV2). */
typedef uint64_t DongRenderTargetV2;
#define DONG_INVALID_RENDER_TARGET_V2 ((DongRenderTargetV2)0u)

/** GPU backend selector for dong_render_ctx_v2_create. */
typedef uint8_t DongGpuBackendKindV2;
enum {
    DONG_GPU_BACKEND_AUTO   = 0u, /**< Native Metal on macOS/iOS, Vulkan on Windows/Linux/Android */
    DONG_GPU_BACKEND_VULKAN = 1u, /**< Vulkan 1.2+ (SPIR-V) */
    DONG_GPU_BACKEND_METAL  = 2u, /**< Apple Metal (MSL, zero MoltenVK) */
    DONG_GPU_BACKEND_WEBGPU = 3u, /**< WebGPU C11 (WGSL) */
    DONG_GPU_BACKEND_CUSTOM = 4u  /**< Caller-supplied DongGpuOpsV2 */
};

/** Platform-agnostic configuration for creating a DongRenderContextV2. */
typedef struct DongRenderCtxConfigV2 {
    DongGpuBackendKindV2 backend;                /**< 0 = DONG_GPU_BACKEND_AUTO */
    uint8_t              prefer_software_device; /**< 1 = prefer Lavapipe/CPU adapter when available */
    uint8_t              enable_surface;         /**< 1 = enable window surface + swapchain presentation */
    uint8_t              enable_validation;      /**< 1 = enable backend validation layer when available */
} DongRenderCtxConfigV2;

/** Configuration for creating a Vulkan-backed DongRenderContextV2 (preserved for compatibility). */
typedef struct DongRenderCtxVulkanConfigV2 {
    uint8_t prefer_software_device; /**< 1 = prefer llvmpipe/CPU device when available; 0 = prefer hardware GPU */
    uint8_t enable_surface;         /**< 1 = enable VK_KHR_surface + platform surface + VK_KHR_swapchain when supported */
    uint16_t reserved;              /**< Must be 0 */
} DongRenderCtxVulkanConfigV2;

/** Per-frame execution & upload telemetry returned by dong_render_ctx_v2_render_view. */
typedef struct DongRenderFrameStatsV2 {
    uint32_t render_passes;
    uint32_t uber_draws;
    uint32_t slug_draws;
    uint32_t layer_composites;
    uint64_t slug_bytes_uploaded;
    uint64_t shaping_passes;
    uint32_t emoji_draws;
    uint32_t image_draws;
} DongRenderFrameStatsV2;

DONG_STATIC_ASSERT(sizeof(DongGpuBackendKindV2) == 1,
                   "DongGpuBackendKindV2 must be 1 byte");
DONG_STATIC_ASSERT(sizeof(DongRenderCtxConfigV2) == 4,
                   "DongRenderCtxConfigV2 must be 4 bytes");
DONG_STATIC_ASSERT(sizeof(DongRenderCtxVulkanConfigV2) == 4,
                   "DongRenderCtxVulkanConfigV2 must be 4 bytes");
DONG_STATIC_ASSERT(sizeof(DongRenderFrameStatsV2) == 40,
                   "DongRenderFrameStatsV2 must be 40 bytes");

/**
 * Create a shared render context, auto-selecting Native Metal on macOS/iOS and Vulkan on
 * Windows/Linux/Android when `config == NULL` or `config->backend == DONG_GPU_BACKEND_AUTO`.
 */
DONG_API DongRenderContextV2* dong_render_ctx_v2_create(
    const DongRenderCtxConfigV2* config);

/**
 * Create a shared render context backed by caller-provided `DongGpuOpsV2` (e.g. WebGpuOpsV2,
 * Godot RenderingDevice bridge, or custom engine HAL).
 *
 * @param ops           Required non-NULL GPU operations vtable (copied by value).
 * @param shader_target Embedded Slang shader target (`DONG_SHADER_TARGET_V2_SPIRV/MSL/WGSL/DXIL`).
 * @param surface_ops   Optional window surface / swapchain vtable (may be NULL).
 * @param device_name   Optional UTF-8 device label (may be NULL).
 */
DONG_API DongRenderContextV2* dong_render_ctx_v2_create_with_ops(
    const DongGpuOpsV2* ops,
    DongShaderTargetV2 shader_target,
    const DongGpuSurfaceOpsV2* surface_ops,
    const char* device_name);

/**
 * Create a Vulkan-backed shared render context.
 * Passing NULL for `config` uses defaults (prefer_software_device=0, enable_surface=0).
 * Returns NULL if Vulkan support is disabled at compile time or initialization fails.
 */
DONG_API DongRenderContextV2* dong_render_ctx_v2_create_vulkan(
    const DongRenderCtxVulkanConfigV2* config);

/** Destroy a render context and release all owned GPU, font, and atlas resources. */
DONG_API void dong_render_ctx_v2_destroy(DongRenderContextV2* ctx);

/** Return the active backend kind (`DONG_GPU_BACKEND_*`). */
DONG_API DongGpuBackendKindV2 dong_render_ctx_v2_backend_kind(const DongRenderContextV2* ctx);

/** Return the active GPU device name (null-terminated UTF-8, or "" if unavailable). */
DONG_API const char* dong_render_ctx_v2_device_name(const DongRenderContextV2* ctx);

/** Return the active `DongGpuOpsV2` vtable pointer, or NULL if uninitialized. */
DONG_API const DongGpuOpsV2* dong_render_ctx_v2_get_gpu_ops(const DongRenderContextV2* ctx);

/** Return the active `DongGpuSurfaceOpsV2` vtable pointer, or NULL if surface presentation is unavailable. */
DONG_API const DongGpuSurfaceOpsV2* dong_render_ctx_v2_get_surface_ops(const DongRenderContextV2* ctx);

/**
 * Return the underlying backend VulkanOpsV2* pointer (cast to void* for C11 ABI cleanliness),
 * or NULL when Vulkan is not active.
 */
DONG_API void* dong_render_ctx_v2_get_vulkan_ops(DongRenderContextV2* ctx);

/**
 * Return the underlying backend MetalOpsV2* pointer (cast to void* for C11 ABI cleanliness),
 * or NULL when Native Metal is not active.
 */
DONG_API void* dong_render_ctx_v2_get_metal_ops(DongRenderContextV2* ctx);

/** Attach a DongView to this render context, installing automatic text & image measurement. */
DONG_API DongResult dong_render_ctx_v2_attach_view(DongRenderContextV2* ctx, DongView* view);

/** Detach a previously attached DongView and release its per-view render/text caches. */
DONG_API DongResult dong_render_ctx_v2_detach_view(DongRenderContextV2* ctx, DongView* view);

/** Create an RGBA8_UNORM offscreen render target owned by this context. */
DONG_API DongRenderTargetV2 dong_render_ctx_v2_create_target(DongRenderContextV2* ctx,
                                                             uint32_t width,
                                                             uint32_t height);

/** Create an RGBA8_UNORM offscreen render target with a full mipmap chain (for 3D textured screens). */
DONG_API DongRenderTargetV2 dong_render_ctx_v2_create_target_mipmapped(DongRenderContextV2* ctx,
                                                                       uint32_t width,
                                                                       uint32_t height);

/** Destroy a previously created offscreen render target. */
DONG_API void dong_render_ctx_v2_destroy_target(DongRenderContextV2* ctx,
                                                DongRenderTargetV2 target);

/**
 * Layout (if dirty), paint, batch-compile, upload dirty Slug/ImageAtlas rows, and render
 * `view` into `target` in a single command submission.
 *
 * @param clear_rgba Optional straight/premul RGBA float[4] clear color (defaults to transparent black if NULL).
 * @param clear      DONG_TRUE to clear `target` before drawing; DONG_FALSE to preserve existing contents.
 * @param out_stats  Optional frame stats output (may be NULL).
 */
DONG_API DongResult dong_render_ctx_v2_render_view(DongRenderContextV2* ctx,
                                                   DongView* view,
                                                   DongRenderTargetV2 target,
                                                   const float clear_rgba[4],
                                                   DongBool clear,
                                                   DongRenderFrameStatsV2* out_stats);

/**
 * Synchronously read back an RGBA8_UNORM render target into caller-supplied `out_rgba`.
 * Writes `out_width` and `out_height` even if `capacity_bytes` is insufficient (returning
 * DONG_RESULT_ERR_BUFFER_TOO_SMALL so the caller can query required size = w * h * 4).
 */
DONG_API DongResult dong_render_ctx_v2_readback_rgba(DongRenderContextV2* ctx,
                                                     DongRenderTargetV2 target,
                                                     uint8_t* out_rgba,
                                                     size_t capacity_bytes,
                                                     uint32_t* out_width,
                                                     uint32_t* out_height);

/** Read back `target` and save as a 32-bit uncompressed BGRA BMP file. */
DONG_API DongResult dong_render_ctx_v2_save_bmp(DongRenderContextV2* ctx,
                                                DongRenderTargetV2 target,
                                                const char* path);

/** Read back `target` and save as an RGBA8 PNG file (self-contained, zero libpng). */
DONG_API DongResult dong_render_ctx_v2_save_png(DongRenderContextV2* ctx,
                                                DongRenderTargetV2 target,
                                                const char* path);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* DONG_RENDER_V2_H */
