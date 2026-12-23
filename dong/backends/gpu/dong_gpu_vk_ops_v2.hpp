#pragma once

#include "gpu_driver_v2.hpp"

#include <cstdint>
#include <vector>

struct VkInstance_T;
struct VkPhysicalDevice_T;
struct VkDevice_T;
struct VkQueue_T;
struct VkCommandPool_T;
struct VkCommandBuffer_T;
struct VkRenderPass_T;
struct VkFence_T;
struct VkDescriptorPool_T;
struct VkBuffer_T;
struct VkDeviceMemory_T;
struct VkImage_T;
struct VkImageView_T;
struct VkFramebuffer_T;
struct VkSampler_T;
struct VkShaderModule_T;
struct VkDescriptorSetLayout_T;
struct VkPipelineLayout_T;
struct VkPipeline_T;
struct VkPipelineCache_T;

namespace dong::gpu_backend::v2 {

inline constexpr uint32_t kVulkanFramesInFlightV2 = 2u;

struct VulkanOpsV2Config {
    bool prefer_software_device = true; // prefer llvmpipe/CPU when available for deterministic CI
    uint32_t max_descriptor_sets_per_pool = 256u;
    bool enable_surface_extensions = false; // enable VK_KHR_surface + platform surface + VK_KHR_swapchain when supported
    bool force_staged_device_local_buffers = false; // force copy-pass staging into pure DEVICE_LOCAL SSBO/UBOs
    size_t buffer_slab_block_bytes = 16u * 1024u * 1024u; // 16 MiB linear buffer memory slab
    size_t image_slab_block_bytes = 32u * 1024u * 1024u;  // 32 MiB optimal image memory slab
};

struct VulkanOpsV2LiveCounts {
    size_t buffers = 0;
    size_t textures = 0;
    size_t samplers = 0;
    size_t pipelines = 0;
    size_t framebuffers = 0;
    size_t staging_buffers = 0;
    size_t memory_blocks = 0;
    size_t sub_allocations = 0;
    size_t dedicated_allocations = 0;
    uint64_t queue_submits = 0;
    uint32_t frames_in_flight_limit = kVulkanFramesInFlightV2;
};

struct Scene3DQuadDrawV2 {
    DongGpuHandleV2 texture = kInvalidGpuHandleV2; // invalid when is_floor_grid=true
    float mvp[16]{};   // OpenGL-convention column-major MVP from dong_math.h (VulkanOpsV2 applies Vulkan Y-flip & Z [0,1] fixup!)
    float model[16]{};
    float color[4]{1.0f, 1.0f, 1.0f, 1.0f};
    bool highlighted = false;
    bool is_floor_grid = false;
    bool translucent = false;
    bool mipmaps_dirty = true;
};

struct Scene3DOverlayDrawV2 {
    DongGpuHandleV2 texture = kInvalidGpuHandleV2;
    float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f; // viewport pixels (0,0 top-left)
    float opacity = 1.0f;
};

struct Scene3DPassDescV2 {
    uint32_t width = 0, height = 0;
    float bg_color[4]{0.08f, 0.09f, 0.14f, 1.0f};
    bool depth_test = true;
    const Scene3DQuadDrawV2* quads = nullptr;
    size_t quad_count = 0;
    const Scene3DOverlayDrawV2* overlays = nullptr;
    size_t overlay_count = 0;
};

// Real Vulkan 1.2+ implementation of DongGpuOpsV2 + DongGpuSurfaceOpsV2.
// Features:
//  - 2-frames-in-flight command/descriptor-pool/semaphore/fence ring (zero post-present CPU stall)
//  - Slab/block VkDeviceMemory sub-allocator (16-32 MiB blocks with free-range coalescing)
//  - DEVICE_LOCAL SSBO/UBO buffers (ReBAR direct write when available, staged vkCmdCopyBuffer fallback)
//  - VkPipelineCache, pipeline bind deduplication, O(dirty) texture barrier list, stack descriptor arrays
class VulkanOpsV2 {
public:
    VulkanOpsV2() = default;
    ~VulkanOpsV2();

    VulkanOpsV2(const VulkanOpsV2&) = delete;
    VulkanOpsV2& operator=(const VulkanOpsV2&) = delete;

    bool init(const VulkanOpsV2Config& config = {});
    void shutdown();

    bool isInitialized() const noexcept { return initialized_; }
    const char* deviceName() const noexcept { return device_name_; }
    uint32_t apiVersion() const noexcept { return api_version_; }

    DongGpuOpsV2 ops() noexcept;
    DongGpuSurfaceOpsV2 surfaceOps() noexcept;

    DongGpuHandleV2 createOffscreenTarget(uint32_t width, uint32_t height,
                                          DongGpuTextureFormatV2 format = DongGpuTextureFormatV2::RGBA8_UNORM,
                                          bool enable_mipmaps = false);
    void destroyOffscreenTarget(DongGpuHandleV2 handle);

    // Synchronous readback of an RGBA8_UNORM/BGRA8_UNORM texture into out_rgba (row-major RGBA8, w*h*4 bytes).
    bool readbackTextureRGBA8(DongGpuHandleV2 tex,
                              std::vector<uint8_t>& out_rgba,
                              uint32_t& out_w,
                              uint32_t& out_h);

    // Optional native surface & swapchain presentation (zero libX11/Win32 linkage in libdong).
    void setVsync(bool enabled) noexcept;
    bool attachXlibWindow(void* display, unsigned long window, uint32_t width, uint32_t height);
    bool attachWin32Window(void* hinstance, void* hwnd, uint32_t width, uint32_t height);
    bool attachWaylandWindow(void* wl_display, void* wl_surface, uint32_t width, uint32_t height);
    bool attachAndroidWindow(void* native_window, uint32_t width, uint32_t height);
    bool resizeSwapchain(uint32_t width, uint32_t height);
    bool presentTexture(DongGpuHandleV2 src_rgba_tex);
    void detachSwapchain();
    bool hasSwapchain() const noexcept;

    // 3D World + HUD Overlay Pass rendered into an RGBA8_UNORM offscreen target.
    bool renderScene3DFrame(DongGpuHandleV2 target_rt, const Scene3DPassDescV2& desc);

    VulkanOpsV2LiveCounts liveCounts() const noexcept;
    uint64_t queueSubmitCount() const noexcept;

private:
    struct Impl;

    Impl* impl_ = nullptr;
    bool initialized_ = false;
    char device_name_[256] = {};
    uint32_t api_version_ = 0;

    // Static DongGpuOpsV2 vtable trampolines
    static DongGpuHandleV2 sCreateBuffer(void* ctx, const DongGpuBufferDescV2* desc);
    static void sDestroyBuffer(void* ctx, DongGpuHandleV2 buf);
    static DongGpuHandleV2 sCreateTexture(void* ctx, const DongGpuTextureDescV2* desc);
    static void sDestroyTexture(void* ctx, DongGpuHandleV2 tex);
    static DongGpuHandleV2 sCreateSampler(void* ctx, DongGpuSamplerFilterV2 filter);
    static void sDestroySampler(void* ctx, DongGpuHandleV2 sampler);
    static DongGpuHandleV2 sCreatePipeline(void* ctx, const DongGpuPipelineDescV2* desc);
    static void sDestroyPipeline(void* ctx, DongGpuHandleV2 pipe);
    static void sBeginCopyPass(void* ctx);
    static void sUploadBufferRegion(void* ctx, DongGpuHandleV2 buf, size_t dst_offset,
                                    const void* data, size_t size_bytes);
    static void sUploadTextureSubrect(void* ctx, DongGpuHandleV2 tex,
                                      uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                                      const void* data, size_t row_pitch_bytes);
    static void sCopyTextureSubrect(void* ctx,
                                    DongGpuHandleV2 src_tex, uint32_t src_x, uint32_t src_y,
                                    DongGpuHandleV2 dst_tex, uint32_t dst_x, uint32_t dst_y,
                                    uint32_t w, uint32_t h);
    static void sEndCopyPass(void* ctx);
    static void sBeginRenderPass(void* ctx, DongGpuHandleV2 target_rt,
                                 const float clear_color[4], DongBool clear,
                                 uint32_t width, uint32_t height);
    static void sSetScissor(void* ctx, const DongGpuScissorV2* scissor);
    static void sDrawInstanced(void* ctx, const DongGpuDrawDescV2* desc);
    static void sEndRenderPass(void* ctx);
    static uint64_t sSubmitAndSignal(void* ctx);
    static uint64_t sQueryCompletedFence(void* ctx);
    static void sWaitFence(void* ctx, uint64_t fence_value);
    static DongGpuHandleV2 sImportExternalTexture(void* ctx, const DongGpuExternalTextureDescV2* desc);
    static void sReleaseExternalTexture(void* ctx, DongGpuHandleV2 tex);
    static DongBool sReadbackTextureRGBA8(void* ctx, DongGpuHandleV2 tex,
                                          uint8_t* out_rgba, size_t capacity_bytes,
                                          uint32_t* out_width, uint32_t* out_height);

    // Static DongGpuSurfaceOpsV2 vtable trampolines
    static DongBool sAttachSurface(void* ctx, const DongGpuSurfaceDescV2* desc);
    static DongBool sResizeSurface(void* ctx, uint32_t width, uint32_t height, float dpi_scale);
    static void sSetSurfaceVsync(void* ctx, DongBool enabled);
    static DongBool sPresentSurfaceTexture(void* ctx, DongGpuHandleV2 src_rgba_tex);
    static void sDetachSurface(void* ctx);
    static DongBool sHasSurface(const void* ctx);
};

} // namespace dong::gpu_backend::v2
