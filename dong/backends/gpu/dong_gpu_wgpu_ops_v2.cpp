#include "dong_gpu_wgpu_ops_v2.hpp"

#include <algorithm>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

constexpr size_t kMaxWgpuBindingsV2 = 16u;
constexpr size_t kWgpuBytesPerRowAlignment = 256u;

inline size_t alignUpWgpu(size_t value, size_t alignment) noexcept {
    if (alignment <= 1u) return value;
    return (value + alignment - 1u) & ~(alignment - 1u);
}

DongWgpuTextureFormat toWgpuFormat(DongGpuTextureFormatV2 fmt) noexcept {
    switch (fmt) {
        case DongGpuTextureFormatV2::RGBA8_UNORM:  return DONG_WGPU_FORMAT_RGBA8_UNORM;
        case DongGpuTextureFormatV2::BGRA8_UNORM:  return DONG_WGPU_FORMAT_BGRA8_UNORM;
        case DongGpuTextureFormatV2::RGBA16_FLOAT: return DONG_WGPU_FORMAT_RGBA16_FLOAT;
        case DongGpuTextureFormatV2::RG16_UINT:    return DONG_WGPU_FORMAT_RG16_UINT;
        case DongGpuTextureFormatV2::R8_UNORM:     return DONG_WGPU_FORMAT_R8_UNORM;
        case DongGpuTextureFormatV2::RG8_UNORM:    return DONG_WGPU_FORMAT_RG8_UNORM;
    }
    return DONG_WGPU_FORMAT_RGBA8_UNORM;
}

size_t wgpuBytesPerPixel(DongGpuTextureFormatV2 fmt) noexcept {
    switch (fmt) {
        case DongGpuTextureFormatV2::RGBA8_UNORM:  return 4u;
        case DongGpuTextureFormatV2::BGRA8_UNORM:  return 4u;
        case DongGpuTextureFormatV2::RGBA16_FLOAT: return 8u;
        case DongGpuTextureFormatV2::RG16_UINT:    return 4u;
        case DongGpuTextureFormatV2::R8_UNORM:     return 1u;
        case DongGpuTextureFormatV2::RG8_UNORM:    return 2u;
    }
    return 4u;
}

bool wgpuProcsValid(const DongWgpuProcTableV2& p) noexcept {
    return p.device_create_buffer && p.buffer_release &&
           p.device_create_texture && p.texture_create_view &&
           p.texture_view_release && p.texture_release &&
           p.device_create_sampler && p.sampler_release &&
           p.device_create_wgsl_module && p.shader_module_release &&
           p.device_create_bind_group_layout && p.bind_group_layout_release &&
           p.device_create_pipeline_layout && p.pipeline_layout_release &&
           p.device_create_render_pipeline && p.render_pipeline_release &&
           p.device_create_bind_group && p.bind_group_release &&
           p.queue_write_buffer && p.queue_write_texture &&
           p.device_create_command_encoder && p.encoder_begin_render_pass &&
           p.render_pass_set_pipeline && p.render_pass_set_bind_group &&
           p.render_pass_set_viewport && p.render_pass_set_scissor &&
           p.render_pass_draw && p.render_pass_end && p.render_pass_release &&
           p.encoder_finish && p.command_encoder_release &&
           p.queue_submit && p.command_buffer_release;
}

// Inspects reflected binding name + WGSL source to determine exact WebGPU TextureSampleType
// (e.g. RG16Uint uBandTexture -> Uint, unfiltered RGBA16Float uCurveTexture -> UnfilterableFloat).
DongWgpuSampleType inferWgslTextureSampleType(const DongGpuShaderBindingDescV2& b,
                                              const std::string& fs_wgsl,
                                              bool pipeline_has_sampler) noexcept {
    if (b.name) {
        if (std::strcmp(b.name, "uBandTexture") == 0) {
            return DONG_WGPU_SAMPLE_TYPE_UINT;
        }
        if (std::strcmp(b.name, "uCurveTexture") == 0) {
            return DONG_WGPU_SAMPLE_TYPE_UNFILTERABLE_FLOAT;
        }
    }
    // Generic WGSL reflection fallback: look for "@binding(N) ... texture_2d<u32>"
    char marker[48]{};
    int n = 0;
    {
        // Build "@binding(<slot>)" without snprintf locale overhead.
        const char* prefix = "@binding(";
        std::memcpy(marker, prefix, 9u);
        n = 9;
        uint32_t v = b.slot;
        char digits[16]{};
        int dc = 0;
        do {
            digits[dc++] = static_cast<char>('0' + (v % 10u));
            v /= 10u;
        } while (v > 0u);
        while (dc > 0) marker[n++] = digits[--dc];
        marker[n++] = ')';
        marker[n] = '\0';
    }
    const size_t pos = fs_wgsl.find(marker);
    if (pos != std::string::npos) {
        const size_t semi = fs_wgsl.find(';', pos);
        if (semi != std::string::npos) {
            const std::string decl = fs_wgsl.substr(pos, semi - pos);
            if (decl.find("texture_2d<u32>") != std::string::npos) {
                return DONG_WGPU_SAMPLE_TYPE_UINT;
            }
        }
    }
    if (!pipeline_has_sampler) {
        return DONG_WGPU_SAMPLE_TYPE_UNFILTERABLE_FLOAT;
    }
    return DONG_WGPU_SAMPLE_TYPE_FLOAT;
}

} // namespace

struct DongWgpuAdapterV2 {
    struct BufferObj {
        DongWgpuBuffer buffer = nullptr;
        size_t size = 0;
    };

    struct TextureObj {
        DongWgpuTexture texture = nullptr;
        DongWgpuTextureView view = nullptr;
        uint32_t width = 0;
        uint32_t height = 0;
        DongGpuTextureFormatV2 format = DongGpuTextureFormatV2::RGBA8_UNORM;
        bool render_target = false;
        bool external_tex = false;
        bool owns_view = true;
        uint64_t external_native_handle = 0;
        DongGpuExternalReleaseFnV2 release_cb = nullptr;
        void* release_user_data = nullptr;
    };

    struct PipelineObj {
        DongWgpuBindGroupLayout bgl = nullptr;
        DongWgpuPipelineLayout layout = nullptr;
        DongWgpuRenderPipeline pipeline = nullptr;
    };

    struct DeferredWgpuBuffer {
        uint64_t retire_tag = 0u;
        DongWgpuBuffer buffer = nullptr;
    };

    struct DeferredWgpuTexture {
        uint64_t retire_tag = 0u;
        DongWgpuTexture texture = nullptr;
        DongWgpuTextureView view = nullptr;
        bool external_tex = false;
        bool owns_view = true;
        uint64_t external_native_handle = 0u;
        DongGpuExternalReleaseFnV2 release_cb = nullptr;
        void* release_user_data = nullptr;
    };

    DongWgpuDevice device = nullptr;
    DongWgpuQueue queue = nullptr;
    DongWgpuProcTableV2 procs{};

    uint64_t next_handle = 1u;
    uint64_t next_serial = 1u;
    uint64_t submitted_serial = 0u;
    uint64_t completed_serial = 0u;
    uint64_t submit_count = 0u;

    std::unordered_map<DongGpuHandleV2, BufferObj> buffers;
    std::unordered_map<DongGpuHandleV2, TextureObj> textures;
    std::unordered_map<DongGpuHandleV2, DongWgpuSampler> samplers;
    std::unordered_map<DongGpuHandleV2, PipelineObj> pipelines;
    std::vector<DeferredWgpuBuffer> deferred_buffers;
    std::vector<DeferredWgpuTexture> deferred_textures;
    std::vector<uint8_t> row_pad_scratch;

    DongWgpuCommandEncoder active_encoder = nullptr;
    DongWgpuRenderPassEncoder active_pass = nullptr;
    DongWgpuRenderPipeline bound_pipeline = nullptr;
    bool in_copy_pass = false;
    bool in_render_pass = false;
    bool scissor_empty = false;
    DongGpuHandleV2 active_rt = DONG_INVALID_GPU_HANDLE_V2;
    uint32_t active_rt_w = 0u;
    uint32_t active_rt_h = 0u;

    // Optional canvas surface presentation state.
    DongWgpuSurface surface = nullptr;
    uint32_t surface_w = 0u;
    uint32_t surface_h = 0u;
    bool vsync = true;
    DongGpuHandleV2 present_pipe = DONG_INVALID_GPU_HANDLE_V2;
    DongGpuHandleV2 present_sampler = DONG_INVALID_GPU_HANDLE_V2;

    DongWgpuCommandEncoder ensureEncoder() {
        if (!active_encoder) {
            active_encoder = procs.device_create_command_encoder(device);
        }
        return active_encoder;
    }

    void closeRenderPass() {
        if (active_pass) {
            procs.render_pass_end(active_pass);
            procs.render_pass_release(active_pass);
            active_pass = nullptr;
        }
        bound_pipeline = nullptr;
        in_render_pass = false;
        scissor_empty = false;
        active_rt = DONG_INVALID_GPU_HANDLE_V2;
        active_rt_w = 0u;
        active_rt_h = 0u;
    }

    uint64_t retireSerialTag() const noexcept {
        return active_encoder ? next_serial : submitted_serial;
    }

    void refreshCompletedSerial() noexcept {
        if (procs.query_completed_work_serial) {
            const uint64_t s = procs.query_completed_work_serial(procs.user_data, queue);
            if (s > completed_serial) completed_serial = s;
        }
    }

    void releaseTextureNow(const DeferredWgpuTexture& dt) noexcept {
        if (dt.owns_view && dt.view) procs.texture_view_release(dt.view);
        if (!dt.external_tex && dt.texture) procs.texture_release(dt.texture);
        if (dt.release_cb) {
            dt.release_cb(dt.release_user_data, dt.external_native_handle);
        }
    }

    void pumpDeferred(bool force_all = false) {
        if (!force_all) {
            refreshCompletedSerial();
        }
        if (!deferred_buffers.empty()) {
            size_t write_idx = 0u;
            for (size_t i = 0u; i < deferred_buffers.size(); ++i) {
                const auto& db = deferred_buffers[i];
                if (force_all || completed_serial >= db.retire_tag) {
                    if (db.buffer) procs.buffer_release(db.buffer);
                } else {
                    if (write_idx != i) deferred_buffers[write_idx] = db;
                    ++write_idx;
                }
            }
            deferred_buffers.resize(write_idx);
        }
        if (!deferred_textures.empty()) {
            size_t write_idx = 0u;
            for (size_t i = 0u; i < deferred_textures.size(); ++i) {
                const auto& dt = deferred_textures[i];
                if (force_all || completed_serial >= dt.retire_tag) {
                    releaseTextureNow(dt);
                } else {
                    if (write_idx != i) deferred_textures[write_idx] = dt;
                    ++write_idx;
                }
            }
            deferred_textures.resize(write_idx);
        }
    }
};

namespace {

DongGpuHandleV2 wgpuCreateBuffer(void* ctx, const DongGpuBufferDescV2* desc) {
    auto* a = static_cast<DongWgpuAdapterV2*>(ctx);
    if (!a || !desc || desc->size_bytes == 0u) return DONG_INVALID_GPU_HANDLE_V2;
    DongWgpuBufferUsageFlags usage = DONG_WGPU_BUFFER_USAGE_COPY_DST;
    if (desc->usage == DONG_GPU_BUFFER_USAGE_UNIFORM) usage |= DONG_WGPU_BUFFER_USAGE_UNIFORM;
    else usage |= DONG_WGPU_BUFFER_USAGE_STORAGE;
    const uint64_t aligned_sz = static_cast<uint64_t>(alignUpWgpu(desc->size_bytes, 16u));
    DongWgpuBuffer buf = a->procs.device_create_buffer(a->device, aligned_sz, usage, desc->debug_name);
    if (!buf) return DONG_INVALID_GPU_HANDLE_V2;
    const DongGpuHandleV2 h = a->next_handle++;
    a->buffers.emplace(h, DongWgpuAdapterV2::BufferObj{buf, static_cast<size_t>(aligned_sz)});
    return h;
}

void wgpuDestroyBuffer(void* ctx, DongGpuHandleV2 buf) {
    auto* a = static_cast<DongWgpuAdapterV2*>(ctx);
    if (!a) return;
    auto it = a->buffers.find(buf);
    if (it == a->buffers.end()) return;
    const DongWgpuBuffer raw_buf = it->second.buffer;
    a->buffers.erase(it);
    if (raw_buf) {
        a->deferred_buffers.push_back(
            DongWgpuAdapterV2::DeferredWgpuBuffer{a->retireSerialTag(), raw_buf});
        a->pumpDeferred(false);
    }
}

DongGpuHandleV2 wgpuCreateTexture(void* ctx, const DongGpuTextureDescV2* desc) {
    auto* a = static_cast<DongWgpuAdapterV2*>(ctx);
    if (!a || !desc || desc->width == 0u || desc->height == 0u) return DONG_INVALID_GPU_HANDLE_V2;
    DongWgpuTextureDescV2 td{};
    td.label = desc->debug_name;
    td.width = desc->width;
    td.height = desc->height;
    td.mip_level_count = 1u;
    td.format = toWgpuFormat(desc->format);
    td.usage = DONG_WGPU_TEXTURE_USAGE_TEXTURE_BINDING |
               DONG_WGPU_TEXTURE_USAGE_COPY_DST |
               DONG_WGPU_TEXTURE_USAGE_COPY_SRC |
               (desc->render_target ? DONG_WGPU_TEXTURE_USAGE_RENDER_ATTACHMENT : 0u);
    DongWgpuTexture tex = a->procs.device_create_texture(a->device, &td);
    if (!tex) return DONG_INVALID_GPU_HANDLE_V2;
    DongWgpuTextureView view = a->procs.texture_create_view(tex, td.format, 0u, 1u);
    if (!view) {
        a->procs.texture_release(tex);
        return DONG_INVALID_GPU_HANDLE_V2;
    }
    DongWgpuAdapterV2::TextureObj t{};
    t.texture = tex;
    t.view = view;
    t.width = desc->width;
    t.height = desc->height;
    t.format = desc->format;
    t.render_target = (desc->render_target != DONG_FALSE);
    const DongGpuHandleV2 h = a->next_handle++;
    a->textures.emplace(h, t);
    return h;
}

void wgpuDestroyTexture(void* ctx, DongGpuHandleV2 tex) {
    auto* a = static_cast<DongWgpuAdapterV2*>(ctx);
    if (!a) return;
    auto it = a->textures.find(tex);
    if (it == a->textures.end()) return;
    DongWgpuAdapterV2::DeferredWgpuTexture dt{};
    dt.retire_tag = a->retireSerialTag();
    dt.texture = it->second.texture;
    dt.view = it->second.view;
    dt.external_tex = it->second.external_tex;
    dt.owns_view = it->second.owns_view;
    dt.external_native_handle = it->second.external_native_handle;
    dt.release_cb = it->second.release_cb;
    dt.release_user_data = it->second.release_user_data;
    a->textures.erase(it);
    a->deferred_textures.push_back(dt);
    a->pumpDeferred(false);
}

DongGpuHandleV2 wgpuImportExternalTexture(void* ctx, const DongGpuExternalTextureDescV2* desc) {
    auto* a = static_cast<DongWgpuAdapterV2*>(ctx);
    if (!a || !desc || desc->width == 0u || desc->height == 0u || desc->native_handle == 0u) {
        return DONG_INVALID_GPU_HANDLE_V2;
    }
    if (desc->kind == DONG_GPU_EXT_TEX_OPAQUE_HOST) {
        auto src = a->textures.find(static_cast<DongGpuHandleV2>(desc->native_handle));
        if (src == a->textures.end() || !src->second.view) return DONG_INVALID_GPU_HANDLE_V2;
        DongWgpuAdapterV2::TextureObj t = src->second;
        t.external_tex = true;
        t.owns_view = false;
        t.external_native_handle = desc->native_handle;
        t.release_cb = desc->release_callback;
        t.release_user_data = desc->release_user_data;
        const DongGpuHandleV2 h = a->next_handle++;
        a->textures.emplace(h, t);
        return h;
    }
    if (desc->kind != DONG_GPU_EXT_TEX_WGPU_TEX) {
        return DONG_INVALID_GPU_HANDLE_V2;
    }
    auto ext_tex = reinterpret_cast<DongWgpuTexture>(static_cast<uintptr_t>(desc->native_handle));
    auto ext_view = reinterpret_cast<DongWgpuTextureView>(static_cast<uintptr_t>(desc->native_view));
    bool owns_view = false;
    if (!ext_view) {
        ext_view = a->procs.texture_create_view(ext_tex, toWgpuFormat(desc->format), 0u, 1u);
        if (!ext_view) return DONG_INVALID_GPU_HANDLE_V2;
        owns_view = true;
    }
    DongWgpuAdapterV2::TextureObj t{};
    t.texture = ext_tex;
    t.view = ext_view;
    t.width = desc->width;
    t.height = desc->height;
    t.format = desc->format;
    t.render_target = false;
    t.external_tex = true;
    t.owns_view = owns_view;
    t.external_native_handle = desc->native_handle;
    t.release_cb = desc->release_callback;
    t.release_user_data = desc->release_user_data;
    const DongGpuHandleV2 h = a->next_handle++;
    a->textures.emplace(h, t);
    return h;
}

void wgpuReleaseExternalTexture(void* ctx, DongGpuHandleV2 tex) {
    wgpuDestroyTexture(ctx, tex);
}

DongBool wgpuReadbackTextureRGBA8(void* ctx, DongGpuHandleV2 tex,
                                  uint8_t* out_rgba, size_t capacity_bytes,
                                  uint32_t* out_width, uint32_t* out_height) {
    auto* a = static_cast<DongWgpuAdapterV2*>(ctx);
    if (!a) return DONG_FALSE;
    auto it = a->textures.find(tex);
    if (it == a->textures.end() || !it->second.texture) return DONG_FALSE;
    if (out_width) *out_width = it->second.width;
    if (out_height) *out_height = it->second.height;
    const size_t needed = static_cast<size_t>(it->second.width) * static_cast<size_t>(it->second.height) * 4u;
    if (!out_rgba) return DONG_TRUE;
    if (capacity_bytes < needed || !a->procs.readback_texture_rgba8) return DONG_FALSE;
    return a->procs.readback_texture_rgba8(a->procs.user_data, a->device, a->queue,
                                           it->second.texture, it->second.width, it->second.height,
                                           out_rgba, capacity_bytes);
}

DongGpuHandleV2 wgpuCreateSampler(void* ctx, DongGpuSamplerFilterV2 filter) {
    auto* a = static_cast<DongWgpuAdapterV2*>(ctx);
    if (!a) return DONG_INVALID_GPU_HANDLE_V2;
    DongWgpuSampler s = a->procs.device_create_sampler(
        a->device, (filter == DONG_GPU_SAMPLER_FILTER_LINEAR) ? DONG_TRUE : DONG_FALSE);
    if (!s) return DONG_INVALID_GPU_HANDLE_V2;
    const DongGpuHandleV2 h = a->next_handle++;
    a->samplers.emplace(h, s);
    return h;
}

void wgpuDestroySampler(void* ctx, DongGpuHandleV2 sampler) {
    auto* a = static_cast<DongWgpuAdapterV2*>(ctx);
    if (!a) return;
    auto it = a->samplers.find(sampler);
    if (it == a->samplers.end()) return;
    if (it->second) a->procs.sampler_release(it->second);
    a->samplers.erase(it);
}

DongGpuHandleV2 wgpuCreatePipeline(void* ctx, const DongGpuPipelineDescV2* desc) {
    auto* a = static_cast<DongWgpuAdapterV2*>(ctx);
    if (!a || !desc || !desc->vs_code.data || !desc->fs_code.data ||
        desc->vs_code.size == 0u || desc->fs_code.size == 0u ||
        desc->binding_count > kMaxWgpuBindingsV2) {
        return DONG_INVALID_GPU_HANDLE_V2;
    }

    std::string vs_wgsl(reinterpret_cast<const char*>(desc->vs_code.data), desc->vs_code.size);
    std::string fs_wgsl(reinterpret_cast<const char*>(desc->fs_code.data), desc->fs_code.size);

    DongWgpuShaderModule vs_mod = a->procs.device_create_wgsl_module(a->device, vs_wgsl.c_str(), desc->name);
    if (!vs_mod) return DONG_INVALID_GPU_HANDLE_V2;
    DongWgpuShaderModule fs_mod = a->procs.device_create_wgsl_module(a->device, fs_wgsl.c_str(), desc->name);
    if (!fs_mod) {
        a->procs.shader_module_release(vs_mod);
        return DONG_INVALID_GPU_HANDLE_V2;
    }

    bool has_sampler = false;
    for (size_t i = 0; i < desc->binding_count; ++i) {
        if (desc->bindings[i].kind == DONG_GPU_BINDING_KIND_SAMPLER) {
            has_sampler = true;
            break;
        }
    }

    DongWgpuBindGroupLayoutEntryV2 entries[kMaxWgpuBindingsV2]{};
    for (size_t i = 0; i < desc->binding_count; ++i) {
        const auto& b = desc->bindings[i];
        entries[i].binding = b.slot;
        entries[i].visibility = b.stage_mask;
        entries[i].kind = b.kind;
        if (b.kind == DONG_GPU_BINDING_KIND_CONSTANT_BUFFER) {
            entries[i].buffer_bind_type = DONG_WGPU_BUFFER_BINDING_UNIFORM;
        } else if (b.kind == DONG_GPU_BINDING_KIND_BUFFER) {
            entries[i].buffer_bind_type = DONG_WGPU_BUFFER_BINDING_READ_ONLY_STORAGE;
        } else if (b.kind == DONG_GPU_BINDING_KIND_TEXTURE) {
            entries[i].sample_type = static_cast<uint8_t>(inferWgslTextureSampleType(b, fs_wgsl, has_sampler));
        }
    }

    DongWgpuBindGroupLayout bgl = a->procs.device_create_bind_group_layout(
        a->device, entries, desc->binding_count);
    if (!bgl) {
        a->procs.shader_module_release(vs_mod);
        a->procs.shader_module_release(fs_mod);
        return DONG_INVALID_GPU_HANDLE_V2;
    }

    DongWgpuPipelineLayout pl = a->procs.device_create_pipeline_layout(a->device, bgl);
    if (!pl) {
        a->procs.bind_group_layout_release(bgl);
        a->procs.shader_module_release(vs_mod);
        a->procs.shader_module_release(fs_mod);
        return DONG_INVALID_GPU_HANDLE_V2;
    }

    DongWgpuRenderPipelineDescV2 rpd{};
    rpd.label = desc->name;
    rpd.layout = pl;
    rpd.vs_module = vs_mod;
    rpd.vs_entry = desc->vs_entry ? desc->vs_entry : "vsMain";
    rpd.fs_module = fs_mod;
    rpd.fs_entry = desc->fs_entry ? desc->fs_entry : "fsMain";
    rpd.color_format = toWgpuFormat(desc->color_format);
    rpd.premultiplied_blend = DONG_TRUE;
    rpd.triangle_strip = desc->triangle_strip;

    DongWgpuRenderPipeline rp = a->procs.device_create_render_pipeline(a->device, &rpd);
    a->procs.shader_module_release(vs_mod);
    a->procs.shader_module_release(fs_mod);
    if (!rp) {
        a->procs.pipeline_layout_release(pl);
        a->procs.bind_group_layout_release(bgl);
        return DONG_INVALID_GPU_HANDLE_V2;
    }

    const DongGpuHandleV2 h = a->next_handle++;
    a->pipelines.emplace(h, DongWgpuAdapterV2::PipelineObj{bgl, pl, rp});
    return h;
}

void wgpuDestroyPipeline(void* ctx, DongGpuHandleV2 pipe) {
    auto* a = static_cast<DongWgpuAdapterV2*>(ctx);
    if (!a) return;
    auto it = a->pipelines.find(pipe);
    if (it == a->pipelines.end()) return;
    if (it->second.pipeline) a->procs.render_pipeline_release(it->second.pipeline);
    if (it->second.layout) a->procs.pipeline_layout_release(it->second.layout);
    if (it->second.bgl) a->procs.bind_group_layout_release(it->second.bgl);
    a->pipelines.erase(it);
}

void wgpuBeginCopyPass(void* ctx) {
    auto* a = static_cast<DongWgpuAdapterV2*>(ctx);
    if (!a) return;
    a->closeRenderPass();
    a->in_copy_pass = true;
}

void wgpuUploadBufferRegion(void* ctx, DongGpuHandleV2 buf, size_t dst_offset,
                            const void* data, size_t size_bytes) {
    auto* a = static_cast<DongWgpuAdapterV2*>(ctx);
    if (!a || !data || size_bytes == 0u) return;
    auto it = a->buffers.find(buf);
    if (it == a->buffers.end() || !it->second.buffer ||
        dst_offset > it->second.size || size_bytes > it->second.size - dst_offset) {
        return;
    }
    // WebGPU queue.writeBuffer requires 4-byte aligned size; pad tail up to 4 bytes when needed.
    const size_t aligned_sz = alignUpWgpu(size_bytes, 4u);
    if (aligned_sz == size_bytes) {
        a->procs.queue_write_buffer(a->queue, it->second.buffer, dst_offset, data, size_bytes);
    } else if (dst_offset + aligned_sz <= it->second.size) {
        a->row_pad_scratch.assign(aligned_sz, 0u);
        std::memcpy(a->row_pad_scratch.data(), data, size_bytes);
        a->procs.queue_write_buffer(a->queue, it->second.buffer, dst_offset,
                                    a->row_pad_scratch.data(), aligned_sz);
    }
}

void wgpuUploadTextureSubrect(void* ctx, DongGpuHandleV2 tex,
                              uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                              const void* data, size_t row_pitch_bytes) {
    auto* a = static_cast<DongWgpuAdapterV2*>(ctx);
    if (!a || !data || w == 0u || h == 0u) return;
    auto it = a->textures.find(tex);
    if (it == a->textures.end() || !it->second.texture) return;
    auto& t = it->second;
    if (x >= t.width || y >= t.height || w > t.width - x || h > t.height - y) return;
    const size_t tight_pitch = static_cast<size_t>(w) * wgpuBytesPerPixel(t.format);
    if (row_pitch_bytes < tight_pitch) return;

    // WebGPU requires bytesPerRow to be a multiple of 256 bytes whenever h > 1.
    if (h == 1u) {
        a->procs.queue_write_texture(a->queue, t.texture, x, y, w, h, data, tight_pitch, tight_pitch);
        return;
    }
    if ((row_pitch_bytes % kWgpuBytesPerRowAlignment) == 0u) {
        const size_t total = row_pitch_bytes * static_cast<size_t>(h - 1u) + tight_pitch;
        a->procs.queue_write_texture(a->queue, t.texture, x, y, w, h, data, row_pitch_bytes, total);
        return;
    }
    const size_t aligned_pitch = alignUpWgpu(tight_pitch, kWgpuBytesPerRowAlignment);
    const size_t padded_size = aligned_pitch * static_cast<size_t>(h);
    a->row_pad_scratch.resize(padded_size);
    const auto* src = static_cast<const uint8_t*>(data);
    for (uint32_t row = 0u; row < h; ++row) {
        std::memcpy(a->row_pad_scratch.data() + row * aligned_pitch,
                    src + row * row_pitch_bytes,
                    tight_pitch);
    }
    a->procs.queue_write_texture(a->queue, t.texture, x, y, w, h,
                                 a->row_pad_scratch.data(), aligned_pitch, padded_size);
}

void wgpuCopyTextureSubrect(void* ctx,
                            DongGpuHandleV2 src_tex, uint32_t src_x, uint32_t src_y,
                            DongGpuHandleV2 dst_tex, uint32_t dst_x, uint32_t dst_y,
                            uint32_t w, uint32_t h) {
    auto* a = static_cast<DongWgpuAdapterV2*>(ctx);
    if (!a || !a->procs.encoder_copy_texture_to_texture || w == 0u || h == 0u || src_tex == dst_tex) return;
    if (a->in_render_pass) return;
    auto sit = a->textures.find(src_tex);
    auto dit = a->textures.find(dst_tex);
    if (sit == a->textures.end() || dit == a->textures.end() ||
        !sit->second.texture || !dit->second.texture) {
        return;
    }
    auto& st = sit->second;
    auto& dt = dit->second;
    if (src_x >= st.width || src_y >= st.height || dst_x >= dt.width || dst_y >= dt.height) return;
    const uint32_t cw = std::min({w, st.width - src_x, dt.width - dst_x});
    const uint32_t ch = std::min({h, st.height - src_y, dt.height - dst_y});
    if (cw == 0u || ch == 0u) return;

    DongWgpuCommandEncoder enc = a->ensureEncoder();
    if (!enc) return;
    a->procs.encoder_copy_texture_to_texture(enc, st.texture, src_x, src_y, dt.texture, dst_x, dst_y, cw, ch);
}

void wgpuEndCopyPass(void* ctx) {
    auto* a = static_cast<DongWgpuAdapterV2*>(ctx);
    if (a) a->in_copy_pass = false;
}

void wgpuBeginRenderPass(void* ctx, DongGpuHandleV2 target_rt,
                         const float clear_color[4], DongBool clear,
                         uint32_t width, uint32_t height) {
    auto* a = static_cast<DongWgpuAdapterV2*>(ctx);
    if (!a || width == 0u || height == 0u) return;
    auto it = a->textures.find(target_rt);
    if (it == a->textures.end() || !it->second.render_target || !it->second.view) return;
    a->closeRenderPass();
    DongWgpuCommandEncoder enc = a->ensureEncoder();
    if (!enc) return;

    const uint32_t cw = std::min(width, it->second.width);
    const uint32_t ch = std::min(height, it->second.height);
    static constexpr float kZero[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    DongWgpuRenderPassEncoder pass = a->procs.encoder_begin_render_pass(
        enc, it->second.view, clear_color ? clear_color : kZero, clear);
    if (!pass) return;

    a->procs.render_pass_set_viewport(pass, 0.0f, 0.0f, static_cast<float>(cw), static_cast<float>(ch));
    a->procs.render_pass_set_scissor(pass, 0u, 0u, cw, ch);

    a->active_pass = pass;
    a->bound_pipeline = nullptr;
    a->in_render_pass = true;
    a->scissor_empty = false;
    a->active_rt = target_rt;
    a->active_rt_w = cw;
    a->active_rt_h = ch;
}

void wgpuSetScissor(void* ctx, const DongGpuScissorV2* scissor) {
    auto* a = static_cast<DongWgpuAdapterV2*>(ctx);
    if (!a || !a->in_render_pass || !a->active_pass) return;
    if (scissor) {
        const int64_t rt_w = static_cast<int64_t>(a->active_rt_w);
        const int64_t rt_h = static_cast<int64_t>(a->active_rt_h);
        const int64_t x0 = std::clamp<int64_t>(scissor->x, 0, rt_w);
        const int64_t y0 = std::clamp<int64_t>(scissor->y, 0, rt_h);
        const int64_t x1 = std::clamp<int64_t>(static_cast<int64_t>(scissor->x) + scissor->w, x0, rt_w);
        const int64_t y1 = std::clamp<int64_t>(static_cast<int64_t>(scissor->y) + scissor->h, y0, rt_h);
        const uint32_t sw = static_cast<uint32_t>(x1 - x0);
        const uint32_t sh = static_cast<uint32_t>(y1 - y0);
        // WebGPU setScissorRect requires width >= 1 && height >= 1; suppress draws cleanly when empty.
        if (sw == 0u || sh == 0u) {
            a->scissor_empty = true;
            return;
        }
        a->scissor_empty = false;
        a->procs.render_pass_set_scissor(a->active_pass, static_cast<uint32_t>(x0),
                                         static_cast<uint32_t>(y0), sw, sh);
    } else {
        a->scissor_empty = false;
        a->procs.render_pass_set_scissor(a->active_pass, 0u, 0u, a->active_rt_w, a->active_rt_h);
    }
}

void wgpuDrawInstanced(void* ctx, const DongGpuDrawDescV2* desc) {
    auto* a = static_cast<DongWgpuAdapterV2*>(ctx);
    if (!a || !a->in_render_pass || !a->active_pass || a->scissor_empty || !desc ||
        desc->binding_count > kMaxWgpuBindingsV2) {
        return;
    }
    auto pit = a->pipelines.find(desc->pipeline);
    if (pit == a->pipelines.end() || !pit->second.pipeline) return;

    DongWgpuBindGroupEntryV2 entries[kMaxWgpuBindingsV2]{};
    size_t count = 0u;
    for (size_t i = 0; i < desc->binding_count; ++i) {
        const auto& b = desc->bindings[i];
        DongWgpuBindGroupEntryV2 e{};
        e.binding = b.slot;
        if (b.kind == DONG_GPU_BINDING_KIND_CONSTANT_BUFFER ||
            b.kind == DONG_GPU_BINDING_KIND_BUFFER) {
            auto bit = a->buffers.find(b.handle);
            if (bit == a->buffers.end() || !bit->second.buffer) return;
            e.buffer = bit->second.buffer;
            e.offset = b.buffer_offset;
            e.size = (b.buffer_size > 0u) ? alignUpWgpu(b.buffer_size, 4u)
                                          : (bit->second.size - b.buffer_offset);
        } else if (b.kind == DONG_GPU_BINDING_KIND_TEXTURE) {
            if (b.handle == a->active_rt) return;
            auto tit = a->textures.find(b.handle);
            if (tit == a->textures.end() || !tit->second.view) return;
            e.texture_view = tit->second.view;
        } else if (b.kind == DONG_GPU_BINDING_KIND_SAMPLER) {
            auto sit = a->samplers.find(b.handle);
            if (sit == a->samplers.end() || !sit->second) return;
            e.sampler = sit->second;
        } else {
            continue;
        }
        entries[count++] = e;
    }

    DongWgpuBindGroup bg = a->procs.device_create_bind_group(a->device, pit->second.bgl, entries, count);
    if (!bg) return;

    if (a->bound_pipeline != pit->second.pipeline) {
        a->procs.render_pass_set_pipeline(a->active_pass, pit->second.pipeline);
        a->bound_pipeline = pit->second.pipeline;
    }
    a->procs.render_pass_set_bind_group(a->active_pass, 0u, bg);
    a->procs.render_pass_draw(a->active_pass, desc->vertex_count, desc->instance_count, 0u, desc->first_instance);
    a->procs.bind_group_release(bg);
}

void wgpuEndRenderPass(void* ctx) {
    auto* a = static_cast<DongWgpuAdapterV2*>(ctx);
    if (a) a->closeRenderPass();
}

uint64_t wgpuSubmitAndSignal(void* ctx) {
    auto* a = static_cast<DongWgpuAdapterV2*>(ctx);
    if (!a) return 0u;
    a->closeRenderPass();
    a->in_copy_pass = false;
    if (!a->active_encoder) {
        // queue.writeBuffer / writeTexture uploads execute on the queue timeline even without an encoder.
        const uint64_t serial = a->next_serial++;
        a->submitted_serial = serial;
        if (a->procs.query_completed_work_serial) {
            a->refreshCompletedSerial();
        } else {
            const uint64_t lagged = (serial > 1u) ? (serial - 1u) : 0u;
            if (lagged > a->completed_serial) a->completed_serial = lagged;
        }
        a->pumpDeferred(false);
        return serial;
    }
    DongWgpuCommandBuffer cmd = a->procs.encoder_finish(a->active_encoder);
    a->procs.command_encoder_release(a->active_encoder);
    a->active_encoder = nullptr;
    if (!cmd) return a->submitted_serial;

    a->procs.queue_submit(a->queue, cmd);
    a->procs.command_buffer_release(cmd);
    ++a->submit_count;

    const uint64_t serial = a->next_serial++;
    a->submitted_serial = serial;
    if (a->procs.query_completed_work_serial) {
        a->refreshCompletedSerial();
    } else {
        const uint64_t lagged = (serial > 1u) ? (serial - 1u) : 0u;
        if (lagged > a->completed_serial) a->completed_serial = lagged;
    }
    a->pumpDeferred(false);
    return serial;
}

uint64_t wgpuQueryCompletedFence(void* ctx) {
    auto* a = static_cast<DongWgpuAdapterV2*>(ctx);
    if (!a) return 0u;
    a->pumpDeferred(false);
    return a->completed_serial;
}

void wgpuWaitFence(void* ctx, uint64_t fence_value) {
    auto* a = static_cast<DongWgpuAdapterV2*>(ctx);
    if (!a || fence_value == 0u) return;
    if (a->procs.wait_work_serial) {
        a->procs.wait_work_serial(a->procs.user_data, a->queue, fence_value);
    }
    const uint64_t clamped = std::min(fence_value, a->submitted_serial);
    if (clamped > a->completed_serial) {
        a->completed_serial = clamped;
    }
    a->pumpDeferred(false);
}

DongBool wgpuAttachSurface(void* ctx, const DongGpuSurfaceDescV2* desc) {
    auto* a = static_cast<DongWgpuAdapterV2*>(ctx);
    if (!a || !desc || desc->struct_size < sizeof(DongGpuSurfaceDescV2) ||
        desc->kind != DONG_GPU_SURFACE_WEBGPU_CANVAS || !desc->handle_a ||
        !a->procs.surface_configure) {
        return DONG_FALSE;
    }
    a->surface = static_cast<DongWgpuSurface>(desc->handle_a);
    a->surface_w = desc->width > 0u ? desc->width : 1u;
    a->surface_h = desc->height > 0u ? desc->height : 1u;
    a->vsync = (desc->vsync != DONG_FALSE);
    return a->procs.surface_configure(a->procs.user_data, a->device, a->surface,
                                      DONG_WGPU_FORMAT_BGRA8_UNORM, a->surface_w, a->surface_h,
                                      a->vsync ? DONG_TRUE : DONG_FALSE);
}

DongBool wgpuResizeSurface(void* ctx, uint32_t width, uint32_t height, float dpi_scale) {
    (void)dpi_scale;
    auto* a = static_cast<DongWgpuAdapterV2*>(ctx);
    if (!a || !a->surface || !a->procs.surface_configure || width == 0u || height == 0u) {
        return DONG_FALSE;
    }
    a->surface_w = width;
    a->surface_h = height;
    return a->procs.surface_configure(a->procs.user_data, a->device, a->surface,
                                      DONG_WGPU_FORMAT_BGRA8_UNORM, width, height,
                                      a->vsync ? DONG_TRUE : DONG_FALSE);
}

void wgpuSetSurfaceVsync(void* ctx, DongBool enabled) {
    auto* a = static_cast<DongWgpuAdapterV2*>(ctx);
    if (!a) return;
    a->vsync = (enabled != DONG_FALSE);
    if (a->surface && a->procs.surface_configure && a->surface_w > 0u && a->surface_h > 0u) {
        (void)a->procs.surface_configure(a->procs.user_data, a->device, a->surface,
                                         DONG_WGPU_FORMAT_BGRA8_UNORM, a->surface_w, a->surface_h, enabled);
    }
}

DongBool wgpuPresentSurfaceTexture(void* ctx, DongGpuHandleV2 src_rgba_tex) {
    auto* a = static_cast<DongWgpuAdapterV2*>(ctx);
    if (!a || !a->surface || !a->procs.surface_acquire_view || !a->procs.surface_present) {
        return DONG_FALSE;
    }
    auto sit = a->textures.find(src_rgba_tex);
    if (sit == a->textures.end() || !sit->second.view) return DONG_FALSE;

    if (!a->present_pipe) {
        static const char kBlitWgsl[] =
            "struct VSOut { @builtin(position) pos: vec4<f32>, @location(0) uv: vec2<f32> };\n"
            "@vertex fn vsMain(@builtin(vertex_index) vid: u32) -> VSOut {\n"
            "  let u = select(0.0, 1.0, (vid & 1u) != 0u);\n"
            "  let v = select(0.0, 1.0, (vid & 2u) != 0u);\n"
            "  var o: VSOut;\n"
            "  o.pos = vec4<f32>(u * 2.0 - 1.0, 1.0 - v * 2.0, 0.0, 1.0);\n"
            "  o.uv = vec2<f32>(u, v);\n"
            "  return o;\n"
            "}\n"
            "@group(0) @binding(0) var srcTex: texture_2d<f32>;\n"
            "@group(0) @binding(1) var srcSamp: sampler;\n"
            "@fragment fn fsMain(in: VSOut) -> @location(0) vec4<f32> {\n"
            "  return textureSample(srcTex, srcSamp, in.uv);\n"
            "}\n";
        DongGpuShaderBindingDescV2 bdescs[2]{};
        bdescs[0].name = "srcTex";
        bdescs[0].kind = DONG_GPU_BINDING_KIND_TEXTURE;
        bdescs[0].slot = 0u;
        bdescs[0].stage_mask = DONG_GPU_STAGE_FRAGMENT_BIT;
        bdescs[1].name = "srcSamp";
        bdescs[1].kind = DONG_GPU_BINDING_KIND_SAMPLER;
        bdescs[1].slot = 1u;
        bdescs[1].stage_mask = DONG_GPU_STAGE_FRAGMENT_BIT;

        DongGpuPipelineDescV2 pdesc{};
        pdesc.name = "dong_wgpu_present";
        pdesc.vs_code = {reinterpret_cast<const uint8_t*>(kBlitWgsl), sizeof(kBlitWgsl) - 1u};
        pdesc.fs_code = {reinterpret_cast<const uint8_t*>(kBlitWgsl), sizeof(kBlitWgsl) - 1u};
        pdesc.vs_entry = "vsMain";
        pdesc.fs_entry = "fsMain";
        pdesc.bindings = bdescs;
        pdesc.binding_count = 2u;
        pdesc.blend_mode = DONG_GPU_BLEND_MODE_PREMUL_ALPHA;
        pdesc.color_format = DONG_GPU_TEXTURE_FORMAT_BGRA8_UNORM;
        pdesc.triangle_strip = DONG_TRUE;
        a->present_pipe = wgpuCreatePipeline(a, &pdesc);
        a->present_sampler = wgpuCreateSampler(a, DONG_GPU_SAMPLER_FILTER_LINEAR);
    }
    auto pit = a->pipelines.find(a->present_pipe);
    auto samp_it = a->samplers.find(a->present_sampler);
    if (pit == a->pipelines.end() || samp_it == a->samplers.end()) return DONG_FALSE;

    DongWgpuTexture surf_tex = nullptr;
    DongWgpuTextureView surf_view = a->procs.surface_acquire_view(a->procs.user_data, a->surface, &surf_tex);
    if (!surf_view) return DONG_FALSE;

    a->closeRenderPass();
    DongWgpuCommandEncoder enc = a->ensureEncoder();
    if (!enc) {
        a->procs.texture_view_release(surf_view);
        if (surf_tex && a->procs.texture_release) a->procs.texture_release(surf_tex);
        return DONG_FALSE;
    }
    static constexpr float kBlack[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    DongWgpuRenderPassEncoder pass = a->procs.encoder_begin_render_pass(enc, surf_view, kBlack, DONG_TRUE);
    if (pass) {
        DongWgpuBindGroupEntryV2 entries[2]{};
        entries[0].binding = 0u;
        entries[0].texture_view = sit->second.view;
        entries[1].binding = 1u;
        entries[1].sampler = samp_it->second;
        DongWgpuBindGroup bg = a->procs.device_create_bind_group(a->device, pit->second.bgl, entries, 2u);
        if (bg) {
            a->procs.render_pass_set_viewport(pass, 0.0f, 0.0f,
                                              static_cast<float>(a->surface_w),
                                              static_cast<float>(a->surface_h));
            a->procs.render_pass_set_scissor(pass, 0u, 0u, a->surface_w, a->surface_h);
            a->procs.render_pass_set_pipeline(pass, pit->second.pipeline);
            a->procs.render_pass_set_bind_group(pass, 0u, bg);
            a->procs.render_pass_draw(pass, 4u, 1u, 0u, 0u);
            a->procs.bind_group_release(bg);
        }
        a->procs.render_pass_end(pass);
        a->procs.render_pass_release(pass);
    }
    (void)wgpuSubmitAndSignal(a);
    const DongBool presented = a->procs.surface_present(a->procs.user_data, a->surface);
    a->procs.texture_view_release(surf_view);
    if (surf_tex) a->procs.texture_release(surf_tex);
    return presented;
}

void wgpuDetachSurface(void* ctx) {
    auto* a = static_cast<DongWgpuAdapterV2*>(ctx);
    if (!a) return;
    if (a->surface && a->procs.surface_unconfigure) {
        a->procs.surface_unconfigure(a->procs.user_data, a->surface);
    }
    a->surface = nullptr;
    a->surface_w = 0u;
    a->surface_h = 0u;
}

DongBool wgpuHasSurface(const void* ctx) {
    const auto* a = static_cast<const DongWgpuAdapterV2*>(ctx);
    return (a && a->surface != nullptr) ? DONG_TRUE : DONG_FALSE;
}

} // namespace

extern "C" {

DONG_API DongWgpuAdapterV2* dong_wgpu_adapter_v2_create(DongWgpuDevice device,
                                                        DongWgpuQueue queue,
                                                        const DongWgpuProcTableV2* procs) {
    if (!device || !queue || !procs || !wgpuProcsValid(*procs)) {
        return nullptr;
    }
    auto* a = new DongWgpuAdapterV2();
    a->device = device;
    a->queue = queue;
    a->procs = *procs;
    return a;
}

DONG_API void dong_wgpu_adapter_v2_destroy(DongWgpuAdapterV2* a) {
    if (!a) return;
    wgpuDetachSurface(a);
    a->closeRenderPass();
    if (a->active_encoder) {
        a->procs.command_encoder_release(a->active_encoder);
        a->active_encoder = nullptr;
    }
    if (a->procs.wait_work_serial && a->submitted_serial > a->completed_serial) {
        a->procs.wait_work_serial(a->procs.user_data, a->queue, a->submitted_serial);
    }
    a->completed_serial = a->submitted_serial;
    if (a->present_pipe) wgpuDestroyPipeline(a, a->present_pipe);
    if (a->present_sampler) wgpuDestroySampler(a, a->present_sampler);

    for (auto& [_, p] : a->pipelines) {
        if (p.pipeline) a->procs.render_pipeline_release(p.pipeline);
        if (p.layout) a->procs.pipeline_layout_release(p.layout);
        if (p.bgl) a->procs.bind_group_layout_release(p.bgl);
    }
    a->pipelines.clear();
    for (auto& [_, s] : a->samplers) {
        if (s) a->procs.sampler_release(s);
    }
    a->samplers.clear();
    for (auto& [_, t] : a->textures) {
        if (t.owns_view && t.view) a->procs.texture_view_release(t.view);
        if (!t.external_tex && t.texture) a->procs.texture_release(t.texture);
        if (t.release_cb) t.release_cb(t.release_user_data, t.external_native_handle);
    }
    a->textures.clear();
    for (auto& [_, b] : a->buffers) {
        if (b.buffer) a->procs.buffer_release(b.buffer);
    }
    a->buffers.clear();
    a->pumpDeferred(true);
    delete a;
}

DONG_API DongGpuOpsV2 dong_wgpu_adapter_v2_get_ops(DongWgpuAdapterV2* a) {
    DongGpuOpsV2 o{};
    if (!a) return o;
    o.user_data = a;
    o.create_buffer = wgpuCreateBuffer;
    o.destroy_buffer = wgpuDestroyBuffer;
    o.create_texture = wgpuCreateTexture;
    o.destroy_texture = wgpuDestroyTexture;
    o.create_sampler = wgpuCreateSampler;
    o.destroy_sampler = wgpuDestroySampler;
    o.create_pipeline = wgpuCreatePipeline;
    o.destroy_pipeline = wgpuDestroyPipeline;
    o.begin_copy_pass = wgpuBeginCopyPass;
    o.upload_buffer_region = wgpuUploadBufferRegion;
    o.upload_texture_subrect = wgpuUploadTextureSubrect;
    o.copy_texture_subrect = wgpuCopyTextureSubrect;
    o.end_copy_pass = wgpuEndCopyPass;
    o.begin_render_pass = wgpuBeginRenderPass;
    o.set_scissor = wgpuSetScissor;
    o.draw_instanced = wgpuDrawInstanced;
    o.end_render_pass = wgpuEndRenderPass;
    o.submit_and_signal = wgpuSubmitAndSignal;
    o.query_completed_fence = wgpuQueryCompletedFence;
    o.wait_fence = wgpuWaitFence;
    o.import_external_texture = wgpuImportExternalTexture;
    o.release_external_texture = wgpuReleaseExternalTexture;
    o.readback_texture_rgba8 = wgpuReadbackTextureRGBA8;
    return o;
}

DONG_API DongGpuSurfaceOpsV2 dong_wgpu_adapter_v2_get_surface_ops(DongWgpuAdapterV2* a) {
    DongGpuSurfaceOpsV2 s{};
    if (!a) return s;
    s.user_data = a;
    s.attach_surface = wgpuAttachSurface;
    s.resize_surface = wgpuResizeSurface;
    s.set_vsync = wgpuSetSurfaceVsync;
    s.present_texture = wgpuPresentSurfaceTexture;
    s.detach_surface = wgpuDetachSurface;
    s.has_surface = wgpuHasSurface;
    return s;
}

DONG_API uint64_t dong_wgpu_adapter_v2_submit_count(const DongWgpuAdapterV2* a) {
    return a ? a->submit_count : 0u;
}

} /* extern "C" */

namespace dong::gpu_backend::v2 {

WebGpuOpsV2::~WebGpuOpsV2() {
    shutdown();
}

bool WebGpuOpsV2::init(DongWgpuDevice device, DongWgpuQueue queue, const DongWgpuProcTableV2& procs) {
    shutdown();
    adapter_ = dong_wgpu_adapter_v2_create(device, queue, &procs);
    return adapter_ != nullptr;
}

void WebGpuOpsV2::shutdown() {
    if (adapter_) {
        dong_wgpu_adapter_v2_destroy(adapter_);
        adapter_ = nullptr;
    }
}

DongGpuOpsV2 WebGpuOpsV2::ops() noexcept {
    return dong_wgpu_adapter_v2_get_ops(adapter_);
}

DongGpuSurfaceOpsV2 WebGpuOpsV2::surfaceOps() noexcept {
    return dong_wgpu_adapter_v2_get_surface_ops(adapter_);
}

DongGpuHandleV2 WebGpuOpsV2::createOffscreenTarget(uint32_t width, uint32_t height,
                                                   DongGpuTextureFormatV2 format) {
    if (!adapter_) return DONG_INVALID_GPU_HANDLE_V2;
    DongGpuTextureDescV2 desc{};
    desc.width = width;
    desc.height = height;
    desc.format = format;
    desc.render_target = DONG_TRUE;
    desc.enable_mipmaps = DONG_FALSE;
    desc.debug_name = "dong_wgpu_offscreen_rt";
    return wgpuCreateTexture(adapter_, &desc);
}

void WebGpuOpsV2::destroyOffscreenTarget(DongGpuHandleV2 handle) {
    if (adapter_) wgpuDestroyTexture(adapter_, handle);
}

WebGpuOpsV2LiveCounts WebGpuOpsV2::liveCounts() const noexcept {
    WebGpuOpsV2LiveCounts c{};
    if (!adapter_) return c;
    c.buffers = adapter_->buffers.size();
    c.textures = adapter_->textures.size();
    c.samplers = adapter_->samplers.size();
    c.pipelines = adapter_->pipelines.size();
    c.deferred_buffers = adapter_->deferred_buffers.size();
    c.deferred_textures = adapter_->deferred_textures.size();
    c.queue_submits = adapter_->submit_count;
    return c;
}

uint64_t WebGpuOpsV2::queueSubmitCount() const noexcept {
    return dong_wgpu_adapter_v2_submit_count(adapter_);
}

} // namespace dong::gpu_backend::v2
