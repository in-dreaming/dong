#include "shared_paint_frontend_v2.hpp"

#include "../core/dong_runtime_v2.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <unordered_set>

namespace dong::render::v2 {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;
constexpr float kInv255 = 1.0f / 255.0f;

uint64_t fnv1aHashBytes(std::string_view sv) noexcept {
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : sv) {
        h ^= static_cast<uint64_t>(c);
        h *= 1099511628211ULL;
    }
    return h;
}

uint16_t parseSceneFontWeight(std::string_view s) noexcept {
    s = shared_paint::trimAscii(s);
    if (s.empty() || shared_paint::eqCI(s, "normal")) return 400u;
    if (shared_paint::eqCI(s, "bold") || shared_paint::eqCI(s, "bolder")) return 700u;
    if (shared_paint::eqCI(s, "lighter")) return 300u;
    int v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return 400u;
        v = v * 10 + (c - '0');
    }
    if (v >= 100 && v <= 900) return static_cast<uint16_t>(v);
    return 400u;
}

TextAlignMode parseSceneTextAlign(std::string_view s) noexcept {
    s = shared_paint::trimAscii(s);
    if (shared_paint::eqCI(s, "center")) return TextAlignMode::Center;
    if (shared_paint::eqCI(s, "right")) return TextAlignMode::Right;
    if (shared_paint::eqCI(s, "end")) return TextAlignMode::End;
    if (shared_paint::eqCI(s, "start")) return TextAlignMode::Start;
    if (shared_paint::eqCI(s, "justify")) return TextAlignMode::Justify;
    return TextAlignMode::Left;
}

void emitGlyphRunFromBackend(const SharedPaintBackend& backend,
                             const ParagraphLayout& layout,
                             float origin_x,
                             float origin_y,
                             DrawListEmitterV2& emitter,
                             std::vector<DongSlugGlyphInstanceV2>& scratch) {
    if (!backend.emit_paragraph_run) return;
    for (const auto& run : layout.positioned_runs) {
        if (run.glyph_count == 0u) continue;
        scratch.clear();
        uint32_t atlas_id = 0u;
        if (!backend.emit_paragraph_run(backend.user_data, layout, run,
                                        origin_x, origin_y, atlas_id, scratch, false, false) ||
            scratch.empty() || atlas_id == 0u) {
            continue;
        }
        float min_x = scratch[0].rect[0];
        float min_y = scratch[0].rect[1];
        float max_x = min_x + scratch[0].rect[2];
        float max_y = min_y + scratch[0].rect[3];
        for (size_t i = 1u; i < scratch.size(); ++i) {
            min_x = std::min(min_x, scratch[i].rect[0]);
            min_y = std::min(min_y, scratch[i].rect[1]);
            max_x = std::max(max_x, scratch[i].rect[0] + scratch[i].rect[2]);
            max_y = std::max(max_y, scratch[i].rect[1] + scratch[i].rect[3]);
        }
        emitter.emitGlyphRun(
            RectF{min_x, min_y, std::max(1.0f, max_x - min_x), std::max(1.0f, max_y - min_y)},
            atlas_id, scratch.data(), static_cast<uint32_t>(scratch.size()));
    }
}

Mat4V2 makeRotationAroundCenterMat4(float cx, float cy, float angle_rad) noexcept {
    Mat4V2 mat{};
    const float cs = std::cos(angle_rad);
    const float sn = std::sin(angle_rad);
    mat.m[0] = cs;
    mat.m[1] = sn;
    mat.m[4] = -sn;
    mat.m[5] = cs;
    mat.m[12] = cx - cs * cx + sn * cy;
    mat.m[13] = cy - sn * cx - cs * cy;
    return mat;
}

bool computeLineCaretOffset(const ParagraphLayout& lay,
                            std::string_view text,
                            size_t byte_idx,
                            bool is_textarea,
                            const ParagraphStyle& ps,
                            const InlineSpanInput& base_span,
                            const SharedPaintBackend& backend,
                            float wrap_w,
                            ControlPrefixCacheEntry& cache_entry,
                            float& out_dx,
                            float& out_dy,
                            float& out_h) {
    const float fsz = base_span.font_size > 0.0f ? base_span.font_size : 14.0f;
    out_dx = 0.0f;
    out_dy = 0.0f;
    out_h = fsz * 1.15f;
    if (byte_idx == 0u || text.empty()) {
        if (!lay.lines.empty()) {
            out_dy = lay.lines[0].y;
            out_h = std::max(fsz, lay.lines[0].height);
        }
        return true;
    }

    const size_t clamped = std::min(byte_idx, text.size());
    if (auto it = cache_entry.byte_to_xy.find(clamped); it != cache_entry.byte_to_xy.end()) {
        out_dx = it->second.first;
        out_dy = it->second.second;
        if (is_textarea && !lay.lines.empty()) {
            for (const auto& ln : lay.lines) {
                if (std::fabs(ln.y - out_dy) <= 0.5f) {
                    out_h = std::max(fsz, ln.height);
                    break;
                }
            }
        } else {
            out_h = std::max(fsz, lay.content_height);
        }
        return true;
    }

    if (clamped >= text.size()) {
        if (is_textarea && !lay.lines.empty()) {
            const auto& last = lay.lines.back();
            out_dx = last.x + last.width;
            out_dy = last.y;
            out_h = std::max(fsz, last.height);
        } else {
            float widest = 0.0f;
            for (const auto& ln : lay.lines) widest = std::max(widest, ln.width);
            out_dx = (widest > 0.0f) ? widest : lay.content_width;
            out_dy = 0.0f;
            out_h = std::max(fsz, lay.content_height);
        }
    } else {
        InlineSpanInput pspan = base_span;
        pspan.utf8_text = text.substr(0u, clamped);
        PreparedParagraph pprep{};
        if (backend.shaper && prepareParagraph(ps, &pspan, 1u, backend.shaper,
                                               backend.shaper_user_data, pprep)) {
            ParagraphLayout play{};
            layoutParagraph(pprep, wrap_w, play);
            if (is_textarea && !play.lines.empty()) {
                const bool ends_nl = (text[clamped - 1u] == '\n');
                if (ends_nl) {
                    out_dx = 0.0f;
                    out_dy = play.lines.back().y + play.lines.back().height;
                    out_h = std::max(fsz, play.lines.back().height);
                } else {
                    const auto& last = play.lines.back();
                    out_dx = last.x + last.width;
                    out_dy = last.y;
                    out_h = std::max(fsz, last.height);
                }
            } else {
                float widest = 0.0f;
                for (const auto& ln : play.lines) widest = std::max(widest, ln.width);
                out_dx = (widest > 0.0f) ? widest : play.content_width;
                out_dy = 0.0f;
                out_h = std::max(fsz, lay.content_height);
            }
        } else {
            const float ratio = static_cast<float>(clamped) / static_cast<float>(text.size());
            out_dx = lay.content_width * ratio;
            out_dy = 0.0f;
            out_h = std::max(fsz, lay.content_height);
        }
    }

    if (cache_entry.byte_to_xy.size() >= 64u) {
        cache_entry.byte_to_xy.clear();
    }
    cache_entry.byte_to_xy.emplace(clamped, std::pair<float, float>{out_dx, out_dy});
    return true;
}

float widestLaidOutLine(const ParagraphLayout& lay) noexcept {
    float widest = 0.0f;
    for (const auto& ln : lay.lines) {
        widest = std::max(widest, ln.width);
    }
    return widest;
}

} // namespace

// ============================================================================
// shared_paint helpers
// ============================================================================

namespace shared_paint {

char asciiLower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

bool isAsciiSpace(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

std::string_view trimAscii(std::string_view sv) noexcept {
    while (!sv.empty() && isAsciiSpace(sv.front())) sv.remove_prefix(1u);
    while (!sv.empty() && isAsciiSpace(sv.back())) sv.remove_suffix(1u);
    return sv;
}

bool eqCI(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (size_t i = 0u; i < a.size(); ++i) {
        if (asciiLower(a[i]) != asciiLower(b[i])) return false;
    }
    return true;
}

uint16_t mapFontWeight(uint8_t fw) noexcept {
    switch (fw) {
        case DONG_FONT_WEIGHT_100:     return 100u;
        case DONG_FONT_WEIGHT_200:     return 200u;
        case DONG_FONT_WEIGHT_300:
        case DONG_FONT_WEIGHT_LIGHTER: return 300u;
        case DONG_FONT_WEIGHT_400:
        case DONG_FONT_WEIGHT_NORMAL:  return 400u;
        case DONG_FONT_WEIGHT_500:     return 500u;
        case DONG_FONT_WEIGHT_600:     return 600u;
        case DONG_FONT_WEIGHT_700:
        case DONG_FONT_WEIGHT_BOLD:
        case DONG_FONT_WEIGHT_BOLDER:  return 700u;
        case DONG_FONT_WEIGHT_800:     return 800u;
        case DONG_FONT_WEIGHT_900:     return 900u;
        default:                       return 400u;
    }
}

WhiteSpaceMode mapWhiteSpace(uint8_t ws) noexcept {
    switch (ws) {
        case DONG_WHITE_SPACE_NOWRAP:       return WhiteSpaceMode::Nowrap;
        case DONG_WHITE_SPACE_PRE:          return WhiteSpaceMode::Pre;
        case DONG_WHITE_SPACE_PRE_WRAP:     return WhiteSpaceMode::PreWrap;
        case DONG_WHITE_SPACE_PRE_LINE:     return WhiteSpaceMode::PreLine;
        case DONG_WHITE_SPACE_BREAK_SPACES: return WhiteSpaceMode::BreakSpaces;
        default:                            return WhiteSpaceMode::Normal;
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
        case DONG_TEXT_ALIGN_START:   return TextAlignMode::Start;
        case DONG_TEXT_ALIGN_END:     return TextAlignMode::End;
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

uint32_t premultiplyStyleColor(dom::StyleColor c) noexcept {
    return packRgba8Premul(c.r(), c.g(), c.b(), c.a());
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
    const float af = static_cast<float>(straight_rgba8 & 0xFFu) * std::clamp(opacity, 0.0f, 1.0f);
    const uint8_t a = static_cast<uint8_t>(std::clamp(std::lround(af), 0l, 255l));
    return packRgba8Premul(r, g, b, a);
}

void unpackPremulRgba8(uint32_t rgba8, float out[4]) noexcept {
    out[0] = static_cast<float>((rgba8 >> 24u) & 0xFFu) * kInv255;
    out[1] = static_cast<float>((rgba8 >> 16u) & 0xFFu) * kInv255;
    out[2] = static_cast<float>((rgba8 >> 8u) & 0xFFu) * kInv255;
    out[3] = static_cast<float>(rgba8 & 0xFFu) * kInv255;
}

void unpackStraightRgba8(uint32_t rgba8, float out[4]) noexcept {
    unpackPremulRgba8(rgba8, out);
}

std::string_view extractImageUrlPath(std::string_view raw) noexcept {
    raw = trimAscii(raw);
    if (raw.size() >= 5u && eqCI(raw.substr(0u, 4u), "url(") && raw.back() == ')') {
        raw = trimAscii(raw.substr(4u, raw.size() - 5u));
    }
    if (raw.size() >= 2u &&
        ((raw.front() == '"' && raw.back() == '"') ||
         (raw.front() == '\'' && raw.back() == '\''))) {
        raw = raw.substr(1u, raw.size() - 2u);
    }
    raw = trimAscii(raw);
    if (raw.size() >= 7u && eqCI(raw.substr(0u, 7u), "file://")) {
        raw.remove_prefix(7u);
    }
    if (const size_t q = raw.find_first_of("?#"); q != std::string_view::npos) {
        raw = raw.substr(0u, q);
    }
    return raw;
}

bool parseBgSizeTokens(std::string_view sz,
                       float box_w, float box_h,
                       float nat_w, float nat_h,
                       float& out_w, float& out_h) noexcept {
    sz = trimAscii(sz);
    if (sz.empty() || eqCI(sz, "auto")) {
        out_w = nat_w;
        out_h = nat_h;
        return true;
    }
    if (eqCI(sz, "cover") || eqCI(sz, "contain")) return false;
    auto parseOne = [](std::string_view tok, float basis, bool& is_auto, float& out_px) noexcept -> bool {
        tok = trimAscii(tok);
        if (tok.empty() || eqCI(tok, "auto")) {
            is_auto = true;
            out_px = 0.0f;
            return true;
        }
        is_auto = false;
        dom::CompactLength cl{};
        if (!dom::parseCompactLength(tok, &cl)) return false;
        if (cl.isPercent()) {
            out_px = std::max(1.0f, cl.value() * 0.01f * basis);
            return true;
        }
        if (cl.isPx() || cl.unit() == dom::LengthUnit::Unitless) {
            out_px = std::max(1.0f, cl.value());
            return true;
        }
        return false;
    };
    size_t sp = 0u;
    while (sp < sz.size() && !isAsciiSpace(sz[sp])) ++sp;
    const std::string_view t0 = sz.substr(0u, sp);
    const std::string_view t1 = (sp < sz.size()) ? trimAscii(sz.substr(sp)) : std::string_view("auto");
    bool a0 = false, a1 = false;
    float w = 0.0f, h = 0.0f;
    if (!parseOne(t0, box_w, a0, w) || !parseOne(t1, box_h, a1, h)) return false;
    const float aspect = (nat_w > 0.0f && nat_h > 0.0f) ? (nat_w / nat_h) : 1.0f;
    if (a0 && a1) {
        out_w = nat_w;
        out_h = nat_h;
    } else if (!a0 && a1) {
        out_w = w;
        out_h = std::max(1.0f, w / aspect);
    } else if (a0 && !a1) {
        out_h = h;
        out_w = std::max(1.0f, h * aspect);
    } else {
        out_w = w;
        out_h = h;
    }
    return true;
}

std::string formatListMarkerText(uint8_t list_style_type, int idx) {
    if (idx < 1) idx = 1;
    switch (list_style_type) {
        case DONG_LIST_STYLE_DECIMAL:
            return std::to_string(idx) + ".";
        case DONG_LIST_STYLE_LOWER_ALPHA:
        case DONG_LIST_STYLE_UPPER_ALPHA: {
            const char base = (list_style_type == DONG_LIST_STYLE_UPPER_ALPHA) ? 'A' : 'a';
            std::string s;
            int n = idx;
            while (n > 0) {
                --n;
                s.push_back(static_cast<char>(base + (n % 26)));
                n /= 26;
            }
            std::reverse(s.begin(), s.end());
            s.push_back('.');
            return s;
        }
        case DONG_LIST_STYLE_LOWER_ROMAN:
        case DONG_LIST_STYLE_UPPER_ROMAN: {
            static constexpr int kVals[] = {1000, 900, 500, 400, 100, 90, 50, 40, 10, 9, 5, 4, 1};
            static constexpr const char* kUp[] = {"M","CM","D","CD","C","XC","L","XL","X","IX","V","IV","I"};
            static constexpr const char* kLo[] = {"m","cm","d","cd","c","xc","l","xl","x","ix","v","iv","i"};
            const auto* tbl = (list_style_type == DONG_LIST_STYLE_UPPER_ROMAN) ? kUp : kLo;
            std::string s;
            int n = std::min(idx, 3999);
            for (int i = 0; i < 13 && n > 0; ++i) {
                while (n >= kVals[i]) {
                    s.append(tbl[i]);
                    n -= kVals[i];
                }
            }
            s.push_back('.');
            return s;
        }
        default:
            return {};
    }
}

std::string maskPasswordUtf8(std::string_view raw_utf8) {
    size_t cps = 0u;
    for (unsigned char b : raw_utf8) {
        if ((b & 0xC0u) != 0x80u) ++cps;
    }
    std::string masked;
    masked.reserve(cps * 3u);
    for (size_t i = 0u; i < cps; ++i) {
        masked.append("\xE2\x80\xA2"); // U+2022 bullet
    }
    return masked;
}

DongColorRgba8 resolveEffectiveTextColorRgba8(const dom::ComputedStyleCore& style) noexcept {
    if (!style.color.isTransparent() || style.hasDefaultRare()) {
        return style.color.rgba8;
    }
    const auto& rare = style.rare();
    if (rare.background_clip != dom::StyleRareData::kBgClipText) {
        return style.color.rgba8;
    }
    const std::vector<dom::GradientStopRecord>* stops = nullptr;
    if (!rare.gradient_stops.empty()) {
        stops = &rare.gradient_stops;
    } else if (!rare.extra_bg_gradients.empty() && !rare.extra_bg_gradients.front().stops.empty()) {
        stops = &rare.extra_bg_gradients.front().stops;
    }
    if (!stops || stops->empty()) {
        return style.color.rgba8;
    }
    const dom::StyleColor c0 = stops->front().color;
    const dom::StyleColor c1 = stops->back().color;
    return DONG_RGBA8(
        static_cast<uint8_t>((static_cast<uint32_t>(c0.r()) + c1.r()) / 2u),
        static_cast<uint8_t>((static_cast<uint32_t>(c0.g()) + c1.g()) / 2u),
        static_cast<uint8_t>((static_cast<uint32_t>(c0.b()) + c1.b()) / 2u),
        static_cast<uint8_t>(std::max<uint8_t>(c0.a(), c1.a())));
}

dom::StyleColor resolvePseudoStyleColor(const dong::core::DongViewV2& view_impl,
                                        DongNodeHandle elem_node,
                                        uint8_t pseudo_kind,
                                        DongPropertyId prop_id,
                                        dom::StyleColor fallback) {
    const auto& arena = view_impl.arena();
    if (!arena.isAlive(elem_node)) return fallback;

    dom::AncestorBloomFilter bloom{};
    for (DongNodeHandle anc = arena.parent(elem_node);
         arena.isAlive(anc);
         anc = arena.parent(anc)) {
        if (arena.nodeKind(anc) == DONG_NODE_ELEMENT) {
            bloom.addElement(arena, anc);
        }
    }

    const auto& ss = view_impl.stylesheet();
    std::vector<dom::MatchedRule> matched;
    ss.collectMatchingPseudoRules(arena, elem_node, pseudo_kind, bloom, matched,
                                  static_cast<float>(view_impl.viewportWidth()),
                                  static_cast<float>(view_impl.viewportHeight()));
    if (matched.empty()) return fallback;

    std::stable_sort(matched.begin(), matched.end(),
                     [](const dom::MatchedRule& a, const dom::MatchedRule& b) noexcept {
                         if (a.specificity != b.specificity) return a.specificity < b.specificity;
                         return a.source_order < b.source_order;
                     });

    const auto& rules = ss.rules();
    const auto& decls = ss.declarations();
    const std::string_view str_arena = ss.stringArena();
    bool found_normal = false;
    bool found_important = false;
    dom::StyleColor out = fallback;

    for (const dom::MatchedRule& mr : matched) {
        if (mr.rule_index >= rules.size()) continue;
        const dom::CSSRuleV2& rule = rules[mr.rule_index];
        const size_t end = std::min<size_t>(decls.size(),
                                            static_cast<size_t>(rule.decl_offset) + rule.decl_count);
        for (size_t di = rule.decl_offset; di < end; ++di) {
            const dom::CSSDeclaration& d = decls[di];
            if (d.prop_id != prop_id) continue;
            if (found_important && !d.isImportant()) continue;
            dom::StyleColor parsed{};
            bool ok = false;
            if (d.value_kind == dom::DeclValueKind::ColorRgba8) {
                parsed.rgba8 = d.v.rgba8;
                ok = true;
            } else if (d.value_kind == dom::DeclValueKind::RawString &&
                       d.raw_offset <= str_arena.size() &&
                       d.v.raw_len <= str_arena.size() - d.raw_offset) {
                ok = dom::parseColorRgba8(str_arena.substr(d.raw_offset, d.v.raw_len), &parsed);
            }
            if (ok) {
                out = parsed;
                if (d.isImportant()) found_important = true;
                else found_normal = true;
            }
        }
    }
    return (found_normal || found_important) ? out : fallback;
}

bool resolveBorderImageNineSlice(const dom::ComputedStyleCore& style,
                                 const dom::AtomTable& atoms,
                                 const LayoutBoxV2& box,
                                 uint32_t img_w,
                                 uint32_t img_h,
                                 std::string_view& out_url,
                                 DongNineSliceParamsV2& out_params) noexcept {
    out_url = {};
    out_params = {};
    if (style.hasDefaultRare()) return false;
    const auto& rare = style.rare();
    if (rare.border_image_source == DONG_ATOM_INVALID) return false;
    out_url = atoms.resolve(rare.border_image_source);
    if (out_url.empty()) return false;

    const float fw = (img_w > 0u) ? static_cast<float>(img_w) : 1.0f;
    const float fh = (img_h > 0u) ? static_cast<float>(img_h) : 1.0f;
    auto toSliceFrac = [](float raw, uint8_t is_pct, float dim) noexcept -> float {
        if (raw <= 0.0f) return 0.0f;
        if (is_pct != 0u) return std::clamp(raw * 0.01f, 0.0f, 0.5f);
        return std::clamp(raw / dim, 0.0f, 0.5f);
    };

    // Order in StyleRareData & DongNineSliceParamsV2: [0]=top, [1]=right, [2]=bottom, [3]=left.
    out_params.slice_uv[0] = toSliceFrac(rare.border_image_slice[0], rare.border_image_slice_pct[0], fh);
    out_params.slice_uv[1] = toSliceFrac(rare.border_image_slice[1], rare.border_image_slice_pct[1], fw);
    out_params.slice_uv[2] = toSliceFrac(rare.border_image_slice[2], rare.border_image_slice_pct[2], fh);
    out_params.slice_uv[3] = toSliceFrac(rare.border_image_slice[3], rare.border_image_slice_pct[3], fw);
    if (out_params.slice_uv[0] == 0.0f && out_params.slice_uv[1] == 0.0f &&
        out_params.slice_uv[2] == 0.0f && out_params.slice_uv[3] == 0.0f) {
        out_params.slice_uv[0] = out_params.slice_uv[1] =
            out_params.slice_uv[2] = out_params.slice_uv[3] = 0.25f;
    }

    for (int i = 0; i < 4; ++i) {
        const float bw = (box.border[i] > 0.0f) ? box.border[i] : style.borderWidthPx(i);
        const float dim = (i == 0 || i == 2) ? box.border_box.h : box.border_box.w;
        switch (rare.border_image_width_unit[i]) {
            case 0u: // multiple of border-width
                out_params.border_px[i] = (rare.border_image_width[i] > 0.0f)
                                              ? (bw * rare.border_image_width[i])
                                              : 0.0f;
                break;
            case 1u: // px
                out_params.border_px[i] = std::max(0.0f, rare.border_image_width[i]);
                break;
            case 2u: // %
                out_params.border_px[i] = std::max(0.0f, dim * rare.border_image_width[i] * 0.01f);
                break;
            case 3u: // auto -> intrinsic slice dimension
                out_params.border_px[i] = (rare.border_image_slice_pct[i] != 0u)
                                              ? (bw * rare.border_image_slice[i] * 0.01f)
                                              : std::max(0.0f, rare.border_image_slice[i]);
                break;
            default:
                out_params.border_px[i] = bw;
                break;
        }
    }
    return true;
}

} // namespace shared_paint

// ============================================================================
// SharedPaintFrontendV2
// ============================================================================

void SharedPaintFrontendV2::measureNode(const SharedPaintBackend& backend,
                                        SharedViewTextState& text_state,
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
    if (!out_width || !out_height) return;
    *out_width = 0.0f;
    *out_height = 0.0f;
    if (!view) return;

    const auto& arena = view->impl.arena();
    if (!arena.isAlive(node)) return;
    const DongNodeKind kind = arena.nodeKind(node);

    // 1) Replaced <img> element natural dimensions & aspect ratio.
    if (kind == DONG_NODE_ELEMENT) {
        const dom::ElementData* e = arena.getElement(node);
        if (e && e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Img)) {
            std::string_view src_v;
            float nat_w = 0.0f;
            float nat_h = 0.0f;
            if (backend.resolve_image &&
                arena.getAttr(node, static_cast<DongAtomId>(dom::BuiltinAtom::Src), &src_v) == DONG_RESULT_OK &&
                !src_v.empty()) {
                uint32_t img_id = 0u, iw = 0u, ih = 0u;
                UvRectV2 uv{};
                bool premul = false;
                if (backend.resolve_image(backend.user_data, src_v, img_id, uv, iw, ih, premul)) {
                    nat_w = static_cast<float>(iw);
                    nat_h = static_cast<float>(ih);
                }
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
    if (kind != DONG_NODE_TEXT || !backend.resolve_font || !backend.shaper) return;
    std::string_view text;
    if (arena.getText(node, &text) != DONG_RESULT_OK || text.empty()) return;

    const DongNodeHandle parent = arena.parent(node);
    const dom::ComputedStyleCore* pstyle =
        arena.isAlive(parent) ? view->impl.styleFor(parent) : nullptr;
    const dom::ComputedStyleCore default_st{};
    const dom::ComputedStyleCore& st = pstyle ? *pstyle : default_st;

    const float font_size = (st.font_size > 0.0f) ? st.font_size : 16.0f;
    const FontHandle fh = backend.resolve_font(backend.user_data, st, arena.atoms());
    if (fh == kInvalidFontHandle) return;

    const DongColorRgba8 text_rgba8 = shared_paint::resolveEffectiveTextColorRgba8(st);

    InlineSpanInput span{};
    span.style_run_id = node.index;
    span.utf8_text = text;
    span.font_handle = fh;
    span.color_rgba8 = text_rgba8;
    span.font_size = font_size;
    span.font_weight = shared_paint::mapFontWeight(st.font_weight);
    span.italic = (st.font_style == DONG_FONT_STYLE_ITALIC ||
                   st.font_style == DONG_FONT_STYLE_OBLIQUE);

    ParagraphStyle pcfg{};
    pcfg.white_space = shared_paint::mapWhiteSpace(st.white_space);
    pcfg.word_break = shared_paint::mapWordBreak(st.word_break);
    pcfg.text_align = shared_paint::mapTextAlign(st.text_align);
    pcfg.text_overflow = shared_paint::mapTextOverflow(st.text_overflow);
    pcfg.base_font_size_px = font_size;
    pcfg.fallback_font_handle = backend.default_font ? backend.default_font(backend.user_data) : fh;
    pcfg.ellipsis_color_rgba8 = text_rgba8;
    if (!st.hasDefaultRare()) {
        const auto& sr = st.rare();
        span.letter_spacing_px = sr.letter_spacing;
        span.word_spacing_px = sr.word_spacing;
        span.text_transform = shared_paint::mapTextTransform(sr.text_transform);
        span.vertical_align = shared_paint::mapVerticalAlign(sr.vertical_align);
        pcfg.overflow_wrap = shared_paint::mapOverflowWrap(sr.overflow_wrap);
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
    const IntrinsicWidths iw = text_state.text_cache.measureIntrinsic(
        content_hash, pcfg, spans, 1u, backend.shaper, backend.shaper_user_data);

    // Tight Flex shrink-to-fit: never inflate narrow text boxes to avail_w.
    float target_w = iw.max_content_width;
    if (!std::isnan(known_w)) {
        target_w = std::max(0.0f, known_w);
    } else if (w_kind == DONG_TAFFY_AVAILABLE_DEFINITE) {
        target_w = std::min(iw.max_content_width, std::max(0.0f, avail_w));
    } else if (w_kind == DONG_TAFFY_AVAILABLE_MIN_CONTENT) {
        target_w = iw.min_content_width;
    }

    const ParagraphLayout* lay = text_state.text_cache.getOrLayout(
        content_hash, target_w, pcfg, spans, 1u, backend.shaper, backend.shaper_user_data);
    if (!lay) return;

    text_state.text_hash_by_slot[node.index] = content_hash;
    if (!std::isnan(known_w) || w_kind != DONG_TAFFY_AVAILABLE_MIN_CONTENT ||
        text_state.text_avail_by_slot.find(node.index) == text_state.text_avail_by_slot.end()) {
        text_state.text_avail_by_slot[node.index] = target_w;
    }
    text_state.text_baseline_by_slot[node.index] =
        lay->lines.empty() ? lay->content_height : lay->lines[0].baseline_y;

    // Report widest laid-out line width rather than lay->content_width (which includes
    // text-align: center/right offsets and would otherwise inflate shrink-to-fit boxes).
    *out_width = !std::isnan(known_w) ? known_w : std::ceil(widestLaidOutLine(*lay));
    *out_height = !std::isnan(known_h) ? known_h : std::ceil(lay->content_height);
}

void SharedPaintFrontendV2::reconcileTextWidths(const SharedPaintBackend& backend,
                                                SharedViewTextState& text_state,
                                                DongView* view) {
    if (!view || text_state.text_hash_by_slot.empty()) return;
    std::vector<uint32_t> measured_slots;
    measured_slots.reserve(text_state.text_hash_by_slot.size());
    for (const auto& kv : text_state.text_hash_by_slot) {
        measured_slots.push_back(kv.first);
    }
    const float nan_f = std::numeric_limits<float>::quiet_NaN();
    for (uint32_t slot : measured_slots) {
        const DongNodeHandle h = view->impl.arena().handleBySlot(slot);
        const auto* ab = view->impl.absBoxFor(h);
        if (!ab || ab->w <= 0.0f) continue;
        const auto ait = text_state.text_avail_by_slot.find(slot);
        if (ait != text_state.text_avail_by_slot.end() && std::fabs(ait->second - ab->w) > 0.5f) {
            float dw = 0.0f, dh = 0.0f;
            measureNode(backend, text_state, view, h, ab->w, nan_f, ab->w, nan_f,
                        DONG_TAFFY_AVAILABLE_DEFINITE, DONG_TAFFY_AVAILABLE_MAX_CONTENT,
                        &dw, &dh);
        }
    }
}

float SharedPaintFrontendV2::lookupBaseline(const SharedViewTextState& text_state,
                                            DongNodeHandle node,
                                            float measured_h) noexcept {
    if (auto it = text_state.text_baseline_by_slot.find(node.index);
        it != text_state.text_baseline_by_slot.end()) {
        return it->second;
    }
    return measured_h;
}

bool SharedPaintFrontendV2::resolveImageMeta(const SharedPaintBackend& backend,
                                             const dong::core::DongViewV2& view_impl,
                                             DongNodeHandle node,
                                             const dom::ComputedStyleCore& style,
                                             ImageMetaV2& out_image) {
    if (!backend.resolve_image) return false;
    const auto& arena = view_impl.arena();
    const dom::ElementData* elem = arena.getElement(node);
    if (!elem) return false;

    std::string_view url_raw;
    bool is_img_elem = false;
    bool is_border_image = false;
    DongNineSliceParamsV2 ns_params{};

    if (elem->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Img)) {
        if (arena.getAttr(node, static_cast<DongAtomId>(dom::BuiltinAtom::Src), &url_raw) == DONG_RESULT_OK &&
            !url_raw.empty()) {
            is_img_elem = true;
        }
    } else if (elem->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Video)) {
        if (const DongAtomId pa = arena.atoms().find("poster");
            pa != DONG_ATOM_INVALID &&
            arena.getAttr(node, pa, &url_raw) == DONG_RESULT_OK && !url_raw.empty()) {
            is_img_elem = true;
        }
    }

    if (!is_img_elem && !style.hasDefaultRare() &&
        style.rare().border_image_source != DONG_ATOM_INVALID) {
        url_raw = arena.atoms().resolve(style.rare().border_image_source);
        if (!url_raw.empty()) {
            is_border_image = true;
        }
    }

    if (!is_img_elem && !is_border_image && !style.hasDefaultRare() &&
        style.rare().background_image != DONG_ATOM_INVALID) {
        url_raw = arena.atoms().resolve(style.rare().background_image);
    }
    if (url_raw.empty()) return false;

    uint32_t img_id = 0u, iw = 0u, ih = 0u;
    UvRectV2 uv{0.0f, 0.0f, 1.0f, 1.0f};
    bool premul = false;
    if (!backend.resolve_image(backend.user_data, url_raw, img_id, uv, iw, ih, premul) ||
        img_id == 0u) {
        return false;
    }

    out_image = {};
    out_image.image_id = img_id;
    out_image.uv = uv;
    out_image.texture_premul = premul;
    out_image.tint_premul_rgba8 = 0xFFFFFFFFu;

    const auto* ab = view_impl.absBoxFor(node);
    if (is_border_image) {
        LayoutBoxV2 lbox{};
        if (ab) {
            lbox.border_box = {ab->x, ab->y, ab->w, ab->h};
            for (int i = 0; i < 4; ++i) {
                lbox.padding[i] = ab->padding[i];
                lbox.border[i] = ab->border[i];
            }
        }
        std::string_view unused_url;
        if (shared_paint::resolveBorderImageNineSlice(style, arena.atoms(), lbox, iw, ih,
                                                      unused_url, ns_params)) {
            out_image.is_nine_slice = true;
            out_image.nine_slice = ns_params;
            if (backend.on_image_drawn) backend.on_image_drawn(backend.user_data);
            return true;
        }
    }

    if (ab && ab->w > 0.0f && ab->h > 0.0f && iw > 0u && ih > 0u) {
        enum class FitMode { Fill, Cover, Contain };
        FitMode mode = FitMode::Fill;
        bool handled_bg_tile = false;
        if (is_img_elem && !style.hasDefaultRare()) {
            const uint8_t fit = style.rare().object_fit;
            if (fit == DONG_OBJECT_FIT_COVER) mode = FitMode::Cover;
            else if (fit == DONG_OBJECT_FIT_CONTAIN || fit == DONG_OBJECT_FIT_SCALE_DOWN) {
                mode = FitMode::Contain;
            }
        } else if (!is_img_elem) {
            const auto& rare = style.rare();
            const std::string_view sz =
                (!style.hasDefaultRare() && rare.background_size != DONG_ATOM_INVALID)
                    ? arena.atoms().resolve(rare.background_size)
                    : std::string_view{};
            if (shared_paint::eqCI(shared_paint::trimAscii(sz), "cover")) {
                mode = FitMode::Cover;
            } else if (shared_paint::eqCI(shared_paint::trimAscii(sz), "contain")) {
                mode = FitMode::Contain;
            } else {
                float tw = static_cast<float>(iw);
                float th = static_cast<float>(ih);
                if (!sz.empty()) {
                    (void)shared_paint::parseBgSizeTokens(sz, ab->w, ab->h, tw, th, tw, th);
                }
                const uint8_t rep = style.hasDefaultRare() ? DONG_BG_REPEAT_REPEAT : rare.background_repeat;
                const bool rx = (rep == DONG_BG_REPEAT_REPEAT || rep == DONG_BG_REPEAT_REPEAT_X ||
                                 rep == DONG_BG_REPEAT_SPACE || rep == DONG_BG_REPEAT_ROUND);
                const bool ry = (rep == DONG_BG_REPEAT_REPEAT || rep == DONG_BG_REPEAT_REPEAT_Y ||
                                 rep == DONG_BG_REPEAT_SPACE || rep == DONG_BG_REPEAT_ROUND);
                const float pos_x_pct = style.hasDefaultRare() ? 0.0f : rare.background_pos_x;
                const float pos_y_pct = style.hasDefaultRare() ? 0.0f : rare.background_pos_y;
                const float ox = ab->x + (ab->w - tw) * (pos_x_pct * 0.01f);
                const float oy = ab->y + (ab->h - th) * (pos_y_pct * 0.01f);
                if (rx || ry) {
                    out_image.repeat_x = rx;
                    out_image.repeat_y = ry;
                    out_image.tile_w = std::max(1.0f, tw);
                    out_image.tile_h = std::max(1.0f, th);
                    out_image.tile_origin_x = ox;
                    out_image.tile_origin_y = oy;
                } else {
                    out_image.has_custom_rect = true;
                    out_image.custom_rect = {ox, oy, std::max(1.0f, tw), std::max(1.0f, th)};
                }
                handled_bg_tile = true;
            }
        }

        if (!handled_bg_tile) {
            const float box_aspect = ab->w / ab->h;
            const float img_aspect = static_cast<float>(iw) / static_cast<float>(ih);
            if (mode == FitMode::Cover && std::fabs(box_aspect - img_aspect) > 1e-3f) {
                const float u_span = uv.u1 - uv.u0;
                const float v_span = uv.v1 - uv.v0;
                if (img_aspect > box_aspect) {
                    const float trim = (1.0f - box_aspect / img_aspect) * 0.5f;
                    out_image.uv.u0 = uv.u0 + u_span * trim;
                    out_image.uv.u1 = uv.u1 - u_span * trim;
                } else {
                    const float trim = (1.0f - img_aspect / box_aspect) * 0.5f;
                    out_image.uv.v0 = uv.v0 + v_span * trim;
                    out_image.uv.v1 = uv.v1 - v_span * trim;
                }
            } else if (mode == FitMode::Contain && std::fabs(box_aspect - img_aspect) > 1e-3f) {
                const float dw = (img_aspect > box_aspect) ? ab->w : (ab->h * img_aspect);
                const float dh = (img_aspect > box_aspect) ? (ab->w / img_aspect) : ab->h;
                out_image.has_custom_rect = true;
                out_image.custom_rect = {
                    ab->x + (ab->w - dw) * 0.5f,
                    ab->y + (ab->h - dh) * 0.5f,
                    dw,
                    dh,
                };
            }
        }
    }

    if (backend.on_image_drawn) backend.on_image_drawn(backend.user_data);
    return true;
}

void SharedPaintFrontendV2::emitCanvasBackground(const dong::core::DongViewV2& view_impl,
                                                 uint32_t vp_w,
                                                 uint32_t vp_h,
                                                 DrawListEmitterV2& emitter,
                                                 bool stops_straight_alpha) {
    const auto& arena = view_impl.arena();
    const DongNodeHandle root = view_impl.rootHandle();
    if (!arena.isAlive(root)) return;

    auto findStyledCanvasSource = [&](DongNodeHandle n) -> const dom::ComputedStyleCore* {
        const dom::ComputedStyleCore* st = view_impl.styleFor(n);
        if (!st) return nullptr;
        const bool has_solid = !st->background_color.isTransparent();
        const bool has_grad = !st->hasDefaultRare() &&
                              (!st->rare().gradient_stops.empty() || !st->rare().extra_bg_gradients.empty());
        return (has_solid || has_grad) ? st : nullptr;
    };

    const dom::ComputedStyleCore* canvas_st = findStyledCanvasSource(root);
    if (!canvas_st) {
        for (DongNodeHandle c = arena.firstChild(root); arena.isAlive(c); c = arena.nextSibling(c)) {
            const dom::ElementData* e = arena.getElement(c);
            if (e && e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Body)) {
                const dom::ComputedStyleCore* body_st = findStyledCanvasSource(c);
                if (body_st) {
                    bool has_radius = false;
                    for (int ri = 0; ri < 4; ++ri) {
                        const float rv = body_st->isBorderRadiusPercent(ri)
                            ? body_st->borderRadiusPercent(ri)
                            : body_st->borderRadiusPx(ri);
                        if (rv > 0.0f) {
                            has_radius = true;
                            break;
                        }
                    }
                    if (!has_radius) canvas_st = body_st;
                }
                break;
            }
        }
    }
    if (!canvas_st) return;

    const RectF vp_rect{0.0f, 0.0f, static_cast<float>(vp_w), static_cast<float>(vp_h)};
    if (!canvas_st->background_color.isTransparent()) {
        emitter.emitRect(vp_rect, shared_paint::premultiplyStyleColor(canvas_st->background_color));
    }
    if (!canvas_st->hasDefaultRare()) {
        const auto& rare = canvas_st->rare();
        std::vector<DongGradientStopV2> stops;
        auto emitLayer = [&](dom::GradientKind kind, uint8_t repeating, float angle_deg,
                             float cx, float cy, float rx, float ry,
                             const std::vector<dom::GradientStopRecord>& raw_stops) {
            if (raw_stops.empty()) return;
            stops.clear();
            stops.reserve(raw_stops.size());
            for (const auto& s : raw_stops) {
                DongGradientStopV2 ds{};
                ds.pos = s.position;
                if (stops_straight_alpha) {
                    shared_paint::unpackStraightRgba8(s.color.rgba8, ds.color);
                } else {
                    shared_paint::unpackPremulRgba8(shared_paint::premultiplyStyleColor(s.color), ds.color);
                }
                stops.push_back(ds);
            }
            const uint8_t flags = static_cast<uint8_t>(
                (stops_straight_alpha ? kItemFlagGradStopStraight : 0u) |
                (repeating ? kItemFlagRepeating : 0u));
            switch (kind) {
                case dom::GradientKind::Radial:
                    emitter.emitRadialGradient(vp_rect, {}, cx, cy, rx, ry,
                                               stops.data(), static_cast<uint32_t>(stops.size()), flags);
                    break;
                case dom::GradientKind::Conic:
                    emitter.emitConicGradient(vp_rect, {}, angle_deg * (kPi / 180.0f), cx, cy,
                                              stops.data(), static_cast<uint32_t>(stops.size()), flags);
                    break;
                case dom::GradientKind::Linear:
                case dom::GradientKind::None:
                default:
                    emitter.emitLinearGradient(vp_rect, {}, angle_deg * (kPi / 180.0f),
                                               stops.data(), static_cast<uint32_t>(stops.size()), flags);
                    break;
            }
        };
        for (size_t gi = rare.extra_bg_gradients.size(); gi > 0u; --gi) {
            const auto& eg = rare.extra_bg_gradients[gi - 1u];
            emitLayer(eg.kind, eg.repeating, eg.angle_deg, eg.cx, eg.cy, eg.rx, eg.ry, eg.stops);
        }
        if (rare.gradient_kind != dom::GradientKind::None && !rare.gradient_stops.empty()) {
            emitLayer(rare.gradient_kind, rare.gradient_repeating, rare.gradient_angle_deg,
                      rare.gradient_cx, rare.gradient_cy, rare.gradient_rx, rare.gradient_ry,
                      rare.gradient_stops);
        }
    }
}

bool SharedPaintFrontendV2::emitTextRunWithShadows(const SharedPaintBackend& backend,
                                                   const dong::core::DongViewV2& view_impl,
                                                   const ParagraphLayout& layout,
                                                   const PositionedGlyphRun& run,
                                                   float origin_x,
                                                   float origin_y,
                                                   uint32_t& out_font_atlas_id,
                                                   std::vector<DongSlugGlyphInstanceV2>& out_instances) {
    out_font_atlas_id = 0u;
    if (!backend.emit_paragraph_run || run.glyph_count == 0u) return false;

    const size_t start = run.glyph_offset;
    const size_t end = std::min<size_t>(start + run.glyph_count, layout.positioned_glyphs.size());
    if (start >= end) return false;

    ParagraphLayout sub{};
    sub.positioned_glyphs.assign(
        layout.positioned_glyphs.begin() + static_cast<std::ptrdiff_t>(start),
        layout.positioned_glyphs.begin() + static_cast<std::ptrdiff_t>(end));
    PositionedGlyphRun sub_run = run;
    sub_run.glyph_offset = 0u;
    sub_run.glyph_count = static_cast<uint32_t>(sub.positioned_glyphs.size());
    sub.positioned_runs.push_back(sub_run);

    // Emit multi-layer blurred or crisp text-shadow halos behind foreground glyphs.
    if (run.style_run_id != 0u) {
        const auto& arena = view_impl.arena();
        const DongNodeHandle text_h = arena.handleBySlot(run.style_run_id);
        const DongNodeHandle parent_h = arena.isAlive(text_h) ? arena.parent(text_h) : DONG_NODE_HANDLE_INVALID;
        const dom::ComputedStyleCore* pst =
            arena.isAlive(parent_h) ? view_impl.styleFor(parent_h) : nullptr;
        if (pst && !pst->hasDefaultRare() && !pst->rare().text_shadows.empty()) {
            const auto& shadows = pst->rare().text_shadows;
            uint32_t dummy_atlas = 0u;
            for (size_t si = shadows.size(); si > 0u; --si) {
                const auto& ts = shadows[si - 1u];
                if (ts.color.isTransparent()) continue;
                if (ts.offset_x == 0.0f && ts.offset_y == 0.0f && ts.blur <= 0.0f) continue;

                ParagraphLayout shadow_sub = sub;
                if (ts.blur <= 0.5f) {
                    shadow_sub.positioned_runs[0].color_rgba8 = ts.color.rgba8;
                    (void)backend.emit_paragraph_run(
                        backend.user_data, shadow_sub, shadow_sub.positioned_runs[0],
                        origin_x + ts.offset_x, origin_y + ts.offset_y,
                        dummy_atlas, out_instances, false, true);
                } else {
                    const float sigma = std::clamp(ts.blur * 0.42f, 0.75f, 18.0f);
                    auto scaleAlpha = [&](float weight) noexcept -> uint32_t {
                        const uint8_t a = static_cast<uint8_t>(std::clamp(
                            std::lround(static_cast<float>(ts.color.a()) * weight), 1l, 255l));
                        return DONG_RGBA8(ts.color.r(), ts.color.g(), ts.color.b(), a);
                    };
                    // Outer halo ring (8 taps)
                    const float r_out = sigma * 1.15f;
                    shadow_sub.positioned_runs[0].color_rgba8 = scaleAlpha(0.11f);
                    for (int k = 0; k < 8; ++k) {
                        const float ang = static_cast<float>(k) * (kTwoPi / 8.0f);
                        (void)backend.emit_paragraph_run(
                            backend.user_data, shadow_sub, shadow_sub.positioned_runs[0],
                            origin_x + ts.offset_x + std::cos(ang) * r_out,
                            origin_y + ts.offset_y + std::sin(ang) * r_out,
                            dummy_atlas, out_instances, false, true);
                    }
                    // Inner halo ring (8 taps)
                    const float r_in = sigma * 0.52f;
                    shadow_sub.positioned_runs[0].color_rgba8 = scaleAlpha(0.16f);
                    for (int k = 0; k < 8; ++k) {
                        const float ang = (static_cast<float>(k) + 0.5f) * (kTwoPi / 8.0f);
                        (void)backend.emit_paragraph_run(
                            backend.user_data, shadow_sub, shadow_sub.positioned_runs[0],
                            origin_x + ts.offset_x + std::cos(ang) * r_in,
                            origin_y + ts.offset_y + std::sin(ang) * r_in,
                            dummy_atlas, out_instances, false, true);
                    }
                    // Core tap
                    shadow_sub.positioned_runs[0].color_rgba8 = scaleAlpha(0.24f);
                    (void)backend.emit_paragraph_run(
                        backend.user_data, shadow_sub, shadow_sub.positioned_runs[0],
                        origin_x + ts.offset_x, origin_y + ts.offset_y,
                        dummy_atlas, out_instances, false, true);
                }
            }
        }
    }

    (void)backend.emit_paragraph_run(
        backend.user_data, sub, sub.positioned_runs[0],
        origin_x, origin_y, out_font_atlas_id, out_instances, true, false);
    return !out_instances.empty() && out_font_atlas_id != 0u;
}

void SharedPaintFrontendV2::emitTextDecorations(const dong::core::DongViewV2& view_impl,
                                                DongNodeHandle text_node,
                                                const ParagraphLayout& layout,
                                                float origin_x,
                                                float origin_y,
                                                DrawListEmitterV2& emitter) {
    const auto& arena = view_impl.arena();
    if (!arena.isAlive(text_node)) return;
    const DongNodeHandle parent_h = arena.parent(text_node);
    const dom::ComputedStyleCore* pst = arena.isAlive(parent_h) ? view_impl.styleFor(parent_h) : nullptr;
    if (!pst || pst->text_decoration == DONG_TEXT_DECO_NONE) return;
    const DongColorRgba8 eff_rgba8 = shared_paint::resolveEffectiveTextColorRgba8(*pst);
    if (DONG_RGBA8_A(eff_rgba8) == 0u) return;

    const float fsz = pst->font_size > 0.0f ? pst->font_size : 16.0f;
    const float thick = std::max(1.0f, std::round(fsz * 0.075f));
    const uint32_t col = shared_paint::premulColor(eff_rgba8);
    for (const auto& ln : layout.lines) {
        if (ln.width <= 0.5f) continue;
        const float lx = origin_x + ln.x;
        const float base_y = origin_y + ln.baseline_y;
        if (pst->text_decoration & DONG_TEXT_DECO_UNDERLINE) {
            emitter.emitRect({lx, base_y + std::max(1.5f, fsz * 0.12f), ln.width, thick}, col);
        }
        if (pst->text_decoration & DONG_TEXT_DECO_LINE_THROUGH) {
            emitter.emitRect({lx, base_y - fsz * 0.30f, ln.width, thick}, col);
        }
        if (pst->text_decoration & DONG_TEXT_DECO_OVERLINE) {
            emitter.emitRect({lx, origin_y + ln.y + 1.0f, ln.width, thick}, col);
        }
    }
}

void SharedPaintFrontendV2::emitElementExtras(const SharedPaintBackend& backend,
                                              SharedViewTextState& text_state,
                                              const dong::core::DongViewV2& view_impl,
                                              DongNodeHandle elem_node,
                                              const dom::ElementData& elem,
                                              const dom::ComputedStyleCore& style,
                                              const LayoutBoxV2& box,
                                              RectF shifted_bounds,
                                              DrawListEmitterV2& emitter) {
    using B = dom::BuiltinAtom;
    const auto& arena = view_impl.arena();
    std::vector<DongSlugGlyphInstanceV2> glyph_scratch;

    // 1. List item markers (<li> / display: list-item), including <ol> decimal/alpha/roman & ::marker color.
    if (style.display == DONG_DISPLAY_LIST_ITEM && !style.hasDefaultRare() &&
        style.rare().list_style_type != DONG_LIST_STYLE_NONE) {
        const dom::StyleColor marker_style_col = shared_paint::resolvePseudoStyleColor(
            view_impl, elem_node, DONG_PSEUDO_MARKER, DONG_PROP_COLOR, style.color);
        if (!marker_style_col.isTransparent()) {
            const uint8_t lst = style.rare().list_style_type;
            const bool inside = (style.rare().list_style_position == DONG_LIST_STYLE_INSIDE);
            const float fsz = style.font_size > 0.0f ? style.font_size : 16.0f;
            const uint32_t mcol = shared_paint::premultiplyStyleColor(marker_style_col);
            const float top_y = shifted_bounds.y + box.border[0] + box.padding[0];
            const float cy = top_y + fsz * 0.58f;
            const float anchor_x = inside
                ? (shifted_bounds.x + box.border[3] + box.padding[3] + 6.0f)
                : (shifted_bounds.x - std::max(12.0f, fsz * 0.75f));

            if (lst == DONG_LIST_STYLE_DISC || lst == DONG_LIST_STYLE_CIRCLE) {
                const float r = std::max(2.2f, fsz * 0.16f);
                emitter.emitRoundedRect({anchor_x - r, cy - r, r * 2.0f, r * 2.0f},
                                        mcol, {r, r, r, r},
                                        lst == DONG_LIST_STYLE_CIRCLE ? 1.2f : 0.0f);
            } else if (lst == DONG_LIST_STYLE_SQUARE) {
                const float sz = std::max(4.4f, fsz * 0.30f);
                emitter.emitRect({anchor_x - sz * 0.5f, cy - sz * 0.5f, sz, sz}, mcol);
            } else {
                int item_idx = 1;
                const DongNodeHandle parent_h = arena.parent(elem_node);
                if (arena.isAlive(parent_h)) {
                    bool reversed = false;
                    std::string_view rev_v;
                    if (arena.getAttr(parent_h, static_cast<DongAtomId>(B::Reversed), &rev_v) == DONG_RESULT_OK) {
                        reversed = true;
                    }
                    int start_val = 1;
                    bool has_start = false;
                    std::string_view start_v;
                    if (arena.getAttr(parent_h, static_cast<DongAtomId>(B::Start), &start_v) == DONG_RESULT_OK) {
                        start_val = std::atoi(std::string(start_v).c_str());
                        has_start = true;
                    }
                    int total_items = 0;
                    int pos_before = 0;
                    bool seen_self = false;
                    for (DongNodeHandle s = arena.firstChild(parent_h); arena.isAlive(s); s = arena.nextSibling(s)) {
                        if (s.index == elem_node.index) seen_self = true;
                        const dom::ElementData* se = arena.getElement(s);
                        const dom::ComputedStyleCore* ss = se ? view_impl.styleFor(s) : nullptr;
                        if (ss && ss->display == DONG_DISPLAY_LIST_ITEM) {
                            if (!seen_self) ++pos_before;
                            ++total_items;
                        }
                    }
                    if (reversed) {
                        const int base = has_start ? start_val : total_items;
                        item_idx = base - pos_before;
                    } else {
                        item_idx = (has_start ? start_val : 1) + pos_before;
                    }
                }
                const std::string marker = shared_paint::formatListMarkerText(lst, item_idx);
                if (!marker.empty() && backend.resolve_font && backend.shaper) {
                    const FontHandle fh = backend.resolve_font(backend.user_data, style, arena.atoms());
                    if (fh != kInvalidFontHandle) {
                        InlineSpanInput span{};
                        span.utf8_text = marker;
                        span.font_handle = fh;
                        span.color_rgba8 = marker_style_col.rgba8;
                        span.font_size = fsz;
                        ParagraphStyle ps{};
                        ps.base_font_size_px = fsz;
                        ps.fallback_font_handle = backend.default_font ? backend.default_font(backend.user_data) : fh;
                        ps.white_space = WhiteSpaceMode::Nowrap;
                        PreparedParagraph prep{};
                        if (prepareParagraph(ps, &span, 1u, backend.shaper, backend.shaper_user_data, prep)) {
                            ParagraphLayout lay{};
                            layoutParagraph(prep, 200.0f, lay);
                            const float mw = widestLaidOutLine(lay);
                            const float mx = inside
                                ? (shifted_bounds.x + box.border[3] + box.padding[3])
                                : (shifted_bounds.x - mw - 6.0f);
                            emitGlyphRunFromBackend(backend, lay, mx, top_y, emitter, glyph_scratch);
                        }
                    }
                }
            }
        }
    }

    // 1b. <summary> disclosure indicator (▸ when closed, ▾ when parent <details> is open).
    if (elem.tag == static_cast<DongAtomId>(B::Summary)) {
        const dom::StyleColor marker_style_col = shared_paint::resolvePseudoStyleColor(
            view_impl, elem_node, DONG_PSEUDO_MARKER, DONG_PROP_COLOR, style.color);
        if (!marker_style_col.isTransparent()) {
            bool det_open = false;
            const DongNodeHandle parent_h = arena.parent(elem_node);
            if (const dom::ElementData* pe = arena.getElement(parent_h);
                pe && pe->tag == static_cast<DongAtomId>(B::Details)) {
                det_open = (pe->state_flags & dom::kElemStateOpen) != 0u;
            }
            const uint32_t tri_col = shared_paint::premultiplyStyleColor(marker_style_col);
            const float style_pad_l = style.padding[3].isPx() ? style.padding[3].value() : 0.0f;
            const float gx = shifted_bounds.x + box.border[3] + style_pad_l + 3.0f;
            const float gy = shifted_bounds.y + box.border[0] + box.padding[0] +
                             std::max(0.0f, (style.font_size > 0.0f ? style.font_size : 16.0f) * 0.55f - 4.0f);
            if (det_open) {
                // Downward triangle ▾
                emitter.emitRect({gx, gy + 1.0f, 9.0f, 1.8f}, tri_col);
                emitter.emitRect({gx + 1.5f, gy + 2.8f, 6.0f, 1.8f}, tri_col);
                emitter.emitRect({gx + 3.0f, gy + 4.6f, 3.0f, 1.8f}, tri_col);
                emitter.emitRect({gx + 4.0f, gy + 6.4f, 1.0f, 1.2f}, tri_col);
            } else {
                // Rightward triangle ▸
                emitter.emitRect({gx + 1.0f, gy, 1.8f, 9.0f}, tri_col);
                emitter.emitRect({gx + 2.8f, gy + 1.5f, 1.8f, 6.0f}, tri_col);
                emitter.emitRect({gx + 4.6f, gy + 3.0f, 1.8f, 3.0f}, tri_col);
                emitter.emitRect({gx + 6.4f, gy + 4.0f, 1.2f, 1.0f}, tri_col);
            }
        }
    }

    const bool is_input = (elem.tag == static_cast<DongAtomId>(B::Input));
    const bool is_ta = (elem.tag == static_cast<DongAtomId>(B::Textarea));
    const bool is_select = (elem.tag == static_cast<DongAtomId>(B::Select));
    if (!is_input && !is_ta && !is_select) return;

    if (is_input) {
        std::string_view itype;
        (void)arena.getAttr(elem_node, static_cast<DongAtomId>(B::Type), &itype);
        itype = shared_paint::trimAscii(itype);
        if (shared_paint::eqCI(itype, "checkbox") || shared_paint::eqCI(itype, "radio")) {
            if ((elem.state_flags & dom::kElemStateChecked) != 0u) {
                const float inset = std::max(3.0f, std::min(shifted_bounds.w, shifted_bounds.h) * 0.22f);
                const RectF inner{
                    shifted_bounds.x + inset, shifted_bounds.y + inset,
                    std::max(1.0f, shifted_bounds.w - inset * 2.0f),
                    std::max(1.0f, shifted_bounds.h - inset * 2.0f),
                };
                const float r = shared_paint::eqCI(itype, "radio") ? (inner.w * 0.5f) : 2.0f;
                const uint32_t fill = shared_paint::premultiplyStyleColor(
                    style.color.isTransparent() ? dom::StyleColor::fromRgba(0x1E, 0x88, 0xE5, 0xFF) : style.color);
                emitter.emitRoundedRect(inner, fill, {r, r, r, r});
            }
            return;
        }
        if (shared_paint::eqCI(itype, "hidden")) return;
    }

    const float pad_l = box.border[3] + box.padding[3];
    const float pad_t = box.border[0] + box.padding[0];
    const float pad_r = box.border[1] + box.padding[1];
    const float pad_b = box.border[2] + box.padding[2];
    const RectF content_rect{
        shifted_bounds.x + pad_l,
        shifted_bounds.y + pad_t,
        std::max(1.0f, shifted_bounds.w - pad_l - pad_r),
        std::max(1.0f, shifted_bounds.h - pad_t - pad_b),
    };

    std::string raw_value;
    std::string display_text;
    bool is_placeholder = false;
    bool is_password = false;

    if (is_select) {
        std::vector<dong::core::DongViewV2::SelectOptionItem> opts;
        view_impl.collectSelectOptions(elem_node, opts);
        const int32_t sel_idx = view_impl.selectSelectedIndex(elem_node);
        if (sel_idx >= 0 && static_cast<size_t>(sel_idx) < opts.size()) {
            display_text = opts[static_cast<size_t>(sel_idx)].label;
        }
    } else {
        std::string_view val_v;
        if (arena.getAttr(elem_node, static_cast<DongAtomId>(B::Value), &val_v) == DONG_RESULT_OK &&
            !val_v.empty()) {
            raw_value.assign(val_v);
        } else if (is_ta) {
            raw_value = view_impl.collectTextContent(elem_node);
        }
        if (raw_value.empty()) {
            std::string_view ph_v;
            if (arena.getAttr(elem_node, static_cast<DongAtomId>(B::Placeholder), &ph_v) == DONG_RESULT_OK &&
                !ph_v.empty()) {
                display_text.assign(ph_v);
                is_placeholder = true;
            }
        } else if (is_input) {
            std::string_view itype;
            (void)arena.getAttr(elem_node, static_cast<DongAtomId>(B::Type), &itype);
            if (shared_paint::eqCI(shared_paint::trimAscii(itype), "password")) {
                is_password = true;
                display_text = shared_paint::maskPasswordUtf8(raw_value);
            } else {
                display_text = raw_value;
            }
        } else {
            display_text = raw_value;
        }
    }

    const bool show_caret =
        (is_input || is_ta) &&
        (elem.state_flags & dom::kElemStateFocus) != 0u &&
        (elem.state_flags & (dom::kElemStateDisabled | dom::kElemStateReadonly)) == 0u;
    if (display_text.empty() && !show_caret && !is_select) return;

    const float fsz = style.font_size > 0.0f ? style.font_size : 14.0f;
    dom::StyleColor text_col = style.color;
    if (is_placeholder) {
        const uint8_t def_a = static_cast<uint8_t>(std::max<int>(90, static_cast<int>(text_col.a()) / 2));
        const dom::StyleColor default_ph = dom::StyleColor::fromRgba(text_col.r(), text_col.g(), text_col.b(), def_a);
        text_col = shared_paint::resolvePseudoStyleColor(
            view_impl, elem_node, DONG_PSEUDO_PLACEHOLDER, DONG_PROP_COLOR, default_ph);
    }
    const uint32_t premul_col = shared_paint::premultiplyStyleColor(text_col);

    // Map raw UTF-8 byte offset -> masked UTF-8 byte offset for password inputs.
    auto mapByteOffset = [&](size_t raw_idx) -> size_t {
        if (!is_password) return std::min(raw_idx, display_text.size());
        const size_t clamped = std::min(raw_idx, raw_value.size());
        size_t cps = 0u;
        for (size_t i = 0u; i < clamped; ++i) {
            if ((static_cast<uint8_t>(raw_value[i]) & 0xC0u) != 0x80u) ++cps;
        }
        return std::min(cps * 3u, display_text.size());
    };

    emitter.pushClipRect(content_rect);
    float caret_x = content_rect.x;
    float caret_y = content_rect.y + std::max(0.0f, (content_rect.h - fsz * 1.15f) * 0.5f);
    float caret_h = std::min(content_rect.h, fsz * 1.15f);

    if (!display_text.empty() && backend.resolve_font && backend.shaper) {
        const FontHandle fh = backend.resolve_font(backend.user_data, style, arena.atoms());
        if (fh != kInvalidFontHandle) {
            InlineSpanInput sp{};
            sp.utf8_text = display_text;
            sp.font_handle = fh;
            sp.color_rgba8 = text_col.rgba8;
            sp.font_size = fsz;

            ParagraphStyle ps{};
            ps.base_font_size_px = fsz;
            ps.fallback_font_handle = backend.default_font ? backend.default_font(backend.user_data) : fh;
            ps.white_space = is_ta ? WhiteSpaceMode::PreWrap : WhiteSpaceMode::Nowrap;
            ps.text_align = shared_paint::mapTextAlign(style.text_align);
            ps.ellipsis_color_rgba8 = text_col.rgba8;

            PreparedParagraph prep{};
            if (prepareParagraph(ps, &sp, 1u, backend.shaper, backend.shaper_user_data, prep)) {
                const float wrap_w = is_ta ? content_rect.w : 100000.0f;
                ParagraphLayout lay{};
                layoutParagraph(prep, wrap_w, lay);

                const float tx = content_rect.x;
                const float ty = is_ta
                    ? content_rect.y
                    : (content_rect.y + std::max(0.0f, (content_rect.h - lay.content_height) * 0.5f));

                // Refresh per-node cached prefix metrics only when text/font/wrap width change.
                const uint64_t text_hash = fnv1aHashBytes(display_text);
                ControlPrefixCacheEntry& pcache = text_state.prefix_cache_by_slot[elem_node.index];
                if (pcache.text_hash != text_hash || pcache.font_handle != fh ||
                    std::fabs(pcache.font_size - fsz) > 0.01f ||
                    std::fabs(pcache.wrap_width - wrap_w) > 0.5f ||
                    pcache.is_textarea != is_ta) {
                    pcache.text_hash = text_hash;
                    pcache.font_handle = fh;
                    pcache.font_size = fsz;
                    pcache.wrap_width = wrap_w;
                    pcache.is_textarea = is_ta;
                    pcache.byte_to_xy.clear();
                }

                size_t raw_caret = raw_value.size();
                size_t raw_anchor = raw_value.size();
                const bool has_focus_sel =
                    show_caret && !is_placeholder &&
                    view_impl.focusedTextSelection(elem_node, raw_caret, raw_anchor);

                if (has_focus_sel && raw_caret != raw_anchor) {
                    const size_t lo = mapByteOffset(std::min(raw_caret, raw_anchor));
                    const size_t hi = mapByteOffset(std::max(raw_caret, raw_anchor));
                    float dx0 = 0.0f, dy0 = 0.0f, h0 = fsz;
                    float dx1 = 0.0f, dy1 = 0.0f, h1 = fsz;
                    computeLineCaretOffset(lay, display_text, lo, is_ta, ps, sp, backend, wrap_w, pcache, dx0, dy0, h0);
                    computeLineCaretOffset(lay, display_text, hi, is_ta, ps, sp, backend, wrap_w, pcache, dx1, dy1, h1);

                    const dom::StyleColor sel_bg = shared_paint::resolvePseudoStyleColor(
                        view_impl, elem_node, DONG_PSEUDO_SELECTION, DONG_PROP_BACKGROUND_COLOR,
                        dom::StyleColor::fromRgba(0x33, 0x90, 0xFF, 0x5C));
                    const uint32_t sel_premul = shared_paint::premultiplyStyleColor(sel_bg);

                    if (!is_ta || std::fabs(dy0 - dy1) <= 0.5f) {
                        const float x0 = tx + std::min(dx0, dx1);
                        const float x1 = tx + std::max(dx0, dx1);
                        if (x1 > x0 + 0.5f) {
                            const float sh = std::min(content_rect.h, std::max(fsz, h0));
                            emitter.emitRect({x0, ty + dy0, x1 - x0, sh}, sel_premul);
                        }
                    } else {
                        for (const auto& ln : lay.lines) {
                            if (ln.y + 0.5f < dy0) continue;
                            if (ln.y - 0.5f > dy1) break;
                            const float lx0 = (std::fabs(ln.y - dy0) <= 0.5f) ? (tx + dx0) : (tx + ln.x);
                            const float lx1 = (std::fabs(ln.y - dy1) <= 0.5f) ? (tx + dx1) : (tx + ln.x + ln.width);
                            if (lx1 > lx0 + 0.5f) {
                                emitter.emitRect({lx0, ty + ln.y, lx1 - lx0, std::max(fsz, ln.height)}, sel_premul);
                            }
                        }
                    }
                }

                emitGlyphRunFromBackend(backend, lay, tx, ty, emitter, glyph_scratch);

                if (!is_placeholder) {
                    if (has_focus_sel) {
                        const size_t mapped_caret = mapByteOffset(raw_caret);
                        float cdx = 0.0f, cdy = 0.0f, ch = fsz;
                        computeLineCaretOffset(lay, display_text, mapped_caret, is_ta, ps, sp, backend, wrap_w,
                                               pcache, cdx, cdy, ch);
                        caret_x = tx + cdx + 1.0f;
                        caret_y = ty + cdy;
                        caret_h = std::min(content_rect.h, std::max(fsz, ch));
                    } else if (is_ta && !lay.lines.empty()) {
                        const auto& last = lay.lines.back();
                        caret_x = tx + last.x + last.width + 1.0f;
                        caret_y = ty + last.y;
                        caret_h = std::max(fsz, last.height);
                    } else {
                        caret_x = tx + widestLaidOutLine(lay) + 1.0f;
                        caret_y = ty;
                        caret_h = std::min(content_rect.h, std::max(fsz, lay.content_height));
                    }
                }
            }
        }
    }

    if (show_caret) {
        const float cx = std::min(caret_x, content_rect.x + std::max(0.0f, content_rect.w - 2.0f));
        emitter.emitRect({cx, caret_y, 1.5f, std::max(8.0f, caret_h)},
                         shared_paint::premultiplyStyleColor(style.color));
    }
    if (is_select) {
        const float ax = shifted_bounds.x + shifted_bounds.w - std::max(14.0f, pad_r + 6.0f);
        const float ay = shifted_bounds.y + shifted_bounds.h * 0.5f - 2.0f;
        emitter.emitRect({ax, ay, 8.0f, 1.5f}, premul_col);
        emitter.emitRect({ax + 1.5f, ay + 2.0f, 5.0f, 1.5f}, premul_col);
        emitter.emitRect({ax + 3.0f, ay + 4.0f, 2.0f, 1.5f}, premul_col);
    }
    emitter.popClip();
}

void SharedPaintFrontendV2::emitTopLayerSelectPopup(const SharedPaintBackend& backend,
                                                    const dong::core::DongViewV2& view_impl,
                                                    DrawListEmitterV2& emitter) {
    const auto& arena = view_impl.arena();
    const DongNodeHandle open_sel = view_impl.openSelect();
    if (!arena.isAlive(open_sel)) return;

    dong::core::DongViewV2::SelectPopupRect pr{};
    if (!view_impl.selectPopupRect(open_sel, pr)) return;

    struct PopupRow {
        std::string label;
        bool is_group_header = false;
        bool disabled = false;
        int32_t option_index = -1;
    };

    std::vector<PopupRow> rows;
    int32_t opt_cursor = 0;
    const DongAtomId opt_tag = static_cast<DongAtomId>(dom::BuiltinAtom::Option);
    const DongAtomId grp_tag = static_cast<DongAtomId>(dom::BuiltinAtom::Optgroup);
    const DongAtomId lbl_attr = arena.atoms().find("label");
    const DongAtomId dis_attr = static_cast<DongAtomId>(dom::BuiltinAtom::Disabled);

    auto collectRows = [&](auto& self_fn, DongNodeHandle parent, bool grp_disabled) -> void {
        for (DongNodeHandle c = arena.firstChild(parent); arena.isAlive(c); c = arena.nextSibling(c)) {
            const dom::ElementData* ce = arena.getElement(c);
            if (!ce) continue;
            if (ce->tag == grp_tag) {
                std::string_view dv;
                const bool gdis = grp_disabled || (arena.getAttr(c, dis_attr, &dv) == DONG_RESULT_OK);
                if (lbl_attr != DONG_ATOM_INVALID) {
                    std::string_view glbl;
                    if (arena.getAttr(c, lbl_attr, &glbl) == DONG_RESULT_OK && !glbl.empty()) {
                        PopupRow hdr{};
                        hdr.label.assign(glbl);
                        hdr.is_group_header = true;
                        hdr.disabled = true;
                        rows.push_back(std::move(hdr));
                    }
                }
                self_fn(self_fn, c, gdis);
            } else if (ce->tag == opt_tag) {
                PopupRow item{};
                item.label = view_impl.collectTextContent(c);
                std::string_view dv;
                item.disabled = grp_disabled || (arena.getAttr(c, dis_attr, &dv) == DONG_RESULT_OK);
                item.option_index = opt_cursor++;
                rows.push_back(std::move(item));
            }
        }
    };
    collectRows(collectRows, open_sel, false);
    if (rows.empty()) return;

    const int32_t hi_idx = view_impl.selectHighlightIndex();
    const int32_t sel_idx = view_impl.selectSelectedIndex(open_sel);
    constexpr size_t kMaxVisible = 10u;
    const bool has_scrollbar = rows.size() > kMaxVisible;
    const size_t vis_rows = std::min<size_t>(rows.size(), kMaxVisible);
    const float card_h = std::max(pr.h, 8.0f + static_cast<float>(vis_rows) * pr.item_h);

    const RectF card{pr.x, pr.y, pr.w, card_h};
    const CornerRadiiV2 rad{6.0f, 6.0f, 6.0f, 6.0f};

    emitter.emitShadow(card, shared_paint::premultiplyStyleColor(dom::StyleColor::fromRgba(0, 0, 0, 72)),
                       rad, 12.0f, 0.0f, 0.0f, 4.0f, false);
    emitter.emitRoundedRect(card, shared_paint::premultiplyStyleColor(dom::StyleColor::white()), rad, 0.0f);
    emitter.emitRoundedRect(card, shared_paint::premultiplyStyleColor(dom::StyleColor::fromRgba(0xB8, 0xC2, 0xCC, 0xFF)),
                            rad, 1.0f);

    const dom::ComputedStyleCore* sst = view_impl.styleFor(open_sel);
    const float fsz = (sst && sst->font_size > 0.0f) ? sst->font_size : 14.0f;
    FontHandle fh = kInvalidFontHandle;
    if (backend.resolve_font && sst) fh = backend.resolve_font(backend.user_data, *sst, arena.atoms());
    else if (backend.default_font) fh = backend.default_font(backend.user_data);

    // Honor wheel scroll offset when scrolled, otherwise keep highlighted option visible.
    size_t scroll_row = 0u;
    if (has_scrollbar) {
        const float scroll_y = view_impl.selectPopupScrollY();
        if (scroll_y > 0.0f && pr.item_h > 0.0f) {
            const size_t max_scroll = rows.size() - kMaxVisible;
            scroll_row = std::min(max_scroll, static_cast<size_t>(std::floor(scroll_y / pr.item_h + 0.5f)));
        } else if (hi_idx >= 0) {
            for (size_t ri = 0u; ri < rows.size(); ++ri) {
                if (rows[ri].option_index == hi_idx) {
                    if (ri >= kMaxVisible) scroll_row = ri - kMaxVisible + 1u;
                    break;
                }
            }
        }
    }

    const float content_right_pad = has_scrollbar ? 10.0f : 3.0f;
    std::vector<DongSlugGlyphInstanceV2> glyph_scratch;

    emitter.pushClipRoundedRect(card, rad);
    for (size_t vi = 0u; vi < vis_rows; ++vi) {
        const size_t ri = scroll_row + vi;
        if (ri >= rows.size()) break;
        const PopupRow& row = rows[ri];
        const float iy = pr.y + 4.0f + static_cast<float>(vi) * pr.item_h;
        const bool is_hi = (!row.is_group_header && row.option_index == hi_idx);
        const bool is_sel = (!row.is_group_header && row.option_index == sel_idx);
        const RectF row_r{pr.x + 3.0f, iy, std::max(1.0f, pr.w - 3.0f - content_right_pad), pr.item_h};

        if (is_hi) {
            emitter.emitRoundedRect(row_r,
                                    shared_paint::premultiplyStyleColor(dom::StyleColor::fromRgba(0x21, 0x96, 0xF3, 0xFF)),
                                    {4.0f, 4.0f, 4.0f, 4.0f}, 0.0f);
        } else if (is_sel) {
            emitter.emitRoundedRect(row_r,
                                    shared_paint::premultiplyStyleColor(dom::StyleColor::fromRgba(0xE3, 0xF2, 0xFD, 0xFF)),
                                    {4.0f, 4.0f, 4.0f, 4.0f}, 0.0f);
        }

        if (!row.label.empty() && fh != kInvalidFontHandle && backend.shaper) {
            const dom::StyleColor tcol = row.is_group_header
                ? dom::StyleColor::fromRgba(0x60, 0x6D, 0x7A, 0xFF)
                : (row.disabled
                       ? dom::StyleColor::fromRgba(0x9E, 0x9E, 0x9E, 0xFF)
                       : (is_hi ? dom::StyleColor::white() : dom::StyleColor::fromRgba(0x18, 0x1C, 0x24, 0xFF)));
            InlineSpanInput span{};
            span.utf8_text = row.label;
            span.font_handle = fh;
            span.color_rgba8 = tcol.rgba8;
            span.font_size = row.is_group_header ? std::max(10.0f, fsz * 0.86f) : fsz;
            span.font_weight = row.is_group_header ? 700u : 400u;
            ParagraphStyle ps{};
            ps.base_font_size_px = span.font_size;
            ps.fallback_font_handle = backend.default_font ? backend.default_font(backend.user_data) : fh;
            ps.white_space = WhiteSpaceMode::Nowrap;
            ps.ellipsis_color_rgba8 = tcol.rgba8;
            PreparedParagraph prep{};
            if (prepareParagraph(ps, &span, 1u, backend.shaper, backend.shaper_user_data, prep)) {
                ParagraphLayout lay{};
                layoutParagraph(prep, std::max(1.0f, row_r.w - 14.0f), lay);
                const float tx = pr.x + (row.is_group_header ? 8.0f : 12.0f);
                const float ty = iy + std::max(0.0f, (pr.item_h - lay.content_height) * 0.5f);
                emitGlyphRunFromBackend(backend, lay, tx, ty, emitter, glyph_scratch);
            }
        }
    }

    if (has_scrollbar) {
        const float track_h = std::max(8.0f, card.h - 8.0f);
        const float track_x = card.x + card.w - 7.0f;
        const float track_y = card.y + 4.0f;
        emitter.emitRoundedRect({track_x, track_y, 4.0f, track_h},
                                packRgba8Premul(0x80, 0x8C, 0xA0, 0x38), {2.0f, 2.0f, 2.0f, 2.0f});
        const float ratio = static_cast<float>(kMaxVisible) / static_cast<float>(rows.size());
        const float thumb_h = std::clamp(track_h * ratio, 16.0f, track_h);
        const float max_scroll = static_cast<float>(rows.size() - kMaxVisible);
        const float frac = (max_scroll > 0.0f) ? std::clamp(static_cast<float>(scroll_row) / max_scroll, 0.0f, 1.0f) : 0.0f;
        emitter.emitRoundedRect({track_x, track_y + frac * (track_h - thumb_h), 4.0f, thumb_h},
                                packRgba8Premul(0x90, 0xA4, 0xAE, 0xCC), {2.0f, 2.0f, 2.0f, 2.0f});
    }

    emitter.popClip();
}

void SharedPaintFrontendV2::emitSceneGraph(const SharedPaintBackend& backend,
                                           const dong::core::DongViewV2& view_impl,
                                           DrawListEmitterV2& emitter) {
    const auto& nodes = view_impl.sceneNodes();
    if (nodes.size() <= 1u) return;

    std::vector<DongSlugGlyphInstanceV2> glyph_scratch;
    auto sortByZ = [&](std::vector<uint32_t>& ids) {
        if (ids.size() > 1u) {
            std::stable_sort(ids.begin(), ids.end(), [&](uint32_t a, uint32_t b) noexcept {
                return nodes[a].z_order < nodes[b].z_order;
            });
        }
    };

    auto walk = [&](auto& self_fn, uint32_t slot, float px, float py, float pop) -> void {
        if (slot == 0u || slot >= nodes.size()) return;
        const auto& n = nodes[slot];
        if (!n.alive || !n.visible) return;
        const float ax = px + n.x;
        const float ay = py + n.y;
        const float op = std::clamp(pop * n.opacity, 0.0f, 1.0f);
        if (op <= 0.0f) return;

        if (n.width > 0.0f && n.height > 0.0f) {
            const RectF rect{ax, ay, n.width, n.height};
            const CornerRadiiV2 rad{n.border_radius, n.border_radius, n.border_radius, n.border_radius};

            if ((n.background_color & 0xFFu) > 0u) {
                const uint32_t col = shared_paint::premulWithOpacity(n.background_color, op);
                if (n.border_radius > 0.0f) emitter.emitRoundedRect(rect, col, rad, 0.0f);
                else emitter.emitRect(rect, col);
            }

            if (!n.image_src.empty() && backend.resolve_image) {
                uint32_t img_id = 0u, iw = 0u, ih = 0u;
                UvRectV2 uv{0.0f, 0.0f, 1.0f, 1.0f};
                bool premul = false;
                if (backend.resolve_image(backend.user_data, n.image_src, img_id, uv, iw, ih, premul) &&
                    img_id != 0u) {
                    const uint32_t tint = shared_paint::premulWithOpacity(0xFFFFFFFFu, op);
                    emitter.emitImage(rect, img_id, uv, tint, rad, premul);
                    if (backend.on_image_drawn) backend.on_image_drawn(backend.user_data);
                }
            }

            // Per-side borders (falling back to uniform border_width / border_color).
            const float bw_t = (n.border_top_width >= 0.0f) ? n.border_top_width : n.border_width;
            const float bw_r = (n.border_right_width >= 0.0f) ? n.border_right_width : n.border_width;
            const float bw_b = (n.border_bottom_width >= 0.0f) ? n.border_bottom_width : n.border_width;
            const float bw_l = (n.border_left_width >= 0.0f) ? n.border_left_width : n.border_width;
            const DongColorRgba8 bc_t = (n.border_top_color != 0u) ? n.border_top_color : n.border_color;
            const DongColorRgba8 bc_r = (n.border_right_color != 0u) ? n.border_right_color : n.border_color;
            const DongColorRgba8 bc_b = (n.border_bottom_color != 0u) ? n.border_bottom_color : n.border_color;
            const DongColorRgba8 bc_l = (n.border_left_color != 0u) ? n.border_left_color : n.border_color;

            const bool uniform =
                std::fabs(bw_t - bw_r) < 1e-3f && std::fabs(bw_t - bw_b) < 1e-3f &&
                std::fabs(bw_t - bw_l) < 1e-3f &&
                bc_t == bc_r && bc_t == bc_b && bc_t == bc_l;
            if (uniform) {
                if (bw_t > 0.0f && (bc_t & 0xFFu) > 0u) {
                    emitter.emitRoundedRect(rect, shared_paint::premulWithOpacity(bc_t, op), rad, bw_t);
                }
            } else {
                if (bw_t > 0.0f && (bc_t & 0xFFu) > 0u) {
                    emitter.emitRect({ax, ay, n.width, bw_t}, shared_paint::premulWithOpacity(bc_t, op));
                }
                if (bw_b > 0.0f && (bc_b & 0xFFu) > 0u) {
                    emitter.emitRect({ax, ay + n.height - bw_b, n.width, bw_b}, shared_paint::premulWithOpacity(bc_b, op));
                }
                if (bw_l > 0.0f && (bc_l & 0xFFu) > 0u) {
                    emitter.emitRect({ax, ay + bw_t, bw_l, std::max(0.0f, n.height - bw_t - bw_b)},
                                     shared_paint::premulWithOpacity(bc_l, op));
                }
                if (bw_r > 0.0f && (bc_r & 0xFFu) > 0u) {
                    emitter.emitRect({ax + n.width - bw_r, ay + bw_t, bw_r, std::max(0.0f, n.height - bw_t - bw_b)},
                                     shared_paint::premulWithOpacity(bc_r, op));
                }
            }
        }

        if (!n.text.empty() && backend.shaper) {
            const uint16_t fw = parseSceneFontWeight(n.font_weight);
            FontHandle fh = kInvalidFontHandle;
            if (backend.resolve_font_by_family && !n.font_family.empty()) {
                fh = backend.resolve_font_by_family(backend.user_data, n.font_family, fw, false);
            }
            if (fh == kInvalidFontHandle && backend.default_font) {
                fh = backend.default_font(backend.user_data);
            }
            if (fh != kInvalidFontHandle) {
                const float fsz = n.font_size > 0.0f ? n.font_size : 16.0f;
                const uint32_t straight_a = static_cast<uint32_t>(
                    std::clamp(std::lround(static_cast<float>(n.text_color & 0xFFu) * op), 0l, 255l));
                const uint32_t eff_rgba8 = (n.text_color & 0xFFFFFF00u) | straight_a;
                InlineSpanInput span{};
                span.utf8_text = n.text;
                span.font_handle = fh;
                span.color_rgba8 = eff_rgba8;
                span.font_size = fsz;
                span.font_weight = fw;

                ParagraphStyle ps{};
                ps.base_font_size_px = fsz;
                ps.fallback_font_handle = backend.default_font ? backend.default_font(backend.user_data) : fh;
                ps.text_align = parseSceneTextAlign(n.text_align);
                ps.ellipsis_color_rgba8 = eff_rgba8;
                if (n.line_height > 0.0f) {
                    ps.line_height = n.line_height;
                    ps.line_height_is_px = true;
                }
                PreparedParagraph prep{};
                if (prepareParagraph(ps, &span, 1u, backend.shaper, backend.shaper_user_data, prep)) {
                    ParagraphLayout layout{};
                    layoutParagraph(prep, n.width > 0.0f ? n.width : 10000.0f, layout);
                    emitGlyphRunFromBackend(backend, layout, ax, ay, emitter, glyph_scratch);
                }
            }
        }

        if (!n.children.empty()) {
            std::vector<uint32_t> sorted_children = n.children;
            sortByZ(sorted_children);
            for (uint32_t ch : sorted_children) {
                self_fn(self_fn, ch, ax, ay, op);
            }
        }
    };

    std::vector<uint32_t> roots;
    for (uint32_t i = 1u; i < nodes.size(); ++i) {
        if (nodes[i].alive && nodes[i].parent_slot == 0u) roots.push_back(i);
    }
    sortByZ(roots);
    for (uint32_t r : roots) {
        walk(walk, r, 0.0f, 0.0f, 1.0f);
    }
}

void SharedPaintFrontendV2::emitDirectDrawQuads(
    const dong::core::DongViewV2& view_impl,
    DrawListEmitterV2& emitter,
    std::unordered_map<size_t, DirectDrawItemMeta>* out_item_meta) {
    const auto& quads = view_impl.directDrawQuadBuffer();
    if (quads.empty()) return;

    const auto& batches = view_impl.directDrawBatches();
    std::vector<size_t> order;
    if (!batches.empty()) {
        order.reserve(batches.size());
        for (size_t i = 0u; i < batches.size(); ++i) order.push_back(i);
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) noexcept {
            return batches[a].layer_z < batches[b].layer_z;
        });
    }

    auto emitBatch = [&](uint32_t offset, uint32_t count, int32_t layer_z, uint32_t clip_id) {
        const size_t end = std::min<size_t>(quads.size(), static_cast<size_t>(offset) + count);
        for (size_t qi = offset; qi < end; ++qi) {
            const DongQuadInstance& q = quads[qi];
            const RectF rect{q.rect[0], q.rect[1], q.rect[2], q.rect[3]};
            if (rect.w <= 0.0f || rect.h <= 0.0f) continue;

            const bool rotated = std::fabs(q.rotation) > 1e-4f;
            if (rotated) {
                const Mat4V2 rot = makeRotationAroundCenterMat4(
                    rect.x + rect.w * 0.5f, rect.y + rect.h * 0.5f, q.rotation);
                emitter.pushLayer(0xDD00000000000000ULL | static_cast<uint64_t>(qi), 1.0f, &rot, rect);
            }

            const size_t item_idx = emitter.list().items.size();
            switch (q.material) {
                case DONG_QUAD_MAT_SOLID:
                    emitter.emitRect(rect, q.color);
                    break;
                case DONG_QUAD_MAT_ROUNDED:
                    // params = {radius, stroke_width, 0, 0}
                    emitter.emitRoundedRect(rect, q.color,
                                            {q.params[0], q.params[0], q.params[0], q.params[0]},
                                            q.params[1]);
                    break;
                case DONG_QUAD_MAT_ROUNDED4:
                    // params = {r_tl, r_tr, r_br, r_bl}
                    emitter.emitRoundedRect(rect, q.color,
                                            {q.params[0], q.params[1], q.params[2], q.params[3]},
                                            0.0f);
                    break;
                case DONG_QUAD_MAT_SHADOW:
                    // params = {radius, stroke_width, blur, spread}
                    emitter.emitShadow(rect, q.color,
                                       {q.params[0], q.params[0], q.params[0], q.params[0]},
                                       q.params[2], q.params[3], 0.0f, 0.0f,
                                       (q.flags & DONG_QUAD_FLAG_INSET) != 0u);
                    break;
                case DONG_QUAD_MAT_TEXTURED:
                case DONG_QUAD_MAT_SDF_GLYPH:
                    // uv + texture_id; params[0] = radius
                    if (q.texture_id != 0u) {
                        emitter.emitImage(rect, q.texture_id,
                                          {q.uv[0], q.uv[1], q.uv[2], q.uv[3]},
                                          q.color,
                                          {q.params[0], q.params[0], q.params[0], q.params[0]},
                                          true);
                    }
                    break;
                default:
                    emitter.emitRect(rect, q.color);
                    break;
            }

            if (out_item_meta && emitter.list().items.size() > item_idx &&
                (q.flags != 0u || clip_id != 0u || layer_z != 0)) {
                (*out_item_meta)[item_idx] = DirectDrawItemMeta{q.flags, clip_id, layer_z};
            }

            if (rotated) {
                emitter.popLayer();
            }
        }
    };

    if (batches.empty()) {
        emitBatch(0u, static_cast<uint32_t>(quads.size()), 0, 0u);
    } else {
        for (size_t bi : order) {
            const auto& b = batches[bi];
            emitBatch(b.offset, b.count, b.layer_z, b.clip_id);
        }
    }
}

void SharedPaintFrontendV2::emitDirectDrawTexts(const SharedPaintBackend& backend,
                                                const dong::core::DongViewV2& view_impl,
                                                DrawListEmitterV2& emitter) {
    const auto& texts = view_impl.directDrawTexts();
    if (texts.empty() || !backend.shaper || !backend.default_font) return;
    const FontHandle def_fh = backend.default_font(backend.user_data);
    if (def_fh == kInvalidFontHandle) return;

    std::vector<DongSlugGlyphInstanceV2> glyph_scratch;
    for (const auto& item : texts) {
        if (item.text.empty()) continue;
        InlineSpanInput span{};
        span.utf8_text = item.text;
        span.font_handle = def_fh;
        span.color_rgba8 = item.color_rgba8;
        span.font_size = item.font_size;
        ParagraphStyle ps{};
        ps.base_font_size_px = item.font_size;
        ps.fallback_font_handle = def_fh;
        ps.ellipsis_color_rgba8 = item.color_rgba8;
        PreparedParagraph prep{};
        if (!prepareParagraph(ps, &span, 1u, backend.shaper, backend.shaper_user_data, prep)) {
            continue;
        }
        ParagraphLayout layout{};
        layoutParagraph(prep, 10000.0f, layout);
        emitGlyphRunFromBackend(backend, layout, item.x, item.y, emitter, glyph_scratch);
    }
}

} // namespace dong::render::v2
