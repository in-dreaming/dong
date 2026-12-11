#pragma once

#include <cstddef>
#include <cstdint>

#ifdef DONG_HAS_IN_DREAMING_GPU
#include "gpu/gpu.h"
#endif

namespace dong::gpu_backend {

enum class GpuPipelineKind {
    Rect,
    Image,
    LayerComposite,
    Text,
    Msdf,
    Slug,
    RoundRect,
    Shadow,
    Gradient,
    ConicGradient,
    MaskApplyConic,
    NineSlice,
    UberQuadInstanced,
    VideoYuv,
};

#ifdef DONG_HAS_IN_DREAMING_GPU
struct PrecompiledShaderEntry {
    const char* name = nullptr;          // e.g. "rect", "image", "uber_quad_instanced", "video_yuv"
    GpuShaderTarget target = GPU_SHADER_TARGET_SPIRV;
    const uint8_t* module_ir = nullptr;  // serialized Slang module IR (.slang-module)
    size_t module_ir_size = 0;
    const uint8_t* vs_code = nullptr;    // backend VS bytecode (SPIR-V / DXIL / MSL / WGSL)
    size_t vs_size = 0;
    const uint8_t* fs_code = nullptr;    // backend FS bytecode
    size_t fs_size = 0;
};
#endif

class PipelineRegistry {
public:
#ifdef DONG_HAS_IN_DREAMING_GPU
    static void registerPrecompiledShaders(const PrecompiledShaderEntry* entries, size_t count);
    static GpuShaderTarget selectNativeShaderTarget(GpuDevice device);
    static GpuShaderProgram loadShaderProgram(GpuDevice device, const char* shader_name,
                                              const char* vs_entry, const char* fs_entry,
                                              const char* fallback_slang_path);

    bool initialize(GpuDevice device, GpuFormat color_format, const char* shader_dir,
                    GpuFormat present_color_format = GPU_FORMAT_UNDEFINED);
#endif
    void shutdown();
    bool isReady() const { return ready_; }

#ifdef DONG_HAS_IN_DREAMING_GPU
    GpuRenderPipeline pipeline(GpuPipelineKind kind) const;
    GpuRenderPipeline presentImagePipeline() const { return present_image_pipeline_; }
    GpuSamplerHandle linearSampler() const { return linear_sampler_; }
    GpuSamplerHandle nearestSampler() const { return nearest_sampler_; }
    GpuShaderTarget shaderTarget() const { return shader_target_; }
#endif

private:
#ifdef DONG_HAS_IN_DREAMING_GPU
    bool compilePipeline(GpuPipelineKind kind, const char* shader_name, const char* slang_file,
                         const char* vs_entry, const char* fs_entry, GpuFormat color_format);

    GpuDevice device_ = nullptr;
    GpuShaderCompiler compiler_ = nullptr;
    GpuShaderTarget shader_target_ = GPU_SHADER_TARGET_SPIRV;
    const char* shader_dir_ = nullptr;

    GpuShaderProgram rect_program_ = nullptr;
    GpuShaderProgram image_program_ = nullptr;
    GpuShaderProgram text_program_ = nullptr;
    GpuShaderProgram slug_program_ = nullptr;
    GpuShaderProgram round_rect_program_ = nullptr;
    GpuShaderProgram shadow_program_ = nullptr;
    GpuShaderProgram gradient_program_ = nullptr;
    GpuShaderProgram conic_program_ = nullptr;
    GpuShaderProgram nineslice_program_ = nullptr;
    GpuShaderProgram uber_quad_program_ = nullptr;
    GpuShaderProgram video_yuv_program_ = nullptr;

    GpuRenderPipeline rect_pipeline_ = nullptr;
    GpuRenderPipeline image_pipeline_ = nullptr;
    GpuRenderPipeline layer_composite_pipeline_ = nullptr;
    GpuRenderPipeline present_image_pipeline_ = nullptr;
    GpuRenderPipeline text_pipeline_ = nullptr;
    GpuRenderPipeline slug_pipeline_ = nullptr;
    GpuRenderPipeline round_rect_pipeline_ = nullptr;
    GpuRenderPipeline shadow_pipeline_ = nullptr;
    GpuRenderPipeline gradient_pipeline_ = nullptr;
    GpuRenderPipeline conic_pipeline_ = nullptr;
    GpuRenderPipeline mask_apply_conic_pipeline_ = nullptr;
    GpuRenderPipeline nineslice_pipeline_ = nullptr;
    GpuRenderPipeline uber_quad_pipeline_ = nullptr;
    GpuRenderPipeline video_yuv_pipeline_ = nullptr;

    GpuSamplerHandle linear_sampler_{};
    GpuSamplerHandle nearest_sampler_{};
#endif
    bool ready_ = false;
};

} // namespace dong::gpu_backend
