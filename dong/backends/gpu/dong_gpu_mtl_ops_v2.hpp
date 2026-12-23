#pragma once

#include "dong_gpu_vk_ops_v2.hpp"

#include <cstdint>
#include <vector>

namespace dong::gpu_backend::v2 {

inline constexpr uint32_t kMetalFramesInFlightV2 = 2u;

struct MetalOpsV2Config {
    bool prefer_low_power_device = false;
    bool vsync = true;
};

struct MetalOpsV2LiveCounts {
    size_t buffers = 0;
    size_t textures = 0;
    size_t samplers = 0;
    size_t pipelines = 0;
    uint64_t command_submits = 0;
    uint32_t frames_in_flight_limit = kMetalFramesInFlightV2;
};

// Native Apple Metal implementation of DongGpuOpsV2 + DongGpuSurfaceOpsV2 (zero MoltenVK!).
// Consumes embedded Slang ShaderTarget::Msl directly via Metal.framework + CAMetalLayer + IOSurface.
// On non-Apple hosts, compiles cleanly as an inert stub returning false from init().
class MetalOpsV2 {
public:
    MetalOpsV2() = default;
    ~MetalOpsV2();

    MetalOpsV2(const MetalOpsV2&) = delete;
    MetalOpsV2& operator=(const MetalOpsV2&) = delete;

    bool init(const MetalOpsV2Config& config = {});
    void shutdown();

    bool isInitialized() const noexcept { return initialized_; }
    const char* deviceName() const noexcept { return device_name_; }

    DongGpuOpsV2 ops() noexcept;
    DongGpuSurfaceOpsV2 surfaceOps() noexcept;

    // Returns (__bridge void*)id<MTLDevice> when initialized on Apple platforms, nullptr otherwise.
    void* nativeDevice() const noexcept;
    // Returns (__bridge void*)id<MTLCommandQueue> when initialized on Apple platforms, nullptr otherwise.
    void* nativeCommandQueue() const noexcept;
    // Returns (__bridge void*)id<MTLTexture> for a valid DongGpuHandleV2, nullptr otherwise.
    void* nativeTexture(DongGpuHandleV2 tex) const noexcept;

    DongGpuHandleV2 createOffscreenTarget(uint32_t width, uint32_t height,
                                          DongGpuTextureFormatV2 format = DongGpuTextureFormatV2::RGBA8_UNORM,
                                          bool enable_mipmaps = false);
    void destroyOffscreenTarget(DongGpuHandleV2 handle);

    bool readbackTextureRGBA8(DongGpuHandleV2 tex,
                              std::vector<uint8_t>& out_rgba,
                              uint32_t& out_w,
                              uint32_t& out_h);

    void setVsync(bool enabled) noexcept;
    bool attachMetalLayer(void* ca_metal_layer, uint32_t width, uint32_t height, float dpi_scale = 1.0f);
    bool resizeSurface(uint32_t width, uint32_t height, float dpi_scale = 1.0f);
    bool presentTexture(DongGpuHandleV2 src_rgba_tex);
    void detachSurface();
    bool hasSurface() const noexcept;

    bool renderScene3DFrame(DongGpuHandleV2 target_rt, const Scene3DPassDescV2& desc);

    MetalOpsV2LiveCounts liveCounts() const noexcept;
    uint64_t commandSubmitCount() const noexcept;

private:
    struct Impl;

    Impl* impl_ = nullptr;
    bool initialized_ = false;
    char device_name_[256] = {};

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

    static DongBool sAttachSurface(void* ctx, const DongGpuSurfaceDescV2* desc);
    static DongBool sResizeSurface(void* ctx, uint32_t width, uint32_t height, float dpi_scale);
    static void sSetSurfaceVsync(void* ctx, DongBool enabled);
    static DongBool sPresentSurfaceTexture(void* ctx, DongGpuHandleV2 src_rgba_tex);
    static void sDetachSurface(void* ctx);
    static DongBool sHasSurface(const void* ctx);
};

} // namespace dong::gpu_backend::v2
