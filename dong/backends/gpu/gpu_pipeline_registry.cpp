#include "gpu_pipeline_registry.hpp"
#include "dong_gpu_backend_driver.h"

#ifdef DONG_HAS_IN_DREAMING_GPU
#include "gpu/core/gpu_internal.h"
#include "gpu/core/gpu_backend.h"
#include <slang.h>
#endif

#include "../../src/core/log.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

#ifdef DONG_GPU_PRECOMPILED_HEADER
#include DONG_GPU_PRECOMPILED_HEADER
#endif

#ifndef DONG_GPU_SHADER_DIR
#define DONG_GPU_SHADER_DIR "shaders"
#endif

namespace dong::gpu_backend {

#ifdef DONG_HAS_IN_DREAMING_GPU

namespace {

enum class BlendPreset { None, Alpha, PremultipliedAlpha, MaskMultiply };

std::mutex g_precompiled_mutex;
std::vector<PrecompiledShaderEntry> g_precompiled_entries;

const char* targetSubdir(GpuShaderTarget target) {
    switch (target) {
    case GPU_SHADER_TARGET_SPIRV: return "spirv";
    case GPU_SHADER_TARGET_DXIL:  return "dxil";
    case GPU_SHADER_TARGET_MSL:   return "msl";
    case GPU_SHADER_TARGET_WGSL:  return "wgsl";
    case GPU_SHADER_TARGET_CUDA:  return "cuda";
    default:                      return "spirv";
    }
}

const char* targetExtension(GpuShaderTarget target) {
    switch (target) {
    case GPU_SHADER_TARGET_SPIRV: return "spv";
    case GPU_SHADER_TARGET_DXIL:  return "dxil";
    case GPU_SHADER_TARGET_MSL:   return "metal";
    case GPU_SHADER_TARGET_WGSL:  return "wgsl";
    case GPU_SHADER_TARGET_CUDA:  return "ptx";
    default:                      return "spv";
    }
}

void ensureEmbeddedPrecompiledShadersRegistered() {
#ifdef DONG_GPU_PRECOMPILED_HEADER
    static std::once_flag s_embedded_once;
    std::call_once(s_embedded_once, []() { registerEmbeddedPrecompiledShaders(); });
#endif
}

std::string resolveRuntimeShaderPath(const char* shader_name, const char* explicit_path, const char* shader_dir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (explicit_path && explicit_path[0] && fs::is_regular_file(explicit_path, ec)) {
        return explicit_path;
    }
    if (!shader_name || !shader_name[0]) {
        return explicit_path ? explicit_path : "";
    }
    const std::string filename = std::string(shader_name) + ".slang";
    std::vector<std::string> candidates;
    if (shader_dir && shader_dir[0]) {
        candidates.push_back(std::string(shader_dir) + "/" + filename);
    }
    if (DONG_GPU_SHADER_DIR[0] != '\0') {
        candidates.push_back(std::string(DONG_GPU_SHADER_DIR) + "/" + filename);
    }
    candidates.push_back("share/dong/shaders/" + filename);
    candidates.push_back("../share/dong/shaders/" + filename);
    candidates.push_back("shaders/" + filename);
    for (const auto& cand : candidates) {
        if (fs::is_regular_file(cand, ec)) {
            return cand;
        }
    }
    return explicit_path ? explicit_path : (std::string(DONG_GPU_SHADER_DIR) + "/" + filename);
}

bool readFileBytes(const std::string& path, std::vector<uint8_t>& out) {
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs.is_open()) {
        return false;
    }
    const std::streamsize sz = ifs.tellg();
    if (sz <= 0) {
        return false;
    }
    ifs.seekg(0, std::ios::beg);
    out.resize(static_cast<size_t>(sz));
    return static_cast<bool>(ifs.read(reinterpret_cast<char*>(out.data()), sz));
}

bool buildPrecompiledProgram(GpuDevice device, const char* module_name,
                             const char* vs_entry, const char* fs_entry,
                             const uint8_t* ir_data, size_t ir_size,
                             const uint8_t* vs_data, size_t vs_size,
                             const uint8_t* fs_data, size_t fs_size,
                             GpuShaderProgram* out_program) {
    if (!device || !device->rhiDevice || !out_program ||
        !ir_data || ir_size == 0 || !vs_data || vs_size == 0 || !fs_data || fs_size == 0) {
        return false;
    }

    rhi::ComPtr<slang::ISession> slang_session;
    if (SLANG_FAILED(device->rhiDevice->getSlangSession(slang_session.writeRef())) || !slang_session) {
        return false;
    }

    rhi::ComPtr<ISlangBlob> module_blob(slang_createBlob(ir_data, ir_size));
    if (!module_blob) {
        return false;
    }

    rhi::ComPtr<ISlangBlob> diagnostics;
    rhi::ComPtr<slang::IModule> module(
        slang_session->loadModuleFromIRBlob(module_name, module_name, module_blob, diagnostics.writeRef()));
    if (!module) {
        return false;
    }

    rhi::ComPtr<slang::IEntryPoint> vs_ep;
    rhi::ComPtr<slang::IEntryPoint> fs_ep;
    if (SLANG_FAILED(module->findEntryPointByName(vs_entry, vs_ep.writeRef())) ||
        SLANG_FAILED(module->findEntryPointByName(fs_entry, fs_ep.writeRef()))) {
        return false;
    }

    slang::IComponentType* module_components[] = {module.get()};
    rhi::ComPtr<slang::IComponentType> global_scope;
    rhi::ComPtr<ISlangBlob> link_diag;
    if (SLANG_FAILED(slang_session->createCompositeComponentType(
            module_components, 1, global_scope.writeRef(), link_diag.writeRef())) ||
        !global_scope) {
        return false;
    }

    slang::IComponentType* entry_points[2] = {vs_ep.get(), fs_ep.get()};
    rhi::ShaderEntryPointCode precompiled_code[2] = {
        {vs_data, vs_size},
        {fs_data, fs_size},
    };

    rhi::ShaderProgramDesc program_desc{};
    program_desc.slangGlobalScope = global_scope.get();
    program_desc.slangEntryPoints = entry_points;
    program_desc.slangEntryPointCount = 2;
    program_desc.precompiledEntryPointCode = precompiled_code;
    program_desc.precompiledEntryPointCodeCount = 2;

    rhi::ComPtr<rhi::IShaderProgram> rhi_program;
    rhi::ComPtr<ISlangBlob> prog_diag;
    if (SLANG_FAILED(device->rhiDevice->createShaderProgram(
            program_desc, rhi_program.writeRef(), prog_diag.writeRef())) ||
        !rhi_program) {
        return false;
    }

    auto* program = new GpuShaderProgram_t();
    program->rhiProgram = rhi_program;
    program->linkedProgram = global_scope;
    *out_program = program;
    return true;
}

bool tryLoadPrecompiledShader(GpuDevice device, const char* shader_name,
                              const char* vs_entry, const char* fs_entry,
                              GpuShaderTarget target, const char* shader_dir,
                              GpuShaderProgram* out_program) {
    if (!shader_name || !out_program) {
        return false;
    }

    static const bool kDisablePrecompiled = []() {
        const char* v = std::getenv("DONG_GPU_DISABLE_PRECOMPILED_SHADERS");
        return v && v[0] == '1';
    }();
    if (kDisablePrecompiled) {
        return false;
    }

    // 1. Check embedded / caller-registered precompiled binaries first.
    {
        std::lock_guard<std::mutex> lock(g_precompiled_mutex);
        for (const auto& entry : g_precompiled_entries) {
            if (entry.name && entry.target == target && std::strcmp(entry.name, shader_name) == 0) {
                if (buildPrecompiledProgram(device, shader_name, vs_entry, fs_entry,
                                            entry.module_ir, entry.module_ir_size,
                                            entry.vs_code, entry.vs_size,
                                            entry.fs_code, entry.fs_size, out_program)) {
                    DONG_LOG_INFO("PipelineRegistry: loaded embedded precompiled shader '%s' (%s)",
                                  shader_name, targetSubdir(target));
                    return true;
                }
            }
        }
    }

    // 2. Check on-disk precompiled cache directories in priority order:
    //    (a) $DONG_GPU_SHADER_CACHE_DIR
    //    (b) DONG_GPU_PRECOMPILED_DIR (build-time offline output dir)
    //    (c) <shader_dir>/precompiled
    std::vector<std::string> candidate_dirs;
    if (const char* cache_env = std::getenv("DONG_GPU_SHADER_CACHE_DIR"); cache_env && cache_env[0]) {
        candidate_dirs.emplace_back(cache_env);
    }
#ifdef DONG_GPU_PRECOMPILED_DIR
    if (DONG_GPU_PRECOMPILED_DIR[0] != '\0') {
        candidate_dirs.emplace_back(DONG_GPU_PRECOMPILED_DIR);
    }
#endif
    if (shader_dir && shader_dir[0]) {
        candidate_dirs.push_back(std::string(shader_dir) + "/precompiled");
    }

    const std::string ext = targetExtension(target);
    for (const auto& base_dir : candidate_dirs) {
        const std::string target_dir = base_dir + "/" + targetSubdir(target);
        const std::string ir_path = target_dir + "/" + shader_name + ".slang-module";
        const std::string vs_path = target_dir + "/" + shader_name + ".vs." + ext;
        const std::string fs_path = target_dir + "/" + shader_name + ".fs." + ext;

        std::vector<uint8_t> ir_bytes, vs_bytes, fs_bytes;
        if (readFileBytes(ir_path, ir_bytes) &&
            readFileBytes(vs_path, vs_bytes) &&
            readFileBytes(fs_path, fs_bytes)) {
            if (buildPrecompiledProgram(device, shader_name, vs_entry, fs_entry,
                                        ir_bytes.data(), ir_bytes.size(),
                                        vs_bytes.data(), vs_bytes.size(),
                                        fs_bytes.data(), fs_bytes.size(), out_program)) {
                DONG_LOG_INFO("PipelineRegistry: loaded precompiled shader '%s' from %s",
                              shader_name, target_dir.c_str());
                return true;
            }
            DONG_LOG_WARN("PipelineRegistry: precompiled shader '%s' failed to load; falling back to Slang compile",
                          shader_name);
        }
    }

    return false;
}

rhi::ColorTargetDesc makeTarget(GpuFormat format, BlendPreset preset) {
    rhi::ColorTargetDesc target{};
    target.format = gpuFormatToRhi(format);
    if (preset == BlendPreset::Alpha) {
        target.enableBlend = true;
        target.color.srcFactor = rhi::BlendFactor::SrcAlpha;
        target.color.dstFactor = rhi::BlendFactor::InvSrcAlpha;
        target.color.op = rhi::BlendOp::Add;
        target.alpha.srcFactor = rhi::BlendFactor::One;
        target.alpha.dstFactor = rhi::BlendFactor::InvSrcAlpha;
        target.alpha.op = rhi::BlendOp::Add;
    } else if (preset == BlendPreset::PremultipliedAlpha) {
        target.enableBlend = true;
        target.color.srcFactor = rhi::BlendFactor::One;
        target.color.dstFactor = rhi::BlendFactor::InvSrcAlpha;
        target.color.op = rhi::BlendOp::Add;
        target.alpha.srcFactor = rhi::BlendFactor::One;
        target.alpha.dstFactor = rhi::BlendFactor::InvSrcAlpha;
        target.alpha.op = rhi::BlendOp::Add;
    } else if (preset == BlendPreset::MaskMultiply) {
        target.enableBlend = true;
        target.color.srcFactor = rhi::BlendFactor::Zero;
        target.color.dstFactor = rhi::BlendFactor::SrcAlpha;
        target.color.op = rhi::BlendOp::Add;
        target.alpha.srcFactor = rhi::BlendFactor::Zero;
        target.alpha.dstFactor = rhi::BlendFactor::SrcAlpha;
        target.alpha.op = rhi::BlendOp::Add;
    }
    return target;
}

GpuRenderPipeline createRhiPipeline(GpuDevice device, GpuShaderProgram program, GpuFormat color_format,
                                    BlendPreset blend, const char* label,
                                    rhi::PrimitiveTopology topology = rhi::PrimitiveTopology::TriangleStrip,
                                    rhi::IInputLayout* input_layout = nullptr) {
    if (!device || !program || !program->rhiProgram) {
        return nullptr;
    }
    rhi::ColorTargetDesc target = makeTarget(color_format, blend);
    rhi::RenderPipelineDesc desc{};
    desc.program = program->rhiProgram;
    desc.primitiveTopology = topology;
    desc.inputLayout = input_layout;
    desc.targets = &target;
    desc.targetCount = 1;
    desc.label = label;
    desc.rasterizer.cullMode = rhi::CullMode::None;

    rhi::ComPtr<rhi::IRenderPipeline> rhi_pipeline;
    if (SLANG_FAILED(device->rhiDevice->createRenderPipeline(desc, rhi_pipeline.writeRef()))) {
        return nullptr;
    }
    auto* pipeline = new GpuRenderPipeline_t();
    pipeline->rhiPipeline = rhi_pipeline;
    return pipeline;
}

rhi::ComPtr<rhi::IInputLayout> createSlugInputLayout(GpuDevice device) {
    if (!device || !device->rhiDevice) {
        return nullptr;
    }
    rhi::InputElementDesc elements[5]{};
    for (int i = 0; i < 5; ++i) {
        elements[i].semanticName = "TEXCOORD";
        elements[i].semanticIndex = static_cast<uint32_t>(i);
        elements[i].format = rhi::Format::RGBA32Float;
        elements[i].offset = static_cast<uint32_t>(i * 16);
        elements[i].bufferSlotIndex = 0;
    }
    rhi::ComPtr<rhi::IInputLayout> layout;
    if (SLANG_FAILED(device->rhiDevice->createInputLayout(80, elements, 5, layout.writeRef()))) {
        return nullptr;
    }
    return layout;
}

rhi::ComPtr<rhi::IInputLayout> createUberQuadInputLayout(GpuDevice device) {
    if (!device || !device->rhiDevice) {
        return nullptr;
    }
    rhi::InputElementDesc elements[3]{};
    for (int i = 0; i < 3; ++i) {
        elements[i].semanticName = "TEXCOORD";
        elements[i].semanticIndex = static_cast<uint32_t>(i);
        elements[i].format = rhi::Format::RGBA32Float;
        elements[i].offset = static_cast<uint32_t>(i * 16);
        elements[i].bufferSlotIndex = 0;
    }
    rhi::VertexStreamDesc stream{};
    stream.stride = 48; // sizeof(dong::render::UberQuadInstance)
    stream.slotClass = rhi::InputSlotClass::PerInstance;
    stream.instanceDataStepRate = 1;

    rhi::InputLayoutDesc layout_desc{};
    layout_desc.inputElements = elements;
    layout_desc.inputElementCount = 3;
    layout_desc.vertexStreams = &stream;
    layout_desc.vertexStreamCount = 1;

    rhi::ComPtr<rhi::IInputLayout> layout;
    if (SLANG_FAILED(device->rhiDevice->createInputLayout(layout_desc, layout.writeRef()))) {
        return nullptr;
    }
    return layout;
}

GpuRenderPipeline createSlugRhiPipeline(GpuDevice device, GpuShaderProgram program, GpuFormat color_format,
                                        const char* label) {
    auto input_layout = createSlugInputLayout(device);
    if (!input_layout) {
        DONG_LOG_ERROR("PipelineRegistry: Slug input layout creation failed");
        return nullptr;
    }
    auto pipeline = createRhiPipeline(device, program, color_format, BlendPreset::Alpha, label,
                                      rhi::PrimitiveTopology::TriangleList, input_layout.get());
    if (!pipeline) {
        DONG_LOG_ERROR("PipelineRegistry: Slug render pipeline creation failed");
    }
    return pipeline;
}

GpuRenderPipeline createUberQuadRhiPipeline(GpuDevice device, GpuShaderProgram program, GpuFormat color_format,
                                            const char* label) {
    auto input_layout = createUberQuadInputLayout(device);
    if (!input_layout) {
        DONG_LOG_ERROR("PipelineRegistry: UberQuad instanced input layout creation failed");
        return nullptr;
    }
    auto pipeline = createRhiPipeline(device, program, color_format, BlendPreset::Alpha, label,
                                      rhi::PrimitiveTopology::TriangleStrip, input_layout.get());
    if (!pipeline) {
        DONG_LOG_ERROR("PipelineRegistry: UberQuad instanced render pipeline creation failed");
    }
    return pipeline;
}

} // namespace

void PipelineRegistry::registerPrecompiledShaders(const PrecompiledShaderEntry* entries, size_t count) {
    if (!entries || count == 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(g_precompiled_mutex);
    for (size_t i = 0; i < count; ++i) {
        if (!entries[i].name) {
            continue;
        }
        bool updated = false;
        for (auto& existing : g_precompiled_entries) {
            if (existing.name && existing.target == entries[i].target &&
                std::strcmp(existing.name, entries[i].name) == 0) {
                existing = entries[i];
                updated = true;
                break;
            }
        }
        if (!updated) {
            g_precompiled_entries.push_back(entries[i]);
        }
    }
}

GpuShaderTarget PipelineRegistry::selectNativeShaderTarget(GpuDevice device) {
    switch (gpuGetBackendType(device)) {
    case GPU_BACKEND_D3D12:
    case GPU_BACKEND_D3D11:
        return GPU_SHADER_TARGET_DXIL;
    case GPU_BACKEND_METAL:
        return GPU_SHADER_TARGET_MSL;
    case GPU_BACKEND_WGPU:
        return GPU_SHADER_TARGET_WGSL;
    case GPU_BACKEND_CUDA:
        return GPU_SHADER_TARGET_CUDA;
    case GPU_BACKEND_VULKAN:
    default:
        return GPU_SHADER_TARGET_SPIRV;
    }
}

GpuRenderPipeline PipelineRegistry::pipeline(GpuPipelineKind kind) const {
    switch (kind) {
    case GpuPipelineKind::Rect: return rect_pipeline_;
    case GpuPipelineKind::Image: return image_pipeline_;
    case GpuPipelineKind::LayerComposite: return layer_composite_pipeline_;
    case GpuPipelineKind::Text:
    case GpuPipelineKind::Msdf: return text_pipeline_;
    case GpuPipelineKind::Slug: return slug_pipeline_;
    case GpuPipelineKind::RoundRect: return round_rect_pipeline_;
    case GpuPipelineKind::Shadow: return shadow_pipeline_;
    case GpuPipelineKind::Gradient: return gradient_pipeline_;
    case GpuPipelineKind::ConicGradient: return conic_pipeline_;
    case GpuPipelineKind::MaskApplyConic: return mask_apply_conic_pipeline_;
    case GpuPipelineKind::NineSlice: return nineslice_pipeline_;
    case GpuPipelineKind::UberQuadInstanced: return uber_quad_pipeline_;
    case GpuPipelineKind::VideoYuv: return video_yuv_pipeline_;
    }
    return nullptr;
}

bool PipelineRegistry::compilePipeline(GpuPipelineKind kind, const char* shader_name, const char* slang_file,
                                       const char* vs_entry, const char* fs_entry, GpuFormat color_format) {
    GpuShaderProgram* program_slot = nullptr;
    GpuRenderPipeline* pipeline_slot = nullptr;
    BlendPreset preset = BlendPreset::Alpha;
    const char* label = "dong_gpu";

    switch (kind) {
    case GpuPipelineKind::Rect:
        program_slot = &rect_program_;
        pipeline_slot = &rect_pipeline_;
        label = "dong_rect";
        break;
    case GpuPipelineKind::Image:
        program_slot = &image_program_;
        pipeline_slot = &image_pipeline_;
        preset = BlendPreset::PremultipliedAlpha;
        label = "dong_image";
        break;
    case GpuPipelineKind::LayerComposite:
        program_slot = &image_program_;
        pipeline_slot = &layer_composite_pipeline_;
        preset = BlendPreset::PremultipliedAlpha;
        label = "dong_layer_composite";
        break;
    case GpuPipelineKind::Text:
    case GpuPipelineKind::Msdf:
        program_slot = &text_program_;
        pipeline_slot = &text_pipeline_;
        preset = BlendPreset::PremultipliedAlpha;
        label = "dong_text";
        break;
    case GpuPipelineKind::Slug:
        program_slot = &slug_program_;
        pipeline_slot = &slug_pipeline_;
        label = "dong_slug_text";
        break;
    case GpuPipelineKind::RoundRect:
        program_slot = &round_rect_program_;
        pipeline_slot = &round_rect_pipeline_;
        label = "dong_round_rect";
        break;
    case GpuPipelineKind::Shadow:
        program_slot = &shadow_program_;
        pipeline_slot = &shadow_pipeline_;
        label = "dong_shadow";
        break;
    case GpuPipelineKind::Gradient:
        program_slot = &gradient_program_;
        pipeline_slot = &gradient_pipeline_;
        label = "dong_gradient";
        break;
    case GpuPipelineKind::ConicGradient:
        program_slot = &conic_program_;
        pipeline_slot = &conic_pipeline_;
        label = "dong_conic";
        break;
    case GpuPipelineKind::MaskApplyConic:
        program_slot = &conic_program_;
        pipeline_slot = &mask_apply_conic_pipeline_;
        preset = BlendPreset::MaskMultiply;
        label = "dong_mask_conic";
        break;
    case GpuPipelineKind::NineSlice:
        program_slot = &nineslice_program_;
        pipeline_slot = &nineslice_pipeline_;
        preset = BlendPreset::PremultipliedAlpha;
        label = "dong_nineslice";
        break;
    case GpuPipelineKind::UberQuadInstanced:
        program_slot = &uber_quad_program_;
        pipeline_slot = &uber_quad_pipeline_;
        label = "dong_uber_quad_instanced";
        break;
    case GpuPipelineKind::VideoYuv:
        program_slot = &video_yuv_program_;
        pipeline_slot = &video_yuv_pipeline_;
        label = "dong_video_yuv";
        break;
    }

    if (!program_slot || !pipeline_slot) {
        return false;
    }

    // Reuse an already-compiled shader program when multiple blend presets share one .slang module
    // (e.g. Image + LayerComposite, ConicGradient + MaskApplyConic).
    if (!*program_slot) {
        if (!tryLoadPrecompiledShader(device_, shader_name, vs_entry, fs_entry,
                                      shader_target_, shader_dir_, program_slot)) {
            const std::string resolved_path = resolveRuntimeShaderPath(shader_name, slang_file, shader_dir_);
            GpuShaderCompileDesc compile_desc{};
            compile_desc.sourcePath = resolved_path.c_str();
            compile_desc.entryPoint = vs_entry;
            compile_desc.fragmentEntryPoint = fs_entry;
            compile_desc.target = shader_target_;

            if (gpuCompileShader(compiler_, &compile_desc, program_slot) != GPU_SUCCESS) {
                DONG_LOG_ERROR("PipelineRegistry: compile failed for %s (target=%s): %s",
                               resolved_path.c_str(), targetSubdir(shader_target_),
                               gpuGetShaderCompileDiagnostic(compiler_));
                return false;
            }
        }
    }

    if (kind == GpuPipelineKind::Slug) {
        *pipeline_slot = createSlugRhiPipeline(device_, *program_slot, color_format, label);
    } else if (kind == GpuPipelineKind::UberQuadInstanced) {
        *pipeline_slot = createUberQuadRhiPipeline(device_, *program_slot, color_format, label);
    } else {
        *pipeline_slot = createRhiPipeline(device_, *program_slot, color_format, preset, label);
    }

    if (!*pipeline_slot) {
        DONG_LOG_ERROR("PipelineRegistry: pipeline creation failed for %s", slang_file);
        return false;
    }
    return true;
}

GpuShaderProgram PipelineRegistry::loadShaderProgram(GpuDevice device, const char* shader_name,
                                                     const char* vs_entry, const char* fs_entry,
                                                     const char* fallback_slang_path) {
    if (!device || !shader_name || !vs_entry || !fs_entry) {
        return nullptr;
    }
    ensureEmbeddedPrecompiledShadersRegistered();

    const GpuShaderTarget target = selectNativeShaderTarget(device);
    std::string fallback_dir;
    if (fallback_slang_path && fallback_slang_path[0]) {
        std::filesystem::path p(fallback_slang_path);
        if (p.has_parent_path()) {
            fallback_dir = p.parent_path().string();
        }
    }
    const char* search_dir = fallback_dir.empty() ? DONG_GPU_SHADER_DIR : fallback_dir.c_str();

    GpuShaderProgram program = nullptr;
    if (tryLoadPrecompiledShader(device, shader_name, vs_entry, fs_entry, target, search_dir, &program)) {
        return program;
    }

    const std::string resolved_path = resolveRuntimeShaderPath(shader_name, fallback_slang_path, search_dir);
    GpuShaderCompiler compiler = nullptr;
    if (gpuCreateShaderCompiler(device, &compiler) != GPU_SUCCESS || !compiler) {
        DONG_LOG_ERROR("PipelineRegistry: gpuCreateShaderCompiler failed for '%s'", shader_name);
        return nullptr;
    }

    GpuShaderCompileDesc compile_desc{};
    compile_desc.sourcePath = resolved_path.c_str();
    compile_desc.entryPoint = vs_entry;
    compile_desc.fragmentEntryPoint = fs_entry;
    compile_desc.target = target;
    if (gpuCompileShader(compiler, &compile_desc, &program) != GPU_SUCCESS) {
        DONG_LOG_ERROR("PipelineRegistry: runtime compile failed for '%s' (%s, target=%s): %s",
                       shader_name, resolved_path.c_str(), targetSubdir(target),
                       gpuGetShaderCompileDiagnostic(compiler));
        program = nullptr;
    }
    gpuDestroyShaderCompiler(compiler);
    return program;
}

bool PipelineRegistry::initialize(GpuDevice device, GpuFormat color_format, const char* shader_dir,
                                  GpuFormat present_color_format) {
    shutdown();
    if (!device || !shader_dir) {
        return false;
    }
    device_ = device;
    shader_dir_ = shader_dir;
    shader_target_ = selectNativeShaderTarget(device_);

    ensureEmbeddedPrecompiledShadersRegistered();

    if (gpuCreateShaderCompiler(device_, &compiler_) != GPU_SUCCESS) {
        return false;
    }

    const std::string dir(shader_dir);
    const std::string path_rect = dir + "/rect.slang";
    const std::string path_image = dir + "/image.slang";
    const std::string path_text = dir + "/text.slang";
    const std::string path_slug = dir + "/slug_text.slang";
    const std::string path_round_rect = dir + "/round_rect.slang";
    const std::string path_shadow = dir + "/shadow.slang";
    const std::string path_gradient = dir + "/gradient.slang";
    const std::string path_conic = dir + "/conic_gradient.slang";
    const std::string path_nineslice = dir + "/nineslice.slang";
    const std::string path_uber_quad = dir + "/uber_quad_instanced.slang";
    const std::string path_video_yuv = dir + "/video_yuv.slang";

    GpuSamplerDesc linear_desc{};
    linear_desc.minFilter = GPU_FILTER_LINEAR;
    linear_desc.magFilter = GPU_FILTER_LINEAR;
    linear_desc.mipFilter = GPU_FILTER_NEAREST;
    linear_desc.addressModeU = GPU_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    linear_desc.addressModeV = GPU_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    linear_desc.addressModeW = GPU_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    linear_desc.label = "dong_linear";
    if (gpuCreateSampler(device_, &linear_desc, &linear_sampler_) != GPU_SUCCESS) {
        shutdown();
        return false;
    }

    GpuSamplerDesc nearest_desc = linear_desc;
    nearest_desc.minFilter = GPU_FILTER_NEAREST;
    nearest_desc.magFilter = GPU_FILTER_NEAREST;
    nearest_desc.label = "dong_nearest";
    if (gpuCreateSampler(device_, &nearest_desc, &nearest_sampler_) != GPU_SUCCESS) {
        shutdown();
        return false;
    }

    if (!compilePipeline(GpuPipelineKind::Rect, "rect", path_rect.c_str(), "vsMain", "fsMain", color_format) ||
        !compilePipeline(GpuPipelineKind::Image, "image", path_image.c_str(), "vsMain", "fsMain", color_format) ||
        !compilePipeline(GpuPipelineKind::LayerComposite, "image", path_image.c_str(), "vsMain", "fsMain", color_format) ||
        !compilePipeline(GpuPipelineKind::Text, "text", path_text.c_str(), "vsMain", "fsMain", color_format) ||
        !compilePipeline(GpuPipelineKind::RoundRect, "round_rect", path_round_rect.c_str(), "vsMain", "fsMain", color_format) ||
        !compilePipeline(GpuPipelineKind::Shadow, "shadow", path_shadow.c_str(), "vsMain", "fsMain", color_format) ||
        !compilePipeline(GpuPipelineKind::Gradient, "gradient", path_gradient.c_str(), "vsMain", "fsMain", color_format) ||
        !compilePipeline(GpuPipelineKind::ConicGradient, "conic_gradient", path_conic.c_str(), "vsMain", "fsMain", color_format) ||
        !compilePipeline(GpuPipelineKind::MaskApplyConic, "conic_gradient", path_conic.c_str(), "vsMain", "fsMain", color_format) ||
        !compilePipeline(GpuPipelineKind::NineSlice, "nineslice", path_nineslice.c_str(), "vsMain", "fsMain", color_format)) {
        shutdown();
        return false;
    }

    if (!compilePipeline(GpuPipelineKind::UberQuadInstanced, "uber_quad_instanced", path_uber_quad.c_str(),
                         "vsMain", "fsMain", color_format)) {
        DONG_LOG_WARN("PipelineRegistry: UberQuad instanced pipeline unavailable; CPU unroll fallback");
    }

    if (!compilePipeline(GpuPipelineKind::VideoYuv, "video_yuv", path_video_yuv.c_str(),
                         "vsMain", "fsMain", color_format)) {
        DONG_LOG_WARN("PipelineRegistry: VideoYuv pipeline unavailable");
    }

    if (!compilePipeline(GpuPipelineKind::Slug, "slug_text", path_slug.c_str(), "vsMain", "fsMain", color_format)) {
        DONG_LOG_WARN("PipelineRegistry: Slug text pipeline unavailable; MSDF fallback only");
    }

    present_image_pipeline_ = nullptr;
    if (present_color_format != GPU_FORMAT_UNDEFINED) {
        if (!image_program_) {
            shutdown();
            return false;
        }
        present_image_pipeline_ = createRhiPipeline(device_, image_program_, present_color_format,
                                                    BlendPreset::PremultipliedAlpha, "dong_present_blit");
        if (!present_image_pipeline_) {
            DONG_LOG_ERROR("PipelineRegistry: present blit pipeline creation failed");
            shutdown();
            return false;
        }
        DONG_LOG_INFO("PipelineRegistry: present blit pipeline format=%u", (unsigned)present_color_format);
    }

    ready_ = true;
    DONG_LOG_INFO("GpuPipelineRegistry: ready (backend=%s target=%s)",
                  gpuBackendToString(gpuGetBackendType(device_)), targetSubdir(shader_target_));
    return true;
}

void PipelineRegistry::shutdown() {
    auto destroy = [&](GpuRenderPipeline& p) {
        if (p) {
            delete p;
            p = nullptr;
        }
    };
    destroy(rect_pipeline_);
    destroy(image_pipeline_);
    destroy(layer_composite_pipeline_);
    destroy(present_image_pipeline_);
    destroy(text_pipeline_);
    destroy(slug_pipeline_);
    destroy(round_rect_pipeline_);
    destroy(shadow_pipeline_);
    destroy(gradient_pipeline_);
    destroy(conic_pipeline_);
    destroy(mask_apply_conic_pipeline_);
    destroy(nineslice_pipeline_);
    destroy(uber_quad_pipeline_);
    destroy(video_yuv_pipeline_);

    auto release_program = [&](GpuShaderProgram& p) {
        if (p) {
            gpuDestroyShaderProgram(p);
            p = nullptr;
        }
    };
    release_program(rect_program_);
    release_program(image_program_);
    release_program(text_program_);
    release_program(slug_program_);
    release_program(round_rect_program_);
    release_program(shadow_program_);
    release_program(gradient_program_);
    release_program(conic_program_);
    release_program(nineslice_program_);
    release_program(uber_quad_program_);
    release_program(video_yuv_program_);

    if (compiler_) {
        gpuDestroyShaderCompiler(compiler_);
        compiler_ = nullptr;
    }
    if (linear_sampler_.index != 0) {
        gpuDestroySampler(device_, linear_sampler_);
        linear_sampler_ = {};
    }
    if (nearest_sampler_.index != 0) {
        gpuDestroySampler(device_, nearest_sampler_);
        nearest_sampler_ = {};
    }
    device_ = nullptr;
    shader_dir_ = nullptr;
    ready_ = false;
}

#else

void PipelineRegistry::shutdown() {
    ready_ = false;
}

#endif

} // namespace dong::gpu_backend

extern "C" DONG_GPU_BACKEND_API void* dong_gpu_backend_load_shader_program(void* device,
                                                                           const char* shader_name,
                                                                           const char* fallback_slang_path) {
#ifdef DONG_HAS_IN_DREAMING_GPU
    return dong::gpu_backend::PipelineRegistry::loadShaderProgram(
        static_cast<GpuDevice>(device), shader_name, "vsMain", "fsMain", fallback_slang_path);
#else
    (void)device;
    (void)shader_name;
    (void)fallback_slang_path;
    return nullptr;
#endif
}
