/**
 * @file dong_tsfg_abi.h
 * @brief Complete @abi / .tsfgabi C11/C++20 contract between Dong and tsfg.
 *
 * Exposes five zero-marshal, pure value/handle contract families:
 *   1. DOM tree operations (`dong_dom_*`)
 *   2. Typed style fast-paths without CSS string parsing (`dong_style_*`)
 *   3. Batch mutation command buffer (`DongDomMutation` / `dong_dom_apply_mutations`)
 *   4. Flat single-pass Capture->Target->Bubble events (`DongUiEvent` / `dong_event_*`)
 *   5. SceneGraph & DirectDraw fast-paths (`dong_scene_*`, `dong_direct_draw_*`)
 *
 * ABI rules aligned with tsfg-architecture.md:
 *   - Fixed-width integers only; ABI bool is uint8_t (0 or 1).
 *   - All enum struct fields use fixed-width integer typedefs.
 *   - No GC raw pointers or C++ exceptions cross this boundary.
 *   - Every struct's size, alignment, and field offsets are statically asserted.
 */

#ifndef DONG_TSFG_ABI_H
#define DONG_TSFG_ABI_H

#include "dong_dom_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * Contract versioning & exact-match schema hash
 * ============================================================================ */

#define DONG_TSFG_ABI_VERSION     1u
#define DONG_TSFG_ABI_SCHEMA_HASH UINT64_C(0x19099AE5896FD006) /* FNV-1a-64 of canonical dong.tsfgabi */

/* ============================================================================
 * Version / contract verification / atom interning
 * ============================================================================ */

DONG_API uint32_t dong_tsfg_get_abi_version(void);
DONG_API uint64_t dong_tsfg_get_abi_hash(void);
DONG_API DongResult dong_tsfg_verify_abi(uint32_t expected_version, uint64_t expected_hash);

DONG_API DongResult dong_atom_intern(DongView* view,
                                     DongStringView text,
                                     DongAtomId* out_atom);
DONG_API DongResult dong_atom_resolve(const DongView* view,
                                      DongAtomId atom,
                                      DongStringView* out_text);

/* ============================================================================
 * 1. DOM tree operations (handle-based, per-view DOMArena)
 * ============================================================================ */

DONG_API DongResult dong_dom_get_document(const DongView* view, DongNodeHandle* out_node);
DONG_API DongResult dong_dom_get_root(const DongView* view, DongNodeHandle* out_node);
DONG_API DongBool   dong_dom_is_alive(const DongView* view, DongNodeHandle node);
DONG_API DongResult dong_dom_get_node_kind(const DongView* view,
                                           DongNodeHandle node,
                                           DongNodeKind* out_kind);

DONG_API DongResult dong_dom_create_element(DongView* view,
                                            DongAtomId tag_atom,
                                            DongNodeHandle* out_node);
DONG_API DongResult dong_dom_create_text(DongView* view,
                                         DongStringView text,
                                         DongNodeHandle* out_node);
DONG_API DongResult dong_dom_destroy_node(DongView* view, DongNodeHandle node);

DONG_API DongResult dong_dom_set_text(DongView* view,
                                      DongNodeHandle node,
                                      DongStringView text);
DONG_API DongResult dong_dom_get_text(const DongView* view,
                                      DongNodeHandle node,
                                      DongStringView* out_text);

DONG_API DongResult dong_dom_set_attr(DongView* view,
                                      DongNodeHandle node,
                                      DongAtomId name_atom,
                                      DongStringView value);
DONG_API DongResult dong_dom_get_attr(const DongView* view,
                                      DongNodeHandle node,
                                      DongAtomId name_atom,
                                      DongStringView* out_value);
DONG_API DongResult dong_dom_remove_attr(DongView* view,
                                         DongNodeHandle node,
                                         DongAtomId name_atom);

DONG_API DongResult dong_dom_append_child(DongView* view,
                                          DongNodeHandle parent,
                                          DongNodeHandle child);
DONG_API DongResult dong_dom_insert_before(DongView* view,
                                           DongNodeHandle parent,
                                           DongNodeHandle child,
                                           DongNodeHandle ref_child);
DONG_API DongResult dong_dom_remove(DongView* view, DongNodeHandle node);
DONG_API DongResult dong_dom_clear_children(DongView* view, DongNodeHandle parent);

DONG_API DongResult dong_dom_get_parent(const DongView* view,
                                        DongNodeHandle node,
                                        DongNodeHandle* out_parent);
DONG_API DongResult dong_dom_get_first_child(const DongView* view,
                                             DongNodeHandle node,
                                             DongNodeHandle* out_child);
DONG_API DongResult dong_dom_get_next_sibling(const DongView* view,
                                              DongNodeHandle node,
                                              DongNodeHandle* out_sibling);

DONG_API DongResult dong_dom_query_id(const DongView* view,
                                      DongAtomId id_atom,
                                      DongNodeHandle* out_node);
DONG_API DongResult dong_dom_query_id_str(const DongView* view,
                                          DongStringView id_utf8,
                                          DongNodeHandle* out_node);

/* ============================================================================
 * 2. Typed style fast-paths (zero CSS string parsing)
 * ============================================================================ */

DONG_API DongResult dong_style_set_px(DongView* view,
                                      DongNodeHandle node,
                                      DongPropertyId prop_id,
                                      float value_px);
DONG_API DongResult dong_style_set_percent(DongView* view,
                                           DongNodeHandle node,
                                           DongPropertyId prop_id,
                                           float value_percent);
DONG_API DongResult dong_style_set_f32(DongView* view,
                                       DongNodeHandle node,
                                       DongPropertyId prop_id,
                                       float value);
DONG_API DongResult dong_style_set_i32(DongView* view,
                                       DongNodeHandle node,
                                       DongPropertyId prop_id,
                                       int32_t value);
DONG_API DongResult dong_style_set_color_rgba8(DongView* view,
                                               DongNodeHandle node,
                                               DongPropertyId prop_id,
                                               DongColorRgba8 rgba8);
DONG_API DongResult dong_style_set_enum(DongView* view,
                                        DongNodeHandle node,
                                        DongPropertyId prop_id,
                                        uint16_t enum_value);
DONG_API DongResult dong_style_set_auto(DongView* view,
                                        DongNodeHandle node,
                                        DongPropertyId prop_id);
DONG_API DongResult dong_style_unset(DongView* view,
                                     DongNodeHandle node,
                                     DongPropertyId prop_id);

DONG_API DongResult dong_style_set_class_atoms(DongView* view,
                                               DongNodeHandle node,
                                               DongReadSpan_AtomId class_atoms);
DONG_API DongResult dong_style_add_class_atom(DongView* view,
                                              DongNodeHandle node,
                                              DongAtomId class_atom);
DONG_API DongResult dong_style_remove_class_atom(DongView* view,
                                                 DongNodeHandle node,
                                                 DongAtomId class_atom);

/** Escape hatch for complex CSS grammar (gradients, shadows, grid tracks). */
DONG_API DongResult dong_style_set_raw_value(DongView* view,
                                             DongNodeHandle node,
                                             DongPropertyId prop_id,
                                             DongStringView css_value);

/* ============================================================================
 * 3. Batch DOM mutation command buffer (pointer-free 32-byte records)
 * ============================================================================ */

typedef uint16_t DongDomMutationOp;

enum DongDomMutationOpValue {
    DONG_MUT_NOP                    = 0,

    /* Tree operations (1..15) */
    DONG_MUT_CREATE_ELEMENT         = 1,  /* target=parent(or 0), node=temp slot(or 0), atom=tag */
    DONG_MUT_CREATE_TEXT            = 2,  /* target=parent(or 0), node=temp slot(or 0), payload.slice=utf8 */
    DONG_MUT_DESTROY_NODE           = 3,  /* target=node */
    DONG_MUT_SET_TEXT               = 4,  /* target=text node, payload.slice=utf8 */
    DONG_MUT_SET_ATTR               = 5,  /* target=node, atom=name, payload.slice=utf8 */
    DONG_MUT_REMOVE_ATTR            = 6,  /* target=node, atom=name */
    DONG_MUT_APPEND_CHILD           = 7,  /* target=parent, node=child */
    DONG_MUT_INSERT_BEFORE          = 8,  /* target=parent, node=child, payload.handle=ref_child */
    DONG_MUT_REMOVE                 = 9,  /* target=node */
    DONG_MUT_CLEAR_CHILDREN         = 10, /* target=parent */
    DONG_MUT_SET_ELEMENT_TEXT       = 11, /* target=element, payload.slice=utf8 */
    DONG_MUT_SET_VALUE              = 12, /* target=element, payload.slice=utf8 */
    DONG_MUT_SET_INNER_HTML         = 13, /* target=element, payload.slice=utf8 */
    DONG_MUT_SET_BOOL_STATE         = 14, /* target=element, atom=DongBoolStateId, payload.u32=0/1 */
    DONG_MUT_DOM_ACTION             = 15, /* target=element, atom=DongDomActionId */

    /* Typed style & scroll operations (16..31) */
    DONG_MUT_STYLE_SET_PX           = 16, /* target=node, prop_id, payload.f32 */
    DONG_MUT_STYLE_SET_PERCENT      = 17, /* target=node, prop_id, payload.f32 */
    DONG_MUT_STYLE_SET_F32          = 18, /* target=node, prop_id, payload.f32 */
    DONG_MUT_STYLE_SET_I32          = 19, /* target=node, prop_id, payload.i32 */
    DONG_MUT_STYLE_SET_COLOR_RGBA8  = 20, /* target=node, prop_id, payload.u32 */
    DONG_MUT_STYLE_SET_ENUM         = 21, /* target=node, prop_id, payload.u32 (low 16 bits) */
    DONG_MUT_STYLE_SET_AUTO         = 22, /* target=node, prop_id */
    DONG_MUT_STYLE_UNSET            = 23, /* target=node, prop_id */
    DONG_MUT_STYLE_SET_CLASS_ATOMS  = 24, /* target=node, payload.slice={atom_offset, count} */
    DONG_MUT_STYLE_ADD_CLASS_ATOM   = 25, /* target=node, atom=class_atom */
    DONG_MUT_STYLE_REMOVE_CLASS_ATOM = 26, /* target=node, atom=class_atom */
    DONG_MUT_STYLE_SET_RAW_VALUE    = 27, /* target=node, prop_id, payload.slice=utf8 */
    DONG_MUT_STYLE_TOGGLE_CLASS_ATOM = 28, /* target=node, atom=class_atom */
    DONG_MUT_SET_SCROLL             = 29  /* target=node, payload.f32x2={scroll_top, scroll_left} */
};

enum DongBoolStateId {
    DONG_BOOL_STATE_CHECKED  = 0,
    DONG_BOOL_STATE_DISABLED = 1
};

enum DongDomActionId {
    DONG_DOM_ACTION_FOCUS              = 0,
    DONG_DOM_ACTION_BLUR               = 1,
    DONG_DOM_ACTION_CLICK              = 2,
    DONG_DOM_ACTION_DIALOG_SHOW        = 3,
    DONG_DOM_ACTION_DIALOG_SHOW_MODAL  = 4,
    DONG_DOM_ACTION_DIALOG_CLOSE       = 5
};

/** Relative byte/element slice into DongDomMutationBatch companion buffers. */
typedef struct DongDomSlice32 {
    uint32_t offset;
    uint32_t len;
} DongDomSlice32;

/** 8-byte tagged-by-op payload for DongDomMutation. */
typedef union DongDomMutationPayload {
    float f32;
    float f32x2[2];
    int32_t i32;
    uint32_t u32;
    DongNodeHandle handle;
    DongDomSlice32 slice;
    uint64_t raw_u64;
} DongDomMutationPayload;

/**
 * Pointer-free, relocatable 32-byte DOM mutation command.
 * For CREATE_ELEMENT / CREATE_TEXT, set `node = {slot_idx, DONG_NODE_HANDLE_TEMP_GEN}`
 * to reference the newly created node in later commands and optionally write it into
 * `batch->out_handles.ptr[slot_idx]`.
 */
typedef struct DongDomMutation {
    DongDomMutationOp op;
    DongPropertyId prop_id;
    DongAtomId atom;
    DongNodeHandle target;
    DongNodeHandle node;
    DongDomMutationPayload payload;
} DongDomMutation;

DONG_DEFINE_SPAN_PAIR(DomMutation, DongDomMutation);

/** Companion-buffer batch descriptor submitted in a single FFI crossing. */
typedef struct DongDomMutationBatch {
    DongReadSpan_DomMutation mutations;
    DongReadSpan_u8 string_data;      /* UTF-8 byte arena for text/attr/raw CSS slices */
    DongReadSpan_AtomId atom_data;    /* AtomId arena for STYLE_SET_CLASS_ATOMS slices */
    DongSpan_NodeHandle out_handles;  /* Optional outputs indexed by temp handle slot */
} DongDomMutationBatch;

DONG_API DongResult dong_dom_apply_mutations(DongView* view,
                                             const DongDomMutationBatch* batch,
                                             uint32_t* out_failed_index);

/* ============================================================================
 * 4. Flat UI events (single-pass Capture -> Target -> Bubble, no SDL keycodes)
 * ============================================================================ */

typedef uint16_t DongUiEventKind;

enum DongUiEventKindValue {
    DONG_EVT_NONE               = 0,

    /* Mouse / click (1..15) */
    DONG_EVT_CLICK              = 1,
    DONG_EVT_DOUBLE_CLICK       = 2,
    DONG_EVT_MOUSE_MOVE         = 3,
    DONG_EVT_MOUSE_DOWN         = 4,
    DONG_EVT_MOUSE_UP           = 5,
    DONG_EVT_MOUSE_ENTER        = 6,
    DONG_EVT_MOUSE_LEAVE        = 7,
    DONG_EVT_WHEEL              = 8,

    /* Unified pointer (16..31) */
    DONG_EVT_POINTER_DOWN       = 16,
    DONG_EVT_POINTER_UP         = 17,
    DONG_EVT_POINTER_MOVE       = 18,
    DONG_EVT_POINTER_ENTER      = 19,
    DONG_EVT_POINTER_LEAVE      = 20,
    DONG_EVT_POINTER_OVER       = 21,
    DONG_EVT_POINTER_OUT        = 22,
    DONG_EVT_POINTER_CANCEL     = 23,

    /* Keyboard / text input (32..47) */
    DONG_EVT_KEY_DOWN           = 32,
    DONG_EVT_KEY_UP             = 33,
    DONG_EVT_KEY_PRESS          = 34,
    DONG_EVT_TEXT_INPUT         = 35,

    /* Focus / form (48..63) */
    DONG_EVT_FOCUS              = 48,
    DONG_EVT_BLUR               = 49,
    DONG_EVT_CHANGE             = 50,
    DONG_EVT_INPUT              = 51,
    DONG_EVT_BEFORE_INPUT       = 52,
    DONG_EVT_SUBMIT             = 53,

    /* Clipboard (64..71) */
    DONG_EVT_COPY               = 64,
    DONG_EVT_CUT                = 65,
    DONG_EVT_PASTE              = 66,

    /* Layout / lifecycle / dialog (72..87) */
    DONG_EVT_SCROLL             = 72,
    DONG_EVT_RESIZE             = 73,
    DONG_EVT_DOM_CONTENT_LOADED = 74,
    DONG_EVT_TOGGLE             = 75,
    DONG_EVT_CLOSE              = 76,
    DONG_EVT_CANCEL             = 77,

    /* Drag & drop (88..103) */
    DONG_EVT_DRAG_START         = 88,
    DONG_EVT_DRAG               = 89,
    DONG_EVT_DRAG_ENTER         = 90,
    DONG_EVT_DRAG_LEAVE         = 91,
    DONG_EVT_DRAG_OVER          = 92,
    DONG_EVT_DROP               = 93,
    DONG_EVT_DRAG_END           = 94,

    /* Gamepad / media / animation / custom (104+) */
    DONG_EVT_GAMEPAD_BUTTON        = 104,

    /* Media events (108..119) */
    DONG_EVT_MEDIA_LOADED_METADATA = 108,
    DONG_EVT_MEDIA_LOADED_DATA     = 109,
    DONG_EVT_MEDIA_CAN_PLAY        = 110,
    DONG_EVT_MEDIA_PLAY            = 111,
    DONG_EVT_MEDIA_PLAYING         = 112,
    DONG_EVT_MEDIA_PAUSE           = 113,
    DONG_EVT_MEDIA_TIME_UPDATE     = 114,
    DONG_EVT_MEDIA_SEEKING         = 115,
    DONG_EVT_MEDIA_SEEKED          = 116,
    DONG_EVT_MEDIA_ENDED           = 117,
    DONG_EVT_MEDIA_ERROR           = 118,

    /* CSS Animation / Transition events (120..127) */
    DONG_EVT_ANIMATION_START       = 120,
    DONG_EVT_ANIMATION_ITERATION   = 121,
    DONG_EVT_ANIMATION_END         = 122,
    DONG_EVT_TRANSITION_RUN        = 123,
    DONG_EVT_TRANSITION_END        = 124,

    DONG_EVT_CUSTOM                = 128
};

typedef uint8_t DongEventPhase;

enum DongEventPhaseValue {
    DONG_EVT_PHASE_NONE      = 0,
    DONG_EVT_PHASE_CAPTURING = 1,
    DONG_EVT_PHASE_AT_TARGET = 2,
    DONG_EVT_PHASE_BUBBLING  = 3
};

/** Bitmask for listener registration phase filtering. */
enum DongEventPhaseMask {
    DONG_EVT_MASK_CAPTURE = 1u << 0,
    DONG_EVT_MASK_TARGET  = 1u << 1,
    DONG_EVT_MASK_BUBBLE  = 1u << 2,
    DONG_EVT_MASK_ALL     = 0x07u
};

/** Bitmask stored in DongUiEvent.flags. */
enum DongEventFlags {
    DONG_EVT_FLAG_TRUSTED           = 1u << 0,
    DONG_EVT_FLAG_REPEAT            = 1u << 1,
    DONG_EVT_FLAG_BUBBLES           = 1u << 2,
    DONG_EVT_FLAG_CANCELABLE        = 1u << 3,
    DONG_EVT_FLAG_PREVENTED         = 1u << 4,
    DONG_EVT_FLAG_STOPPED           = 1u << 5,
    DONG_EVT_FLAG_STOPPED_IMMEDIATE = 1u << 6,
    DONG_EVT_FLAG_IS_PRIMARY        = 1u << 7
};

/** Return bitmask from DongUiEventCallback controlling core single-pass dispatch. */
enum DongEventDispatchAction {
    DONG_EVT_ACTION_NONE              = 0,
    DONG_EVT_ACTION_PREVENT_DEFAULT   = 1u << 0,
    DONG_EVT_ACTION_STOP_PROPAGATION  = 1u << 1,
    DONG_EVT_ACTION_STOP_IMMEDIATE    = 1u << 2
};

typedef uint8_t DongKeyMods;

enum DongKeyModsMask {
    DONG_MOD_NONE  = 0,
    DONG_MOD_SHIFT = 1u << 0,
    DONG_MOD_CTRL  = 1u << 1,
    DONG_MOD_ALT   = 1u << 2,
    DONG_MOD_META  = 1u << 3,
    DONG_MOD_CAPS  = 1u << 4,
    DONG_MOD_NUM   = 1u << 5
};

typedef uint8_t DongPointerType;

enum DongPointerTypeValue {
    DONG_POINTER_MOUSE = 0,
    DONG_POINTER_TOUCH = 1,
    DONG_POINTER_PEN   = 2
};

/**
 * Platform-agnostic key code (USB HID Keyboard/Keypad Usage IDs, Page 0x07).
 * Host/backend adapters translate OS/window keycodes to DongKeyCode before
 * crossing the ABI; SDL keycodes must never leak across this boundary.
 */
typedef uint32_t DongKeyCode;

enum DongKeyCodeValue {
    DONG_KEY_UNKNOWN     = 0x00u,
    DONG_KEY_A           = 0x04u,
    DONG_KEY_B           = 0x05u,
    DONG_KEY_C           = 0x06u,
    DONG_KEY_D           = 0x07u,
    DONG_KEY_E           = 0x08u,
    DONG_KEY_F           = 0x09u,
    DONG_KEY_G           = 0x0Au,
    DONG_KEY_H           = 0x0Bu,
    DONG_KEY_I           = 0x0Cu,
    DONG_KEY_J           = 0x0Du,
    DONG_KEY_K           = 0x0Eu,
    DONG_KEY_L           = 0x0Fu,
    DONG_KEY_M           = 0x10u,
    DONG_KEY_N           = 0x11u,
    DONG_KEY_O           = 0x12u,
    DONG_KEY_P           = 0x13u,
    DONG_KEY_Q           = 0x14u,
    DONG_KEY_R           = 0x15u,
    DONG_KEY_S           = 0x16u,
    DONG_KEY_T           = 0x17u,
    DONG_KEY_U           = 0x18u,
    DONG_KEY_V           = 0x19u,
    DONG_KEY_W           = 0x1Au,
    DONG_KEY_X           = 0x1Bu,
    DONG_KEY_Y           = 0x1Cu,
    DONG_KEY_Z           = 0x1Du,
    DONG_KEY_1           = 0x1Eu,
    DONG_KEY_2           = 0x1Fu,
    DONG_KEY_3           = 0x20u,
    DONG_KEY_4           = 0x21u,
    DONG_KEY_5           = 0x22u,
    DONG_KEY_6           = 0x23u,
    DONG_KEY_7           = 0x24u,
    DONG_KEY_8           = 0x25u,
    DONG_KEY_9           = 0x26u,
    DONG_KEY_0           = 0x27u,
    DONG_KEY_ENTER       = 0x28u,
    DONG_KEY_ESCAPE      = 0x29u,
    DONG_KEY_BACKSPACE   = 0x2Au,
    DONG_KEY_TAB         = 0x2Bu,
    DONG_KEY_SPACE       = 0x2Cu,
    DONG_KEY_MINUS       = 0x2Du,
    DONG_KEY_EQUAL       = 0x2Eu,
    DONG_KEY_LBRACKET    = 0x2Fu,
    DONG_KEY_RBRACKET    = 0x30u,
    DONG_KEY_BACKSLASH   = 0x31u,
    DONG_KEY_SEMICOLON   = 0x33u,
    DONG_KEY_APOSTROPHE  = 0x34u,
    DONG_KEY_GRAVE       = 0x35u,
    DONG_KEY_COMMA       = 0x36u,
    DONG_KEY_PERIOD      = 0x37u,
    DONG_KEY_SLASH       = 0x38u,
    DONG_KEY_CAPS_LOCK   = 0x39u,
    DONG_KEY_F1          = 0x3Au,
    DONG_KEY_F2          = 0x3Bu,
    DONG_KEY_F3          = 0x3Cu,
    DONG_KEY_F4          = 0x3Du,
    DONG_KEY_F5          = 0x3Eu,
    DONG_KEY_F6          = 0x3Fu,
    DONG_KEY_F7          = 0x40u,
    DONG_KEY_F8          = 0x41u,
    DONG_KEY_F9          = 0x42u,
    DONG_KEY_F10         = 0x43u,
    DONG_KEY_F11         = 0x44u,
    DONG_KEY_F12         = 0x45u,
    DONG_KEY_INSERT      = 0x49u,
    DONG_KEY_HOME        = 0x4Au,
    DONG_KEY_PAGE_UP     = 0x4Bu,
    DONG_KEY_DELETE      = 0x4Cu,
    DONG_KEY_END         = 0x4Du,
    DONG_KEY_PAGE_DOWN   = 0x4Eu,
    DONG_KEY_RIGHT       = 0x4Fu,
    DONG_KEY_LEFT        = 0x50u,
    DONG_KEY_DOWN        = 0x51u,
    DONG_KEY_UP          = 0x52u,
    DONG_KEY_LEFT_CTRL   = 0xE0u,
    DONG_KEY_LEFT_SHIFT  = 0xE1u,
    DONG_KEY_LEFT_ALT    = 0xE2u,
    DONG_KEY_LEFT_META   = 0xE3u,
    DONG_KEY_RIGHT_CTRL  = 0xE4u,
    DONG_KEY_RIGHT_SHIFT = 0xE5u,
    DONG_KEY_RIGHT_ALT   = 0xE6u,
    DONG_KEY_RIGHT_META  = 0xE7u
};

/**
 * Pointer-free 64-byte event record (1 cache line).
 * Core executes a single Capture -> Target -> Bubble pass; listeners return
 * DongEventDispatchAction flags directly without re-entrant bubbling.
 */
typedef struct DongUiEvent {
    DongUiEventKind kind;
    DongEventPhase phase;
    uint8_t flags;                  /* DongEventFlags bitmask */
    DongKeyMods modifiers;          /* DongKeyModsMask bitmask */
    DongPointerType pointer_type;
    int8_t button;                  /* -1=none, 0=primary, 1=middle, 2=secondary, 3=x1, 4=x2 */
    uint8_t buttons;                /* Bitmask of held mouse/pointer buttons */
    DongNodeHandle target;
    DongNodeHandle current_target;
    DongNodeHandle related_target;  /* Focus/blur/enter/leave peer node */
    float x;                        /* Viewport X (px) */
    float y;                        /* Viewport Y (px) */
    float offset_x;                 /* Local X relative to target box (px) */
    float offset_y;                 /* Local Y relative to target box (px) */
    float delta_x;                  /* Wheel delta X (or pointer tilt X) */
    float delta_y;                  /* Wheel delta Y; positive = scroll down */
    DongKeyCode key_code;           /* Platform-agnostic USB HID Usage ID */
    uint32_t codepoint_or_id;       /* UTF-32 codepoint, pointer_id, or gamepad_id */
} DongUiEvent;

DONG_DEFINE_SPAN_PAIR(UiEvent, DongUiEvent);

typedef uint8_t (*DongUiEventCallback)(void* user_data,
                                       DongView* view,
                                       const DongUiEvent* event);

DONG_API DongResult dong_event_set_callback(DongView* view,
                                            DongUiEventCallback callback,
                                            void* user_data);
DONG_API DongResult dong_event_listen(DongView* view,
                                      DongNodeHandle node,
                                      DongUiEventKind kind,
                                      uint8_t phase_mask,
                                      uint64_t* out_listener_id);
DONG_API DongResult dong_event_unlisten(DongView* view,
                                        DongNodeHandle node,
                                        uint64_t listener_id);
DONG_API DongResult dong_event_poll(DongView* view,
                                    DongSpan_UiEvent out_events,
                                    uint32_t* out_count);
DONG_API DongResult dong_event_dispatch(DongView* view,
                                        const DongUiEvent* event,
                                        uint8_t* out_action_flags);

/* ============================================================================
 * 5a. SceneGraph fast-path (per-view retained UI nodes)
 * ============================================================================ */

typedef uint16_t DongScenePropId;

enum DongScenePropIdValue {
    DONG_SCENE_PROP_NONE                = 0,

    /* Float properties (1..15) */
    DONG_SCENE_PROP_X                   = 1,
    DONG_SCENE_PROP_Y                   = 2,
    DONG_SCENE_PROP_WIDTH               = 3,
    DONG_SCENE_PROP_HEIGHT              = 4,
    DONG_SCENE_PROP_Z_ORDER             = 5,
    DONG_SCENE_PROP_BORDER_WIDTH        = 6,
    DONG_SCENE_PROP_BORDER_TOP_WIDTH    = 7,
    DONG_SCENE_PROP_BORDER_RIGHT_WIDTH  = 8,
    DONG_SCENE_PROP_BORDER_BOTTOM_WIDTH = 9,
    DONG_SCENE_PROP_BORDER_LEFT_WIDTH   = 10,
    DONG_SCENE_PROP_BORDER_RADIUS       = 11,
    DONG_SCENE_PROP_OPACITY             = 12,
    DONG_SCENE_PROP_FONT_SIZE           = 13,
    DONG_SCENE_PROP_LINE_HEIGHT         = 14,
    DONG_SCENE_PROP_ROTATION            = 15,

    /* Color properties (16..23) */
    DONG_SCENE_PROP_BACKGROUND_COLOR    = 16,
    DONG_SCENE_PROP_BORDER_COLOR        = 17,
    DONG_SCENE_PROP_BORDER_TOP_COLOR    = 18,
    DONG_SCENE_PROP_BORDER_RIGHT_COLOR  = 19,
    DONG_SCENE_PROP_BORDER_BOTTOM_COLOR = 20,
    DONG_SCENE_PROP_BORDER_LEFT_COLOR   = 21,
    DONG_SCENE_PROP_TEXT_COLOR          = 22,

    /* String properties (24..31) */
    DONG_SCENE_PROP_TEXT                = 24,
    DONG_SCENE_PROP_NAME                = 25,
    DONG_SCENE_PROP_FONT_FAMILY         = 26,
    DONG_SCENE_PROP_FONT_WEIGHT         = 27,
    DONG_SCENE_PROP_TEXT_ALIGN          = 28,
    DONG_SCENE_PROP_IMAGE_SRC           = 29,

    /* Bool properties (32+) */
    DONG_SCENE_PROP_VISIBLE             = 32
};

DONG_API DongResult dong_scene_create_node(DongView* view,
                                           DongSceneNodeHandle parent,
                                           DongSceneNodeHandle* out_node);
DONG_API DongResult dong_scene_destroy_node(DongView* view, DongSceneNodeHandle node);
DONG_API DongResult dong_scene_clear(DongView* view);
DONG_API DongResult dong_scene_find_by_name(const DongView* view,
                                            DongStringView name,
                                            DongSceneNodeHandle* out_node);

DONG_API DongResult dong_scene_set_f32(DongView* view,
                                       DongSceneNodeHandle node,
                                       DongScenePropId prop_id,
                                       float value);
DONG_API DongResult dong_scene_set_color(DongView* view,
                                         DongSceneNodeHandle node,
                                         DongScenePropId prop_id,
                                         DongColorRgba8 rgba8);
DONG_API DongResult dong_scene_set_text(DongView* view,
                                        DongSceneNodeHandle node,
                                        DongScenePropId prop_id,
                                        DongStringView text);
DONG_API DongResult dong_scene_set_bool(DongView* view,
                                        DongSceneNodeHandle node,
                                        DongScenePropId prop_id,
                                        DongBool value);

/* ============================================================================
 * 5b. DirectDraw fast-path (ECS @system zero-alloc quad streaming)
 * ============================================================================ */

typedef uint16_t DongQuadMaterial;

enum DongQuadMaterialValue {
    DONG_QUAD_MAT_SOLID     = 0, /* params unused */
    DONG_QUAD_MAT_ROUNDED   = 1, /* params={radius, stroke_width, 0, 0} */
    DONG_QUAD_MAT_SHADOW    = 2, /* params={radius, stroke_width, blur, spread} */
    DONG_QUAD_MAT_TEXTURED  = 3, /* uv + texture_id; params={radius, 0, 0, 0} */
    DONG_QUAD_MAT_ROUNDED4  = 4, /* params={r_tl, r_tr, r_br, r_bl} */
    DONG_QUAD_MAT_SDF_GLYPH = 5  /* uv + texture_id; params={sdf_range, weight, outline, soft} */
};

enum DongQuadFlagsMask {
    DONG_QUAD_FLAG_NONE       = 0,
    DONG_QUAD_FLAG_ADDITIVE   = 1u << 0,
    DONG_QUAD_FLAG_PIXELATED  = 1u << 1,
    DONG_QUAD_FLAG_INSET      = 1u << 2,
    DONG_QUAD_FLAG_SCREEN_ABS = 1u << 3
};

/**
 * 64-byte pointer-free instanced quad record for direct ECS rendering
 * (damage numbers, particles, radar blips, HUD icons).
 * `color` is premultiplied sRGB 0xRRGGBBAA matching pipeline blend (One, InvSrcAlpha).
 */
typedef struct DongQuadInstance {
    float rect[4];            /* x, y, width, height (viewport px) */
    float uv[4];              /* u0, v0, u1, v1 (atlas/texture UV; 0 for solid) */
    DongColorRgba8 color;     /* Premultiplied 0xRRGGBBAA */
    uint32_t texture_id;      /* 0 = solid/untextured, >0 = engine image/atlas handle */
    DongQuadMaterial material;
    uint16_t flags;           /* DongQuadFlagsMask */
    float rotation;           /* Rotation around quad center (radians) */
    float params[4];          /* Material-specific parameters */
} DongQuadInstance;

DONG_DEFINE_SPAN_PAIR(QuadInstance, DongQuadInstance);

DONG_API DongResult dong_direct_draw_clear(DongView* view);
DONG_API DongResult dong_direct_draw_quads(DongView* view,
                                           DongReadSpan_QuadInstance quads);
DONG_API DongResult dong_direct_draw_quads_layered(DongView* view,
                                                   int32_t layer_z,
                                                   uint32_t clip_id,
                                                   DongReadSpan_QuadInstance quads);

/* ============================================================================
 * Compile-time ABI layout verification (C11 _Static_assert / C++20 static_assert)
 * ============================================================================ */

DONG_STATIC_ASSERT(sizeof(DongDomMutationOp) == 2, "DongDomMutationOp must be 2 bytes");
DONG_STATIC_ASSERT(sizeof(DongDomSlice32) == 8, "DongDomSlice32 must be 8 bytes");
DONG_STATIC_ASSERT(DONG_ALIGNOF(DongDomSlice32) == 4, "DongDomSlice32 align must be 4");
DONG_STATIC_ASSERT(offsetof(DongDomSlice32, offset) == 0, "DongDomSlice32.offset");
DONG_STATIC_ASSERT(offsetof(DongDomSlice32, len) == 4, "DongDomSlice32.len");

DONG_STATIC_ASSERT(sizeof(DongDomMutationPayload) == 8, "DongDomMutationPayload must be 8 bytes");

DONG_STATIC_ASSERT(sizeof(DongDomMutation) == 32, "DongDomMutation must be 32 bytes");
DONG_STATIC_ASSERT(offsetof(DongDomMutation, op) == 0, "DongDomMutation.op offset");
DONG_STATIC_ASSERT(offsetof(DongDomMutation, prop_id) == 2, "DongDomMutation.prop_id offset");
DONG_STATIC_ASSERT(offsetof(DongDomMutation, atom) == 4, "DongDomMutation.atom offset");
DONG_STATIC_ASSERT(offsetof(DongDomMutation, target) == 8, "DongDomMutation.target offset");
DONG_STATIC_ASSERT(offsetof(DongDomMutation, node) == 16, "DongDomMutation.node offset");
DONG_STATIC_ASSERT(offsetof(DongDomMutation, payload) == 24, "DongDomMutation.payload offset");

#if UINTPTR_MAX == UINT64_MAX
DONG_STATIC_ASSERT(DONG_ALIGNOF(DongDomMutationPayload) == 8, "Payload align 8 on 64-bit");
DONG_STATIC_ASSERT(DONG_ALIGNOF(DongDomMutation) == 8, "DongDomMutation align 8 on 64-bit");
DONG_STATIC_ASSERT(sizeof(DongDomMutationBatch) == 64, "DongDomMutationBatch must be 64 bytes on 64-bit");
DONG_STATIC_ASSERT(DONG_ALIGNOF(DongDomMutationBatch) == 8, "DongDomMutationBatch align 8 on 64-bit");
DONG_STATIC_ASSERT(offsetof(DongDomMutationBatch, mutations) == 0, "batch.mutations offset");
DONG_STATIC_ASSERT(offsetof(DongDomMutationBatch, string_data) == 16, "batch.string_data offset");
DONG_STATIC_ASSERT(offsetof(DongDomMutationBatch, atom_data) == 32, "batch.atom_data offset");
DONG_STATIC_ASSERT(offsetof(DongDomMutationBatch, out_handles) == 48, "batch.out_handles offset");
DONG_STATIC_ASSERT(sizeof(DongSpan_DomMutation) == 16, "Span_DomMutation size 64-bit");
DONG_STATIC_ASSERT(sizeof(DongSpan_UiEvent) == 16, "Span_UiEvent size 64-bit");
DONG_STATIC_ASSERT(sizeof(DongSpan_QuadInstance) == 16, "Span_QuadInstance size 64-bit");
#elif UINTPTR_MAX == UINT32_MAX
DONG_STATIC_ASSERT(sizeof(DongDomMutationBatch) == 32, "DongDomMutationBatch must be 32 bytes on 32-bit");
DONG_STATIC_ASSERT(DONG_ALIGNOF(DongDomMutationBatch) == 4, "DongDomMutationBatch align 4 on 32-bit");
DONG_STATIC_ASSERT(offsetof(DongDomMutationBatch, mutations) == 0, "batch.mutations offset");
DONG_STATIC_ASSERT(offsetof(DongDomMutationBatch, string_data) == 8, "batch.string_data offset");
DONG_STATIC_ASSERT(offsetof(DongDomMutationBatch, atom_data) == 16, "batch.atom_data offset");
DONG_STATIC_ASSERT(offsetof(DongDomMutationBatch, out_handles) == 24, "batch.out_handles offset");
DONG_STATIC_ASSERT(sizeof(DongSpan_DomMutation) == 8, "Span_DomMutation size 32-bit");
DONG_STATIC_ASSERT(sizeof(DongSpan_UiEvent) == 8, "Span_UiEvent size 32-bit");
DONG_STATIC_ASSERT(sizeof(DongSpan_QuadInstance) == 8, "Span_QuadInstance size 32-bit");
#endif

DONG_STATIC_ASSERT(sizeof(DongUiEventKind) == 2, "DongUiEventKind must be 2 bytes");
DONG_STATIC_ASSERT(sizeof(DongEventPhase) == 1, "DongEventPhase must be 1 byte");
DONG_STATIC_ASSERT(sizeof(DongKeyMods) == 1, "DongKeyMods must be 1 byte");
DONG_STATIC_ASSERT(sizeof(DongPointerType) == 1, "DongPointerType must be 1 byte");
DONG_STATIC_ASSERT(sizeof(DongKeyCode) == 4, "DongKeyCode must be 4 bytes");

DONG_STATIC_ASSERT(sizeof(DongUiEvent) == 64, "DongUiEvent must be 64 bytes");
DONG_STATIC_ASSERT(DONG_ALIGNOF(DongUiEvent) == 4, "DongUiEvent align must be 4");
DONG_STATIC_ASSERT(offsetof(DongUiEvent, kind) == 0, "DongUiEvent.kind offset");
DONG_STATIC_ASSERT(offsetof(DongUiEvent, phase) == 2, "DongUiEvent.phase offset");
DONG_STATIC_ASSERT(offsetof(DongUiEvent, flags) == 3, "DongUiEvent.flags offset");
DONG_STATIC_ASSERT(offsetof(DongUiEvent, modifiers) == 4, "DongUiEvent.modifiers offset");
DONG_STATIC_ASSERT(offsetof(DongUiEvent, pointer_type) == 5, "DongUiEvent.pointer_type offset");
DONG_STATIC_ASSERT(offsetof(DongUiEvent, button) == 6, "DongUiEvent.button offset");
DONG_STATIC_ASSERT(offsetof(DongUiEvent, buttons) == 7, "DongUiEvent.buttons offset");
DONG_STATIC_ASSERT(offsetof(DongUiEvent, target) == 8, "DongUiEvent.target offset");
DONG_STATIC_ASSERT(offsetof(DongUiEvent, current_target) == 16, "DongUiEvent.current_target offset");
DONG_STATIC_ASSERT(offsetof(DongUiEvent, related_target) == 24, "DongUiEvent.related_target offset");
DONG_STATIC_ASSERT(offsetof(DongUiEvent, x) == 32, "DongUiEvent.x offset");
DONG_STATIC_ASSERT(offsetof(DongUiEvent, y) == 36, "DongUiEvent.y offset");
DONG_STATIC_ASSERT(offsetof(DongUiEvent, offset_x) == 40, "DongUiEvent.offset_x offset");
DONG_STATIC_ASSERT(offsetof(DongUiEvent, offset_y) == 44, "DongUiEvent.offset_y offset");
DONG_STATIC_ASSERT(offsetof(DongUiEvent, delta_x) == 48, "DongUiEvent.delta_x offset");
DONG_STATIC_ASSERT(offsetof(DongUiEvent, delta_y) == 52, "DongUiEvent.delta_y offset");
DONG_STATIC_ASSERT(offsetof(DongUiEvent, key_code) == 56, "DongUiEvent.key_code offset");
DONG_STATIC_ASSERT(offsetof(DongUiEvent, codepoint_or_id) == 60, "DongUiEvent.codepoint_or_id offset");

DONG_STATIC_ASSERT(sizeof(DongScenePropId) == 2, "DongScenePropId must be 2 bytes");
DONG_STATIC_ASSERT(sizeof(DongQuadMaterial) == 2, "DongQuadMaterial must be 2 bytes");

DONG_STATIC_ASSERT(sizeof(DongQuadInstance) == 64, "DongQuadInstance must be 64 bytes");
DONG_STATIC_ASSERT(DONG_ALIGNOF(DongQuadInstance) == 4, "DongQuadInstance align must be 4");
DONG_STATIC_ASSERT(offsetof(DongQuadInstance, rect) == 0, "DongQuadInstance.rect offset");
DONG_STATIC_ASSERT(offsetof(DongQuadInstance, uv) == 16, "DongQuadInstance.uv offset");
DONG_STATIC_ASSERT(offsetof(DongQuadInstance, color) == 32, "DongQuadInstance.color offset");
DONG_STATIC_ASSERT(offsetof(DongQuadInstance, texture_id) == 36, "DongQuadInstance.texture_id offset");
DONG_STATIC_ASSERT(offsetof(DongQuadInstance, material) == 40, "DongQuadInstance.material offset");
DONG_STATIC_ASSERT(offsetof(DongQuadInstance, flags) == 42, "DongQuadInstance.flags offset");
DONG_STATIC_ASSERT(offsetof(DongQuadInstance, rotation) == 44, "DongQuadInstance.rotation offset");
DONG_STATIC_ASSERT(offsetof(DongQuadInstance, params) == 48, "DongQuadInstance.params offset");

#ifdef __cplusplus
}
#endif

#endif /* DONG_TSFG_ABI_H */
