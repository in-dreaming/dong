#include "gpu_driver_v2.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace dong::gpu_backend::v2 {

namespace {

inline size_t alignUp(size_t value, size_t alignment) noexcept {
    if (alignment <= 1u) return value;
    const size_t mask = alignment - 1u;
    return (value + mask) & ~mask;
}

inline DongGpuUniformsV2 makeOrthoUniforms(uint32_t w, uint32_t h, float ox = 0.0f, float oy = 0.0f) noexcept {
    DongGpuUniformsV2 u{};
    const float fw = static_cast<float>(w > 0 ? w : 1u);
    const float fh = static_cast<float>(h > 0 ? h : 1u);
    u.viewport[0] = fw;
    u.viewport[1] = fh;
    u.viewport[2] = 1.0f / fw;
    u.viewport[3] = 1.0f / fh;
    // Column-major translation by (-ox, -oy) to shift world coords into RT-local space.
    u.transform[0] = 1.0f;
    u.transform[5] = 1.0f;
    u.transform[10] = 1.0f;
    u.transform[12] = -ox;
    u.transform[13] = -oy;
    u.transform[15] = 1.0f;
    return u;
}

inline void multiplyMat4ColumnMajor(const float a[16], const float b[16], float out[16]) noexcept {
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k) {
                sum += a[k * 4 + row] * b[col * 4 + k];
            }
            out[col * 4 + row] = sum;
        }
    }
}

inline int64_t clampFloatToI64(float v, int64_t lo, int64_t hi) noexcept {
    if (!std::isfinite(v)) return lo;
    const double d = static_cast<double>(v);
    if (d <= static_cast<double>(lo)) return lo;
    if (d >= static_cast<double>(hi)) return hi;
    return static_cast<int64_t>(d);
}

inline DongGpuScissorV2 clampScissor(const render::v2::GPUCommandV2::Payload& p,
                                     uint32_t rt_w, uint32_t rt_h) noexcept {
    const int64_t max_w = static_cast<int64_t>(rt_w);
    const int64_t max_h = static_cast<int64_t>(rt_h);
    const int64_t x0 = clampFloatToI64(p.rect.x0, 0, max_w);
    const int64_t y0 = clampFloatToI64(p.rect.y0, 0, max_h);
    const int64_t x1 = std::max(x0, clampFloatToI64(p.rect.x1, 0, max_w));
    const int64_t y1 = std::max(y0, clampFloatToI64(p.rect.y1, 0, max_h));
    DongGpuScissorV2 sc{};
    sc.x = static_cast<int32_t>(x0);
    sc.y = static_cast<int32_t>(y0);
    sc.w = static_cast<uint32_t>(x1 - x0);
    sc.h = static_cast<uint32_t>(y1 - y0);
    return sc;
}

inline bool opsValid(const DongGpuOpsV2& ops) noexcept {
    return ops.create_buffer && ops.destroy_buffer &&
           ops.create_texture && ops.destroy_texture &&
           ops.create_sampler && ops.destroy_sampler &&
           ops.create_pipeline && ops.destroy_pipeline &&
           ops.begin_copy_pass && ops.upload_buffer_region &&
           ops.upload_texture_subrect && ops.end_copy_pass &&
           ops.begin_render_pass && ops.set_scissor &&
           ops.draw_instanced && ops.end_render_pass &&
           ops.submit_and_signal && ops.query_completed_fence &&
           ops.wait_fence;
}

} // namespace

GpuDriverV2::~GpuDriverV2() {
    shutdown();
}

bool GpuDriverV2::init(const DongGpuOpsV2& ops, const GpuDriverV2Config& config) {
    shutdown();
    if (!opsValid(ops)) {
        return false;
    }
    ops_ = ops;
    cfg_ = config;
    if (cfg_.buffer_offset_alignment == 0) {
        cfg_.buffer_offset_alignment = 256u;
    }

    if (!createPipelines()) {
        shutdown();
        return false;
    }

    atlas_sampler_ = ops_.create_sampler(ops_.user_data, DongGpuSamplerFilterV2::Linear);
    if (!atlas_sampler_) {
        shutdown();
        return false;
    }

    DongGpuTextureDescV2 white_desc{};
    white_desc.width = 1u;
    white_desc.height = 1u;
    white_desc.format = DongGpuTextureFormatV2::RGBA8_UNORM;
    white_desc.render_target = false;
    white_desc.debug_name = "dong_white_1x1";
    white_atlas_tex_ = ops_.create_texture(ops_.user_data, &white_desc);
    if (!white_atlas_tex_) {
        shutdown();
        return false;
    }

    DongGpuBufferDescV2 dummy_desc{};
    dummy_desc.usage = DongGpuBufferUsageV2::Storage;
    dummy_desc.size_bytes = sizeof(DongGradientStopV2);
    dummy_desc.debug_name = "dong_dummy_stops";
    dummy_stop_buf_ = ops_.create_buffer(ops_.user_data, &dummy_desc);

    dummy_desc.size_bytes = sizeof(DongNineSliceParamsV2);
    dummy_desc.debug_name = "dong_dummy_nineslice";
    dummy_nine_slice_buf_ = ops_.create_buffer(ops_.user_data, &dummy_desc);

    dummy_desc.size_bytes = sizeof(DongClipRectV2);
    dummy_desc.debug_name = "dong_dummy_clips";
    dummy_clip_buf_ = ops_.create_buffer(ops_.user_data, &dummy_desc);

    if (!dummy_stop_buf_ || !dummy_nine_slice_buf_ || !dummy_clip_buf_) {
        shutdown();
        return false;
    }

    if (!initRing(uniform_ring_, cfg_.uniform_ring_bytes, DongGpuBufferUsageV2::Uniform, "dong_uniform_ring") ||
        !initRing(uber_ring_, cfg_.uber_instance_ring_bytes, DongGpuBufferUsageV2::Storage, "dong_uber_ring") ||
        !initRing(slug_ring_, cfg_.slug_instance_ring_bytes, DongGpuBufferUsageV2::Storage, "dong_slug_ring") ||
        !initRing(stop_ring_, cfg_.gradient_stop_ring_bytes, DongGpuBufferUsageV2::Storage, "dong_stop_ring") ||
        !initRing(nine_slice_ring_, cfg_.nine_slice_ring_bytes, DongGpuBufferUsageV2::Storage, "dong_nineslice_ring") ||
        !initRing(clip_ring_, cfg_.clip_ring_bytes, DongGpuBufferUsageV2::Storage, "dong_clip_ring") ||
        !initRing(video_ring_, cfg_.video_instance_ring_bytes, DongGpuBufferUsageV2::Storage, "dong_video_ring") ||
        !initRing(filter_uniform_ring_, cfg_.filter_uniform_ring_bytes, DongGpuBufferUsageV2::Uniform, "dong_filter_ring")) {
        shutdown();
        return false;
    }

    // Upload 1x1 white fallback texel and zero-init dummy storage buffers once.
    static constexpr uint8_t kWhitePixel[4] = {255, 255, 255, 255};
    static constexpr uint8_t kZero32[32] = {};
    ops_.begin_copy_pass(ops_.user_data);
    ops_.upload_texture_subrect(ops_.user_data, white_atlas_tex_, 0u, 0u, 1u, 1u, kWhitePixel, 4u);
    ops_.upload_buffer_region(ops_.user_data, dummy_stop_buf_, 0u, kZero32, sizeof(kZero32));
    ops_.upload_buffer_region(ops_.user_data, dummy_nine_slice_buf_, 0u, kZero32, sizeof(kZero32));
    ops_.upload_buffer_region(ops_.user_data, dummy_clip_buf_, 0u, kZero32, sizeof(kZero32));
    ops_.end_copy_pass(ops_.user_data);
    last_submitted_fence_ = ops_.submit_and_signal(ops_.user_data);

    initialized_ = true;
    return true;
}

void GpuDriverV2::shutdown() {
    if (ops_.wait_fence && last_submitted_fence_ > 0) {
        ops_.wait_fence(ops_.user_data, last_submitted_fence_);
    }

    if (ops_.destroy_buffer) {
        for (const auto& r : retired_buffers_) {
            if (r.handle) ops_.destroy_buffer(ops_.user_data, r.handle);
        }
        retired_buffers_.clear();

        destroyRing(uniform_ring_);
        destroyRing(uber_ring_);
        destroyRing(slug_ring_);
        destroyRing(stop_ring_);
        destroyRing(nine_slice_ring_);
        destroyRing(clip_ring_);
        destroyRing(video_ring_);
        destroyRing(filter_uniform_ring_);

        if (dummy_stop_buf_) { ops_.destroy_buffer(ops_.user_data, dummy_stop_buf_); dummy_stop_buf_ = kInvalidGpuHandleV2; }
        if (dummy_nine_slice_buf_) { ops_.destroy_buffer(ops_.user_data, dummy_nine_slice_buf_); dummy_nine_slice_buf_ = kInvalidGpuHandleV2; }
        if (dummy_clip_buf_) { ops_.destroy_buffer(ops_.user_data, dummy_clip_buf_); dummy_clip_buf_ = kInvalidGpuHandleV2; }
    }

    if (ops_.destroy_texture) {
        for (const auto& r : retired_textures_) {
            if (r.handle) ops_.destroy_texture(ops_.user_data, r.handle);
        }
        retired_textures_.clear();

        for (const auto& rt : layer_rt_pool_) {
            if (rt.handle) ops_.destroy_texture(ops_.user_data, rt.handle);
        }
        layer_rt_pool_.clear();

        if (slug_curve_tex_) { ops_.destroy_texture(ops_.user_data, slug_curve_tex_); slug_curve_tex_ = kInvalidGpuHandleV2; }
        if (slug_band_tex_) { ops_.destroy_texture(ops_.user_data, slug_band_tex_); slug_band_tex_ = kInvalidGpuHandleV2; }
        if (white_atlas_tex_) { ops_.destroy_texture(ops_.user_data, white_atlas_tex_); white_atlas_tex_ = kInvalidGpuHandleV2; }
    }

    if (ops_.destroy_sampler && atlas_sampler_) {
        ops_.destroy_sampler(ops_.user_data, atlas_sampler_);
        atlas_sampler_ = kInvalidGpuHandleV2;
    }

    if (ops_.destroy_pipeline) {
        if (uber_pipeline_) { ops_.destroy_pipeline(ops_.user_data, uber_pipeline_); uber_pipeline_ = kInvalidGpuHandleV2; }
        if (slug_pipeline_) { ops_.destroy_pipeline(ops_.user_data, slug_pipeline_); slug_pipeline_ = kInvalidGpuHandleV2; }
        if (video_yuv_pipeline_) { ops_.destroy_pipeline(ops_.user_data, video_yuv_pipeline_); video_yuv_pipeline_ = kInvalidGpuHandleV2; }
        if (filter_blur_pipeline_) { ops_.destroy_pipeline(ops_.user_data, filter_blur_pipeline_); filter_blur_pipeline_ = kInvalidGpuHandleV2; }
    }

    slug_curve_tex_w_ = slug_curve_tex_h_ = 0u;
    slug_band_tex_w_ = slug_band_tex_h_ = 0u;
    last_slug_epoch_ = 0u;
    uber_shader_ = nullptr;
    slug_shader_ = nullptr;
    video_yuv_shader_ = nullptr;
    filter_blur_shader_ = nullptr;
    image_atlas_tex_ = kInvalidGpuHandleV2;
    last_submitted_fence_ = 0u;
    initialized_ = false;
}

bool GpuDriverV2::createPipelines() {
    uber_shader_ = embedded_shaders::findShader("uber_quad_v2.slang");
    slug_shader_ = embedded_shaders::findShader("slug_text_v2.slang");
    if (!uber_shader_ || !slug_shader_) {
        return false;
    }

    const auto uber_vs = embedded_shaders::findBlob(
        uber_shader_, "vsMain", embedded_shaders::ShaderStage::Vertex, cfg_.shader_target);
    const auto uber_fs = embedded_shaders::findBlob(
        uber_shader_, "fsMain", embedded_shaders::ShaderStage::Fragment, cfg_.shader_target);
    const auto slug_vs = embedded_shaders::findBlob(
        slug_shader_, "vsMain", embedded_shaders::ShaderStage::Vertex, cfg_.shader_target);
    const auto slug_fs = embedded_shaders::findBlob(
        slug_shader_, "fsMain", embedded_shaders::ShaderStage::Fragment, cfg_.shader_target);

    if (!uber_vs.data || !uber_fs.data || !slug_vs.data || !slug_fs.data) {
        return false;
    }

    DongGpuPipelineDescV2 uber_desc{};
    uber_desc.name = "uber_quad_v2";
    uber_desc.vs_code = uber_vs;
    uber_desc.fs_code = uber_fs;
    uber_desc.bindings = uber_shader_->bindings;
    uber_desc.binding_count = uber_shader_->binding_count;
    uber_desc.blend_mode = DongGpuBlendModeV2::PremulAlpha;
    uber_desc.color_format = cfg_.color_format;
    uber_desc.triangle_strip = true;
    uber_pipeline_ = ops_.create_pipeline(ops_.user_data, &uber_desc);
    if (!uber_pipeline_) {
        return false;
    }

    DongGpuPipelineDescV2 slug_desc{};
    slug_desc.name = "slug_text_v2";
    slug_desc.vs_code = slug_vs;
    slug_desc.fs_code = slug_fs;
    slug_desc.bindings = slug_shader_->bindings;
    slug_desc.binding_count = slug_shader_->binding_count;
    slug_desc.blend_mode = DongGpuBlendModeV2::PremulAlpha;
    slug_desc.color_format = cfg_.color_format;
    slug_desc.triangle_strip = true;
    slug_pipeline_ = ops_.create_pipeline(ops_.user_data, &slug_desc);
    if (!slug_pipeline_) {
        return false;
    }

    // Optional embedded v2 shaders for video YUV and separable blur/color-matrix filters.
    video_yuv_shader_ = embedded_shaders::findShader("video_yuv_v2.slang");
    if (video_yuv_shader_) {
        const auto v_vs = embedded_shaders::findBlob(
            video_yuv_shader_, "vsMain", embedded_shaders::ShaderStage::Vertex, cfg_.shader_target);
        const auto v_fs = embedded_shaders::findBlob(
            video_yuv_shader_, "fsMain", embedded_shaders::ShaderStage::Fragment, cfg_.shader_target);
        if (v_vs.data && v_fs.data) {
            DongGpuPipelineDescV2 vdesc{};
            vdesc.name = "video_yuv_v2";
            vdesc.vs_code = v_vs;
            vdesc.fs_code = v_fs;
            vdesc.bindings = video_yuv_shader_->bindings;
            vdesc.binding_count = video_yuv_shader_->binding_count;
            vdesc.blend_mode = DongGpuBlendModeV2::PremulAlpha;
            vdesc.color_format = cfg_.color_format;
            vdesc.triangle_strip = true;
            video_yuv_pipeline_ = ops_.create_pipeline(ops_.user_data, &vdesc);
        }
    }

    filter_blur_shader_ = embedded_shaders::findShader("filter_blur_v2.slang");
    if (filter_blur_shader_) {
        const auto f_vs = embedded_shaders::findBlob(
            filter_blur_shader_, "vsMain", embedded_shaders::ShaderStage::Vertex, cfg_.shader_target);
        const auto f_fs = embedded_shaders::findBlob(
            filter_blur_shader_, "fsMain", embedded_shaders::ShaderStage::Fragment, cfg_.shader_target);
        if (f_vs.data && f_fs.data) {
            DongGpuPipelineDescV2 fdesc{};
            fdesc.name = "filter_blur_v2";
            fdesc.vs_code = f_vs;
            fdesc.fs_code = f_fs;
            fdesc.bindings = filter_blur_shader_->bindings;
            fdesc.binding_count = filter_blur_shader_->binding_count;
            fdesc.blend_mode = DongGpuBlendModeV2::PremulAlpha;
            fdesc.color_format = cfg_.color_format;
            fdesc.triangle_strip = true;
            filter_blur_pipeline_ = ops_.create_pipeline(ops_.user_data, &fdesc);
        }
    }
    return true;
}

bool GpuDriverV2::initRing(RingBuffer& ring, size_t initial_bytes, DongGpuBufferUsageV2 usage, const char* name) {
    ring = {};
    ring.capacity = std::max<size_t>(initial_bytes, 4096u);
    ring.usage = usage;
    ring.debug_name = name;
    DongGpuBufferDescV2 desc{};
    desc.size_bytes = ring.capacity;
    desc.usage = usage;
    desc.debug_name = name;
    ring.handle = ops_.create_buffer(ops_.user_data, &desc);
    return ring.handle != kInvalidGpuHandleV2;
}

void GpuDriverV2::destroyRing(RingBuffer& ring) {
    if (ring.handle && ops_.destroy_buffer) {
        ops_.destroy_buffer(ops_.user_data, ring.handle);
    }
    ring.handle = kInvalidGpuHandleV2;
    ring.capacity = 0;
    ring.write_cursor = 0;
    ring.in_flight.clear();
}

void GpuDriverV2::reapRing(RingBuffer& ring, uint64_t completed_fence) {
    size_t write = 0;
    for (size_t i = 0; i < ring.in_flight.size(); ++i) {
        if (ring.in_flight[i].fence > completed_fence) {
            ring.in_flight[write++] = ring.in_flight[i];
        }
    }
    ring.in_flight.resize(write);
}

void GpuDriverV2::stampRingFence(RingBuffer& ring, uint64_t temp_tag, uint64_t actual_fence) {
    for (auto& r : ring.in_flight) {
        if (r.fence == temp_tag) {
            r.fence = actual_fence;
        }
    }
}

void GpuDriverV2::rollbackRingFence(RingBuffer& ring, uint64_t temp_tag) {
    size_t write = 0;
    for (size_t i = 0; i < ring.in_flight.size(); ++i) {
        if (ring.in_flight[i].fence != temp_tag) {
            ring.in_flight[write++] = ring.in_flight[i];
        }
    }
    ring.in_flight.resize(write);
}

GpuDriverV2::RingAllocation GpuDriverV2::allocateFromRing(RingBuffer& ring, size_t bytes,
                                                          size_t alignment, uint64_t frame_fence_tag) {
    if (bytes == 0) {
        return {};
    }

    auto overlaps = [&](size_t begin, size_t end) noexcept -> bool {
        for (const auto& r : ring.in_flight) {
            if (begin < r.end && end > r.begin) {
                return true;
            }
        }
        return false;
    };

    const size_t aligned = alignUp(ring.write_cursor, alignment);
    if (aligned + bytes <= ring.capacity && !overlaps(aligned, aligned + bytes)) {
        ring.write_cursor = aligned + bytes;
        ring.in_flight.push_back({aligned, aligned + bytes, frame_fence_tag});
        return {ring.handle, aligned, bytes};
    }

    // Try wrap to offset 0 if it won't clobber any uncompleted GPU frame.
    if (bytes <= ring.capacity && !overlaps(0u, bytes)) {
        ring.write_cursor = bytes;
        ring.in_flight.push_back({0u, bytes, frame_fence_tag});
        return {ring.handle, 0u, bytes};
    }

    // Grow ring buffer and retire old handle gated by last_submitted_fence_.
    if (ring.handle) {
        retired_buffers_.push_back({ring.handle, last_submitted_fence_});
    }
    const size_t new_cap = std::max(ring.capacity * 2u, alignUp(bytes * 2u, 4096u));
    DongGpuBufferDescV2 desc{};
    desc.size_bytes = new_cap;
    desc.usage = ring.usage;
    desc.debug_name = ring.debug_name;
    ring.handle = ops_.create_buffer(ops_.user_data, &desc);
    ring.capacity = ring.handle ? new_cap : 0u;
    ring.in_flight.clear();
    ring.write_cursor = 0u;
    ++last_stats_.ring_grows;
    if (!ring.handle) {
        return {};
    }
    ring.write_cursor = bytes;
    ring.in_flight.push_back({0u, bytes, frame_fence_tag});
    return {ring.handle, 0u, bytes};
}

void GpuDriverV2::reapCompleted() {
    if (!ops_.query_completed_fence) return;
    const uint64_t completed = ops_.query_completed_fence(ops_.user_data);

    reapRing(uniform_ring_, completed);
    reapRing(uber_ring_, completed);
    reapRing(slug_ring_, completed);
    reapRing(stop_ring_, completed);
    reapRing(nine_slice_ring_, completed);
    reapRing(clip_ring_, completed);
    reapRing(video_ring_, completed);
    reapRing(filter_uniform_ring_, completed);

    size_t write_buf = 0;
    for (size_t i = 0; i < retired_buffers_.size(); ++i) {
        if (retired_buffers_[i].fence <= completed) {
            if (retired_buffers_[i].handle) {
                ops_.destroy_buffer(ops_.user_data, retired_buffers_[i].handle);
            }
            ++last_stats_.retired_buffers_reaped;
        } else {
            retired_buffers_[write_buf++] = retired_buffers_[i];
        }
    }
    retired_buffers_.resize(write_buf);

    size_t write_tex = 0;
    for (size_t i = 0; i < retired_textures_.size(); ++i) {
        if (retired_textures_[i].fence <= completed) {
            if (retired_textures_[i].handle) {
                ops_.destroy_texture(ops_.user_data, retired_textures_[i].handle);
            }
            ++last_stats_.retired_textures_reaped;
        } else {
            retired_textures_[write_tex++] = retired_textures_[i];
        }
    }
    retired_textures_.resize(write_tex);

    for (auto& rt : layer_rt_pool_) {
        if (rt.in_use && rt.last_fence <= completed) {
            rt.in_use = false;
        }
    }
}

void GpuDriverV2::ensureCopyPass(bool& copy_open) {
    if (!copy_open) {
        ops_.begin_copy_pass(ops_.user_data);
        copy_open = true;
        ++last_stats_.copy_passes;
    }
}

void GpuDriverV2::ensureSlugTextures(render::slug::SlugCacheV2& cache, bool& copy_open) {
    const uint32_t curve_w = cache.curveWidth();
    const uint32_t band_w = cache.bandWidth();
    if (curve_w != render::slug::kMaxCurveTextureWidth ||
        band_w != render::slug::kMaxBandTextureWidth) {
        return;
    }

    bool full_curve_upload = false;
    bool full_band_upload = false;
    const auto snap = cache.snapshotAndCopyDirty(
        slug_curve_tex_ ? slug_curve_tex_w_ : 0u,
        slug_curve_tex_ ? slug_curve_tex_h_ : 0u,
        slug_band_tex_ ? slug_band_tex_w_ : 0u,
        slug_band_tex_ ? slug_band_tex_h_ : 0u,
        curve_upload_scratch_, full_curve_upload,
        band_upload_scratch_, full_band_upload);

    bool curve_ok = true;
    if (full_curve_upload) {
        DongGpuTextureDescV2 desc{};
        desc.width = curve_w;
        desc.height = snap.curve_allocated_rows;
        desc.format = DongGpuTextureFormatV2::RGBA16_FLOAT;
        desc.render_target = false;
        desc.debug_name = "dong_slug_curve_fp16";
        DongGpuHandleV2 new_tex = ops_.create_texture(ops_.user_data, &desc);
        if (!new_tex) {
            curve_ok = false;
        } else {
            if (slug_curve_tex_) {
                retired_textures_.push_back({slug_curve_tex_, last_submitted_fence_});
            }
            slug_curve_tex_ = new_tex;
            slug_curve_tex_w_ = curve_w;
            slug_curve_tex_h_ = snap.curve_allocated_rows;
            ensureCopyPass(copy_open);
            const size_t row_pitch = static_cast<size_t>(curve_w) * sizeof(render::slug::CurveTexelFP16);
            ops_.upload_texture_subrect(ops_.user_data, slug_curve_tex_, 0u, 0u, curve_w, snap.curve_allocated_rows,
                                        curve_upload_scratch_.data(), row_pitch);
            last_stats_.curve_rows_uploaded += snap.curve_allocated_rows;
            last_stats_.slug_bytes_uploaded += row_pitch * snap.curve_allocated_rows;
        }
    } else if (!curve_upload_scratch_.empty() && slug_curve_tex_ && !snap.curve_dirty.empty()) {
        const uint32_t row_end = std::min(snap.curve_dirty.end, slug_curve_tex_h_);
        const uint32_t rows = (row_end > snap.curve_dirty.begin) ? (row_end - snap.curve_dirty.begin) : 0u;
        if (rows > 0) {
            ensureCopyPass(copy_open);
            const size_t row_pitch = static_cast<size_t>(curve_w) * sizeof(render::slug::CurveTexelFP16);
            ops_.upload_texture_subrect(ops_.user_data, slug_curve_tex_, 0u, snap.curve_dirty.begin,
                                        curve_w, rows, curve_upload_scratch_.data(), row_pitch);
            last_stats_.curve_rows_uploaded += rows;
            last_stats_.slug_bytes_uploaded += row_pitch * rows;
        }
    }

    bool band_ok = true;
    if (full_band_upload) {
        DongGpuTextureDescV2 desc{};
        desc.width = band_w;
        desc.height = snap.band_allocated_rows;
        desc.format = DongGpuTextureFormatV2::RG16_UINT;
        desc.render_target = false;
        desc.debug_name = "dong_slug_band_rg16u";
        DongGpuHandleV2 new_tex = ops_.create_texture(ops_.user_data, &desc);
        if (!new_tex) {
            band_ok = false;
        } else {
            if (slug_band_tex_) {
                retired_textures_.push_back({slug_band_tex_, last_submitted_fence_});
            }
            slug_band_tex_ = new_tex;
            slug_band_tex_w_ = band_w;
            slug_band_tex_h_ = snap.band_allocated_rows;
            ensureCopyPass(copy_open);
            const size_t row_pitch = static_cast<size_t>(band_w) * sizeof(render::slug::BandTexelU16);
            ops_.upload_texture_subrect(ops_.user_data, slug_band_tex_, 0u, 0u, band_w, snap.band_allocated_rows,
                                        band_upload_scratch_.data(), row_pitch);
            last_stats_.band_rows_uploaded += snap.band_allocated_rows;
            last_stats_.slug_bytes_uploaded += row_pitch * snap.band_allocated_rows;
        }
    } else if (!band_upload_scratch_.empty() && slug_band_tex_ && !snap.band_dirty.empty()) {
        const uint32_t row_end = std::min(snap.band_dirty.end, slug_band_tex_h_);
        const uint32_t rows = (row_end > snap.band_dirty.begin) ? (row_end - snap.band_dirty.begin) : 0u;
        if (rows > 0) {
            ensureCopyPass(copy_open);
            const size_t row_pitch = static_cast<size_t>(band_w) * sizeof(render::slug::BandTexelU16);
            ops_.upload_texture_subrect(ops_.user_data, slug_band_tex_, 0u, snap.band_dirty.begin,
                                        band_w, rows, band_upload_scratch_.data(), row_pitch);
            last_stats_.band_rows_uploaded += rows;
            last_stats_.slug_bytes_uploaded += row_pitch * rows;
        }
    }

    last_slug_epoch_ = snap.epoch;
    cache.commitUploadedDirty(snap, curve_ok, band_ok);
}

void GpuDriverV2::uploadSlugDirtyRows(render::slug::SlugCacheV2& cache, bool& copy_open) {
    ensureSlugTextures(cache, copy_open);
}

size_t GpuDriverV2::acquireLayerRt(uint32_t width, uint32_t height) {
    const uint32_t w = std::max<uint32_t>(width, 1u);
    const uint32_t h = std::max<uint32_t>(height, 1u);

    for (size_t i = 0; i < layer_rt_pool_.size(); ++i) {
        auto& rt = layer_rt_pool_[i];
        if (!rt.in_use && rt.width == w && rt.height == h && rt.handle) {
            rt.in_use = true;
            return i;
        }
    }

    DongGpuTextureDescV2 desc{};
    desc.width = w;
    desc.height = h;
    desc.format = cfg_.color_format;
    desc.render_target = true;
    desc.debug_name = "dong_layer_rt_pool";
    DongGpuHandleV2 handle = ops_.create_texture(ops_.user_data, &desc);
    if (!handle) {
        return SIZE_MAX;
    }
    LayerRtEntry entry{};
    entry.handle = handle;
    entry.width = w;
    entry.height = h;
    entry.in_use = true;
    layer_rt_pool_.push_back(entry);
    return layer_rt_pool_.size() - 1u;
}

void GpuDriverV2::releaseLayerRt(size_t pool_idx, uint64_t fence) {
    if (pool_idx < layer_rt_pool_.size()) {
        layer_rt_pool_[pool_idx].last_fence = fence;
        // Remains in_use until query_completed_fence() reaches fence.
    }
}

bool GpuDriverV2::renderFrame(const render::v2::GPUCommandStreamV2& stream,
                              render::slug::SlugCacheV2* slug_cache,
                              uint32_t viewport_w, uint32_t viewport_h,
                              DongGpuHandleV2 target_rt,
                              const float clear_color[4],
                              bool clear) {
    if (!initialized_) {
        return false;
    }

    last_stats_ = {};
    reapCompleted();

    const uint64_t temp_tag = next_temp_fence_tag_++;
    const size_t align = cfg_.buffer_offset_alignment;
    bool copy_open = false;

    // 1. Upload only dirty Slug FP16 curve / RG16_UINT band rows in CopyPass.
    if (slug_cache) {
        uploadSlugDirtyRows(*slug_cache, copy_open);
    }

    // 2. Pre-measure all per-frame ring buffer slices so each ring grows at most once
    //    and never invalidates earlier slices uploaded during the same frame.
    size_t uber_batch_count = 0;
    size_t uber_total_bytes = 0;
    size_t slug_batch_count = 0;
    size_t slug_total_bytes = 0;
    size_t layer_count = 0;
    size_t video_draw_count = 0;
    size_t video_total_bytes = 0;
    size_t filter_uniform_count = 0;

    for (const auto& cmd : stream.commands) {
        if (cmd.kind == render::v2::GPUCommandKindV2::UberQuadBatch && cmd.count > 0) {
            if (cmd.offset < stream.uber_instances.size()) {
                const uint32_t n = std::min<uint32_t>(
                    cmd.count, static_cast<uint32_t>(stream.uber_instances.size() - cmd.offset));
                uber_total_bytes += alignUp(static_cast<size_t>(n) * sizeof(DongUberQuadInstanceV2), align);
                ++uber_batch_count;
            }
        } else if (cmd.kind == render::v2::GPUCommandKindV2::SlugTextBatch && cmd.count > 0) {
            if (cmd.offset < stream.slug_instances.size()) {
                const uint32_t n = std::min<uint32_t>(
                    cmd.count, static_cast<uint32_t>(stream.slug_instances.size() - cmd.offset));
                slug_total_bytes += alignUp(static_cast<size_t>(n) * sizeof(DongSlugGlyphInstanceV2), align);
                ++slug_batch_count;
            }
        } else if (cmd.kind == render::v2::GPUCommandKindV2::BeginLayer) {
            ++layer_count;
            if (cmd.reserved != render::v2::kNoFilterIndexU16 && cmd.reserved < stream.filters.size()) {
                filter_uniform_count += 2u;
            }
        } else if (cmd.kind == render::v2::GPUCommandKindV2::VideoYuvDraw && cmd.count > 0) {
            if (cmd.offset < stream.video_instances.size()) {
                video_total_bytes += alignUp(sizeof(DongVideoYuvInstanceV2), align);
                ++video_draw_count;
            }
        } else if (cmd.kind == render::v2::GPUCommandKindV2::BackdropFilter) {
            if (cmd.offset < stream.backdrop_filters.size()) {
                filter_uniform_count += 2u;
            }
        }
    }

    const size_t composite_uber_bytes = layer_count * alignUp(sizeof(DongUberQuadInstanceV2), align);
    uber_total_bytes += composite_uber_bytes;

    const bool has_draws = (uber_batch_count > 0) || (slug_batch_count > 0) ||
                           (layer_count > 0) || (video_draw_count > 0);
    const size_t uniform_stride = alignUp(sizeof(DongGpuUniformsV2), align);
    const size_t uniform_total_bytes = has_draws ? (1u + layer_count) * uniform_stride : 0u;
    const size_t filter_uniform_stride = alignUp(sizeof(DongFilterUniformsV2), align);
    const size_t filter_uniform_total_bytes = filter_uniform_count * filter_uniform_stride;

    RingAllocation uniform_alloc{};
    RingAllocation uber_alloc{};
    RingAllocation slug_alloc{};
    RingAllocation stop_alloc{};
    RingAllocation nine_slice_alloc{};
    RingAllocation clip_alloc{};
    RingAllocation video_alloc{};
    RingAllocation filter_uniform_alloc{};

    auto rollbackAll = [&]() {
        if (copy_open) {
            ops_.end_copy_pass(ops_.user_data);
            copy_open = false;
        }
        rollbackRingFence(uniform_ring_, temp_tag);
        rollbackRingFence(uber_ring_, temp_tag);
        rollbackRingFence(slug_ring_, temp_tag);
        rollbackRingFence(stop_ring_, temp_tag);
        rollbackRingFence(nine_slice_ring_, temp_tag);
        rollbackRingFence(clip_ring_, temp_tag);
        rollbackRingFence(video_ring_, temp_tag);
        rollbackRingFence(filter_uniform_ring_, temp_tag);
    };

    // Allocate all ring slices before opening the CopyPass so failure can roll back cleanly.
    if (uniform_total_bytes > 0) {
        uniform_alloc = allocateFromRing(uniform_ring_, uniform_total_bytes, align, temp_tag);
        if (!uniform_alloc.handle) { rollbackAll(); return false; }
    }
    if (uber_total_bytes > 0) {
        uber_alloc = allocateFromRing(uber_ring_, uber_total_bytes, align, temp_tag);
        if (!uber_alloc.handle) { rollbackAll(); return false; }
    }
    if (slug_total_bytes > 0) {
        slug_alloc = allocateFromRing(slug_ring_, slug_total_bytes, align, temp_tag);
        if (!slug_alloc.handle) { rollbackAll(); return false; }
    }
    if (!stream.gradient_stops.empty()) {
        const size_t b = stream.gradient_stops.size() * sizeof(DongGradientStopV2);
        stop_alloc = allocateFromRing(stop_ring_, b, align, temp_tag);
        if (!stop_alloc.handle) { rollbackAll(); return false; }
    }
    if (!stream.nine_slices.empty()) {
        const size_t b = stream.nine_slices.size() * sizeof(DongNineSliceParamsV2);
        nine_slice_alloc = allocateFromRing(nine_slice_ring_, b, align, temp_tag);
        if (!nine_slice_alloc.handle) { rollbackAll(); return false; }
    }
    if (!stream.clips.empty()) {
        const size_t b = stream.clips.size() * sizeof(DongClipRectV2);
        clip_alloc = allocateFromRing(clip_ring_, b, align, temp_tag);
        if (!clip_alloc.handle) { rollbackAll(); return false; }
    }
    if (video_total_bytes > 0) {
        video_alloc = allocateFromRing(video_ring_, video_total_bytes, align, temp_tag);
        if (!video_alloc.handle) { rollbackAll(); return false; }
    }
    if (filter_uniform_total_bytes > 0) {
        filter_uniform_alloc = allocateFromRing(filter_uniform_ring_, filter_uniform_total_bytes, align, temp_tag);
        if (!filter_uniform_alloc.handle) { rollbackAll(); return false; }
    }

    if (stop_alloc.handle) {
        const size_t b = stream.gradient_stops.size() * sizeof(DongGradientStopV2);
        ensureCopyPass(copy_open);
        ops_.upload_buffer_region(ops_.user_data, stop_alloc.handle, stop_alloc.offset,
                                  stream.gradient_stops.data(), b);
        last_stats_.buffer_bytes_uploaded += b;
    }
    if (nine_slice_alloc.handle) {
        const size_t b = stream.nine_slices.size() * sizeof(DongNineSliceParamsV2);
        ensureCopyPass(copy_open);
        ops_.upload_buffer_region(ops_.user_data, nine_slice_alloc.handle, nine_slice_alloc.offset,
                                  stream.nine_slices.data(), b);
        last_stats_.buffer_bytes_uploaded += b;
    }
    if (clip_alloc.handle) {
        const size_t b = stream.clips.size() * sizeof(DongClipRectV2);
        ensureCopyPass(copy_open);
        ops_.upload_buffer_region(ops_.user_data, clip_alloc.handle, clip_alloc.offset,
                                  stream.clips.data(), b);
        last_stats_.buffer_bytes_uploaded += b;
    }

    // Upload root uniforms & per-command instance slices in the same CopyPass.
    struct BatchSlice {
        size_t offset = 0;
        size_t size = 0;
        uint32_t count = 0;
    };
    std::vector<BatchSlice> cmd_slices(stream.commands.size());
    std::vector<ActiveLayer> layer_meta;
    layer_meta.reserve(layer_count);

    size_t uber_cursor = uber_alloc.offset;
    size_t slug_cursor = slug_alloc.offset;
    size_t uniform_cursor = uniform_alloc.offset;
    size_t video_cursor = video_alloc.offset;
    size_t filter_uniform_cursor = filter_uniform_alloc.offset;

    auto fillFilterUniforms = [](const render::v2::FilterEffectV2& fe,
                                 uint32_t vp_w, uint32_t vp_h,
                                 const render::v2::RectF& rect,
                                 const render::v2::CornerRadiiV2& radii,
                                 const float clip_rect[4],
                                 const float clip_radii[4],
                                 float opacity,
                                 uint32_t extra_flags,
                                 DongFilterUniformsV2& out_p1,
                                 DongFilterUniformsV2& out_p2) {
        const float fw = static_cast<float>(vp_w > 0 ? vp_w : 1u);
        const float fh = static_cast<float>(vp_h > 0 ? vp_h : 1u);
        const float u0 = std::clamp(rect.x / fw, 0.0f, 1.0f);
        const float v0 = std::clamp(rect.y / fh, 0.0f, 1.0f);
        const float u1 = std::clamp((rect.x + rect.w) / fw, 0.0f, 1.0f);
        const float v1 = std::clamp((rect.y + rect.h) / fh, 0.0f, 1.0f);

        // Pass 1: horizontal blur over full viewport RT (no rounded mask / color matrix yet)
        out_p1 = {};
        out_p1.viewport[0] = fw;
        out_p1.viewport[1] = fh;
        out_p1.viewport[2] = 1.0f / fw;
        out_p1.viewport[3] = 1.0f / fh;
        out_p1.rect[0] = 0.0f;
        out_p1.rect[1] = 0.0f;
        out_p1.rect[2] = fw;
        out_p1.rect[3] = fh;
        out_p1.uv_rect[0] = 0.0f;
        out_p1.uv_rect[1] = 0.0f;
        out_p1.uv_rect[2] = 1.0f;
        out_p1.uv_rect[3] = 1.0f;
        out_p1.blur_dir_sigma[0] = 1.0f / fw;
        out_p1.blur_dir_sigma[1] = 0.0f;
        out_p1.blur_dir_sigma[2] = fe.blur_radius;
        out_p1.blur_dir_sigma[3] = 0.0f;
        out_p1.color_row0[0] = 1.0f;
        out_p1.color_row1[1] = 1.0f;
        out_p1.color_row2[2] = 1.0f;
        out_p1.color_offset[3] = 1.0f;

        // Pass 2: vertical blur + color matrix + rounded SDF mask + clip onto target RT
        out_p2 = {};
        out_p2.viewport[0] = fw;
        out_p2.viewport[1] = fh;
        out_p2.viewport[2] = 1.0f / fw;
        out_p2.viewport[3] = 1.0f / fh;
        out_p2.rect[0] = rect.x;
        out_p2.rect[1] = rect.y;
        out_p2.rect[2] = rect.w;
        out_p2.rect[3] = rect.h;
        out_p2.uv_rect[0] = u0;
        out_p2.uv_rect[1] = v0;
        out_p2.uv_rect[2] = u1;
        out_p2.uv_rect[3] = v1;
        out_p2.radii[0] = radii.tl;
        out_p2.radii[1] = radii.tr;
        out_p2.radii[2] = radii.br;
        out_p2.radii[3] = radii.bl;
        if (clip_rect) std::memcpy(out_p2.clip_rect, clip_rect, sizeof(out_p2.clip_rect));
        if (clip_radii) std::memcpy(out_p2.clip_radii, clip_radii, sizeof(out_p2.clip_radii));
        out_p2.blur_dir_sigma[0] = 0.0f;
        out_p2.blur_dir_sigma[1] = 1.0f / fh;
        out_p2.blur_dir_sigma[2] = fe.blur_radius;
        const bool need_cm = fe.has_color_matrix || (opacity < 0.999f);
        uint32_t f2 = extra_flags | (need_cm ? DONG_FILTER_FLAG_APPLY_COLOR_MTX : 0u);
        out_p2.blur_dir_sigma[3] = static_cast<float>(f2);
        std::memcpy(out_p2.color_row0, fe.color_row0, sizeof(out_p2.color_row0));
        std::memcpy(out_p2.color_row1, fe.color_row1, sizeof(out_p2.color_row1));
        std::memcpy(out_p2.color_row2, fe.color_row2, sizeof(out_p2.color_row2));
        std::memcpy(out_p2.color_offset, fe.color_offset, sizeof(out_p2.color_offset));
        out_p2.color_offset[3] *= opacity;
    };

    if (has_draws) {
        ensureCopyPass(copy_open);
        const DongGpuUniformsV2 root_u = makeOrthoUniforms(viewport_w, viewport_h);
        ops_.upload_buffer_region(ops_.user_data, uniform_alloc.handle, uniform_cursor, &root_u, sizeof(root_u));
        last_stats_.buffer_bytes_uploaded += sizeof(root_u);
        uniform_cursor += uniform_stride;
    }

    for (size_t i = 0; i < stream.commands.size(); ++i) {
        const auto& cmd = stream.commands[i];
        if (cmd.kind == render::v2::GPUCommandKindV2::UberQuadBatch && cmd.count > 0 &&
            cmd.offset < stream.uber_instances.size()) {
            const uint32_t n = std::min<uint32_t>(
                cmd.count, static_cast<uint32_t>(stream.uber_instances.size() - cmd.offset));
            const size_t bytes = static_cast<size_t>(n) * sizeof(DongUberQuadInstanceV2);
            ensureCopyPass(copy_open);
            ops_.upload_buffer_region(ops_.user_data, uber_alloc.handle, uber_cursor,
                                      stream.uber_instances.data() + cmd.offset, bytes);
            last_stats_.buffer_bytes_uploaded += bytes;
            cmd_slices[i] = {uber_cursor, bytes, n};
            uber_cursor += alignUp(bytes, align);
        } else if (cmd.kind == render::v2::GPUCommandKindV2::SlugTextBatch && cmd.count > 0 &&
                   cmd.offset < stream.slug_instances.size()) {
            const uint32_t n = std::min<uint32_t>(
                cmd.count, static_cast<uint32_t>(stream.slug_instances.size() - cmd.offset));
            const size_t bytes = static_cast<size_t>(n) * sizeof(DongSlugGlyphInstanceV2);
            ensureCopyPass(copy_open);
            ops_.upload_buffer_region(ops_.user_data, slug_alloc.handle, slug_cursor,
                                      stream.slug_instances.data() + cmd.offset, bytes);
            last_stats_.buffer_bytes_uploaded += bytes;
            cmd_slices[i] = {slug_cursor, bytes, n};
            slug_cursor += alignUp(bytes, align);
        } else if (cmd.kind == render::v2::GPUCommandKindV2::BeginLayer) {
            ActiveLayer layer{};
            layer.layer_id = cmd.data.layer.layer_id;
            layer.opacity = std::clamp(cmd.data.layer.opacity, 0.0f, 1.0f);
            layer.transform_index = cmd.resource_id;
            layer.width = viewport_w;
            layer.height = viewport_h;
            layer.origin_x = 0.0f;
            layer.origin_y = 0.0f;
            // Record pre-allocated uniform offset in cmd_slices[i].offset.
            DongGpuUniformsV2 layer_u = makeOrthoUniforms(layer.width, layer.height, layer.origin_x, layer.origin_y);
            if (layer.transform_index < stream.transforms.size()) {
                float combined[16];
                multiplyMat4ColumnMajor(layer_u.transform, stream.transforms[layer.transform_index].m, combined);
                std::memcpy(layer_u.transform, combined, sizeof(combined));
            }
            ensureCopyPass(copy_open);
            ops_.upload_buffer_region(ops_.user_data, uniform_alloc.handle, uniform_cursor, &layer_u, sizeof(layer_u));
            last_stats_.buffer_bytes_uploaded += sizeof(layer_u);
            cmd_slices[i].offset = uniform_cursor;
            cmd_slices[i].size = sizeof(layer_u);
            uniform_cursor += uniform_stride;

            // Pre-upload premultiplied composite quad for EndLayer.
            DongUberQuadInstanceV2 quad{};
            quad.rect[0] = 0.0f;
            quad.rect[1] = 0.0f;
            quad.rect[2] = static_cast<float>(layer.width);
            quad.rect[3] = static_cast<float>(layer.height);
            quad.color[0] = layer.opacity;
            quad.color[1] = layer.opacity;
            quad.color[2] = layer.opacity;
            quad.color[3] = layer.opacity;
            quad.params[0] = static_cast<float>(DONG_UBER_MAT_IMAGE_ATLAS);
            quad.uv_or_grad[0] = 0.0f;
            quad.uv_or_grad[1] = 0.0f;
            quad.uv_or_grad[2] = 1.0f;
            quad.uv_or_grad[3] = 1.0f;
            if (cmd.offset != DONG_NO_CLIP_INDEX && cmd.offset < stream.clips.size()) {
                const auto& pc = stream.clips[cmd.offset];
                std::memcpy(quad.clip_rect, pc.rect, sizeof(quad.clip_rect));
                std::memcpy(quad.clip_radii, pc.radii, sizeof(quad.clip_radii));
            }
            quad.flags = DONG_UBER_FLAG_TEXTURE_PREMUL;
            ops_.upload_buffer_region(ops_.user_data, uber_alloc.handle, uber_cursor, &quad, sizeof(quad));
            last_stats_.buffer_bytes_uploaded += sizeof(quad);
            layer.composite_uber_offset = uber_cursor;
            uber_cursor += alignUp(sizeof(quad), align);

            if (cmd.reserved != render::v2::kNoFilterIndexU16 && cmd.reserved < stream.filters.size() &&
                filter_uniform_alloc.handle) {
                const auto& fe = stream.filters[cmd.reserved];
                const float* cr = (cmd.offset != DONG_NO_CLIP_INDEX && cmd.offset < stream.clips.size())
                                      ? stream.clips[cmd.offset].rect : nullptr;
                const float* cra = (cmd.offset != DONG_NO_CLIP_INDEX && cmd.offset < stream.clips.size())
                                       ? stream.clips[cmd.offset].radii : nullptr;
                DongFilterUniformsV2 fp1{}, fp2{};
                fillFilterUniforms(fe, layer.width, layer.height,
                                   render::v2::RectF{0.0f, 0.0f, static_cast<float>(layer.width), static_cast<float>(layer.height)},
                                   render::v2::CornerRadiiV2{}, cr, cra, layer.opacity, 0u, fp1, fp2);
                ensureCopyPass(copy_open);
                ops_.upload_buffer_region(ops_.user_data, filter_uniform_alloc.handle, filter_uniform_cursor, &fp1, sizeof(fp1));
                layer.filter_pass1_offset = filter_uniform_cursor;
                filter_uniform_cursor += filter_uniform_stride;
                ops_.upload_buffer_region(ops_.user_data, filter_uniform_alloc.handle, filter_uniform_cursor, &fp2, sizeof(fp2));
                layer.filter_pass2_offset = filter_uniform_cursor;
                filter_uniform_cursor += filter_uniform_stride;
                last_stats_.buffer_bytes_uploaded += sizeof(fp1) + sizeof(fp2);
                layer.has_filter = true;
                layer.filter_has_blur = (fe.blur_radius > 0.05f);
            }
            layer_meta.push_back(layer);
        } else if (cmd.kind == render::v2::GPUCommandKindV2::VideoYuvDraw && cmd.count > 0 &&
                   cmd.offset < stream.video_instances.size() && video_alloc.handle) {
            ensureCopyPass(copy_open);
            ops_.upload_buffer_region(ops_.user_data, video_alloc.handle, video_cursor,
                                      &stream.video_instances[cmd.offset], sizeof(DongVideoYuvInstanceV2));
            last_stats_.buffer_bytes_uploaded += sizeof(DongVideoYuvInstanceV2);
            cmd_slices[i] = {video_cursor, sizeof(DongVideoYuvInstanceV2), 1u};
            video_cursor += alignUp(sizeof(DongVideoYuvInstanceV2), align);
        } else if (cmd.kind == render::v2::GPUCommandKindV2::BackdropFilter &&
                   cmd.offset < stream.backdrop_filters.size() && filter_uniform_alloc.handle) {
            const auto& bf = stream.backdrop_filters[cmd.offset];
            if (bf.filter_index < stream.filters.size()) {
                const auto& fe = stream.filters[bf.filter_index];
                DongFilterUniformsV2 fp1{}, fp2{};
                fillFilterUniforms(fe, viewport_w, viewport_h, bf.rect, bf.radii,
                                   bf.clip_rect, bf.clip_radii, 1.0f, bf.flags, fp1, fp2);
                ensureCopyPass(copy_open);
                ops_.upload_buffer_region(ops_.user_data, filter_uniform_alloc.handle, filter_uniform_cursor, &fp1, sizeof(fp1));
                const size_t p1_off = filter_uniform_cursor;
                filter_uniform_cursor += filter_uniform_stride;
                ops_.upload_buffer_region(ops_.user_data, filter_uniform_alloc.handle, filter_uniform_cursor, &fp2, sizeof(fp2));
                filter_uniform_cursor += filter_uniform_stride;
                last_stats_.buffer_bytes_uploaded += sizeof(fp1) + sizeof(fp2);
                cmd_slices[i] = {p1_off, filter_uniform_stride, fe.blur_radius > 0.05f ? 2u : 1u};
            }
        }
    }

    if (copy_open) {
        ops_.end_copy_pass(ops_.user_data);
        copy_open = false;
    }

    // 3. Execute render pass(es). Flat streams (0 BeginLayer) execute in 1 single pass.
    static constexpr float kTransparent[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    const float* root_clear = clear_color ? clear_color : kTransparent;

    struct RtFrame {
        DongGpuHandleV2 rt = kInvalidGpuHandleV2;
        uint32_t w = 0;
        uint32_t h = 0;
        size_t uniform_offset = 0;
        bool is_pool_rt = false;
        size_t pool_index = 0;
        ActiveLayer layer_info{};
        std::vector<DongGpuScissorV2> saved_scissors;
    };

    std::vector<RtFrame> rt_stack;
    rt_stack.push_back({target_rt, viewport_w, viewport_h, uniform_alloc.offset, false, 0, {}, {}});

    bool pass_open = false;
    std::vector<DongGpuScissorV2> scissor_stack;
    std::vector<size_t> used_pool_rts;
    size_t layer_cursor = 0;

    auto openPassIfNeeded = [&](const RtFrame& f, bool should_clear, const float color[4]) {
        if (!pass_open) {
            ops_.begin_render_pass(ops_.user_data, f.rt, color, should_clear, f.w, f.h);
            pass_open = true;
            ++last_stats_.render_passes;
            if (!scissor_stack.empty()) {
                ops_.set_scissor(ops_.user_data, &scissor_stack.back());
            } else {
                ops_.set_scissor(ops_.user_data, nullptr);
            }
        }
    };

    if (clear) {
        openPassIfNeeded(rt_stack.back(), true, root_clear);
    }

    const DongGpuHandleV2 stop_buf = stop_alloc.handle ? stop_alloc.handle : dummy_stop_buf_;
    const size_t stop_off = stop_alloc.handle ? stop_alloc.offset : 0u;
    const size_t stop_sz = stop_alloc.handle ? stop_alloc.size : sizeof(DongGradientStopV2);
    const DongGpuHandleV2 ns_buf = nine_slice_alloc.handle ? nine_slice_alloc.handle : dummy_nine_slice_buf_;
    const size_t ns_off = nine_slice_alloc.handle ? nine_slice_alloc.offset : 0u;
    const size_t ns_sz = nine_slice_alloc.handle ? nine_slice_alloc.size : sizeof(DongNineSliceParamsV2);
    const DongGpuHandleV2 clip_buf = clip_alloc.handle ? clip_alloc.handle : dummy_clip_buf_;
    const size_t clip_off = clip_alloc.handle ? clip_alloc.offset : 0u;
    const size_t clip_sz = clip_alloc.handle ? clip_alloc.size : sizeof(DongClipRectV2);
    const DongGpuHandleV2 default_atlas_tex = image_atlas_tex_ ? image_atlas_tex_ : white_atlas_tex_;

    for (size_t i = 0; i < stream.commands.size(); ++i) {
        const auto& cmd = stream.commands[i];
        const RtFrame& active = rt_stack.back();

        switch (cmd.kind) {
            case render::v2::GPUCommandKindV2::UberQuadBatch: {
                const auto& slice = cmd_slices[i];
                if (slice.count == 0) break;
                openPassIfNeeded(active, false, kTransparent);

                DongGpuHandleV2 atlas_tex = default_atlas_tex;
                if (cmd.resource_id != 0 && resolve_tex_fn_) {
                    const DongGpuHandleV2 resolved = resolve_tex_fn_(resolve_tex_user_, cmd.resource_id);
                    if (resolved != kInvalidGpuHandleV2) {
                        atlas_tex = resolved;
                    }
                }

                DongGpuBindingV2 bindings[6] = {
                    {0u, 0u, embedded_shaders::BindingKind::ConstantBuffer, uniform_alloc.handle, active.uniform_offset, sizeof(DongGpuUniformsV2)},
                    {1u, 0u, embedded_shaders::BindingKind::Buffer, uber_alloc.handle, slice.offset, slice.size},
                    {2u, 0u, embedded_shaders::BindingKind::Buffer, stop_buf, stop_off, stop_sz},
                    {3u, 0u, embedded_shaders::BindingKind::Buffer, ns_buf, ns_off, ns_sz},
                    {4u, 0u, embedded_shaders::BindingKind::Texture, atlas_tex, 0u, 0u},
                    {5u, 0u, embedded_shaders::BindingKind::Sampler, atlas_sampler_, 0u, 0u},
                };
                DongGpuDrawDescV2 draw{};
                draw.pipeline = uber_pipeline_;
                draw.bindings = bindings;
                draw.binding_count = 6u;
                draw.vertex_count = 4u;
                draw.instance_count = slice.count;
                draw.first_instance = 0u;
                ops_.draw_instanced(ops_.user_data, &draw);
                ++last_stats_.uber_draws;
                break;
            }

            case render::v2::GPUCommandKindV2::SlugTextBatch: {
                const auto& slice = cmd_slices[i];
                if (slice.count == 0 || !slug_curve_tex_ || !slug_band_tex_) break;
                openPassIfNeeded(active, false, kTransparent);

                DongGpuBindingV2 bindings[5] = {
                    {0u, 0u, embedded_shaders::BindingKind::ConstantBuffer, uniform_alloc.handle, active.uniform_offset, sizeof(DongGpuUniformsV2)},
                    {1u, 0u, embedded_shaders::BindingKind::Buffer, slug_alloc.handle, slice.offset, slice.size},
                    {2u, 0u, embedded_shaders::BindingKind::Buffer, clip_buf, clip_off, clip_sz},
                    {3u, 0u, embedded_shaders::BindingKind::Texture, slug_curve_tex_, 0u, 0u},
                    {4u, 0u, embedded_shaders::BindingKind::Texture, slug_band_tex_, 0u, 0u},
                };
                DongGpuDrawDescV2 draw{};
                draw.pipeline = slug_pipeline_;
                draw.bindings = bindings;
                draw.binding_count = 5u;
                draw.vertex_count = 4u;
                draw.instance_count = slice.count;
                draw.first_instance = 0u;
                ops_.draw_instanced(ops_.user_data, &draw);
                ++last_stats_.slug_draws;
                break;
            }

            case render::v2::GPUCommandKindV2::PushScissor: {
                DongGpuScissorV2 sc = clampScissor(cmd.data, active.w, active.h);
                if (!scissor_stack.empty()) {
                    const auto& prev = scissor_stack.back();
                    const int64_t x0 = std::max<int64_t>(sc.x, prev.x);
                    const int64_t y0 = std::max<int64_t>(sc.y, prev.y);
                    const int64_t x1 = std::min<int64_t>(static_cast<int64_t>(sc.x) + sc.w,
                                                         static_cast<int64_t>(prev.x) + prev.w);
                    const int64_t y1 = std::min<int64_t>(static_cast<int64_t>(sc.y) + sc.h,
                                                         static_cast<int64_t>(prev.y) + prev.h);
                    sc.x = static_cast<int32_t>(x0);
                    sc.y = static_cast<int32_t>(y0);
                    sc.w = (x1 > x0) ? static_cast<uint32_t>(x1 - x0) : 0u;
                    sc.h = (y1 > y0) ? static_cast<uint32_t>(y1 - y0) : 0u;
                }
                scissor_stack.push_back(sc);
                if (pass_open) {
                    ops_.set_scissor(ops_.user_data, &sc);
                }
                break;
            }

            case render::v2::GPUCommandKindV2::PopScissor:
                if (!scissor_stack.empty()) {
                    scissor_stack.pop_back();
                }
                if (pass_open) {
                    ops_.set_scissor(ops_.user_data, scissor_stack.empty() ? nullptr : &scissor_stack.back());
                }
                break;

            case render::v2::GPUCommandKindV2::BeginLayer: {
                if (layer_cursor >= layer_meta.size()) break;
                ActiveLayer info = layer_meta[layer_cursor++];
                const size_t pool_idx = acquireLayerRt(info.width, info.height);
                if (pool_idx == SIZE_MAX) break;
                used_pool_rts.push_back(pool_idx);
                if (pass_open) {
                    ops_.end_render_pass(ops_.user_data);
                    pass_open = false;
                }
                RtFrame child{};
                child.rt = layer_rt_pool_[pool_idx].handle;
                child.w = info.width;
                child.h = info.height;
                child.uniform_offset = cmd_slices[i].offset;
                child.is_pool_rt = true;
                child.pool_index = pool_idx;
                child.layer_info = info;
                // Isolate parent-space scissors so they apply on the composite quad, not inside the transformed RT.
                child.saved_scissors = std::move(scissor_stack);
                scissor_stack.clear();
                rt_stack.push_back(std::move(child));
                openPassIfNeeded(rt_stack.back(), true, kTransparent);
                break;
            }

            case render::v2::GPUCommandKindV2::EndLayer: {
                if (rt_stack.size() <= 1u) break;
                RtFrame finished = std::move(rt_stack.back());
                rt_stack.pop_back();
                scissor_stack = std::move(finished.saved_scissors);
                if (pass_open) {
                    ops_.end_render_pass(ops_.user_data);
                    pass_open = false;
                }
                const RtFrame& parent = rt_stack.back();
                if (finished.layer_info.has_filter && filter_blur_pipeline_ && filter_uniform_alloc.handle) {
                    DongGpuHandleV2 composite_src = finished.rt;
                    if (finished.layer_info.filter_has_blur) {
                        const size_t tmp_idx = acquireLayerRt(finished.w, finished.h);
                        if (tmp_idx != SIZE_MAX) {
                            used_pool_rts.push_back(tmp_idx);
                            DongGpuHandleV2 tmp_rt = layer_rt_pool_[tmp_idx].handle;
                            ops_.begin_render_pass(ops_.user_data, tmp_rt, kTransparent, true, finished.w, finished.h);
                            ++last_stats_.render_passes;
                            ops_.set_scissor(ops_.user_data, nullptr);
                            DongGpuBindingV2 b1[3] = {
                                {0u, 0u, embedded_shaders::BindingKind::ConstantBuffer, filter_uniform_alloc.handle, finished.layer_info.filter_pass1_offset, sizeof(DongFilterUniformsV2)},
                                {1u, 0u, embedded_shaders::BindingKind::Texture, finished.rt, 0u, 0u},
                                {2u, 0u, embedded_shaders::BindingKind::Sampler, atlas_sampler_, 0u, 0u},
                            };
                            DongGpuDrawDescV2 d1{};
                            d1.pipeline = filter_blur_pipeline_;
                            d1.bindings = b1;
                            d1.binding_count = 3u;
                            d1.vertex_count = 4u;
                            d1.instance_count = 1u;
                            ops_.draw_instanced(ops_.user_data, &d1);
                            ops_.end_render_pass(ops_.user_data);
                            composite_src = tmp_rt;
                        }
                    }
                    openPassIfNeeded(parent, false, kTransparent);
                    DongGpuBindingV2 b2[3] = {
                        {0u, 0u, embedded_shaders::BindingKind::ConstantBuffer, filter_uniform_alloc.handle, finished.layer_info.filter_pass2_offset, sizeof(DongFilterUniformsV2)},
                        {1u, 0u, embedded_shaders::BindingKind::Texture, composite_src, 0u, 0u},
                        {2u, 0u, embedded_shaders::BindingKind::Sampler, atlas_sampler_, 0u, 0u},
                    };
                    DongGpuDrawDescV2 d2{};
                    d2.pipeline = filter_blur_pipeline_;
                    d2.bindings = b2;
                    d2.binding_count = 3u;
                    d2.vertex_count = 4u;
                    d2.instance_count = 1u;
                    ops_.draw_instanced(ops_.user_data, &d2);
                    ++last_stats_.layer_composites;
                    break;
                }

                openPassIfNeeded(parent, false, kTransparent);

                DongGpuBindingV2 bindings[6] = {
                    {0u, 0u, embedded_shaders::BindingKind::ConstantBuffer, uniform_alloc.handle, parent.uniform_offset, sizeof(DongGpuUniformsV2)},
                    {1u, 0u, embedded_shaders::BindingKind::Buffer, uber_alloc.handle, finished.layer_info.composite_uber_offset, sizeof(DongUberQuadInstanceV2)},
                    {2u, 0u, embedded_shaders::BindingKind::Buffer, stop_buf, stop_off, stop_sz},
                    {3u, 0u, embedded_shaders::BindingKind::Buffer, ns_buf, ns_off, ns_sz},
                    {4u, 0u, embedded_shaders::BindingKind::Texture, finished.rt, 0u, 0u},
                    {5u, 0u, embedded_shaders::BindingKind::Sampler, atlas_sampler_, 0u, 0u},
                };
                DongGpuDrawDescV2 draw{};
                draw.pipeline = uber_pipeline_;
                draw.bindings = bindings;
                draw.binding_count = 6u;
                draw.vertex_count = 4u;
                draw.instance_count = 1u;
                draw.first_instance = 0u;
                ops_.draw_instanced(ops_.user_data, &draw);
                ++last_stats_.layer_composites;
                break;
            }

            case render::v2::GPUCommandKindV2::HostView:
                if (host_view_fn_) {
                    // Close active render pass so host callback may safely issue copy/render passes.
                    if (pass_open) {
                        ops_.end_render_pass(ops_.user_data);
                        pass_open = false;
                    }
                    host_view_fn_(host_view_user_, cmd.count, cmd.data.raw);
                }
                ++last_stats_.host_views;
                break;

            case render::v2::GPUCommandKindV2::VideoYuvDraw: {
                const auto& slice = cmd_slices[i];
                if (slice.count == 0 || !video_yuv_pipeline_ || !resolve_video_fn_) break;
                DongGpuHandleV2 planes[3] = {kInvalidGpuHandleV2, kInvalidGpuHandleV2, kInvalidGpuHandleV2};
                if (!resolve_video_fn_(resolve_video_user_, cmd.resource_id, planes) || !planes[0]) {
                    break;
                }
                const DongGpuHandleV2 tex_y = planes[0];
                const DongGpuHandleV2 tex_u = planes[1] ? planes[1] : white_atlas_tex_;
                const DongGpuHandleV2 tex_v = planes[2] ? planes[2] : white_atlas_tex_;
                openPassIfNeeded(active, false, kTransparent);

                DongGpuBindingV2 bindings[6] = {
                    {0u, 0u, embedded_shaders::BindingKind::ConstantBuffer, uniform_alloc.handle, active.uniform_offset, sizeof(DongGpuUniformsV2)},
                    {1u, 0u, embedded_shaders::BindingKind::Buffer, video_alloc.handle, slice.offset, slice.size},
                    {2u, 0u, embedded_shaders::BindingKind::Texture, tex_y, 0u, 0u},
                    {3u, 0u, embedded_shaders::BindingKind::Texture, tex_u, 0u, 0u},
                    {4u, 0u, embedded_shaders::BindingKind::Texture, tex_v, 0u, 0u},
                    {5u, 0u, embedded_shaders::BindingKind::Sampler, atlas_sampler_, 0u, 0u},
                };
                DongGpuDrawDescV2 draw{};
                draw.pipeline = video_yuv_pipeline_;
                draw.bindings = bindings;
                draw.binding_count = 6u;
                draw.vertex_count = 4u;
                draw.instance_count = 1u;
                draw.first_instance = 0u;
                ops_.draw_instanced(ops_.user_data, &draw);
                ++last_stats_.uber_draws;
                break;
            }

            case render::v2::GPUCommandKindV2::BackdropFilter: {
                const auto& slice = cmd_slices[i];
                if (slice.count == 0 || !filter_blur_pipeline_ || !ops_.copy_texture_subrect ||
                    !filter_uniform_alloc.handle || !active.rt) {
                    break;
                }
                if (pass_open) {
                    ops_.end_render_pass(ops_.user_data);
                    pass_open = false;
                }
                const size_t snap_idx = acquireLayerRt(active.w, active.h);
                if (snap_idx == SIZE_MAX) break;
                used_pool_rts.push_back(snap_idx);
                DongGpuHandleV2 snap_rt = layer_rt_pool_[snap_idx].handle;
                ops_.copy_texture_subrect(ops_.user_data, active.rt, 0u, 0u, snap_rt, 0u, 0u, active.w, active.h);

                DongGpuHandleV2 pass2_src = snap_rt;
                if (slice.count == 2u) {
                    const size_t tmp_idx = acquireLayerRt(active.w, active.h);
                    if (tmp_idx != SIZE_MAX) {
                        used_pool_rts.push_back(tmp_idx);
                        DongGpuHandleV2 tmp_rt = layer_rt_pool_[tmp_idx].handle;
                        ops_.begin_render_pass(ops_.user_data, tmp_rt, kTransparent, true, active.w, active.h);
                        ++last_stats_.render_passes;
                        ops_.set_scissor(ops_.user_data, nullptr);
                        DongGpuBindingV2 b1[3] = {
                            {0u, 0u, embedded_shaders::BindingKind::ConstantBuffer, filter_uniform_alloc.handle, slice.offset, sizeof(DongFilterUniformsV2)},
                            {1u, 0u, embedded_shaders::BindingKind::Texture, snap_rt, 0u, 0u},
                            {2u, 0u, embedded_shaders::BindingKind::Sampler, atlas_sampler_, 0u, 0u},
                        };
                        DongGpuDrawDescV2 d1{};
                        d1.pipeline = filter_blur_pipeline_;
                        d1.bindings = b1;
                        d1.binding_count = 3u;
                        d1.vertex_count = 4u;
                        d1.instance_count = 1u;
                        ops_.draw_instanced(ops_.user_data, &d1);
                        ops_.end_render_pass(ops_.user_data);
                        pass2_src = tmp_rt;
                    }
                }

                openPassIfNeeded(active, false, kTransparent);
                DongGpuBindingV2 b2[3] = {
                    {0u, 0u, embedded_shaders::BindingKind::ConstantBuffer, filter_uniform_alloc.handle, slice.offset + slice.size, sizeof(DongFilterUniformsV2)},
                    {1u, 0u, embedded_shaders::BindingKind::Texture, pass2_src, 0u, 0u},
                    {2u, 0u, embedded_shaders::BindingKind::Sampler, atlas_sampler_, 0u, 0u},
                };
                DongGpuDrawDescV2 d2{};
                d2.pipeline = filter_blur_pipeline_;
                d2.bindings = b2;
                d2.binding_count = 3u;
                d2.vertex_count = 4u;
                d2.instance_count = 1u;
                ops_.draw_instanced(ops_.user_data, &d2);
                ++last_stats_.layer_composites;
                break;
            }
        }
    }

    if (pass_open) {
        ops_.end_render_pass(ops_.user_data);
        pass_open = false;
    }

    const uint64_t fence = ops_.submit_and_signal(ops_.user_data);
    // Never rewind last_submitted_fence_ when an empty frame returns completed_fence.
    const uint64_t effective_fence = std::max(last_submitted_fence_, fence);
    last_submitted_fence_ = effective_fence;
    last_stats_.fence = effective_fence;

    stampRingFence(uniform_ring_, temp_tag, effective_fence);
    stampRingFence(uber_ring_, temp_tag, effective_fence);
    stampRingFence(slug_ring_, temp_tag, effective_fence);
    stampRingFence(stop_ring_, temp_tag, effective_fence);
    stampRingFence(nine_slice_ring_, temp_tag, effective_fence);
    stampRingFence(clip_ring_, temp_tag, effective_fence);
    stampRingFence(video_ring_, temp_tag, effective_fence);
    stampRingFence(filter_uniform_ring_, temp_tag, effective_fence);
    for (size_t idx : used_pool_rts) {
        releaseLayerRt(idx, effective_fence);
    }

    return true;
}

bool GpuDriverV2::renderFrameOffscreen(const render::v2::GPUCommandStreamV2& stream,
                                       render::slug::SlugCacheV2* slug_cache,
                                       DongGpuHandleV2 offscreen_rt,
                                       uint32_t width, uint32_t height,
                                       const float clear_color[4],
                                       bool clear) {
    if (!offscreen_rt) {
        return false;
    }
    return renderFrame(stream, slug_cache, width, height, offscreen_rt, clear_color, clear);
}

} // namespace dong::gpu_backend::v2
