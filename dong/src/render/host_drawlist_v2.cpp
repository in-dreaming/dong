#include "host_drawlist_v2.hpp"

#include "../../include/dong_platform.h"
#include "../core/dong_runtime_v2.hpp"

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_PSD
#define STBI_NO_PIC
#define STBI_NO_PNM
#define STBI_MAX_DIMENSIONS 8192
#include "../../third_party/gpu_texture_compress/external/stb/stb_image.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>

struct DongHostContextV2 {
    dong::render::v2::HostDrawListContextV2 impl;
};

namespace dong::render::v2 {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kRadToDeg = 180.0f / kPi;
constexpr float kInv255 = 1.0f / 255.0f;

char asciiLower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool eqCI(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (asciiLower(a[i]) != asciiLower(b[i])) return false;
    }
    return true;
}

uint16_t mapFontWeight(uint8_t fw) noexcept {
    switch (fw) {
        case DONG_FONT_WEIGHT_100:    return 100u;
        case DONG_FONT_WEIGHT_200:    return 200u;
        case DONG_FONT_WEIGHT_300:    return 300u;
        case DONG_FONT_WEIGHT_400:
        case DONG_FONT_WEIGHT_NORMAL: return 400u;
        case DONG_FONT_WEIGHT_500:    return 500u;
        case DONG_FONT_WEIGHT_600:    return 600u;
        case DONG_FONT_WEIGHT_700:
        case DONG_FONT_WEIGHT_BOLD:   return 700u;
        case DONG_FONT_WEIGHT_800:    return 800u;
        case DONG_FONT_WEIGHT_900:    return 900u;
        default:                      return 400u;
    }
}

WhiteSpaceMode mapWhiteSpace(uint8_t ws) noexcept {
    switch (ws) {
        case DONG_WHITE_SPACE_NOWRAP:   return WhiteSpaceMode::Nowrap;
        case DONG_WHITE_SPACE_PRE:      return WhiteSpaceMode::Pre;
        case DONG_WHITE_SPACE_PRE_WRAP: return WhiteSpaceMode::PreWrap;
        case DONG_WHITE_SPACE_PRE_LINE: return WhiteSpaceMode::PreLine;
        default:                        return WhiteSpaceMode::Normal;
    }
}

WordBreakMode mapWordBreak(uint8_t wb) noexcept {
    switch (wb) {
        case DONG_WORD_BREAK_BREAK_ALL: return WordBreakMode::BreakAll;
        case DONG_WORD_BREAK_KEEP_ALL:  return WordBreakMode::KeepAll;
        default:                        return WordBreakMode::Normal;
    }
}

TextAlignMode mapTextAlign(uint8_t ta) noexcept {
    switch (ta) {
        case DONG_TEXT_ALIGN_CENTER:  return TextAlignMode::Center;
        case DONG_TEXT_ALIGN_RIGHT:   return TextAlignMode::Right;
        case DONG_TEXT_ALIGN_JUSTIFY: return TextAlignMode::Justify;
        default:                      return TextAlignMode::Left;
    }
}

TextOverflowMode mapTextOverflow(uint8_t to) noexcept {
    return (to == DONG_TEXT_OVERFLOW_ELLIPSIS) ? TextOverflowMode::Ellipsis : TextOverflowMode::Clip;
}

TextTransformMode mapTextTransform(uint8_t tt) noexcept {
    switch (tt) {
        case DONG_TEXT_TRANSFORM_UPPERCASE:  return TextTransformMode::Uppercase;
        case DONG_TEXT_TRANSFORM_LOWERCASE:  return TextTransformMode::Lowercase;
        case DONG_TEXT_TRANSFORM_CAPITALIZE: return TextTransformMode::Capitalize;
        default:                             return TextTransformMode::None;
    }
}

OverflowWrapMode mapOverflowWrap(uint8_t ow) noexcept {
    switch (ow) {
        case DONG_OVERFLOW_WRAP_BREAK_WORD: return OverflowWrapMode::BreakWord;
        case DONG_OVERFLOW_WRAP_ANYWHERE:   return OverflowWrapMode::Anywhere;
        default:                            return OverflowWrapMode::Normal;
    }
}

VerticalAlignMode mapVerticalAlign(uint8_t va) noexcept {
    switch (va) {
        case DONG_VERTICAL_ALIGN_TOP:
        case DONG_VERTICAL_ALIGN_TEXT_TOP:    return VerticalAlignMode::Top;
        case DONG_VERTICAL_ALIGN_MIDDLE:      return VerticalAlignMode::Middle;
        case DONG_VERTICAL_ALIGN_BOTTOM:
        case DONG_VERTICAL_ALIGN_TEXT_BOTTOM: return VerticalAlignMode::Bottom;
        case DONG_VERTICAL_ALIGN_SUB:         return VerticalAlignMode::Sub;
        case DONG_VERTICAL_ALIGN_SUPER:       return VerticalAlignMode::Super;
        default:                              return VerticalAlignMode::Baseline;
    }
}

uint32_t premulColor(uint32_t straight_rgba8) noexcept {
    const uint8_t r = static_cast<uint8_t>((straight_rgba8 >> 24u) & 0xFFu);
    const uint8_t g = static_cast<uint8_t>((straight_rgba8 >> 16u) & 0xFFu);
    const uint8_t b = static_cast<uint8_t>((straight_rgba8 >> 8u) & 0xFFu);
    const uint8_t a = static_cast<uint8_t>(straight_rgba8 & 0xFFu);
    return packRgba8Premul(r, g, b, a);
}

uint32_t premulWithOpacity(uint32_t straight_rgba8, float opacity) noexcept {
    const uint8_t r = static_cast<uint8_t>((straight_rgba8 >> 24u) & 0xFFu);
    const uint8_t g = static_cast<uint8_t>((straight_rgba8 >> 16u) & 0xFFu);
    const uint8_t b = static_cast<uint8_t>((straight_rgba8 >> 8u) & 0xFFu);
    const float a_f = static_cast<float>(straight_rgba8 & 0xFFu) * std::clamp(opacity, 0.0f, 1.0f);
    const uint8_t a = static_cast<uint8_t>(std::clamp(std::lround(a_f), 0l, 255l));
    return packRgba8Premul(r, g, b, a);
}

DongDrawColorV2 unpremulRgba8ToColor(uint32_t premul_rgba8) noexcept {
    const uint8_t pr = static_cast<uint8_t>((premul_rgba8 >> 24u) & 0xFFu);
    const uint8_t pg = static_cast<uint8_t>((premul_rgba8 >> 16u) & 0xFFu);
    const uint8_t pb = static_cast<uint8_t>((premul_rgba8 >> 8u) & 0xFFu);
    const uint8_t a = static_cast<uint8_t>(premul_rgba8 & 0xFFu);
    if (a == 0u) return DongDrawColorV2{0.0f, 0.0f, 0.0f, 0.0f};
    const float af = static_cast<float>(a) * kInv255;
    if (a == 255u) {
        return DongDrawColorV2{
            static_cast<float>(pr) * kInv255,
            static_cast<float>(pg) * kInv255,
            static_cast<float>(pb) * kInv255,
            1.0f,
        };
    }
    const float inv_a = 1.0f / static_cast<float>(a);
    return DongDrawColorV2{
        std::min(1.0f, static_cast<float>(pr) * inv_a),
        std::min(1.0f, static_cast<float>(pg) * inv_a),
        std::min(1.0f, static_cast<float>(pb) * inv_a),
        af,
    };
}

DongDrawColorV2 straightRgba8ToColor(uint32_t rgba8) noexcept {
    return DongDrawColorV2{
        static_cast<float>((rgba8 >> 24u) & 0xFFu) * kInv255,
        static_cast<float>((rgba8 >> 16u) & 0xFFu) * kInv255,
        static_cast<float>((rgba8 >> 8u) & 0xFFu) * kInv255,
        static_cast<float>(rgba8 & 0xFFu) * kInv255,
    };
}

std::string_view extractImageUrlPath(std::string_view raw) noexcept {
    while (!raw.empty() && (raw.front() == ' ' || raw.front() == '\t')) raw.remove_prefix(1);
    while (!raw.empty() && (raw.back() == ' ' || raw.back() == '\t')) raw.remove_suffix(1);
    if (raw.size() >= 5 && eqCI(raw.substr(0, 4), "url(") && raw.back() == ')') {
        raw.remove_prefix(4);
        raw.remove_suffix(1);
        while (!raw.empty() && (raw.front() == ' ' || raw.front() == '\t')) raw.remove_prefix(1);
        while (!raw.empty() && (raw.back() == ' ' || raw.back() == '\t')) raw.remove_suffix(1);
    }
    if (raw.size() >= 2 &&
        ((raw.front() == '"' && raw.back() == '"') ||
         (raw.front() == '\'' && raw.back() == '\''))) {
        raw.remove_prefix(1);
        raw.remove_suffix(1);
    }
    return raw;
}

uint32_t decodeUtf8Next(std::string_view s, size_t& pos) noexcept {
    if (pos >= s.size()) return 0u;
    const uint8_t b0 = static_cast<uint8_t>(s[pos]);
    if (b0 < 0x80u) {
        ++pos;
        return b0;
    }
    if ((b0 & 0xE0u) == 0xC0u && pos + 1u < s.size()) {
        const uint32_t cp = ((b0 & 0x1Fu) << 6u) | (static_cast<uint8_t>(s[pos + 1u]) & 0x3Fu);
        pos += 2u;
        return cp;
    }
    if ((b0 & 0xF0u) == 0xE0u && pos + 2u < s.size()) {
        const uint32_t cp = ((b0 & 0x0Fu) << 12u) |
                            ((static_cast<uint8_t>(s[pos + 1u]) & 0x3Fu) << 6u) |
                            (static_cast<uint8_t>(s[pos + 2u]) & 0x3Fu);
        pos += 3u;
        return cp;
    }
    if ((b0 & 0xF8u) == 0xF0u && pos + 3u < s.size()) {
        const uint32_t cp = ((b0 & 0x07u) << 18u) |
                            ((static_cast<uint8_t>(s[pos + 1u]) & 0x3Fu) << 12u) |
                            ((static_cast<uint8_t>(s[pos + 2u]) & 0x3Fu) << 6u) |
                            (static_cast<uint8_t>(s[pos + 3u]) & 0x3Fu);
        pos += 4u;
        return cp;
    }
    ++pos;
    return 0xFFFDu;
}

bool readFileViaPlatformOrDisk(const std::string& path, std::vector<uint8_t>& out_bytes) {
    out_bytes.clear();
    if (DongPlatform* plat = dong_platform_get()) {
        if (DongFileSystem* fs = dong_platform_get_file_system(plat)) {
            DongFileData fd{};
            if (dong_fs_read_all(fs, path.c_str(), &fd) == DONG_FS_OK && fd.data && fd.size > 0u) {
                out_bytes.assign(static_cast<const uint8_t*>(fd.data),
                                 static_cast<const uint8_t*>(fd.data) + fd.size);
                dong_fs_free_data(fs, &fd);
                return true;
            }
            if (fd.data) dong_fs_free_data(fs, &fd);
        }
    }
#if !defined(__wasm__)
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    if (std::fseek(f, 0, SEEK_END) != 0) {
        std::fclose(f);
        return false;
    }
    const long sz = std::ftell(f);
    if (sz <= 0) {
        std::fclose(f);
        return false;
    }
    std::fseek(f, 0, SEEK_SET);
    out_bytes.resize(static_cast<size_t>(sz));
    const size_t n = std::fread(out_bytes.data(), 1u, static_cast<size_t>(sz), f);
    std::fclose(f);
    out_bytes.resize(n);
    return n > 0u;
#else
    return false;
#endif
}

} // namespace

// ============================================================================
// HostDrawListContextV2
// ============================================================================

HostDrawListContextV2::HostDrawListContextV2()
    : font_resolver_(font_registry_) {
    font_slots_.push_back(FontSlot{});     // Reserve 0 = invalid
    texture_slots_.push_back(TextureSlot{}); // Reserve 0 = invalid
}

HostDrawListContextV2::~HostDrawListContextV2() {
    for (auto& kv : view_states_) {
        if (kv.first) {
            const_cast<DongView*>(kv.first)->impl.setMeasureCallback(nullptr, nullptr);
        }
    }
    view_states_.clear();
}

DongResult HostDrawListContextV2::setTextProvider(const DongHostTextProviderV2* provider) {
    if (provider) {
        text_provider_ = *provider;
        has_text_provider_ = (provider->measure_text != nullptr);
    } else {
        text_provider_ = DongHostTextProviderV2{};
        has_text_provider_ = false;
    }
    for (auto& kv : view_states_) {
        kv.second->text_cache.clear();
        kv.second->text_node_keys.clear();
        const_cast<DongView*>(kv.first)->impl.markLayoutDirty();
    }
    return DONG_RESULT_OK;
}

DongResult HostDrawListContextV2::registerMemoryFont(const char* family,
                                                   int32_t weight,
                                                   int32_t italic,
                                                   const uint8_t* data,
                                                   size_t len) {
    if (!data || len == 0u) return DONG_RESULT_ERR_INVALID_ARG;
    const std::string_view fam = (family && family[0]) ? std::string_view(family) : std::string_view("sans-serif");
    const uint16_t w = (weight >= 100 && weight <= 900) ? static_cast<uint16_t>(weight) : 0u;
    const size_t added = font_resolver_.addCustomFontMemory(fam, data, len, w, italic != 0);
    if (added == 0u) return DONG_RESULT_ERR_INVALID_ARG;
    default_font_id_ = 0u; // Re-resolve default now that a real font is present
    for (auto& kv : view_states_) {
        kv.second->text_cache.clear();
        kv.second->text_node_keys.clear();
        const_cast<DongView*>(kv.first)->impl.markLayoutDirty();
    }
    return DONG_RESULT_OK;
}

uint32_t HostDrawListContextV2::internFontFace(const std::string& path, uint32_t face_index) {
    if (path.empty()) return 0u;
    const std::string cache_key = path + "#" + std::to_string(face_index);
    if (auto it = font_key_to_id_.find(cache_key); it != font_key_to_id_.end()) {
        return it->second;
    }
    auto entry = font_registry_.getOrLoadFace(path, face_index);
    if (!entry) return 0u;
    const uint32_t id = static_cast<uint32_t>(font_slots_.size());
    FontSlot slot{};
    slot.key = path;
    slot.face_index = face_index;
    slot.is_host_provider = false;
    slot.face = std::move(entry);
    font_slots_.push_back(std::move(slot));
    font_key_to_id_.emplace(cache_key, id);
    return id;
}

uint32_t HostDrawListContextV2::internHostFont(std::string_view family,
                                               int32_t weight,
                                               int32_t italic) {
    const std::string fam = family.empty() ? std::string("sans-serif") : std::string(family);
    const int32_t w = (weight >= 100 && weight <= 900) ? weight : 400;
    const int32_t it_flag = italic ? 1 : 0;
    const std::string spec = "host://" + fam + ":" + std::to_string(w) + ":" + std::to_string(it_flag);
    if (auto it = font_key_to_id_.find(spec); it != font_key_to_id_.end()) {
        return it->second;
    }
    const uint32_t id = static_cast<uint32_t>(font_slots_.size());
    FontSlot slot{};
    slot.key = spec;
    slot.is_host_provider = true;
    slot.host_family = fam;
    slot.host_weight = w;
    slot.host_italic = it_flag;
    font_slots_.push_back(std::move(slot));
    font_key_to_id_.emplace(spec, id);
    return id;
}

uint32_t HostDrawListContextV2::ensureDefaultFontId() {
    if (default_font_id_ != 0u) return default_font_id_;
    const ResolvedFont rf = font_resolver_.resolve("sans-serif", 400u, false, true);
    if (rf.valid()) {
        default_font_id_ = internFontFace(rf.path, rf.face_index);
        if (default_font_id_ != 0u) return default_font_id_;
    }
    if (has_text_provider_) {
        default_font_id_ = internHostFont("sans-serif", 400, 0);
        return default_font_id_;
    }
    return 0u;
}

uint32_t HostDrawListContextV2::resolveFontId(const dom::ComputedStyleCore& st,
                                              const dom::AtomTable& atoms) {
    const uint16_t weight = mapFontWeight(st.font_weight);
    const bool italic = (st.font_style == DONG_FONT_STYLE_ITALIC ||
                         st.font_style == DONG_FONT_STYLE_OBLIQUE);
    std::string_view fam = "sans-serif";
    if (st.font_family_atom != 0u) {
        const std::string_view resolved_name = atoms.resolve(st.font_family_atom);
        if (!resolved_name.empty()) fam = resolved_name;
    }

    const ResolvedFont rf = font_resolver_.resolve(fam, weight, italic, true);
    if (rf.valid()) {
        const uint32_t fid = internFontFace(rf.path, rf.face_index);
        if (fid != 0u) return fid;
    }
    if (has_text_provider_) {
        return internHostFont(fam, static_cast<int32_t>(weight), italic ? 1 : 0);
    }
    return ensureDefaultFontId();
}

uint32_t HostDrawListContextV2::loadOrInternImage(DongView* view,
                                                  std::string_view raw_url,
                                                  uint32_t& out_w,
                                                  uint32_t& out_h) {
    out_w = 0u;
    out_h = 0u;
    const std::string_view path_sv = extractImageUrlPath(raw_url);
    if (path_sv.empty()) return 0u;

    std::string resolved_key(path_sv);
    const bool is_http = (path_sv.size() >= 7u &&
                          (eqCI(path_sv.substr(0, 7), "http://") ||
                           eqCI(path_sv.substr(0, 8), "https://")));
    if (!is_http && view && !view->impl.resourceRoot().empty()) {
        const bool is_abs = (!path_sv.empty() && (path_sv[0] == '/' || path_sv[0] == '\\')) ||
                            (path_sv.size() >= 2u && path_sv[1] == ':');
        if (!is_abs) {
            const std::string_view root = view->impl.resourceRoot();
            resolved_key.assign(root);
            if (!resolved_key.empty() && resolved_key.back() != '/' && resolved_key.back() != '\\') {
                resolved_key.push_back('/');
            }
            resolved_key.append(path_sv);
        }
    }

    if (auto it = image_key_to_id_.find(resolved_key); it != image_key_to_id_.end()) {
        const TextureSlot& ts = texture_slots_[it->second];
        out_w = ts.width;
        out_h = ts.height;
        return ts.image_id;
    }

    TextureSlot slot{};
    slot.image_id = static_cast<uint32_t>(texture_slots_.size());
    slot.source_path = resolved_key;

    if (!is_http) {
        std::vector<uint8_t> encoded;
        if (readFileViaPlatformOrDisk(resolved_key, encoded) && !encoded.empty()) {
            int w = 0, h = 0, comp = 0;
            unsigned char* rgba = stbi_load_from_memory(
                encoded.data(), static_cast<int>(encoded.size()), &w, &h, &comp, 4);
            if (rgba && w > 0 && h > 0) {
                slot.width = static_cast<uint32_t>(w);
                slot.height = static_cast<uint32_t>(h);
                const size_t bytes = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
                slot.rgba_pixels.assign(rgba, rgba + bytes);
                stbi_image_free(rgba);
            } else if (rgba) {
                stbi_image_free(rgba);
            }
        }
    }

    out_w = slot.width;
    out_h = slot.height;
    const uint32_t id = slot.image_id;
    texture_slots_.push_back(std::move(slot));
    image_key_to_id_.emplace(resolved_key, id);
    return id;
}

bool HostDrawListContextV2::textShaperCallback(void* user_data,
                                               std::string_view utf8_slice,
                                               const FontRequestParams& params,
                                               std::vector<ShapedGlyphV2>& out_glyphs) {
    out_glyphs.clear();
    auto* self = static_cast<HostDrawListContextV2*>(user_data);
    if (!self || utf8_slice.empty()) return true;

    const uint32_t fid = static_cast<uint32_t>(params.font_handle);
    if (fid == 0u || fid >= self->font_slots_.size()) return false;
    const FontSlot& slot = self->font_slots_[fid];

    // Path A: Native/Memory HarfBuzz face shaping (with per-codepoint fallback).
    if (!slot.is_host_provider && slot.face) {
        std::vector<RegistryShapedGlyph> shaped;
        if (!FontFaceRegistry::shapeUtf8(*slot.face, utf8_slice, shaped)) {
            return false;
        }
        const FontFaceMetrics& fm = slot.face->metrics();
        out_glyphs.reserve(shaped.size());
        for (size_t i = 0; i < shaped.size(); ++i) {
            const auto& sg = shaped[i];
            if (sg.glyph_id != 0u) {
                ShapedGlyphV2 g{};
                g.glyph_id = sg.glyph_id;
                g.cluster = sg.cluster;
                g.x_advance = static_cast<float>(sg.x_advance);
                g.x_offset = static_cast<float>(sg.x_offset);
                g.y_offset = static_cast<float>(sg.y_offset);
                g.font_handle = fid;
                g.units_per_em = fm.units_per_em > 0u ? fm.units_per_em : 1000u;
                g.ascender = fm.ascender;
                g.descender = fm.descender;
                g.line_gap = fm.line_gap;
                out_glyphs.push_back(g);
                continue;
            }

            // Missing glyph (.notdef): decode cluster codepoint and find fallback font or host provider.
            size_t cp_pos = std::min<size_t>(sg.cluster, utf8_slice.size());
            const uint32_t cp = decodeUtf8Next(utf8_slice, cp_pos);
            if (cp == 0u) continue;

            const ResolvedFont fb = self->font_resolver_.findFallbackForCodepoint(
                cp, "sans-serif", params.font_weight, params.italic, true);
            if (fb.valid()) {
                const uint32_t fb_fid = self->internFontFace(fb.path, fb.face_index);
                if (fb_fid != 0u && fb_fid < self->font_slots_.size() && self->font_slots_[fb_fid].face) {
                    const auto& fb_entry = *self->font_slots_[fb_fid].face;
                    uint32_t fb_gid = 0u;
                    if (FontFaceRegistry::getNominalGlyph(fb_entry, cp, fb_gid) && fb_gid != 0u) {
                        int32_t adv = 0;
                        (void)FontFaceRegistry::getGlyphAdvance(fb_entry, fb_gid, adv);
                        const FontFaceMetrics& fbm = fb_entry.metrics();
                        ShapedGlyphV2 g{};
                        g.glyph_id = fb_gid;
                        g.cluster = sg.cluster;
                        g.x_advance = static_cast<float>(adv);
                        g.font_handle = fb_fid;
                        g.units_per_em = fbm.units_per_em > 0u ? fbm.units_per_em : 1000u;
                        g.ascender = fbm.ascender;
                        g.descender = fbm.descender;
                        g.line_gap = fbm.line_gap;
                        out_glyphs.push_back(g);
                        continue;
                    }
                }
            }

            if (self->has_text_provider_ && self->text_provider_.measure_text) {
                const uint32_t host_fid = self->internHostFont(
                    "sans-serif", static_cast<int32_t>(params.font_weight), params.italic ? 1 : 0);
                const size_t cp_end = cp_pos;
                const size_t cp_start = std::min<size_t>(sg.cluster, cp_end);
                const std::string_view ch_sv = utf8_slice.substr(cp_start, cp_end - cp_start);
                float metrics[4] = {params.font_size * 0.6f, params.font_size * 0.8f,
                                    params.font_size * 0.2f, params.font_size * 1.2f};
                (void)self->text_provider_.measure_text(
                    self->text_provider_.user_data,
                    ch_sv.data(), ch_sv.size(),
                    "sans-serif", 10u,
                    static_cast<int32_t>(params.font_weight), params.italic ? 1 : 0,
                    params.font_size, metrics);
                ShapedGlyphV2 g{};
                g.glyph_id = cp;
                g.cluster = sg.cluster;
                g.x_advance = metrics[0];
                g.font_handle = host_fid;
                g.units_per_em = 0u; // Already in px
                g.ascender = metrics[1];
                g.descender = -std::fabs(metrics[2]);
                g.line_gap = std::max(0.0f, metrics[3] - (metrics[1] + std::fabs(metrics[2])));
                out_glyphs.push_back(g);
                continue;
            }

            // Preserve original .notdef glyph if no fallback exists.
            ShapedGlyphV2 g{};
            g.glyph_id = sg.glyph_id;
            g.cluster = sg.cluster;
            g.x_advance = static_cast<float>(sg.x_advance);
            g.font_handle = fid;
            g.units_per_em = fm.units_per_em > 0u ? fm.units_per_em : 1000u;
            g.ascender = fm.ascender;
            g.descender = fm.descender;
            g.line_gap = fm.line_gap;
            out_glyphs.push_back(g);
        }
        return true;
    }

    // Path B: Zero-font-bundle host text provider (Web/Minigame Canvas2D).
    if (slot.is_host_provider && self->has_text_provider_ && self->text_provider_.measure_text) {
        const float fsz = params.font_size > 0.0f ? params.font_size : 16.0f;
        size_t pos = 0u;
        while (pos < utf8_slice.size()) {
            const size_t start = pos;
            const uint32_t cp = decodeUtf8Next(utf8_slice, pos);
            if (cp == 0u) break;
            const std::string_view ch_sv = utf8_slice.substr(start, pos - start);
            float metrics[4] = {fsz * 0.55f, fsz * 0.82f, fsz * 0.22f, fsz * 1.2f};
            (void)self->text_provider_.measure_text(
                self->text_provider_.user_data,
                ch_sv.data(), ch_sv.size(),
                slot.host_family.c_str(), slot.host_family.size(),
                slot.host_weight, slot.host_italic, fsz, metrics);
            ShapedGlyphV2 g{};
            g.glyph_id = cp;
            g.cluster = static_cast<uint32_t>(start);
            g.x_advance = metrics[0];
            g.font_handle = fid;
            g.units_per_em = 0u;
            g.ascender = metrics[1];
            g.descender = -std::fabs(metrics[2]);
            g.line_gap = std::max(0.0f, metrics[3] - (metrics[1] + std::fabs(metrics[2])));
            out_glyphs.push_back(g);
        }
        return true;
    }

    // Fallback proportional metrics when neither font files nor host text provider exist.
    const float fsz = params.font_size > 0.0f ? params.font_size : 16.0f;
    size_t pos = 0u;
    while (pos < utf8_slice.size()) {
        const size_t start = pos;
        const uint32_t cp = decodeUtf8Next(utf8_slice, pos);
        if (cp == 0u) break;
        ShapedGlyphV2 g{};
        g.glyph_id = cp;
        g.cluster = static_cast<uint32_t>(start);
        g.x_advance = (cp >= 0x2E80u) ? fsz : (fsz * 0.55f);
        g.font_handle = fid;
        g.units_per_em = 0u;
        g.ascender = fsz * 0.8f;
        g.descender = -fsz * 0.2f;
        g.line_gap = fsz * 0.2f;
        out_glyphs.push_back(g);
    }
    return true;
}

void HostDrawListContextV2::measureCallback(void* user_data,
                                            DongView* view,
                                            DongNodeHandle node,
                                            float known_w,
                                            float known_h,
                                            float avail_w,
                                            float /*avail_h*/,
                                            uint32_t w_kind,
                                            uint32_t /*h_kind*/,
                                            float* out_width,
                                            float* out_height) {
    *out_width = 0.0f;
    *out_height = 0.0f;
    auto* self = static_cast<HostDrawListContextV2*>(user_data);
    if (!self || !view) return;

    const auto& arena = view->impl.arena();
    const DongNodeKind kind = arena.nodeKind(node);

    // 1) Replaced <img> elements.
    if (kind == DONG_NODE_ELEMENT) {
        const dom::ElementData* e = arena.getElement(node);
        if (e && e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Img)) {
            std::string_view src_v;
            float nat_w = 0.0f;
            float nat_h = 0.0f;
            if (arena.getAttr(node, static_cast<DongAtomId>(dom::BuiltinAtom::Src), &src_v) == DONG_RESULT_OK &&
                !src_v.empty()) {
                uint32_t iw = 0u, ih = 0u;
                (void)self->loadOrInternImage(view, src_v, iw, ih);
                nat_w = static_cast<float>(iw);
                nat_h = static_cast<float>(ih);
            }
            const bool has_kw = !std::isnan(known_w);
            const bool has_kh = !std::isnan(known_h);
            if (has_kw && has_kh) {
                *out_width = known_w;
                *out_height = known_h;
            } else if (has_kw && nat_w > 0.0f && nat_h > 0.0f) {
                *out_width = known_w;
                *out_height = known_w * (nat_h / nat_w);
            } else if (has_kh && nat_w > 0.0f && nat_h > 0.0f) {
                *out_width = known_h * (nat_w / nat_h);
                *out_height = known_h;
            } else {
                *out_width = nat_w;
                *out_height = nat_h;
            }
        }
        return;
    }

    // 2) Text leaf shaping & IFC line wrapping.
    if (kind != DONG_NODE_TEXT) return;
    std::string_view text;
    if (arena.getText(node, &text) != DONG_RESULT_OK || text.empty()) return;

    auto vs_it = self->view_states_.find(view);
    if (vs_it == self->view_states_.end() || !vs_it->second) return;
    ViewDrawState& vstate = *vs_it->second;

    const DongNodeHandle parent = arena.parent(node);
    const dom::ComputedStyleCore* pstyle = arena.isAlive(parent) ? view->impl.styleFor(parent) : nullptr;
    const dom::ComputedStyleCore default_st{};
    const dom::ComputedStyleCore& st = pstyle ? *pstyle : default_st;

    const float font_size = (st.font_size > 0.0f) ? st.font_size : 16.0f;
    const uint32_t fid = self->resolveFontId(st, arena.atoms());
    if (fid == 0u) return;

    InlineSpanInput span{};
    span.style_run_id = node.index;
    span.utf8_text = text;
    span.font_handle = fid;
    span.color_rgba8 = st.color.rgba8;
    span.font_size = font_size;
    span.font_weight = mapFontWeight(st.font_weight);
    span.italic = (st.font_style == DONG_FONT_STYLE_ITALIC || st.font_style == DONG_FONT_STYLE_OBLIQUE);

    ParagraphStyle pcfg{};
    pcfg.white_space = mapWhiteSpace(st.white_space);
    pcfg.word_break = mapWordBreak(st.word_break);
    pcfg.text_align = mapTextAlign(st.text_align);
    pcfg.text_overflow = mapTextOverflow(st.text_overflow);
    pcfg.base_font_size_px = font_size;
    pcfg.fallback_font_handle = self->ensureDefaultFontId();
    pcfg.ellipsis_color_rgba8 = st.color.rgba8;
    if (!st.hasDefaultRare()) {
        const auto& sr = st.rare();
        span.letter_spacing_px = sr.letter_spacing;
        span.word_spacing_px = sr.word_spacing;
        span.text_transform = mapTextTransform(sr.text_transform);
        span.vertical_align = mapVerticalAlign(sr.vertical_align);
        pcfg.overflow_wrap = mapOverflowWrap(sr.overflow_wrap);
        pcfg.text_indent_px = sr.text_indent;
    }

    if (st.flags & dom::kStyleFlagHasLineHeight) {
        if (st.line_height.isPx()) {
            pcfg.line_height = std::max(1.0f, st.line_height.value());
            pcfg.line_height_is_px = true;
        } else if (st.line_height.unit() == dom::LengthUnit::Unitless) {
            pcfg.line_height = std::max(0.5f, st.line_height.value());
            pcfg.line_height_is_px = false;
        } else if (st.line_height.isPercent()) {
            pcfg.line_height = std::max(0.5f, st.line_height.value() * 0.01f);
            pcfg.line_height_is_px = false;
        } else if (st.line_height.unit() == dom::LengthUnit::Em) {
            pcfg.line_height = std::max(0.5f, st.line_height.value());
            pcfg.line_height_is_px = false;
        } else if (st.line_height.unit() == dom::LengthUnit::Rem) {
            pcfg.line_height = std::max(1.0f, st.line_height.value() * view->impl.rootFontSize());
            pcfg.line_height_is_px = true;
        }
    }

    const InlineSpanInput spans[1] = {span};
    const uint64_t content_hash = hashParagraphInput(pcfg, spans, 1u);
    const IntrinsicWidths iw = vstate.text_cache.measureIntrinsic(
        content_hash, pcfg, spans, 1u, &HostDrawListContextV2::textShaperCallback, self);

    float target_w = iw.max_content_width;
    if (!std::isnan(known_w)) {
        target_w = std::max(0.0f, known_w);
    } else if (w_kind == DONG_TAFFY_AVAILABLE_DEFINITE) {
        target_w = std::max(0.0f, avail_w);
    } else if (w_kind == DONG_TAFFY_AVAILABLE_MIN_CONTENT) {
        target_w = iw.min_content_width;
    }

    const ParagraphLayout* pl = vstate.text_cache.getOrLayout(
        content_hash, target_w, pcfg, spans, 1u, &HostDrawListContextV2::textShaperCallback, self);
    if (!pl) return;

    vstate.text_node_keys[node.index] = {content_hash, target_w};
    vstate.text_baseline_by_slot[node.index] =
        pl->lines.empty() ? pl->content_height : pl->lines[0].baseline_y;

    *out_width = !std::isnan(known_w) ? known_w : std::ceil(pl->content_width);
    *out_height = !std::isnan(known_h) ? known_h : std::ceil(pl->content_height);
}

float HostDrawListContextV2::baselineCallback(void* user_data,
                                              DongView* view,
                                              DongNodeHandle node,
                                              float /*measured_w*/,
                                              float measured_h) {
    auto* self = static_cast<HostDrawListContextV2*>(user_data);
    if (!self || !view) return -1.0f;
    auto it = self->view_states_.find(view);
    if (it == self->view_states_.end() || !it->second) return -1.0f;
    if (auto bit = it->second->text_baseline_by_slot.find(node.index);
        bit != it->second->text_baseline_by_slot.end()) {
        return bit->second;
    }
    return measured_h;
}

DongResult HostDrawListContextV2::attachView(DongView* view) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    auto it = view_states_.find(view);
    if (it == view_states_.end()) {
        view_states_.emplace(view, std::make_unique<ViewDrawState>());
    }
    view->impl.setMeasureCallback(&HostDrawListContextV2::measureCallback, this);
    view->impl.setBaselineCallback(&HostDrawListContextV2::baselineCallback, this);
    view->impl.markLayoutDirty();
    return DONG_RESULT_OK;
}

DongResult HostDrawListContextV2::detachView(DongView* view) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    view->impl.setMeasureCallback(nullptr, nullptr);
    view->impl.setBaselineCallback(nullptr, nullptr);
    view_states_.erase(view);
    return DONG_RESULT_OK;
}

void HostDrawListContextV2::invalidateView(DongView* view) {
    if (!view) return;
    if (auto it = view_states_.find(view); it != view_states_.end() && it->second) {
        it->second->text_cache.clear();
        it->second->text_node_keys.clear();
    }
    view->impl.markLayoutDirty();
}

void HostDrawListContextV2::stageParagraphTextRun(ViewDrawState& vstate,
                                                  const ParagraphLayout& layout,
                                                  const PositionedGlyphRun& run,
                                                  float origin_x,
                                                  float origin_y,
                                                  uint32_t& out_run_id,
                                                  RectF& out_bounds) {
    const uint32_t g_start = static_cast<uint32_t>(vstate.staged_glyphs.size());
    const float base_x = origin_x + run.baseline_x;
    const float base_y = origin_y + run.baseline_y;
    const uint32_t fid = static_cast<uint32_t>(run.font_handle);
    if (fid == 0u || fid >= font_slots_.size()) {
        out_run_id = 0u;
        out_bounds = RectF{};
        return;
    }
    const FontSlot& fs = font_slots_[fid];

    const size_t begin = run.glyph_offset;
    const size_t end = std::min(layout.positioned_glyphs.size(), begin + run.glyph_count);
    for (size_t gi = begin; gi < end; ++gi) {
        const PositionedGlyph& pg = layout.positioned_glyphs[gi];

        DongDrawGlyphV2 dg{};
        dg.glyph_id = pg.glyph_id;
        dg.font_id = fid;
        if (fs.is_host_provider) {
            dg.pen_x = pg.x - run.baseline_x;
            dg.pen_y = pg.y - run.baseline_y;
            dg.units_per_em = 0u;
            dg.flags = DONG_GLYPH_V2_HOST_CODEPOINT;
        } else {
            const uint32_t upem = (fs.face && fs.face->metrics().units_per_em > 0u)
                                      ? fs.face->metrics().units_per_em
                                      : 1000u;
            const float px_to_fu = (run.font_size > 0.0f)
                                       ? (static_cast<float>(upem) / run.font_size)
                                       : 1.0f;
            dg.pen_x = (pg.x - run.baseline_x) * px_to_fu;
            dg.pen_y = (pg.y - run.baseline_y) * px_to_fu;
            dg.units_per_em = upem;
            dg.flags = DONG_GLYPH_V2_NONE;
            if (fs.face && (fs.face->metrics().has_color_layers || fs.face->metrics().has_color_png)) {
                const ColorGlyphInfo ci = FontFaceRegistry::detectColorGlyph(*fs.face, pg.glyph_id, 0u);
                if (ci.has_layers || ci.has_png) {
                    dg.flags |= DONG_GLYPH_V2_COLOR_EMOJI;
                }
            }
        }
        vstate.staged_glyphs.push_back(dg);
    }

    const uint32_t g_count = static_cast<uint32_t>(vstate.staged_glyphs.size()) - g_start;
    PendingTextRun pr{};
    pr.font_size = run.font_size > 0.0f ? run.font_size : 16.0f;
    pr.baseline_x = base_x;
    pr.baseline_y = base_y;
    pr.color_rgba8 = run.color_rgba8;
    pr.glyph_offset = g_start;
    pr.glyph_count = g_count;
    vstate.pending_text_runs.push_back(pr);
    out_run_id = static_cast<uint32_t>(vstate.pending_text_runs.size()); // 1-based

    out_bounds = RectF{
        base_x,
        base_y - pr.font_size * 0.85f,
        std::max(1.0f, run.advance_width),
        std::max(1.0f, pr.font_size * 1.2f),
    };
}

void HostDrawListContextV2::emitCanvasBackground(const dong::core::DongViewV2& view_impl,
                                                 uint32_t vp_w,
                                                 uint32_t vp_h,
                                                 DrawListEmitterV2& emitter) const {
    const auto& arena = view_impl.arena();
    const DongNodeHandle html_h = view_impl.rootHandle();
    if (!arena.isAlive(html_h)) return;

    auto hasBg = [](const dom::ComputedStyleCore* st) -> bool {
        if (!st) return false;
        if (!st->background_color.isTransparent()) return true;
        if (!st->hasDefaultRare() && st->rare().gradient_kind != dom::GradientKind::None &&
            !st->rare().gradient_stops.empty()) {
            return true;
        }
        return false;
    };

    const dom::ComputedStyleCore* canvas_st = view_impl.styleFor(html_h);
    if (!hasBg(canvas_st)) {
        for (DongNodeHandle ch = arena.firstChild(html_h); arena.isAlive(ch); ch = arena.nextSibling(ch)) {
            const dom::ElementData* ce = arena.getElement(ch);
            if (ce && ce->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Body)) {
                const dom::ComputedStyleCore* bs = view_impl.styleFor(ch);
                if (hasBg(bs)) canvas_st = bs;
                break;
            }
        }
    }
    if (!canvas_st) return;

    const RectF vp_rect{0.0f, 0.0f, static_cast<float>(vp_w), static_cast<float>(vp_h)};
    if (!canvas_st->background_color.isTransparent()) {
        emitter.emitRect(vp_rect, premulColor(canvas_st->background_color.rgba8));
    }
    if (!canvas_st->hasDefaultRare() && canvas_st->rare().gradient_kind != dom::GradientKind::None &&
        !canvas_st->rare().gradient_stops.empty()) {
        const auto& rare = canvas_st->rare();
        auto emitLayer = [&](dom::GradientKind kind, uint8_t repeating, float angle_deg,
                             float cx, float cy, float rx, float ry,
                             const std::vector<dom::GradientStopRecord>& raw_stops) {
            if (raw_stops.empty()) return;
            std::vector<DongGradientStopV2> stops;
            stops.reserve(raw_stops.size());
            for (const auto& s : raw_stops) {
                DongGradientStopV2 gs{};
                gs.pos = s.position;
                const DongDrawColorV2 c = straightRgba8ToColor(s.color.rgba8);
                gs.color[0] = c.r; gs.color[1] = c.g; gs.color[2] = c.b; gs.color[3] = c.a;
                stops.push_back(gs);
            }
            const uint8_t flags = static_cast<uint8_t>(
                kItemFlagGradStopStraight | (repeating ? kItemFlagRepeating : 0u));
            if (kind == dom::GradientKind::Linear) {
                emitter.emitLinearGradient(vp_rect, {}, angle_deg * (kPi / 180.0f),
                                           stops.data(), static_cast<uint32_t>(stops.size()), flags);
            } else if (kind == dom::GradientKind::Radial) {
                emitter.emitRadialGradient(vp_rect, {}, cx, cy, rx, ry,
                                           stops.data(), static_cast<uint32_t>(stops.size()), flags);
            } else if (kind == dom::GradientKind::Conic) {
                emitter.emitConicGradient(vp_rect, {}, angle_deg * (kPi / 180.0f), cx, cy,
                                          stops.data(), static_cast<uint32_t>(stops.size()), flags);
            }
        };
        for (size_t gi = rare.extra_bg_gradients.size(); gi > 0u; --gi) {
            const auto& eg = rare.extra_bg_gradients[gi - 1u];
            emitLayer(eg.kind, eg.repeating, eg.angle_deg, eg.cx, eg.cy, eg.rx, eg.ry, eg.stops);
        }
        emitLayer(rare.gradient_kind, rare.gradient_repeating, rare.gradient_angle_deg,
                  rare.gradient_cx, rare.gradient_cy, rare.gradient_rx, rare.gradient_ry,
                  rare.gradient_stops);
    }
}

void HostDrawListContextV2::emitSceneGraph(const dong::core::DongViewV2& view_impl,
                                           ViewDrawState& vstate,
                                           DrawListEmitterV2& emitter) {
    const auto& nodes = view_impl.sceneNodes();
    if (nodes.size() <= 1u) return;

    const uint32_t def_fid = ensureDefaultFontId();
    auto walk = [&](auto& self_fn, uint32_t slot, float parent_x, float parent_y, float parent_op) -> void {
        if (slot == 0u || slot >= nodes.size()) return;
        const auto& n = nodes[slot];
        if (!n.alive || !n.visible) return;
        const float ax = parent_x + n.x;
        const float ay = parent_y + n.y;
        const float op = std::clamp(parent_op * n.opacity, 0.0f, 1.0f);
        if (op <= 0.0f) return;

        if (n.width > 0.0f && n.height > 0.0f) {
            const RectF rect{ax, ay, n.width, n.height};
            if ((n.background_color & 0xFFu) > 0u) {
                const uint32_t col = premulWithOpacity(n.background_color, op);
                if (n.border_radius > 0.0f) {
                    emitter.emitRoundedRect(rect, col,
                                            {n.border_radius, n.border_radius, n.border_radius, n.border_radius},
                                            0.0f);
                } else {
                    emitter.emitRect(rect, col);
                }
            }
            if (n.border_width > 0.0f && (n.border_color & 0xFFu) > 0u) {
                emitter.emitRoundedRect(rect, premulWithOpacity(n.border_color, op),
                                        {n.border_radius, n.border_radius, n.border_radius, n.border_radius},
                                        n.border_width);
            }
        }
        if (!n.text.empty() && def_fid != 0u) {
            const float fsz = n.font_size > 0.0f ? n.font_size : 16.0f;
            InlineSpanInput span{};
            span.utf8_text = n.text;
            span.font_handle = def_fid;
            span.color_rgba8 = n.text_color;
            span.font_size = fsz;
            ParagraphStyle ps{};
            ps.base_font_size_px = fsz;
            ps.fallback_font_handle = def_fid;
            const InlineSpanInput spans[1] = {span};
            PreparedParagraph prep{};
            if (prepareParagraph(ps, spans, 1u, &HostDrawListContextV2::textShaperCallback, this, prep)) {
                ParagraphLayout layout{};
                layoutParagraph(prep, n.width > 0.0f ? n.width : 10000.0f, layout);
                for (const auto& run : layout.positioned_runs) {
                    if (run.glyph_count == 0u) continue;
                    uint32_t run_id = 0u;
                    RectF bounds{};
                    stageParagraphTextRun(vstate, layout, run, ax, ay, run_id, bounds);
                    DongSlugGlyphInstanceV2 sentinel{};
                    sentinel.rect[0] = bounds.x;
                    sentinel.rect[1] = bounds.y;
                    sentinel.rect[2] = bounds.w;
                    sentinel.rect[3] = bounds.h;
                    emitter.emitGlyphRun(bounds, run_id, &sentinel, 1u);
                }
            }
        }
        for (uint32_t ch : n.children) {
            self_fn(self_fn, ch, ax, ay, op);
        }
    };

    for (uint32_t i = 1u; i < nodes.size(); ++i) {
        if (nodes[i].alive && nodes[i].parent_slot == 0u) {
            walk(walk, i, 0.0f, 0.0f, 1.0f);
        }
    }
}

void HostDrawListContextV2::emitDirectDrawQuads(const dong::core::DongViewV2& view_impl,
                                                DrawListEmitterV2& emitter) const {
    const auto& quads = view_impl.directDrawQuadBuffer();
    if (quads.empty()) return;
    for (const DongQuadInstance& q : quads) {
        const RectF rect{q.rect[0], q.rect[1], q.rect[2], q.rect[3]};
        if (rect.w <= 0.0f || rect.h <= 0.0f) continue;
        switch (q.material) {
            case DONG_QUAD_MAT_SOLID:
                emitter.emitRect(rect, q.color);
                break;
            case DONG_QUAD_MAT_ROUNDED:
                emitter.emitRoundedRect(rect, q.color,
                                        {q.params[0], q.params[0], q.params[0], q.params[0]},
                                        q.params[1]);
                break;
            case DONG_QUAD_MAT_SHADOW:
                emitter.emitShadow(rect, q.color,
                                   {q.params[0], q.params[0], q.params[0], q.params[0]},
                                   q.params[1], q.params[2], 0.0f, 0.0f, false);
                break;
            default:
                emitter.emitRect(rect, q.color);
                break;
        }
    }
}

void HostDrawListContextV2::emitDirectDrawTexts(const dong::core::DongViewV2& view_impl,
                                                ViewDrawState& vstate,
                                                DrawListEmitterV2& emitter) {
    const auto& texts = view_impl.directDrawTexts();
    if (texts.empty()) return;
    const uint32_t def_fid = ensureDefaultFontId();
    if (def_fid == 0u) return;

    for (const auto& item : texts) {
        if (item.text.empty()) continue;
        InlineSpanInput span{};
        span.utf8_text = item.text;
        span.font_handle = def_fid;
        span.color_rgba8 = item.color_rgba8;
        span.font_size = item.font_size;
        ParagraphStyle ps{};
        ps.base_font_size_px = item.font_size;
        ps.fallback_font_handle = def_fid;
        const InlineSpanInput spans[1] = {span};
        PreparedParagraph prep{};
        if (!prepareParagraph(ps, spans, 1u, &HostDrawListContextV2::textShaperCallback, this, prep)) {
            continue;
        }
        ParagraphLayout layout{};
        layoutParagraph(prep, 10000.0f, layout);
        for (const auto& run : layout.positioned_runs) {
            if (run.glyph_count == 0u) continue;
            uint32_t run_id = 0u;
            RectF bounds{};
            stageParagraphTextRun(vstate, layout, run, item.x, item.y, run_id, bounds);
            DongSlugGlyphInstanceV2 sentinel{};
            sentinel.rect[0] = bounds.x;
            sentinel.rect[1] = bounds.y;
            sentinel.rect[2] = bounds.w;
            sentinel.rect[3] = bounds.h;
            emitter.emitGlyphRun(bounds, run_id, &sentinel, 1u);
        }
    }
}

void HostDrawListContextV2::lowerDisplayList(const DisplayListV2& dl,
                                             const ViewDrawState& vstate,
                                             std::vector<DongDrawCmdV2>& out_cmds,
                                             std::vector<DongDrawGlyphV2>& out_glyphs,
                                             std::vector<DongDrawGradientStopV2>& out_stops) const {
    out_cmds.clear();
    out_glyphs.clear();
    out_stops.clear();
    out_cmds.reserve(dl.items.size());

    // Precompute accumulated scroll offsets for every scroll slot.
    std::vector<float> scroll_dx(dl.scroll_slots.size(), 0.0f);
    std::vector<float> scroll_dy(dl.scroll_slots.size(), 0.0f);
    for (size_t i = 1u; i < dl.scroll_slots.size(); ++i) {
        const auto& ss = dl.scroll_slots[i];
        float px = 0.0f, py = 0.0f;
        if (ss.parent_slot < i) {
            px = scroll_dx[ss.parent_slot];
            py = scroll_dy[ss.parent_slot];
        }
        scroll_dx[i] = px + ss.offset_x;
        scroll_dy[i] = py + ss.offset_y;
    }

    auto resolveRadii = [&](uint32_t idx, float out_r[4]) {
        if (idx < dl.radii.size()) {
            const auto& r = dl.radii[idx];
            out_r[0] = r.tl;
            out_r[1] = r.tr;
            out_r[2] = r.br;
            out_r[3] = r.bl;
        }
    };

    auto pushStops = [&](uint32_t src_off, uint32_t src_cnt, bool straight_flag,
                         uint32_t& dst_off, uint32_t& dst_cnt) {
        dst_off = static_cast<uint32_t>(out_stops.size());
        const size_t end = std::min<size_t>(dl.gradient_stops.size(),
                                            static_cast<size_t>(src_off) + src_cnt);
        for (size_t i = src_off; i < end; ++i) {
            const auto& s = dl.gradient_stops[i];
            DongDrawGradientStopV2 gs{};
            gs.position = s.pos;
            if (straight_flag || s.color[3] <= 0.0f || s.color[3] >= 1.0f) {
                gs.color = DongDrawColorV2{s.color[0], s.color[1], s.color[2], s.color[3]};
            } else {
                const float inv_a = 1.0f / s.color[3];
                gs.color = DongDrawColorV2{
                    std::min(1.0f, s.color[0] * inv_a),
                    std::min(1.0f, s.color[1] * inv_a),
                    std::min(1.0f, s.color[2] * inv_a),
                    s.color[3],
                };
            }
            out_stops.push_back(gs);
        }
        dst_cnt = static_cast<uint32_t>(out_stops.size()) - dst_off;
    };

    for (const DisplayItemV2& item : dl.items) {
        const float dx = (item.scroll_slot < scroll_dx.size()) ? scroll_dx[item.scroll_slot] : 0.0f;
        const float dy = (item.scroll_slot < scroll_dy.size()) ? scroll_dy[item.scroll_slot] : 0.0f;

        DongDrawCmdV2 cmd{};
        cmd.rect = DongDrawRectV2{item.bounds.x + dx, item.bounds.y + dy,
                                  item.bounds.w, item.bounds.h};
        cmd.color = unpremulRgba8ToColor(item.color_rgba8);
        cmd.opacity = 1.0f;
        cmd.uv[0] = 0.0f; cmd.uv[1] = 0.0f; cmd.uv[2] = 1.0f; cmd.uv[3] = 1.0f;
        cmd.transform[0] = 1.0f; cmd.transform[3] = 1.0f;

        switch (item.kind) {
            case DisplayItemKindV2::Rect:
                cmd.type = DONG_DRAW_V2_RECT;
                out_cmds.push_back(cmd);
                break;

            case DisplayItemKindV2::RoundedRect:
                cmd.type = DONG_DRAW_V2_ROUNDED_RECT;
                resolveRadii(item.data.rounded.radii_index, cmd.radii);
                cmd.stroke_width = item.data.rounded.stroke_width;
                out_cmds.push_back(cmd);
                break;

            case DisplayItemKindV2::Shadow:
                cmd.type = DONG_DRAW_V2_SHADOW;
                if (item.flags & kItemFlagShadowInset) {
                    cmd.flags |= DONG_DRAW_V2_FLAG_INSET_SHADOW;
                }
                cmd.rect.x += item.data.shadow.offset_x;
                cmd.rect.y += item.data.shadow.offset_y;
                resolveRadii(item.data.shadow.radii_index, cmd.radii);
                cmd.blur = item.data.shadow.blur;
                cmd.spread = item.data.shadow.spread;
                out_cmds.push_back(cmd);
                break;

            case DisplayItemKindV2::LinearGradient: {
                cmd.type = DONG_DRAW_V2_LINEAR_GRADIENT;
                if (item.flags & kItemFlagRepeating) cmd.flags |= DONG_DRAW_V2_FLAG_REPEATING;
                resolveRadii(item.data.linear_gradient.radii_index, cmd.radii);
                cmd.gradient_angle = item.data.linear_gradient.angle_rad * kRadToDeg;
                pushStops(item.data.linear_gradient.stop_offset,
                          item.data.linear_gradient.stop_count,
                          (item.flags & kItemFlagGradStopStraight) != 0u,
                          cmd.stop_offset, cmd.stop_count);
                out_cmds.push_back(cmd);
                break;
            }

            case DisplayItemKindV2::RadialGradient: {
                cmd.type = DONG_DRAW_V2_RADIAL_GRADIENT;
                if (item.flags & kItemFlagRepeating) cmd.flags |= DONG_DRAW_V2_FLAG_REPEATING;
                resolveRadii(item.data.gradient.radii_index, cmd.radii);
                if (item.data.gradient.params_index < dl.grad_params.size()) {
                    const auto& p = dl.grad_params[item.data.gradient.params_index];
                    cmd.grad_cx = p.x;
                    cmd.grad_cy = p.y;
                    cmd.grad_rx = p.z;
                    cmd.grad_ry = p.w;
                } else {
                    cmd.grad_cx = 0.5f; cmd.grad_cy = 0.5f;
                    cmd.grad_rx = 0.5f; cmd.grad_ry = 0.5f;
                }
                pushStops(item.data.gradient.stop_offset,
                          item.data.gradient.stop_count,
                          (item.flags & kItemFlagGradStopStraight) != 0u,
                          cmd.stop_offset, cmd.stop_count);
                out_cmds.push_back(cmd);
                break;
            }

            case DisplayItemKindV2::ConicGradient: {
                cmd.type = DONG_DRAW_V2_CONIC_GRADIENT;
                if (item.flags & kItemFlagRepeating) cmd.flags |= DONG_DRAW_V2_FLAG_REPEATING;
                resolveRadii(item.data.gradient.radii_index, cmd.radii);
                if (item.data.gradient.params_index < dl.grad_params.size()) {
                    const auto& p = dl.grad_params[item.data.gradient.params_index];
                    cmd.gradient_angle = p.x * kRadToDeg;
                    cmd.grad_cx = p.y;
                    cmd.grad_cy = p.z;
                } else {
                    cmd.grad_cx = 0.5f; cmd.grad_cy = 0.5f;
                }
                pushStops(item.data.gradient.stop_offset,
                          item.data.gradient.stop_count,
                          (item.flags & kItemFlagGradStopStraight) != 0u,
                          cmd.stop_offset, cmd.stop_count);
                out_cmds.push_back(cmd);
                break;
            }

            case DisplayItemKindV2::Image:
            case DisplayItemKindV2::NineSlice: {
                cmd.type = DONG_DRAW_V2_IMAGE;
                cmd.image_id = (item.kind == DisplayItemKindV2::Image)
                                   ? item.data.image.image_id
                                   : item.data.nine_slice.image_id;
                const uint32_t uv_idx = (item.kind == DisplayItemKindV2::Image)
                                            ? item.data.image.uv_index
                                            : item.data.nine_slice.uv_index;
                const uint32_t rad_idx = (item.kind == DisplayItemKindV2::Image)
                                             ? item.data.image.radii_index
                                             : item.data.nine_slice.radii_index;
                if (uv_idx < dl.uvs.size()) {
                    const auto& uv = dl.uvs[uv_idx];
                    cmd.uv[0] = uv.u0; cmd.uv[1] = uv.v0;
                    cmd.uv[2] = uv.u1; cmd.uv[3] = uv.v1;
                }
                resolveRadii(rad_idx, cmd.radii);
                cmd.opacity = cmd.color.a;
                out_cmds.push_back(cmd);
                break;
            }

            case DisplayItemKindV2::GlyphRun: {
                const uint32_t run_id = item.data.glyph_run.font_atlas_id;
                if (run_id == 0u || run_id > vstate.pending_text_runs.size()) break;
                const PendingTextRun& pr = vstate.pending_text_runs[run_id - 1u];
                if (pr.glyph_count == 0u) break;
                cmd.type = DONG_DRAW_V2_TEXT;
                cmd.color = straightRgba8ToColor(pr.color_rgba8);
                cmd.text_font_size = pr.font_size;
                cmd.text_baseline_x = pr.baseline_x + dx;
                cmd.text_baseline_y = pr.baseline_y + dy;
                cmd.glyph_offset = static_cast<uint32_t>(out_glyphs.size());
                const size_t end = std::min<size_t>(vstate.staged_glyphs.size(),
                                                    static_cast<size_t>(pr.glyph_offset) + pr.glyph_count);
                for (size_t gi = pr.glyph_offset; gi < end; ++gi) {
                    out_glyphs.push_back(vstate.staged_glyphs[gi]);
                }
                cmd.glyph_count = static_cast<uint32_t>(out_glyphs.size()) - cmd.glyph_offset;
                if (cmd.glyph_count > 0u) out_cmds.push_back(cmd);
                break;
            }

            case DisplayItemKindV2::PushClipRect:
                cmd.type = DONG_DRAW_V2_CLIP_PUSH;
                out_cmds.push_back(cmd);
                break;

            case DisplayItemKindV2::PushClipRoundedRect:
                cmd.type = DONG_DRAW_V2_CLIP_PUSH;
                resolveRadii(item.data.clip.radii_index, cmd.radii);
                out_cmds.push_back(cmd);
                break;

            case DisplayItemKindV2::PopClip:
                cmd.type = DONG_DRAW_V2_CLIP_POP;
                out_cmds.push_back(cmd);
                break;

            case DisplayItemKindV2::PushLayer:
                cmd.type = DONG_DRAW_V2_LAYER_PUSH;
                cmd.opacity = item.data.layer.opacity;
                if (item.data.layer.transform_index != kIdentityTransformIndex &&
                    item.data.layer.transform_index < dl.transforms.size()) {
                    const Mat4V2& m = dl.transforms[item.data.layer.transform_index];
                    cmd.flags |= DONG_DRAW_V2_FLAG_HAS_TRANSFORM;
                    cmd.transform[0] = m.m[0];
                    cmd.transform[1] = m.m[1];
                    cmd.transform[2] = m.m[4];
                    cmd.transform[3] = m.m[5];
                    cmd.transform[4] = m.m[12];
                    cmd.transform[5] = m.m[13];
                }
                out_cmds.push_back(cmd);
                break;

            case DisplayItemKindV2::PopLayer:
                cmd.type = DONG_DRAW_V2_LAYER_POP;
                out_cmds.push_back(cmd);
                break;

            case DisplayItemKindV2::HostView:
                cmd.type = DONG_DRAW_V2_HOST_VIEW;
                cmd.host_view_id = item.data.host_view.host_view_id;
                out_cmds.push_back(cmd);
                break;

            case DisplayItemKindV2::VideoFrame:
            case DisplayItemKindV2::BackdropFilter:
                // Native GPU YUV video planes and backdrop blur passes are handled by GpuDriverV2;
                // host DrawList renderers fall back to poster/background surface cleanly.
                break;
        }
    }
}

void HostDrawListContextV2::syncViewFontFaces(DongView* view, ViewDrawState& vstate) {
    if (!view) return;
    const uint64_t epoch = view->impl.fontFacesEpoch();
    if (vstate.synced_font_faces_epoch == epoch) return;
    vstate.synced_font_faces_epoch = epoch;

    const auto& faces = view->impl.fontFaces();
    if (faces.empty()) return;

    const std::string_view res_root = view->impl.resourceRoot();
    bool added_any = false;
    for (const dom::FontFaceRuleV2& ff : faces) {
        if (ff.family.empty() || ff.src_url.empty()) continue;
        std::string full_path = ff.src_url;
        const bool is_abs = (!full_path.empty() && full_path.front() == '/') ||
                            (full_path.size() >= 2 && full_path[1] == ':');
        if (!is_abs && !res_root.empty()) {
            std::string joined(res_root);
            if (joined.back() != '/' && joined.back() != '\\') joined.push_back('/');
            joined.append(full_path);
            full_path = std::move(joined);
        }
        const std::string cache_key =
            ff.family + "|" + std::to_string(ff.weight) + "|" + (ff.italic ? "1|" : "0|") + full_path;
        if (loaded_font_faces_.count(cache_key)) continue;
        loaded_font_faces_.insert(cache_key);

        std::vector<uint8_t> bytes;
        if (readFileViaPlatformOrDisk(full_path, bytes) && !bytes.empty()) {
            if (registerMemoryFont(ff.family.c_str(), static_cast<int32_t>(ff.weight),
                                   ff.italic ? 1 : 0, bytes.data(), bytes.size()) == DONG_RESULT_OK) {
                added_any = true;
            }
        }
    }
    if (added_any) {
        vstate.text_cache.clear();
        view->impl.markLayoutDirty();
    }
}

DongResult HostDrawListContextV2::buildDrawList(DongView* view, DongDrawListV2* out_list) {
    if (!view || !out_list) return DONG_RESULT_ERR_INVALID_ARG;
    auto it = view_states_.find(view);
    if (it == view_states_.end()) {
        const DongResult rc = attachView(view);
        if (rc != DONG_RESULT_OK) return rc;
        it = view_states_.find(view);
    }
    ViewDrawState& vstate = *it->second;

    syncViewFontFaces(view, vstate);

    if (view->impl.isStylesDirty() || view->impl.isLayoutDirty()) {
        const DongResult rc = view->impl.computeLayout();
        if (rc != DONG_RESULT_OK) return rc;
    }

    const uint32_t vp_w = view->impl.viewportWidth();
    const uint32_t vp_h = view->impl.viewportHeight();
    vstate.viewport_w = vp_w;
    vstate.viewport_h = vp_h;

    vstate.display_list.reset();
    vstate.pending_text_runs.clear();
    vstate.staged_glyphs.clear();

    DrawListEmitterV2 emitter(vstate.display_list);
    emitCanvasBackground(view->impl, vp_w, vp_h, emitter);

    struct PaintCtx {
        HostDrawListContextV2* self = nullptr;
        DongView* view = nullptr;
        ViewDrawState* vstate = nullptr;
    };
    PaintCtx pctx{this, view, &vstate};

    PainterV2Input pi{};
    pi.arena = &view->impl.arena();
    pi.styles = view->impl.stylesData();
    pi.style_count = view->impl.stylesCount();
    pi.root = view->impl.rootHandle();
    pi.text_cache = &vstate.text_cache;
    pi.viewport = RectF{0.0f, 0.0f, static_cast<float>(vp_w), static_cast<float>(vp_h)};
    pi.draw_overlay_scrollbars = true;
    pi.use_stacking_order = true;
    pi.top_layer_dialog = view->impl.modalDialog();
    pi.top_layer_backdrop_rgba8 = view->impl.modalBackdropRgba8();
    if (const auto* rb = view->impl.absBoxFor(pi.root)) {
        const dom::ComputedStyleCore* rst = view->impl.styleFor(pi.root);
        const bool root_explicit_scroll =
            rst && (rst->overflow_x == DONG_OVERFLOW_SCROLL || rst->overflow_x == DONG_OVERFLOW_AUTO ||
                    rst->overflow_y == DONG_OVERFLOW_SCROLL || rst->overflow_y == DONG_OVERFLOW_AUTO);
        if (!root_explicit_scroll) {
            pi.root_scroll_x = rb->scroll_x;
            pi.root_scroll_y = rb->scroll_y;
        }
    }

    pi.layout_ctx = view;
    pi.layout_lookup = [](void* ctx, DongNodeHandle node, LayoutBoxV2& out_box) -> bool {
        auto* v = static_cast<DongView*>(ctx);
        const auto* ab = v->impl.absBoxFor(node);
        if (!ab) return false;
        out_box.border_box = RectF{ab->x, ab->y, ab->w, ab->h};
        for (int i = 0; i < 4; ++i) {
            out_box.padding[i] = ab->padding[i];
            out_box.border[i] = ab->border[i];
        }
        out_box.scroll_x = ab->scroll_x;
        out_box.scroll_y = ab->scroll_y;
        out_box.content_w = ab->content_w;
        out_box.content_h = ab->content_h;
        return true;
    };

    pi.gradient_ctx = nullptr;
    pi.resolve_gradient = [](void*, DongNodeHandle, const dom::ComputedStyleCore& st,
                             GradientMetaV2& out_grad) -> bool {
        if (st.hasDefaultRare()) return false;
        const auto& rare = st.rare();
        if (rare.gradient_kind == dom::GradientKind::None || rare.gradient_stops.empty()) return false;
        out_grad = {};
        out_grad.repeating = rare.gradient_repeating;
        out_grad.stops_straight_alpha = true;
        if (rare.gradient_kind == dom::GradientKind::Linear) {
            out_grad.kind = GradientMetaV2::Kind::Linear;
            out_grad.angle_rad = rare.gradient_angle_deg * (kPi / 180.0f);
        } else if (rare.gradient_kind == dom::GradientKind::Radial) {
            out_grad.kind = GradientMetaV2::Kind::Radial;
            out_grad.cx_norm = rare.gradient_cx;
            out_grad.cy_norm = rare.gradient_cy;
            out_grad.rx_norm = rare.gradient_rx;
            out_grad.ry_norm = rare.gradient_ry;
        } else if (rare.gradient_kind == dom::GradientKind::Conic) {
            out_grad.kind = GradientMetaV2::Kind::Conic;
            out_grad.from_rad = rare.gradient_angle_deg * (kPi / 180.0f);
            out_grad.cx_norm = rare.gradient_cx;
            out_grad.cy_norm = rare.gradient_cy;
        } else {
            return false;
        }
#if defined(__wasm__)
        static std::vector<DongGradientStopV2> s_stops;
#else
        static thread_local std::vector<DongGradientStopV2> s_stops;
#endif
        s_stops.clear();
        s_stops.reserve(rare.gradient_stops.size());
        for (const auto& s : rare.gradient_stops) {
            DongGradientStopV2 gs{};
            gs.pos = s.position;
            const DongDrawColorV2 c = straightRgba8ToColor(s.color.rgba8);
            gs.color[0] = c.r; gs.color[1] = c.g; gs.color[2] = c.b; gs.color[3] = c.a;
            s_stops.push_back(gs);
        }
        out_grad.stops = s_stops.data();
        out_grad.stop_count = static_cast<uint32_t>(s_stops.size());
        return true;
    };

    pi.image_ctx = &pctx;
    pi.resolve_image = [](void* ctx, DongNodeHandle node, const dom::ComputedStyleCore& st,
                          ImageMetaV2& out_img) -> bool {
        auto* pc = static_cast<PaintCtx*>(ctx);
        std::string_view url;
        bool is_img_elem = false;
        const auto& arena = pc->view->impl.arena();
        if (const dom::ElementData* e = arena.getElement(node)) {
            if (e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Img)) {
                if (arena.getAttr(node, static_cast<DongAtomId>(dom::BuiltinAtom::Src), &url) == DONG_RESULT_OK &&
                    !url.empty()) {
                    is_img_elem = true;
                }
            } else if (e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Video)) {
                if (const DongAtomId pa = arena.atoms().find("poster");
                    pa != DONG_ATOM_INVALID && arena.getAttr(node, pa, &url) == DONG_RESULT_OK && !url.empty()) {
                    is_img_elem = true;
                }
            }
        }
        if (url.empty() && !st.hasDefaultRare() && st.rare().background_image != DONG_ATOM_INVALID) {
            url = arena.atoms().resolve(st.rare().background_image);
        }
        if (url.empty()) return false;
        uint32_t iw = 0u, ih = 0u;
        const uint32_t img_id = pc->self->loadOrInternImage(pc->view, url, iw, ih);
        if (img_id == 0u) return false;
        out_img = {};
        out_img.image_id = img_id;
        out_img.uv = UvRectV2{0.0f, 0.0f, 1.0f, 1.0f};
        out_img.texture_premul = false;
        out_img.tint_premul_rgba8 = 0xFFFFFFFFu;

        const auto* ab = pc->view->impl.absBoxFor(node);
        if (ab && ab->w > 0.0f && ab->h > 0.0f && iw > 0u && ih > 0u) {
            const float nat_w = static_cast<float>(iw);
            const float nat_h = static_cast<float>(ih);
            const float box_aspect = ab->w / ab->h;
            const float img_aspect = nat_w / nat_h;
            if (is_img_elem && !st.hasDefaultRare()) {
                const uint8_t fit = st.rare().object_fit;
                if (fit == DONG_OBJECT_FIT_COVER && std::fabs(box_aspect - img_aspect) > 1e-3f) {
                    if (img_aspect > box_aspect) {
                        const float trim = (1.0f - box_aspect / img_aspect) * 0.5f;
                        out_img.uv.u0 = trim;
                        out_img.uv.u1 = 1.0f - trim;
                    } else {
                        const float trim = (1.0f - img_aspect / box_aspect) * 0.5f;
                        out_img.uv.v0 = trim;
                        out_img.uv.v1 = 1.0f - trim;
                    }
                } else if ((fit == DONG_OBJECT_FIT_CONTAIN || fit == DONG_OBJECT_FIT_SCALE_DOWN) &&
                           std::fabs(box_aspect - img_aspect) > 1e-3f) {
                    const float dw = (img_aspect > box_aspect) ? ab->w : (ab->h * img_aspect);
                    const float dh = (img_aspect > box_aspect) ? (ab->w / img_aspect) : ab->h;
                    out_img.has_custom_rect = true;
                    out_img.custom_rect = {ab->x + (ab->w - dw) * 0.5f, ab->y + (ab->h - dh) * 0.5f, dw, dh};
                }
            } else if (!is_img_elem) {
                const auto& rare = st.rare();
                const std::string_view sz = (!st.hasDefaultRare() && rare.background_size != DONG_ATOM_INVALID)
                                                ? arena.atoms().resolve(rare.background_size)
                                                : std::string_view{};
                if (eqCI(sz, "cover") && std::fabs(box_aspect - img_aspect) > 1e-3f) {
                    if (img_aspect > box_aspect) {
                        const float trim = (1.0f - box_aspect / img_aspect) * 0.5f;
                        out_img.uv.u0 = trim; out_img.uv.u1 = 1.0f - trim;
                    } else {
                        const float trim = (1.0f - img_aspect / box_aspect) * 0.5f;
                        out_img.uv.v0 = trim; out_img.uv.v1 = 1.0f - trim;
                    }
                } else if (eqCI(sz, "contain") && std::fabs(box_aspect - img_aspect) > 1e-3f) {
                    const float dw = (img_aspect > box_aspect) ? ab->w : (ab->h * img_aspect);
                    const float dh = (img_aspect > box_aspect) ? (ab->w / img_aspect) : ab->h;
                    out_img.has_custom_rect = true;
                    out_img.custom_rect = {ab->x + (ab->w - dw) * 0.5f, ab->y + (ab->h - dh) * 0.5f, dw, dh};
                } else {
                    float tw = nat_w, th = nat_h;
                    if (!sz.empty() && !eqCI(sz, "auto")) {
                        size_t sp = 0;
                        while (sp < sz.size() && sz[sp] != ' ' && sz[sp] != '\t') ++sp;
                        dom::CompactLength c0{}, c1{};
                        if (dom::parseCompactLength(sz.substr(0, sp), &c0)) {
                            tw = c0.isPercent() ? (c0.value() * 0.01f * ab->w) : c0.value();
                            if (sp < sz.size() && dom::parseCompactLength(sz.substr(sp), &c1) && !c1.isAuto()) {
                                th = c1.isPercent() ? (c1.value() * 0.01f * ab->h) : c1.value();
                            } else {
                                th = tw / img_aspect;
                            }
                        }
                    }
                    const uint8_t rep = st.hasDefaultRare() ? DONG_BG_REPEAT_REPEAT : rare.background_repeat;
                    const bool rx = (rep == DONG_BG_REPEAT_REPEAT || rep == DONG_BG_REPEAT_REPEAT_X);
                    const bool ry = (rep == DONG_BG_REPEAT_REPEAT || rep == DONG_BG_REPEAT_REPEAT_Y);
                    const float ox = ab->x + (ab->w - tw) * ((st.hasDefaultRare() ? 0.0f : rare.background_pos_x) * 0.01f);
                    const float oy = ab->y + (ab->h - th) * ((st.hasDefaultRare() ? 0.0f : rare.background_pos_y) * 0.01f);
                    if (rx || ry) {
                        out_img.repeat_x = rx; out_img.repeat_y = ry;
                        out_img.tile_w = std::max(1.0f, tw); out_img.tile_h = std::max(1.0f, th);
                        out_img.tile_origin_x = ox; out_img.tile_origin_y = oy;
                    } else {
                        out_img.has_custom_rect = true;
                        out_img.custom_rect = {ox, oy, std::max(1.0f, tw), std::max(1.0f, th)};
                    }
                }
            }
        }
        return true;
    };

    pi.text_hash_ctx = &vstate;
    pi.text_hash_lookup = [](void* ctx, DongNodeHandle node,
                             uint64_t& out_hash, float& out_avail_w) -> bool {
        auto* vs = static_cast<ViewDrawState*>(ctx);
        auto it = vs->text_node_keys.find(node.index);
        if (it == vs->text_node_keys.end()) return false;
        out_hash = it->second.first;
        out_avail_w = it->second.second;
        return true;
    };

    pi.glyph_ctx = &pctx;
    pi.resolve_glyphs = [](void* ctx,
                           const ParagraphLayout& layout,
                           const PositionedGlyphRun& run,
                           float origin_x,
                           float origin_y,
                           uint32_t& out_font_atlas_id,
                           std::vector<DongSlugGlyphInstanceV2>& out_instances) -> bool {
        auto* pc = static_cast<PaintCtx*>(ctx);
        uint32_t run_id = 0u;
        RectF bounds{};
        pc->self->stageParagraphTextRun(*pc->vstate, layout, run, origin_x, origin_y, run_id, bounds);
        if (run_id == 0u) return false;
        out_font_atlas_id = run_id;
        DongSlugGlyphInstanceV2 sentinel{};
        sentinel.rect[0] = bounds.x;
        sentinel.rect[1] = bounds.y;
        sentinel.rect[2] = bounds.w;
        sentinel.rect[3] = bounds.h;
        out_instances.push_back(sentinel);
        return true;
    };

    pi.text_extras_ctx = &pctx;
    pi.emit_text_extras = [](void* ctx, DongNodeHandle text_node, const ParagraphLayout& layout,
                             float origin_x, float origin_y, DrawListEmitterV2& em) {
        auto* pc = static_cast<PaintCtx*>(ctx);
        const auto& arena = pc->view->impl.arena();
        if (!arena.isAlive(text_node)) return;
        const DongNodeHandle parent_h = arena.parent(text_node);
        const dom::ComputedStyleCore* pst = arena.isAlive(parent_h) ? pc->view->impl.styleFor(parent_h) : nullptr;
        if (!pst || pst->text_decoration == DONG_TEXT_DECO_NONE || pst->color.isTransparent()) return;
        const float fsz = pst->font_size > 0.0f ? pst->font_size : 16.0f;
        const float thick = std::max(1.0f, std::round(fsz * 0.075f));
        const uint32_t col = premulColor(pst->color.rgba8);
        for (const auto& ln : layout.lines) {
            if (ln.width <= 0.5f) continue;
            const float lx = origin_x + ln.x;
            const float base_y = origin_y + ln.baseline_y;
            if (pst->text_decoration & DONG_TEXT_DECO_UNDERLINE) {
                em.emitRect({lx, base_y + std::max(1.5f, fsz * 0.12f), ln.width, thick}, col);
            }
            if (pst->text_decoration & DONG_TEXT_DECO_LINE_THROUGH) {
                em.emitRect({lx, base_y - fsz * 0.30f, ln.width, thick}, col);
            }
            if (pst->text_decoration & DONG_TEXT_DECO_OVERLINE) {
                em.emitRect({lx, origin_y + ln.y + 1.0f, ln.width, thick}, col);
            }
        }
    };

    pi.element_extras_ctx = &pctx;
    pi.emit_element_extras = [](void* ctx, DongNodeHandle elem_node, const dom::ElementData& elem,
                                const dom::ComputedStyleCore& st, const LayoutBoxV2& box,
                                RectF shifted_bounds, DrawListEmitterV2& em) {
        auto* pc = static_cast<PaintCtx*>(ctx);
        using B = dom::BuiltinAtom;
        const auto& arena = pc->view->impl.arena();

        if (st.display == DONG_DISPLAY_LIST_ITEM && !st.hasDefaultRare() &&
            st.rare().list_style_type != DONG_LIST_STYLE_NONE && !st.color.isTransparent()) {
            const uint8_t lst = st.rare().list_style_type;
            const bool inside = (st.rare().list_style_position == DONG_LIST_STYLE_INSIDE);
            const float fsz = st.font_size > 0.0f ? st.font_size : 16.0f;
            const uint32_t mcol = premulColor(st.color.rgba8);
            const float cy = shifted_bounds.y + box.border[0] + box.padding[0] + fsz * 0.58f;
            const float ax = inside ? (shifted_bounds.x + box.border[3] + box.padding[3] + 6.0f)
                                    : (shifted_bounds.x - std::max(12.0f, fsz * 0.75f));
            if (lst == DONG_LIST_STYLE_DISC || lst == DONG_LIST_STYLE_CIRCLE) {
                const float r = std::max(2.2f, fsz * 0.16f);
                em.emitRoundedRect({ax - r, cy - r, r * 2.0f, r * 2.0f}, mcol, {r, r, r, r},
                                   lst == DONG_LIST_STYLE_CIRCLE ? 1.2f : 0.0f);
            } else if (lst == DONG_LIST_STYLE_SQUARE) {
                const float sz = std::max(4.4f, fsz * 0.30f);
                em.emitRect({ax - sz * 0.5f, cy - sz * 0.5f, sz, sz}, mcol);
            }
        }

        const bool is_input = (elem.tag == static_cast<DongAtomId>(B::Input));
        const bool is_ta = (elem.tag == static_cast<DongAtomId>(B::Textarea));
        const bool is_select = (elem.tag == static_cast<DongAtomId>(B::Select));
        if (!is_input && !is_ta && !is_select) return;

        if (is_input) {
            std::string_view itype;
            (void)arena.getAttr(elem_node, static_cast<DongAtomId>(B::Type), &itype);
            if (itype == "checkbox" || itype == "radio") {
                if ((elem.state_flags & dom::kElemStateChecked) != 0u) {
                    const float inset = std::max(3.0f, std::min(shifted_bounds.w, shifted_bounds.h) * 0.22f);
                    const RectF inner{shifted_bounds.x + inset, shifted_bounds.y + inset,
                                      std::max(1.0f, shifted_bounds.w - inset * 2.0f),
                                      std::max(1.0f, shifted_bounds.h - inset * 2.0f)};
                    const float r = (itype == "radio") ? (inner.w * 0.5f) : 2.0f;
                    em.emitRoundedRect(inner, packRgba8Premul(st.color.r(), st.color.g(), st.color.b(), st.color.a()),
                                       {r, r, r, r});
                }
                return;
            }
            if (itype == "hidden") return;
        }

        const RectF cr{
            shifted_bounds.x + box.border[3] + box.padding[3],
            shifted_bounds.y + box.border[0] + box.padding[0],
            std::max(1.0f, shifted_bounds.w - box.border[3] - box.border[1] - box.padding[3] - box.padding[1]),
            std::max(1.0f, shifted_bounds.h - box.border[0] - box.border[2] - box.padding[0] - box.padding[2]),
        };
        std::string txt;
        bool is_ph = false;
        if (is_select) {
            const DongAtomId opt_tag = static_cast<DongAtomId>(B::Option);
            const DongAtomId sel_attr = arena.atoms().find("selected");
            DongNodeHandle chosen = DONG_NODE_HANDLE_INVALID;
            for (DongNodeHandle c = arena.firstChild(elem_node); arena.isAlive(c); c = arena.nextSibling(c)) {
                const dom::ElementData* ce = arena.getElement(c);
                if (!ce || ce->tag != opt_tag) continue;
                if (!arena.isAlive(chosen)) chosen = c;
                std::string_view sv;
                if (sel_attr != DONG_ATOM_INVALID && arena.getAttr(c, sel_attr, &sv) == DONG_RESULT_OK) {
                    chosen = c;
                    break;
                }
            }
            if (arena.isAlive(chosen)) txt = pc->view->impl.collectTextContent(chosen);
        } else {
            std::string_view v;
            if (arena.getAttr(elem_node, static_cast<DongAtomId>(B::Value), &v) == DONG_RESULT_OK && !v.empty()) {
                txt.assign(v);
            } else if (is_ta) {
                txt = pc->view->impl.collectTextContent(elem_node);
            }
            if (txt.empty()) {
                std::string_view ph;
                if (const DongAtomId pa = arena.atoms().find("placeholder");
                    pa != DONG_ATOM_INVALID && arena.getAttr(elem_node, pa, &ph) == DONG_RESULT_OK && !ph.empty()) {
                    txt.assign(ph);
                    is_ph = true;
                }
            }
        }
        const bool show_caret =
            (is_input || is_ta) &&
            (elem.state_flags & dom::kElemStateFocus) != 0u &&
            (elem.state_flags & (dom::kElemStateDisabled | dom::kElemStateReadonly)) == 0u;
        if (txt.empty() && !show_caret && !is_select) return;

        const uint32_t fid = pc->self->resolveFontId(st, arena.atoms());
        if (fid == 0u) return;
        const float fsz = st.font_size > 0.0f ? st.font_size : 14.0f;
        uint32_t col = st.color.rgba8;
        if (is_ph) col = (col & 0xFFFFFF00u) | static_cast<uint32_t>(std::max<int>(90, static_cast<int>(st.color.a()) / 2));

        em.pushClipRect(cr);
        float cx = cr.x;
        if (!txt.empty()) {
            InlineSpanInput sp{};
            sp.utf8_text = txt;
            sp.font_handle = fid;
            sp.color_rgba8 = col;
            sp.font_size = fsz;
            ParagraphStyle ps{};
            ps.base_font_size_px = fsz;
            ps.fallback_font_handle = pc->self->ensureDefaultFontId();
            ps.white_space = is_ta ? WhiteSpaceMode::PreWrap : WhiteSpaceMode::Nowrap;
            PreparedParagraph prep{};
            if (prepareParagraph(ps, &sp, 1u, &HostDrawListContextV2::textShaperCallback, pc->self, prep)) {
                ParagraphLayout lay{};
                layoutParagraph(prep, is_ta ? cr.w : 100000.0f, lay);
                const float ty = is_ta ? cr.y : (cr.y + std::max(0.0f, (cr.h - lay.content_height) * 0.5f));
                for (const auto& run : lay.positioned_runs) {
                    if (run.glyph_count == 0u) continue;
                    uint32_t run_id = 0u;
                    RectF rb{};
                    pc->self->stageParagraphTextRun(*pc->vstate, lay, run, cr.x, ty, run_id, rb);
                    DongSlugGlyphInstanceV2 sent{};
                    sent.rect[0] = rb.x; sent.rect[1] = rb.y; sent.rect[2] = rb.w; sent.rect[3] = rb.h;
                    em.emitGlyphRun(rb, run_id, &sent, 1u);
                }
                if (!is_ph) cx = cr.x + lay.content_width + 1.0f;
            }
        }
        if (show_caret) {
            em.emitRect({std::min(cx, cr.x + std::max(0.0f, cr.w - 2.0f)), cr.y + 2.0f,
                         1.5f, std::max(8.0f, std::min(cr.h - 4.0f, fsz * 1.15f))},
                        packRgba8Premul(st.color.r(), st.color.g(), st.color.b(), st.color.a()));
        }
        em.popClip();
    };

    PainterV2Output p_out{};
    painter_.paint(pi, vstate.display_list, &p_out);

    // Emit SceneGraph & 0-GC DirectDraw overlays on top of DOM tree.
    emitSceneGraph(view->impl, vstate, emitter);
    emitDirectDrawQuads(view->impl, emitter);
    emitDirectDrawTexts(view->impl, vstate, emitter);

    lowerDisplayList(vstate.display_list, vstate, vstate.commands, vstate.glyphs, vstate.stops);
    view->impl.clearDirty();

    last_cmd_count_ = static_cast<uint32_t>(vstate.commands.size());
    last_glyph_count_ = static_cast<uint32_t>(vstate.glyphs.size());

    out_list->commands = vstate.commands.empty() ? nullptr : vstate.commands.data();
    out_list->command_count = static_cast<uint32_t>(vstate.commands.size());
    out_list->glyphs = vstate.glyphs.empty() ? nullptr : vstate.glyphs.data();
    out_list->glyph_count = static_cast<uint32_t>(vstate.glyphs.size());
    out_list->stops = vstate.stops.empty() ? nullptr : vstate.stops.data();
    out_list->stop_count = static_cast<uint32_t>(vstate.stops.size());
    out_list->viewport_width = vp_w;
    out_list->viewport_height = vp_h;
    return DONG_RESULT_OK;
}

DongResult HostDrawListContextV2::getDrawList(const DongView* view, DongDrawListV2* out_list) const {
    if (!view || !out_list) return DONG_RESULT_ERR_INVALID_ARG;
    auto it = view_states_.find(view);
    if (it == view_states_.end() || !it->second) return DONG_RESULT_ERR_NOT_FOUND;
    const ViewDrawState& vstate = *it->second;
    out_list->commands = vstate.commands.empty() ? nullptr : vstate.commands.data();
    out_list->command_count = static_cast<uint32_t>(vstate.commands.size());
    out_list->glyphs = vstate.glyphs.empty() ? nullptr : vstate.glyphs.data();
    out_list->glyph_count = static_cast<uint32_t>(vstate.glyphs.size());
    out_list->stops = vstate.stops.empty() ? nullptr : vstate.stops.data();
    out_list->stop_count = static_cast<uint32_t>(vstate.stops.size());
    out_list->viewport_width = vstate.viewport_w;
    out_list->viewport_height = vstate.viewport_h;
    return DONG_RESULT_OK;
}

bool HostDrawListContextV2::getTextureInfo(uint32_t image_id, DongDrawTextureInfoV2* out_info) const {
    if (!out_info || image_id == 0u || image_id >= texture_slots_.size()) return false;
    const TextureSlot& ts = texture_slots_[image_id];
    out_info->image_id = ts.image_id;
    out_info->width = ts.width;
    out_info->height = ts.height;
    out_info->source_path = ts.source_path.c_str();
    out_info->rgba_pixels = ts.rgba_pixels.empty() ? nullptr : ts.rgba_pixels.data();
    out_info->rgba_byte_len = static_cast<uint32_t>(ts.rgba_pixels.size());
    return true;
}

void HostDrawListContextV2::setExternalImageDimensions(uint32_t image_id, uint32_t width, uint32_t height) {
    if (image_id == 0u || image_id >= texture_slots_.size()) return;
    TextureSlot& ts = texture_slots_[image_id];
    if (ts.width == width && ts.height == height) return;
    ts.width = width;
    ts.height = height;
    for (auto& kv : view_states_) {
        const_cast<DongView*>(kv.first)->impl.markLayoutDirty();
    }
}

const char* HostDrawListContextV2::getFontPath(uint32_t font_id) const {
    if (font_id == 0u || font_id >= font_slots_.size()) return "";
    return font_slots_[font_id].key.c_str();
}

bool HostDrawListContextV2::rasterizeGlyph(uint32_t font_id,
                                           uint32_t glyph_id,
                                           float px_size,
                                           uint8_t* out_pixels,
                                           uint32_t out_capacity,
                                           DongGlyphBitmapInfoV2* out_info) {
    if (!out_info || font_id == 0u || font_id >= font_slots_.size()) return false;
    std::memset(out_info, 0, sizeof(*out_info));
    const FontSlot& slot = font_slots_[font_id];
    if (slot.is_host_provider || !slot.face) return false;

    RasterizedGlyphBitmap bmp{};
    if (!rasterizeGlyphWithHarfBuzz(slot.face->hbFont(), glyph_id, px_size, bmp)) {
        return false;
    }

    out_info->width = bmp.width;
    out_info->height = bmp.height;
    out_info->bearing_x = bmp.bearing_x;
    out_info->bearing_y = bmp.bearing_y;
    out_info->advance_x = bmp.advance_x;
    out_info->is_rgba = bmp.is_rgba ? 1u : 0u;
    out_info->required_bytes = static_cast<uint32_t>(bmp.pixels.size());
    out_info->actual_px_size = bmp.actual_px_size;

    if (bmp.pixels.empty()) return true;
    if (!out_pixels || out_capacity < bmp.pixels.size()) return false;
    std::memcpy(out_pixels, bmp.pixels.data(), bmp.pixels.size());
    return true;
}

DongResult HostDrawListContextV2::getStats(DongHostContextStatsV2* out_stats) const {
    if (!out_stats) return DONG_RESULT_ERR_INVALID_ARG;
    out_stats->attached_views = static_cast<uint32_t>(view_states_.size());
    out_stats->font_count = font_slots_.size() > 1u ? static_cast<uint32_t>(font_slots_.size() - 1u) : 0u;
    out_stats->image_count = texture_slots_.size() > 1u ? static_cast<uint32_t>(texture_slots_.size() - 1u) : 0u;
    out_stats->last_command_count = last_cmd_count_;
    out_stats->last_glyph_count = last_glyph_count_;
    return DONG_RESULT_OK;
}

} // namespace dong::render::v2

// ============================================================================
// C11 Public ABI Exports (`dong_drawlist_v2.h`)
// ============================================================================

extern "C" {

DONG_API DongHostContextV2* dong_host_ctx_v2_create(void) {
    return new (std::nothrow) DongHostContextV2();
}

DONG_API void dong_host_ctx_v2_destroy(DongHostContextV2* ctx) {
    delete ctx;
}

DONG_API DongResult dong_host_ctx_v2_set_text_provider(DongHostContextV2* ctx,
                                                       const DongHostTextProviderV2* provider) {
    return ctx ? ctx->impl.setTextProvider(provider) : DONG_RESULT_ERR_INVALID_ARG;
}

DONG_API DongResult dong_host_ctx_v2_register_memory_font(DongHostContextV2* ctx,
                                                          const char* family,
                                                          int32_t weight,
                                                          int32_t italic,
                                                          const uint8_t* data,
                                                          size_t len) {
    return ctx ? ctx->impl.registerMemoryFont(family, weight, italic, data, len) : DONG_RESULT_ERR_INVALID_ARG;
}

DONG_API DongResult dong_host_ctx_v2_attach_view(DongHostContextV2* ctx, DongView* view) {
    return ctx ? ctx->impl.attachView(view) : DONG_RESULT_ERR_INVALID_ARG;
}

DONG_API DongResult dong_host_ctx_v2_detach_view(DongHostContextV2* ctx, DongView* view) {
    return ctx ? ctx->impl.detachView(view) : DONG_RESULT_ERR_INVALID_ARG;
}

DONG_API DongResult dong_host_ctx_v2_build_drawlist(DongHostContextV2* ctx,
                                                    DongView* view,
                                                    DongDrawListV2* out_list) {
    return ctx ? ctx->impl.buildDrawList(view, out_list) : DONG_RESULT_ERR_INVALID_ARG;
}

DONG_API DongResult dong_host_ctx_v2_get_drawlist(const DongHostContextV2* ctx,
                                                  const DongView* view,
                                                  DongDrawListV2* out_list) {
    return ctx ? ctx->impl.getDrawList(view, out_list) : DONG_RESULT_ERR_INVALID_ARG;
}

DONG_API void dong_host_ctx_v2_invalidate_view(DongHostContextV2* ctx, DongView* view) {
    if (ctx) ctx->impl.invalidateView(view);
}

DONG_API DongBool dong_host_ctx_v2_get_texture_info(const DongHostContextV2* ctx,
                                                    uint32_t image_id,
                                                    DongDrawTextureInfoV2* out_info) {
    return (ctx && ctx->impl.getTextureInfo(image_id, out_info)) ? DONG_TRUE : DONG_FALSE;
}

DONG_API void dong_host_ctx_v2_set_external_image_dimensions(DongHostContextV2* ctx,
                                                             uint32_t image_id,
                                                             uint32_t width,
                                                             uint32_t height) {
    if (ctx) ctx->impl.setExternalImageDimensions(image_id, width, height);
}

DONG_API const char* dong_host_ctx_v2_get_font_path(const DongHostContextV2* ctx,
                                                    uint32_t font_id) {
    return ctx ? ctx->impl.getFontPath(font_id) : "";
}

DONG_API DongBool dong_host_ctx_v2_rasterize_glyph(DongHostContextV2* ctx,
                                                   uint32_t font_id,
                                                   uint32_t glyph_id,
                                                   float px_size,
                                                   uint8_t* out_pixels,
                                                   uint32_t out_capacity,
                                                   DongGlyphBitmapInfoV2* out_info) {
    return (ctx && ctx->impl.rasterizeGlyph(font_id, glyph_id, px_size, out_pixels, out_capacity, out_info))
               ? DONG_TRUE
               : DONG_FALSE;
}

DONG_API DongResult dong_host_ctx_v2_get_stats(const DongHostContextV2* ctx,
                                               DongHostContextStatsV2* out_stats) {
    return ctx ? ctx->impl.getStats(out_stats) : DONG_RESULT_ERR_INVALID_ARG;
}

DONG_API uint32_t dong_drawlist_v2_layout_info(uint32_t* out_u32, uint32_t max_count) {
    const uint32_t fields[] = {
        DONG_DRAWLIST_V2_ABI_VERSION,
        static_cast<uint32_t>(sizeof(DongDrawListV2)),
        static_cast<uint32_t>(sizeof(DongDrawCmdV2)),
        static_cast<uint32_t>(offsetof(DongDrawCmdV2, type)),
        static_cast<uint32_t>(offsetof(DongDrawCmdV2, flags)),
        static_cast<uint32_t>(offsetof(DongDrawCmdV2, rect)),
        static_cast<uint32_t>(offsetof(DongDrawCmdV2, color)),
        static_cast<uint32_t>(offsetof(DongDrawCmdV2, radii)),
        static_cast<uint32_t>(offsetof(DongDrawCmdV2, stroke_width)),
        static_cast<uint32_t>(offsetof(DongDrawCmdV2, blur)),
        static_cast<uint32_t>(offsetof(DongDrawCmdV2, spread)),
        static_cast<uint32_t>(offsetof(DongDrawCmdV2, opacity)),
        static_cast<uint32_t>(offsetof(DongDrawCmdV2, image_id)),
        static_cast<uint32_t>(offsetof(DongDrawCmdV2, uv)),
        static_cast<uint32_t>(offsetof(DongDrawCmdV2, glyph_offset)),
        static_cast<uint32_t>(offsetof(DongDrawCmdV2, glyph_count)),
        static_cast<uint32_t>(offsetof(DongDrawCmdV2, gradient_angle)),
        static_cast<uint32_t>(offsetof(DongDrawCmdV2, grad_cx)),
        static_cast<uint32_t>(offsetof(DongDrawCmdV2, grad_cy)),
        static_cast<uint32_t>(offsetof(DongDrawCmdV2, grad_rx)),
        static_cast<uint32_t>(offsetof(DongDrawCmdV2, grad_ry)),
        static_cast<uint32_t>(offsetof(DongDrawCmdV2, stop_offset)),
        static_cast<uint32_t>(offsetof(DongDrawCmdV2, stop_count)),
        static_cast<uint32_t>(offsetof(DongDrawCmdV2, host_view_id)),
        static_cast<uint32_t>(offsetof(DongDrawCmdV2, text_font_size)),
        static_cast<uint32_t>(offsetof(DongDrawCmdV2, text_baseline_x)),
        static_cast<uint32_t>(offsetof(DongDrawCmdV2, text_baseline_y)),
        static_cast<uint32_t>(offsetof(DongDrawCmdV2, transform)),
        static_cast<uint32_t>(sizeof(DongDrawGlyphV2)),
        static_cast<uint32_t>(sizeof(DongDrawGradientStopV2)),
        static_cast<uint32_t>(sizeof(DongDrawTextureInfoV2)),
        static_cast<uint32_t>(sizeof(DongGlyphBitmapInfoV2)),
        static_cast<uint32_t>(offsetof(DongDrawGlyphV2, glyph_id)),
        static_cast<uint32_t>(offsetof(DongDrawGlyphV2, pen_x)),
        static_cast<uint32_t>(offsetof(DongDrawGlyphV2, font_id)),
        static_cast<uint32_t>(offsetof(DongDrawGlyphV2, flags)),
    };
    const uint32_t total = static_cast<uint32_t>(sizeof(fields) / sizeof(fields[0]));
    if (out_u32 && max_count > 0u) {
        const uint32_t n = std::min(total, max_count);
        std::memcpy(out_u32, fields, n * sizeof(uint32_t));
    }
    return total;
}

} // extern "C"
