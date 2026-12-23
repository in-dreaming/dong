#include "host_drawlist_v2.hpp"

#include "../../include/dong_platform.h"
#include "../core/dong_runtime_v2.hpp"

#include "stb_image_impl.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string>

struct DongHostContextV2 {
    dong::render::v2::HostDrawListContextV2 impl;
};

namespace dong::render::v2 {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kRadToDeg = 180.0f / kPi;
constexpr float kInv255 = 1.0f / 255.0f;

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

bool isEmojiPresentationCodepoint(uint32_t cp) noexcept {
    return (cp >= 0x1F000u && cp <= 0x1F2FFu) ||
           (cp >= 0x1F300u && cp <= 0x1FAFFu) ||
           (cp >= 0x231Au && cp <= 0x23FAu) ||
           (cp >= 0x2600u && cp <= 0x27BFu) ||
           (cp >= 0x25AAu && cp <= 0x25FEu) ||
           (cp >= 0x2B05u && cp <= 0x2B55u) ||
           cp == 0x203Cu || cp == 0x2049u || cp == 0x2122u || cp == 0x2139u ||
           (cp >= 0x2194u && cp <= 0x21AAu) ||
           cp == 0x3030u || cp == 0x303Du || cp == 0x3297u || cp == 0x3299u ||
           cp == 0x200Du || cp == 0xFE0Fu;
}

bool isRegionalIndicator(uint32_t cp) noexcept {
    return cp >= 0x1F1E6u && cp <= 0x1F1FFu;
}

bool isSkinToneModifier(uint32_t cp) noexcept {
    return cp >= 0x1F3FBu && cp <= 0x1F3FFu;
}

void writeIdentityColorMatrix(float out[16]) noexcept {
    std::memset(out, 0, sizeof(float) * 16u);
    out[0] = 1.0f;
    out[5] = 1.0f;
    out[10] = 1.0f;
    out[15] = 1.0f;
}

void applyFilterEffectToCmd(const FilterEffectV2& fe, DongDrawCmdV2& cmd) noexcept {
    cmd.flags |= DONG_DRAW_V2_FLAG_HAS_FILTER;
    cmd.filter_blur = fe.blur_radius;
    cmd.filter_opacity = fe.color_offset[3];
    if (fe.has_color_matrix) {
        cmd.flags |= DONG_DRAW_V2_FLAG_COLOR_MATRIX;
        for (int i = 0; i < 4; ++i) {
            cmd.filter_color_mtx[0 + i] = fe.color_row0[i];
            cmd.filter_color_mtx[4 + i] = fe.color_row1[i];
            cmd.filter_color_mtx[8 + i] = fe.color_row2[i];
            cmd.filter_color_mtx[12 + i] = fe.color_offset[i];
        }
    }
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
            return false;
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

struct HostBackendCtx {
    HostDrawListContextV2* self = nullptr;
    DongView* view = nullptr;
    void* vstate_raw = nullptr;
};

} // namespace

// ============================================================================
// HostDrawListContextV2
// ============================================================================

HostDrawListContextV2::HostDrawListContextV2() {
    font_resolver_.emplace(font_registry_);
    font_slots_.push_back(FontSlot{});       // Reserve 0 = invalid
    texture_slots_.push_back(TextureSlot{}); // Reserve 0 = invalid
}

HostDrawListContextV2::~HostDrawListContextV2() {
    for (auto& kv : view_states_) {
        if (kv.first) {
            const_cast<DongView*>(kv.first)->impl.setMeasureCallback(nullptr, nullptr);
            const_cast<DongView*>(kv.first)->impl.setBaselineCallback(nullptr, nullptr);
        }
    }
    view_states_.clear();
}

void HostDrawListContextV2::setTextureCacheLimits(size_t max_bytes, size_t max_slots) noexcept {
    max_texture_bytes_ = max_bytes;
    max_texture_slots_ = max_slots;
    evictTexturesIfNeeded(0u);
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
        kv.second->text_state.clearAll();
        DongView* v = const_cast<DongView*>(kv.first);
        v->impl.setMeasureCallback(&HostDrawListContextV2::measureCallback, this);
        v->impl.markLayoutDirty();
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
    const size_t added = font_resolver_->addCustomFontMemory(fam, data, len, w, italic != 0);
    if (added == 0u) return DONG_RESULT_ERR_INVALID_ARG;
    default_font_id_ = 0u;
    for (auto& kv : view_states_) {
        kv.second->text_state.clearAll();
        DongView* v = const_cast<DongView*>(kv.first);
        v->impl.setMeasureCallback(&HostDrawListContextV2::measureCallback, this);
        v->impl.markLayoutDirty();
    }
    return DONG_RESULT_OK;
}

void HostDrawListContextV2::clearMemoryFonts() {
    font_slots_.resize(1u); // Preserve reserved slot 0
    font_key_to_id_.clear();
    default_font_id_ = 0u;
    loaded_font_faces_.clear();
    font_registry_.clear();
    font_resolver_.emplace(font_registry_);
    for (auto& kv : view_states_) {
        if (kv.second) {
            kv.second->text_state.clearAll();
            kv.second->synced_font_faces_epoch = UINT64_MAX;
            kv.second->commands.clear();
            kv.second->glyphs.clear();
            kv.second->stops.clear();
        }
        if (kv.first) {
            DongView* v = const_cast<DongView*>(kv.first);
            v->impl.setMeasureCallback(&HostDrawListContextV2::measureCallback, this);
            v->impl.markLayoutDirty();
        }
    }
}

void clearHostContextMemoryFonts(DongHostContextV2* ctx) {
    if (ctx) ctx->impl.clearMemoryFonts();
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
    const ResolvedFont rf = font_resolver_->resolve("sans-serif", 400u, false, true);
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

uint32_t HostDrawListContextV2::resolveFontIdByFamily(std::string_view family,
                                                      uint16_t weight,
                                                      bool italic) {
    const std::string_view fam = family.empty() ? std::string_view("sans-serif") : family;
    const ResolvedFont rf = font_resolver_->resolve(fam, weight, italic, true);
    if (rf.valid()) {
        const uint32_t fid = internFontFace(rf.path, rf.face_index);
        if (fid != 0u) return fid;
    }
    if (has_text_provider_) {
        return internHostFont(fam, static_cast<int32_t>(weight), italic ? 1 : 0);
    }
    return ensureDefaultFontId();
}

uint32_t HostDrawListContextV2::resolveFontId(const dom::ComputedStyleCore& st,
                                              const dom::AtomTable& atoms) {
    const uint16_t weight = shared_paint::mapFontWeight(st.font_weight);
    const bool italic = (st.font_style == DONG_FONT_STYLE_ITALIC ||
                         st.font_style == DONG_FONT_STYLE_OBLIQUE);
    std::string_view fam = "sans-serif";
    if (st.font_family_atom != DONG_ATOM_INVALID) {
        const std::string_view resolved_name = atoms.resolve(st.font_family_atom);
        if (!resolved_name.empty()) fam = resolved_name;
    }
    return resolveFontIdByFamily(fam, weight, italic);
}

void HostDrawListContextV2::evictTexturesIfNeeded(size_t incoming_bytes) {
    auto needEvict = [&]() noexcept -> bool {
        if (live_texture_count_ == 0u) return false;
        const bool over_slots = (max_texture_slots_ > 0u) && (live_texture_count_ >= max_texture_slots_) &&
                                (incoming_bytes > 0u || live_texture_count_ > max_texture_slots_);
        const bool over_bytes = (max_texture_bytes_ > 0u) &&
                                (texture_bytes_used_ + incoming_bytes > max_texture_bytes_);
        return over_slots || over_bytes;
    };

    while (needEvict()) {
        uint32_t victim_id = 0u;
        uint64_t oldest_tick = UINT64_MAX;
        for (size_t i = 1u; i < texture_slots_.size(); ++i) {
            const TextureSlot& ts = texture_slots_[i];
            if (!ts.alive) continue;
            // Never evict a texture referenced in the current active frame.
            if (current_frame_id_ != 0u && ts.last_frame_id == current_frame_id_) continue;
            if (ts.last_used_tick < oldest_tick) {
                oldest_tick = ts.last_used_tick;
                victim_id = ts.image_id;
            }
        }
        if (victim_id == 0u) break;
        TextureSlot& victim = texture_slots_[victim_id];
        image_key_to_id_.erase(victim.source_path);
        const size_t freed = victim.rgba_pixels.size();
        texture_bytes_used_ = (texture_bytes_used_ >= freed) ? (texture_bytes_used_ - freed) : 0u;
        std::vector<uint8_t>().swap(victim.rgba_pixels);
        victim.source_path.clear();
        victim.width = 0u;
        victim.height = 0u;
        victim.alive = false;
        victim.last_used_tick = 0u;
        victim.last_frame_id = 0u;
        if (live_texture_count_ > 0u) --live_texture_count_;
        free_texture_slots_.push_back(victim_id);
    }
}

uint32_t HostDrawListContextV2::loadOrInternImage(DongView* view,
                                                  std::string_view raw_url,
                                                  uint32_t& out_w,
                                                  uint32_t& out_h) {
    out_w = 0u;
    out_h = 0u;
    const std::string_view path_sv = shared_paint::extractImageUrlPath(raw_url);
    if (path_sv.empty()) return 0u;

    std::string resolved_key(path_sv);
    const bool is_http = (path_sv.size() >= 7u &&
                          (shared_paint::eqCI(path_sv.substr(0u, 7u), "http://") ||
                           shared_paint::eqCI(path_sv.substr(0u, 8u), "https://")));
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
        TextureSlot& ts = texture_slots_[it->second];
        if (ts.alive) {
            ts.last_used_tick = ++texture_use_tick_;
            ts.last_frame_id = current_frame_id_;
            out_w = ts.width;
            out_h = ts.height;
            return ts.image_id;
        }
        image_key_to_id_.erase(it);
    }

    std::vector<uint8_t> decoded_pixels;
    uint32_t decoded_w = 0u;
    uint32_t decoded_h = 0u;
    if (!is_http) {
        std::vector<uint8_t> encoded;
        if (readFileViaPlatformOrDisk(resolved_key, encoded) && !encoded.empty()) {
            int w = 0, h = 0, comp = 0;
            uint8_t* rgba = dong::render::stbiLoadFromMemory(
                encoded.data(), encoded.size(), &w, &h, &comp, 4);
            if (rgba && w > 0 && h > 0) {
                decoded_w = static_cast<uint32_t>(w);
                decoded_h = static_cast<uint32_t>(h);
                const size_t bytes = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
                decoded_pixels.assign(rgba, rgba + bytes);
                dong::render::stbiImageFree(rgba);
            } else if (rgba) {
                dong::render::stbiImageFree(rgba);
            }
        }
    }

    const size_t incoming_bytes = decoded_pixels.size();
    evictTexturesIfNeeded(incoming_bytes);

    uint32_t id = 0u;
    if (!free_texture_slots_.empty()) {
        id = free_texture_slots_.back();
        free_texture_slots_.pop_back();
    } else {
        id = static_cast<uint32_t>(texture_slots_.size());
        texture_slots_.push_back(TextureSlot{});
    }

    TextureSlot& slot = texture_slots_[id];
    slot.image_id = id;
    slot.alive = true;
    slot.source_path = resolved_key;
    slot.width = decoded_w;
    slot.height = decoded_h;
    slot.rgba_pixels = std::move(decoded_pixels);
    slot.last_used_tick = ++texture_use_tick_;
    slot.last_frame_id = current_frame_id_;

    texture_bytes_used_ += slot.rgba_pixels.size();
    ++live_texture_count_;
    image_key_to_id_.emplace(resolved_key, id);

    out_w = slot.width;
    out_h = slot.height;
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

    // Path A: Native/Memory HarfBuzz face shaping with cluster-grouped ZWJ/flag/skin-tone fallback.
    if (!slot.is_host_provider && slot.face) {
        const FontFaceEntry& primary = *slot.face;
        const bool primary_is_color = primary.metrics().has_color_png ||
                                      primary.metrics().has_color_layers ||
                                      primary.metrics().has_color_paint;

        struct CpSpan {
            uint32_t cp = 0u;
            size_t start = 0u;
            size_t end = 0u;
        };
        std::vector<CpSpan> cps;
        cps.reserve(utf8_slice.size());
        size_t pos = 0u;
        while (pos < utf8_slice.size()) {
            const size_t cp_start = pos;
            const uint32_t cp = decodeUtf8Next(utf8_slice, pos);
            cps.push_back(CpSpan{cp, cp_start, pos});
        }

        // Itemize runs while keeping ZWJ sequences, flag RI pairs, skin-tone modifiers, keycaps & VS16 intact.
        struct Run {
            uint32_t font_id = 0u;
            bool is_host = false;
            size_t start = 0u;
            size_t end = 0u;
        };
        std::vector<Run> runs;
        size_t ci = 0u;
        while (ci < cps.size()) {
            size_t cj = ci + 1u;
            const uint32_t base_cp = cps[ci].cp;
            bool has_vs15 = false;
            bool has_vs16 = false;
            bool has_zwj = false;
            bool has_emoji_mod = false;
            bool is_ri_pair = false;

            if (isRegionalIndicator(base_cp) && cj < cps.size() && isRegionalIndicator(cps[cj].cp)) {
                is_ri_pair = true;
                ++cj;
            }
            while (cj < cps.size()) {
                const uint32_t m = cps[cj].cp;
                if (isSkinToneModifier(m) || m == 0x20E3u || (m >= 0xE0020u && m <= 0xE007Fu)) {
                    has_emoji_mod = true;
                    ++cj;
                } else if (m == 0xFE0Fu) {
                    has_vs16 = true;
                    ++cj;
                } else if (m == 0xFE0Eu) {
                    has_vs15 = true;
                    ++cj;
                } else if (m == 0x200Du && cj + 1u < cps.size()) {
                    has_zwj = true;
                    cj += 2u;
                } else {
                    break;
                }
            }

            const size_t cluster_start = cps[ci].start;
            const size_t cluster_end = cps[cj - 1u].end;
            ci = cj;

            uint32_t chosen_fid = fid;
            bool chosen_is_host = false;

            uint32_t gid = 0u;
            const bool primary_has =
                FontFaceRegistry::getNominalGlyph(primary, base_cp, gid) && gid != 0u;
            const bool prefer_color = !has_vs15 && !primary_is_color &&
                                      (has_vs16 || has_zwj || has_emoji_mod || is_ri_pair ||
                                       isEmojiPresentationCodepoint(base_cp));

            if (!primary_has || prefer_color) {
                const char* pref_family = prefer_color ? "emoji" : "sans-serif";
                const size_t pref_len = prefer_color ? 5u : 10u;
                const bool host_claims =
                    self->has_text_provider_ && self->text_provider_.measure_text &&
                    self->text_provider_.can_handle_codepoint &&
                    self->text_provider_.can_handle_codepoint(
                        self->text_provider_.user_data, base_cp, pref_family, pref_len) != 0;
                if (host_claims) {
                    chosen_fid = self->internHostFont(
                        pref_family, static_cast<int32_t>(params.font_weight), params.italic ? 1 : 0);
                    chosen_is_host = true;
                } else {
                    const ResolvedFont fb = self->font_resolver_->findFallbackForCodepoint(
                        base_cp, pref_family, params.font_weight, params.italic, true);
                    if (fb.valid()) {
                        const uint32_t fb_fid = self->internFontFace(fb.path, fb.face_index);
                        if (fb_fid != 0u && fb_fid < self->font_slots_.size() &&
                            self->font_slots_[fb_fid].face) {
                            uint32_t fgid = 0u;
                            if (FontFaceRegistry::getNominalGlyph(*self->font_slots_[fb_fid].face, base_cp, fgid) &&
                                fgid != 0u) {
                                chosen_fid = fb_fid;
                            }
                        }
                    }
                    if (chosen_fid == fid && !primary_has && self->has_text_provider_ &&
                        self->text_provider_.measure_text) {
                        chosen_fid = self->internHostFont(
                            "sans-serif", static_cast<int32_t>(params.font_weight), params.italic ? 1 : 0);
                        chosen_is_host = true;
                    }
                }
            }

            // Never merge host-provider clusters across cluster boundaries so each
            // cluster is measured and emitted as its own glyph record (no dropped chars).
            if (!runs.empty() && !chosen_is_host && !runs.back().is_host &&
                runs.back().font_id == chosen_fid) {
                runs.back().end = cluster_end;
            } else {
                runs.push_back(Run{chosen_fid, chosen_is_host, cluster_start, cluster_end});
            }
        }

        std::vector<RegistryShapedGlyph> shaped;
        for (const Run& r : runs) {
            const std::string_view sub = utf8_slice.substr(r.start, r.end - r.start);
            if (r.is_host && self->has_text_provider_ && self->text_provider_.measure_text) {
                const float fsz = params.font_size > 0.0f ? params.font_size : 16.0f;
                const FontSlot& hf = self->font_slots_[r.font_id];
                const char* fam_ptr = hf.host_family.empty() ? "sans-serif" : hf.host_family.c_str();
                const size_t fam_len = hf.host_family.empty() ? 10u : hf.host_family.size();
                float metrics[4] = {fsz * 0.6f, fsz * 0.8f, fsz * 0.2f, fsz * 1.2f};
                (void)self->text_provider_.measure_text(
                    self->text_provider_.user_data,
                    sub.data(), sub.size(),
                    fam_ptr, fam_len,
                    hf.host_weight, hf.host_italic,
                    fsz, metrics);
                size_t cp_pos = 0u;
                const uint32_t first_cp = decodeUtf8Next(sub, cp_pos);
                ShapedGlyphV2 g{};
                g.glyph_id = first_cp;
                g.cluster = static_cast<uint32_t>(r.start);
                g.x_advance = metrics[0];
                g.font_handle = r.font_id;
                g.units_per_em = 0u;
                g.ascender = metrics[1];
                g.descender = -std::fabs(metrics[2]);
                g.line_gap = std::max(0.0f, metrics[3] - (metrics[1] + std::fabs(metrics[2])));
                out_glyphs.push_back(g);
                continue;
            }

            if (r.font_id == 0u || r.font_id >= self->font_slots_.size() || !self->font_slots_[r.font_id].face) {
                continue;
            }
            const FontFaceEntry& fe = *self->font_slots_[r.font_id].face;
            const FontFaceMetrics& fm = fe.metrics();
            shaped.clear();
            if (!FontFaceRegistry::shapeUtf8(fe, sub, shaped)) {
                return false;
            }
            for (const auto& sg : shaped) {
                ShapedGlyphV2 g{};
                g.glyph_id = sg.glyph_id;
                g.cluster = static_cast<uint32_t>(r.start) + sg.cluster;
                g.x_advance = static_cast<float>(sg.x_advance);
                g.x_offset = static_cast<float>(sg.x_offset);
                g.y_offset = static_cast<float>(sg.y_offset);
                g.font_handle = r.font_id;
                g.units_per_em = fm.units_per_em > 0u ? fm.units_per_em : 1000u;
                g.ascender = fm.ascender;
                g.descender = fm.descender;
                g.line_gap = fm.line_gap;
                out_glyphs.push_back(g);
            }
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
            // Group ZWJ / RI / VS16 / skin-tone sequences for single Canvas2D cluster measurement.
            while (pos < utf8_slice.size()) {
                size_t peek = pos;
                const uint32_t next_cp = decodeUtf8Next(utf8_slice, peek);
                if (isSkinToneModifier(next_cp) || next_cp == 0xFE0Fu || next_cp == 0x20E3u ||
                    (isRegionalIndicator(cp) && isRegionalIndicator(next_cp))) {
                    pos = peek;
                } else if (next_cp == 0x200Du && peek < utf8_slice.size()) {
                    (void)decodeUtf8Next(utf8_slice, peek);
                    pos = peek;
                } else {
                    break;
                }
            }
            const std::string_view cluster_sv = utf8_slice.substr(start, pos - start);
            float metrics[4] = {fsz * 0.55f, fsz * 0.82f, fsz * 0.22f, fsz * 1.2f};
            (void)self->text_provider_.measure_text(
                self->text_provider_.user_data,
                cluster_sv.data(), cluster_sv.size(),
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

SharedPaintBackend HostDrawListContextV2::makeBackend(DongView* view, ViewDrawState* vstate) {
    // Caller must keep a HostBackendCtx alive for the duration of the synchronous call stack.
    static_assert(sizeof(FontHandle) >= sizeof(uint32_t));
    SharedPaintBackend b{};
    b.shaper = &HostDrawListContextV2::textShaperCallback;
    b.shaper_user_data = this;
    b.user_data = nullptr; // Filled by caller with HostBackendCtx*
    b.resolve_font = [](void* ud, const dom::ComputedStyleCore& st, const dom::AtomTable& atoms) -> FontHandle {
        return static_cast<HostBackendCtx*>(ud)->self->resolveFontId(st, atoms);
    };
    b.resolve_font_by_family = [](void* ud, std::string_view fam, uint16_t w, bool italic) -> FontHandle {
        return static_cast<HostBackendCtx*>(ud)->self->resolveFontIdByFamily(fam, w, italic);
    };
    b.default_font = [](void* ud) -> FontHandle {
        return static_cast<HostBackendCtx*>(ud)->self->ensureDefaultFontId();
    };
    b.resolve_image = [](void* ud, std::string_view url, uint32_t& out_id,
                         UvRectV2& out_uv, uint32_t& out_w, uint32_t& out_h, bool& out_premul) -> bool {
        auto* ctx = static_cast<HostBackendCtx*>(ud);
        out_id = ctx->self->loadOrInternImage(ctx->view, url, out_w, out_h);
        out_uv = UvRectV2{0.0f, 0.0f, 1.0f, 1.0f};
        out_premul = false;
        return out_id != 0u;
    };
    b.emit_paragraph_run = [](void* ud, const ParagraphLayout& lay, const PositionedGlyphRun& run,
                              float ox, float oy, uint32_t& out_atlas_id,
                              std::vector<DongSlugGlyphInstanceV2>& out_inst,
                              bool /*collect_emojis*/, bool is_shadow) -> bool {
        auto* ctx = static_cast<HostBackendCtx*>(ud);
        auto* vs = static_cast<ViewDrawState*>(ctx->vstate_raw);
        uint32_t run_id = 0u;
        RectF bounds{};
        ctx->self->stageParagraphTextRun(*vs, lay, run, ox, oy, run_id, bounds);
        if (run_id == 0u) return false;
        if (is_shadow) {
            vs->staged_shadow_queue.push_back(run_id);
        } else if (!vs->staged_shadow_queue.empty()) {
            PendingTextRun& fg = vs->pending_text_runs[run_id - 1u];
            fg.shadow_offset = static_cast<uint32_t>(vs->shadow_run_refs.size());
            fg.shadow_count = static_cast<uint32_t>(vs->staged_shadow_queue.size());
            vs->shadow_run_refs.insert(vs->shadow_run_refs.end(),
                                       vs->staged_shadow_queue.begin(),
                                       vs->staged_shadow_queue.end());
            vs->staged_shadow_queue.clear();
        }
        out_atlas_id = run_id;
        DongSlugGlyphInstanceV2 sent{};
        sent.rect[0] = bounds.x;
        sent.rect[1] = bounds.y;
        sent.rect[2] = bounds.w;
        sent.rect[3] = bounds.h;
        out_inst.push_back(sent);
        return true;
    };
    (void)view;
    (void)vstate;
    return b;
}

void HostDrawListContextV2::measureCallback(void* user_data,
                                            DongView* view,
                                            DongNodeHandle node,
                                            float known_w,
                                            float known_h,
                                            float avail_w,
                                            float avail_h,
                                            uint32_t w_kind,
                                            uint32_t h_kind,
                                            float* out_width,
                                            float* out_height) {
    auto* self = static_cast<HostDrawListContextV2*>(user_data);
    if (!self || !view) return;
    auto vs_it = self->view_states_.find(view);
    if (vs_it == self->view_states_.end() || !vs_it->second) return;
    ViewDrawState& vstate = *vs_it->second;

    HostBackendCtx hctx{self, view, &vstate};
    SharedPaintBackend backend = self->makeBackend(view, &vstate);
    backend.user_data = &hctx;
    SharedPaintFrontendV2::measureNode(backend, vstate.text_state, view, node,
                                       known_w, known_h, avail_w, avail_h,
                                       w_kind, h_kind, out_width, out_height);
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
    return SharedPaintFrontendV2::lookupBaseline(it->second->text_state, node, measured_h);
}

DongResult HostDrawListContextV2::attachView(DongView* view) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    if (view_states_.find(view) == view_states_.end()) {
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
        it->second->text_state.clearAll();
    }
    view->impl.setMeasureCallback(&HostDrawListContextV2::measureCallback, this);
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
            if (fs.face && (fs.face->metrics().has_color_layers ||
                            fs.face->metrics().has_color_png ||
                            fs.face->metrics().has_color_paint)) {
                const ColorGlyphInfo ci = FontFaceRegistry::detectColorGlyph(*fs.face, pg.glyph_id, 0u);
                if (ci.has_layers || ci.has_png || ci.has_paint) {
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
    out_run_id = static_cast<uint32_t>(vstate.pending_text_runs.size());

    out_bounds = RectF{
        base_x,
        base_y - pr.font_size * 0.85f,
        std::max(1.0f, run.advance_width),
        std::max(1.0f, pr.font_size * 1.2f),
    };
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

    auto forwardCommonFlags = [](uint8_t item_flags) noexcept -> uint32_t {
        uint32_t f = DONG_DRAW_V2_FLAG_NONE;
        if (item_flags & kItemFlagStrokeDashed) f |= DONG_DRAW_V2_FLAG_BORDER_DASHED;
        if (item_flags & kItemFlagStrokeDotted) f |= DONG_DRAW_V2_FLAG_BORDER_DOTTED;
        if (item_flags & kItemFlagEllipticalRadii) f |= DONG_DRAW_V2_FLAG_ELLIPTICAL_RADII;
        if (item_flags & kItemFlagRepeating) f |= DONG_DRAW_V2_FLAG_REPEATING;
        if (item_flags & kItemFlagTexturePremul) f |= DONG_DRAW_V2_FLAG_TEXTURE_PREMUL;
        return f;
    };

    for (size_t item_idx = 0u; item_idx < dl.items.size(); ++item_idx) {
        const DisplayItemV2& item = dl.items[item_idx];
        const float dx = (item.scroll_slot < scroll_dx.size()) ? scroll_dx[item.scroll_slot] : 0.0f;
        const float dy = (item.scroll_slot < scroll_dy.size()) ? scroll_dy[item.scroll_slot] : 0.0f;

        DongDrawCmdV2 cmd{};
        cmd.rect = DongDrawRectV2{item.bounds.x + dx, item.bounds.y + dy,
                                  item.bounds.w, item.bounds.h};
        cmd.color = unpremulRgba8ToColor(item.color_rgba8);
        cmd.opacity = 1.0f;
        cmd.uv[0] = 0.0f; cmd.uv[1] = 0.0f; cmd.uv[2] = 1.0f; cmd.uv[3] = 1.0f;
        cmd.transform[0] = 1.0f; cmd.transform[3] = 1.0f;
        cmd.filter_opacity = 1.0f;
        writeIdentityColorMatrix(cmd.filter_color_mtx);

        if (auto mit = vstate.direct_draw_meta.find(item_idx); mit != vstate.direct_draw_meta.end()) {
            if (mit->second.quad_flags & DONG_QUAD_FLAG_ADDITIVE) cmd.flags |= DONG_DRAW_V2_FLAG_ADDITIVE;
            if (mit->second.quad_flags & DONG_QUAD_FLAG_PIXELATED) cmd.flags |= DONG_DRAW_V2_FLAG_PIXELATED;
        }

        switch (item.kind) {
            case DisplayItemKindV2::Rect:
                cmd.type = DONG_DRAW_V2_RECT;
                out_cmds.push_back(cmd);
                break;

            case DisplayItemKindV2::RoundedRect:
                cmd.type = DONG_DRAW_V2_ROUNDED_RECT;
                cmd.flags |= forwardCommonFlags(item.flags);
                resolveRadii(item.data.rounded.radii_index, cmd.radii);
                cmd.stroke_width = item.data.rounded.stroke_width;
                out_cmds.push_back(cmd);
                break;

            case DisplayItemKindV2::Shadow:
                cmd.type = DONG_DRAW_V2_SHADOW;
                cmd.flags |= forwardCommonFlags(item.flags);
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

            case DisplayItemKindV2::LinearGradient:
                cmd.type = DONG_DRAW_V2_LINEAR_GRADIENT;
                cmd.flags |= forwardCommonFlags(item.flags);
                resolveRadii(item.data.linear_gradient.radii_index, cmd.radii);
                cmd.gradient_angle = item.data.linear_gradient.angle_rad * kRadToDeg;
                pushStops(item.data.linear_gradient.stop_offset,
                          item.data.linear_gradient.stop_count,
                          (item.flags & kItemFlagGradStopStraight) != 0u,
                          cmd.stop_offset, cmd.stop_count);
                out_cmds.push_back(cmd);
                break;

            case DisplayItemKindV2::RadialGradient:
                cmd.type = DONG_DRAW_V2_RADIAL_GRADIENT;
                cmd.flags |= forwardCommonFlags(item.flags);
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

            case DisplayItemKindV2::ConicGradient:
                cmd.type = DONG_DRAW_V2_CONIC_GRADIENT;
                cmd.flags |= forwardCommonFlags(item.flags);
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

            case DisplayItemKindV2::Image:
                cmd.type = DONG_DRAW_V2_IMAGE;
                cmd.flags |= forwardCommonFlags(item.flags);
                cmd.image_id = item.data.image.image_id;
                if (item.data.image.uv_index < dl.uvs.size()) {
                    const auto& uv = dl.uvs[item.data.image.uv_index];
                    cmd.uv[0] = uv.u0; cmd.uv[1] = uv.v0;
                    cmd.uv[2] = uv.u1; cmd.uv[3] = uv.v1;
                }
                resolveRadii(item.data.image.radii_index, cmd.radii);
                // Alpha is carried solely in cmd.color.a (matching textured UberQuad/DirectDraw).
                cmd.opacity = 1.0f;
                out_cmds.push_back(cmd);
                break;

            case DisplayItemKindV2::NineSlice:
                cmd.type = DONG_DRAW_V2_NINE_SLICE;
                cmd.flags |= forwardCommonFlags(item.flags);
                cmd.image_id = item.data.nine_slice.image_id;
                if (item.data.nine_slice.uv_index < dl.uvs.size()) {
                    const auto& uv = dl.uvs[item.data.nine_slice.uv_index];
                    cmd.uv[0] = uv.u0; cmd.uv[1] = uv.v0;
                    cmd.uv[2] = uv.u1; cmd.uv[3] = uv.v1;
                }
                resolveRadii(item.data.nine_slice.radii_index, cmd.radii);
                if (item.data.nine_slice.nine_slice_index < dl.nine_slices.size()) {
                    const auto& ns = dl.nine_slices[item.data.nine_slice.nine_slice_index];
                    for (int k = 0; k < 4; ++k) {
                        cmd.nine_slice_uv[k] = ns.slice_uv[k];
                        cmd.nine_slice_border[k] = ns.border_px[k];
                    }
                }
                cmd.opacity = 1.0f;
                out_cmds.push_back(cmd);
                break;

            case DisplayItemKindV2::GlyphRun: {
                const uint32_t run_id = item.data.glyph_run.font_atlas_id;
                if (run_id == 0u || run_id > vstate.pending_text_runs.size()) break;
                const PendingTextRun& pr = vstate.pending_text_runs[run_id - 1u];
                auto emitPendingRun = [&](const PendingTextRun& r) {
                    if (r.glyph_count == 0u) return;
                    DongDrawCmdV2 tcmd = cmd;
                    tcmd.type = DONG_DRAW_V2_TEXT;
                    tcmd.color = straightRgba8ToColor(r.color_rgba8);
                    tcmd.text_font_size = r.font_size;
                    tcmd.text_baseline_x = r.baseline_x + dx;
                    tcmd.text_baseline_y = r.baseline_y + dy;
                    tcmd.glyph_offset = static_cast<uint32_t>(out_glyphs.size());
                    const size_t end = std::min<size_t>(vstate.staged_glyphs.size(),
                                                        static_cast<size_t>(r.glyph_offset) + r.glyph_count);
                    for (size_t gi = r.glyph_offset; gi < end; ++gi) {
                        out_glyphs.push_back(vstate.staged_glyphs[gi]);
                    }
                    tcmd.glyph_count = static_cast<uint32_t>(out_glyphs.size()) - tcmd.glyph_offset;
                    if (tcmd.glyph_count > 0u) out_cmds.push_back(tcmd);
                };
                if (pr.shadow_count > 0u &&
                    pr.shadow_offset <= vstate.shadow_run_refs.size() &&
                    pr.shadow_count <= vstate.shadow_run_refs.size() - pr.shadow_offset) {
                    for (uint32_t si = 0u; si < pr.shadow_count; ++si) {
                        const uint32_t s_id = vstate.shadow_run_refs[pr.shadow_offset + si];
                        if (s_id > 0u && s_id <= vstate.pending_text_runs.size()) {
                            emitPendingRun(vstate.pending_text_runs[s_id - 1u]);
                        }
                    }
                }
                emitPendingRun(pr);
                break;
            }

            case DisplayItemKindV2::PushClipRect:
                cmd.type = DONG_DRAW_V2_CLIP_PUSH;
                out_cmds.push_back(cmd);
                break;

            case DisplayItemKindV2::PushClipRoundedRect:
                cmd.type = DONG_DRAW_V2_CLIP_PUSH;
                if (item.flags & kItemFlagEllipticalRadii) {
                    cmd.flags |= DONG_DRAW_V2_FLAG_ELLIPTICAL_RADII;
                }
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
                if (item.data.layer.filter_index != kNoFilterIndex &&
                    item.data.layer.filter_index < dl.filters.size()) {
                    applyFilterEffectToCmd(dl.filters[item.data.layer.filter_index], cmd);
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
                cmd.type = DONG_DRAW_V2_VIDEO_FRAME;
                cmd.flags |= forwardCommonFlags(item.flags);
                resolveRadii(item.data.video.radii_index, cmd.radii);
                cmd.opacity = cmd.color.a;
                if (item.data.video.video_index < dl.videos.size()) {
                    const VideoFrameMetaV2& vm = dl.videos[item.data.video.video_index];
                    cmd.video_id = vm.video_id;
                    cmd.video_format = vm.format;
                    cmd.video_color_space = vm.color_space;
                    cmd.video_color_range = vm.color_range;
                    cmd.uv[0] = vm.uv.u0;
                    cmd.uv[1] = vm.uv.v0;
                    cmd.uv[2] = vm.uv.u1;
                    cmd.uv[3] = vm.uv.v1;
                }
                out_cmds.push_back(cmd);
                break;

            case DisplayItemKindV2::BackdropFilter:
                cmd.type = DONG_DRAW_V2_BACKDROP_FILTER;
                cmd.flags |= forwardCommonFlags(item.flags);
                resolveRadii(item.data.backdrop_filter.radii_index, cmd.radii);
                if (item.data.backdrop_filter.filter_index < dl.filters.size()) {
                    applyFilterEffectToCmd(dl.filters[item.data.backdrop_filter.filter_index], cmd);
                }
                out_cmds.push_back(cmd);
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
                            (full_path.size() >= 2u && full_path[1] == ':');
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
        vstate.text_state.clearAll();
        view->impl.setMeasureCallback(&HostDrawListContextV2::measureCallback, this);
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
    ++current_frame_id_;

    syncViewFontFaces(view, vstate);

    HostBackendCtx hctx{this, view, &vstate};
    SharedPaintBackend backend = makeBackend(view, &vstate);
    backend.user_data = &hctx;

    if (view->impl.isStylesDirty() || view->impl.isLayoutDirty()) {
        vstate.text_state.clearLayoutKeys();
        const DongResult rc = view->impl.computeLayout();
        if (rc != DONG_RESULT_OK) return rc;
        SharedPaintFrontendV2::reconcileTextWidths(backend, vstate.text_state, view);
    }

    const uint32_t vp_w = view->impl.viewportWidth();
    const uint32_t vp_h = view->impl.viewportHeight();
    vstate.viewport_w = vp_w;
    vstate.viewport_h = vp_h;

    vstate.display_list.reset();
    vstate.pending_text_runs.clear();
    vstate.shadow_run_refs.clear();
    vstate.staged_shadow_queue.clear();
    vstate.staged_glyphs.clear();
    vstate.direct_draw_meta.clear();

    DrawListEmitterV2 emitter(vstate.display_list);
    SharedPaintFrontendV2::emitCanvasBackground(view->impl, vp_w, vp_h, emitter, true);

    struct PaintCtx {
        HostDrawListContextV2* self = nullptr;
        DongView* view = nullptr;
        ViewDrawState* vstate = nullptr;
        SharedPaintBackend* backend = nullptr;
    };
    PaintCtx pctx{this, view, &vstate, &backend};

    PainterV2Input pi{};
    pi.arena = &view->impl.arena();
    pi.styles = view->impl.stylesData();
    pi.style_count = view->impl.stylesCount();
    pi.root = view->impl.rootHandle();
    pi.text_cache = &vstate.text_state.text_cache;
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
        return SharedPaintFrontendV2::resolveImageMeta(*pc->backend, pc->view->impl, node, st, out_img);
    };

    pi.video_ctx = &pctx;
    pi.resolve_video = [](void* ctx, DongNodeHandle node, const dom::ComputedStyleCore& st,
                          const LayoutBoxV2& box, VideoMetaV2& out_video) -> bool {
        auto* pc = static_cast<PaintCtx*>(ctx);
        if (!pc || !pc->view) return false;

        out_video = {};
        const auto& arena = pc->view->impl.arena();
        media::VideoPlaybackInfo info{};
        const bool has_info = pc->view->impl.videoController().getPlaybackInfo(node.index, info);
        if (has_info) {
            out_video.has_controls = info.has_controls;
            out_video.paused = info.paused;
            out_video.progress_01 = (info.duration > 1e-4)
                                        ? static_cast<float>(std::clamp(info.current_time / info.duration, 0.0, 1.0))
                                        : 0.0f;
        } else {
            std::string_view cv;
            out_video.has_controls =
                (arena.getAttr(node, static_cast<DongAtomId>(dom::BuiltinAtom::Controls), &cv) == DONG_RESULT_OK);
        }

        const media::VideoFrameSnapshot* snap = pc->view->impl.videoController().latestFrame(node.index);
        const bool has_decoded = (snap && snap->width > 0u && snap->height > 0u);
        std::string_view poster_attr;
        const DongAtomId poster_atom = arena.atoms().find("poster");
        const bool has_poster =
            (poster_atom != DONG_ATOM_INVALID &&
             arena.getAttr(node, poster_atom, &poster_attr) == DONG_RESULT_OK &&
             !poster_attr.empty());
        std::string_view src_attr;
        const bool has_src =
            (arena.getAttr(node, static_cast<DongAtomId>(dom::BuiltinAtom::Src), &src_attr) == DONG_RESULT_OK &&
             !src_attr.empty());

        if (!has_decoded && (has_poster || !has_src)) {
            return true;
        }

        // Deterministic non-zero video_id derived from the DOM node slot (safe across rebuilds).
        out_video.has_frame = true;
        out_video.frame.video_id = node.index + 1u;
        out_video.frame.uv = {0.0f, 0.0f, 1.0f, 1.0f};
        out_video.tint_premul_rgba8 = 0xFFFFFFFFu;
        if (has_decoded) {
            out_video.frame.format = (snap->format == DONG_VIDEO_FORMAT_EXTERNAL_TEXTURE)
                                         ? static_cast<uint32_t>(DONG_VIDEO_FORMAT_RGBA8)
                                         : static_cast<uint32_t>(snap->format);
            out_video.frame.color_space = static_cast<uint32_t>(snap->color_space);
            out_video.frame.color_range = static_cast<uint32_t>(snap->color_range);
            out_video.frame.flags =
                ((snap->flags & DONG_VIDEO_FRAME_FLAG_FLIP_Y) ? DONG_VIDEO_YUV_FLAG_FLIP_Y : 0u) |
                ((snap->flags & DONG_VIDEO_FRAME_FLAG_PREMULTIPLIED) ? DONG_VIDEO_YUV_FLAG_PREMULTIPLIED : 0u);

            const float bw = box.border_box.w;
            const float bh = box.border_box.h;
            if (bw > 0.0f && bh > 0.0f) {
                const uint8_t fit = st.hasDefaultRare() ? DONG_OBJECT_FIT_CONTAIN : st.rare().object_fit;
                const float pos_x = st.hasDefaultRare() ? 50.0f : st.rare().object_pos_x;
                const float pos_y = st.hasDefaultRare() ? 50.0f : st.rare().object_pos_y;
                const bool pos_x_pct = st.hasDefaultRare() ? true : (st.rare().object_pos_x_pct != 0u);
                const bool pos_y_pct = st.hasDefaultRare() ? true : (st.rare().object_pos_y_pct != 0u);
                const float nw = static_cast<float>(snap->width);
                const float nh = static_cast<float>(snap->height);
                const float fx = pos_x_pct ? (pos_x * 0.01f) : 0.0f;
                const float fy = pos_y_pct ? (pos_y * 0.01f) : 0.0f;

                if (fit == DONG_OBJECT_FIT_COVER) {
                    const float scale = std::max(bw / nw, bh / nh);
                    const float vis_u = std::clamp(bw / (nw * scale), 0.0f, 1.0f);
                    const float vis_v = std::clamp(bh / (nh * scale), 0.0f, 1.0f);
                    const float ox = pos_x_pct ? ((1.0f - vis_u) * fx) : std::clamp(-pos_x / (nw * scale), 0.0f, 1.0f - vis_u);
                    const float oy = pos_y_pct ? ((1.0f - vis_v) * fy) : std::clamp(-pos_y / (nh * scale), 0.0f, 1.0f - vis_v);
                    out_video.frame.uv = {ox, oy, ox + vis_u, oy + vis_v};
                } else if (fit == DONG_OBJECT_FIT_CONTAIN || fit == DONG_OBJECT_FIT_SCALE_DOWN) {
                    float scale = std::min(bw / nw, bh / nh);
                    if (fit == DONG_OBJECT_FIT_SCALE_DOWN) scale = std::min(scale, 1.0f);
                    const float dw = nw * scale;
                    const float dh = nh * scale;
                    const float rx = box.border_box.x + (pos_x_pct ? (bw - dw) * fx : pos_x);
                    const float ry = box.border_box.y + (pos_y_pct ? (bh - dh) * fy : pos_y);
                    out_video.has_custom_rect = true;
                    out_video.custom_rect = RectF{rx, ry, dw, dh};
                } else if (fit == DONG_OBJECT_FIT_NONE) {
                    const float rx = box.border_box.x + (pos_x_pct ? (bw - nw) * fx : pos_x);
                    const float ry = box.border_box.y + (pos_y_pct ? (bh - nh) * fy : pos_y);
                    out_video.has_custom_rect = true;
                    out_video.custom_rect = RectF{rx, ry, nw, nh};
                }
            }
        } else {
            out_video.frame.format = static_cast<uint32_t>(DONG_VIDEO_FORMAT_RGBA8);
            out_video.frame.color_space = static_cast<uint32_t>(DONG_VIDEO_COLOR_SPACE_SRGB);
            out_video.frame.color_range = static_cast<uint32_t>(DONG_VIDEO_COLOR_RANGE_FULL);
        }
        return true;
    };

    pi.text_hash_ctx = &vstate.text_state;
    pi.text_hash_lookup = [](void* ctx, DongNodeHandle node,
                             uint64_t& out_hash, float& out_avail_w) -> bool {
        auto* ts = static_cast<SharedViewTextState*>(ctx);
        const auto hit = ts->text_hash_by_slot.find(node.index);
        const auto ait = ts->text_avail_by_slot.find(node.index);
        if (hit == ts->text_hash_by_slot.end() || ait == ts->text_avail_by_slot.end()) {
            return false;
        }
        out_hash = hit->second;
        out_avail_w = ait->second;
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
        return SharedPaintFrontendV2::emitTextRunWithShadows(
            *pc->backend, pc->view->impl, layout, run, origin_x, origin_y,
            out_font_atlas_id, out_instances);
    };

    pi.text_extras_ctx = &pctx;
    pi.emit_text_extras = [](void* ctx, DongNodeHandle text_node, const ParagraphLayout& layout,
                             float origin_x, float origin_y, DrawListEmitterV2& em) {
        auto* pc = static_cast<PaintCtx*>(ctx);
        SharedPaintFrontendV2::emitTextDecorations(pc->view->impl, text_node, layout, origin_x, origin_y, em);
    };

    pi.element_extras_ctx = &pctx;
    pi.emit_element_extras = [](void* ctx, DongNodeHandle elem_node, const dom::ElementData& elem,
                                const dom::ComputedStyleCore& st, const LayoutBoxV2& box,
                                RectF shifted_bounds, DrawListEmitterV2& em) {
        auto* pc = static_cast<PaintCtx*>(ctx);
        SharedPaintFrontendV2::emitElementExtras(
            *pc->backend, pc->vstate->text_state, pc->view->impl,
            elem_node, elem, st, box, shifted_bounds, em);
    };

    pi.top_layer_ctx = &pctx;
    pi.emit_top_layer = [](void* ctx, DrawListEmitterV2& em) {
        auto* pc = static_cast<PaintCtx*>(ctx);
        SharedPaintFrontendV2::emitTopLayerSelectPopup(*pc->backend, pc->view->impl, em);
    };

    PainterV2Output p_out{};
    painter_.paint(pi, vstate.display_list, &p_out);

    // Emit SceneGraph & layered DirectDraw overlays on top of DOM tree.
    SharedPaintFrontendV2::emitSceneGraph(backend, view->impl, emitter);
    SharedPaintFrontendV2::emitDirectDrawQuads(view->impl, emitter, &vstate.direct_draw_meta);
    SharedPaintFrontendV2::emitDirectDrawTexts(backend, view->impl, emitter);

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
    if (!ts.alive) return false;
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
    if (!ts.alive) return;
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
    out_stats->image_count = static_cast<uint32_t>(live_texture_count_);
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
        /* ABI v3 extended field offsets */
        static_cast<uint32_t>(offsetof(DongDrawCmdV2, nine_slice_uv)),
        static_cast<uint32_t>(offsetof(DongDrawCmdV2, nine_slice_border)),
        static_cast<uint32_t>(offsetof(DongDrawCmdV2, filter_blur)),
        static_cast<uint32_t>(offsetof(DongDrawCmdV2, filter_opacity)),
        static_cast<uint32_t>(offsetof(DongDrawCmdV2, filter_color_mtx)),
        static_cast<uint32_t>(offsetof(DongDrawCmdV2, video_id)),
    };
    const uint32_t total = static_cast<uint32_t>(sizeof(fields) / sizeof(fields[0]));
    if (out_u32 && max_count > 0u) {
        const uint32_t n = std::min(total, max_count);
        std::memcpy(out_u32, fields, n * sizeof(uint32_t));
    }
    return total;
}

} // extern "C"
