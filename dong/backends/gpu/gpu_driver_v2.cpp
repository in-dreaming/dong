#include "gpu_driver_v2.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace dong::gpu_backend::v2 {

namespace {

inline size_t alignUp(size_t value, size_t alignment) noexcept {
    if (alignment <= 1u) return value;
    const size_t mask = alignment - 1u;
    return (value + mask) & ~mask;
}

inline uint32_t alignUpU32(uint32_t value, uint32_t alignment) noexcept {
    if (alignment <= 1u) return value;
    const uint32_t mask = alignment - 1u;
    return (value + mask) & ~mask;
}

inline void setIdentityMat4(float m[16]) noexcept {
    std::memset(m, 0, sizeof(float) * 16u);
    m[0] = m[5] = m[10] = m[15] = 1.0f;
}

inline bool isPureTranslationMat4(const float m[16]) noexcept {
    return std::fabs(m[0] - 1.0f) <= 1e-5f && std::fabs(m[1]) <= 1e-5f &&
           std::fabs(m[2]) <= 1e-5f && std::fabs(m[3]) <= 1e-5f &&
           std::fabs(m[4]) <= 1e-5f && std::fabs(m[5] - 1.0f) <= 1e-5f &&
           std::fabs(m[6]) <= 1e-5f && std::fabs(m[7]) <= 1e-5f &&
           std::fabs(m[8]) <= 1e-5f && std::fabs(m[9]) <= 1e-5f &&
           std::fabs(m[10] - 1.0f) <= 1e-5f && std::fabs(m[11]) <= 1e-5f &&
           std::fabs(m[14]) <= 1e-5f && std::fabs(m[15] - 1.0f) <= 1e-5f;
}

inline DongGpuUniformsV2 makeOrthoUniforms(uint32_t w, uint32_t h, float ox = 0.0f, float oy = 0.0f) noexcept {
    DongGpuUniformsV2 u{};
    const float fw = static_cast<float>(w > 0 ? w : 1u);
    const float fh = static_cast<float>(h > 0 ? h : 1u);
    u.viewport[0] = fw;
    u.viewport[1] = fh;
    u.viewport[2] = 1.0f / fw;
    u.viewport[3] = 1.0f / fh;
    setIdentityMat4(u.transform);
    u.transform[12] = -ox;
    u.transform[13] = -oy;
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

inline void transformPoint2D(const float m[16], float x, float y, float& out_x, float& out_y) noexcept {
    const float wx = m[0] * x + m[4] * y + m[12];
    const float wy = m[1] * x + m[5] * y + m[13];
    const float ww = m[3] * x + m[7] * y + m[15];
    const float inv_w = (std::fabs(ww) > 1e-6f) ? (1.0f / ww) : 1.0f;
    out_x = wx * inv_w;
    out_y = wy * inv_w;
}

struct Aabb2F {
    float x0 = std::numeric_limits<float>::infinity();
    float y0 = std::numeric_limits<float>::infinity();
    float x1 = -std::numeric_limits<float>::infinity();
    float y1 = -std::numeric_limits<float>::infinity();

    bool valid() const noexcept {
        return std::isfinite(x0) && std::isfinite(y0) &&
               std::isfinite(x1) && std::isfinite(y1) &&
               x1 > x0 && y1 > y0;
    }

    void includeRect(float rx0, float ry0, float rx1, float ry1) noexcept {
        if (!std::isfinite(rx0) || !std::isfinite(ry0) ||
            !std::isfinite(rx1) || !std::isfinite(ry1)) {
            return;
        }
        if (rx1 <= rx0 || ry1 <= ry0) return;
        x0 = std::min(x0, rx0);
        y0 = std::min(y0, ry0);
        x1 = std::max(x1, rx1);
        y1 = std::max(y1, ry1);
    }

    Aabb2F transformedBy(const float m[16]) const noexcept {
        if (!valid()) return {};
        const float cx[4] = {x0, x1, x1, x0};
        const float cy[4] = {y0, y0, y1, y1};
        Aabb2F out{};
        out.x0 = std::numeric_limits<float>::infinity();
        out.y0 = std::numeric_limits<float>::infinity();
        out.x1 = -std::numeric_limits<float>::infinity();
        out.y1 = -std::numeric_limits<float>::infinity();
        for (int i = 0; i < 4; ++i) {
            float tx = 0.0f, ty = 0.0f;
            transformPoint2D(m, cx[i], cy[i], tx, ty);
            out.x0 = std::min(out.x0, tx);
            out.y0 = std::min(out.y0, ty);
            out.x1 = std::max(out.x1, tx);
            out.y1 = std::max(out.y1, ty);
        }
        return out;
    }
};

inline size_t estimateTextureBytes(uint32_t w, uint32_t h, DongGpuTextureFormatV2 fmt) noexcept {
    size_t bpp = 4u;
    switch (fmt) {
        case DongGpuTextureFormatV2::RGBA8_UNORM:  bpp = 4u; break;
        case DongGpuTextureFormatV2::BGRA8_UNORM:  bpp = 4u; break;
        case DongGpuTextureFormatV2::RGBA16_FLOAT: bpp = 8u; break;
        case DongGpuTextureFormatV2::RG16_UINT:    bpp = 4u; break;
        case DongGpuTextureFormatV2::R8_UNORM:     bpp = 1u; break;
        case DongGpuTextureFormatV2::RG8_UNORM:    bpp = 2u; break;
    }
    return static_cast<size_t>(w) * static_cast<size_t>(h) * bpp;
}

inline int64_t clampFloatToI64(float v, int64_t lo, int64_t hi) noexcept {
    if (!std::isfinite(v)) return lo;
    const double d = static_cast<double>(v);
    if (d <= static_cast<double>(lo)) return lo;
    if (d >= static_cast<double>(hi)) return hi;
    return static_cast<int64_t>(d);
}

inline DongGpuScissorV2 clampScissorTransformed(const render::v2::GPUCommandV2::Payload& p,
                                                const float local_to_rt[16],
                                                uint32_t rt_w, uint32_t rt_h) noexcept {
    Aabb2F src{};
    src.x0 = p.rect.x0;
    src.y0 = p.rect.y0;
    src.x1 = p.rect.x1;
    src.y1 = p.rect.y1;
    const Aabb2F tr = (src.x1 > src.x0 && src.y1 > src.y0)
                          ? src.transformedBy(local_to_rt)
                          : Aabb2F{0.0f, 0.0f, 0.0f, 0.0f};
    const int64_t max_w = static_cast<int64_t>(rt_w);
    const int64_t max_h = static_cast<int64_t>(rt_h);
    const int64_t x0 = clampFloatToI64(std::floor(tr.x0), 0, max_w);
    const int64_t y0 = clampFloatToI64(std::floor(tr.y0), 0, max_h);
    const int64_t x1 = std::max(x0, clampFloatToI64(std::ceil(tr.x1), 0, max_w));
    const int64_t y1 = std::max(y0, clampFloatToI64(std::ceil(tr.y1), 0, max_h));
    DongGpuScissorV2 sc{};
    sc.x = static_cast<int32_t>(x0);
    sc.y = static_cast<int32_t>(y0);
    sc.w = static_cast<uint32_t>(x1 - x0);
    sc.h = static_cast<uint32_t>(y1 - y0);
    return sc;
}

inline bool clipMatchesInstance(const DongClipRectV2& c,
                                const float rect[4],
                                const float radii[4]) noexcept {
    return std::fabs(c.rect[0] - rect[0]) <= 1e-3f &&
           std::fabs(c.rect[1] - rect[1]) <= 1e-3f &&
           std::fabs(c.rect[2] - rect[2]) <= 1e-3f &&
           std::fabs(c.rect[3] - rect[3]) <= 1e-3f &&
           std::fabs(c.radii[0] - radii[0]) <= 1e-3f &&
           std::fabs(c.radii[1] - radii[1]) <= 1e-3f &&
           std::fabs(c.radii[2] - radii[2]) <= 1e-3f &&
           std::fabs(c.radii[3] - radii[3]) <= 1e-3f;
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
    white_desc.render_target = DONG_FALSE;
    white_desc.enable_mipmaps = DONG_FALSE;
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
    frame_counter_ = 0u;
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
    uber_desc.vs_code = {uber_vs.data, uber_vs.size};
    uber_desc.fs_code = {uber_fs.data, uber_fs.size};
    uber_desc.vs_entry = "vsMain";
    uber_desc.fs_entry = "fsMain";
    uber_desc.bindings = reinterpret_cast<const DongGpuShaderBindingDescV2*>(uber_shader_->bindings);
    uber_desc.binding_count = uber_shader_->binding_count;
    uber_desc.blend_mode = DongGpuBlendModeV2::PremulAlpha;
    uber_desc.color_format = cfg_.color_format;
    uber_desc.triangle_strip = DONG_TRUE;
    uber_pipeline_ = ops_.create_pipeline(ops_.user_data, &uber_desc);
    if (!uber_pipeline_) {
        return false;
    }

    DongGpuPipelineDescV2 slug_desc{};
    slug_desc.name = "slug_text_v2";
    slug_desc.vs_code = {slug_vs.data, slug_vs.size};
    slug_desc.fs_code = {slug_fs.data, slug_fs.size};
    slug_desc.vs_entry = "vsMain";
    slug_desc.fs_entry = "fsMain";
    slug_desc.bindings = reinterpret_cast<const DongGpuShaderBindingDescV2*>(slug_shader_->bindings);
    slug_desc.binding_count = slug_shader_->binding_count;
    slug_desc.blend_mode = DongGpuBlendModeV2::PremulAlpha;
    slug_desc.color_format = cfg_.color_format;
    slug_desc.triangle_strip = DONG_TRUE;
    slug_pipeline_ = ops_.create_pipeline(ops_.user_data, &slug_desc);
    if (!slug_pipeline_) {
        return false;
    }

    video_yuv_shader_ = embedded_shaders::findShader("video_yuv_v2.slang");
    if (video_yuv_shader_) {
        const auto v_vs = embedded_shaders::findBlob(
            video_yuv_shader_, "vsMain", embedded_shaders::ShaderStage::Vertex, cfg_.shader_target);
        const auto v_fs = embedded_shaders::findBlob(
            video_yuv_shader_, "fsMain", embedded_shaders::ShaderStage::Fragment, cfg_.shader_target);
        if (v_vs.data && v_fs.data) {
            DongGpuPipelineDescV2 vdesc{};
            vdesc.name = "video_yuv_v2";
            vdesc.vs_code = {v_vs.data, v_vs.size};
            vdesc.fs_code = {v_fs.data, v_fs.size};
            vdesc.vs_entry = "vsMain";
            vdesc.fs_entry = "fsMain";
            vdesc.bindings = reinterpret_cast<const DongGpuShaderBindingDescV2*>(video_yuv_shader_->bindings);
            vdesc.binding_count = video_yuv_shader_->binding_count;
            vdesc.blend_mode = DongGpuBlendModeV2::PremulAlpha;
            vdesc.color_format = cfg_.color_format;
            vdesc.triangle_strip = DONG_TRUE;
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
            fdesc.vs_code = {f_vs.data, f_vs.size};
            fdesc.fs_code = {f_fs.data, f_fs.size};
            fdesc.vs_entry = "vsMain";
            fdesc.fs_entry = "fsMain";
            fdesc.bindings = reinterpret_cast<const DongGpuShaderBindingDescV2*>(filter_blur_shader_->bindings);
            fdesc.binding_count = filter_blur_shader_->binding_count;
            fdesc.blend_mode = DongGpuBlendModeV2::PremulAlpha;
            fdesc.color_format = cfg_.color_format;
            fdesc.triangle_strip = DONG_TRUE;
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

    if (bytes <= ring.capacity && !overlaps(0u, bytes)) {
        ring.write_cursor = bytes;
        ring.in_flight.push_back({0u, bytes, frame_fence_tag});
        return {ring.handle, 0u, bytes};
    }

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

size_t GpuDriverV2::pooledLayerRtBytes() const noexcept {
    size_t total = 0u;
    for (const auto& rt : layer_rt_pool_) {
        total += rt.byte_size;
    }
    return total;
}

void GpuDriverV2::evictLayerRtPoolLru() {
    if (!ops_.destroy_texture || layer_rt_pool_.empty()) return;

    // 1. Evict stale idle RTs untouched across window resizes / inactive animations.
    if (cfg_.layer_rt_idle_frames_before_evict > 0u) {
        size_t keep = 0u;
        for (size_t i = 0; i < layer_rt_pool_.size(); ++i) {
            auto& rt = layer_rt_pool_[i];
            if (!rt.in_use && frame_counter_ > rt.last_used_frame &&
                (frame_counter_ - rt.last_used_frame) > cfg_.layer_rt_idle_frames_before_evict) {
                if (rt.handle) ops_.destroy_texture(ops_.user_data, rt.handle);
                ++last_stats_.layer_rts_evicted;
            } else {
                layer_rt_pool_[keep++] = rt;
            }
        }
        layer_rt_pool_.resize(keep);
    }

    // 2. Enforce strict count & VRAM byte caps by evicting least-recently-used idle RTs.
    const size_t max_count = cfg_.max_pooled_layer_rts;
    const size_t max_bytes = cfg_.max_pooled_layer_rt_bytes;
    while ((max_count > 0u && layer_rt_pool_.size() > max_count) ||
           (max_bytes > 0u && pooledLayerRtBytes() > max_bytes)) {
        size_t victim = SIZE_MAX;
        uint64_t oldest_frame = UINT64_MAX;
        size_t largest_bytes = 0u;
        for (size_t i = 0; i < layer_rt_pool_.size(); ++i) {
            const auto& rt = layer_rt_pool_[i];
            if (rt.in_use) continue;
            if (rt.last_used_frame < oldest_frame ||
                (rt.last_used_frame == oldest_frame && rt.byte_size > largest_bytes)) {
                oldest_frame = rt.last_used_frame;
                largest_bytes = rt.byte_size;
                victim = i;
            }
        }
        if (victim == SIZE_MAX) {
            break; // All remaining RTs are actively in flight on the GPU.
        }
        if (layer_rt_pool_[victim].handle) {
            ops_.destroy_texture(ops_.user_data, layer_rt_pool_[victim].handle);
        }
        layer_rt_pool_.erase(layer_rt_pool_.begin() + static_cast<std::ptrdiff_t>(victim));
        ++last_stats_.layer_rts_evicted;
    }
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
    evictLayerRtPoolLru();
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
        desc.render_target = DONG_FALSE;
        desc.enable_mipmaps = DONG_FALSE;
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
        desc.render_target = DONG_FALSE;
        desc.enable_mipmaps = DONG_FALSE;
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
            rt.last_used_frame = frame_counter_;
            return i;
        }
    }

    // Before allocating a new RT, evict an idle pooled RT if we are already at the pool cap.
    const size_t new_bytes = estimateTextureBytes(w, h, cfg_.color_format);
    while (!layer_rt_pool_.empty() && ops_.destroy_texture &&
           ((cfg_.max_pooled_layer_rts > 0u && layer_rt_pool_.size() >= cfg_.max_pooled_layer_rts) ||
            (cfg_.max_pooled_layer_rt_bytes > 0u &&
             pooledLayerRtBytes() + new_bytes > cfg_.max_pooled_layer_rt_bytes))) {
        size_t victim = SIZE_MAX;
        uint64_t oldest_frame = UINT64_MAX;
        size_t largest_bytes = 0u;
        for (size_t i = 0; i < layer_rt_pool_.size(); ++i) {
            const auto& rt = layer_rt_pool_[i];
            if (rt.in_use) continue;
            if (rt.last_used_frame < oldest_frame ||
                (rt.last_used_frame == oldest_frame && rt.byte_size > largest_bytes)) {
                oldest_frame = rt.last_used_frame;
                largest_bytes = rt.byte_size;
                victim = i;
            }
        }
        if (victim == SIZE_MAX) break;
        if (layer_rt_pool_[victim].handle) {
            ops_.destroy_texture(ops_.user_data, layer_rt_pool_[victim].handle);
        }
        layer_rt_pool_.erase(layer_rt_pool_.begin() + static_cast<std::ptrdiff_t>(victim));
        ++last_stats_.layer_rts_evicted;
    }

    DongGpuTextureDescV2 desc{};
    desc.width = w;
    desc.height = h;
    desc.format = cfg_.color_format;
    desc.render_target = DONG_TRUE;
    desc.enable_mipmaps = DONG_FALSE;
    desc.debug_name = "dong_layer_rt_pool";
    DongGpuHandleV2 handle = ops_.create_texture(ops_.user_data, &desc);
    if (!handle) {
        return SIZE_MAX;
    }
    LayerRtEntry entry{};
    entry.handle = handle;
    entry.width = w;
    entry.height = h;
    entry.byte_size = estimateTextureBytes(w, h, cfg_.color_format);
    entry.last_used_frame = frame_counter_;
    entry.in_use = true;
    layer_rt_pool_.push_back(entry);
    return layer_rt_pool_.size() - 1u;
}

void GpuDriverV2::releaseLayerRt(size_t pool_idx, uint64_t fence) {
    if (pool_idx < layer_rt_pool_.size()) {
        layer_rt_pool_[pool_idx].last_fence = fence;
        layer_rt_pool_[pool_idx].last_used_frame = frame_counter_;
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

    ++frame_counter_;
    last_stats_ = {};
    reapCompleted();

    const uint64_t temp_tag = next_temp_fence_tag_++;
    const size_t align = cfg_.buffer_offset_alignment;
    bool copy_open = false;

    // 1. Upload only dirty Slug FP16 curve / RG16_UINT band rows in CopyPass.
    if (slug_cache) {
        uploadSlugDirtyRows(*slug_cache, copy_open);
    }

    // 2. Plan tight offscreen layer bounds (bottom-up across nested BeginLayer..EndLayer)
    //    and Dual-Kawase / 13-tap Gaussian blur chains before allocating ring slices.
    auto buildBlurChainPlan = [](const render::v2::FilterEffectV2& fe,
                                 uint32_t src_w, uint32_t src_h) noexcept -> BlurChainPlan {
        BlurChainPlan plan{};
        if (fe.blur_radius <= 0.05f) {
            plan.mode = 0u;
            plan.pass_count = 1u;
            return plan;
        }
        if (fe.blur_radius <= 4.0f || (src_w < 8u && src_h < 8u)) {
            plan.mode = 1u;
            plan.pass_count = 2u;
            return plan;
        }
        plan.mode = 2u;
        const float sigma = 0.5f * fe.blur_radius;
        uint32_t levels = 2u;
        while (levels < kMaxKawaseLevels) {
            const float unit_sigma = std::sqrt((35.0f / 72.0f) *
                                               static_cast<float>((1u << (2u * levels)) - 1u));
            if (sigma <= unit_sigma * 1.20f) {
                break;
            }
            if ((src_w >> (levels + 1u)) < 2u && (src_h >> (levels + 1u)) < 2u) {
                break;
            }
            ++levels;
        }
        const float unit_sigma = std::sqrt((35.0f / 72.0f) *
                                           static_cast<float>((1u << (2u * levels)) - 1u));
        plan.kawase_levels = static_cast<uint8_t>(levels);
        plan.pass_count = static_cast<uint8_t>(2u * levels);
        plan.kawase_scale = std::clamp(sigma / std::max(unit_sigma, 1e-4f), 0.5f, 1.65f);
        uint32_t pw = src_w;
        uint32_t ph = src_h;
        for (uint32_t l = 0u; l < levels; ++l) {
            pw = std::max(1u, (pw + 1u) >> 1u);
            ph = std::max(1u, (ph + 1u) >> 1u);
            plan.level_w[l] = pw;
            plan.level_h[l] = ph;
        }
        return plan;
    };

    struct LayerBuildNode {
        size_t cmd_index = 0;
        int32_t parent_layer = -1;
        uint32_t transform_index = 0;
        uint16_t filter_index = render::v2::kNoFilterIndexU16;
        uint32_t clip_index = DONG_NO_CLIP_INDEX;
        uint64_t layer_id = 0;
        float opacity = 1.0f;
        Aabb2F pre_aabb{};
        Aabb2F declared_aabb{};
        bool has_content = false;
        bool anc_pure_translation = true;
        float anc_tx = 0.0f;
        float anc_ty = 0.0f;
    };

    std::vector<LayerBuildNode> layer_nodes;
    std::vector<int32_t> open_layer_stack;
    std::vector<int32_t> cmd_parent_layer(stream.commands.size(), -1);

    size_t uber_batch_count = 0;
    size_t uber_total_bytes = 0;
    size_t slug_batch_count = 0;
    size_t slug_total_bytes = 0;
    size_t video_draw_count = 0;
    size_t video_total_bytes = 0;

    for (size_t i = 0; i < stream.commands.size(); ++i) {
        const auto& cmd = stream.commands[i];
        const int32_t cur_layer = open_layer_stack.empty() ? -1 : open_layer_stack.back();
        cmd_parent_layer[i] = cur_layer;

        if (cmd.kind == render::v2::GPUCommandKindV2::UberQuadBatch && cmd.count > 0 &&
            cmd.offset < stream.uber_instances.size()) {
            const uint32_t n = std::min<uint32_t>(
                cmd.count, static_cast<uint32_t>(stream.uber_instances.size() - cmd.offset));
            uber_total_bytes += alignUp(static_cast<size_t>(n) * sizeof(DongUberQuadInstanceV2), align);
            ++uber_batch_count;
            if (cur_layer >= 0) {
                auto& lnode = layer_nodes[static_cast<size_t>(cur_layer)];
                lnode.has_content = true;
                auto& aabb = lnode.pre_aabb;
                for (uint32_t k = 0; k < n; ++k) {
                    const auto& inst = stream.uber_instances[cmd.offset + k];
                    float x0 = inst.rect[0];
                    float y0 = inst.rect[1];
                    float x1 = x0 + inst.rect[2];
                    float y1 = y0 + inst.rect[3];
                    const uint32_t mat = static_cast<uint32_t>(inst.params[0] + 0.5f);
                    if (mat == DONG_UBER_MAT_OUTER_BOX_SHADOW) {
                        const float pad = inst.params[2] * 3.0f + std::max(inst.params[3], 0.0f) + 2.0f;
                        const float ox = std::fabs(inst.uv_or_grad[0]);
                        const float oy = std::fabs(inst.uv_or_grad[1]);
                        x0 -= pad + ox;
                        x1 += pad + ox;
                        y0 -= pad + oy;
                        y1 += pad + oy;
                    }
                    if (inst.clip_rect[2] > inst.clip_rect[0] && inst.clip_rect[3] > inst.clip_rect[1]) {
                        x0 = std::max(x0, inst.clip_rect[0]);
                        y0 = std::max(y0, inst.clip_rect[1]);
                        x1 = std::min(x1, inst.clip_rect[2]);
                        y1 = std::min(y1, inst.clip_rect[3]);
                    }
                    aabb.includeRect(x0, y0, x1, y1);
                }
            }
        } else if (cmd.kind == render::v2::GPUCommandKindV2::SlugTextBatch && cmd.count > 0 &&
                   cmd.offset < stream.slug_instances.size()) {
            const uint32_t n = std::min<uint32_t>(
                cmd.count, static_cast<uint32_t>(stream.slug_instances.size() - cmd.offset));
            slug_total_bytes += alignUp(static_cast<size_t>(n) * sizeof(DongSlugGlyphInstanceV2), align);
            ++slug_batch_count;
            if (cur_layer >= 0) {
                auto& lnode = layer_nodes[static_cast<size_t>(cur_layer)];
                lnode.has_content = true;
                auto& aabb = lnode.pre_aabb;
                for (uint32_t k = 0; k < n; ++k) {
                    const auto& g = stream.slug_instances[cmd.offset + k];
                    aabb.includeRect(g.rect[0], g.rect[1],
                                     g.rect[0] + g.rect[2],
                                     g.rect[1] + g.rect[3]);
                }
            }
        } else if (cmd.kind == render::v2::GPUCommandKindV2::BeginLayer) {
            LayerBuildNode node{};
            node.cmd_index = i;
            node.parent_layer = cur_layer;
            node.transform_index = cmd.resource_id;
            node.filter_index = cmd.reserved;
            node.clip_index = cmd.offset;
            node.layer_id = cmd.data.layer.layer_id;
            node.opacity = std::clamp(cmd.data.layer.opacity, 0.0f, 1.0f);
            if (cmd.data.layer.pad > 0u && (cmd.data.layer.pad - 1u) < stream.layer_bounds.size()) {
                const auto& lb = stream.layer_bounds[cmd.data.layer.pad - 1u];
                node.declared_aabb.includeRect(lb.x, lb.y, lb.x + lb.w, lb.y + lb.h);
            }
            if (cur_layer >= 0) {
                const auto& pnode = layer_nodes[static_cast<size_t>(cur_layer)];
                if (pnode.anc_pure_translation) {
                    if (pnode.transform_index < stream.transforms.size()) {
                        const float* pm = stream.transforms[pnode.transform_index].m;
                        if (isPureTranslationMat4(pm)) {
                            node.anc_pure_translation = true;
                            node.anc_tx = pnode.anc_tx + pm[12];
                            node.anc_ty = pnode.anc_ty + pm[13];
                        } else {
                            node.anc_pure_translation = false;
                        }
                    } else {
                        node.anc_pure_translation = true;
                        node.anc_tx = pnode.anc_tx;
                        node.anc_ty = pnode.anc_ty;
                    }
                } else {
                    node.anc_pure_translation = false;
                }
            }
            const int32_t new_idx = static_cast<int32_t>(layer_nodes.size());
            layer_nodes.push_back(node);
            open_layer_stack.push_back(new_idx);
        } else if (cmd.kind == render::v2::GPUCommandKindV2::EndLayer) {
            if (!open_layer_stack.empty()) {
                open_layer_stack.pop_back();
            }
        } else if (cmd.kind == render::v2::GPUCommandKindV2::VideoYuvDraw && cmd.count > 0 &&
                   cmd.offset < stream.video_instances.size()) {
            video_total_bytes += alignUp(sizeof(DongVideoYuvInstanceV2), align);
            ++video_draw_count;
            if (cur_layer >= 0) {
                auto& lnode = layer_nodes[static_cast<size_t>(cur_layer)];
                lnode.has_content = true;
                const auto& vi = stream.video_instances[cmd.offset];
                lnode.pre_aabb.includeRect(
                    vi.rect[0], vi.rect[1], vi.rect[0] + vi.rect[2], vi.rect[1] + vi.rect[3]);
            }
        } else if (cmd.kind == render::v2::GPUCommandKindV2::BackdropFilter &&
                   cmd.offset < stream.backdrop_filters.size()) {
            if (cur_layer >= 0) {
                auto& lnode = layer_nodes[static_cast<size_t>(cur_layer)];
                lnode.has_content = true;
                const auto& bf = stream.backdrop_filters[cmd.offset];
                lnode.pre_aabb.includeRect(
                    bf.rect.x, bf.rect.y, bf.rect.x + bf.rect.w, bf.rect.y + bf.rect.h);
            }
        } else if (cmd.kind == render::v2::GPUCommandKindV2::HostView) {
            if (cur_layer >= 0) {
                auto& lnode = layer_nodes[static_cast<size_t>(cur_layer)];
                lnode.has_content = true;
                lnode.pre_aabb.includeRect(
                    cmd.data.rect.x0, cmd.data.rect.y0, cmd.data.rect.x1, cmd.data.rect.y1);
            }
        }
    }

    const size_t layer_count = layer_nodes.size();
    std::vector<ActiveLayer> layer_meta(layer_count);
    size_t filter_uniform_count = 0u;
    const uint32_t max_rt_dim = std::max<uint32_t>(std::max(viewport_w, viewport_h) * 2u, 4096u);

    // Resolve tight layer bounds bottom-up so parent layers enclose transformed/blurred child layers.
    for (size_t rev = layer_count; rev > 0u; --rev) {
        const size_t li = rev - 1u;
        auto& node = layer_nodes[li];
        ActiveLayer layer{};
        layer.layer_id = node.layer_id;
        layer.opacity = node.opacity;
        layer.transform_index = node.transform_index;

        float m_local[16];
        if (node.transform_index < stream.transforms.size()) {
            std::memcpy(m_local, stream.transforms[node.transform_index].m, sizeof(m_local));
        } else {
            setIdentityMat4(m_local);
        }

        const bool has_fe = (node.filter_index != render::v2::kNoFilterIndexU16 &&
                             node.filter_index < stream.filters.size());
        const float blur_r = has_fe ? stream.filters[node.filter_index].blur_radius : 0.0f;
        const float pad = (blur_r > 0.05f) ? (std::ceil(blur_r * 2.5f) + 4.0f) : 2.0f;

        if (node.has_content && !node.pre_aabb.valid() && node.declared_aabb.valid()) {
            node.pre_aabb = node.declared_aabb;
        } else if (node.has_content && node.declared_aabb.valid()) {
            node.pre_aabb.includeRect(node.declared_aabb.x0, node.declared_aabb.y0,
                                      node.declared_aabb.x1, node.declared_aabb.y1);
        }

        if (!node.has_content || !node.pre_aabb.valid()) {
            layer.empty_cull = true;
            layer.width = 1u;
            layer.height = 1u;
            setIdentityMat4(layer.local_to_rt);
        } else {
            Aabb2F post = node.pre_aabb.transformedBy(m_local);
            post.x0 -= pad;
            post.y0 -= pad;
            post.x1 += pad;
            post.y1 += pad;

            if (node.clip_index != DONG_NO_CLIP_INDEX && node.clip_index < stream.clips.size()) {
                const auto& pc = stream.clips[node.clip_index];
                if (pc.rect[2] > pc.rect[0] && pc.rect[3] > pc.rect[1]) {
                    post.x0 = std::max(post.x0, pc.rect[0] - pad);
                    post.y0 = std::max(post.y0, pc.rect[1] - pad);
                    post.x1 = std::min(post.x1, pc.rect[2] + pad);
                    post.y1 = std::min(post.y1, pc.rect[3] + pad);
                }
            }
            if (node.anc_pure_translation && viewport_w > 0u && viewport_h > 0u) {
                const float vx0 = -node.anc_tx - pad;
                const float vy0 = -node.anc_ty - pad;
                const float vx1 = static_cast<float>(viewport_w) - node.anc_tx + pad;
                const float vy1 = static_cast<float>(viewport_h) - node.anc_ty + pad;
                post.x0 = std::max(post.x0, vx0);
                post.y0 = std::max(post.y0, vy0);
                post.x1 = std::min(post.x1, vx1);
                post.y1 = std::min(post.y1, vy1);
            }

            if (post.x1 <= post.x0 || post.y1 <= post.y0) {
                layer.empty_cull = true;
                layer.width = 1u;
                layer.height = 1u;
                setIdentityMat4(layer.local_to_rt);
            } else {
                const float ox = std::floor(post.x0);
                const float oy = std::floor(post.y0);
                const float raw_w = std::min(std::ceil(post.x1) - ox, static_cast<float>(max_rt_dim));
                const float raw_h = std::min(std::ceil(post.y1) - oy, static_cast<float>(max_rt_dim));
                layer.origin_x = ox;
                layer.origin_y = oy;
                layer.width = std::min(alignUpU32(std::max<uint32_t>(static_cast<uint32_t>(raw_w), 1u), 16u), max_rt_dim);
                layer.height = std::min(alignUpU32(std::max<uint32_t>(static_cast<uint32_t>(raw_h), 1u), 16u), max_rt_dim);

                float shift[16];
                setIdentityMat4(shift);
                shift[12] = -ox;
                shift[13] = -oy;
                multiplyMat4ColumnMajor(shift, m_local, layer.local_to_rt);
            }
        }

        if (!layer.empty_cull && has_fe) {
            layer.has_filter = true;
            layer.filter_plan = buildBlurChainPlan(stream.filters[node.filter_index], layer.width, layer.height);
            filter_uniform_count += layer.filter_plan.pass_count;
        }
        if (!layer.empty_cull && node.parent_layer >= 0) {
            auto& pnode = layer_nodes[static_cast<size_t>(node.parent_layer)];
            pnode.has_content = true;
            pnode.pre_aabb.includeRect(
                layer.origin_x, layer.origin_y,
                layer.origin_x + static_cast<float>(layer.width),
                layer.origin_y + static_cast<float>(layer.height));
        }
        layer_meta[li] = layer;
    }

    // Pre-plan BackdropFilter tight subrect copies & blur chains.
    std::vector<BlurChainPlan> backdrop_plans(stream.commands.size());
    for (size_t i = 0; i < stream.commands.size(); ++i) {
        const auto& cmd = stream.commands[i];
        if (cmd.kind != render::v2::GPUCommandKindV2::BackdropFilter ||
            cmd.offset >= stream.backdrop_filters.size()) {
            continue;
        }
        const auto& bf = stream.backdrop_filters[cmd.offset];
        if (bf.filter_index >= stream.filters.size()) continue;
        const auto& fe = stream.filters[bf.filter_index];

        const int32_t pl = cmd_parent_layer[i];
        uint32_t parent_w = viewport_w;
        uint32_t parent_h = viewport_h;
        float parent_to_rt[16];
        setIdentityMat4(parent_to_rt);
        if (pl >= 0) {
            if (layer_meta[static_cast<size_t>(pl)].empty_cull) continue;
            parent_w = layer_meta[static_cast<size_t>(pl)].width;
            parent_h = layer_meta[static_cast<size_t>(pl)].height;
            std::memcpy(parent_to_rt, layer_meta[static_cast<size_t>(pl)].local_to_rt, sizeof(parent_to_rt));
        }
        if (parent_w == 0u || parent_h == 0u) continue;

        Aabb2F local_bf{};
        local_bf.includeRect(bf.rect.x, bf.rect.y, bf.rect.x + bf.rect.w, bf.rect.y + bf.rect.h);
        Aabb2F rt_bf = local_bf.transformedBy(parent_to_rt);
        const float pad = (fe.blur_radius > 0.05f) ? (std::ceil(fe.blur_radius * 2.5f) + 4.0f) : 2.0f;
        int64_t cx0 = clampFloatToI64(std::floor(rt_bf.x0 - pad), 0, static_cast<int64_t>(parent_w));
        int64_t cy0 = clampFloatToI64(std::floor(rt_bf.y0 - pad), 0, static_cast<int64_t>(parent_h));
        int64_t cx1 = clampFloatToI64(std::ceil(rt_bf.x1 + pad), cx0, static_cast<int64_t>(parent_w));
        int64_t cy1 = clampFloatToI64(std::ceil(rt_bf.y1 + pad), cy0, static_cast<int64_t>(parent_h));
        uint32_t cw = static_cast<uint32_t>(cx1 - cx0);
        uint32_t ch = static_cast<uint32_t>(cy1 - cy0);
        if (cw == 0u || ch == 0u) continue;

        // Expand subrect inside parent RT to a 16px multiple when space allows (improves RT pool reuse & exact 2x pyramid steps).
        const uint32_t aligned_cw = std::min(alignUpU32(cw, 16u), parent_w);
        const uint32_t aligned_ch = std::min(alignUpU32(ch, 16u), parent_h);
        if (aligned_cw > cw) {
            const uint32_t extra = aligned_cw - cw;
            const uint32_t grow_right = std::min<uint32_t>(extra, parent_w - static_cast<uint32_t>(cx1));
            cx1 += grow_right;
            cx0 -= (extra - grow_right);
            cw = aligned_cw;
        }
        if (aligned_ch > ch) {
            const uint32_t extra = aligned_ch - ch;
            const uint32_t grow_down = std::min<uint32_t>(extra, parent_h - static_cast<uint32_t>(cy1));
            cy1 += grow_down;
            cy0 -= (extra - grow_down);
            ch = aligned_ch;
        }

        BlurChainPlan plan = buildBlurChainPlan(fe, cw, ch);
        plan.copy_x = static_cast<uint32_t>(cx0);
        plan.copy_y = static_cast<uint32_t>(cy0);
        plan.copy_w = cw;
        plan.copy_h = ch;
        filter_uniform_count += plan.pass_count;
        backdrop_plans[i] = plan;
    }

    const size_t composite_uber_bytes = layer_count * alignUp(sizeof(DongUberQuadInstanceV2), align);
    uber_total_bytes += composite_uber_bytes;

    const bool has_draws = (uber_batch_count > 0) || (slug_batch_count > 0) ||
                           (layer_count > 0) || (video_draw_count > 0) || (filter_uniform_count > 0);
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

    bool has_elliptical_stream_clips = false;
    for (size_t k = 0; k < stream.clip_flags.size() && k < stream.clips.size(); ++k) {
        if (stream.clip_flags[k] & render::v2::kItemFlagEllipticalRadii) {
            has_elliptical_stream_clips = true;
            break;
        }
    }

    if (clip_alloc.handle) {
        const size_t b = stream.clips.size() * sizeof(DongClipRectV2);
        ensureCopyPass(copy_open);
        if (has_elliptical_stream_clips) {
            clip_upload_scratch_ = stream.clips;
            for (size_t k = 0; k < clip_upload_scratch_.size() && k < stream.clip_flags.size(); ++k) {
                if (stream.clip_flags[k] & render::v2::kItemFlagEllipticalRadii) {
                    clip_upload_scratch_[k].radii[0] =
                        -(std::max(clip_upload_scratch_[k].radii[0], 0.0f) + 1.0f);
                }
            }
            ops_.upload_buffer_region(ops_.user_data, clip_alloc.handle, clip_alloc.offset,
                                      clip_upload_scratch_.data(), b);
        } else {
            ops_.upload_buffer_region(ops_.user_data, clip_alloc.handle, clip_alloc.offset,
                                      stream.clips.data(), b);
        }
        last_stats_.buffer_bytes_uploaded += b;
    }

    struct BatchSlice {
        size_t offset = 0;
        size_t size = 0;
        uint32_t count = 0;
    };
    std::vector<BatchSlice> cmd_slices(stream.commands.size());

    size_t uber_cursor = uber_alloc.offset;
    size_t slug_cursor = slug_alloc.offset;
    size_t uniform_cursor = uniform_alloc.offset;
    size_t video_cursor = video_alloc.offset;
    size_t filter_uniform_cursor = filter_uniform_alloc.offset;

    auto uploadBlurChainUniforms = [&](BlurChainPlan& plan,
                                       const render::v2::FilterEffectV2& fe,
                                       uint32_t src_w, uint32_t src_h,
                                       uint32_t dst_vp_w, uint32_t dst_vp_h,
                                       const float dst_transform[16],
                                       const render::v2::RectF& dst_rect,
                                       const render::v2::UvRectV2& final_uv,
                                       const render::v2::CornerRadiiV2& radii,
                                       const float clip_rect[4],
                                       const float clip_radii[4],
                                       float opacity,
                                       uint32_t final_extra_flags) {
        if (!filter_uniform_alloc.handle || plan.pass_count == 0u) return;
        ensureCopyPass(copy_open);
        plan.uniform_base_offset = filter_uniform_cursor;

        auto makeIntermediate = [](uint32_t out_w, uint32_t out_h,
                                   float step_x, float step_y,
                                   float blur_param, uint32_t flags) noexcept -> DongFilterUniformsV2 {
            DongFilterUniformsV2 u{};
            const float fw = static_cast<float>(out_w > 0u ? out_w : 1u);
            const float fh = static_cast<float>(out_h > 0u ? out_h : 1u);
            u.viewport[0] = fw;
            u.viewport[1] = fh;
            u.viewport[2] = 1.0f / fw;
            u.viewport[3] = 1.0f / fh;
            u.rect[0] = 0.0f;
            u.rect[1] = 0.0f;
            u.rect[2] = fw;
            u.rect[3] = fh;
            u.uv_rect[0] = 0.0f;
            u.uv_rect[1] = 0.0f;
            u.uv_rect[2] = 1.0f;
            u.uv_rect[3] = 1.0f;
            u.blur_dir_sigma[0] = step_x;
            u.blur_dir_sigma[1] = step_y;
            u.blur_dir_sigma[2] = blur_param;
            u.blur_dir_sigma[3] = static_cast<float>(flags);
            u.color_row0[0] = 1.0f;
            u.color_row1[1] = 1.0f;
            u.color_row2[2] = 1.0f;
            u.color_offset[3] = 1.0f;
            setIdentityMat4(u.transform);
            return u;
        };

        auto makeFinal = [&](float step_x, float step_y, float blur_param, uint32_t mode_flag) noexcept -> DongFilterUniformsV2 {
            DongFilterUniformsV2 u{};
            const float fw = static_cast<float>(dst_vp_w > 0u ? dst_vp_w : 1u);
            const float fh = static_cast<float>(dst_vp_h > 0u ? dst_vp_h : 1u);
            u.viewport[0] = fw;
            u.viewport[1] = fh;
            u.viewport[2] = 1.0f / fw;
            u.viewport[3] = 1.0f / fh;
            u.rect[0] = dst_rect.x;
            u.rect[1] = dst_rect.y;
            u.rect[2] = dst_rect.w;
            u.rect[3] = dst_rect.h;
            u.uv_rect[0] = final_uv.u0;
            u.uv_rect[1] = final_uv.v0;
            u.uv_rect[2] = final_uv.u1;
            u.uv_rect[3] = final_uv.v1;
            u.radii[0] = radii.tl;
            u.radii[1] = radii.tr;
            u.radii[2] = radii.br;
            u.radii[3] = radii.bl;
            if (clip_rect) std::memcpy(u.clip_rect, clip_rect, sizeof(u.clip_rect));
            if (clip_radii) std::memcpy(u.clip_radii, clip_radii, sizeof(u.clip_radii));
            u.blur_dir_sigma[0] = step_x;
            u.blur_dir_sigma[1] = step_y;
            u.blur_dir_sigma[2] = blur_param;
            const bool need_cm = fe.has_color_matrix || (opacity < 0.999f);
            const uint32_t flags = mode_flag | final_extra_flags |
                                   (need_cm ? DONG_FILTER_FLAG_APPLY_COLOR_MTX : 0u);
            u.blur_dir_sigma[3] = static_cast<float>(flags);
            std::memcpy(u.color_row0, fe.color_row0, sizeof(u.color_row0));
            std::memcpy(u.color_row1, fe.color_row1, sizeof(u.color_row1));
            std::memcpy(u.color_row2, fe.color_row2, sizeof(u.color_row2));
            std::memcpy(u.color_offset, fe.color_offset, sizeof(u.color_offset));
            u.color_offset[3] *= opacity;
            if (dst_transform) {
                std::memcpy(u.transform, dst_transform, sizeof(u.transform));
            } else {
                setIdentityMat4(u.transform);
            }
            return u;
        };

        auto emitUniform = [&](const DongFilterUniformsV2& u) {
            ops_.upload_buffer_region(ops_.user_data, filter_uniform_alloc.handle,
                                      filter_uniform_cursor, &u, sizeof(u));
            filter_uniform_cursor += filter_uniform_stride;
            last_stats_.buffer_bytes_uploaded += sizeof(u);
        };

        if (plan.mode == 0u) {
            emitUniform(makeFinal(0.0f, 0.0f, 0.0f, 0u));
        } else if (plan.mode == 1u) {
            const float inv_sw = 1.0f / static_cast<float>(src_w > 0u ? src_w : 1u);
            const float inv_sh = 1.0f / static_cast<float>(src_h > 0u ? src_h : 1u);
            emitUniform(makeIntermediate(src_w, src_h, inv_sw, 0.0f, fe.blur_radius, 0u));
            emitUniform(makeFinal(0.0f, inv_sh, fe.blur_radius, 0u));
        } else {
            const uint32_t L = plan.kawase_levels;
            for (uint32_t l = 0u; l < L; ++l) {
                const uint32_t in_w = (l == 0u) ? src_w : plan.level_w[l - 1u];
                const uint32_t in_h = (l == 0u) ? src_h : plan.level_h[l - 1u];
                emitUniform(makeIntermediate(
                    plan.level_w[l], plan.level_h[l],
                    0.5f / static_cast<float>(in_w > 0u ? in_w : 1u),
                    0.5f / static_cast<float>(in_h > 0u ? in_h : 1u),
                    plan.kawase_scale,
                    DONG_FILTER_FLAG_KAWASE_DOWN));
            }
            for (uint32_t u_idx = 0u; u_idx + 1u < L; ++u_idx) {
                const uint32_t src_lvl = (L - 1u) - u_idx;
                const uint32_t dst_lvl = src_lvl - 1u;
                emitUniform(makeIntermediate(
                    plan.level_w[dst_lvl], plan.level_h[dst_lvl],
                    0.5f / static_cast<float>(plan.level_w[src_lvl]),
                    0.5f / static_cast<float>(plan.level_h[src_lvl]),
                    plan.kawase_scale,
                    DONG_FILTER_FLAG_KAWASE_UP));
            }
            emitUniform(makeFinal(
                0.5f / static_cast<float>(plan.level_w[0]),
                0.5f / static_cast<float>(plan.level_h[0]),
                plan.kawase_scale,
                DONG_FILTER_FLAG_KAWASE_UP));
        }
    };

    float identity_mat[16];
    setIdentityMat4(identity_mat);

    if (has_draws) {
        ensureCopyPass(copy_open);
        const DongGpuUniformsV2 root_u = makeOrthoUniforms(viewport_w, viewport_h);
        ops_.upload_buffer_region(ops_.user_data, uniform_alloc.handle, uniform_cursor, &root_u, sizeof(root_u));
        last_stats_.buffer_bytes_uploaded += sizeof(root_u);
        uniform_cursor += uniform_stride;
    }

    size_t upload_layer_idx = 0u;
    for (size_t i = 0; i < stream.commands.size(); ++i) {
        const auto& cmd = stream.commands[i];
        if (cmd.kind == render::v2::GPUCommandKindV2::UberQuadBatch && cmd.count > 0 &&
            cmd.offset < stream.uber_instances.size()) {
            const uint32_t n = std::min<uint32_t>(
                cmd.count, static_cast<uint32_t>(stream.uber_instances.size() - cmd.offset));
            const size_t bytes = static_cast<size_t>(n) * sizeof(DongUberQuadInstanceV2);
            ensureCopyPass(copy_open);
            if (has_elliptical_stream_clips) {
                uber_upload_scratch_.assign(
                    stream.uber_instances.begin() + static_cast<std::ptrdiff_t>(cmd.offset),
                    stream.uber_instances.begin() + static_cast<std::ptrdiff_t>(cmd.offset + n));
                for (auto& inst : uber_upload_scratch_) {
                    if ((inst.flags & DONG_UBER_FLAG_ELLIPTICAL_CLIP) != 0u) continue;
                    if (inst.clip_rect[2] <= inst.clip_rect[0] || inst.clip_rect[3] <= inst.clip_rect[1]) continue;
                    for (size_t ck = 0; ck < stream.clips.size() && ck < stream.clip_flags.size(); ++ck) {
                        if ((stream.clip_flags[ck] & render::v2::kItemFlagEllipticalRadii) &&
                            clipMatchesInstance(stream.clips[ck], inst.clip_rect, inst.clip_radii)) {
                            inst.flags |= DONG_UBER_FLAG_ELLIPTICAL_CLIP;
                            break;
                        }
                    }
                }
                ops_.upload_buffer_region(ops_.user_data, uber_alloc.handle, uber_cursor,
                                          uber_upload_scratch_.data(), bytes);
            } else {
                ops_.upload_buffer_region(ops_.user_data, uber_alloc.handle, uber_cursor,
                                          stream.uber_instances.data() + cmd.offset, bytes);
            }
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
            if (upload_layer_idx >= layer_meta.size()) continue;
            auto& layer = layer_meta[upload_layer_idx];
            const auto& node = layer_nodes[upload_layer_idx];
            ++upload_layer_idx;

            DongGpuUniformsV2 layer_u = makeOrthoUniforms(layer.width, layer.height);
            std::memcpy(layer_u.transform, layer.local_to_rt, sizeof(layer_u.transform));
            ensureCopyPass(copy_open);
            ops_.upload_buffer_region(ops_.user_data, uniform_alloc.handle, uniform_cursor, &layer_u, sizeof(layer_u));
            last_stats_.buffer_bytes_uploaded += sizeof(layer_u);
            cmd_slices[i].offset = uniform_cursor;
            cmd_slices[i].size = sizeof(layer_u);
            uniform_cursor += uniform_stride;

            const bool ellip_clip = (cmd.offset != DONG_NO_CLIP_INDEX &&
                                     cmd.offset < stream.clip_flags.size() &&
                                     (stream.clip_flags[cmd.offset] & render::v2::kItemFlagEllipticalRadii) != 0u);

            DongUberQuadInstanceV2 quad{};
            quad.rect[0] = layer.origin_x;
            quad.rect[1] = layer.origin_y;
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
            quad.flags = DONG_UBER_FLAG_TEXTURE_PREMUL |
                         (ellip_clip ? DONG_UBER_FLAG_ELLIPTICAL_CLIP : 0u);
            ops_.upload_buffer_region(ops_.user_data, uber_alloc.handle, uber_cursor, &quad, sizeof(quad));
            last_stats_.buffer_bytes_uploaded += sizeof(quad);
            layer.composite_uber_offset = uber_cursor;
            uber_cursor += alignUp(sizeof(quad), align);

            if (!layer.empty_cull && layer.has_filter &&
                cmd.reserved != render::v2::kNoFilterIndexU16 &&
                cmd.reserved < stream.filters.size() && filter_uniform_alloc.handle) {
                const auto& fe = stream.filters[cmd.reserved];
                const float* cr = (cmd.offset != DONG_NO_CLIP_INDEX && cmd.offset < stream.clips.size())
                                      ? stream.clips[cmd.offset].rect : nullptr;
                const float* cra = (cmd.offset != DONG_NO_CLIP_INDEX && cmd.offset < stream.clips.size())
                                       ? stream.clips[cmd.offset].radii : nullptr;

                uint32_t parent_w = viewport_w;
                uint32_t parent_h = viewport_h;
                const float* parent_tx = identity_mat;
                if (node.parent_layer >= 0) {
                    const auto& pl = layer_meta[static_cast<size_t>(node.parent_layer)];
                    parent_w = pl.width;
                    parent_h = pl.height;
                    parent_tx = pl.local_to_rt;
                }
                uploadBlurChainUniforms(
                    layer.filter_plan, fe,
                    layer.width, layer.height,
                    parent_w, parent_h, parent_tx,
                    render::v2::RectF{layer.origin_x, layer.origin_y,
                                      static_cast<float>(layer.width), static_cast<float>(layer.height)},
                    render::v2::UvRectV2{0.0f, 0.0f, 1.0f, 1.0f},
                    render::v2::CornerRadiiV2{},
                    cr, cra, layer.opacity,
                    ellip_clip ? DONG_FILTER_FLAG_ELLIPTICAL_CLIP : 0u);
            }
        } else if (cmd.kind == render::v2::GPUCommandKindV2::VideoYuvDraw && cmd.count > 0 &&
                   cmd.offset < stream.video_instances.size() && video_alloc.handle) {
            ensureCopyPass(copy_open);
            DongVideoYuvInstanceV2 vinst = stream.video_instances[cmd.offset];
            if (has_elliptical_stream_clips &&
                (vinst.flags & DONG_VIDEO_YUV_FLAG_ELLIPTICAL_CLIP) == 0u &&
                vinst.clip_rect[2] > vinst.clip_rect[0] && vinst.clip_rect[3] > vinst.clip_rect[1]) {
                for (size_t ck = 0; ck < stream.clips.size() && ck < stream.clip_flags.size(); ++ck) {
                    if ((stream.clip_flags[ck] & render::v2::kItemFlagEllipticalRadii) &&
                        clipMatchesInstance(stream.clips[ck], vinst.clip_rect, vinst.clip_radii)) {
                        vinst.flags |= DONG_VIDEO_YUV_FLAG_ELLIPTICAL_CLIP;
                        break;
                    }
                }
            }
            ops_.upload_buffer_region(ops_.user_data, video_alloc.handle, video_cursor,
                                      &vinst, sizeof(DongVideoYuvInstanceV2));
            last_stats_.buffer_bytes_uploaded += sizeof(DongVideoYuvInstanceV2);
            cmd_slices[i] = {video_cursor, sizeof(DongVideoYuvInstanceV2), 1u};
            video_cursor += alignUp(sizeof(DongVideoYuvInstanceV2), align);
        } else if (cmd.kind == render::v2::GPUCommandKindV2::BackdropFilter &&
                   cmd.offset < stream.backdrop_filters.size() && filter_uniform_alloc.handle) {
            auto& plan = backdrop_plans[i];
            if (plan.pass_count == 0u || plan.copy_w == 0u || plan.copy_h == 0u) continue;
            const auto& bf = stream.backdrop_filters[cmd.offset];
            if (bf.filter_index >= stream.filters.size()) continue;
            const auto& fe = stream.filters[bf.filter_index];

            const int32_t pl_idx = cmd_parent_layer[i];
            uint32_t parent_w = viewport_w;
            uint32_t parent_h = viewport_h;
            const float* parent_tx = identity_mat;
            if (pl_idx >= 0) {
                const auto& pl = layer_meta[static_cast<size_t>(pl_idx)];
                parent_w = pl.width;
                parent_h = pl.height;
                parent_tx = pl.local_to_rt;
            }

            float rt_x0 = 0.0f, rt_y0 = 0.0f, rt_x1 = 0.0f, rt_y1 = 0.0f;
            transformPoint2D(parent_tx, bf.rect.x, bf.rect.y, rt_x0, rt_y0);
            transformPoint2D(parent_tx, bf.rect.x + bf.rect.w, bf.rect.y + bf.rect.h, rt_x1, rt_y1);
            const float inv_cw = 1.0f / static_cast<float>(plan.copy_w);
            const float inv_ch = 1.0f / static_cast<float>(plan.copy_h);
            render::v2::UvRectV2 final_uv{};
            final_uv.u0 = (rt_x0 - static_cast<float>(plan.copy_x)) * inv_cw;
            final_uv.v0 = (rt_y0 - static_cast<float>(plan.copy_y)) * inv_ch;
            final_uv.u1 = (rt_x1 - static_cast<float>(plan.copy_x)) * inv_cw;
            final_uv.v1 = (rt_y1 - static_cast<float>(plan.copy_y)) * inv_ch;

            uint32_t extra_flags = bf.flags;
            if (has_elliptical_stream_clips &&
                (extra_flags & DONG_FILTER_FLAG_ELLIPTICAL_CLIP) == 0u &&
                bf.clip_rect[2] > bf.clip_rect[0] && bf.clip_rect[3] > bf.clip_rect[1]) {
                for (size_t ck = 0; ck < stream.clips.size() && ck < stream.clip_flags.size(); ++ck) {
                    if ((stream.clip_flags[ck] & render::v2::kItemFlagEllipticalRadii) &&
                        clipMatchesInstance(stream.clips[ck], bf.clip_rect, bf.clip_radii)) {
                        extra_flags |= DONG_FILTER_FLAG_ELLIPTICAL_CLIP;
                        break;
                    }
                }
            }

            uploadBlurChainUniforms(
                plan, fe,
                plan.copy_w, plan.copy_h,
                parent_w, parent_h, parent_tx,
                bf.rect, final_uv, bf.radii,
                bf.clip_rect, bf.clip_radii,
                1.0f, extra_flags);
            cmd_slices[i] = {plan.uniform_base_offset, filter_uniform_stride, plan.pass_count};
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
        float local_to_rt[16]{};
        bool culled = false;
        bool is_pool_rt = false;
        size_t pool_index = 0;
        ActiveLayer layer_info{};
        std::vector<DongGpuScissorV2> saved_scissors;
    };

    std::vector<RtFrame> rt_stack;
    {
        RtFrame root{};
        root.rt = target_rt;
        root.w = viewport_w;
        root.h = viewport_h;
        root.uniform_offset = uniform_alloc.offset;
        setIdentityMat4(root.local_to_rt);
        rt_stack.push_back(std::move(root));
    }

    bool pass_open = false;
    std::vector<DongGpuScissorV2> scissor_stack;
    std::vector<size_t> used_pool_rts;
    size_t layer_cursor = 0;

    auto openPassIfNeeded = [&](const RtFrame& f, bool should_clear, const float color[4]) {
        if (f.culled) return;
        if (!pass_open) {
            ops_.begin_render_pass(ops_.user_data, f.rt, color, should_clear ? DONG_TRUE : DONG_FALSE, f.w, f.h);
            pass_open = true;
            ++last_stats_.render_passes;
            if (!scissor_stack.empty()) {
                ops_.set_scissor(ops_.user_data, &scissor_stack.back());
            } else {
                ops_.set_scissor(ops_.user_data, nullptr);
            }
        }
    };

    auto executeBlurChainAndComposite = [&](const BlurChainPlan& plan,
                                            DongGpuHandleV2 src_tex,
                                            uint32_t src_w, uint32_t src_h,
                                            const RtFrame& dst_frame) {
        if (!filter_blur_pipeline_ || !filter_uniform_alloc.handle || plan.pass_count == 0u || dst_frame.culled) {
            return;
        }
        DongGpuHandleV2 final_src = src_tex;
        size_t u_off = plan.uniform_base_offset;

        auto runIntermediatePass = [&](DongGpuHandleV2 in_tex, DongGpuHandleV2 out_rt,
                                       uint32_t out_w, uint32_t out_h, size_t uniform_off) {
            ops_.begin_render_pass(ops_.user_data, out_rt, kTransparent, DONG_TRUE, out_w, out_h);
            ++last_stats_.render_passes;
            ops_.set_scissor(ops_.user_data, nullptr);
            DongGpuBindingV2 b[3] = {
                makeGpuBinding(0u, 0u, embedded_shaders::BindingKind::ConstantBuffer,
                               filter_uniform_alloc.handle, uniform_off, sizeof(DongFilterUniformsV2)),
                makeGpuBinding(1u, 0u, embedded_shaders::BindingKind::Texture, in_tex),
                makeGpuBinding(2u, 0u, embedded_shaders::BindingKind::Sampler, atlas_sampler_),
            };
            DongGpuDrawDescV2 d{};
            d.pipeline = filter_blur_pipeline_;
            d.bindings = b;
            d.binding_count = 3u;
            d.vertex_count = 4u;
            d.instance_count = 1u;
            ops_.draw_instanced(ops_.user_data, &d);
            ops_.end_render_pass(ops_.user_data);
        };

        if (plan.mode == 1u) {
            const size_t tmp_idx = acquireLayerRt(src_w, src_h);
            if (tmp_idx != SIZE_MAX) {
                used_pool_rts.push_back(tmp_idx);
                DongGpuHandleV2 tmp_rt = layer_rt_pool_[tmp_idx].handle;
                runIntermediatePass(src_tex, tmp_rt, src_w, src_h, u_off);
                final_src = tmp_rt;
            }
            u_off += filter_uniform_stride;
        } else if (plan.mode == 2u) {
            const uint32_t L = plan.kawase_levels;
            size_t down_pool[kMaxKawaseLevels];
            for (uint32_t l = 0u; l < kMaxKawaseLevels; ++l) down_pool[l] = SIZE_MAX;

            bool ok = true;
            for (uint32_t l = 0u; l < L; ++l) {
                const size_t pidx = acquireLayerRt(plan.level_w[l], plan.level_h[l]);
                if (pidx == SIZE_MAX) {
                    ok = false;
                    break;
                }
                down_pool[l] = pidx;
                used_pool_rts.push_back(pidx);
                DongGpuHandleV2 in_tex = (l == 0u) ? src_tex : layer_rt_pool_[down_pool[l - 1u]].handle;
                runIntermediatePass(in_tex, layer_rt_pool_[pidx].handle,
                                    plan.level_w[l], plan.level_h[l], u_off);
                u_off += filter_uniform_stride;
            }

            if (ok) {
                DongGpuHandleV2 cur_tex = layer_rt_pool_[down_pool[L - 1u]].handle;
                for (uint32_t u_idx = 0u; u_idx + 1u < L; ++u_idx) {
                    const uint32_t dst_lvl = (L - 2u) - u_idx;
                    DongGpuHandleV2 dst_rt = layer_rt_pool_[down_pool[dst_lvl]].handle;
                    runIntermediatePass(cur_tex, dst_rt,
                                        plan.level_w[dst_lvl], plan.level_h[dst_lvl], u_off);
                    cur_tex = dst_rt;
                    u_off += filter_uniform_stride;
                }
                final_src = cur_tex;
            } else {
                u_off = plan.uniform_base_offset + static_cast<size_t>(plan.pass_count - 1u) * filter_uniform_stride;
            }
        }

        openPassIfNeeded(dst_frame, false, kTransparent);
        DongGpuBindingV2 bf[3] = {
            makeGpuBinding(0u, 0u, embedded_shaders::BindingKind::ConstantBuffer,
                           filter_uniform_alloc.handle, u_off, sizeof(DongFilterUniformsV2)),
            makeGpuBinding(1u, 0u, embedded_shaders::BindingKind::Texture, final_src),
            makeGpuBinding(2u, 0u, embedded_shaders::BindingKind::Sampler, atlas_sampler_),
        };
        DongGpuDrawDescV2 df{};
        df.pipeline = filter_blur_pipeline_;
        df.bindings = bf;
        df.binding_count = 3u;
        df.vertex_count = 4u;
        df.instance_count = 1u;
        ops_.draw_instanced(ops_.user_data, &df);
        ++last_stats_.layer_composites;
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
                if (active.culled) break;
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
                    makeGpuBinding(0u, 0u, embedded_shaders::BindingKind::ConstantBuffer, uniform_alloc.handle, active.uniform_offset, sizeof(DongGpuUniformsV2)),
                    makeGpuBinding(1u, 0u, embedded_shaders::BindingKind::Buffer, uber_alloc.handle, slice.offset, slice.size),
                    makeGpuBinding(2u, 0u, embedded_shaders::BindingKind::Buffer, stop_buf, stop_off, stop_sz),
                    makeGpuBinding(3u, 0u, embedded_shaders::BindingKind::Buffer, ns_buf, ns_off, ns_sz),
                    makeGpuBinding(4u, 0u, embedded_shaders::BindingKind::Texture, atlas_tex),
                    makeGpuBinding(5u, 0u, embedded_shaders::BindingKind::Sampler, atlas_sampler_),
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
                if (active.culled) break;
                const auto& slice = cmd_slices[i];
                if (slice.count == 0 || !slug_curve_tex_ || !slug_band_tex_) break;
                openPassIfNeeded(active, false, kTransparent);

                DongGpuBindingV2 bindings[5] = {
                    makeGpuBinding(0u, 0u, embedded_shaders::BindingKind::ConstantBuffer, uniform_alloc.handle, active.uniform_offset, sizeof(DongGpuUniformsV2)),
                    makeGpuBinding(1u, 0u, embedded_shaders::BindingKind::Buffer, slug_alloc.handle, slice.offset, slice.size),
                    makeGpuBinding(2u, 0u, embedded_shaders::BindingKind::Buffer, clip_buf, clip_off, clip_sz),
                    makeGpuBinding(3u, 0u, embedded_shaders::BindingKind::Texture, slug_curve_tex_),
                    makeGpuBinding(4u, 0u, embedded_shaders::BindingKind::Texture, slug_band_tex_),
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
                DongGpuScissorV2 sc = clampScissorTransformed(cmd.data, active.local_to_rt, active.w, active.h);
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
                if (active.culled || info.empty_cull) {
                    RtFrame culled_child{};
                    culled_child.culled = true;
                    culled_child.saved_scissors = std::move(scissor_stack);
                    scissor_stack.clear();
                    rt_stack.push_back(std::move(culled_child));
                    break;
                }
                const size_t pool_idx = acquireLayerRt(info.width, info.height);
                if (pool_idx == SIZE_MAX) {
                    RtFrame culled_child{};
                    culled_child.culled = true;
                    culled_child.saved_scissors = std::move(scissor_stack);
                    scissor_stack.clear();
                    rt_stack.push_back(std::move(culled_child));
                    break;
                }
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
                std::memcpy(child.local_to_rt, info.local_to_rt, sizeof(child.local_to_rt));
                child.is_pool_rt = true;
                child.pool_index = pool_idx;
                child.layer_info = info;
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
                if (finished.culled) {
                    break;
                }
                if (pass_open) {
                    ops_.end_render_pass(ops_.user_data);
                    pass_open = false;
                }
                const RtFrame& parent = rt_stack.back();
                if (parent.culled) break;

                if (finished.layer_info.has_filter && filter_blur_pipeline_ && filter_uniform_alloc.handle) {
                    executeBlurChainAndComposite(finished.layer_info.filter_plan,
                                                 finished.rt, finished.w, finished.h, parent);
                    break;
                }

                openPassIfNeeded(parent, false, kTransparent);

                DongGpuBindingV2 bindings[6] = {
                    makeGpuBinding(0u, 0u, embedded_shaders::BindingKind::ConstantBuffer, uniform_alloc.handle, parent.uniform_offset, sizeof(DongGpuUniformsV2)),
                    makeGpuBinding(1u, 0u, embedded_shaders::BindingKind::Buffer, uber_alloc.handle, finished.layer_info.composite_uber_offset, sizeof(DongUberQuadInstanceV2)),
                    makeGpuBinding(2u, 0u, embedded_shaders::BindingKind::Buffer, stop_buf, stop_off, stop_sz),
                    makeGpuBinding(3u, 0u, embedded_shaders::BindingKind::Buffer, ns_buf, ns_off, ns_sz),
                    makeGpuBinding(4u, 0u, embedded_shaders::BindingKind::Texture, finished.rt),
                    makeGpuBinding(5u, 0u, embedded_shaders::BindingKind::Sampler, atlas_sampler_),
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
                if (!active.culled && host_view_fn_) {
                    if (pass_open) {
                        ops_.end_render_pass(ops_.user_data);
                        pass_open = false;
                    }
                    host_view_fn_(host_view_user_, cmd.count, cmd.data.raw);
                }
                ++last_stats_.host_views;
                break;

            case render::v2::GPUCommandKindV2::VideoYuvDraw: {
                if (active.culled) break;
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
                    makeGpuBinding(0u, 0u, embedded_shaders::BindingKind::ConstantBuffer, uniform_alloc.handle, active.uniform_offset, sizeof(DongGpuUniformsV2)),
                    makeGpuBinding(1u, 0u, embedded_shaders::BindingKind::Buffer, video_alloc.handle, slice.offset, slice.size),
                    makeGpuBinding(2u, 0u, embedded_shaders::BindingKind::Texture, tex_y),
                    makeGpuBinding(3u, 0u, embedded_shaders::BindingKind::Texture, tex_u),
                    makeGpuBinding(4u, 0u, embedded_shaders::BindingKind::Texture, tex_v),
                    makeGpuBinding(5u, 0u, embedded_shaders::BindingKind::Sampler, atlas_sampler_),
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
                if (active.culled) break;
                const auto& plan = backdrop_plans[i];
                if (plan.pass_count == 0u || plan.copy_w == 0u || plan.copy_h == 0u ||
                    !filter_blur_pipeline_ || !ops_.copy_texture_subrect ||
                    !filter_uniform_alloc.handle || !active.rt) {
                    break;
                }
                if (pass_open) {
                    ops_.end_render_pass(ops_.user_data);
                    pass_open = false;
                }
                const size_t snap_idx = acquireLayerRt(plan.copy_w, plan.copy_h);
                if (snap_idx == SIZE_MAX) break;
                used_pool_rts.push_back(snap_idx);
                DongGpuHandleV2 snap_rt = layer_rt_pool_[snap_idx].handle;
                ops_.begin_copy_pass(ops_.user_data);
                ops_.copy_texture_subrect(ops_.user_data,
                                          active.rt, plan.copy_x, plan.copy_y,
                                          snap_rt, 0u, 0u, plan.copy_w, plan.copy_h);
                ops_.end_copy_pass(ops_.user_data);
                ++last_stats_.copy_passes;
                executeBlurChainAndComposite(plan, snap_rt, plan.copy_w, plan.copy_h, active);
                break;
            }
        }
    }

    if (pass_open) {
        ops_.end_render_pass(ops_.user_data);
        pass_open = false;
    }

    const uint64_t fence = ops_.submit_and_signal(ops_.user_data);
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
    if (ops_.query_completed_fence) {
        const uint64_t completed_now = ops_.query_completed_fence(ops_.user_data);
        for (auto& rt : layer_rt_pool_) {
            if (rt.in_use && rt.last_fence <= completed_now) {
                rt.in_use = false;
            }
        }
        evictLayerRtPoolLru();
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
