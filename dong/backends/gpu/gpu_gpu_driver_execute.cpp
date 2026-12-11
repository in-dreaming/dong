#include "gpu_gpu_driver.hpp"
#include "gpu_gpu_driver_ui_graph.hpp"
#include "gpu_shader_bindings.hpp"

#include "../../src/core/dong_context.hpp"
#include "../../src/core/global_shared.hpp"
#include "../../src/core/log.h"
#include "../../src/render/gpu_ir.hpp"
#include "../../src/render/glyph_atlas.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_set>

#include "dong_image_atlas.h"

#ifdef DONG_HAS_IN_DREAMING_GPU
#include "gpu/gpu.h"
#include "gpu/rendergraph/gpu_render_graph.h"
#include "gpu/platform/gpu_surface.h"
#endif

namespace dong::gpu_backend {

#ifdef DONG_HAS_IN_DREAMING_GPU
void GpuGPUDriverImpl::queryFramebufferSize(uint32_t& out_w, uint32_t& out_h) const {
    out_w = 1;
    out_h = 1;
    if (offscreen_.active) {
        out_w = offscreen_.width ? offscreen_.width : 1;
        out_h = offscreen_.height ? offscreen_.height : 1;
        return;
    }
    if (gpu_window_) {
        GpuWindow window = static_cast<GpuWindow>(gpu_window_);
        out_w = gpuWindowGetWidthInPixels(window);
        out_h = gpuWindowGetHeightInPixels(window);
    } else if (gpu_surface_) {
        GpuSurface surf = static_cast<GpuSurface>(gpu_surface_);
        out_w = gpuSurfaceGetWidth(surf);
        out_h = gpuSurfaceGetHeight(surf);
    }
    if (out_w == 0) {
        out_w = 1;
    }
    if (out_h == 0) {
        out_h = 1;
    }
}

void GpuGPUDriverImpl::syncSurfaceToWindow() {
    if (!gpu_surface_ || !gpu_window_ || offscreen_.active) {
        return;
    }
    GpuWindow window = static_cast<GpuWindow>(gpu_window_);
    GpuSurface surf = static_cast<GpuSurface>(gpu_surface_);
    const uint32_t pw = gpuWindowGetWidthInPixels(window);
    const uint32_t ph = gpuWindowGetHeightInPixels(window);
    if (pw == 0 || ph == 0) {
        return;
    }
    if (pw == gpuSurfaceGetWidth(surf) && ph == gpuSurfaceGetHeight(surf)) {
        return;
    }
    if (gpu_queue_) {
        gpuQueueWaitOnHost(static_cast<GpuCommandQueue>(gpu_queue_));
    }
    gpuSurfaceConfigure(surf, pw, ph, swapchain_format_, true);
}

void GpuGPUDriverImpl::destroyExternalImageSlot(ExternalImageGpu& slot) {
    if (slot.texture) {
        resources_.destroyTexture(slot.texture);
        slot.texture = nullptr;
    }
    if (slot.tex_y) {
        resources_.destroyTexture(slot.tex_y);
        slot.tex_y = nullptr;
    }
    if (slot.tex_u) {
        resources_.destroyTexture(slot.tex_u);
        slot.tex_u = nullptr;
    }
    if (slot.tex_v) {
        resources_.destroyTexture(slot.tex_v);
        slot.tex_v = nullptr;
    }
    slot.is_yuv = false;
    slot.width = 0;
    slot.height = 0;
}

const ExternalImageGpu* GpuGPUDriverImpl::findExternalImage(const std::string& key) const {
    auto it = external_images_.find(key);
    return it != external_images_.end() ? &it->second : nullptr;
}

render::GlyphAtlas* GpuGPUDriverImpl::glyphAtlasForFontSize(float font_size) {
    // Wave 2: Prefer explicit per-context DongContext shared GlyphAtlas when attached to this driver.
    if (auto ctx = dong::DongContext::findForDriver(&api_driver_); ctx && ctx->isGlyphAtlasInitialized()) {
        if (!glyph_atlas_tiers_.empty()) {
            glyph_atlas_tiers_.clear();
        }
        if (auto* tier = ctx->getGlyphAtlasTierForFontSize(font_size)) {
            return tier->atlas.get();
        }
    }

    // G6 fallback: Prefer process-wide GlobalShared GlyphAtlas whenever initialized.
    if (dong::GlobalShared::isInitialized()) {
        auto* global_shared = dong::GlobalShared::instance();
        if (global_shared) {
            if (!use_global_shared_glyph_atlas_) {
                use_global_shared_glyph_atlas_ = true;
                global_shared->addRef();
                glyph_atlas_tiers_.clear();
                DONG_LOG_INFO("GpuGPUDriver: attached to GlobalShared GlyphAtlas");
            }
            if (auto* tier = global_shared->getGlyphAtlasTierForFontSize(font_size)) {
                return tier->atlas.get();
            }
        }
    }

    // Lazily create only the needed local tier on first use when no shared atlas is active.
    static const uint32_t kGlyphTiers[] = {32, 48, 64, 96, 128};
    uint32_t best_tier = 64;
    float best_diff = 1e9f;
    for (uint32_t tier : kGlyphTiers) {
        const float diff = std::fabs(static_cast<float>(tier) - font_size);
        if (diff < best_diff) {
            best_diff = diff;
            best_tier = tier;
        }
    }

    for (auto& atlas : glyph_atlas_tiers_) {
        if (atlas->getGlyphBitmapSize() == best_tier) {
            return atlas.get();
        }
    }

    auto atlas = std::make_unique<render::GlyphAtlas>(&api_driver_);
    if (atlas->initialize(2048, 2048, best_tier, 8.0f)) {
        render::GlyphAtlas* ptr = atlas.get();
        glyph_atlas_tiers_.push_back(std::move(atlas));
        return ptr;
    }
    return glyph_atlas_tiers_.empty() ? nullptr : glyph_atlas_tiers_.front().get();
}

render::slug::SlugFontCache* GpuGPUDriverImpl::activeSlugFontCache() {
    if (auto ctx = dong::DongContext::findForDriver(&api_driver_)) {
        if (auto* shared_cache = ctx->slugFontCache()) {
            return shared_cache;
        }
    }
    return slug_font_cache_.get();
}

void GpuGPUDriverImpl::reapRetiredGpuResources() {
    constexpr uint64_t kRetireDelayFrames = 8;
    auto reapBuffers = [&](std::vector<RetiredBuffer>& list) {
        auto it = list.begin();
        while (it != list.end()) {
            if (execute_counter_ >= it->retired_at_execute + kRetireDelayFrames) {
                resources_.destroyBuffer(it->buffer);
                it = list.erase(it);
            } else {
                ++it;
            }
        }
    };
    reapBuffers(retired_uber_instance_buffers_);
    reapBuffers(retired_slug_vertex_buffers_);

    auto it = retired_slug_textures_.begin();
    while (it != retired_slug_textures_.end()) {
        if (execute_counter_ >= it->retired_at_execute + kRetireDelayFrames) {
            resources_.destroyTexture(it->texture);
            it = retired_slug_textures_.erase(it);
        } else {
            ++it;
        }
    }
}

bool GpuGPUDriverImpl::ensureImageInAtlas(const std::string& src, ImageAtlasEntryGpu& out_entry) {
    if (!image_atlas_ || src.empty()) {
        return false;
    }
    auto it = image_atlas_entries_.find(src);
    if (it != image_atlas_entries_.end()) {
        out_entry = it->second;
        return true;
    }

    std::vector<uint8_t> pixels;
    uint32_t width = 0;
    uint32_t height = 0;
    if (!image_resource_manager_.getImagePixelsRGBA(src, pixels, width, height)) {
        DONG_LOG_ERROR("GpuGPUDriver: ensureImageInAtlas failed to get pixels for '%s'", src.c_str());
        return false;
    }
    if (width == 0 || height == 0 || pixels.empty()) {
        return false;
    }

    const uint32_t atlas_w = image_atlas_->config.width;
    const uint32_t atlas_h = image_atlas_->config.height;
    if (atlas_w == 0 || atlas_h == 0) {
        return false;
    }
    if (width > atlas_w || height > atlas_h) {
        const uint32_t src_w = width;
        const uint32_t src_h = height;
        uint32_t new_w = width;
        uint32_t new_h = height;
        if (new_w > atlas_w) {
            new_h = static_cast<uint32_t>((static_cast<uint64_t>(new_h) * atlas_w) / new_w);
            new_w = atlas_w;
        }
        if (new_h > atlas_h) {
            new_w = static_cast<uint32_t>((static_cast<uint64_t>(new_w) * atlas_h) / new_h);
            new_h = atlas_h;
        }
        new_w = std::clamp<uint32_t>(new_w, 1u, atlas_w);
        new_h = std::clamp<uint32_t>(new_h, 1u, atlas_h);

        DONG_LOG_INFO("GpuGPUDriver: ensureImageInAtlas downscaling '%s' from %ux%u to %ux%u to fit atlas",
                      src.c_str(), src_w, src_h, new_w, new_h);

        std::vector<uint8_t> scaled(static_cast<size_t>(new_w) * new_h * 4);
        for (uint32_t y = 0; y < new_h; ++y) {
            const uint32_t sy = static_cast<uint32_t>((static_cast<uint64_t>(y) * src_h) / new_h);
            for (uint32_t x = 0; x < new_w; ++x) {
                const uint32_t sx = static_cast<uint32_t>((static_cast<uint64_t>(x) * src_w) / new_w);
                const size_t src_idx = (static_cast<size_t>(sy) * src_w + sx) * 4;
                const size_t dst_idx = (static_cast<size_t>(y) * new_w + x) * 4;
                scaled[dst_idx + 0] = pixels[src_idx + 0];
                scaled[dst_idx + 1] = pixels[src_idx + 1];
                scaled[dst_idx + 2] = pixels[src_idx + 2];
                scaled[dst_idx + 3] = pixels[src_idx + 3];
            }
        }
        pixels = std::move(scaled);
        width = new_w;
        height = new_h;
    }

    DongAtlasEntry entry{};
    DongAtlasResult alloc_result = dong_atlas_alloc(image_atlas_, width, height, &entry);
    if (alloc_result != DONG_ATLAS_OK) {
        DONG_LOG_ERROR("GpuGPUDriver: ensureImageInAtlas atlas allocation failed for '%s' (%ux%u), error=%d",
                       src.c_str(), width, height, (int)alloc_result);
        return false;
    }
    DongAtlasResult upload_result = dong_atlas_upload(image_atlas_, &entry, pixels.data(), pixels.size());
    if (upload_result != DONG_ATLAS_OK) {
        DONG_LOG_ERROR("GpuGPUDriver: ensureImageInAtlas atlas upload failed for '%s', error=%d",
                       src.c_str(), (int)upload_result);
        return false;
    }

    ImageAtlasEntryGpu cached{};
    cached.entry = entry;
    cached.width = width;
    cached.height = height;
    image_atlas_entries_[src] = cached;
    out_entry = cached;
    return true;
}

const ResolvedFrameImage* GpuGPUDriverImpl::resolveFrameImage(const render::GPUCommandList& list,
                                                              render::ImageId image_id) {
    if (image_id == render::kInvalidImageId || image_id >= list.image_table.size()) {
        return nullptr;
    }
    if (prepared_command_list_ != &list || frame_images_.size() != list.image_table.size()) {
        frame_images_.assign(list.image_table.size(), ResolvedFrameImage{});
        prepared_command_list_ = &list;
    }

    ResolvedFrameImage& slot = frame_images_[image_id];
    if (!slot.resolved) {
        slot.resolved = true;
        const std::string& src = list.image_table[image_id];
        if (!src.empty()) {
            if (src.rfind("video://", 0) == 0) {
                slot.is_external = true;
                slot.external = findExternalImage(src);
                slot.ready = (slot.external != nullptr);
            } else {
                slot.is_external = false;
                if (ensureImageInAtlas(src, slot.atlas_entry)) {
                    slot.atlas_texture = static_cast<DongGPUTexture>(
                        dong_atlas_get_texture(image_atlas_, slot.atlas_entry.entry.atlas_page));
                    slot.ready = (slot.atlas_texture != nullptr);
                }
            }
        }
    }
    return slot.ready ? &slot : nullptr;
}

bool GpuGPUDriverImpl::updateExternalImageRGBA(const std::string& key, const uint8_t* rgba, uint32_t width,
                                               uint32_t height, uint32_t stride_bytes) {
    if (!rgba || width == 0 || height == 0) {
        return false;
    }
    auto& slot = external_images_[key];
    if (slot.is_yuv || !slot.texture || slot.width != width || slot.height != height) {
        destroyExternalImageSlot(slot);
        DongGPUTextureDesc desc{};
        desc.width = width;
        desc.height = height;
        desc.format = DONG_GPU_TEXTURE_FORMAT_RGBA8_UNORM;
        desc.usage = DONG_GPU_TEXTURE_USAGE_SAMPLER | DONG_GPU_TEXTURE_USAGE_TRANSFER_DST;
        desc.mip_levels = 1;
        desc.debug_name = "external_rgba";
        slot.texture = resources_.createTexture(&desc);
        slot.is_yuv = false;
        slot.width = width;
        slot.height = height;
    }
    if (!slot.texture) {
        return false;
    }
    return resources_.uploadTextureSubrect(slot.texture, rgba, 0, 0, width, height, stride_bytes, nullptr) == 0;
}

bool GpuGPUDriverImpl::updateExternalImageYUV420P(const std::string& key, const uint8_t* plane_y, uint32_t stride_y,
                                                  const uint8_t* plane_u, uint32_t stride_u, const uint8_t* plane_v,
                                                  uint32_t stride_v, uint32_t width, uint32_t height) {
    if (!plane_y || !plane_u || !plane_v || width == 0 || height == 0) {
        return false;
    }

    // G6: Upload 3 separate R8_UNORM planes directly to the GPU and convert in video_yuv.slang.
    const uint32_t uv_w = std::max<uint32_t>(1, (width + 1) / 2);
    const uint32_t uv_h = std::max<uint32_t>(1, (height + 1) / 2);

    auto& slot = external_images_[key];
    if (!slot.is_yuv || !slot.tex_y || !slot.tex_u || !slot.tex_v ||
        slot.width != width || slot.height != height) {
        destroyExternalImageSlot(slot);

        DongGPUTextureDesc y_desc{};
        y_desc.width = width;
        y_desc.height = height;
        y_desc.format = DONG_GPU_TEXTURE_FORMAT_R8_UNORM;
        y_desc.usage = DONG_GPU_TEXTURE_USAGE_SAMPLER | DONG_GPU_TEXTURE_USAGE_TRANSFER_DST;
        y_desc.mip_levels = 1;
        y_desc.debug_name = "external_yuv_y";

        DongGPUTextureDesc uv_desc = y_desc;
        uv_desc.width = uv_w;
        uv_desc.height = uv_h;
        uv_desc.debug_name = "external_yuv_u";

        slot.tex_y = resources_.createTexture(&y_desc);
        slot.tex_u = resources_.createTexture(&uv_desc);
        uv_desc.debug_name = "external_yuv_v";
        slot.tex_v = resources_.createTexture(&uv_desc);
        if (!slot.tex_y || !slot.tex_u || !slot.tex_v) {
            destroyExternalImageSlot(slot);
            return false;
        }
        slot.is_yuv = true;
        slot.width = width;
        slot.height = height;
    }

    const int ok_y = resources_.uploadTextureSubrect(slot.tex_y, plane_y, 0, 0, width, height,
                                                     stride_y ? stride_y : width, nullptr);
    const int ok_u = resources_.uploadTextureSubrect(slot.tex_u, plane_u, 0, 0, uv_w, uv_h,
                                                     stride_u ? stride_u : uv_w, nullptr);
    const int ok_v = resources_.uploadTextureSubrect(slot.tex_v, plane_v, 0, 0, uv_w, uv_h,
                                                     stride_v ? stride_v : uv_w, nullptr);
    return ok_y == 0 && ok_u == 0 && ok_v == 0;
}

bool GpuGPUDriverImpl::uploadUberInstancePool(const render::GPUCommandList& list) {
    if (list.uber_instance_pool.empty()) {
        return true;
    }
    if (!pipelines().pipeline(GpuPipelineKind::UberQuadInstanced)) {
        return false;
    }

    const uint32_t needed_bytes = static_cast<uint32_t>(
        list.uber_instance_pool.size() * sizeof(render::UberQuadInstance));
    if (!uber_instance_buffer_ || uber_instance_buffer_capacity_ < needed_bytes) {
        uint32_t new_capacity = std::max(needed_bytes, uber_instance_buffer_capacity_ * 2u);
        new_capacity = std::max(new_capacity, 64u * 1024u);

        DongGPUBufferDesc desc{};
        desc.size = new_capacity;
        desc.usage = DONG_GPU_BUFFER_USAGE_VERTEX | DONG_GPU_BUFFER_USAGE_TRANSFER_DST;
        desc.debug_name = "uber_quad_instances";
        DongGPUBuffer new_buf = resources_.createBuffer(&desc);
        if (!new_buf) {
            DONG_LOG_ERROR("GpuGPUDriver: failed to grow UberQuad instance buffer to %u bytes", new_capacity);
            return false;
        }
        if (uber_instance_buffer_) {
            retired_uber_instance_buffers_.push_back(RetiredBuffer{uber_instance_buffer_, execute_counter_});
        }
        uber_instance_buffer_ = new_buf;
        uber_instance_buffer_capacity_ = new_capacity;
    }

    return resources_.uploadBuffer(uber_instance_buffer_, list.uber_instance_pool.data(), needed_bytes, 0) == 0;
}

size_t GpuGPUDriverImpl::acquireLayerPoolSlot(uint64_t layer_id, uint32_t width, uint32_t height,
                                              uint32_t max_tex_size, bool want_cache_reuse,
                                              bool& out_reused_cache) {
    out_reused_cache = false;
    const uint32_t safe_max = std::max<uint32_t>(1u, max_tex_size);
    const uint32_t req_w = std::clamp<uint32_t>(width, 1u, safe_max);
    const uint32_t req_h = std::clamp<uint32_t>(height, 1u, safe_max);

    auto quantize64 = [&](uint32_t v) -> uint32_t {
        const uint32_t q = ((v + 63u) / 64u) * 64u;
        return std::min<uint32_t>(q, safe_max);
    };
    const uint32_t alloc_w = quantize64(req_w);
    const uint32_t alloc_h = quantize64(req_h);
    const uint32_t max_bucket_w = std::max(alloc_w, req_w + req_w / 2u);
    const uint32_t max_bucket_h = std::max(alloc_h, req_h + req_h / 2u);

    auto fitsBucket = [&](const PooledLayerTexture& slot) -> bool {
        return slot.width >= req_w && slot.height >= req_h &&
               slot.width <= max_bucket_w && slot.height <= max_bucket_h;
    };

    // 1. Exact cached layer reuse when clean & matching rendered content dimensions.
    if (want_cache_reuse && layer_id != 0) {
        for (size_t i = 0; i < layer_texture_pool_.size(); ++i) {
            auto& slot = layer_texture_pool_[i];
            if (!slot.in_use_this_frame && slot.texture && slot.cache_valid &&
                slot.cached_layer_id == layer_id &&
                slot.cached_content_w == req_w && slot.cached_content_h == req_h &&
                slot.width >= req_w && slot.height >= req_h) {
                slot.in_use_this_frame = true;
                slot.last_used_frame = frame_index_;
                out_reused_cache = true;
                return i;
            }
        }
    }

    // 2. Reuse the same layer_id's existing slot (now dirty) if it fits the size bucket.
    if (layer_id != 0) {
        for (size_t i = 0; i < layer_texture_pool_.size(); ++i) {
            auto& slot = layer_texture_pool_[i];
            if (!slot.in_use_this_frame && slot.texture &&
                slot.cached_layer_id == layer_id && fitsBucket(slot)) {
                slot.in_use_this_frame = true;
                slot.cached_content_w = req_w;
                slot.cached_content_h = req_h;
                slot.cache_valid = false;
                slot.last_used_frame = frame_index_;
                return i;
            }
        }
    }

    // 3. Reuse any free bucket-fitting slot (preferring uncached, smallest area, then oldest).
    size_t best_free = static_cast<size_t>(-1);
    for (size_t i = 0; i < layer_texture_pool_.size(); ++i) {
        auto& slot = layer_texture_pool_[i];
        if (!slot.in_use_this_frame && slot.texture && fitsBucket(slot)) {
            if (best_free == static_cast<size_t>(-1)) {
                best_free = i;
            } else {
                const auto& cur_best = layer_texture_pool_[best_free];
                const uint64_t slot_area = static_cast<uint64_t>(slot.width) * slot.height;
                const uint64_t best_area = static_cast<uint64_t>(cur_best.width) * cur_best.height;
                if (!slot.cache_valid && cur_best.cache_valid) {
                    best_free = i;
                } else if (slot.cache_valid == cur_best.cache_valid &&
                           (slot_area < best_area ||
                            (slot_area == best_area && slot.last_used_frame < cur_best.last_used_frame))) {
                    best_free = i;
                }
            }
        }
    }
    if (best_free != static_cast<size_t>(-1)) {
        auto& slot = layer_texture_pool_[best_free];
        slot.in_use_this_frame = true;
        slot.cached_layer_id = layer_id;
        slot.cached_content_w = req_w;
        slot.cached_content_h = req_h;
        slot.cache_valid = false;
        slot.last_used_frame = frame_index_;
        return best_free;
    }

    // 4. Allocate a new 64px-quantized pooled render target texture.
    DongGPUTextureDesc desc{};
    desc.width = alloc_w;
    desc.height = alloc_h;
    desc.format = DONG_GPU_TEXTURE_FORMAT_RGBA8_UNORM;
    desc.usage = DONG_GPU_TEXTURE_USAGE_COLOR_TARGET | DONG_GPU_TEXTURE_USAGE_SAMPLER;
    desc.mip_levels = 1;
    desc.debug_name = "isolated_layer_rt";
    DongGPUTexture tex = resources_.createTexture(&desc);
    if (!tex) {
        return static_cast<size_t>(-1);
    }

    PooledLayerTexture entry{};
    entry.texture = tex;
    entry.width = alloc_w;
    entry.height = alloc_h;
    entry.cached_content_w = req_w;
    entry.cached_content_h = req_h;
    entry.cached_layer_id = layer_id;
    entry.cache_valid = false;
    entry.in_use_this_frame = true;
    entry.last_used_frame = frame_index_;
    entry.resource_state = GPU_RESOURCE_STATE_COMMON;
    layer_texture_pool_.push_back(entry);
    return layer_texture_pool_.size() - 1;
}

void GpuGPUDriverImpl::pruneLayerTexturePool() {
    constexpr size_t kMaxPoolSize = 32;
    constexpr uint64_t kStaleFrames = 120;
    constexpr uint64_t kMinRetireFrames = 8;

    // Always reclaim expired layer RTs that have been idle for > kStaleFrames.
    auto it = layer_texture_pool_.begin();
    while (it != layer_texture_pool_.end()) {
        if (!it->in_use_this_frame && frame_index_ > it->last_used_frame + kStaleFrames) {
            if (it->texture) {
                resources_.destroyTexture(it->texture);
            }
            it = layer_texture_pool_.erase(it);
        } else {
            ++it;
        }
    }

    // If still above pool cap, evict oldest idle slots past the GPU retire delay.
    while (layer_texture_pool_.size() > kMaxPoolSize) {
        size_t oldest_idx = static_cast<size_t>(-1);
        for (size_t i = 0; i < layer_texture_pool_.size(); ++i) {
            const auto& slot = layer_texture_pool_[i];
            if (!slot.in_use_this_frame && frame_index_ >= slot.last_used_frame + kMinRetireFrames) {
                if (oldest_idx == static_cast<size_t>(-1) ||
                    slot.last_used_frame < layer_texture_pool_[oldest_idx].last_used_frame) {
                    oldest_idx = i;
                }
            }
        }
        if (oldest_idx == static_cast<size_t>(-1)) {
            break;
        }
        if (layer_texture_pool_[oldest_idx].texture) {
            resources_.destroyTexture(layer_texture_pool_[oldest_idx].texture);
        }
        layer_texture_pool_.erase(layer_texture_pool_.begin() + static_cast<ptrdiff_t>(oldest_idx));
    }
}

void GpuGPUDriverImpl::registerIsolatedLayerPasses(GpuGraph graph, const render::GPUCommandList& list,
                                                   std::vector<GpuGraphResource>& out_top_level_reads) {
    out_top_level_reads.clear();
    active_frame_layers_.clear();
    active_layer_by_begin_cmd_.clear();
    active_layer_payloads_.clear();

    for (auto& slot : layer_texture_pool_) {
        slot.in_use_this_frame = false;
    }

    // 1. Parse balanced BeginIsolatedLayer / EndIsolatedLayer spans into a layer tree.
    std::vector<size_t> open_stack;
    std::vector<size_t> top_level_indices;

    for (size_t i = 0; i < list.commands.size(); ++i) {
        const auto& cmd = list.commands[i];
        if (cmd.type == render::GPUCommandType::BeginIsolatedLayer) {
            IsolatedLayerPlan plan{};
            plan.begin_cmd_idx = i;
            plan.end_cmd_idx = i;
            plan.parent_index = open_stack.empty() ? -1 : static_cast<int>(open_stack.back());
            if (cmd.payload_offset != render::FrameArena::kInvalidOffset) {
                const auto& layer = list.payload<render::LayerPayload>(cmd);
                plan.bounds = layer.bounds;
                plan.opacity = layer.opacity;
                std::memcpy(plan.transform, layer.transform, sizeof(plan.transform));
                plan.layer_id = layer.layer_id;
                plan.dirty = (layer.layer_dirty != 0);
            }

            const size_t idx = active_frame_layers_.size();
            active_frame_layers_.push_back(std::move(plan));
            if (open_stack.empty()) {
                top_level_indices.push_back(idx);
            } else {
                active_frame_layers_[open_stack.back()].direct_children.push_back(idx);
            }
            open_stack.push_back(idx);
        } else if (cmd.type == render::GPUCommandType::EndIsolatedLayer) {
            if (!open_stack.empty()) {
                const size_t idx = open_stack.back();
                active_frame_layers_[idx].end_cmd_idx = i;
                open_stack.pop_back();
            }
        }
    }

    if (active_frame_layers_.empty()) {
        pruneLayerTexturePool();
        return;
    }

    uint32_t max_tex_size = 8192;
    resources_.getCapabilities(&max_tex_size);

    // 2. Acquire pooled textures and register GpuGraph passes in post-order (children before parents).
    // Reverse iteration over pre-order `active_frame_layers_` visits every child strictly before its parent.
    for (size_t rev = active_frame_layers_.size(); rev > 0; --rev) {
        const size_t idx = rev - 1;
        auto& plan = active_frame_layers_[idx];
        if (plan.end_cmd_idx <= plan.begin_cmd_idx) {
            continue;
        }
        if (plan.bounds.width <= 0.0f || plan.bounds.height <= 0.0f) {
            continue;
        }

        const uint32_t tex_w = std::clamp(static_cast<uint32_t>(std::ceil(plan.bounds.width)), 1u, max_tex_size);
        const uint32_t tex_h = std::clamp(static_cast<uint32_t>(std::ceil(plan.bounds.height)), 1u, max_tex_size);

        bool child_dirty = false;
        for (size_t child_idx : plan.direct_children) {
            const auto& child = active_frame_layers_[child_idx];
            if (!child.valid_offscreen || !child.reused_cache) {
                child_dirty = true;
                break;
            }
        }

        // Painter clears layout-dirty before paint, so `layer_dirty` alone cannot detect paint-only
        // changes inside a layer. Cross-frame reuse stays opt-in via DONG_LAYER_CACHE=1 (same gate as
        // painter.cpp); default re-rasterizes every isolated layer every frame.
        static const bool kLayerCacheEnabled = []() {
            const char* v = std::getenv("DONG_LAYER_CACHE");
            return v && v[0] == '1';
        }();
        const bool want_cache_reuse = kLayerCacheEnabled && !plan.dirty && !child_dirty;
        bool reused_cache = false;
        const size_t slot_idx =
            acquireLayerPoolSlot(plan.layer_id, tex_w, tex_h, max_tex_size, want_cache_reuse, reused_cache);
        if (slot_idx == static_cast<size_t>(-1)) {
            continue;
        }

        auto& slot = layer_texture_pool_[slot_idx];
        plan.pool_slot = slot_idx;
        plan.texture = slot.texture;
        plan.tex_width = tex_w;
        plan.tex_height = tex_h;
        plan.alloc_width = slot.width;
        plan.alloc_height = slot.height;
        plan.reused_cache = reused_cache;
        plan.valid_offscreen = true;

        const GpuTextureHandle tex_handle = resources_.gpuTextureHandle(plan.texture);
        plan.graph_res = gpuGraphImportTextureEx(
            graph, tex_handle, slot.resource_state, GPU_RESOURCE_STATE_SHADER_RESOURCE, "Dong.LayerRT");
        if (plan.graph_res == GPU_GRAPH_NULL_RESOURCE) {
            plan.valid_offscreen = false;
            continue;
        }
        // After this graph executes, finalState guarantees the texture ends in SHADER_RESOURCE.
        slot.resource_state = GPU_RESOURCE_STATE_SHADER_RESOURCE;

        if (!plan.reused_cache) {
            GpuGraphPass layer_pass = gpuGraphAddRenderPass(graph, "Dong.LayerRaster");
            GpuGraphColorAttachment ca{};
            ca.resource = plan.graph_res;
            ca.loadOp = GPU_LOAD_OP_CLEAR;
            ca.storeOp = GPU_STORE_OP_STORE;
            ca.clearColor[0] = 0.0f;
            ca.clearColor[1] = 0.0f;
            ca.clearColor[2] = 0.0f;
            ca.clearColor[3] = 0.0f;
            gpuGraphPassSetColorAttachments(layer_pass, 1, &ca);

            for (size_t child_idx : plan.direct_children) {
                const auto& child = active_frame_layers_[child_idx];
                if (child.valid_offscreen && child.graph_res != GPU_GRAPH_NULL_RESOURCE) {
                    gpuGraphPassRead(layer_pass, child.graph_res);
                }
            }

            active_layer_payloads_.push_back(IsolatedLayerPassPayload{this, &list, idx});
            IsolatedLayerPassPayload* payload_ptr = &active_layer_payloads_.back();
            gpuGraphPassSetCallback(
                layer_pass,
                [](GpuGraphPassContext* pass_ctx, void* user_data) {
                    const auto* p = static_cast<const IsolatedLayerPassPayload*>(user_data);
                    if (p && p->impl && p->list) {
                        p->impl->executeIsolatedLayerPass(pass_ctx, p->list, p->plan_index);
                    }
                },
                payload_ptr);
        }
    }

    for (const auto& plan : active_frame_layers_) {
        if (plan.valid_offscreen) {
            active_layer_by_begin_cmd_[plan.begin_cmd_idx] = &plan;
        }
    }

    for (size_t top_idx : top_level_indices) {
        const auto& top = active_frame_layers_[top_idx];
        if (top.valid_offscreen && top.graph_res != GPU_GRAPH_NULL_RESOURCE) {
            out_top_level_reads.push_back(top.graph_res);
        }
    }
}

void GpuGPUDriverImpl::executeIsolatedLayerPass(GpuGraphPassContext* ctx, const render::GPUCommandList* list,
                                                size_t plan_index) {
    if (!ctx || !ctx->renderPass || !list || plan_index >= active_frame_layers_.size()) {
        return;
    }
    const auto& plan = active_frame_layers_[plan_index];
    if (!plan.valid_offscreen || plan.end_cmd_idx <= plan.begin_cmd_idx) {
        return;
    }

    GpuExecuteContext exec{};
    exec.pass = ctx->renderPass;
    exec.device = static_cast<GpuDevice>(gpu_device_);
    exec.viewport_w = plan.tex_width;
    exec.viewport_h = plan.tex_height;
    // Translate parent layout coordinates into this offscreen texture's local [0..tex_w, 0..tex_h] space.
    exec.transform[0] = 1.0f;
    exec.transform[1] = 0.0f;
    exec.transform[2] = -plan.bounds.x;
    exec.transform[3] = 0.0f;
    exec.transform[4] = 1.0f;
    exec.transform[5] = -plan.bounds.y;
    exec.layer_opacity = 1.0f;
    exec.planned_layers = &active_layer_by_begin_cmd_;

    execute_dispatcher_->dispatchRange(*this, exec, *list, plan.begin_cmd_idx + 1, plan.end_cmd_idx);

    if (plan.layer_id != 0 && plan.texture) {
        for (auto& slot : layer_texture_pool_) {
            if (slot.texture == plan.texture) {
                slot.cache_valid = true;
                break;
            }
        }
    }
}

bool GpuGPUDriverImpl::ensureIntermediateTexture(uint32_t width, uint32_t height) {
    if (width == 0) {
        width = 1;
    }
    if (height == 0) {
        height = 1;
    }
    if (intermediate_texture_ && intermediate_width_ == width && intermediate_height_ == height) {
        return true;
    }
    if (intermediate_texture_) {
        resources_.destroyTexture(intermediate_texture_);
        intermediate_texture_ = nullptr;
    }

    DongGPUTextureDesc desc{};
    desc.width = width;
    desc.height = height;
    desc.format = DONG_GPU_TEXTURE_FORMAT_RGBA8_UNORM;
    desc.usage = DONG_GPU_TEXTURE_USAGE_COLOR_TARGET | DONG_GPU_TEXTURE_USAGE_SAMPLER |
                 DONG_GPU_TEXTURE_USAGE_TRANSFER_SRC;
    desc.mip_levels = 1;
    desc.debug_name = "window_intermediate";
    intermediate_texture_ = resources_.createTexture(&desc);
    intermediate_width_ = intermediate_texture_ ? width : 0;
    intermediate_height_ = intermediate_texture_ ? height : 0;
    return intermediate_texture_ != nullptr;
}

bool GpuGPUDriverImpl::blitTextureRect(GpuRenderPassEncoder pass, DongGPUTexture texture,
                                       float dst_x, float dst_y, float dst_w, float dst_h,
                                       float viewport_w, float viewport_h, float opacity,
                                       bool use_present_pipeline) {
    if (!pass || !texture || !gpu_device_ || viewport_w <= 0.0f || viewport_h <= 0.0f) {
        return false;
    }
    GpuRenderPipeline pipe = use_present_pipeline ? pipelines().presentImagePipeline()
                                                  : pipelines().pipeline(GpuPipelineKind::LayerComposite);
    if (!pipe) {
        pipe = pipelines().pipeline(GpuPipelineKind::Image);
    }
    if (!pipe) {
        return false;
    }

    struct ImageUniformData {
        float rect[4];
        float uv_rect[4];
        float viewport[4];
        float transform[8];
        float tint[4];
        float clip_rects[4][4];
        float clip_radii[4];
        float clip_meta[4];
    } u{};
    u.rect[0] = dst_x;
    u.rect[1] = dst_y;
    u.rect[2] = dst_w;
    u.rect[3] = dst_h;
    u.uv_rect[0] = 0.0f;
    u.uv_rect[1] = 0.0f;
    u.uv_rect[2] = 1.0f;
    u.uv_rect[3] = 1.0f;
    u.viewport[0] = viewport_w;
    u.viewport[1] = viewport_h;
    u.transform[0] = 1.0f;
    u.transform[5] = 1.0f;
    u.tint[0] = 1.0f;
    u.tint[1] = 1.0f;
    u.tint[2] = 1.0f;
    u.tint[3] = std::clamp(opacity, 0.0f, 1.0f);

    gpuCmdBindRenderPipeline(pass, pipe);
    gpuPassSetCbuffer(pass, "ImageUniforms", &u, sizeof(u));
    auto tex_handle = resources_.gpuTextureHandle(texture);
    gpuPassBindTexture(static_cast<GpuDevice>(gpu_device_), pass, "imageTexture", tex_handle);
    gpuPassBindSampler(static_cast<GpuDevice>(gpu_device_), pass, "imageSampler", pipelines().linearSampler());
    gpuPassApplyRenderState(static_cast<GpuDevice>(gpu_device_), pass,
                            0.0f, 0.0f, viewport_w, viewport_h,
                            0, 0, static_cast<int32_t>(viewport_w), static_cast<int32_t>(viewport_h));
    gpuCmdDraw(pass, 4, 1, 0, 0);
    return true;
}

void GpuGPUDriverImpl::executeSwapchainBlitPass(GpuGraphPassContext* ctx, DongGPUTexture intermediate,
                                                uint32_t width, uint32_t height) {
    if (!ctx || !ctx->renderPass || !intermediate || width == 0 || height == 0) {
        DONG_LOG_ERROR("GpuGPUDriver: SwapchainBlit skipped (ctx=%p renderPass=%p intermediate=%p w=%u h=%u)",
                       static_cast<void*>(ctx), ctx ? static_cast<void*>(ctx->renderPass) : nullptr,
                       static_cast<void*>(intermediate), width, height);
        return;
    }
    if (!blitTextureRect(ctx->renderPass, intermediate,
                         0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height),
                         static_cast<float>(width), static_cast<float>(height),
                         1.0f, true)) {
        DONG_LOG_ERROR("GpuGPUDriver: SwapchainBlit failed - backbuffer stays cleared");
    }
}

namespace {
bool writeDebugBMP(const char* path, uint32_t width, uint32_t height, const uint8_t* rgba) {
    if (!path || !rgba || width == 0 || height == 0) {
        return false;
    }
    const uint32_t row_bytes = ((width * 3 + 3) / 4) * 4;
    const uint32_t pixel_bytes = row_bytes * height;
    const uint32_t file_size = 14 + 40 + pixel_bytes;
    FILE* f = std::fopen(path, "wb");
    if (!f) {
        return false;
    }
    uint8_t header[14] = {'B', 'M'};
    header[2] = static_cast<uint8_t>(file_size);
    header[3] = static_cast<uint8_t>(file_size >> 8);
    header[4] = static_cast<uint8_t>(file_size >> 16);
    header[5] = static_cast<uint8_t>(file_size >> 24);
    header[10] = 54;
    std::fwrite(header, 1, 14, f);

    uint8_t info[40] = {0};
    info[0] = 40;
    info[4] = static_cast<uint8_t>(width);
    info[5] = static_cast<uint8_t>(width >> 8);
    info[6] = static_cast<uint8_t>(width >> 16);
    info[7] = static_cast<uint8_t>(width >> 24);
    info[8] = static_cast<uint8_t>(height);
    info[9] = static_cast<uint8_t>(height >> 8);
    info[10] = static_cast<uint8_t>(height >> 16);
    info[11] = static_cast<uint8_t>(height >> 24);
    info[12] = 1;
    info[14] = 24;
    std::fwrite(info, 1, 40, f);

    std::vector<uint8_t> row(row_bytes, 0);
    for (int32_t y = static_cast<int32_t>(height) - 1; y >= 0; --y) {
        for (uint32_t x = 0; x < width; ++x) {
            const uint8_t* p = rgba + (static_cast<uint32_t>(y) * width + x) * 4;
            row[x * 3 + 0] = p[2];
            row[x * 3 + 1] = p[1];
            row[x * 3 + 2] = p[0];
        }
        std::fwrite(row.data(), 1, row_bytes, f);
    }
    std::fclose(f);
    return true;
}
} // namespace

bool GpuGPUDriverImpl::shouldDumpThisFrame(uint64_t* out_frame_index) {
    static const char* dir = std::getenv("DONG_GPU_DUMP_WINDOW_DIR");
    if (!dir) {
        return false;
    }
    static const char* every_env = std::getenv("DONG_GPU_DUMP_WINDOW_EVERY");
    const uint64_t every = every_env ? static_cast<uint64_t>(std::atoi(every_env)) : 30;
    const uint64_t current = dump_frame_counter_++;
    if (out_frame_index) {
        *out_frame_index = current;
    }
    return every != 0 && (current % every) == 0;
}

void GpuGPUDriverImpl::maybeDumpWindowFrame(uint32_t width, uint32_t height, uint64_t frame_index) {
    static const char* dir = std::getenv("DONG_GPU_DUMP_WINDOW_DIR");
    if (!dir || !intermediate_texture_) {
        return;
    }

    resources_.waitForGpu();
    std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4);
    if (resources_.readbackTextureRGBA(intermediate_texture_, width, height, pixels.data(), pixels.size()) != 0) {
        DONG_LOG_WARN("GpuGPUDriver: window frame dump readback failed");
        return;
    }
    char path[512];
    std::snprintf(path, sizeof(path), "%s/intermediate_%06llu.bmp", dir, static_cast<unsigned long long>(frame_index));
    if (writeDebugBMP(path, width, height, pixels.data())) {
        DONG_LOG_INFO("GpuGPUDriver: dumped intermediate frame -> %s", path);
    }
}

void GpuGPUDriverImpl::maybeDumpBackbuffer(GpuSurfaceTexture backbuffer, uint32_t width, uint32_t height,
                                           uint64_t frame_index) {
    static const char* dir = std::getenv("DONG_GPU_DUMP_WINDOW_DIR");
    if (!dir || !backbuffer || !gpu_device_ || width == 0 || height == 0) {
        return;
    }

    resources_.waitForGpu();
    std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4);
    uint32_t actual_w = 0;
    uint32_t actual_h = 0;
    if (gpuSurfaceTextureReadbackRGBA(static_cast<GpuDevice>(gpu_device_), backbuffer, pixels.data(), pixels.size(),
                                      &actual_w, &actual_h) != GPU_SUCCESS) {
        DONG_LOG_WARN("GpuGPUDriver: backbuffer dump readback failed");
        return;
    }
    char path[512];
    std::snprintf(path, sizeof(path), "%s/backbuffer_%06llu.bmp", dir, static_cast<unsigned long long>(frame_index));
    if (writeDebugBMP(path, actual_w ? actual_w : width, actual_h ? actual_h : height, pixels.data())) {
        DONG_LOG_INFO("GpuGPUDriver: dumped backbuffer (post-blit, pre-present) -> %s (%ux%u)", path,
                      actual_w, actual_h);
    }
}

UiMainPassPayload* GpuGPUDriverImpl::allocUiMainPassPayload(const DongUiPassBundle* bundle) {
    while (!active_ui_main_payloads_.empty() && active_ui_main_payloads_.front().consumed) {
        active_ui_main_payloads_.pop_front();
    }
    active_ui_main_payloads_.push_back(UiMainPassPayload{this, bundle, false});
    return &active_ui_main_payloads_.back();
}

void GpuGPUDriverImpl::clearFrameGraphPayloads() {
    active_ui_main_payloads_.clear();
    active_blit_payloads_.clear();
}

void GpuGPUDriverImpl::flushUploadPass(GpuGraphPassContext* ctx) {
    (void)ctx;
    resources_.waitForGpu();
}

void GpuGPUDriverImpl::executeUiMainPass(GpuGraphPassContext* ctx, const DongUiPassBundle* bundle) {
    if (!ctx || !ctx->renderPass || !bundle || !bundle->command_list) {
        return;
    }
    const auto* list = static_cast<const render::GPUCommandList*>(bundle->command_list);
    if (!list) {
        return;
    }

    GpuExecuteContext exec{};
    exec.pass = ctx->renderPass;
    exec.device = static_cast<GpuDevice>(gpu_device_);
    queryFramebufferSize(exec.viewport_w, exec.viewport_h);
    exec.planned_layers = &active_layer_by_begin_cmd_;
    execute_dispatcher_->dispatch(*this, exec, *list);
}

void GpuGPUDriverImpl::prepareResourcesImpl(const void* command_list) {
    if (!initialized_ || !command_list) {
        return;
    }
    const auto* list = static_cast<const render::GPUCommandList*>(command_list);
    if (!list) {
        return;
    }

    // G3: Upload the entire UberQuad instance pool once before the render graph runs.
    uploadUberInstancePool(*list);

    // G4: Prepare Slug glyphs FIRST so the MSDF loop below skips redundant MSDF rasterization
    // for every glyph that Slug already handles.
    render::slug::SlugFontCache* slug_cache = activeSlugFontCache();
    const bool slug_ready = (slug_cache != nullptr) && (pipelines().pipeline(GpuPipelineKind::Slug) != nullptr);
    if (slug_ready) {
        prepareSlugResources(*list);
    }

    struct GlyphPrepKey {
        render::FontId font_id;
        uint32_t glyph_id;
        uint32_t tier;
        bool operator==(const GlyphPrepKey& o) const noexcept {
            return font_id == o.font_id && glyph_id == o.glyph_id && tier == o.tier;
        }
    };
    struct GlyphPrepKeyHash {
        size_t operator()(const GlyphPrepKey& k) const noexcept {
            uint64_t h = (static_cast<uint64_t>(k.font_id) << 32) ^ static_cast<uint64_t>(k.glyph_id);
            h ^= static_cast<uint64_t>(k.tier) * 0x9e3779b97f4a7c15ULL;
            h ^= h >> 30;
            h *= 0xbf58476d1ce4e5b9ULL;
            h ^= h >> 27;
            return static_cast<size_t>(h);
        }
    };

    std::unordered_map<render::GlyphAtlas*, std::vector<render::GlyphAtlas::GlyphRequest>> atlas_requests;
    std::unordered_set<GlyphPrepKey, GlyphPrepKeyHash> seen;

    for (const auto& cmd : list->commands) {
        if (cmd.type != render::GPUCommandType::DrawText ||
            cmd.payload_offset == render::FrameArena::kInvalidOffset) {
            continue;
        }
        const auto& text = list->payload<render::TextPayload>(cmd);
        const auto* glyphs = list->glyphs(text);
        if (!glyphs || text.glyph_count == 0) {
            continue;
        }
        const auto selection = text_renderer_selector_.resolve(text.text_renderer_mode);
        const bool cmd_uses_slug = slug_ready && (selection.resolved == render::TextRendererMode::Slug);

        render::GlyphAtlas* atlas = glyphAtlasForFontSize(text.font_size > 0.0f ? text.font_size : 16.0f);
        if (!atlas) {
            continue;
        }
        const uint32_t tier = atlas->getGlyphBitmapSize();
        const render::FontId* font_ids = list->fontIds(text);
        for (uint32_t g = 0; g < text.glyph_count; ++g) {
            const auto& glyph = glyphs[g];
            if (glyph.glyph_id == 0) {
                continue;
            }
            render::FontId glyph_font_id = text.primary_font_id;
            if (font_ids && glyph.font_path_index < text.font_id_count &&
                font_ids[glyph.font_path_index] != render::kInvalidFontId) {
                glyph_font_id = font_ids[glyph.font_path_index];
            }
            if (glyph_font_id == render::kInvalidFontId) {
                continue;
            }
            const std::string& glyph_font = list->getFontPath(glyph_font_id);
            if (glyph_font.empty()) {
                continue;
            }
            // G4: Skip redundant MSDF rasterization when Slug handles this glyph (or color bitmap already cached).
            if (cmd_uses_slug && slug_cache->getGlyph(glyph_font, glyph.glyph_id) != nullptr) {
                continue;
            }
            if (atlas->getGlyph(glyph.glyph_id, glyph_font) != nullptr) {
                continue;
            }
            if (!seen.insert(GlyphPrepKey{glyph_font_id, glyph.glyph_id, tier}).second) {
                continue;
            }
            render::GlyphAtlas::GlyphRequest req{};
            req.glyph_id = glyph.glyph_id;
            req.font_path = glyph_font;
            atlas_requests[atlas].push_back(std::move(req));
        }
    }

    for (auto& [atlas, requests] : atlas_requests) {
        if (atlas && !requests.empty()) {
            atlas->addGlyphsBatched(requests);
        }
    }

    // Resolve each unique interned image once per frame into O(1) ImageId-indexed frame_images_.
    frame_images_.assign(list->image_table.size(), ResolvedFrameImage{});
    prepared_command_list_ = list;
    for (render::ImageId id = 0; id < static_cast<render::ImageId>(list->image_table.size()); ++id) {
        resolveFrameImage(*list, id);
    }
}
#endif

int GpuGPUDriverImpl::beginFrameOffscreen(DongGPUTexture target, uint32_t width, uint32_t height) {
#ifdef DONG_HAS_IN_DREAMING_GPU
    if (!initialized_ || !target) {
        return 0;
    }
    offscreen_.target = target;
    offscreen_.target_view = resources_.gpuTextureHandle(target);
    if (resources_.gpuTextureShaderView(target).index != 0) {
        offscreen_.target_view = resources_.gpuTextureShaderView(target);
    }
    offscreen_.width = width > 0 ? width : 1;
    offscreen_.height = height > 0 ? height : 1;
    offscreen_.active = true;
    return 1;
#else
    (void)target;
    (void)width;
    (void)height;
    return 0;
#endif
}

int GpuGPUDriverImpl::endFrameOffscreen() {
#ifdef DONG_HAS_IN_DREAMING_GPU
    offscreen_ = {};
#endif
    return 1;
}

int GpuGPUDriverImpl::execute(const void* command_list) {
    if (!initialized_) {
        return 0;
    }

#ifdef DONG_HAS_IN_DREAMING_GPU
    if (!frame_began_) {
        upload_queue_.beginFrame();
        ++frame_index_;
    }
    slug_vertex_write_offset_ = 0;
    ++execute_counter_;
    reapRetiredGpuResources();
#endif

    dong_ui_graph_prepare(&ui_graph_, command_list);
    prepareResources(command_list);

    if (api_driver_.embedded_mode) {
        if (ui_graph_.host_graph) {
            dong_ui_graph_add_passes(&ui_graph_);
        }
        return 1;
    }

#ifdef DONG_HAS_IN_DREAMING_GPU
    if (!gpu_device_ || !gpu_queue_) {
        return 0;
    }

    clearFrameGraphPayloads();
    syncSurfaceToWindow();

    const DongUiPassBundle* bundle = dong_ui_graph_get_pass_bundle(&ui_graph_);

    GpuGraph graph = nullptr;
    if (gpuGraphCreate(static_cast<GpuDevice>(gpu_device_), &graph) != GPU_SUCCESS) {
        return 0;
    }

    const bool window_mode = gpu_surface_ && !offscreen_.active;
    uint32_t fb_w = 1;
    uint32_t fb_h = 1;
    queryFramebufferSize(fb_w, fb_h);

    GpuGraphResource color_target = GPU_GRAPH_NULL_RESOURCE;
    GpuGraphResource backbuffer_res = GPU_GRAPH_NULL_RESOURCE;
    GpuSurfaceTexture backbuffer = nullptr;

    if (window_mode) {
        if (!ensureIntermediateTexture(fb_w, fb_h)) {
            gpuGraphDestroy(graph);
            pruneLayerTexturePool();
            return 0;
        }
        auto tex = resources_.gpuTextureHandle(intermediate_texture_);
        color_target = gpuGraphImportTexture(graph, tex, GPU_RESOURCE_STATE_RENDER_TARGET, "ui_intermediate");
    } else if (offscreen_.active && offscreen_.target) {
        auto tex = resources_.gpuTextureHandle(offscreen_.target);
        color_target = gpuGraphImportTextureEx(graph, tex, GPU_RESOURCE_STATE_RENDER_TARGET,
                                               GPU_RESOURCE_STATE_SHADER_RESOURCE, "offscreen");
    } else if (gpu_surface_) {
        if (gpuSurfaceAcquireNextImage(static_cast<GpuSurface>(gpu_surface_), &backbuffer) == GPU_SUCCESS) {
            color_target = gpuGraphImportSurfaceTexture(graph, backbuffer, "backbuffer");
            backbuffer_res = color_target;
        }
    }

    gpu_register_ui_passes_on_graph(graph, bundle, color_target, DONG_UI_COMPOSITE_OFFSCREEN, this);

    if (window_mode && color_target != GPU_GRAPH_NULL_RESOURCE) {
        GpuResult acquire_result = gpuSurfaceAcquireNextImage(static_cast<GpuSurface>(gpu_surface_), &backbuffer);
        if (acquire_result == GPU_SUCCESS) {
            backbuffer_res = gpuGraphImportSurfaceTexture(graph, backbuffer, "backbuffer");
            if (backbuffer_res == GPU_GRAPH_NULL_RESOURCE) {
                DONG_LOG_ERROR("GpuGPUDriver: gpuGraphImportSurfaceTexture failed (backbuffer=%p)",
                               static_cast<void*>(backbuffer));
            }
        } else {
            static uint64_t s_acquire_fail_count = 0;
            if ((s_acquire_fail_count++ % 60) == 0) {
                DONG_LOG_ERROR("GpuGPUDriver: gpuSurfaceAcquireNextImage failed result=%d (frame will not present)",
                               (int)acquire_result);
            }
        }
        if (backbuffer_res != GPU_GRAPH_NULL_RESOURCE && backbuffer) {
            active_blit_payloads_.push_back(BlitPassPayload{this, intermediate_texture_, fb_w, fb_h});
            BlitPassPayload* blit_payload_ptr = &active_blit_payloads_.back();

            GpuGraphPass blit = gpuGraphAddRenderPass(graph, "Dong.SwapchainBlit");
            GpuGraphColorAttachment blit_ca{};
            blit_ca.resource = backbuffer_res;
            blit_ca.loadOp = GPU_LOAD_OP_CLEAR;
            blit_ca.storeOp = GPU_STORE_OP_STORE;
            blit_ca.clearColor[0] = 0.0f;
            blit_ca.clearColor[1] = 0.0f;
            blit_ca.clearColor[2] = 0.0f;
            blit_ca.clearColor[3] = 1.0f;
            gpuGraphPassSetColorAttachments(blit, 1, &blit_ca);
            gpuGraphPassRead(blit, color_target);
            gpuGraphPassSetCallback(
                blit,
                [](GpuGraphPassContext* ctx, void* user_data) {
                    const auto* payload = static_cast<const BlitPassPayload*>(user_data);
                    if (payload && payload->impl) {
                        payload->impl->executeSwapchainBlitPass(ctx, payload->intermediate, payload->width,
                                                                payload->height);
                    }
                },
                blit_payload_ptr);

            GpuGraphPass present = gpuGraphAddRenderPass(graph, "Dong.Present");
            gpuGraphPassPresent(present, backbuffer_res);
        }
    } else if (color_target != GPU_GRAPH_NULL_RESOURCE && gpu_surface_ && !offscreen_.active) {
        GpuGraphPass present = gpuGraphAddRenderPass(graph, "Dong.Present");
        gpuGraphPassPresent(present, color_target);
    }

    GpuResult compile_result = gpuGraphCompile(graph);
    if (compile_result == GPU_SUCCESS) {
        gpuGraphExecute(graph, static_cast<GpuCommandQueue>(gpu_queue_));
    } else {
        DONG_LOG_ERROR("GpuGPUDriver: gpuGraphCompile failed result=%d (window_mode=%d color_target=%d "
                       "backbuffer_res=%d)",
                       (int)compile_result, (int)window_mode, (int)color_target, (int)backbuffer_res);
    }
    gpuGraphDestroy(graph);
    clearFrameGraphPayloads();
    pruneLayerTexturePool();

    if (window_mode) {
        uint64_t dump_frame_index = 0;
        if (shouldDumpThisFrame(&dump_frame_index)) {
            maybeDumpWindowFrame(fb_w, fb_h, dump_frame_index);
            maybeDumpBackbuffer(backbuffer, fb_w, fb_h, dump_frame_index);
        }
    }

    if (backbuffer) {
        if (gpu_surface_) {
            gpuSurfacePresent(static_cast<GpuSurface>(gpu_surface_));
        }
        gpuSurfaceTextureRelease(backbuffer);
    }
    return 1;
#else
    (void)command_list;
    return 1;
#endif
}

void GpuGPUDriverImpl::prepareResources(const void* command_list) {
#ifdef DONG_HAS_IN_DREAMING_GPU
    prepareResourcesImpl(command_list);
#else
    (void)command_list;
#endif
}

} // namespace dong::gpu_backend
