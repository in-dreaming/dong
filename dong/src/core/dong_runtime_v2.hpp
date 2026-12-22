#pragma once

#include "../../deps/taffy_ffi/include/dong_taffy.h"
#include "../../include/dong_dom_abi.h"
#include "../../include/dong_view_v2.h"
#include "../dom/atom_table.hpp"
#include "../dom/css/animation_v2.hpp"
#include "../dom/css/style_v2.hpp"
#include "../dom/dom_arena.hpp"
#include "../dom/html/mini_html_parser.hpp"
#include "../dom/html/mini_html_sink.hpp"
#include "../media/video_controller_v2.hpp"
#include "../render/render_ir_v2.hpp"
#include "live_reloader_v2.hpp"

#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#ifdef __cplusplus

namespace dong::core {

struct SceneNodeV2 {
    uint32_t generation = 0;
    uint32_t parent_slot = 0;
    uint8_t alive = 0;
    uint8_t visible = 1;
    uint16_t pad = 0;

    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    float z_order = 0.0f;
    float border_width = 0.0f;
    float border_top_width = -1.0f;
    float border_right_width = -1.0f;
    float border_bottom_width = -1.0f;
    float border_left_width = -1.0f;
    float border_radius = 0.0f;
    float opacity = 1.0f;
    float font_size = 16.0f;
    float line_height = 0.0f;

    DongColorRgba8 background_color = 0u;
    DongColorRgba8 border_color = 0u;
    DongColorRgba8 border_top_color = 0u;
    DongColorRgba8 border_right_color = 0u;
    DongColorRgba8 border_bottom_color = 0u;
    DongColorRgba8 border_left_color = 0u;
    DongColorRgba8 text_color = DONG_RGBA8(255, 255, 255, 255);

    std::string name;
    std::string text;
    std::string font_family;
    std::string font_weight;
    std::string text_align;
    std::string image_src;
    std::vector<uint32_t> children;
};

struct DirectDrawBatchV2 {
    int32_t layer_z = 0;
    uint32_t clip_id = 0;
    uint32_t offset = 0;
    uint32_t count = 0;
};

struct DirectDrawTextV2 {
    float x = 0.0f;
    float y = 0.0f;
    float font_size = 16.0f;
    DongColorRgba8 color_rgba8 = DONG_RGBA8(255, 255, 255, 255);
    std::string text;
};

struct NamedGridAreaV2 {
    int16_t row_start = 0;
    int16_t row_end = 0;
    int16_t col_start = 0;
    int16_t col_end = 0;
};

struct GridStyleExtra {
    std::vector<DongTaffyTrackSizing> col_tracks_storage;
    std::vector<DongTaffyTrackSizing> row_tracks_storage;
    std::vector<DongTaffyGridTemplateComponent> template_columns;
    std::vector<DongTaffyGridTemplateComponent> template_rows;
    std::vector<uint32_t> col_track_offsets;
    std::vector<uint32_t> row_track_offsets;
    std::vector<DongTaffyTrackSizing> auto_columns;
    std::vector<DongTaffyTrackSizing> auto_rows;
    std::unordered_map<std::string, NamedGridAreaV2> template_areas;
    std::string grid_area_name;
    DongTaffyGridLine grid_column{};
    DongTaffyGridLine grid_row{};
    uint8_t auto_flow = DONG_TAFFY_GRID_FLOW_ROW;
    bool has_grid = false;
};

struct EventListenerV2 {
    uint64_t id = 0;
    DongNodeHandle node = DONG_NODE_HANDLE_INVALID;
    DongUiEventKind kind = DONG_EVT_NONE;
    uint8_t phase_mask = DONG_EVT_MASK_ALL;
    uint8_t pad = 0;
};

// Self-contained per-View runtime (ZERO process-global mutable state).
// Owns DOMArena, AtomTable, StyleSheetV2, ComputedStyleCore[], DongTaffyTree,
// SceneGraphV2, DirectDraw buffer, focus/modal state, and event dispatcher.
class DongViewV2 {
public:
    DongViewV2(DongView* public_handle, uint32_t viewport_w, uint32_t viewport_h);
    ~DongViewV2();

    DongViewV2(const DongViewV2&) = delete;
    DongViewV2& operator=(const DongViewV2&) = delete;

    struct AbsBox {
        float x = 0.0f;
        float y = 0.0f;
        float w = 0.0f;
        float h = 0.0f;
        float padding[4]{}; // T, R, B, L
        float border[4]{};  // T, R, B, L
        float scroll_x = 0.0f;
        float scroll_y = 0.0f;
        float content_w = 0.0f;
        float content_h = 0.0f;
        uint8_t valid = 0;
    };

    struct SelectOptionItem {
        DongNodeHandle node = DONG_NODE_HANDLE_INVALID;
        std::string value;
        std::string label;
        bool disabled = false;
    };

    struct SelectPopupRect {
        float x = 0.0f;
        float y = 0.0f;
        float w = 0.0f;
        float h = 0.0f;
        float item_h = 26.0f;
    };

    // Lifecycle
    DongResult resize(uint32_t viewport_w, uint32_t viewport_h);
    DongResult loadHtml(std::string_view html_utf8);
    DongResult recomputeStyles();
    DongResult computeLayout();
    DongResult getLayout(DongNodeHandle node, DongTaffyLayout* out_layout) const;
    bool tick(double dt_seconds);

    // Native <video> controller & live reloader
    DongResult setVideoProvider(const DongVideoProvider* provider);
    DongResult videoPlay(DongNodeHandle video_node);
    DongResult videoPause(DongNodeHandle video_node);
    DongResult videoSeek(DongNodeHandle video_node, double seconds);
    DongResult videoGetState(DongNodeHandle video_node,
                             double* out_current_time,
                             double* out_duration,
                             DongBool* out_paused,
                             DongBool* out_ended) const;
    media::VideoControllerV2& videoController() noexcept { return video_ctrl_; }
    const media::VideoControllerV2& videoController() const noexcept { return video_ctrl_; }
    void syncVideoDomIfNeeded();
    const dom::AnimationControllerV2& animationController() const noexcept { return anim_ctrl_; }
    DongResult enableLiveReload(std::string_view html_file_path);
    bool pollLiveReload();

    // Interactive form / modal / selection read-only accessors for PainterV2 / DongRenderContextV2
    DongNodeHandle openSelect() const noexcept { return open_select_; }
    int32_t selectHighlightIndex() const noexcept { return select_highlight_idx_; }
    void collectSelectOptions(DongNodeHandle select_node, std::vector<SelectOptionItem>& out) const;
    int32_t selectSelectedIndex(DongNodeHandle select_node) const;
    bool selectPopupRect(DongNodeHandle select_node, SelectPopupRect& out) const noexcept;
    bool focusedTextSelection(DongNodeHandle node, size_t& out_caret, size_t& out_anchor) const noexcept;
    uint32_t modalBackdropRgba8() const;
    using BaselineCallback = float (*)(void* user_data, DongView* view, DongNodeHandle node, float w, float h);
    void setMeasureCallback(DongMeasureTextCallback cb, void* user_data);
    void setBaselineCallback(BaselineCallback cb, void* user_data);
    void markStylesDirty() noexcept { styles_dirty_ = true; layout_dirty_ = true; dirty_ = true; }
    void markLayoutDirty() noexcept { layout_dirty_ = true; dirty_ = true; }
    void clearNodeCaches(uint32_t slot) noexcept;

    // Resource root & dirty tracking
    DongResult setResourceRoot(std::string_view root_utf8);
    std::string_view resourceRoot() const noexcept { return resource_root_; }
    bool isDirty() const noexcept { return dirty_ || styles_dirty_ || layout_dirty_; }
    void markDirty() noexcept { dirty_ = true; }
    void clearDirty() noexcept { dirty_ = false; }
    bool isStylesDirty() const noexcept { return styles_dirty_; }
    bool isLayoutDirty() const noexcept { return layout_dirty_; }

    // Zero-copy style & absolute box accessors (used by DongRenderContextV2 & hitTest)
    const dom::ComputedStyleCore* stylesData() const noexcept { return styles_.data(); }
    size_t stylesCount() const noexcept { return styles_.size(); }
    const dom::StyleSheetV2& stylesheet() const noexcept { return stylesheet_; }
    const AbsBox* absBoxFor(DongNodeHandle node) const noexcept;
    const AbsBox* absBoxBySlot(uint32_t slot) const noexcept;
    void setScrollOffset(uint32_t slot, float sx, float sy);
    std::pair<float, float> scrollOffset(uint32_t slot) const noexcept;
    float rootFontSize() const noexcept { return root_font_size_; }

    // Hit-testing & interaction
    DongResult hitTest(int32_t x,
                       int32_t y,
                       bool ignore_transparent_root,
                       DongNodeHandle* out_node) const;
    DongResult sendMouseMove(int32_t x, int32_t y);
    DongResult sendMouseButton(int32_t button, int32_t pressed, int32_t x, int32_t y);
    DongResult sendMouseWheel(int32_t x, int32_t y, float delta_x, float delta_y);
    DongResult sendKey(uint32_t key_code, int32_t pressed);
    DongResult sendText(std::string_view text_utf8);
    bool wantsTransparentCanvas() const noexcept;
    bool hasFocusedTextInput() const noexcept;

    // Focus & modal dialog (strictly scoped to this view)
    DongResult setModalDialog(DongNodeHandle dialog_node);
    DongNodeHandle modalDialog() const noexcept { return modal_dialog_; }
    bool isBlockedByModal(DongNodeHandle target) const noexcept;
    DongResult setFocus(DongNodeHandle node);
    DongNodeHandle focusedNode() const noexcept { return focused_node_; }

    // Accessors
    dom::DOMArena& arena() noexcept { return arena_; }
    const dom::DOMArena& arena() const noexcept { return arena_; }
    dom::AtomTable& atoms() noexcept { return arena_.atoms(); }
    const dom::AtomTable& atoms() const noexcept { return arena_.atoms(); }
    dom::StyleSheetV2& stylesheet() noexcept { return stylesheet_; }
    dom::InlineStyleStore& inlineStyles() noexcept { return inline_styles_; }
    DongNodeHandle documentHandle() const noexcept { return document_; }
    DongNodeHandle rootHandle() const noexcept { return root_; }

    const dom::ComputedStyleCore* styleFor(DongNodeHandle node) const noexcept;
    dom::ComputedStyleCore* ensureStyleFor(DongNodeHandle node);

    // Typed inline style mutations (used by dong_style_set_* and batch mutations)
    DongResult setInlineStyleDecl(DongNodeHandle node,
                                  DongPropertyId prop_id,
                                  const dom::CSSDeclaration& decl,
                                  std::string_view raw_value = {});
    DongResult setInlineStylePropertyByName(DongNodeHandle node,
                                            std::string_view prop_name,
                                            std::string_view value);
    DongResult unsetInlineStyle(DongNodeHandle node, DongPropertyId prop_id);
    void syncElementAttrSideEffects(DongNodeHandle node,
                                    DongAtomId name_atom,
                                    std::string_view value,
                                    bool removed);

    // DOM querying, fragment parsing, and cloning (used by tsfg & host APIs)
    DongNodeHandle querySelector(DongNodeHandle root, std::string_view selector_css);
    void querySelectorAll(DongNodeHandle root,
                          std::string_view selector_css,
                          std::vector<DongNodeHandle>& out);
    bool matchesSelectorCss(DongNodeHandle node, std::string_view selector_css);
    DongResult setInnerHtml(DongNodeHandle node, std::string_view html_utf8);
    DongResult cloneNode(DongNodeHandle node, bool deep, DongNodeHandle* out_clone);
    std::string collectTextContent(DongNodeHandle node) const;
    DongResult setElementTextContent(DongNodeHandle node, std::string_view utf8);

    // Events (single-pass Capture -> Target -> Bubble)
    DongResult setEventCallback(DongUiEventCallback cb, void* user_data);
    DongResult addEventListener(DongNodeHandle node,
                                DongUiEventKind kind,
                                uint8_t phase_mask,
                                uint64_t* out_listener_id);
    DongResult removeEventListener(DongNodeHandle node, uint64_t listener_id);
    DongResult enqueueEvent(const DongUiEvent& evt);
    DongResult tickEvents();
    DongResult pollEvents(DongSpan_UiEvent out_events, uint32_t* out_count);
    DongResult dispatchEvent(const DongUiEvent& evt, uint8_t* out_action_flags);

    // SceneGraph fast-path
    DongResult sceneCreateNode(DongSceneNodeHandle parent, DongSceneNodeHandle* out_node);
    DongResult sceneDestroyNode(DongSceneNodeHandle node);
    void sceneClear();
    DongResult sceneFindByName(std::string_view name, DongSceneNodeHandle* out_node) const;
    DongResult sceneSetF32(DongSceneNodeHandle node, DongScenePropId prop_id, float value);
    DongResult sceneSetColor(DongSceneNodeHandle node, DongScenePropId prop_id, DongColorRgba8 rgba8);
    DongResult sceneSetText(DongSceneNodeHandle node, DongScenePropId prop_id, std::string_view text);
    DongResult sceneSetBool(DongSceneNodeHandle node, DongScenePropId prop_id, DongBool value);
    const SceneNodeV2* sceneGetNode(DongSceneNodeHandle node) const noexcept;
    const std::vector<SceneNodeV2>& sceneNodes() const noexcept { return scene_nodes_; }

    // DirectDraw quad & text streaming
    void directDrawClear();
    DongResult directDrawQuads(int32_t layer_z,
                               uint32_t clip_id,
                               DongReadSpan_QuadInstance quads);
    void directDrawText(float x,
                        float y,
                        float font_size,
                        DongColorRgba8 rgba8,
                        std::string_view text);
    const std::vector<DongQuadInstance>& directDrawQuadBuffer() const noexcept { return direct_quads_; }
    const std::vector<DirectDrawBatchV2>& directDrawBatches() const noexcept { return direct_batches_; }
    const std::vector<DirectDrawTextV2>& directDrawTexts() const noexcept { return direct_texts_; }

    // View dimensions & stylesheet metadata
    uint32_t viewportWidth() const noexcept { return viewport_w_; }
    uint32_t viewportHeight() const noexcept { return viewport_h_; }
    const std::vector<dom::FontFaceRuleV2>& fontFaces() const noexcept { return stylesheet_.fontFaces(); }
    uint64_t fontFacesEpoch() const noexcept { return font_faces_epoch_; }
    DongTaffyTree* taffyTree() noexcept { return taffy_; }
    const std::vector<EventListenerV2>& listeners() const noexcept { return listeners_; }

private:
    struct TaffyMeasureCtx {
        DongViewV2* view = nullptr;
        DongNodeHandle node = DONG_NODE_HANDLE_INVALID;
    };

    struct AnonRowBinding {
        DongTaffyNode anon_tn = DONG_TAFFY_INVALID_NODE;
        std::vector<uint32_t> child_slots;
    };

    static void taffyMeasureTrampoline(void* node_context,
                                       float known_w,
                                       float known_h,
                                       float avail_w,
                                       float avail_h,
                                       DongTaffyAvailableSpaceKind w_kind,
                                       DongTaffyAvailableSpaceKind h_kind,
                                       DongTaffySize* out_size);
    static float taffyBaselineTrampoline(void* node_context,
                                         float measured_w,
                                         float measured_h);

    struct TableGroupLayout {
        uint32_t slot = 0;
        std::vector<uint32_t> child_slots;
    };

    struct TableLayoutBinding {
        uint32_t table_slot = 0;
        std::vector<TableGroupLayout> rows;   // <tr> -> cell slots
        std::vector<TableGroupLayout> groups; // <thead>/<tbody>/<tfoot> -> row slots
    };

    static void mediaEventTrampoline(void* user_data,
                                     DongNodeHandle target,
                                     DongUiEventKind kind,
                                     double current_time,
                                     double duration);
    static void animEventTrampoline(void* user_data,
                                    DongNodeHandle target,
                                    DongUiEventKind kind);

    DongTaffyNode syncTableSubtree(uint32_t slot,
                                   DongTaffyStyle& ts,
                                   std::vector<DongTaffyNode>* splice_into);
    void shiftSubtreeAbsBoxes(uint32_t slot, float dx, float dy) noexcept;
    void closeSelectPopup() noexcept;
    bool commitSelectOption(DongNodeHandle select_node, int32_t index);

    void resetDocumentAndStyles();
    void collectStylesheetsFromDom();
    void collectStylesheetsRecursive(DongNodeHandle node);
    void ensureStyleSlots(uint32_t slot);
    void ensureLayoutSlots(uint32_t slot);
    void recomputeSubtreeStyles(uint32_t slot,
                                uint32_t parent_style_slot,
                                dom::AncestorBloomFilter ancestor_bloom,
                                const std::unordered_map<std::string, std::string>* inherited_vars);
    void syncPseudoElement(DongNodeHandle host,
                           uint32_t host_slot,
                           uint8_t pseudo_kind,
                           dom::AncestorBloomFilter ancestor_bloom,
                           const dom::StyleResolveContext& rctx);
    void applyGridRawDecl(uint32_t slot,
                          DongPropertyId prop_id,
                          std::string_view raw_value);
    void fillTaffyStyle(uint32_t slot, DongTaffyStyle& out);
    DongTaffyNode syncTaffySubtree(uint32_t slot,
                                   std::vector<DongTaffyNode>* splice_into = nullptr,
                                   bool parent_is_flex = false);
    void readbackTaffyLayouts(uint32_t slot);
    void buildAbsoluteBoxesRecursive(uint32_t slot, float parent_x, float parent_y);
    void computeSubtreeScrollExtents(uint32_t slot,
                                     float origin_x,
                                     float origin_y,
                                     float& max_right,
                                     float& max_bottom) const noexcept;
    void refreshRootHandle();

    struct HitRect {
        float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
    };
    struct HitScrollFrame {
        HitRect viewport{};
        float scroll_x = 0.0f;
        float scroll_y = 0.0f;
    };
    bool isRootAxisScrollable(bool vertical) const noexcept;
    DongNodeHandle hitTestStackingContext(uint32_t slot,
                                          float test_x,
                                          float test_y,
                                          float inherited_tx,
                                          float inherited_ty,
                                          const HitRect& cb,
                                          const HitScrollFrame& sf,
                                          bool is_root_sc,
                                          bool is_real_sc,
                                          bool ignore_transparent_root) const noexcept;
    DongNodeHandle hitTestInFlowChildren(uint32_t parent_slot,
                                         float test_x,
                                         float test_y,
                                         float inherited_tx,
                                         float inherited_ty,
                                         const HitRect& cb,
                                         const HitScrollFrame& sf,
                                         bool ignore_transparent_root) const noexcept;
    DongNodeHandle hitTestRecursive(uint32_t slot,
                                    float test_x,
                                    float test_y,
                                    float inherited_tx,
                                    float inherited_ty,
                                    const HitRect& cb,
                                    const HitScrollFrame& sf,
                                    bool ignore_transparent_root) const noexcept;
    void setChainStateFlag(DongNodeHandle leaf, dom::ElementStateFlags flag, bool enabled);

    bool isSceneHandleValid(DongSceneNodeHandle h) const noexcept;
    void destroySceneSlotRecursive(uint32_t slot);

    DongView* public_handle_ = nullptr;
    uint32_t viewport_w_ = 800;
    uint32_t viewport_h_ = 600;
    std::string resource_root_;
    float root_font_size_ = 16.0f;
    uint64_t font_faces_epoch_ = 0;
    bool has_link_stylesheets_ = false;
    bool loaded_link_stylesheets_ = false;

    dom::DOMArena arena_;
    DongNodeHandle document_ = DONG_NODE_HANDLE_INVALID;
    DongNodeHandle root_ = DONG_NODE_HANDLE_INVALID;
    dom::StyleSheetV2 stylesheet_;
    dom::InlineStyleStore inline_styles_;

    // Indexed 1:1 by DOMArena node slot index.
    std::vector<dom::ComputedStyleCore> styles_;
    std::vector<dom::ComputedStyleCore> base_styles_;
    std::vector<GridStyleExtra> grid_extras_;
    std::vector<uint8_t> has_style_;
    std::vector<DongTaffyNode> taffy_nodes_;
    std::vector<DongTaffyLayout> cached_layouts_;
    std::vector<uint8_t> has_layout_;
    std::vector<AbsBox> abs_boxes_;
    std::unordered_map<uint32_t, std::pair<float, float>> scroll_offsets_;
    std::vector<AnonRowBinding> anon_row_bindings_;
    std::vector<TableLayoutBinding> table_bindings_;
    std::deque<TaffyMeasureCtx> measure_contexts_;

    media::VideoControllerV2 video_ctrl_;
    dom::AnimationControllerV2 anim_ctrl_;
    LiveReloaderV2 live_reloader_;
    std::vector<std::string> watched_css_paths_;
    bool video_dom_dirty_ = true;
    bool had_initial_cascade_ = false;

    DongTaffyTree* taffy_ = nullptr;
    DongMeasureTextCallback measure_cb_ = nullptr;
    void* measure_user_data_ = nullptr;
    BaselineCallback baseline_cb_ = nullptr;
    void* baseline_user_data_ = nullptr;

    // Per-View focus / modal / pointer / selection / dropdown state
    DongNodeHandle focused_node_ = DONG_NODE_HANDLE_INVALID;
    DongNodeHandle modal_dialog_ = DONG_NODE_HANDLE_INVALID;
    DongNodeHandle hovered_node_ = DONG_NODE_HANDLE_INVALID;
    DongNodeHandle active_node_ = DONG_NODE_HANDLE_INVALID;
    DongNodeHandle open_select_ = DONG_NODE_HANDLE_INVALID;
    int32_t select_highlight_idx_ = -1;
    size_t caret_pos_ = 0;
    size_t sel_anchor_ = 0;
    uint8_t key_mods_ = 0;
    int32_t last_mouse_x_ = 0;
    int32_t last_mouse_y_ = 0;
    uint8_t mouse_buttons_ = 0;
    uint64_t focus_epoch_ = 0;

    // Events
    DongUiEventCallback event_cb_ = nullptr;
    void* event_user_data_ = nullptr;
    uint64_t next_listener_id_ = 1;
    std::vector<EventListenerV2> listeners_;
    std::vector<DongUiEvent> pending_events_;
    std::vector<DongUiEvent> poll_queue_;

    // SceneGraphV2
    std::vector<SceneNodeV2> scene_nodes_; // slot 0 reserved sentinel
    std::vector<uint32_t> scene_free_slots_;
    std::unordered_map<std::string, uint32_t> scene_name_map_;

    // DirectDraw quad & text stream
    std::vector<DongQuadInstance> direct_quads_;
    std::vector<DirectDrawBatchV2> direct_batches_;
    std::vector<DirectDrawTextV2> direct_texts_;

    bool styles_dirty_ = true;
    bool layout_dirty_ = true;
    bool dirty_ = true;
};

} // namespace dong::core

// Concrete opaque C handle definition wrapping DongViewV2.
struct DongView {
    dong::core::DongViewV2 impl;
    DongView(uint32_t w, uint32_t h) : impl(this, w, h) {}
};

#endif // __cplusplus
