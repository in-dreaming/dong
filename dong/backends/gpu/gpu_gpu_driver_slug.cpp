#include "gpu_gpu_driver.hpp"
#include "gpu_gpu_driver_execute_dispatch.hpp"
#include "gpu_shader_bindings.hpp"

#include "../../src/core/log.h"
#include "../../src/render/slug/slug_vertex_builder.hpp"
#include "../../src/render/text_renderer_mode.hpp"

#include "gpu/core/gpu_command.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace dong::gpu_backend {

#ifdef DONG_HAS_IN_DREAMING_GPU

namespace {

struct SlugVertexUniformData {
    float slug_matrix[4][4];
    float slug_viewport[4];
    float clip_rects[4][4];
    float clip_radii[4];
    float clip_meta[4];
};

struct SlugFragUniformData {
    float viewport[4];
    float clip_rects[4][4];
    float clip_radii[4];
    float clip_meta[4];
    float texture_sizes[4];
};

std::vector<render::slug::SlugVertex> expandSlugMeshTriangleList(const render::slug::SlugMeshData& mesh) {
    std::vector<render::slug::SlugVertex> expanded;
    expanded.reserve(mesh.indices.size());
    for (uint32_t index : mesh.indices) {
        expanded.push_back(mesh.vertices[index]);
    }
    return expanded;
}

constexpr uint32_t kSlugVertexBufferAlignment = 16;

uint32_t alignUp(uint32_t value, uint32_t alignment) {
    return (value + alignment - 1) & ~(alignment - 1);
}

void appendSlugTextShadowParams(const render::TextPayload& text, float layer_opacity,
                                const std::vector<render::slug::SlugGlyphParams>& fg_glyphs,
                                std::vector<render::slug::SlugGlyphParams>& out_all) {
    if (!text.has_text_shadow || fg_glyphs.empty()) {
        return;
    }
    const float blur = text.text_shadow_blur;
    const float base_off_x = text.text_shadow_offset_x;
    const float base_off_y = text.text_shadow_offset_y;
    const float sr = text.text_shadow_color.r;
    const float sg = text.text_shadow_color.g;
    const float sb = text.text_shadow_color.b;
    const float sa = text.text_shadow_color.a * layer_opacity;
    if (sa <= 0.0f) {
        return;
    }

    auto emitPass = [&](float off_x, float off_y, float alpha_scale) {
        const float a = std::clamp(sa * alpha_scale, 0.0f, 1.0f);
        if (a <= 0.001f) {
            return;
        }
        for (const auto& g : fg_glyphs) {
            render::slug::SlugGlyphParams s = g;
            s.pos_x += off_x;
            s.pos_y += off_y;
            s.color_r = sr;
            s.color_g = sg;
            s.color_b = sb;
            s.color_a = a;
            out_all.push_back(s);
        }
    };

    if (blur <= 0.0f) {
        emitPass(base_off_x, base_off_y, 1.0f);
        return;
    }

    const int num_layers = std::min(3, std::max(2, static_cast<int>(std::ceil(blur / 3.0f))));
    const bool use_8_dirs = (blur >= 3.0f);
    static constexpr float kDirs8[8][2] = {
        {1.0f, 0.0f}, {-1.0f, 0.0f}, {0.0f, 1.0f}, {0.0f, -1.0f},
        {0.7071f, 0.7071f}, {-0.7071f, 0.7071f}, {0.7071f, -0.7071f}, {-0.7071f, -0.7071f},
    };
    static constexpr float kDirs4[4][2] = {
        {1.0f, 0.0f}, {-1.0f, 0.0f}, {0.0f, 1.0f}, {0.0f, -1.0f},
    };
    const int dir_count = use_8_dirs ? 8 : 4;
    const float (*dirs)[2] = use_8_dirs ? kDirs8 : kDirs4;

    for (int layer = num_layers - 1; layer >= 0; --layer) {
        const float t = static_cast<float>(layer + 1) / static_cast<float>(num_layers);
        const float radius = blur * 0.5f * t;
        const float weight = (1.0f - 0.55f * t) / static_cast<float>(dir_count * num_layers) * 1.8f;
        for (int d = 0; d < dir_count; ++d) {
            emitPass(base_off_x + dirs[d][0] * radius, base_off_y + dirs[d][1] * radius, weight);
        }
    }
    emitPass(base_off_x, base_off_y, 0.45f / static_cast<float>(num_layers));
}

} // namespace

void GpuGPUDriverImpl::prepareSlugResources(const render::GPUCommandList& commands) {
    render::slug::SlugFontCache* slug_cache = activeSlugFontCache();
    if (!slug_cache || !pipelines().pipeline(GpuPipelineKind::Slug)) {
        return;
    }

    const bool cache_switched = (slug_cache != last_slug_cache_ptr_);
    if (cache_switched) {
        last_slug_cache_ptr_ = slug_cache;
        slug_curve_uploaded_rows_ = 0;
        slug_band_uploaded_rows_ = 0;
    }

    for (const auto& cmd : commands.commands) {
        if (cmd.type != render::GPUCommandType::DrawText ||
            cmd.payload_offset == render::FrameArena::kInvalidOffset) {
            continue;
        }
        const auto& text = commands.payload<render::TextPayload>(cmd);
        const auto* glyphs = commands.glyphs(text);
        if (!glyphs || text.glyph_count == 0) {
            continue;
        }

        const auto selection = text_renderer_selector_.resolve(text.text_renderer_mode);
        if (selection.resolved != render::TextRendererMode::Slug) {
            continue;
        }

        render::GlyphAtlas* color_atlas = glyphAtlasForFontSize(text.font_size > 0.0f ? text.font_size : 16.0f);

        for (uint32_t g = 0; g < text.glyph_count; ++g) {
            const auto& glyph = glyphs[g];
            if (glyph.glyph_id == 0) {
                continue;
            }
            const std::string& glyph_font = commands.resolveGlyphFont(text, glyph.font_path_index);
            if (glyph_font.empty()) {
                continue;
            }
            if (color_atlas && color_atlas->addColorGlyph(glyph.glyph_id, glyph_font) != nullptr) {
                continue;
            }
            slug_cache->prepareGlyph(glyph_font, glyph.glyph_id);
        }
    }

    const bool need_curve_sync =
        cache_switched || !slug_curve_texture_ || slug_cache->isCurveTextureDirty() ||
        slug_curve_uploaded_rows_ < slug_cache->getCurveTextureHeight();
    const bool need_band_sync =
        cache_switched || !slug_band_texture_ || slug_cache->isBandTextureDirty() ||
        slug_band_uploaded_rows_ < slug_cache->getBandTextureHeight();
    if (need_curve_sync || need_band_sync) {
        uploadSlugTextures();
    }
}

void GpuGPUDriverImpl::uploadSlugTextures() {
    render::slug::SlugFontCache* slug_cache = activeSlugFontCache();
    if (!slug_cache) {
        return;
    }

    auto ensurePersistentSlugTexture = [&](DongGPUTexture& texture, uint32_t& alloc_height,
                                           uint32_t& uploaded_rows, uint32_t width, uint32_t height,
                                           const char* debug_name) -> bool {
        if (height == 0) {
            return false;
        }
        if (texture && alloc_height >= height) {
            return true;
        }
        if (texture) {
            // Defer-retire grown texture so in-flight GPU passes never hit a use-after-free.
            retired_slug_textures_.push_back(RetiredTexture{texture, execute_counter_});
            texture = nullptr;
        }
        uint32_t new_h = std::max(height, alloc_height * 2u);
        new_h = std::max(new_h, 64u);

        DongGPUTextureDesc desc{};
        desc.width = width;
        desc.height = new_h;
        desc.format = DONG_GPU_TEXTURE_FORMAT_RGBA32_FLOAT;
        desc.usage = DONG_GPU_TEXTURE_USAGE_SAMPLER | DONG_GPU_TEXTURE_USAGE_TRANSFER_DST;
        desc.mip_levels = 1;
        desc.debug_name = debug_name;
        texture = resources_.createTexture(&desc);
        if (!texture) {
            DONG_LOG_ERROR("GpuGPUDriver: failed to create %s", debug_name ? debug_name : "slug texture");
            alloc_height = 0;
            uploaded_rows = 0;
            return false;
        }
        alloc_height = new_h;
        uploaded_rows = 0; // Fresh texture requires uploading all rows from y=0.
        DONG_LOG_INFO("GpuGPUDriver: created persistent %s %ux%u", debug_name ? debug_name : "slug texture",
                      width, new_h);
        return true;
    };

    const uint32_t curve_w = slug_cache->getCurveTextureWidth();
    const uint32_t curve_h = slug_cache->getCurveTextureHeight();
    const auto& curve_data = slug_cache->getCurveTextureData();
    if (curve_h > 0 && !curve_data.empty() &&
        (slug_cache->isCurveTextureDirty() || !slug_curve_texture_ || slug_curve_uploaded_rows_ < curve_h)) {
        if (ensurePersistentSlugTexture(slug_curve_texture_, slug_curve_texture_height_, slug_curve_uploaded_rows_,
                                        curve_w, curve_h, "slug_curve_texture")) {
            // Re-upload from the last partially-filled row onward to avoid re-copying unchanged rows.
            const uint32_t start_y = (slug_curve_uploaded_rows_ > 0 && slug_curve_uploaded_rows_ <= curve_h)
                                         ? (slug_curve_uploaded_rows_ - 1u)
                                         : 0u;
            const uint32_t upload_h = curve_h - start_y;
            if (upload_h > 0) {
                const size_t offset_texels = static_cast<size_t>(start_y) * curve_w;
                resources_.uploadTexture(slug_curve_texture_, curve_data.data() + offset_texels,
                                         curve_w, upload_h, 0, start_y);
                slug_curve_uploaded_rows_ = curve_h;
            }
        }
    }

    const uint32_t band_w = slug_cache->getBandTextureWidth();
    const uint32_t band_h = slug_cache->getBandTextureHeight();
    const auto& band_data = slug_cache->getBandTextureData();
    if (band_h > 0 && !band_data.empty() &&
        (slug_cache->isBandTextureDirty() || !slug_band_texture_ || slug_band_uploaded_rows_ < band_h)) {
        if (ensurePersistentSlugTexture(slug_band_texture_, slug_band_texture_height_, slug_band_uploaded_rows_,
                                        band_w, band_h, "slug_band_texture")) {
            const uint32_t start_y = (slug_band_uploaded_rows_ > 0 && slug_band_uploaded_rows_ <= band_h)
                                         ? (slug_band_uploaded_rows_ - 1u)
                                         : 0u;
            const uint32_t upload_h = band_h - start_y;
            if (upload_h > 0) {
                const size_t offset_texels = static_cast<size_t>(start_y) * band_w;
                const size_t upload_texels = static_cast<size_t>(upload_h) * band_w;
                slug_band_upload_scratch_.resize(upload_texels * 4);
                for (size_t i = 0; i < upload_texels; ++i) {
                    const auto& texel = band_data[offset_texels + i];
                    slug_band_upload_scratch_[i * 4 + 0] = static_cast<float>(texel.u[0]);
                    slug_band_upload_scratch_[i * 4 + 1] = static_cast<float>(texel.u[1]);
                    slug_band_upload_scratch_[i * 4 + 2] = 0.0f;
                    slug_band_upload_scratch_[i * 4 + 3] = 0.0f;
                }
                resources_.uploadTexture(slug_band_texture_, slug_band_upload_scratch_.data(),
                                         band_w, upload_h, 0, start_y);
                slug_band_uploaded_rows_ = band_h;
            }
        }
    }

    slug_cache->clearDirtyFlags();
}

void GpuGPUDriverImpl::drawTextSlug(GpuExecuteContext& ctx, const render::GPUCommandList& list,
                                    const render::TextPayload& text) {
    const auto* glyphs = list.glyphs(text);
    if (!ctx.pass || ctx.skip_draw_depth > 0 || !glyphs || text.glyph_count == 0 || ctx.activeScissor().empty()) {
        return;
    }
    render::slug::SlugFontCache* slug_cache = activeSlugFontCache();
    auto slug_pipe = pipelines().pipeline(GpuPipelineKind::Slug);
    if (!slug_pipe || !slug_cache || !slug_curve_texture_ || !slug_band_texture_) {
        drawTextMsdf(*this, ctx, list, text, glyphs, text.glyph_count);
        return;
    }

    const float font_size = text.font_size > 0.0f ? text.font_size : 16.0f;
    const float scale_to_px = text.scale_to_pixels;
    render::GlyphAtlas* color_atlas = glyphAtlasForFontSize(font_size);

    std::vector<render::slug::SlugGlyphParams> fg_glyph_params;
    fg_glyph_params.reserve(text.glyph_count);
    std::vector<render::GlyphInstance> unhandled_glyphs;

    for (uint32_t idx = 0; idx < text.glyph_count; ++idx) {
        const auto& glyph = glyphs[idx];
        if (glyph.glyph_id == 0) {
            continue;
        }

        const std::string& glyph_font = list.resolveGlyphFont(text, glyph.font_path_index);
        if (glyph_font.empty()) {
            continue;
        }

        if (color_atlas && color_atlas->addColorGlyph(glyph.glyph_id, glyph_font) != nullptr) {
            unhandled_glyphs.push_back(glyph);
            continue;
        }

        const float pen_x = glyph.pen_x_units * scale_to_px + text.baseline_x;
        const float pen_y = glyph.pen_y_units * scale_to_px + text.baseline_y;

        const auto* prepared = slug_cache->getGlyph(glyph_font, glyph.glyph_id);
        if (prepared) {
            render::slug::SlugGlyphParams p{};
            p.prepared = prepared;
            p.pos_x = pen_x;
            p.pos_y = pen_y;
            p.scale = font_size;
            p.color_r = text.color.r;
            p.color_g = text.color.g;
            p.color_b = text.color.b;
            p.color_a = text.color.a * ctx.layer_opacity;
            fg_glyph_params.push_back(p);
        } else {
            unhandled_glyphs.push_back(glyph);
        }
    }

    auto emitUnhandledMsdfFallback = [&]() {
        if (unhandled_glyphs.empty()) {
            return;
        }
        if (unhandled_glyphs.size() == text.glyph_count) {
            drawTextMsdf(*this, ctx, list, text, glyphs, text.glyph_count);
            return;
        }
        drawTextMsdf(*this, ctx, list, text, unhandled_glyphs.data(),
                     static_cast<uint32_t>(unhandled_glyphs.size()));
    };

    if (fg_glyph_params.empty()) {
        emitUnhandledMsdfFallback();
        return;
    }

    std::vector<render::slug::SlugGlyphParams> all_glyph_params;
    if (text.has_text_shadow) {
        all_glyph_params.reserve(fg_glyph_params.size() * 2);
        appendSlugTextShadowParams(text, ctx.layer_opacity, fg_glyph_params, all_glyph_params);
        all_glyph_params.insert(all_glyph_params.end(), fg_glyph_params.begin(), fg_glyph_params.end());
    } else {
        all_glyph_params = std::move(fg_glyph_params);
    }

    auto mesh = render::slug::buildSlugMesh(all_glyph_params.data(), static_cast<uint32_t>(all_glyph_params.size()));
    if (mesh.vertices.empty() || mesh.indices.empty()) {
        drawTextMsdf(*this, ctx, list, text, glyphs, text.glyph_count);
        return;
    }

    auto expanded = expandSlugMeshTriangleList(mesh);
    const uint32_t vb_size = static_cast<uint32_t>(expanded.size() * sizeof(render::slug::SlugVertex));

    // Grow persistent Slug vertex buffer on demand, defer-retiring old buffers cleanly.
    if (!slug_vertex_buffer_ || slug_vertex_write_offset_ + vb_size > slug_vertex_buffer_capacity_) {
        uint32_t new_capacity = std::max(vb_size, slug_vertex_buffer_capacity_ * 2u);
        new_capacity = std::max(new_capacity, 64u * 1024u);

        DongGPUBufferDesc desc{};
        desc.size = new_capacity;
        desc.usage = DONG_GPU_BUFFER_USAGE_VERTEX | DONG_GPU_BUFFER_USAGE_TRANSFER_DST;
        desc.debug_name = "slug_text_vb";
        DongGPUBuffer new_buffer = resources().createBuffer(&desc);
        if (!new_buffer) {
            DONG_LOG_ERROR("GpuGPUDriver: failed to grow Slug vertex buffer to %u bytes", new_capacity);
            drawTextMsdf(*this, ctx, list, text, glyphs, text.glyph_count);
            return;
        }
        if (slug_vertex_buffer_) {
            retired_slug_vertex_buffers_.push_back(RetiredBuffer{slug_vertex_buffer_, execute_counter_});
        }
        slug_vertex_buffer_ = new_buffer;
        slug_vertex_buffer_capacity_ = new_capacity;
        slug_vertex_write_offset_ = 0;
    }
    const uint32_t vb_offset = slug_vertex_write_offset_;

    if (resources().uploadBuffer(slug_vertex_buffer_, expanded.data(), vb_size, vb_offset) != 0) {
        drawTextMsdf(*this, ctx, list, text, glyphs, text.glyph_count);
        return;
    }
    slug_vertex_write_offset_ = alignUp(vb_offset + vb_size, kSlugVertexBufferAlignment);

    const float* transform = ctx.currentTransform();
    const float vw = static_cast<float>(ctx.viewport_w);
    const float vh = static_cast<float>(ctx.viewport_h);

    SlugVertexUniformData vu{};
    const float a = transform[0], b = transform[1], tx = transform[2];
    const float c = transform[3], d = transform[4], ty = transform[5];

    vu.slug_matrix[0][0] = 2.0f * a / vw;
    vu.slug_matrix[0][1] = 2.0f * b / vw;
    vu.slug_matrix[0][2] = 0.0f;
    vu.slug_matrix[0][3] = 2.0f * tx / vw - 1.0f;

    vu.slug_matrix[1][0] = -2.0f * c / vh;
    vu.slug_matrix[1][1] = -2.0f * d / vh;
    vu.slug_matrix[1][2] = 0.0f;
    vu.slug_matrix[1][3] = 1.0f - 2.0f * ty / vh;

    vu.slug_matrix[2][0] = 0.0f;
    vu.slug_matrix[2][1] = 0.0f;
    vu.slug_matrix[2][2] = 1.0f;
    vu.slug_matrix[2][3] = 0.0f;

    vu.slug_matrix[3][0] = 0.0f;
    vu.slug_matrix[3][1] = 0.0f;
    vu.slug_matrix[3][2] = 0.0f;
    vu.slug_matrix[3][3] = 1.0f;

    vu.slug_viewport[0] = vw;
    vu.slug_viewport[1] = vh;
    vu.slug_viewport[2] = 0.0f;
    vu.slug_viewport[3] = 0.0f;

    ctx.fillClipUniform(vu.clip_rects, vu.clip_radii, vu.clip_meta);

    SlugFragUniformData fu{};
    fu.viewport[0] = vw;
    fu.viewport[1] = vh;
    std::memcpy(fu.clip_rects, vu.clip_rects, sizeof(fu.clip_rects));
    std::memcpy(fu.clip_radii, vu.clip_radii, sizeof(fu.clip_radii));
    std::memcpy(fu.clip_meta, vu.clip_meta, sizeof(fu.clip_meta));
    fu.texture_sizes[0] = static_cast<float>(slug_cache->getCurveTextureWidth());
    fu.texture_sizes[1] = static_cast<float>(slug_curve_texture_height_);
    fu.texture_sizes[2] = static_cast<float>(slug_cache->getBandTextureWidth());
    fu.texture_sizes[3] = static_cast<float>(slug_band_texture_height_);

    gpuCmdBindRenderPipeline(ctx.pass, slug_pipe);
    gpuPassSetCbuffer(ctx.pass, "SlugVertexUniforms", &vu, sizeof(vu));
    gpuPassSetCbuffer(ctx.pass, "SlugFragUniforms", &fu, sizeof(fu));
    gpuPassBindTexture(ctx.device, ctx.pass, "curveTexture", resources().gpuTextureHandle(slug_curve_texture_));
    gpuPassBindTexture(ctx.device, ctx.pass, "bandTexture", resources().gpuTextureHandle(slug_band_texture_));
    gpuPassBindSampler(ctx.device, ctx.pass, "curveSampler", pipelines().nearestSampler());
    gpuPassBindSampler(ctx.device, ctx.pass, "bandSampler", pipelines().nearestSampler());
    ctx.commitRenderState(resources().gpuBufferHandle(slug_vertex_buffer_), vb_offset);
    gpuCmdDraw(ctx.pass, static_cast<uint32_t>(expanded.size()), 1, 0, 0);

    emitUnhandledMsdfFallback();
}

#endif

} // namespace dong::gpu_backend
