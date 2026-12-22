/*
 * dong_taffy.h - Minimal C ABI wrapper around Taffy 0.17.0 layout engine.
 *
 * Units:
 *   - Lengths are in caller-defined units (typically logical px).
 *   - Percentages are fractional values in [0.0, 1.0] (0.5 == 50%).
 *   - Undefined / None known dimensions in measure callbacks are NAN.
 *   - Aspect ratio is width / height; NAN or <= 0.0 means unset.
 *
 * Safety:
 *   - Every function validates NULL pointers and generational node handles.
 *   - Zero panics cross the FFI boundary.
 *
 * Linking (Linux/ELF, no_std+alloc staticlib):
 *   - strip_builtins.py removes Rust's bundled compiler_builtins objects from the
 *     staticlib; link standard libc and libm (-lm) alongside the stripped archive.
 */

#ifndef DONG_TAFFY_H
#define DONG_TAFFY_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32) && defined(DONG_TAFFY_SHARED)
#  define DONG_TAFFY_API __declspec(dllexport)
#else
#  define DONG_TAFFY_API
#endif

/* Opaque layout tree handle. */
typedef struct DongTaffyTree DongTaffyTree;

/* Generational node handle: (generation << 32) | index. 0 is always invalid. */
typedef uint64_t DongTaffyNode;
#define DONG_TAFFY_INVALID_NODE ((DongTaffyNode)0u)

typedef enum DongTaffyResult {
    DONG_TAFFY_OK = 0,
    DONG_TAFFY_ERR_NULL_PTR = 1,
    DONG_TAFFY_ERR_INVALID_NODE = 2,
    DONG_TAFFY_ERR_INDEX_OUT_OF_BOUNDS = 3,
    DONG_TAFFY_ERR_NOT_A_CHILD = 4,
    DONG_TAFFY_ERR_CYCLE = 5,
    DONG_TAFFY_ERR_DUPLICATE_CHILD = 6,
    DONG_TAFFY_ERR_TAFFY = 7
} DongTaffyResult;

typedef enum DongTaffyDisplay {
    DONG_TAFFY_DISPLAY_FLEX = 0,
    DONG_TAFFY_DISPLAY_BLOCK = 1,
    DONG_TAFFY_DISPLAY_GRID = 2,
    DONG_TAFFY_DISPLAY_FLOW_ROOT = 3,
    DONG_TAFFY_DISPLAY_NONE = 4
} DongTaffyDisplay;

typedef enum DongTaffyBoxSizing {
    DONG_TAFFY_BOX_SIZING_BORDER_BOX = 0,
    DONG_TAFFY_BOX_SIZING_CONTENT_BOX = 1
} DongTaffyBoxSizing;

typedef enum DongTaffyOverflow {
    DONG_TAFFY_OVERFLOW_VISIBLE = 0,
    DONG_TAFFY_OVERFLOW_CLIP = 1,
    DONG_TAFFY_OVERFLOW_HIDDEN = 2,
    DONG_TAFFY_OVERFLOW_SCROLL = 3
} DongTaffyOverflow;

typedef enum DongTaffyPosition {
    DONG_TAFFY_POSITION_STATIC = 0,
    DONG_TAFFY_POSITION_RELATIVE = 1,
    DONG_TAFFY_POSITION_ABSOLUTE = 2,
    DONG_TAFFY_POSITION_FIXED = 3,
    DONG_TAFFY_POSITION_STICKY = 4
} DongTaffyPosition;

typedef enum DongTaffyFlexDirection {
    DONG_TAFFY_FLEX_ROW = 0,
    DONG_TAFFY_FLEX_COLUMN = 1,
    DONG_TAFFY_FLEX_ROW_REVERSE = 2,
    DONG_TAFFY_FLEX_COLUMN_REVERSE = 3
} DongTaffyFlexDirection;

typedef enum DongTaffyFlexWrap {
    DONG_TAFFY_FLEX_NOWRAP = 0,
    DONG_TAFFY_FLEX_WRAP = 1,
    DONG_TAFFY_FLEX_WRAP_REVERSE = 2
} DongTaffyFlexWrap;

typedef enum DongTaffyAlignItems {
    DONG_TAFFY_ALIGN_ITEMS_NORMAL = 0,
    DONG_TAFFY_ALIGN_ITEMS_START = 1,
    DONG_TAFFY_ALIGN_ITEMS_END = 2,
    DONG_TAFFY_ALIGN_ITEMS_FLEX_START = 3,
    DONG_TAFFY_ALIGN_ITEMS_FLEX_END = 4,
    DONG_TAFFY_ALIGN_ITEMS_SELF_START = 5,
    DONG_TAFFY_ALIGN_ITEMS_SELF_END = 6,
    DONG_TAFFY_ALIGN_ITEMS_CENTER = 7,
    DONG_TAFFY_ALIGN_ITEMS_BASELINE = 8,
    DONG_TAFFY_ALIGN_ITEMS_STRETCH = 9
} DongTaffyAlignItems;

typedef enum DongTaffyAlignSelf {
    DONG_TAFFY_ALIGN_SELF_AUTO = 0,
    DONG_TAFFY_ALIGN_SELF_START = 1,
    DONG_TAFFY_ALIGN_SELF_END = 2,
    DONG_TAFFY_ALIGN_SELF_FLEX_START = 3,
    DONG_TAFFY_ALIGN_SELF_FLEX_END = 4,
    DONG_TAFFY_ALIGN_SELF_SELF_START = 5,
    DONG_TAFFY_ALIGN_SELF_SELF_END = 6,
    DONG_TAFFY_ALIGN_SELF_CENTER = 7,
    DONG_TAFFY_ALIGN_SELF_BASELINE = 8,
    DONG_TAFFY_ALIGN_SELF_STRETCH = 9,
    DONG_TAFFY_ALIGN_SELF_NORMAL = 10
} DongTaffyAlignSelf;

typedef enum DongTaffyAlignContent {
    DONG_TAFFY_ALIGN_CONTENT_NORMAL = 0,
    DONG_TAFFY_ALIGN_CONTENT_START = 1,
    DONG_TAFFY_ALIGN_CONTENT_END = 2,
    DONG_TAFFY_ALIGN_CONTENT_FLEX_START = 3,
    DONG_TAFFY_ALIGN_CONTENT_FLEX_END = 4,
    DONG_TAFFY_ALIGN_CONTENT_CENTER = 5,
    DONG_TAFFY_ALIGN_CONTENT_STRETCH = 6,
    DONG_TAFFY_ALIGN_CONTENT_SPACE_BETWEEN = 7,
    DONG_TAFFY_ALIGN_CONTENT_SPACE_EVENLY = 8,
    DONG_TAFFY_ALIGN_CONTENT_SPACE_AROUND = 9
} DongTaffyAlignContent;

typedef enum DongTaffyLengthKind {
    DONG_TAFFY_LENGTH_AUTO = 0,
    DONG_TAFFY_LENGTH_PX = 1,
    DONG_TAFFY_LENGTH_PERCENT = 2, /* [0.0, 1.0] */
    DONG_TAFFY_LENGTH_MIN_CONTENT = 3,
    DONG_TAFFY_LENGTH_MAX_CONTENT = 4,
    DONG_TAFFY_LENGTH_FIT_CONTENT_PX = 5,
    DONG_TAFFY_LENGTH_FIT_CONTENT_PERCENT = 6,
    DONG_TAFFY_LENGTH_FIT_CONTENT = 7,
    DONG_TAFFY_LENGTH_STRETCH = 8
} DongTaffyLengthKind;

typedef enum DongTaffyTrackBoundKind {
    DONG_TAFFY_TRACK_AUTO = 0,
    DONG_TAFFY_TRACK_PX = 1,
    DONG_TAFFY_TRACK_PERCENT = 2,             /* [0.0, 1.0] */
    DONG_TAFFY_TRACK_FR = 3,                  /* max bound only; treated as auto if used as min */
    DONG_TAFFY_TRACK_MIN_CONTENT = 4,
    DONG_TAFFY_TRACK_MAX_CONTENT = 5,
    DONG_TAFFY_TRACK_FIT_CONTENT_PX = 6,      /* max bound only; treated as auto if used as min */
    DONG_TAFFY_TRACK_FIT_CONTENT_PERCENT = 7  /* max bound only; treated as auto if used as min */
} DongTaffyTrackBoundKind;

typedef enum DongTaffyRepeatKind {
    DONG_TAFFY_REPEAT_SINGLE = 0,
    DONG_TAFFY_REPEAT_COUNT = 1,
    DONG_TAFFY_REPEAT_AUTO_FILL = 2,
    DONG_TAFFY_REPEAT_AUTO_FIT = 3
} DongTaffyRepeatKind;

typedef enum DongTaffyGridAutoFlow {
    DONG_TAFFY_GRID_FLOW_ROW = 0,
    DONG_TAFFY_GRID_FLOW_COLUMN = 1,
    DONG_TAFFY_GRID_FLOW_ROW_DENSE = 2,
    DONG_TAFFY_GRID_FLOW_COLUMN_DENSE = 3
} DongTaffyGridAutoFlow;

typedef enum DongTaffyGridPlacementKind {
    DONG_TAFFY_GRID_PLACEMENT_AUTO = 0,
    DONG_TAFFY_GRID_PLACEMENT_LINE = 1,
    DONG_TAFFY_GRID_PLACEMENT_SPAN = 2
} DongTaffyGridPlacementKind;

typedef enum DongTaffyAvailableSpaceKind {
    DONG_TAFFY_AVAILABLE_DEFINITE = 0,
    DONG_TAFFY_AVAILABLE_MIN_CONTENT = 1,
    DONG_TAFFY_AVAILABLE_MAX_CONTENT = 2
} DongTaffyAvailableSpaceKind;

typedef struct DongTaffyPoint {
    float x;
    float y;
} DongTaffyPoint;

typedef struct DongTaffySize {
    float width;
    float height;
} DongTaffySize;

typedef struct DongTaffyRect {
    float left;
    float right;
    float top;
    float bottom;
} DongTaffyRect;

typedef struct DongTaffyLength {
    uint8_t kind; /* DongTaffyLengthKind */
    uint8_t _pad[3];
    float value;
} DongTaffyLength;

typedef struct DongTaffySizeLength {
    DongTaffyLength width;
    DongTaffyLength height;
} DongTaffySizeLength;

typedef struct DongTaffyRectLength {
    DongTaffyLength left;
    DongTaffyLength right;
    DongTaffyLength top;
    DongTaffyLength bottom;
} DongTaffyRectLength;

typedef struct DongTaffyTrackBound {
    uint8_t kind; /* DongTaffyTrackBoundKind */
    uint8_t _pad[3];
    float value;
} DongTaffyTrackBound;

typedef struct DongTaffyTrackSizing {
    DongTaffyTrackBound min;
    DongTaffyTrackBound max;
} DongTaffyTrackSizing;

typedef struct DongTaffyGridTemplateComponent {
    uint8_t kind;          /* DongTaffyRepeatKind */
    uint8_t _pad;
    uint16_t repeat_count; /* used when kind == DONG_TAFFY_REPEAT_COUNT */
    uint32_t _pad2;
    DongTaffyTrackSizing single;        /* used when kind == DONG_TAFFY_REPEAT_SINGLE */
    const DongTaffyTrackSizing* tracks; /* used when kind != DONG_TAFFY_REPEAT_SINGLE */
    size_t track_count;
} DongTaffyGridTemplateComponent;

typedef struct DongTaffyGridPlacement {
    uint8_t kind; /* DongTaffyGridPlacementKind */
    uint8_t _pad;
    int16_t value; /* 1-based line (negative allowed) for LINE; span >= 1 for SPAN */
} DongTaffyGridPlacement;

typedef struct DongTaffyGridLine {
    DongTaffyGridPlacement start;
    DongTaffyGridPlacement end;
} DongTaffyGridLine;

/*
 * Typed layout style descriptor copied into Taffy on node creation / set_style.
 * Call dong_taffy_style_init() before overriding fields so defaults (flex_shrink = 1.0,
 * margin = 0px, aspect_ratio = NAN, sizes = auto) match CSS / Taffy conventions.
 * Track slice pointers only need to remain valid for the duration of the FFI call.
 */
typedef struct DongTaffyStyle {
    uint8_t display;         /* DongTaffyDisplay */
    uint8_t box_sizing;      /* DongTaffyBoxSizing */
    uint8_t overflow_x;      /* DongTaffyOverflow */
    uint8_t overflow_y;      /* DongTaffyOverflow */
    uint8_t position;        /* DongTaffyPosition */
    uint8_t flex_direction;  /* DongTaffyFlexDirection */
    uint8_t flex_wrap;       /* DongTaffyFlexWrap */
    uint8_t grid_auto_flow;  /* DongTaffyGridAutoFlow */
    uint8_t align_items;     /* DongTaffyAlignItems */
    uint8_t align_self;      /* DongTaffyAlignSelf */
    uint8_t align_content;   /* DongTaffyAlignContent */
    uint8_t justify_items;   /* DongTaffyAlignItems */
    uint8_t justify_self;    /* DongTaffyAlignSelf */
    uint8_t justify_content; /* DongTaffyAlignContent */
    uint8_t item_is_replaced;
    uint8_t _reserved;

    float scrollbar_width;
    float aspect_ratio; /* width / height; NAN or <= 0.0 means unset */
    float flex_grow;
    float flex_shrink;

    DongTaffyLength flex_basis;
    DongTaffySizeLength size;
    DongTaffySizeLength min_size;
    DongTaffySizeLength max_size;
    DongTaffyRectLength inset;
    DongTaffyRectLength margin;
    DongTaffyRectLength padding;
    DongTaffyRectLength border;
    DongTaffySizeLength gap; /* width = column-gap, height = row-gap */

    DongTaffyGridLine grid_row;
    DongTaffyGridLine grid_column;

    const DongTaffyGridTemplateComponent* grid_template_columns;
    size_t grid_template_columns_len;
    const DongTaffyGridTemplateComponent* grid_template_rows;
    size_t grid_template_rows_len;
    const DongTaffyTrackSizing* grid_auto_columns;
    size_t grid_auto_columns_len;
    const DongTaffyTrackSizing* grid_auto_rows;
    size_t grid_auto_rows_len;
} DongTaffyStyle;

typedef struct DongTaffyLayout {
    uint32_t order;
    DongTaffyPoint location;
    DongTaffySize size;
    /* Taffy 0.17 scrollable overflow extent relative to padding-box origin (right, bottom). */
    DongTaffySize content_size;
    DongTaffySize scroll_size;
    DongTaffySize scrollbar_size;
    DongTaffyRect margin;
    DongTaffyRect padding;
    DongTaffyRect border;
} DongTaffyLayout;

/*
 * Leaf measurement callback.
 * Invoked for leaf nodes created with a non-NULL node_context (or assigned one via
 * dong_taffy_set_node_context). known_w / known_h are NAN when unconstrained.
 * avail_w / avail_h hold the pixel extent when the corresponding kind is DEFINITE, or 0.0f.
 */
typedef void (*DongTaffyMeasureFn)(
    void* node_context,
    float known_w,
    float known_h,
    float avail_w,
    float avail_h,
    DongTaffyAvailableSpaceKind w_kind,
    DongTaffyAvailableSpaceKind h_kind,
    DongTaffySize* out_size);

/* Optional leaf baseline callback returning alphabetic first-line baseline Y (px from top), or < 0 / NAN if none. */
typedef float (*DongTaffyBaselineFn)(
    void* node_context,
    float measured_width,
    float measured_height);

/* ABI layout checks. */
#if defined(__cplusplus)
#  define DONG_TAFFY_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#  define DONG_TAFFY_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
#else
#  define DONG_TAFFY_STATIC_ASSERT(cond, msg)
#endif

DONG_TAFFY_STATIC_ASSERT(sizeof(DongTaffyLength) == 8, "DongTaffyLength size mismatch");
DONG_TAFFY_STATIC_ASSERT(sizeof(DongTaffyTrackBound) == 8, "DongTaffyTrackBound size mismatch");
DONG_TAFFY_STATIC_ASSERT(sizeof(DongTaffyTrackSizing) == 16, "DongTaffyTrackSizing size mismatch");
DONG_TAFFY_STATIC_ASSERT(sizeof(DongTaffyGridPlacement) == 4, "DongTaffyGridPlacement size mismatch");
DONG_TAFFY_STATIC_ASSERT(sizeof(DongTaffyGridLine) == 8, "DongTaffyGridLine size mismatch");
DONG_TAFFY_STATIC_ASSERT(sizeof(DongTaffyGridTemplateComponent) == (sizeof(void*) == 8 ? 40 : 32),
                         "DongTaffyGridTemplateComponent size mismatch");
DONG_TAFFY_STATIC_ASSERT(sizeof(DongTaffyStyle) == (sizeof(void*) == 8 ? 312 : 280),
                         "DongTaffyStyle size mismatch");
DONG_TAFFY_STATIC_ASSERT(sizeof(DongTaffyLayout) == 92, "DongTaffyLayout size mismatch");
DONG_TAFFY_STATIC_ASSERT(sizeof(DongTaffyAvailableSpaceKind) == 4,
                         "DongTaffyAvailableSpaceKind size mismatch");

/* --- Style initialization --- */
DONG_TAFFY_API void dong_taffy_style_init(DongTaffyStyle* out_style);

/* --- Arena / tree lifecycle --- */
DONG_TAFFY_API DongTaffyTree* dong_taffy_create(void);
DONG_TAFFY_API void dong_taffy_destroy(DongTaffyTree* tree);
DONG_TAFFY_API void dong_taffy_clear(DongTaffyTree* tree);
DONG_TAFFY_API void dong_taffy_set_rounding(DongTaffyTree* tree, int enabled);
DONG_TAFFY_API void dong_taffy_set_measure_fn(DongTaffyTree* tree, DongTaffyMeasureFn measure_fn);
DONG_TAFFY_API void dong_taffy_set_baseline_fn(DongTaffyTree* tree, DongTaffyBaselineFn baseline_fn);
DONG_TAFFY_API size_t dong_taffy_total_node_count(const DongTaffyTree* tree);

/* --- Node management --- */
DONG_TAFFY_API DongTaffyNode dong_taffy_new_leaf(DongTaffyTree* tree, const DongTaffyStyle* style);
DONG_TAFFY_API DongTaffyNode dong_taffy_new_leaf_with_context(DongTaffyTree* tree,
                                                              const DongTaffyStyle* style,
                                                              void* node_context);
DONG_TAFFY_API DongTaffyNode dong_taffy_new_with_children(DongTaffyTree* tree,
                                                          const DongTaffyStyle* style,
                                                          const DongTaffyNode* children,
                                                          size_t child_count);
DONG_TAFFY_API DongTaffyResult dong_taffy_set_style(DongTaffyTree* tree,
                                                    DongTaffyNode node,
                                                    const DongTaffyStyle* style);
DONG_TAFFY_API DongTaffyResult dong_taffy_set_node_context(DongTaffyTree* tree,
                                                           DongTaffyNode node,
                                                           void* node_context);
DONG_TAFFY_API DongTaffyResult dong_taffy_add_child(DongTaffyTree* tree,
                                                    DongTaffyNode parent,
                                                    DongTaffyNode child);
DONG_TAFFY_API DongTaffyResult dong_taffy_insert_child_at(DongTaffyTree* tree,
                                                          DongTaffyNode parent,
                                                          size_t index,
                                                          DongTaffyNode child);
DONG_TAFFY_API DongTaffyResult dong_taffy_remove_child(DongTaffyTree* tree,
                                                       DongTaffyNode parent,
                                                       DongTaffyNode child);
DONG_TAFFY_API DongTaffyResult dong_taffy_remove(DongTaffyTree* tree, DongTaffyNode node);
DONG_TAFFY_API DongTaffyResult dong_taffy_set_children(DongTaffyTree* tree,
                                                       DongTaffyNode parent,
                                                       const DongTaffyNode* children,
                                                       size_t child_count);
DONG_TAFFY_API DongTaffyResult dong_taffy_mark_dirty(DongTaffyTree* tree, DongTaffyNode node);
DONG_TAFFY_API DongTaffyResult dong_taffy_is_dirty(const DongTaffyTree* tree,
                                                   DongTaffyNode node,
                                                   int* out_dirty);

/* --- Layout computation and readback --- */
/* Passing NAN or +INFINITY for avail_w/avail_h maps to MaxContent; -INFINITY maps to MinContent. */
DONG_TAFFY_API DongTaffyResult dong_taffy_compute_layout(DongTaffyTree* tree,
                                                         DongTaffyNode root,
                                                         float avail_w,
                                                         float avail_h);
DONG_TAFFY_API DongTaffyResult dong_taffy_compute_layout_with_measure(DongTaffyTree* tree,
                                                                      DongTaffyNode root,
                                                                      float avail_w,
                                                                      float avail_h,
                                                                      DongTaffyMeasureFn measure_fn);
DONG_TAFFY_API DongTaffyResult dong_taffy_get_layout(const DongTaffyTree* tree,
                                                     DongTaffyNode node,
                                                     DongTaffyLayout* out_layout);

/* --- Convenience inline builders --- */
static inline DongTaffyLength dong_taffy_auto(void) {
    DongTaffyLength v = {DONG_TAFFY_LENGTH_AUTO, {0, 0, 0}, 0.0f};
    return v;
}

static inline DongTaffyLength dong_taffy_px(float px) {
    DongTaffyLength v = {DONG_TAFFY_LENGTH_PX, {0, 0, 0}, px};
    return v;
}

static inline DongTaffyLength dong_taffy_percent(float frac) {
    DongTaffyLength v = {DONG_TAFFY_LENGTH_PERCENT, {0, 0, 0}, frac};
    return v;
}

static inline DongTaffyTrackBound dong_taffy_bound_auto(void) {
    DongTaffyTrackBound v = {DONG_TAFFY_TRACK_AUTO, {0, 0, 0}, 0.0f};
    return v;
}

static inline DongTaffyTrackBound dong_taffy_bound_px(float px) {
    DongTaffyTrackBound v = {DONG_TAFFY_TRACK_PX, {0, 0, 0}, px};
    return v;
}

static inline DongTaffyTrackBound dong_taffy_bound_percent(float frac) {
    DongTaffyTrackBound v = {DONG_TAFFY_TRACK_PERCENT, {0, 0, 0}, frac};
    return v;
}

static inline DongTaffyTrackBound dong_taffy_bound_fr(float fr) {
    DongTaffyTrackBound v = {DONG_TAFFY_TRACK_FR, {0, 0, 0}, fr};
    return v;
}

static inline DongTaffyTrackBound dong_taffy_bound_min_content(void) {
    DongTaffyTrackBound v = {DONG_TAFFY_TRACK_MIN_CONTENT, {0, 0, 0}, 0.0f};
    return v;
}

static inline DongTaffyTrackBound dong_taffy_bound_max_content(void) {
    DongTaffyTrackBound v = {DONG_TAFFY_TRACK_MAX_CONTENT, {0, 0, 0}, 0.0f};
    return v;
}

static inline DongTaffyTrackSizing dong_taffy_track_minmax(DongTaffyTrackBound min_b,
                                                           DongTaffyTrackBound max_b) {
    DongTaffyTrackSizing t = {min_b, max_b};
    return t;
}

static inline DongTaffyTrackSizing dong_taffy_track_px(float px) {
    return dong_taffy_track_minmax(dong_taffy_bound_px(px), dong_taffy_bound_px(px));
}

static inline DongTaffyTrackSizing dong_taffy_track_percent(float frac) {
    return dong_taffy_track_minmax(dong_taffy_bound_percent(frac), dong_taffy_bound_percent(frac));
}

static inline DongTaffyTrackSizing dong_taffy_track_fr(float fr) {
    return dong_taffy_track_minmax(dong_taffy_bound_auto(), dong_taffy_bound_fr(fr));
}

static inline DongTaffyTrackSizing dong_taffy_track_auto(void) {
    return dong_taffy_track_minmax(dong_taffy_bound_auto(), dong_taffy_bound_auto());
}

static inline DongTaffyTrackSizing dong_taffy_track_min_content(void) {
    return dong_taffy_track_minmax(dong_taffy_bound_min_content(), dong_taffy_bound_min_content());
}

static inline DongTaffyTrackSizing dong_taffy_track_max_content(void) {
    return dong_taffy_track_minmax(dong_taffy_bound_max_content(), dong_taffy_bound_max_content());
}

static inline DongTaffyGridTemplateComponent dong_taffy_grid_single(DongTaffyTrackSizing track) {
    DongTaffyGridTemplateComponent c;
    c.kind = DONG_TAFFY_REPEAT_SINGLE;
    c._pad = 0;
    c.repeat_count = 0;
    c._pad2 = 0;
    c.single = track;
    c.tracks = NULL;
    c.track_count = 0;
    return c;
}

static inline DongTaffyGridTemplateComponent dong_taffy_grid_repeat_count(
    uint16_t count,
    const DongTaffyTrackSizing* tracks,
    size_t track_count) {
    DongTaffyGridTemplateComponent c;
    c.kind = DONG_TAFFY_REPEAT_COUNT;
    c._pad = 0;
    c.repeat_count = count;
    c._pad2 = 0;
    c.single = dong_taffy_track_auto();
    c.tracks = tracks;
    c.track_count = track_count;
    return c;
}

static inline DongTaffyGridTemplateComponent dong_taffy_grid_repeat_auto_fill(
    const DongTaffyTrackSizing* tracks,
    size_t track_count) {
    DongTaffyGridTemplateComponent c;
    c.kind = DONG_TAFFY_REPEAT_AUTO_FILL;
    c._pad = 0;
    c.repeat_count = 0;
    c._pad2 = 0;
    c.single = dong_taffy_track_auto();
    c.tracks = tracks;
    c.track_count = track_count;
    return c;
}

static inline DongTaffyGridTemplateComponent dong_taffy_grid_repeat_auto_fit(
    const DongTaffyTrackSizing* tracks,
    size_t track_count) {
    DongTaffyGridTemplateComponent c;
    c.kind = DONG_TAFFY_REPEAT_AUTO_FIT;
    c._pad = 0;
    c.repeat_count = 0;
    c._pad2 = 0;
    c.single = dong_taffy_track_auto();
    c.tracks = tracks;
    c.track_count = track_count;
    return c;
}

static inline DongTaffyGridPlacement dong_taffy_placement_auto(void) {
    DongTaffyGridPlacement p = {DONG_TAFFY_GRID_PLACEMENT_AUTO, 0, 0};
    return p;
}

static inline DongTaffyGridPlacement dong_taffy_placement_line(int16_t line) {
    DongTaffyGridPlacement p = {DONG_TAFFY_GRID_PLACEMENT_LINE, 0, line};
    return p;
}

static inline DongTaffyGridPlacement dong_taffy_placement_span(uint16_t span) {
    uint16_t clamped = (span == 0u) ? 1u : (span > 32767u ? 32767u : span);
    DongTaffyGridPlacement p = {DONG_TAFFY_GRID_PLACEMENT_SPAN, 0, (int16_t)clamped};
    return p;
}

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* DONG_TAFFY_H */
