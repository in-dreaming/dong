#pragma once

#include "gpu_driver_v2.hpp"

#include <cstdint>
#include <vector>

// Forward-declare opaque Vulkan handles only when vulkan.h is not already included,
// keeping callers that only pass DongGpuOpsV2 free of Vulkan headers if desired.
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

namespace dong::gpu_backend::v2 {

struct VulkanOpsV2Config {
    bool prefer_software_device = true; // prefer llvmpipe/CPU when available for deterministic CI
    uint32_t max_descriptor_sets_per_pool = 256u;
    bool enable_surface_extensions = false; // enable VK_KHR_surface + platform surface + VK_KHR_swapchain when supported
};

struct VulkanOpsV2LiveCounts {
    size_t buffers = 0;
    size_t textures = 0;
    size_t samplers = 0;
    size_t pipelines = 0;
    size_t framebuffers = 0;
    size_t staging_buffers = 0;
};

struct Scene3DQuadDrawV2 {
    DongGpuHandleV2 texture = kInvalidGpuHandleV2; // invalid when is_floor_grid=true
    float mvp[16]{};   // OpenGL-convention column-major MVP from dong_math.h (VulkanOpsV2 applies Vulkan Y-flip & Z [0,1] fixup!)
    float model[16]{};
    float color[4]{1.0f, 1.0f, 1.0f, 1.0f};
    bool highlighted = false;
    bool is_floor_grid = false;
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

// Real Vulkan 1.1+ implementation of DongGpuOpsV2 (headless offscreen + optional swapchain + Scene3D).
// Zero SDL3, zero slang-compiler, zero dxcompiler, zero FreeType, zero msdfgen, zero libX11 link.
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

    DongGpuHandleV2 createOffscreenTarget(uint32_t width, uint32_t height,
                                          DongGpuTextureFormatV2 format = DongGpuTextureFormatV2::RGBA8_UNORM,
                                          bool enable_mipmaps = false);
    void destroyOffscreenTarget(DongGpuHandleV2 handle);

    // Synchronous readback of an RGBA8_UNORM texture into out_rgba (row-major, w*h*4 bytes).
    bool readbackTextureRGBA8(DongGpuHandleV2 tex,
                              std::vector<uint8_t>& out_rgba,
                              uint32_t& out_w,
                              uint32_t& out_h);

    // Optional native surface & swapchain presentation (zero libX11 linkage in libdong).
    void setVsync(bool enabled) noexcept;
    bool attachXlibWindow(void* display, unsigned long window, uint32_t width, uint32_t height);
    bool attachWin32Window(void* hinstance, void* hwnd, uint32_t width, uint32_t height);
    bool resizeSwapchain(uint32_t width, uint32_t height);
    bool presentTexture(DongGpuHandleV2 src_rgba_tex);
    void detachSwapchain();
    bool hasSwapchain() const noexcept;

    // 3D World + HUD Overlay Pass rendered into an RGBA8_UNORM offscreen target.
    bool renderScene3DFrame(DongGpuHandleV2 target_rt, const Scene3DPassDescV2& desc);

    VulkanOpsV2LiveCounts liveCounts() const noexcept;

private:
    struct BufferEntry;
    struct TextureEntry;
    struct SamplerEntry;
    struct PipelineEntry;
    struct SubmissionSlot;
    struct Impl;

    Impl* impl_ = nullptr;
    bool initialized_ = false;
    char device_name_[256] = {};
    uint32_t api_version_ = 0;

    // Static vtable trampolines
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
                                 const float clear_color[4], bool clear,
                                 uint32_t width, uint32_t height);
    static void sSetScissor(void* ctx, const DongGpuScissorV2* scissor);
    static void sDrawInstanced(void* ctx, const DongGpuDrawDescV2* desc);
    static void sEndRenderPass(void* ctx);
    static uint64_t sSubmitAndSignal(void* ctx);
    static uint64_t sQueryCompletedFence(void* ctx);
    static void sWaitFence(void* ctx, uint64_t fence_value);
};

} // namespace dong::gpu_backend::v2
