#pragma once

#include "../../include/dong_dom_abi.h"
#include "../dom/css/style_v2.hpp"
#include "../dom/dom_arena.hpp"
#include "painter_v2.hpp"
#include "render_ir_v2.hpp"
#include "text_layout_core_v2.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

struct DongView;

namespace dong::core {
class DongViewV2;
}

namespace dong::render::v2 {

// Backend adapter consumed by SharedPaintFrontendV2 so HostDrawListContextV2
// (Web/Minigame/Godot) and DongRenderContextV2 (Vulkan + Slug) share identical
// UI/control/marker/popup/text/SceneGraph/DirectDraw emission.
struct SharedPaintBackend {
    void* user_data = nullptr;

    FontHandle (*resolve_font)(void* ud,
                               const dom::ComputedStyleCore& style,
                               const dom::AtomTable& atoms) = nullptr;
    FontHandle (*resolve_font_by_family)(void* ud,
                                         std::string_view family,
                                         uint16_t weight,
                                         bool italic) = nullptr;
    FontHandle (*default_font)(void* ud) = nullptr;

    TextShaperFn shaper = nullptr;
    void* shaper_user_data = nullptr;

    // Emit one positioned glyph run into `out_instances` and set `out_font_atlas_id`.
    // `collect_emojis` is true only for the primary foreground pass (never shadows).
    // `is_shadow` is true for text-shadow halo passes so hosts without a flat glyph
    // instance stream (e.g. HostDrawListContextV2) emit them as separate text commands.
    bool (*emit_paragraph_run)(void* ud,
                               const ParagraphLayout& layout,
                               const PositionedGlyphRun& run,
                               float origin_x,
                               float origin_y,
                               uint32_t& out_font_atlas_id,
                               std::vector<DongSlugGlyphInstanceV2>& out_instances,
                               bool collect_emojis,
                               bool is_shadow) = nullptr;

    bool (*resolve_image)(void* ud,
                          std::string_view url,
                          uint32_t& out_image_id,
                          UvRectV2& out_uv,
                          uint32_t& out_w,
                          uint32_t& out_h,
                          bool& out_premul) = nullptr;

    void (*on_image_drawn)(void* ud) = nullptr;
};

// Cached prefix advance metrics for focused <input>/<textarea> caret & selection rects.
struct ControlPrefixCacheEntry {
    uint64_t text_hash = 0u;
    FontHandle font_handle = kInvalidFontHandle;
    float font_size = 0.0f;
    float wrap_width = 0.0f;
    bool is_textarea = false;
    std::unordered_map<size_t, std::pair<float, float>> byte_to_xy; // (offset_x, line_y)
};

// Per-view text measurement cache keys shared across measure, reconcile, and paint.
struct SharedViewTextState {
    ParagraphLayoutCache text_cache{512u, 256u};
    std::unordered_map<uint32_t, uint64_t> text_hash_by_slot;
    std::unordered_map<uint32_t, float> text_avail_by_slot;
    std::unordered_map<uint32_t, float> text_baseline_by_slot;
    std::unordered_map<uint32_t, ControlPrefixCacheEntry> prefix_cache_by_slot;

    void clearLayoutKeys() noexcept {
        text_hash_by_slot.clear();
        text_avail_by_slot.clear();
        text_baseline_by_slot.clear();
    }

    void clearAll() noexcept {
        text_cache.clear();
        clearLayoutKeys();
        prefix_cache_by_slot.clear();
    }
};

// Optional extra per-item DirectDraw flags (additive / pixelated) keyed by DisplayListV2::items index.
// Avoids widening the 48-byte DisplayItemV2 record while preserving full DongQuadFlagsMask semantics.
struct DirectDrawItemMeta {
    uint16_t quad_flags = 0u;
    uint32_t clip_id = 0u;
    int32_t layer_z = 0;
};

// Shared pure style / string helpers.
namespace shared_paint {

char asciiLower(char c) noexcept;
bool isAsciiSpace(char c) noexcept;
std::string_view trimAscii(std::string_view sv) noexcept;
bool eqCI(std::string_view a, std::string_view b) noexcept;

uint16_t mapFontWeight(uint8_t fw) noexcept;
WhiteSpaceMode mapWhiteSpace(uint8_t ws) noexcept;
WordBreakMode mapWordBreak(uint8_t wb) noexcept;
TextAlignMode mapTextAlign(uint8_t ta) noexcept;
TextOverflowMode mapTextOverflow(uint8_t to) noexcept;
TextTransformMode mapTextTransform(uint8_t tt) noexcept;
OverflowWrapMode mapOverflowWrap(uint8_t ow) noexcept;
VerticalAlignMode mapVerticalAlign(uint8_t va) noexcept;

uint32_t premultiplyStyleColor(dom::StyleColor c) noexcept;
uint32_t premulColor(uint32_t straight_rgba8) noexcept;
uint32_t premulWithOpacity(uint32_t straight_rgba8, float opacity) noexcept;
void unpackPremulRgba8(uint32_t rgba8, float out[4]) noexcept;
void unpackStraightRgba8(uint32_t rgba8, float out[4]) noexcept;

std::string_view extractImageUrlPath(std::string_view raw) noexcept;
bool parseBgSizeTokens(std::string_view sz,
                       float box_w, float box_h,
                       float nat_w, float nat_h,
                       float& out_w, float& out_h) noexcept;
std::string formatListMarkerText(uint8_t list_style_type, int idx);
std::string maskPasswordUtf8(std::string_view raw_utf8);

// Synthesizes a solid fallback text color from CSS background-clip: text gradients when color is transparent.
DongColorRgba8 resolveEffectiveTextColorRgba8(const dom::ComputedStyleCore& style) noexcept;

// Resolves ::placeholder, ::selection, or ::marker color from stylesheet pseudo-element rules.
dom::StyleColor resolvePseudoStyleColor(const dong::core::DongViewV2& view_impl,
                                        DongNodeHandle elem_node,
                                        uint8_t pseudo_kind,
                                        DongPropertyId prop_id,
                                        dom::StyleColor fallback);

// Resolves CSS border-image 9-slice source URL, normalized source UV slices, and destination border widths.
bool resolveBorderImageNineSlice(const dom::ComputedStyleCore& style,
                                 const dom::AtomTable& atoms,
                                 const LayoutBoxV2& box,
                                 uint32_t img_w,
                                 uint32_t img_h,
                                 std::string_view& out_url,
                                 DongNineSliceParamsV2& out_params) noexcept;

} // namespace shared_paint

// Shared stateless UI painting & layout-text frontend used by HostDrawListContextV2 and DongRenderContextV2.
class SharedPaintFrontendV2 {
public:
    // Measures <img> natural size or text leaf IFC layout using tight Flex shrink-to-fit width.
    static void measureNode(const SharedPaintBackend& backend,
                            SharedViewTextState& text_state,
                            DongView* view,
                            DongNodeHandle node,
                            float known_w,
                            float known_h,
                            float avail_w,
                            float avail_h,
                            uint32_t w_kind,
                            uint32_t h_kind,
                            float* out_width,
                            float* out_height);

    // Re-wraps any text node whose last Taffy measure probe differed from its final box width
    // (0 additional HarfBuzz shaping passes; reuses cached PreparedParagraph).
    static void reconcileTextWidths(const SharedPaintBackend& backend,
                                    SharedViewTextState& text_state,
                                    DongView* view);

    static float lookupBaseline(const SharedViewTextState& text_state,
                                DongNodeHandle node,
                                float measured_h) noexcept;

    // Resolves <img>, <video poster>, border-image 9-slice, and background-image metadata.
    static bool resolveImageMeta(const SharedPaintBackend& backend,
                                 const dong::core::DongViewV2& view_impl,
                                 DongNodeHandle node,
                                 const dom::ComputedStyleCore& style,
                                 ImageMetaV2& out_image);

    // Propagates non-transparent <html> or unrounded <body> background & multi-layer gradients.
    static void emitCanvasBackground(const dong::core::DongViewV2& view_impl,
                                     uint32_t vp_w,
                                     uint32_t vp_h,
                                     DrawListEmitterV2& emitter,
                                     bool stops_straight_alpha = false);

    // Emits multi-layer blurred or crisp text-shadow halos behind foreground glyphs, then emits foreground run.
    static bool emitTextRunWithShadows(const SharedPaintBackend& backend,
                                       const dong::core::DongViewV2& view_impl,
                                       const ParagraphLayout& layout,
                                       const PositionedGlyphRun& run,
                                       float origin_x,
                                       float origin_y,
                                       uint32_t& out_font_atlas_id,
                                       std::vector<DongSlugGlyphInstanceV2>& out_instances);

    // Emits underline / line-through / overline strokes for a laid-out text node.
    static void emitTextDecorations(const dong::core::DongViewV2& view_impl,
                                    DongNodeHandle text_node,
                                    const ParagraphLayout& layout,
                                    float origin_x,
                                    float origin_y,
                                    DrawListEmitterV2& emitter);

    // Emits list markers (disc/circle/square + <ol> decimal/alpha/roman with ::marker color),
    // <summary> disclosure triangles, checkboxes/radios, <input>/<textarea> (with password bullet masking,
    // ::placeholder color, ::selection highlight, cached mid-text & multi-line caret positioning), and <select>
    // active option text + downward chevron.
    static void emitElementExtras(const SharedPaintBackend& backend,
                                  SharedViewTextState& text_state,
                                  const dong::core::DongViewV2& view_impl,
                                  DongNodeHandle elem_node,
                                  const dom::ElementData& elem,
                                  const dom::ComputedStyleCore& style,
                                  const LayoutBoxV2& box,
                                  RectF shifted_bounds,
                                  DrawListEmitterV2& emitter);

    // Emits top-layer open <select> dropdown popup with <optgroup> headers, highlight/selected rows, and scrollbar.
    static void emitTopLayerSelectPopup(const SharedPaintBackend& backend,
                                        const dong::core::DongViewV2& view_impl,
                                        DrawListEmitterV2& emitter);

    // Emits retained SceneGraph nodes sorted by z_order with per-side borders, image_src,
    // font_family, font_weight, text_align, and hierarchical opacity.
    static void emitSceneGraph(const SharedPaintBackend& backend,
                               const dong::core::DongViewV2& view_impl,
                               DrawListEmitterV2& emitter);

    // Emits DirectDraw quads sorted by layer_z with full material support (SOLID, ROUNDED, ROUNDED4,
    // SHADOW inset/outset with exact q.params={radius,stroke,blur,spread}, TEXTURED, SDF_GLYPH),
    // per-quad center rotation layers, and optional extra flag map keyed by DisplayListV2::items index.
    static void emitDirectDrawQuads(const dong::core::DongViewV2& view_impl,
                                    DrawListEmitterV2& emitter,
                                    std::unordered_map<size_t, DirectDrawItemMeta>* out_item_meta = nullptr);

    // Emits DirectDraw text strings using the backend's default font.
    static void emitDirectDrawTexts(const SharedPaintBackend& backend,
                                    const dong::core::DongViewV2& view_impl,
                                    DrawListEmitterV2& emitter);
};

} // namespace dong::render::v2
