/**
 * @file dong_dom_abi.h
 * @brief Cross-language C11/C++20 ABI primitives for Dong DOMArena and styles.
 *
 * Designed as the zero-marshal, fixed-layout value/handle boundary aligned with
 * tsfg (`Handle<T> { index: u32, generation: u32 }`, `StringView { ptr, len }`,
 * `Span<T> { ptr, len }`, `bool` as `uint8_t`, fixed-width integer enums).
 *
 * Strictly standalone: no SDL, QuickJS, Lexbor, or C++ standard library deps.
 */

#ifndef DONG_DOM_ABI_H
#define DONG_DOM_ABI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * DLL export/import and portability macros
 * ============================================================================ */

#ifndef DONG_API
#if defined(_WIN32) || defined(_WIN64)
    #ifdef DONG_BUILDING_DLL
        #define DONG_API __declspec(dllexport)
    #elif defined(DONG_STATIC)
        #define DONG_API
    #else
        #define DONG_API __declspec(dllimport)
    #endif
#else
    #define DONG_API __attribute__((visibility("default")))
#endif
#endif

#if defined(__cplusplus)
    #define DONG_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
    #define DONG_ALIGNOF(T) alignof(T)
#else
    #define DONG_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
    #define DONG_ALIGNOF(T) _Alignof(T)
#endif

/* ============================================================================
 * ABI version and target invariants
 * ============================================================================ */

#define DONG_DOM_ABI_VERSION 1u

/* ============================================================================
 * Opaque per-view DOMArena owner handle
 * ============================================================================ */

typedef struct DongView DongView;

/* ============================================================================
 * Fixed-width ABI scalar aliases
 * ============================================================================ */

/** ABI boolean: strictly 0 (false) or 1 (true), matching tsfg `bool` ABI rule. */
typedef uint8_t DongBool;
#define DONG_FALSE ((DongBool)0u)
#define DONG_TRUE  ((DongBool)1u)

/** Interned UTF-8 atom identifier (tag names, IDs, classes, attr names). */
typedef uint32_t DongAtomId;
#define DONG_ATOM_INVALID ((DongAtomId)0u)

/** Packed sRGB color in CSS hex order: 0xRRGGBBAA (R=31..24, G=23..16, B=15..8, A=7..0). */
typedef uint32_t DongColorRgba8;
#define DONG_RGBA8(r, g, b, a) \
    ((((uint32_t)(uint8_t)(r)) << 24) | (((uint32_t)(uint8_t)(g)) << 16) | \
     (((uint32_t)(uint8_t)(b)) << 8)  | ((uint32_t)(uint8_t)(a)))
#define DONG_RGBA8_R(c) ((uint8_t)(((uint32_t)(c) >> 24) & 0xFFu))
#define DONG_RGBA8_G(c) ((uint8_t)(((uint32_t)(c) >> 16) & 0xFFu))
#define DONG_RGBA8_B(c) ((uint8_t)(((uint32_t)(c) >> 8)  & 0xFFu))
#define DONG_RGBA8_A(c) ((uint8_t)(((uint32_t)(c))       & 0xFFu))

/* ============================================================================
 * Result / error codes (fixed int32_t storage; matches dong_result_t on 0..4, 255)
 * ============================================================================ */

typedef int32_t DongResult;

enum DongResultCode {
    DONG_RESULT_OK                     = 0,
    DONG_RESULT_ERR_INVALID_ARG        = 1,
    DONG_RESULT_ERR_VERSION_MISMATCH   = 2,
    DONG_RESULT_ERR_PLUGIN_MISSING_CAP = 3,
    DONG_RESULT_ERR_NOT_IMPLEMENTED    = 4,

    DONG_RESULT_ERR_STALE_HANDLE       = 5,  /* Generation mismatch (node destroyed/reused) */
    DONG_RESULT_ERR_INVALID_HANDLE     = 6,  /* Zero handle or index out of arena range */
    DONG_RESULT_ERR_OUT_OF_BOUNDS      = 7,  /* Slice/offset/count exceeds backing span */
    DONG_RESULT_ERR_NOT_FOUND          = 8,  /* Element/atom/attribute/property not found */
    DONG_RESULT_ERR_OUT_OF_MEMORY      = 9,  /* Arena or backing buffer exhausted */
    DONG_RESULT_ERR_BUFFER_TOO_SMALL   = 10, /* Caller-provided output buffer too small */
    DONG_RESULT_ERR_CYCLE_DETECTED     = 11, /* Attempted to reparent node under descendant */
    DONG_RESULT_ERR_WRONG_VIEW         = 12, /* Cross-view handle operation rejected */
    DONG_RESULT_ERR_INVALID_PROPERTY   = 13, /* Unknown DongPropertyId or DongScenePropId */
    DONG_RESULT_ERR_TYPE_MISMATCH      = 14, /* Wrong value kind for target node/property */
    DONG_RESULT_ERR_READ_ONLY          = 15, /* Mutation disallowed during read-only phase */
    DONG_RESULT_ERR_ABI_HASH_MISMATCH  = 16, /* Caller schema hash differs from library */

    DONG_RESULT_ERR_INTERNAL           = 255
};

/* ============================================================================
 * Generational handle (matches tsfg `Handle<T> { index: u32, generation: u32 }`)
 * ============================================================================ */

typedef struct DongNodeHandle {
    uint32_t index;      /* Slot index inside the owning DongView's DOMArena */
    uint32_t generation; /* 0 = invalid/empty; 0xFFFFFFFF = batch temp handle */
} DongNodeHandle;

#define DONG_NODE_HANDLE_TEMP_GEN 0xFFFFFFFFu

#if defined(__cplusplus)
    #define DONG_NODE_HANDLE_INVALID DongNodeHandle{0u, 0u}
#else
    #define DONG_NODE_HANDLE_INVALID ((DongNodeHandle){0u, 0u})
#endif

/** Generational handle for SceneGraph nodes (layout-identical, nominally distinct). */
typedef struct DongSceneNodeHandle {
    uint32_t index;
    uint32_t generation;
} DongSceneNodeHandle;

#if defined(__cplusplus)
    #define DONG_SCENE_NODE_HANDLE_INVALID DongSceneNodeHandle{0u, 0u}
#else
    #define DONG_SCENE_NODE_HANDLE_INVALID ((DongSceneNodeHandle){0u, 0u})
#endif

/* ============================================================================
 * StringView and Span<T> / ReadSpan<T> borrowed views
 * ============================================================================ */

/** Immutable borrowed UTF-8 slice (not required to be null-terminated). */
typedef struct DongStringView {
    const char* ptr;
    size_t len;
} DongStringView;

#if defined(__cplusplus)
    #define DONG_STRING_VIEW_EMPTY DongStringView{nullptr, 0u}
#else
    #define DONG_STRING_VIEW_EMPTY ((DongStringView){NULL, 0u})
#endif

#define DONG_DEFINE_SPAN_PAIR(Name, ElemType) \
    typedef struct DongSpan_##Name {          \
        ElemType* ptr;                        \
        size_t len;                           \
    } DongSpan_##Name;                        \
    typedef struct DongReadSpan_##Name {      \
        const ElemType* ptr;                  \
        size_t len;                           \
    } DongReadSpan_##Name

DONG_DEFINE_SPAN_PAIR(u8, uint8_t);
DONG_DEFINE_SPAN_PAIR(char, char);
DONG_DEFINE_SPAN_PAIR(i32, int32_t);
DONG_DEFINE_SPAN_PAIR(u32, uint32_t);
DONG_DEFINE_SPAN_PAIR(f32, float);
DONG_DEFINE_SPAN_PAIR(AtomId, DongAtomId);
DONG_DEFINE_SPAN_PAIR(NodeHandle, DongNodeHandle);
DONG_DEFINE_SPAN_PAIR(StringView, DongStringView);

/* ============================================================================
 * DOM node kind (fixed uint8_t storage)
 * ============================================================================ */

typedef uint8_t DongNodeKind;

enum DongNodeKindValue {
    DONG_NODE_INVALID           = 0,
    DONG_NODE_DOCUMENT          = 1,
    DONG_NODE_ELEMENT           = 2,
    DONG_NODE_TEXT              = 3,
    DONG_NODE_COMMENT           = 4,
    DONG_NODE_DOCUMENT_FRAGMENT = 5,
    DONG_NODE_PSEUDO_ELEMENT    = 6
};

/* ============================================================================
 * CSS property identifier (fixed uint16_t storage; append-only stability)
 * Covers all 250 properties registered in src/dom/css/css_property_handlers.cpp.
 * ============================================================================ */

typedef uint16_t DongPropertyId;

enum DongPropertyIdValue {
    DONG_PROP_NONE                        = 0,

    /* Display, position, box sizing (1..10) */
    DONG_PROP_DISPLAY                     = 1,
    DONG_PROP_POSITION                    = 2,
    DONG_PROP_WIDTH                       = 3,
    DONG_PROP_HEIGHT                      = 4,
    DONG_PROP_MIN_WIDTH                   = 5,
    DONG_PROP_MAX_WIDTH                   = 6,
    DONG_PROP_MIN_HEIGHT                  = 7,
    DONG_PROP_MAX_HEIGHT                  = 8,

    /* Margins (9..19) */
    DONG_PROP_MARGIN                      = 9,
    DONG_PROP_MARGIN_TOP                  = 10,
    DONG_PROP_MARGIN_RIGHT                = 11,
    DONG_PROP_MARGIN_BOTTOM               = 12,
    DONG_PROP_MARGIN_LEFT                 = 13,
    DONG_PROP_MARGIN_INLINE_START         = 14,
    DONG_PROP_MARGIN_INLINE_END           = 15,
    DONG_PROP_MARGIN_BLOCK_START          = 16,
    DONG_PROP_MARGIN_BLOCK_END            = 17,
    DONG_PROP_MARGIN_INLINE               = 18,
    DONG_PROP_MARGIN_BLOCK                = 19,

    /* Paddings (20..30) */
    DONG_PROP_PADDING                     = 20,
    DONG_PROP_PADDING_TOP                 = 21,
    DONG_PROP_PADDING_RIGHT               = 22,
    DONG_PROP_PADDING_BOTTOM              = 23,
    DONG_PROP_PADDING_LEFT                = 24,
    DONG_PROP_PADDING_INLINE_START        = 25,
    DONG_PROP_PADDING_INLINE_END          = 26,
    DONG_PROP_PADDING_BLOCK_START         = 27,
    DONG_PROP_PADDING_BLOCK_END           = 28,
    DONG_PROP_PADDING_INLINE              = 29,
    DONG_PROP_PADDING_BLOCK               = 30,

    /* Inset & stacking (31..36) */
    DONG_PROP_TOP                         = 31,
    DONG_PROP_RIGHT                       = 32,
    DONG_PROP_BOTTOM                      = 33,
    DONG_PROP_LEFT                        = 34,
    DONG_PROP_INSET                       = 35,
    DONG_PROP_Z_INDEX                     = 36,

    /* Color, background, replaced media, opacity (37..50) */
    DONG_PROP_COLOR                       = 37,
    DONG_PROP_BACKGROUND_COLOR            = 38,
    DONG_PROP_BACKGROUND_IMAGE            = 39,
    DONG_PROP_BACKGROUND                  = 40,
    DONG_PROP_BACKGROUND_SIZE             = 41,
    DONG_PROP_BACKGROUND_REPEAT           = 42,
    DONG_PROP_BACKGROUND_POSITION         = 43,
    DONG_PROP_BACKGROUND_ATTACHMENT       = 44,
    DONG_PROP_BACKGROUND_CLIP             = 45,
    DONG_PROP_BACKGROUND_ORIGIN           = 46,
    DONG_PROP_OBJECT_FIT                  = 47,
    DONG_PROP_OBJECT_POSITION             = 48,
    DONG_PROP_IMAGE_RENDERING             = 49,
    DONG_PROP_OPACITY                     = 50,

    /* Borders & border-radius (51..93) */
    DONG_PROP_BORDER                      = 51,
    DONG_PROP_BORDER_WIDTH                = 52,
    DONG_PROP_BORDER_COLOR                = 53,
    DONG_PROP_BORDER_STYLE                = 54,
    DONG_PROP_BORDER_TOP                  = 55,
    DONG_PROP_BORDER_RIGHT                = 56,
    DONG_PROP_BORDER_BOTTOM               = 57,
    DONG_PROP_BORDER_LEFT                 = 58,
    DONG_PROP_BORDER_INLINE               = 59,
    DONG_PROP_BORDER_BLOCK                = 60,
    DONG_PROP_BORDER_INLINE_START         = 61,
    DONG_PROP_BORDER_INLINE_END           = 62,
    DONG_PROP_BORDER_BLOCK_START          = 63,
    DONG_PROP_BORDER_BLOCK_END            = 64,
    DONG_PROP_BORDER_INLINE_START_WIDTH   = 65,
    DONG_PROP_BORDER_INLINE_END_WIDTH     = 66,
    DONG_PROP_BORDER_BLOCK_START_WIDTH    = 67,
    DONG_PROP_BORDER_BLOCK_END_WIDTH      = 68,
    DONG_PROP_BORDER_INLINE_START_COLOR   = 69,
    DONG_PROP_BORDER_INLINE_END_COLOR     = 70,
    DONG_PROP_BORDER_BLOCK_START_COLOR    = 71,
    DONG_PROP_BORDER_BLOCK_END_COLOR      = 72,
    DONG_PROP_BORDER_INLINE_START_STYLE   = 73,
    DONG_PROP_BORDER_INLINE_END_STYLE     = 74,
    DONG_PROP_BORDER_BLOCK_START_STYLE    = 75,
    DONG_PROP_BORDER_BLOCK_END_STYLE      = 76,
    DONG_PROP_BORDER_TOP_WIDTH            = 77,
    DONG_PROP_BORDER_RIGHT_WIDTH          = 78,
    DONG_PROP_BORDER_BOTTOM_WIDTH         = 79,
    DONG_PROP_BORDER_LEFT_WIDTH           = 80,
    DONG_PROP_BORDER_TOP_COLOR            = 81,
    DONG_PROP_BORDER_RIGHT_COLOR          = 82,
    DONG_PROP_BORDER_BOTTOM_COLOR         = 83,
    DONG_PROP_BORDER_LEFT_COLOR           = 84,
    DONG_PROP_BORDER_TOP_STYLE            = 85,
    DONG_PROP_BORDER_RIGHT_STYLE          = 86,
    DONG_PROP_BORDER_BOTTOM_STYLE         = 87,
    DONG_PROP_BORDER_LEFT_STYLE           = 88,
    DONG_PROP_BORDER_RADIUS               = 89,
    DONG_PROP_BORDER_TOP_LEFT_RADIUS      = 90,
    DONG_PROP_BORDER_TOP_RIGHT_RADIUS     = 91,
    DONG_PROP_BORDER_BOTTOM_LEFT_RADIUS   = 92,
    DONG_PROP_BORDER_BOTTOM_RIGHT_RADIUS  = 93,

    /* Border image (94..99) */
    DONG_PROP_BORDER_IMAGE                = 94,
    DONG_PROP_BORDER_IMAGE_SOURCE         = 95,
    DONG_PROP_BORDER_IMAGE_SLICE          = 96,
    DONG_PROP_BORDER_IMAGE_WIDTH          = 97,
    DONG_PROP_BORDER_IMAGE_REPEAT         = 98,
    DONG_PROP_BORDER_IMAGE_FILL           = 99,

    /* Mask (100..108) */
    DONG_PROP_MASK_IMAGE                  = 100,
    DONG_PROP_WEBKIT_MASK_IMAGE           = 101,
    DONG_PROP_MASK_MODE                   = 102,
    DONG_PROP_MASK_REPEAT                 = 103,
    DONG_PROP_MASK_POSITION               = 104,
    DONG_PROP_MASK_SIZE                   = 105,
    DONG_PROP_MASK_CLIP                   = 106,
    DONG_PROP_MASK                        = 107,
    DONG_PROP_WEBKIT_MASK                 = 108,

    /* Spatial navigation (109..112) */
    DONG_PROP_NAV_UP                      = 109,
    DONG_PROP_NAV_DOWN                    = 110,
    DONG_PROP_NAV_LEFT                    = 111,
    DONG_PROP_NAV_RIGHT                   = 112,

    /* CSS Grid (113..126) */
    DONG_PROP_GRID_TEMPLATE_COLUMNS       = 113,
    DONG_PROP_GRID_TEMPLATE_ROWS          = 114,
    DONG_PROP_GRID_COLUMN                 = 115,
    DONG_PROP_GRID_ROW                    = 116,
    DONG_PROP_GRID_COLUMN_START           = 117,
    DONG_PROP_GRID_COLUMN_END             = 118,
    DONG_PROP_GRID_ROW_START              = 119,
    DONG_PROP_GRID_ROW_END                = 120,
    DONG_PROP_GRID_GAP                    = 121,
    DONG_PROP_GRID_AUTO_FLOW              = 122,
    DONG_PROP_GRID_AUTO_COLUMNS           = 123,
    DONG_PROP_GRID_AUTO_ROWS              = 124,
    DONG_PROP_GRID_TEMPLATE_AREAS         = 125,
    DONG_PROP_GRID_AREA                   = 126,

    /* Outline (127..131) */
    DONG_PROP_OUTLINE                     = 127,
    DONG_PROP_OUTLINE_WIDTH               = 128,
    DONG_PROP_OUTLINE_COLOR               = 129,
    DONG_PROP_OUTLINE_STYLE               = 130,
    DONG_PROP_OUTLINE_OFFSET              = 131,

    /* Overflow & scroll (132..138) */
    DONG_PROP_OVERFLOW                    = 132,
    DONG_PROP_OVERFLOW_X                  = 133,
    DONG_PROP_OVERFLOW_Y                  = 134,
    DONG_PROP_OVERSCROLL_BEHAVIOR         = 135,
    DONG_PROP_OVERSCROLL_BEHAVIOR_X       = 136,
    DONG_PROP_OVERSCROLL_BEHAVIOR_Y       = 137,
    DONG_PROP_SCROLL_BEHAVIOR             = 138,

    /* Visibility, cursor, box-sizing, aspect-ratio, effects (139..147) */
    DONG_PROP_VISIBILITY                  = 139,
    DONG_PROP_CURSOR                      = 140,
    DONG_PROP_BOX_SIZING                  = 141,
    DONG_PROP_ASPECT_RATIO                = 142,
    DONG_PROP_BOX_SHADOW                  = 143,
    DONG_PROP_FILTER                      = 144,
    DONG_PROP_BACKDROP_FILTER             = 145,
    DONG_PROP_MIX_BLEND_MODE              = 146,
    DONG_PROP_BACKGROUND_BLEND_MODE       = 147,

    /* Fonts & text (148..177) */
    DONG_PROP_FONT_FAMILY                 = 148,
    DONG_PROP_FONT_SIZE                   = 149,
    DONG_PROP_FONT_WEIGHT                 = 150,
    DONG_PROP_FONT_STYLE                  = 151,
    DONG_PROP_FONT_VARIANT                = 152,
    DONG_PROP_FONT                        = 153,
    DONG_PROP_TEXT_ALIGN                  = 154,
    DONG_PROP_TEXT_ALIGN_LAST             = 155,
    DONG_PROP_TEXT_DECORATION             = 156,
    DONG_PROP_TEXT_DECORATION_LINE        = 157,
    DONG_PROP_TEXT_DECORATION_COLOR       = 158,
    DONG_PROP_TEXT_DECORATION_STYLE       = 159,
    DONG_PROP_TEXT_DECORATION_THICKNESS   = 160,
    DONG_PROP_LETTER_SPACING              = 161,
    DONG_PROP_WORD_SPACING                = 162,
    DONG_PROP_LINE_HEIGHT                 = 163,
    DONG_PROP_TEXT_TRANSFORM              = 164,
    DONG_PROP_TEXT_OVERFLOW               = 165,
    DONG_PROP_WHITE_SPACE                 = 166,
    DONG_PROP_WORD_BREAK                  = 167,
    DONG_PROP_OVERFLOW_WRAP               = 168,
    DONG_PROP_WORD_WRAP                   = 169,
    DONG_PROP_HYPHENS                     = 170,
    DONG_PROP_VERTICAL_ALIGN              = 171,
    DONG_PROP_DIRECTION                   = 172,
    DONG_PROP_UNICODE_BIDI                = 173,
    DONG_PROP_TEXT_INDENT                 = 174,
    DONG_PROP_TAB_SIZE                    = 175,
    DONG_PROP_WEBKIT_LINE_CLAMP           = 176,
    DONG_PROP_TEXT_SHADOW                 = 177,

    /* Flexbox & alignment & gap (178..197) */
    DONG_PROP_FLEX_DIRECTION              = 178,
    DONG_PROP_FLEX_WRAP                   = 179,
    DONG_PROP_FLEX_FLOW                   = 180,
    DONG_PROP_JUSTIFY_CONTENT             = 181,
    DONG_PROP_JUSTIFY_ITEMS               = 182,
    DONG_PROP_JUSTIFY_SELF                = 183,
    DONG_PROP_ALIGN_ITEMS                 = 184,
    DONG_PROP_ALIGN_CONTENT               = 185,
    DONG_PROP_ALIGN_SELF                  = 186,
    DONG_PROP_PLACE_ITEMS                 = 187,
    DONG_PROP_PLACE_CONTENT               = 188,
    DONG_PROP_PLACE_SELF                  = 189,
    DONG_PROP_FLEX                        = 190,
    DONG_PROP_FLEX_GROW                   = 191,
    DONG_PROP_FLEX_SHRINK                 = 192,
    DONG_PROP_FLEX_BASIS                  = 193,
    DONG_PROP_ORDER                       = 194,
    DONG_PROP_GAP                         = 195,
    DONG_PROP_ROW_GAP                     = 196,
    DONG_PROP_COLUMN_GAP                  = 197,

    /* Lists (198..200) */
    DONG_PROP_LIST_STYLE_TYPE             = 198,
    DONG_PROP_LIST_STYLE_POSITION         = 199,
    DONG_PROP_LIST_STYLE                  = 200,

    /* Forms, containment, container queries, scroll snap (201..213) */
    DONG_PROP_ACCENT_COLOR                = 201,
    DONG_PROP_APPEARANCE                  = 202,
    DONG_PROP_WEBKIT_APPEARANCE           = 203,
    DONG_PROP_RESIZE                      = 204,
    DONG_PROP_WILL_CHANGE                 = 205,
    DONG_PROP_CONTAIN                     = 206,
    DONG_PROP_CONTENT_VISIBILITY          = 207,
    DONG_PROP_CONTAINER_TYPE              = 208,
    DONG_PROP_CONTAINER_NAME              = 209,
    DONG_PROP_CONTAINER                   = 210,
    DONG_PROP_SCROLL_SNAP_TYPE            = 211,
    DONG_PROP_SCROLL_SNAP_ALIGN           = 212,
    DONG_PROP_SCROLL_SNAP_STOP            = 213,

    /* Table & color scheme (214..218) */
    DONG_PROP_BORDER_COLLAPSE             = 214,
    DONG_PROP_COLOR_SCHEME                = 215,
    DONG_PROP_BORDER_SPACING              = 216,
    DONG_PROP_TABLE_LAYOUT                = 217,
    DONG_PROP_CAPTION_SIDE                = 218,

    /* Transforms (219..224) */
    DONG_PROP_TRANSFORM                   = 219,
    DONG_PROP_TRANSFORM_ORIGIN            = 220,
    DONG_PROP_TRANSFORM_STYLE             = 221,
    DONG_PROP_PERSPECTIVE                 = 222,
    DONG_PROP_PERSPECTIVE_ORIGIN          = 223,
    DONG_PROP_BACKFACE_VISIBILITY         = 224,

    /* Transitions (225..229) */
    DONG_PROP_TRANSITION                  = 225,
    DONG_PROP_TRANSITION_PROPERTY         = 226,
    DONG_PROP_TRANSITION_DURATION         = 227,
    DONG_PROP_TRANSITION_TIMING_FUNCTION  = 228,
    DONG_PROP_TRANSITION_DELAY            = 229,

    /* Animations (230..238) */
    DONG_PROP_ANIMATION                   = 230,
    DONG_PROP_ANIMATION_NAME              = 231,
    DONG_PROP_ANIMATION_DURATION          = 232,
    DONG_PROP_ANIMATION_TIMING_FUNCTION   = 233,
    DONG_PROP_ANIMATION_DELAY             = 234,
    DONG_PROP_ANIMATION_ITERATION_COUNT   = 235,
    DONG_PROP_ANIMATION_DIRECTION         = 236,
    DONG_PROP_ANIMATION_FILL_MODE         = 237,
    DONG_PROP_ANIMATION_PLAY_STATE        = 238,

    /* Clip, interaction, float/clear, isolation, counters, quotes, content (239..250) */
    DONG_PROP_CLIP_PATH                   = 239,
    DONG_PROP_POINTER_EVENTS              = 240,
    DONG_PROP_USER_SELECT                 = 241,
    DONG_PROP_TOUCH_ACTION                = 242,
    DONG_PROP_CARET_COLOR                 = 243,
    DONG_PROP_FLOAT                       = 244,
    DONG_PROP_CLEAR                       = 245,
    DONG_PROP_ISOLATION                   = 246,
    DONG_PROP_COUNTER_RESET               = 247,
    DONG_PROP_COUNTER_INCREMENT           = 248,
    DONG_PROP_QUOTES                      = 249,
    DONG_PROP_CONTENT                     = 250,

    DONG_PROP_COUNT                       = 251
};

/* ============================================================================
 * CSS value enums (uint8_t; values match src/dom/css/css_enums.hpp 1:1)
 * Passed in the uint16_t parameter of dong_style_set_enum().
 * ============================================================================ */

enum DongDisplayValue {
    DONG_DISPLAY_BLOCK              = 0,
    DONG_DISPLAY_INLINE             = 1,
    DONG_DISPLAY_INLINE_BLOCK       = 2,
    DONG_DISPLAY_FLEX               = 3,
    DONG_DISPLAY_INLINE_FLEX        = 4,
    DONG_DISPLAY_NONE               = 5,
    DONG_DISPLAY_FLOW_ROOT          = 6,
    DONG_DISPLAY_CONTENTS           = 7,
    DONG_DISPLAY_TABLE              = 8,
    DONG_DISPLAY_INLINE_TABLE       = 9,
    DONG_DISPLAY_TABLE_CAPTION      = 10,
    DONG_DISPLAY_TABLE_ROW          = 11,
    DONG_DISPLAY_TABLE_CELL         = 12,
    DONG_DISPLAY_TABLE_ROW_GROUP    = 13,
    DONG_DISPLAY_TABLE_HEADER_GROUP = 14,
    DONG_DISPLAY_TABLE_FOOTER_GROUP = 15,
    DONG_DISPLAY_TABLE_COLUMN_GROUP = 16,
    DONG_DISPLAY_TABLE_COLUMN       = 17,
    DONG_DISPLAY_LIST_ITEM          = 18,
    DONG_DISPLAY_GRID               = 19,
    DONG_DISPLAY_INLINE_GRID        = 20
};

enum DongPositionValue {
    DONG_POSITION_STATIC   = 0,
    DONG_POSITION_RELATIVE = 1,
    DONG_POSITION_ABSOLUTE = 2,
    DONG_POSITION_FIXED    = 3,
    DONG_POSITION_STICKY   = 4
};

enum DongBoxSizingValue {
    DONG_BOX_SIZING_CONTENT_BOX = 0,
    DONG_BOX_SIZING_BORDER_BOX  = 1
};

enum DongFloatValue {
    DONG_FLOAT_NONE  = 0,
    DONG_FLOAT_LEFT  = 1,
    DONG_FLOAT_RIGHT = 2
};

enum DongClearValue {
    DONG_CLEAR_NONE  = 0,
    DONG_CLEAR_LEFT  = 1,
    DONG_CLEAR_RIGHT = 2,
    DONG_CLEAR_BOTH  = 3
};

enum DongFlexDirectionValue {
    DONG_FLEX_DIR_ROW            = 0,
    DONG_FLEX_DIR_ROW_REVERSE    = 1,
    DONG_FLEX_DIR_COLUMN         = 2,
    DONG_FLEX_DIR_COLUMN_REVERSE = 3
};

enum DongFlexWrapValue {
    DONG_FLEX_WRAP_NOWRAP       = 0,
    DONG_FLEX_WRAP_WRAP         = 1,
    DONG_FLEX_WRAP_WRAP_REVERSE = 2
};

enum DongJustifyContentValue {
    DONG_JUSTIFY_FLEX_START    = 0,
    DONG_JUSTIFY_FLEX_END      = 1,
    DONG_JUSTIFY_CENTER        = 2,
    DONG_JUSTIFY_SPACE_BETWEEN = 3,
    DONG_JUSTIFY_SPACE_AROUND  = 4,
    DONG_JUSTIFY_SPACE_EVENLY  = 5,
    DONG_JUSTIFY_START         = 6,
    DONG_JUSTIFY_END           = 7
};

enum DongAlignItemsValue {
    DONG_ALIGN_ITEMS_STRETCH    = 0,
    DONG_ALIGN_ITEMS_NORMAL     = 1,
    DONG_ALIGN_ITEMS_FLEX_START = 2,
    DONG_ALIGN_ITEMS_FLEX_END   = 3,
    DONG_ALIGN_ITEMS_CENTER     = 4,
    DONG_ALIGN_ITEMS_BASELINE   = 5,
    DONG_ALIGN_ITEMS_START      = 6,
    DONG_ALIGN_ITEMS_END        = 7
};

enum DongAlignContentValue {
    DONG_ALIGN_CONTENT_STRETCH       = 0,
    DONG_ALIGN_CONTENT_NORMAL        = 1,
    DONG_ALIGN_CONTENT_FLEX_START    = 2,
    DONG_ALIGN_CONTENT_FLEX_END      = 3,
    DONG_ALIGN_CONTENT_CENTER        = 4,
    DONG_ALIGN_CONTENT_SPACE_BETWEEN = 5,
    DONG_ALIGN_CONTENT_SPACE_AROUND  = 6,
    DONG_ALIGN_CONTENT_START         = 7,
    DONG_ALIGN_CONTENT_END           = 8
};

enum DongAlignSelfValue {
    DONG_ALIGN_SELF_AUTO       = 0,
    DONG_ALIGN_SELF_STRETCH    = 1,
    DONG_ALIGN_SELF_FLEX_START = 2,
    DONG_ALIGN_SELF_FLEX_END   = 3,
    DONG_ALIGN_SELF_CENTER     = 4,
    DONG_ALIGN_SELF_BASELINE   = 5,
    DONG_ALIGN_SELF_START      = 6,
    DONG_ALIGN_SELF_END        = 7
};

enum DongOverflowValue {
    DONG_OVERFLOW_VISIBLE = 0,
    DONG_OVERFLOW_HIDDEN  = 1,
    DONG_OVERFLOW_SCROLL  = 2,
    DONG_OVERFLOW_AUTO    = 3,
    DONG_OVERFLOW_CLIP    = 4
};

enum DongOverscrollBehaviorValue {
    DONG_OVERSCROLL_AUTO    = 0,
    DONG_OVERSCROLL_CONTAIN = 1,
    DONG_OVERSCROLL_NONE    = 2
};

enum DongScrollBehaviorValue {
    DONG_SCROLL_BEHAVIOR_AUTO   = 0,
    DONG_SCROLL_BEHAVIOR_SMOOTH = 1
};

enum DongBorderStyleValue {
    DONG_BORDER_STYLE_NONE   = 0,
    DONG_BORDER_STYLE_HIDDEN = 1,
    DONG_BORDER_STYLE_SOLID  = 2,
    DONG_BORDER_STYLE_DASHED = 3,
    DONG_BORDER_STYLE_DOTTED = 4,
    DONG_BORDER_STYLE_DOUBLE = 5,
    DONG_BORDER_STYLE_GROOVE = 6,
    DONG_BORDER_STYLE_RIDGE  = 7,
    DONG_BORDER_STYLE_INSET  = 8,
    DONG_BORDER_STYLE_OUTSET = 9,
    DONG_BORDER_STYLE_UNSET  = 255
};

enum DongTextAlignValue {
    DONG_TEXT_ALIGN_LEFT    = 0,
    DONG_TEXT_ALIGN_RIGHT   = 1,
    DONG_TEXT_ALIGN_CENTER  = 2,
    DONG_TEXT_ALIGN_JUSTIFY = 3,
    DONG_TEXT_ALIGN_START   = 4,
    DONG_TEXT_ALIGN_END     = 5
};

enum DongTextAlignLastValue {
    DONG_TEXT_ALIGN_LAST_AUTO    = 0,
    DONG_TEXT_ALIGN_LAST_LEFT    = 1,
    DONG_TEXT_ALIGN_LAST_RIGHT   = 2,
    DONG_TEXT_ALIGN_LAST_CENTER  = 3,
    DONG_TEXT_ALIGN_LAST_JUSTIFY = 4,
    DONG_TEXT_ALIGN_LAST_START   = 5,
    DONG_TEXT_ALIGN_LAST_END     = 6
};

/* Bitmask */
enum DongTextDecorationMask {
    DONG_TEXT_DECO_NONE         = 0,
    DONG_TEXT_DECO_UNDERLINE    = 1 << 0,
    DONG_TEXT_DECO_OVERLINE     = 1 << 1,
    DONG_TEXT_DECO_LINE_THROUGH = 1 << 2
};

enum DongTextDecorationStyleValue {
    DONG_TEXT_DECO_STYLE_SOLID  = 0,
    DONG_TEXT_DECO_STYLE_DOUBLE = 1,
    DONG_TEXT_DECO_STYLE_DOTTED = 2,
    DONG_TEXT_DECO_STYLE_DASHED = 3,
    DONG_TEXT_DECO_STYLE_WAVY   = 4
};

enum DongTextTransformValue {
    DONG_TEXT_TRANSFORM_NONE       = 0,
    DONG_TEXT_TRANSFORM_UPPERCASE  = 1,
    DONG_TEXT_TRANSFORM_LOWERCASE  = 2,
    DONG_TEXT_TRANSFORM_CAPITALIZE = 3
};

enum DongTextOverflowValue {
    DONG_TEXT_OVERFLOW_CLIP     = 0,
    DONG_TEXT_OVERFLOW_ELLIPSIS = 1
};

enum DongWhiteSpaceValue {
    DONG_WHITE_SPACE_NORMAL       = 0,
    DONG_WHITE_SPACE_NOWRAP       = 1,
    DONG_WHITE_SPACE_PRE          = 2,
    DONG_WHITE_SPACE_PRE_WRAP     = 3,
    DONG_WHITE_SPACE_PRE_LINE     = 4,
    DONG_WHITE_SPACE_BREAK_SPACES = 5
};

enum DongWordBreakValue {
    DONG_WORD_BREAK_NORMAL     = 0,
    DONG_WORD_BREAK_BREAK_ALL  = 1,
    DONG_WORD_BREAK_KEEP_ALL   = 2,
    DONG_WORD_BREAK_BREAK_WORD = 3
};

enum DongOverflowWrapValue {
    DONG_OVERFLOW_WRAP_NORMAL     = 0,
    DONG_OVERFLOW_WRAP_BREAK_WORD = 1,
    DONG_OVERFLOW_WRAP_ANYWHERE   = 2
};

enum DongHyphensValue {
    DONG_HYPHENS_NONE   = 0,
    DONG_HYPHENS_MANUAL = 1,
    DONG_HYPHENS_AUTO   = 2
};

enum DongDirectionValue {
    DONG_DIRECTION_LTR = 0,
    DONG_DIRECTION_RTL = 1
};

enum DongUnicodeBidiValue {
    DONG_UNICODE_BIDI_NORMAL           = 0,
    DONG_UNICODE_BIDI_EMBED            = 1,
    DONG_UNICODE_BIDI_ISOLATE          = 2,
    DONG_UNICODE_BIDI_BIDI_OVERRIDE    = 3,
    DONG_UNICODE_BIDI_ISOLATE_OVERRIDE = 4,
    DONG_UNICODE_BIDI_PLAINTEXT        = 5
};

enum DongVerticalAlignValue {
    DONG_VERTICAL_ALIGN_BASELINE    = 0,
    DONG_VERTICAL_ALIGN_TOP         = 1,
    DONG_VERTICAL_ALIGN_BOTTOM      = 2,
    DONG_VERTICAL_ALIGN_MIDDLE      = 3,
    DONG_VERTICAL_ALIGN_SUB         = 4,
    DONG_VERTICAL_ALIGN_SUPER       = 5,
    DONG_VERTICAL_ALIGN_TEXT_TOP    = 6,
    DONG_VERTICAL_ALIGN_TEXT_BOTTOM = 7
};

enum DongVisibilityValue {
    DONG_VISIBILITY_VISIBLE  = 0,
    DONG_VISIBILITY_HIDDEN   = 1,
    DONG_VISIBILITY_COLLAPSE = 2
};

enum DongImageRenderingValue {
    DONG_IMAGE_RENDERING_AUTO        = 0,
    DONG_IMAGE_RENDERING_PIXELATED   = 1,
    DONG_IMAGE_RENDERING_CRISP_EDGES = 2
};

enum DongColorSchemeValue {
    DONG_COLOR_SCHEME_NORMAL = 0,
    DONG_COLOR_SCHEME_LIGHT  = 1,
    DONG_COLOR_SCHEME_DARK   = 2
};

enum DongBlendModeValue {
    DONG_BLEND_NORMAL       = 0,
    DONG_BLEND_MULTIPLY     = 1,
    DONG_BLEND_SCREEN       = 2,
    DONG_BLEND_OVERLAY      = 3,
    DONG_BLEND_DARKEN       = 4,
    DONG_BLEND_LIGHTEN      = 5,
    DONG_BLEND_COLOR_DODGE  = 6,
    DONG_BLEND_COLOR_BURN   = 7,
    DONG_BLEND_HARD_LIGHT   = 8,
    DONG_BLEND_SOFT_LIGHT   = 9,
    DONG_BLEND_DIFFERENCE   = 10,
    DONG_BLEND_EXCLUSION    = 11,
    DONG_BLEND_HUE          = 12,
    DONG_BLEND_SATURATION   = 13,
    DONG_BLEND_COLOR        = 14,
    DONG_BLEND_LUMINOSITY   = 15,
    DONG_BLEND_PLUS_LIGHTER = 16
};

enum DongBackgroundRepeatValue {
    DONG_BG_REPEAT_REPEAT    = 0,
    DONG_BG_REPEAT_NO_REPEAT = 1,
    DONG_BG_REPEAT_REPEAT_X  = 2,
    DONG_BG_REPEAT_REPEAT_Y  = 3,
    DONG_BG_REPEAT_SPACE     = 4,
    DONG_BG_REPEAT_ROUND     = 5
};

enum DongBackgroundAttachmentValue {
    DONG_BG_ATTACHMENT_SCROLL = 0,
    DONG_BG_ATTACHMENT_FIXED  = 1,
    DONG_BG_ATTACHMENT_LOCAL  = 2
};

enum DongBackgroundBoxValue {
    DONG_BG_BOX_BORDER_BOX  = 0,
    DONG_BG_BOX_PADDING_BOX = 1,
    DONG_BG_BOX_CONTENT_BOX = 2
};

enum DongObjectFitValue {
    DONG_OBJECT_FIT_FILL       = 0,
    DONG_OBJECT_FIT_CONTAIN    = 1,
    DONG_OBJECT_FIT_COVER      = 2,
    DONG_OBJECT_FIT_NONE       = 3,
    DONG_OBJECT_FIT_SCALE_DOWN = 4
};

enum DongBorderCollapseValue {
    DONG_BORDER_COLLAPSE_SEPARATE = 0,
    DONG_BORDER_COLLAPSE_COLLAPSE = 1
};

enum DongTableLayoutValue {
    DONG_TABLE_LAYOUT_AUTO  = 0,
    DONG_TABLE_LAYOUT_FIXED = 1
};

enum DongCaptionSideValue {
    DONG_CAPTION_SIDE_TOP    = 0,
    DONG_CAPTION_SIDE_BOTTOM = 1
};

enum DongPointerEventsValue {
    DONG_POINTER_EVENTS_AUTO = 0,
    DONG_POINTER_EVENTS_NONE = 1
};

enum DongUserSelectValue {
    DONG_USER_SELECT_AUTO = 0,
    DONG_USER_SELECT_NONE = 1,
    DONG_USER_SELECT_TEXT = 2,
    DONG_USER_SELECT_ALL  = 3
};

enum DongTouchActionValue {
    DONG_TOUCH_ACTION_AUTO         = 0,
    DONG_TOUCH_ACTION_NONE         = 1,
    DONG_TOUCH_ACTION_PAN_X        = 2,
    DONG_TOUCH_ACTION_PAN_Y        = 3,
    DONG_TOUCH_ACTION_MANIPULATION = 4
};

enum DongCursorValue {
    DONG_CURSOR_AUTO        = 0,
    DONG_CURSOR_DEFAULT     = 1,
    DONG_CURSOR_POINTER     = 2,
    DONG_CURSOR_TEXT        = 3,
    DONG_CURSOR_MOVE        = 4,
    DONG_CURSOR_NOT_ALLOWED = 5,
    DONG_CURSOR_CROSSHAIR   = 6,
    DONG_CURSOR_WAIT        = 7,
    DONG_CURSOR_HELP        = 8,
    DONG_CURSOR_E_RESIZE    = 9,
    DONG_CURSOR_W_RESIZE    = 10,
    DONG_CURSOR_N_RESIZE    = 11,
    DONG_CURSOR_S_RESIZE    = 12,
    DONG_CURSOR_GRAB        = 13,
    DONG_CURSOR_GRABBING    = 14,
    DONG_CURSOR_NE_RESIZE   = 15,
    DONG_CURSOR_NW_RESIZE   = 16,
    DONG_CURSOR_SE_RESIZE   = 17,
    DONG_CURSOR_SW_RESIZE   = 18,
    DONG_CURSOR_EW_RESIZE   = 19,
    DONG_CURSOR_NS_RESIZE   = 20,
    DONG_CURSOR_COL_RESIZE  = 21,
    DONG_CURSOR_ROW_RESIZE  = 22,
    DONG_CURSOR_ZOOM_IN     = 23,
    DONG_CURSOR_ZOOM_OUT    = 24,
    DONG_CURSOR_NONE        = 25
};

enum DongAppearanceValue {
    DONG_APPEARANCE_AUTO = 0,
    DONG_APPEARANCE_NONE = 1
};

enum DongResizeValue {
    DONG_RESIZE_NONE       = 0,
    DONG_RESIZE_BOTH       = 1,
    DONG_RESIZE_HORIZONTAL = 2,
    DONG_RESIZE_VERTICAL   = 3
};

enum DongFontStyleValue {
    DONG_FONT_STYLE_NORMAL  = 0,
    DONG_FONT_STYLE_ITALIC  = 1,
    DONG_FONT_STYLE_OBLIQUE = 2
};

enum DongFontWeightValue {
    DONG_FONT_WEIGHT_NORMAL  = 0,
    DONG_FONT_WEIGHT_BOLD    = 1,
    DONG_FONT_WEIGHT_BOLDER  = 2,
    DONG_FONT_WEIGHT_LIGHTER = 3,
    DONG_FONT_WEIGHT_100     = 4,
    DONG_FONT_WEIGHT_200     = 5,
    DONG_FONT_WEIGHT_300     = 6,
    DONG_FONT_WEIGHT_400     = 7,
    DONG_FONT_WEIGHT_500     = 8,
    DONG_FONT_WEIGHT_600     = 9,
    DONG_FONT_WEIGHT_700     = 10,
    DONG_FONT_WEIGHT_800     = 11,
    DONG_FONT_WEIGHT_900     = 12
};

enum DongFontVariantValue {
    DONG_FONT_VARIANT_NORMAL     = 0,
    DONG_FONT_VARIANT_SMALL_CAPS = 1
};

enum DongTransformStyleValue {
    DONG_TRANSFORM_STYLE_FLAT        = 0,
    DONG_TRANSFORM_STYLE_PRESERVE_3D = 1
};

enum DongBackfaceVisibilityValue {
    DONG_BACKFACE_VISIBILITY_VISIBLE = 0,
    DONG_BACKFACE_VISIBILITY_HIDDEN  = 1
};

enum DongListStyleTypeValue {
    DONG_LIST_STYLE_NONE        = 0,
    DONG_LIST_STYLE_DISC        = 1,
    DONG_LIST_STYLE_CIRCLE      = 2,
    DONG_LIST_STYLE_SQUARE      = 3,
    DONG_LIST_STYLE_DECIMAL     = 4,
    DONG_LIST_STYLE_LOWER_ALPHA = 5,
    DONG_LIST_STYLE_UPPER_ALPHA = 6,
    DONG_LIST_STYLE_LOWER_ROMAN = 7,
    DONG_LIST_STYLE_UPPER_ROMAN = 8
};

enum DongListStylePositionValue {
    DONG_LIST_STYLE_OUTSIDE = 0,
    DONG_LIST_STYLE_INSIDE  = 1
};

enum DongPseudoTypeValue {
    DONG_PSEUDO_NONE        = 0,
    DONG_PSEUDO_BEFORE      = 1,
    DONG_PSEUDO_AFTER       = 2,
    DONG_PSEUDO_MARKER      = 3,
    DONG_PSEUDO_PLACEHOLDER = 4,
    DONG_PSEUDO_SELECTION   = 5,
    DONG_PSEUDO_BACKDROP    = 6
};

enum DongBorderImageRepeatValue {
    DONG_BORDER_IMAGE_REPEAT_STRETCH = 0,
    DONG_BORDER_IMAGE_REPEAT_REPEAT  = 1,
    DONG_BORDER_IMAGE_REPEAT_ROUND   = 2,
    DONG_BORDER_IMAGE_REPEAT_SPACE   = 3
};

enum DongIsolationValue {
    DONG_ISOLATION_AUTO    = 0,
    DONG_ISOLATION_ISOLATE = 1
};

enum DongMaskModeValue {
    DONG_MASK_MODE_ALPHA     = 0,
    DONG_MASK_MODE_LUMINANCE = 1
};

enum DongMaskClipValue {
    DONG_MASK_CLIP_BORDER_BOX  = 0,
    DONG_MASK_CLIP_PADDING_BOX = 1,
    DONG_MASK_CLIP_CONTENT_BOX = 2
};

/* ============================================================================
 * Compile-time ABI layout verification (C11 _Static_assert / C++20 static_assert)
 * ============================================================================ */

DONG_STATIC_ASSERT(sizeof(DongBool) == 1, "DongBool must be 1 byte");
DONG_STATIC_ASSERT(DONG_ALIGNOF(DongBool) == 1, "DongBool align must be 1");
DONG_STATIC_ASSERT(sizeof(DongAtomId) == 4, "DongAtomId must be 4 bytes");
DONG_STATIC_ASSERT(DONG_ALIGNOF(DongAtomId) == 4, "DongAtomId align must be 4");
DONG_STATIC_ASSERT(sizeof(DongColorRgba8) == 4, "DongColorRgba8 must be 4 bytes");
DONG_STATIC_ASSERT(sizeof(DongResult) == 4, "DongResult must be 4 bytes");
DONG_STATIC_ASSERT(sizeof(DongNodeKind) == 1, "DongNodeKind must be 1 byte");
DONG_STATIC_ASSERT(sizeof(DongPropertyId) == 2, "DongPropertyId must be 2 bytes");
DONG_STATIC_ASSERT(DONG_PROP_COUNT <= 65535, "DongPropertyId must fit in uint16_t");

DONG_STATIC_ASSERT(sizeof(DongNodeHandle) == 8, "DongNodeHandle must be 8 bytes");
DONG_STATIC_ASSERT(DONG_ALIGNOF(DongNodeHandle) == 4, "DongNodeHandle align must be 4");
DONG_STATIC_ASSERT(offsetof(DongNodeHandle, index) == 0, "DongNodeHandle.index offset");
DONG_STATIC_ASSERT(offsetof(DongNodeHandle, generation) == 4, "DongNodeHandle.generation offset");

DONG_STATIC_ASSERT(sizeof(DongSceneNodeHandle) == 8, "DongSceneNodeHandle must be 8 bytes");
DONG_STATIC_ASSERT(DONG_ALIGNOF(DongSceneNodeHandle) == 4, "DongSceneNodeHandle align must be 4");
DONG_STATIC_ASSERT(offsetof(DongSceneNodeHandle, index) == 0, "DongSceneNodeHandle.index offset");
DONG_STATIC_ASSERT(offsetof(DongSceneNodeHandle, generation) == 4, "DongSceneNodeHandle.generation offset");

#if UINTPTR_MAX == UINT64_MAX
DONG_STATIC_ASSERT(sizeof(DongStringView) == 16, "DongStringView must be 16 bytes on 64-bit");
DONG_STATIC_ASSERT(DONG_ALIGNOF(DongStringView) == 8, "DongStringView align must be 8 on 64-bit");
DONG_STATIC_ASSERT(offsetof(DongStringView, ptr) == 0, "DongStringView.ptr offset");
DONG_STATIC_ASSERT(offsetof(DongStringView, len) == 8, "DongStringView.len offset");

#define DONG_ASSERT_SPAN_LAYOUT(Name)                                                   \
    DONG_STATIC_ASSERT(sizeof(DongSpan_##Name) == 16, "Span size on 64-bit");           \
    DONG_STATIC_ASSERT(DONG_ALIGNOF(DongSpan_##Name) == 8, "Span align on 64-bit");     \
    DONG_STATIC_ASSERT(offsetof(DongSpan_##Name, ptr) == 0, "Span.ptr offset");         \
    DONG_STATIC_ASSERT(offsetof(DongSpan_##Name, len) == 8, "Span.len offset");         \
    DONG_STATIC_ASSERT(sizeof(DongReadSpan_##Name) == 16, "ReadSpan size on 64-bit");   \
    DONG_STATIC_ASSERT(DONG_ALIGNOF(DongReadSpan_##Name) == 8, "ReadSpan align 64-bit");\
    DONG_STATIC_ASSERT(offsetof(DongReadSpan_##Name, ptr) == 0, "ReadSpan.ptr offset"); \
    DONG_STATIC_ASSERT(offsetof(DongReadSpan_##Name, len) == 8, "ReadSpan.len offset")
#elif UINTPTR_MAX == UINT32_MAX
DONG_STATIC_ASSERT(sizeof(DongStringView) == 8, "DongStringView must be 8 bytes on 32-bit");
DONG_STATIC_ASSERT(DONG_ALIGNOF(DongStringView) == 4, "DongStringView align must be 4 on 32-bit");
DONG_STATIC_ASSERT(offsetof(DongStringView, ptr) == 0, "DongStringView.ptr offset");
DONG_STATIC_ASSERT(offsetof(DongStringView, len) == 4, "DongStringView.len offset");

#define DONG_ASSERT_SPAN_LAYOUT(Name)                                                   \
    DONG_STATIC_ASSERT(sizeof(DongSpan_##Name) == 8, "Span size on 32-bit");            \
    DONG_STATIC_ASSERT(DONG_ALIGNOF(DongSpan_##Name) == 4, "Span align on 32-bit");     \
    DONG_STATIC_ASSERT(offsetof(DongSpan_##Name, ptr) == 0, "Span.ptr offset");         \
    DONG_STATIC_ASSERT(offsetof(DongSpan_##Name, len) == 4, "Span.len offset");         \
    DONG_STATIC_ASSERT(sizeof(DongReadSpan_##Name) == 8, "ReadSpan size on 32-bit");    \
    DONG_STATIC_ASSERT(DONG_ALIGNOF(DongReadSpan_##Name) == 4, "ReadSpan align 32-bit");\
    DONG_STATIC_ASSERT(offsetof(DongReadSpan_##Name, ptr) == 0, "ReadSpan.ptr offset"); \
    DONG_STATIC_ASSERT(offsetof(DongReadSpan_##Name, len) == 4, "ReadSpan.len offset")
#else
#error "Unsupported pointer width for Dong DOM ABI"
#endif

DONG_ASSERT_SPAN_LAYOUT(u8);
DONG_ASSERT_SPAN_LAYOUT(char);
DONG_ASSERT_SPAN_LAYOUT(i32);
DONG_ASSERT_SPAN_LAYOUT(u32);
DONG_ASSERT_SPAN_LAYOUT(f32);
DONG_ASSERT_SPAN_LAYOUT(AtomId);
DONG_ASSERT_SPAN_LAYOUT(NodeHandle);
DONG_ASSERT_SPAN_LAYOUT(StringView);

#ifdef __cplusplus
}
#endif

#endif /* DONG_DOM_ABI_H */
