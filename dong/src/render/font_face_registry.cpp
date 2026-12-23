#include "font_face_registry.hpp"

#include <hb.h>
#include <hb-ot.h>

#include <algorithm>
#include <cmath>
#include <mutex>

namespace dong::render {

namespace {

using slug::BBox;
using slug::Point2D;
using slug::QuadraticBezier;

uint16_t readBeU16(const uint8_t* p) noexcept {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) |
                                 static_cast<uint16_t>(p[1]));
}

int16_t readBeS16(const uint8_t* p) noexcept {
    return static_cast<int16_t>(readBeU16(p));
}

float widthClassToPercent(uint16_t width_class) noexcept {
    switch (width_class) {
        case 1: return 50.0f;
        case 2: return 62.5f;
        case 3: return 75.0f;
        case 4: return 87.5f;
        case 5: return 100.0f;
        case 6: return 112.5f;
        case 7: return 125.0f;
        case 8: return 150.0f;
        case 9: return 200.0f;
        default: return 100.0f;
    }
}

void expandQuadraticBBox(const QuadraticBezier& c, BBox& bbox) noexcept {
    bbox.expand(c.p0.x, c.p0.y);
    bbox.expand(c.p2.x, c.p2.y);

    // Check quadratic extrema in X and Y: B'(t) = 0 => t = (p0 - p1) / (p0 - 2*p1 + p2).
    const float x_denom = c.p0.x - 2.0f * c.p1.x + c.p2.x;
    if (std::fabs(x_denom) > 1e-10f) {
        const float t = (c.p0.x - c.p1.x) / x_denom;
        if (t > 0.0f && t < 1.0f) {
            const float mt = 1.0f - t;
            const float vx = mt * mt * c.p0.x + 2.0f * mt * t * c.p1.x + t * t * c.p2.x;
            bbox.expand(vx, c.p0.y);
        }
    }

    const float y_denom = c.p0.y - 2.0f * c.p1.y + c.p2.y;
    if (std::fabs(y_denom) > 1e-10f) {
        const float t = (c.p0.y - c.p1.y) / y_denom;
        if (t > 0.0f && t < 1.0f) {
            const float mt = 1.0f - t;
            const float vy = mt * mt * c.p0.y + 2.0f * mt * t * c.p1.y + t * t * c.p2.y;
            bbox.expand(c.p0.x, vy);
        }
    }
}

Point2D midpoint(Point2D a, Point2D b) noexcept {
    return {(a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f};
}

bool pointsNearlyEqual(Point2D a, Point2D b) noexcept {
    constexpr float kEps = 1e-6f;
    return std::fabs(a.x - b.x) <= kEps && std::fabs(a.y - b.y) <= kEps;
}

// Convert a cubic Bezier segment into C1-continuous dual quadratic Beziers.
// Splitting at t=0.5 via de Casteljau produces left (p0, m01, m012, m0123) and
// right (m0123, m123, m23, p1). Choosing:
//   q1 = (3 * m012 - m0123) / 2
//   q2 = (3 * m123 - m0123) / 2
// enforces exact C1 tangent continuity at the join m0123 (m0123 - q1 == q2 - m0123).
// If midpoint deviation of either half exceeds kMaxErrorEm, recurse up to kMaxDepth
// so large CFF glyphs stay sub-pixel accurate.
void cubicToQuadratics(Point2D p0, Point2D c0, Point2D c1, Point2D p1,
                       std::vector<QuadraticBezier>& out,
                       int depth = 0) {
    const Point2D m01 = midpoint(p0, c0);
    const Point2D m12 = midpoint(c0, c1);
    const Point2D m23 = midpoint(c1, p1);
    const Point2D m012 = midpoint(m01, m12);
    const Point2D m123 = midpoint(m12, m23);
    const Point2D m0123 = midpoint(m012, m123);

    const Point2D q1_ctrl{
        (3.0f * m012.x - m0123.x) * 0.5f,
        (3.0f * m012.y - m0123.y) * 0.5f,
    };
    const Point2D q2_ctrl{
        (3.0f * m123.x - m0123.x) * 0.5f,
        (3.0f * m123.y - m0123.y) * 0.5f,
    };

    constexpr float kMaxErrorEm = 0.002f;
    constexpr int kMaxDepth = 3;

    auto halfErrSq = [](Point2D a0, Point2D a1, Point2D a2, Point2D a3, Point2D q) -> float {
        const float cx = (a0.x + 3.0f * a1.x + 3.0f * a2.x + a3.x) * 0.125f;
        const float cy = (a0.y + 3.0f * a1.y + 3.0f * a2.y + a3.y) * 0.125f;
        const float qx = (a0.x + 2.0f * q.x + a3.x) * 0.25f;
        const float qy = (a0.y + 2.0f * q.y + a3.y) * 0.25f;
        const float dx = cx - qx;
        const float dy = cy - qy;
        return dx * dx + dy * dy;
    };

    const float err_limit_sq = kMaxErrorEm * kMaxErrorEm;
    const bool split_left = (depth < kMaxDepth) &&
                            (halfErrSq(p0, m01, m012, m0123, q1_ctrl) > err_limit_sq);
    const bool split_right = (depth < kMaxDepth) &&
                             (halfErrSq(m0123, m123, m23, p1, q2_ctrl) > err_limit_sq);

    if (split_left) {
        cubicToQuadratics(p0, m01, m012, m0123, out, depth + 1);
    } else {
        out.push_back(QuadraticBezier{p0, q1_ctrl, m0123});
    }

    if (split_right) {
        cubicToQuadratics(m0123, m123, m23, p1, out, depth + 1);
    } else {
        out.push_back(QuadraticBezier{m0123, q2_ctrl, p1});
    }
}

struct DrawOutlineContext {
    std::vector<QuadraticBezier>* curves = nullptr;
    float scale = 1.0f;
};

void drawMoveTo(hb_draw_funcs_t*, void*, hb_draw_state_t*, float, float, void*) {
    // Current point is tracked by HarfBuzz in hb_draw_state_t.
}

void drawLineTo(hb_draw_funcs_t*, void* draw_data, hb_draw_state_t* st,
                float to_x, float to_y, void*) {
    auto* ctx = static_cast<DrawOutlineContext*>(draw_data);
    const Point2D p0{st->current_x * ctx->scale, st->current_y * ctx->scale};
    const Point2D p2{to_x * ctx->scale, to_y * ctx->scale};
    if (pointsNearlyEqual(p0, p2)) return;

    // Emit line segment as degenerate quadratic with midpoint control,
    // matching slug_outline_loader.cpp.
    ctx->curves->push_back(QuadraticBezier{p0, midpoint(p0, p2), p2});
}

void drawQuadraticTo(hb_draw_funcs_t*, void* draw_data, hb_draw_state_t* st,
                     float cx, float cy, float to_x, float to_y, void*) {
    auto* ctx = static_cast<DrawOutlineContext*>(draw_data);
    const Point2D p0{st->current_x * ctx->scale, st->current_y * ctx->scale};
    const Point2D p1{cx * ctx->scale, cy * ctx->scale};
    const Point2D p2{to_x * ctx->scale, to_y * ctx->scale};
    ctx->curves->push_back(QuadraticBezier{p0, p1, p2});
}

void drawCubicTo(hb_draw_funcs_t*, void* draw_data, hb_draw_state_t* st,
                 float c1x, float c1y, float c2x, float c2y,
                 float to_x, float to_y, void*) {
    auto* ctx = static_cast<DrawOutlineContext*>(draw_data);
    const Point2D p0{st->current_x * ctx->scale, st->current_y * ctx->scale};
    const Point2D c0{c1x * ctx->scale, c1y * ctx->scale};
    const Point2D c1{c2x * ctx->scale, c2y * ctx->scale};
    const Point2D p1{to_x * ctx->scale, to_y * ctx->scale};
    cubicToQuadratics(p0, c0, c1, p1, *ctx->curves);
}

void drawClosePath(hb_draw_funcs_t*, void*, hb_draw_state_t*, void*) {
    // HarfBuzz's hb_draw_funcs_t::close_path already emits line_to back to path_start.
}

struct DrawFuncsHolder {
    hb_draw_funcs_t* funcs = nullptr;

    DrawFuncsHolder() {
        funcs = hb_draw_funcs_create();
        hb_draw_funcs_set_move_to_func(funcs, drawMoveTo, nullptr, nullptr);
        hb_draw_funcs_set_line_to_func(funcs, drawLineTo, nullptr, nullptr);
        hb_draw_funcs_set_quadratic_to_func(funcs, drawQuadraticTo, nullptr, nullptr);
        hb_draw_funcs_set_cubic_to_func(funcs, drawCubicTo, nullptr, nullptr);
        hb_draw_funcs_set_close_path_func(funcs, drawClosePath, nullptr, nullptr);
        hb_draw_funcs_make_immutable(funcs);
    }

    ~DrawFuncsHolder() {
        if (funcs) {
            hb_draw_funcs_destroy(funcs);
            funcs = nullptr;
        }
    }

    DrawFuncsHolder(const DrawFuncsHolder&) = delete;
    DrawFuncsHolder& operator=(const DrawFuncsHolder&) = delete;
};

hb_draw_funcs_t* sharedDrawFuncs() {
    static DrawFuncsHolder holder;
    return holder.funcs;
}

// Thread-local pooled hb_buffer_t with deterministic RAII cleanup on thread exit.
struct ThreadLocalBuffer {
    hb_buffer_t* buf = nullptr;

    ThreadLocalBuffer() : buf(hb_buffer_create()) {}
    ~ThreadLocalBuffer() {
        if (buf) {
            hb_buffer_destroy(buf);
            buf = nullptr;
        }
    }

    ThreadLocalBuffer(const ThreadLocalBuffer&) = delete;
    ThreadLocalBuffer& operator=(const ThreadLocalBuffer&) = delete;
};

hb_buffer_t* acquireThreadBuffer() {
#if defined(__wasm__)
    static ThreadLocalBuffer holder;
#else
    thread_local ThreadLocalBuffer holder;
#endif
    if (!holder.buf || !hb_buffer_allocation_successful(holder.buf)) {
        if (holder.buf) hb_buffer_destroy(holder.buf);
        holder.buf = hb_buffer_create();
    }
    hb_buffer_reset(holder.buf);
    return holder.buf;
}

// Lightweight RAII handle for temporary sub-fonts created solely for PPEM-specific PNG lookups.
struct ScopedHbFont {
    hb_font_t* font = nullptr;
    explicit ScopedHbFont(hb_font_t* f) noexcept : font(f) {}
    ~ScopedHbFont() {
        if (font) hb_font_destroy(font);
    }
    ScopedHbFont(const ScopedHbFont&) = delete;
    ScopedHbFont& operator=(const ScopedHbFont&) = delete;
};

FontFaceMetrics extractMetrics(hb_face_t* face, hb_font_t* font) {
    FontFaceMetrics m;
    m.units_per_em = hb_face_get_upem(face);

    // 1. Base horizontal extents from HarfBuzz (uses OS/2 sTypo* when USE_TYPO_METRICS is set, else hhea).
    hb_font_extents_t ext{};
    if (hb_font_get_h_extents(font, &ext)) {
        m.ascender = static_cast<float>(ext.ascender);
        m.descender = static_cast<float>(ext.descender);
        m.line_gap = static_cast<float>(ext.line_gap);
    }

    // 2. Refine via hb_ot_metrics_get_position (handles cap/x-height and MVAR if enabled).
    hb_position_t pos = 0;
    if (hb_ot_metrics_get_position(font, HB_OT_METRICS_TAG_CAP_HEIGHT, &pos) && pos > 0) {
        m.cap_height = static_cast<float>(pos);
    }
    if (hb_ot_metrics_get_position(font, HB_OT_METRICS_TAG_X_HEIGHT, &pos) && pos > 0) {
        m.x_height = static_cast<float>(pos);
    }

    // 3. Parse OS/2 table directly for exact weight/width/fsSelection/sTypo metrics.
    OwnedHbBlob os2_blob(hb_face_reference_table(face, HB_TAG('O', 'S', '/', '2')));
    if (os2_blob.size() >= 78) {
        const uint8_t* p = os2_blob.data();
        m.has_os2 = true;
        const uint16_t version = readBeU16(p + 0);
        m.weight = static_cast<float>(readBeU16(p + 4));
        m.width = widthClassToPercent(readBeU16(p + 6));
        const uint16_t fs_selection = readBeU16(p + 62);
        m.is_italic = (fs_selection & (1u << 0)) != 0 || (fs_selection & (1u << 9)) != 0;
        m.is_bold = (fs_selection & (1u << 5)) != 0;
        m.use_typo_metrics = (fs_selection & (1u << 7)) != 0;

        const int16_t typo_asc = readBeS16(p + 68);
        const int16_t typo_desc = readBeS16(p + 70);
        const int16_t typo_gap = readBeS16(p + 72);
        if (m.ascender == 0.0f && typo_asc != 0) m.ascender = static_cast<float>(typo_asc);
        if (m.descender == 0.0f && typo_desc != 0) m.descender = static_cast<float>(typo_desc);
        if (m.use_typo_metrics && typo_asc != 0 && typo_desc != 0) {
            m.ascender = static_cast<float>(typo_asc);
            m.descender = static_cast<float>(typo_desc);
            m.line_gap = static_cast<float>(typo_gap);
        }

        if (version >= 2 && os2_blob.size() >= 90) {
            const int16_t sx_height = readBeS16(p + 86);
            const int16_t s_cap_height = readBeS16(p + 88);
            if (m.x_height == 0.0f && sx_height > 0) m.x_height = static_cast<float>(sx_height);
            if (m.cap_height == 0.0f && s_cap_height > 0) m.cap_height = static_cast<float>(s_cap_height);
        }
    }

    // 4. Fill / cross-check style values from HarfBuzz hb_style_get_value (covers head/post/STAT fallbacks).
    const float hb_weight = hb_style_get_value(font, HB_STYLE_TAG_WEIGHT);
    if (!m.has_os2 || m.weight <= 0.0f) {
        m.weight = hb_weight;
        if (m.weight >= 700.0f) m.is_bold = true;
    }
    const float hb_width = hb_style_get_value(font, HB_STYLE_TAG_WIDTH);
    if (!m.has_os2 || m.width <= 0.0f) {
        m.width = hb_width;
    }
    if (!m.has_os2 && hb_style_get_value(font, HB_STYLE_TAG_ITALIC) >= 0.5f) {
        m.is_italic = true;
    }
    m.slant_angle = hb_style_get_value(font, HB_STYLE_TAG_SLANT_ANGLE);

    m.line_height = m.ascender - m.descender + m.line_gap;

    // 5. Color font capability flags (COLRv0 layers + COLRv1 paint + CBDT/sbix PNG).
    m.has_color_layers = hb_ot_color_has_layers(face) != 0;
    m.has_color_paint = hb_ot_color_has_paint(face) != 0;
    m.has_color_png = hb_ot_color_has_png(face) != 0;

    return m;
}

uint64_t packVariationKey(const FontVariationParams& v) noexcept {
    const uint64_t w = static_cast<uint64_t>(std::clamp<int>(static_cast<int>(std::lround(v.weight * 10.0f)), 0, 10000));
    const uint64_t wd = static_cast<uint64_t>(std::clamp<int>(static_cast<int>(std::lround(v.width_pct * 10.0f)), 0, 3000));
    const uint64_t it = v.italic ? 1ULL : 0ULL;
    const uint64_t opsz = static_cast<uint64_t>(std::clamp<int>(static_cast<int>(std::lround(v.font_size * 10.0f)), 0, 20000));
    return (w) | (wd << 16) | (it << 30) | (opsz << 32);
}

std::vector<VariationAxisInfo> extractVariationAxes(hb_face_t* face) {
    std::vector<VariationAxisInfo> out;
    if (!face || !hb_ot_var_has_data(face)) return out;
    unsigned int count = hb_ot_var_get_axis_count(face);
    if (count == 0u) return out;
    std::vector<hb_ot_var_axis_info_t> infos(count);
    hb_ot_var_get_axis_infos(face, 0, &count, infos.data());
    out.reserve(count);
    for (unsigned int i = 0; i < count; ++i) {
        out.push_back(VariationAxisInfo{
            static_cast<uint32_t>(infos[i].tag),
            infos[i].min_value,
            infos[i].default_value,
            infos[i].max_value,
        });
    }
    return out;
}

} // namespace

// =============================================================================
// OwnedHbBlob
// =============================================================================

OwnedHbBlob::OwnedHbBlob(hb_blob_t* blob) : blob_(blob) {}

OwnedHbBlob::~OwnedHbBlob() {
    if (blob_) {
        hb_blob_destroy(blob_);
        blob_ = nullptr;
    }
}

OwnedHbBlob::OwnedHbBlob(OwnedHbBlob&& other) noexcept : blob_(other.blob_) {
    other.blob_ = nullptr;
}

OwnedHbBlob& OwnedHbBlob::operator=(OwnedHbBlob&& other) noexcept {
    if (this != &other) {
        if (blob_) hb_blob_destroy(blob_);
        blob_ = other.blob_;
        other.blob_ = nullptr;
    }
    return *this;
}

const uint8_t* OwnedHbBlob::data() const noexcept {
    if (!blob_) return nullptr;
    unsigned int len = 0;
    return reinterpret_cast<const uint8_t*>(hb_blob_get_data(blob_, &len));
}

size_t OwnedHbBlob::size() const noexcept {
    if (!blob_) return 0;
    return static_cast<size_t>(hb_blob_get_length(blob_));
}

// =============================================================================
// FontFaceKeyHash
// =============================================================================

size_t FontFaceKeyHash::operator()(const FontFaceKey& k) const noexcept {
    size_t h = std::hash<std::string>{}(k.path);
    h ^= std::hash<uint32_t>{}(k.face_index) + 0x9e3779b9u + (h << 6) + (h >> 2);
    return h;
}

// =============================================================================
// FontFaceEntry
// =============================================================================

uint64_t hashFontVariation(const FontVariationParams& vars) noexcept {
    const uint64_t k = packVariationKey(vars);
    uint64_t x = k ^ 0x9e3779b97f4a7c15ULL;
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdULL;
    x ^= x >> 33;
    return x;
}

FontFaceEntry::FontFaceEntry(std::string path,
                             uint32_t face_index,
                             std::shared_ptr<OwnedHbBlob> file_blob,
                             hb_face_t* face,
                             hb_font_t* font,
                             const FontFaceMetrics& metrics)
    : path_(std::move(path)),
      face_index_(face_index),
      file_blob_(std::move(file_blob)),
      face_(face),
      font_(font),
      metrics_(metrics),
      axes_(extractVariationAxes(face)) {}

FontFaceEntry::~FontFaceEntry() {
    {
        dong::UniqueLock<dong::SharedMutex> lock(var_mutex_);
        for (auto& [_, vf] : variation_fonts_) {
            if (vf) hb_font_destroy(vf);
        }
        variation_fonts_.clear();
    }
    if (font_) {
        hb_font_destroy(font_);
        font_ = nullptr;
    }
    if (face_) {
        hb_face_destroy(face_);
        face_ = nullptr;
    }
}

hb_font_t* FontFaceEntry::getOrCreateVariationFont(const FontVariationParams& vars) const {
    if (axes_.empty() || !face_ || !font_) {
        return font_;
    }

    // Build clamped axis settings only for axes present in fvar.
    std::vector<hb_variation_t> hvars;
    hvars.reserve(axes_.size());
    bool differs_from_default = false;
    for (const auto& ax : axes_) {
        float target = ax.default_value;
        if (ax.tag == HB_OT_TAG_VAR_AXIS_WEIGHT) {
            target = std::clamp(vars.weight, ax.min_value, ax.max_value);
        } else if (ax.tag == HB_OT_TAG_VAR_AXIS_WIDTH) {
            target = std::clamp(vars.width_pct, ax.min_value, ax.max_value);
        } else if (ax.tag == HB_OT_TAG_VAR_AXIS_ITALIC) {
            target = std::clamp(vars.italic ? 1.0f : 0.0f, ax.min_value, ax.max_value);
        } else if (ax.tag == HB_OT_TAG_VAR_AXIS_SLANT) {
            target = std::clamp(vars.italic ? -12.0f : 0.0f, ax.min_value, ax.max_value);
        } else if (ax.tag == HB_OT_TAG_VAR_AXIS_OPTICAL_SIZE && vars.font_size > 0.0f) {
            target = std::clamp(vars.font_size, ax.min_value, ax.max_value);
        } else {
            continue;
        }
        if (std::fabs(target - ax.default_value) > 1e-3f) {
            differs_from_default = true;
        }
        hvars.push_back(hb_variation_t{ax.tag, target});
    }
    if (!differs_from_default || hvars.empty()) {
        return font_;
    }

    // Quantize key based on effective clamped axis values to avoid redundant sub-fonts.
    const uint64_t key = packVariationKey(vars);
    {
        dong::SharedLock<dong::SharedMutex> rlock(var_mutex_);
        if (auto it = variation_fonts_.find(key); it != variation_fonts_.end()) {
            return it->second;
        }
    }

    dong::UniqueLock<dong::SharedMutex> wlock(var_mutex_);
    if (auto it = variation_fonts_.find(key); it != variation_fonts_.end()) {
        return it->second;
    }

    hb_font_t* vf = hb_font_create(face_);
    if (!vf || vf == hb_font_get_empty()) {
        if (vf) hb_font_destroy(vf);
        return font_;
    }
    const unsigned int upem = metrics_.units_per_em;
    const int scale = static_cast<int>(upem > 0u ? upem : 1000u);
    hb_font_set_scale(vf, scale, scale);
    hb_ot_font_set_funcs(vf);
    hb_font_set_variations(vf, hvars.data(), static_cast<unsigned int>(hvars.size()));
    hb_font_make_immutable(vf);

    // Keep variation cache bounded with zero memory leaks.
    if (variation_fonts_.size() >= 128u) {
        hb_font_destroy(vf);
        return font_;
    }
    variation_fonts_.emplace(key, vf);
    return vf;
}

// =============================================================================
// FontFaceRegistry
// =============================================================================

std::shared_ptr<OwnedHbBlob> FontFaceRegistry::getOrMapBlobLocked(const std::string& path) {
    if (auto mit = memory_blobs_.find(path); mit != memory_blobs_.end()) {
        return mit->second;
    }
    auto it = blob_cache_.find(path);
    if (it != blob_cache_.end()) {
        if (auto existing = it->second.lock()) {
            return existing;
        }
        blob_cache_.erase(it);
    }

#if defined(__wasm__)
    return nullptr;
#else
    hb_blob_t* raw_blob = hb_blob_create_from_file_or_fail(path.c_str());
    if (!raw_blob) {
        return nullptr;
    }
    hb_blob_make_immutable(raw_blob);

    auto blob = std::make_shared<OwnedHbBlob>(raw_blob);
    blob_cache_.emplace(path, blob);
    return blob;
#endif
}

uint32_t FontFaceRegistry::registerMemoryBlob(std::string_view virtual_key,
                                              const uint8_t* bytes,
                                              size_t size) {
    if (virtual_key.empty() || !bytes || size == 0u) return 0u;
    hb_blob_t* raw_blob = hb_blob_create(
        reinterpret_cast<const char*>(bytes),
        static_cast<unsigned int>(size),
        HB_MEMORY_MODE_DUPLICATE,
        nullptr,
        nullptr);
    if (!raw_blob || raw_blob == hb_blob_get_empty()) {
        if (raw_blob) hb_blob_destroy(raw_blob);
        return 0u;
    }
    hb_blob_make_immutable(raw_blob);
    const uint32_t face_count = hb_face_count(raw_blob);
    if (face_count == 0u) {
        hb_blob_destroy(raw_blob);
        return 0u;
    }
    auto blob = std::make_shared<OwnedHbBlob>(raw_blob);
    std::string key(virtual_key);
    dong::UniqueLock<dong::SharedMutex> write_lock(mutex_);
    memory_blobs_[key] = blob;
    blob_cache_[key] = blob;
    return face_count;
}

std::shared_ptr<const FontFaceEntry> FontFaceRegistry::getOrLoadFace(std::string_view path,
                                                                     uint32_t face_index) {
    if (path.empty()) return nullptr;

    FontFaceKey key{std::string(path), face_index};

    // Fast path: shared read lock lookup.
    {
        dong::SharedLock<dong::SharedMutex> read_lock(mutex_);
        auto it = face_cache_.find(key);
        if (it != face_cache_.end()) {
            return it->second;
        }
    }

    // Slow path: exclusive write lock + double-check.
    dong::UniqueLock<dong::SharedMutex> write_lock(mutex_);
    if (auto it = face_cache_.find(key); it != face_cache_.end()) {
        return it->second;
    }

    std::shared_ptr<OwnedHbBlob> blob = getOrMapBlobLocked(key.path);
    if (!blob || blob->empty()) {
        return nullptr;
    }

    const unsigned int face_count = hb_face_count(blob->raw());
    if (face_count == 0 || face_index >= face_count) {
        return nullptr;
    }

    hb_face_t* face = hb_face_create(blob->raw(), face_index);
    if (!face || face == hb_face_get_empty()) {
        if (face) hb_face_destroy(face);
        return nullptr;
    }
    hb_face_make_immutable(face);

    hb_font_t* font = hb_font_create(face);
    if (!font || font == hb_font_get_empty()) {
        if (font) hb_font_destroy(font);
        hb_face_destroy(face);
        return nullptr;
    }

    const unsigned int upem = hb_face_get_upem(face);
    const int scale = static_cast<int>(upem > 0 ? upem : 1000u);
    hb_font_set_scale(font, scale, scale);
    hb_ot_font_set_funcs(font);
    hb_font_make_immutable(font);

    const FontFaceMetrics metrics = extractMetrics(face, font);

    auto entry = std::make_shared<FontFaceEntry>(
        key.path, face_index, std::move(blob), face, font, metrics);
    face_cache_.emplace(std::move(key), entry);
    return entry;
}

std::shared_ptr<const FontFaceEntry> FontFaceRegistry::findFace(std::string_view path,
                                                                uint32_t face_index) const {
    if (path.empty()) return nullptr;
    FontFaceKey key{std::string(path), face_index};
    dong::SharedLock<dong::SharedMutex> read_lock(mutex_);
    auto it = face_cache_.find(key);
    return (it != face_cache_.end()) ? it->second : nullptr;
}

bool FontFaceRegistry::evictFace(std::string_view path, uint32_t face_index) {
    if (path.empty()) return false;
    FontFaceKey key{std::string(path), face_index};
    dong::UniqueLock<dong::SharedMutex> write_lock(mutex_);
    const size_t erased = face_cache_.erase(key);
    if (erased > 0) {
        auto bit = blob_cache_.find(key.path);
        if (bit != blob_cache_.end() && bit->second.expired()) {
            blob_cache_.erase(bit);
        }
    }
    return erased > 0;
}

void FontFaceRegistry::clear() {
    dong::UniqueLock<dong::SharedMutex> write_lock(mutex_);
    face_cache_.clear();
    blob_cache_.clear();
    memory_blobs_.clear();
}

size_t FontFaceRegistry::faceCount() const {
    dong::SharedLock<dong::SharedMutex> read_lock(mutex_);
    return face_cache_.size();
}

size_t FontFaceRegistry::blobCount() const {
    dong::SharedLock<dong::SharedMutex> read_lock(mutex_);
    size_t live = 0;
    for (const auto& [_, weak_blob] : blob_cache_) {
        if (!weak_blob.expired()) ++live;
    }
    return live;
}

uint32_t FontFaceRegistry::getFaceCountInFile(std::string_view path) {
    if (path.empty()) return 0;
    std::string path_str(path);
    OwnedHbBlob blob(hb_blob_create_from_file_or_fail(path_str.c_str()));
    if (!blob) return 0;
    return hb_face_count(blob.raw());
}

bool FontFaceRegistry::getMetrics(const FontFaceEntry& entry, FontFaceMetrics& out_metrics) {
    out_metrics = entry.metrics();
    return out_metrics.units_per_em > 0;
}

bool FontFaceRegistry::getGlyphOutline(const FontFaceEntry& entry,
                                       uint32_t glyph_id,
                                       std::vector<QuadraticBezier>& out_curves,
                                       BBox* out_bbox,
                                       const FontVariationParams* vars) {
    out_curves.clear();
    if (out_bbox) *out_bbox = BBox{};

    hb_font_t* font = vars ? entry.getOrCreateVariationFont(*vars) : entry.hbFont();
    if (!font) return false;

    const uint32_t upem = entry.metrics().units_per_em;
    DrawOutlineContext ctx;
    ctx.curves = &out_curves;
    ctx.scale = 1.0f / static_cast<float>(upem > 0 ? upem : 1000u);

    hb_font_draw_glyph(font, static_cast<hb_codepoint_t>(glyph_id), sharedDrawFuncs(), &ctx);
    if (out_curves.empty()) return false;

    if (out_bbox) {
        BBox bbox;
        for (const auto& c : out_curves) {
            expandQuadraticBBox(c, bbox);
        }
        *out_bbox = bbox;
    }

    return true;
}

bool FontFaceRegistry::getNominalGlyph(const FontFaceEntry& entry,
                                       uint32_t codepoint,
                                       uint32_t& out_glyph_id) {
    out_glyph_id = 0;
    hb_font_t* font = entry.hbFont();
    if (!font) return false;
    hb_codepoint_t gid = 0;
    if (!hb_font_get_nominal_glyph(font, static_cast<hb_codepoint_t>(codepoint), &gid)) {
        return false;
    }
    out_glyph_id = static_cast<uint32_t>(gid);
    return true;
}

bool FontFaceRegistry::getGlyphAdvance(const FontFaceEntry& entry,
                                       uint32_t glyph_id,
                                       int32_t& out_x_advance,
                                       const FontVariationParams* vars) {
    out_x_advance = 0;
    hb_font_t* font = vars ? entry.getOrCreateVariationFont(*vars) : entry.hbFont();
    if (!font) return false;
    out_x_advance = static_cast<int32_t>(
        hb_font_get_glyph_h_advance(font, static_cast<hb_codepoint_t>(glyph_id)));
    return true;
}

ColorGlyphInfo FontFaceRegistry::detectColorGlyph(const FontFaceEntry& entry,
                                                  uint32_t glyph_id,
                                                  uint32_t ppem) {
    ColorGlyphInfo info;
    hb_face_t* face = entry.hbFace();
    if (!face) return info;

    if (entry.metrics().has_color_layers) {
        unsigned int total = hb_ot_color_glyph_get_layers(
            face, static_cast<hb_codepoint_t>(glyph_id), 0, nullptr, nullptr);
        if (total > 0) {
            info.has_layers = true;
            info.layer_count = total;
        }
    }

    if (entry.metrics().has_color_paint) {
        info.has_paint = hb_ot_color_glyph_has_paint(face, static_cast<hb_codepoint_t>(glyph_id)) != 0;
    }

    if (entry.metrics().has_color_png) {
        OwnedHbBlob png = getColorGlyphPng(entry, glyph_id, ppem);
        info.has_png = !png.empty();
    }

    return info;
}

bool FontFaceRegistry::getColorGlyphLayers(const FontFaceEntry& entry,
                                           uint32_t glyph_id,
                                           std::vector<ColorGlyphLayer>& out_layers,
                                           uint32_t palette_index) {
    out_layers.clear();
    hb_face_t* face = entry.hbFace();
    if (!face || !entry.metrics().has_color_layers) return false;

    const unsigned int total = hb_ot_color_glyph_get_layers(
        face, static_cast<hb_codepoint_t>(glyph_id), 0, nullptr, nullptr);
    if (total == 0) return false;

    std::vector<hb_ot_color_layer_t> raw_layers(total);
    unsigned int count = total;
    hb_ot_color_glyph_get_layers(
        face, static_cast<hb_codepoint_t>(glyph_id), 0, &count, raw_layers.data());
    raw_layers.resize(count);

    std::vector<hb_color_t> palette;
    if (hb_ot_color_has_palettes(face)) {
        const unsigned int pcount = hb_ot_color_palette_get_count(face);
        if (palette_index < pcount) {
            unsigned int color_count = hb_ot_color_palette_get_colors(
                face, palette_index, 0, nullptr, nullptr);
            if (color_count > 0) {
                palette.resize(color_count);
                hb_ot_color_palette_get_colors(
                    face, palette_index, 0, &color_count, palette.data());
                palette.resize(color_count);
            }
        }
    }

    out_layers.reserve(raw_layers.size());
    for (const auto& layer : raw_layers) {
        ColorGlyphLayer out;
        out.glyph_id = static_cast<uint32_t>(layer.glyph);
        out.color_index = static_cast<uint32_t>(layer.color_index);
        if (layer.color_index == 0xFFFFu) {
            out.is_foreground = true;
        } else if (layer.color_index < palette.size()) {
            const hb_color_t c = palette[layer.color_index];
            out.r = hb_color_get_red(c);
            out.g = hb_color_get_green(c);
            out.b = hb_color_get_blue(c);
            out.a = hb_color_get_alpha(c);
        }
        out_layers.push_back(out);
    }

    return !out_layers.empty();
}

OwnedHbBlob FontFaceRegistry::getColorGlyphPng(const FontFaceEntry& entry,
                                               uint32_t glyph_id,
                                               uint32_t ppem) {
    hb_font_t* font = entry.hbFont();
    if (!font || !entry.metrics().has_color_png) return OwnedHbBlob{};

    if (ppem > 0) {
        ScopedHbFont sub(hb_font_create_sub_font(font));
        if (sub.font) {
            hb_font_set_ppem(sub.font, ppem, ppem);
            hb_blob_t* blob = hb_ot_color_glyph_reference_png(
                sub.font, static_cast<hb_codepoint_t>(glyph_id));
            return OwnedHbBlob(blob);
        }
    }

    return OwnedHbBlob(hb_ot_color_glyph_reference_png(
        font, static_cast<hb_codepoint_t>(glyph_id)));
}

bool FontFaceRegistry::shapeUtf8(const FontFaceEntry& entry,
                                 std::string_view utf8,
                                 std::vector<RegistryShapedGlyph>& out_glyphs,
                                 int32_t* out_total_advance,
                                 const char* bcp47_lang,
                                 const FontVariationParams* vars,
                                 int8_t direction_override,
                                 bool* out_is_rtl) {
    out_glyphs.clear();
    if (out_total_advance) *out_total_advance = 0;
    if (out_is_rtl) *out_is_rtl = false;

    hb_font_t* font = vars ? entry.getOrCreateVariationFont(*vars) : entry.hbFont();
    if (!font) return false;
    if (utf8.empty()) return true;

    hb_buffer_t* buf = acquireThreadBuffer();
    if (!buf) return false;

    hb_buffer_add_utf8(buf,
                       utf8.data(),
                       static_cast<int>(utf8.size()),
                       0,
                       static_cast<int>(utf8.size()));
    hb_buffer_guess_segment_properties(buf);
    if (direction_override > 0) {
        hb_buffer_set_direction(buf, HB_DIRECTION_LTR);
    } else if (direction_override < 0) {
        hb_buffer_set_direction(buf, HB_DIRECTION_RTL);
    }
    if (bcp47_lang && bcp47_lang[0] != '\0') {
        hb_buffer_set_language(buf, hb_language_from_string(bcp47_lang, -1));
    }

    hb_shape(font, buf, nullptr, 0);
    if (out_is_rtl) {
        *out_is_rtl = (hb_buffer_get_direction(buf) == HB_DIRECTION_RTL);
    }

    unsigned int glyph_count = 0;
    const hb_glyph_info_t* infos = hb_buffer_get_glyph_infos(buf, &glyph_count);
    const hb_glyph_position_t* positions = hb_buffer_get_glyph_positions(buf, &glyph_count);

    out_glyphs.reserve(glyph_count);
    int32_t total_advance = 0;
    for (unsigned int i = 0; i < glyph_count; ++i) {
        RegistryShapedGlyph g;
        g.glyph_id = static_cast<uint32_t>(infos[i].codepoint);
        g.cluster = static_cast<uint32_t>(infos[i].cluster);
        g.x_advance = static_cast<int32_t>(positions[i].x_advance);
        g.y_advance = static_cast<int32_t>(positions[i].y_advance);
        g.x_offset = static_cast<int32_t>(positions[i].x_offset);
        g.y_offset = static_cast<int32_t>(positions[i].y_offset);
        total_advance += g.x_advance;
        out_glyphs.push_back(g);
    }

    if (out_total_advance) *out_total_advance = total_advance;
    return true;
}

} // namespace dong::render
