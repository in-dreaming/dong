#pragma once

#include "../../include/dong_dom_abi.h"
#include "../dom/css/style_v2.hpp"
#include "../dom/dom_arena.hpp"
#include "render_ir_v2.hpp"
#include "text_layout_core_v2.hpp"

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace dong::render::v2 {

// Un-scrolled layout geometry for one DOM node (supplied by Taffy adapter or test).
struct LayoutBoxV2 {
    RectF border_box{};
    // Padding & border widths in px: 0=top, 1=right, 2=bottom, 3=left.
    float padding[4]{};
    float border[4]{};
    // Current scroll offset (positive = scrolled down/right, shifting content up/left).
    float scroll_x = 0.0f;
    float scroll_y = 0.0f;
    float content_w = 0.0f;
    float content_h = 0.0f;
};

struct GradientMetaV2 {
    enum class Kind : uint8_t {
        None = 0,
        Linear,
        Radial,
        Conic,
    };

    Kind kind = Kind::None;
    bool repeating = false;
    bool stops_straight_alpha = false;
    float angle_rad = 0.0f;    // Linear
    float cx_norm = 0.5f;      // Radial / Conic
    float cy_norm = 0.5f;      // Radial / Conic
    float rx_norm = 0.5f;      // Radial
    float ry_norm = 0.5f;      // Radial
    float from_rad = 0.0f;     // Conic
    const DongGradientStopV2* stops = nullptr;
    uint32_t stop_count = 0;
};

struct ImageMetaV2 {
    uint32_t image_id = 0;
    UvRectV2 uv{0.0f, 0.0f, 1.0f, 1.0f};
    bool texture_premul = true;
    bool is_nine_slice = false;
    DongNineSliceParamsV2 nine_slice{};
    uint32_t tint_premul_rgba8 = 0xFFFFFFFFu;
    bool has_custom_rect = false;
    RectF custom_rect{};
    bool repeat_x = false;
    bool repeat_y = false;
    float tile_w = 0.0f;
    float tile_h = 0.0f;
    float tile_origin_x = 0.0f;
    float tile_origin_y = 0.0f;
};

struct VideoMetaV2 {
    bool has_frame = false;
    VideoFrameMetaV2 frame{};
    bool has_custom_rect = false;
    RectF custom_rect{};
    uint32_t tint_premul_rgba8 = 0xFFFFFFFFu;
    bool has_controls = false;
    bool paused = true;
    float progress_01 = 0.0f;
};

using LayoutLookupFn = bool (*)(void* ctx, DongNodeHandle node, LayoutBoxV2& out_box);

using ResolveGradientFn = bool (*)(void* ctx,
                                   DongNodeHandle node,
                                   const dom::ComputedStyleCore& style,
                                   GradientMetaV2& out_grad);

using ResolveImageFn = bool (*)(void* ctx,
                                DongNodeHandle node,
                                const dom::ComputedStyleCore& style,
                                ImageMetaV2& out_image);

using ResolveVideoFn = bool (*)(void* ctx,
                                DongNodeHandle node,
                                const dom::ComputedStyleCore& style,
                                const LayoutBoxV2& box,
                                VideoMetaV2& out_video);

using EmitTopLayerFn = void (*)(void* ctx, DrawListEmitterV2& emitter);

using TextHashLookupFn = bool (*)(void* ctx,
                                  DongNodeHandle node,
                                  uint64_t& out_content_hash,
                                  float& out_avail_width);

using ResolveGlyphsFn = bool (*)(void* ctx,
                                 const render::ParagraphLayout& layout,
                                 const render::PositionedGlyphRun& run,
                                 float origin_x,
                                 float origin_y,
                                 uint32_t& out_font_atlas_id,
                                 std::vector<DongSlugGlyphInstanceV2>& out_instances);

using EmitTextExtrasFn = void (*)(void* ctx,
                                  DongNodeHandle text_node,
                                  const render::ParagraphLayout& layout,
                                  float origin_x,
                                  float origin_y,
                                  DrawListEmitterV2& emitter);

using EmitElementExtrasFn = void (*)(void* ctx,
                                     DongNodeHandle elem_node,
                                     const dom::ElementData& elem,
                                     const dom::ComputedStyleCore& style,
                                     const LayoutBoxV2& box,
                                     RectF shifted_bounds,
                                     DrawListEmitterV2& emitter);

struct PainterV2Input {
    const dom::DOMArena* arena = nullptr;
    const dom::ComputedStyleCore* styles = nullptr;
    size_t style_count = 0;
    DongNodeHandle root{};

    // Optional pre-sorted paint order from StackingContextTree.
    // When null, PainterV2 traverses the DOMArena tree in document order.
    const DongNodeHandle* ordered_nodes = nullptr;
    size_t ordered_node_count = 0;

    // Strictly read-only cached IFC text layouts (NEVER shapes).
    const render::ParagraphLayoutCache* text_cache = nullptr;

    // Root viewport used for sticky clamping when no ancestor scroll container exists.
    RectF viewport{0.0f, 0.0f, 800.0f, 600.0f};
    float root_scroll_x = 0.0f;
    float root_scroll_y = 0.0f;
    bool draw_overlay_scrollbars = false;
    bool use_stacking_order = false;
    // Optional modal <dialog> node promoted to the top layer (skipped during normal tree paint).
    DongNodeHandle top_layer_dialog = DONG_NODE_HANDLE_INVALID;
    // Optional backdrop color for modal <dialog>::backdrop (0 = default rgba(0,0,0,0.5)).
    uint32_t top_layer_backdrop_rgba8 = 0u;

    // Decoupled callbacks (each with its own context pointer).
    LayoutLookupFn layout_lookup = nullptr;
    void* layout_ctx = nullptr;

    ResolveGradientFn resolve_gradient = nullptr;
    void* gradient_ctx = nullptr;

    ResolveImageFn resolve_image = nullptr;
    void* image_ctx = nullptr;

    ResolveVideoFn resolve_video = nullptr;
    void* video_ctx = nullptr;

    TextHashLookupFn text_hash_lookup = nullptr;
    void* text_hash_ctx = nullptr;

    ResolveGlyphsFn resolve_glyphs = nullptr;
    void* glyph_ctx = nullptr;

    EmitTextExtrasFn emit_text_extras = nullptr;
    void* text_extras_ctx = nullptr;

    EmitElementExtrasFn emit_element_extras = nullptr;
    void* element_extras_ctx = nullptr;

    EmitTopLayerFn emit_top_layer = nullptr;
    void* top_layer_ctx = nullptr;
};

struct PainterNodeScrollSlot {
    DongNodeHandle node{};
    uint16_t scroll_slot = kIdentityScrollSlot;
};

struct PainterV2Stats {
    size_t elements_visited = 0;
    size_t text_nodes_visited = 0;
    size_t text_cache_hits = 0;
    size_t text_cache_misses = 0;
    size_t scroll_slots_created = 0;
    size_t sticky_elements_adjusted = 0;
    size_t clips_pushed = 0;
    size_t layers_pushed = 0;
    size_t items_emitted = 0;
};

struct PainterV2Output {
    PainterV2Stats stats{};
    std::vector<PainterNodeScrollSlot> scroll_slots;

    void clear() noexcept {
        stats = PainterV2Stats{};
        scroll_slots.clear();
    }
};

// Pure read-only painter: zero DOMNode mutation, zero TextShaper calls,
// zero CSS string parsing. Emits compact DisplayItemV2 commands into DisplayListV2.
class PainterV2 {
public:
    PainterV2() = default;

    void paint(const PainterV2Input& input,
               DisplayListV2& out_list,
               PainterV2Output* out_info = nullptr);

private:
    struct ScrollFrame {
        DongNodeHandle node{};
        uint16_t scroll_slot = kIdentityScrollSlot;
        RectF viewport{};
        float scroll_x = 0.0f;
        float scroll_y = 0.0f;
        float acc_scroll_dx = 0.0f;
        float acc_scroll_dy = 0.0f;
    };

    struct ContainingBlock {
        RectF padding_box{};
    };

    const dom::ComputedStyleCore* getStyle(const PainterV2Input& input,
                                           const dom::ElementData* elem) const noexcept;
    bool lookupBox(const PainterV2Input& input, DongNodeHandle node, LayoutBoxV2& out) const;
    CornerRadiiV2 computeClampedRadii(const dom::ComputedStyleCore& style, RectF box) const noexcept;
    void computeStickyOffset(const dom::ComputedStyleCore& style,
                             const LayoutBoxV2& box,
                             const ContainingBlock& cb,
                             const ScrollFrame& sf,
                             float inherited_dx,
                             float inherited_dy,
                             float& out_dx,
                             float& out_dy) const noexcept;
    bool isScrollContainer(const dom::ComputedStyleCore& style) const noexcept;
    bool clipsOverflow(const dom::ComputedStyleCore& style) const noexcept;

    void paintElementBox(const PainterV2Input& input,
                         DongNodeHandle node,
                         const dom::ElementData& elem,
                         const dom::ComputedStyleCore& style,
                         const LayoutBoxV2& box,
                         float sticky_dx,
                         float sticky_dy,
                         DrawListEmitterV2& emitter,
                         PainterV2Stats& stats);

    void paintTextNode(const PainterV2Input& input,
                       DongNodeHandle node,
                       const dom::TextData& text_data,
                       const LayoutBoxV2& box,
                       float sticky_dx,
                       float sticky_dy,
                       DrawListEmitterV2& emitter,
                       PainterV2Stats& stats);

    void emitBorders(const dom::ComputedStyleCore& style,
                     RectF bounds,
                     const CornerRadiiV2& radii,
                     DrawListEmitterV2& emitter);

    void paintRecursive(const PainterV2Input& input,
                        DongNodeHandle node,
                        const ContainingBlock& cb,
                        const ScrollFrame& sf,
                        float inherited_sticky_dx,
                        float inherited_sticky_dy,
                        DrawListEmitterV2& emitter,
                        DisplayListV2& out_list,
                        PainterV2Output& out_info);

    void paintStackingContext(const PainterV2Input& input,
                              DongNodeHandle node,
                              const ContainingBlock& cb,
                              const ScrollFrame& sf,
                              float inherited_sticky_dx,
                              float inherited_sticky_dy,
                              bool is_root_sc,
                              bool is_real_sc,
                              DrawListEmitterV2& emitter,
                              DisplayListV2& out_list,
                              PainterV2Output& out_info);

    void paintInFlowChildren(const PainterV2Input& input,
                             DongNodeHandle parent,
                             const ContainingBlock& cb,
                             const ScrollFrame& sf,
                             float inherited_sticky_dx,
                             float inherited_sticky_dy,
                             DrawListEmitterV2& emitter,
                             DisplayListV2& out_list,
                             PainterV2Output& out_info);

    void paintOrdered(const PainterV2Input& input,
                      DrawListEmitterV2& emitter,
                      DisplayListV2& out_list,
                      PainterV2Output& out_info);

    struct DeferredFixedEntry {
        DongNodeHandle handle{};
        int32_t z_index = 0;
        uint32_t dom_order = 0;
        bool is_real_sc = true;
    };

    void flushDeferredFixed(const PainterV2Input& input,
                            DrawListEmitterV2& emitter,
                            DisplayListV2& out_list,
                            PainterV2Output& out_info);

    std::vector<DongGradientStopV2> grad_stop_scratch_;
    std::vector<DongSlugGlyphInstanceV2> glyph_scratch_;
    std::vector<DongNodeHandle> ancestor_chain_scratch_;
    std::unordered_map<uint64_t, uint16_t> slot_map_scratch_;
    std::vector<DeferredFixedEntry> deferred_fixed_scratch_;
    uint32_t fixed_order_counter_ = 0u;
    DongNodeHandle current_fixed_root_{};
};

} // namespace dong::render::v2
