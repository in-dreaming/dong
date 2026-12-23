/**
 * @file dong_gpu_wgpu_ops_v2.hpp
 * @brief C++20 RAII wrapper around the public C11 WebGPU adapter (dong_gpu_wgpu_ops_v2.h).
 */

#ifndef DONG_GPU_WGPU_OPS_V2_HPP
#define DONG_GPU_WGPU_OPS_V2_HPP

#include "../../include/dong_gpu_wgpu_ops_v2.h"

#ifdef __cplusplus
namespace dong::gpu_backend::v2 {

struct WebGpuOpsV2LiveCounts {
    size_t buffers = 0;
    size_t textures = 0;
    size_t samplers = 0;
    size_t pipelines = 0;
    size_t deferred_buffers = 0;
    size_t deferred_textures = 0;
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
