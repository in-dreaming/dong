#ifndef DONG_H
#define DONG_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// =============================================================================
// DLL export/import macros
// =============================================================================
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

// =============================================================================
// Dong public C ABI (stable entrypoints)
// =============================================================================

// Increment this when making a breaking ABI change.
#define DONG_API_VERSION 3u

typedef struct dong_engine_t dong_engine_t;
typedef struct dong_context_t dong_context_t;
struct DongGPUDriver;
typedef struct DongGPUDriver DongGPUDriver;

typedef enum dong_result_t {
    DONG_OK = 0,
    DONG_ERR_INVALID_ARG = 1,
    DONG_ERR_VERSION_MISMATCH = 2,
    DONG_ERR_PLUGIN_MISSING_CAP = 3,
    DONG_ERR_NOT_IMPLEMENTED = 4,
    DONG_ERR_INTERNAL = 255,
} dong_result_t;

// Plugin API is a separate C ABI header.
#include "dong_plugin_api.h"

typedef struct dong_context_desc_t {
    uint32_t api_version;        // must be DONG_API_VERSION
    DongGPUDriver* gpu_driver;   // optional: GPU driver for shared GlyphAtlas initialization (NULL = headless/lazy)
} dong_context_desc_t;

typedef struct dong_context_stats_t {
    uint32_t view_count;                 // live EngineViews bound to this context
    uint32_t glyph_atlas_tier_count;     // initialized shared GlyphAtlas tiers
    uint64_t glyph_atlas_memory_bytes;   // estimated GPU memory used by shared GlyphAtlas tiers
    uint64_t total_memory_bytes;         // total shared context cache/atlas memory bytes
} dong_context_stats_t;

typedef struct dong_engine_desc_t {
    uint32_t api_version;        // must be DONG_API_VERSION
    uint32_t plugin_api_version; // must be DONG_PLUGIN_API_VERSION
    const dong_plugin_vtable_t* plugin;
    void* plugin_user;
    const char* html;            // optional: initial HTML content to load
    uint32_t width;              // window width (0 = default 960)
    uint32_t height;             // window height (0 = default 540)
    dong_context_t* context;     // optional: shared engine context (NULL = process-default context)
} dong_engine_desc_t;


// ABI version query
DONG_API uint32_t dong_get_api_version(void);

// Explicit shared engine context lifecycle (per-context GlyphAtlas, SlugFontCache, font caches).
// Passing NULL in dong_engine_desc_t::context uses the process-default context automatically.
DONG_API dong_result_t dong_context_create(const dong_context_desc_t* desc, dong_context_t** out_context);
DONG_API void dong_context_destroy(dong_context_t* context);
DONG_API dong_result_t dong_context_get_stats(const dong_context_t* context, dong_context_stats_t* out_stats);

// Engine lifecycle
// NOTE: In current codebase this is a thin wrapper. Full pluginized behavior will
// be implemented during the refactor (dong.dll must not depend on SDL).
DONG_API dong_result_t dong_engine_create(const dong_engine_desc_t* desc, dong_engine_t** out_engine);
DONG_API void dong_engine_destroy(dong_engine_t* engine);

// Drive one tick/frame (update + render).
// For headless tests this may be a no-op depending on configuration.
DONG_API dong_result_t dong_engine_tick(dong_engine_t* engine);

// Load HTML content into the engine.
DONG_API dong_result_t dong_engine_load_html(dong_engine_t* engine, const char* html);

// Resize the engine viewport.
DONG_API dong_result_t dong_engine_resize(dong_engine_t* engine, uint32_t width, uint32_t height);

// Set GPU device and window for rendering (must be called before first tick if using GPU).
// The device and window are owned by the caller (typically the plugin).
DONG_API dong_result_t dong_engine_set_gpu(dong_engine_t* engine, void* gpu_device, void* window);

// Set resource root for resolving relative asset/script paths.
DONG_API dong_result_t dong_engine_set_resource_root(dong_engine_t* engine, const char* root);

// Query cursor at a given position (returns CSS cursor name; valid until next tick).
DONG_API const char* dong_engine_get_cursor_at(dong_engine_t* engine, int32_t x, int32_t y);

// Platform-neutral key codes passed to dong_engine_send_key().
// Printable ASCII keys ('!'..'~', 0x21..0x7E) use their ASCII code points directly
// (lowercase 'a'..'z' preferred for letters). Control/whitespace keys match ASCII.
typedef enum dong_key_code_t {
    DONG_KEY_UNKNOWN     = 0,

    /* ASCII control & whitespace keys */
    DONG_KEY_BACKSPACE   = 8,
    DONG_KEY_TAB         = 9,
    DONG_KEY_ENTER       = 13,
    DONG_KEY_ESCAPE      = 27,
    DONG_KEY_SPACE       = 32,
    DONG_KEY_DELETE      = 127,

    /* Navigation & editing keys */
    DONG_KEY_INSERT      = 0x100,
    DONG_KEY_HOME        = 0x101,
    DONG_KEY_END         = 0x102,
    DONG_KEY_PAGE_UP     = 0x103,
    DONG_KEY_PAGE_DOWN   = 0x104,
    DONG_KEY_LEFT        = 0x105,
    DONG_KEY_RIGHT       = 0x106,
    DONG_KEY_UP          = 0x107,
    DONG_KEY_DOWN        = 0x108,
    DONG_KEY_KP_ENTER    = 0x109,

    /* Function keys */
    DONG_KEY_F1          = 0x110,
    DONG_KEY_F2          = 0x111,
    DONG_KEY_F3          = 0x112,
    DONG_KEY_F4          = 0x113,
    DONG_KEY_F5          = 0x114,
    DONG_KEY_F6          = 0x115,
    DONG_KEY_F7          = 0x116,
    DONG_KEY_F8          = 0x117,
    DONG_KEY_F9          = 0x118,
    DONG_KEY_F10         = 0x119,
    DONG_KEY_F11         = 0x11A,
    DONG_KEY_F12         = 0x11B,

    /* Modifier keys */
    DONG_KEY_LEFT_CTRL   = 0x120,
    DONG_KEY_LEFT_SHIFT  = 0x121,
    DONG_KEY_LEFT_ALT    = 0x122,
    DONG_KEY_LEFT_META   = 0x123,
    DONG_KEY_RIGHT_CTRL  = 0x124,
    DONG_KEY_RIGHT_SHIFT = 0x125,
    DONG_KEY_RIGHT_ALT   = 0x126,
    DONG_KEY_RIGHT_META  = 0x127,
} dong_key_code_t;

// Input event handling
DONG_API dong_result_t dong_engine_send_mouse_move(dong_engine_t* engine, int32_t x, int32_t y);

DONG_API dong_result_t dong_engine_send_mouse_button(dong_engine_t* engine, int32_t button, int pressed);
DONG_API dong_result_t dong_engine_send_mouse_wheel(dong_engine_t* engine, float delta_x, float delta_y);
DONG_API dong_result_t dong_engine_send_key(dong_engine_t* engine, uint32_t key_code, int pressed);
DONG_API dong_result_t dong_engine_send_text(dong_engine_t* engine, const char* text);
DONG_API dong_result_t dong_engine_send_text_editing(dong_engine_t* engine, const char* text, int32_t cursor, int32_t selection_length);

// =============================================================================
// tsfg Script Engine (Bytecode & AOT Modules)
// =============================================================================

// Load a precompiled .tbc bytecode or AOT .dll/.so module (relative to resource_root or absolute path).
DONG_API dong_result_t dong_engine_load_tsfg_module(
    dong_engine_t* engine,
    const char* module_path);

// Load a precompiled .tbc bytecode module directly from memory (e.g., extracted from .dpkg).
DONG_API dong_result_t dong_engine_load_tsfg_bytecode(
    dong_engine_t* engine,
    const char* module_name,
    const uint8_t* bytecode_ptr,
    size_t bytecode_len);

// Load a statically linked tsfg AOT module by registered slug (e.g., wasm32 / iOS static AOT).
DONG_API dong_result_t dong_engine_load_tsfg_static_module(
    dong_engine_t* engine,
    const char* module_slug);

// Hot-reload a tsfg .tbc bytecode module from memory (preserving DOM & GPU atlases).
DONG_API dong_result_t dong_engine_hot_reload_tsfg_bytecode(
    dong_engine_t* engine,
    const char* module_name,
    const uint8_t* bytecode_ptr,
    size_t bytecode_len);

// Configure default tsfg heap and arena quotas (in bytes) for newly created ScriptEngine instances.
DONG_API void dong_engine_set_tsfg_default_heap_quota(
    size_t heap_bytes,
    size_t arena_bytes);

// Register an in-memory TTF/OTF font buffer under the given CSS family/weight/italic style.
// Copies the bytes into Dong's memory font store and opens via FT_New_Memory_Face (no disk access).
DONG_API dong_result_t dong_font_register_memory(
    const char* family,
    int32_t weight,
    int32_t italic,
    const uint8_t* font_bytes,
    size_t font_len);

typedef enum dong_script_arg_kind_t {
    DONG_SCRIPT_ARG_I32  = 0,
    DONG_SCRIPT_ARG_I64  = 1,
    DONG_SCRIPT_ARG_F64  = 2,
    DONG_SCRIPT_ARG_BOOL = 3,
    DONG_SCRIPT_ARG_UTF8 = 4,
} dong_script_arg_kind_t;

typedef struct dong_script_arg_t {
    dong_script_arg_kind_t kind;
    union {
        int32_t     i32_val;
        int64_t     i64_val;
        double      f64_val;
        int         bool_val;
        const char* utf8_str;
    };
} dong_script_arg_t;

// Call an exported function from a loaded tsfg module.
// Supports typed scalar / UTF-8 arguments and optional i64 return value.
DONG_API dong_result_t dong_engine_call_tsfg(
    dong_engine_t* engine,
    const char* export_name,
    const dong_script_arg_t* args,
    uint32_t argc,
    int64_t* out_i64_result);

// Query the cumulative managed GC allocation counter of the engine's tsfg runtime
// (for zero-GC hot-path verification).
DONG_API uint64_t dong_engine_get_gc_alloc_count(dong_engine_t* engine);

// Query the last TsfgTrapCode recorded by the engine's tsfg runtime (0 = TSFG_TRAP_NONE,
// 1 = TSFG_TRAP_FUEL, 2 = TSFG_TRAP_DEPTH, 3 = TSFG_TRAP_DIVIDE_ZERO, 4 = TSFG_TRAP_BOUNDS, ...,
// 17 = TSFG_TRAP_CAPABILITY_DENIED).
DONG_API int32_t dong_engine_get_last_tsfg_trap(dong_engine_t* engine);

// Rich diagnostics for the last tsfg runtime trap (populated from tsfg_engine_get_last_trap_info).
typedef struct dong_tsfg_trap_info_t {
    int32_t  trap_code;
    uint32_t pc;
    uint32_t line;
    uint32_t column;
    char     trap_name[64];
    char     function_name[128];
    char     message[256];
} dong_tsfg_trap_info_t;

// Query rich diagnostics for the last tsfg runtime trap.
// Returns 1 if a trap is recorded on the last call (populating *out_info), 0 otherwise.
DONG_API int dong_engine_get_last_tsfg_trap_info(
    dong_engine_t* engine,
    dong_tsfg_trap_info_t* out_info);

// Query the last formatted tsfg error/exception/trap message (UTF-8, NUL-terminated).
// Writes the full byte length (excluding NUL) to *out_len when non-NULL.
// If out_buf is NULL or out_cap is 0, performs a size query only (requires out_len != NULL).
DONG_API dong_result_t dong_engine_get_last_tsfg_error(
    dong_engine_t* engine,
    char* out_buf,
    size_t out_cap,
    size_t* out_len);

// Export the tsfg runtime profiler trace as Chrome Trace JSON (when DONG_PROFILER=1).
// Writes the full JSON byte length (excluding NUL) to *out_len when non-NULL.
// If out_buf is NULL or out_cap is 0, performs a size query only (requires out_len != NULL).
// Otherwise copies min(len, out_cap - 1) bytes plus a NUL terminator into out_buf.
DONG_API dong_result_t dong_engine_export_tsfg_profile_json(
    dong_engine_t* engine,
    char* out_buf,
    size_t out_cap,
    size_t* out_len);

// Callback invoked when a tsfg script calls `@dong/ui`'s `emitHostEvent(eventName, payload)`.
typedef void (*dong_host_event_callback_t)(
    const char* event_name,
    const char* payload_utf8,
    void* user_data);

// Register (or clear with callback == NULL) a host event callback for this view.
DONG_API dong_result_t dong_engine_set_host_event_callback(
    dong_engine_t* engine,
    dong_host_event_callback_t callback,
    void* user_data);

// =============================================================================
// tsfg Signed `.tpak` Production Live-Patching (ECP-0013 / ECP-0014)
// =============================================================================

typedef struct dong_tsfg_tpak_status_t {
    uint32_t has_public_key;
    uint32_t has_base_hash;
    uint32_t has_active_tpak;
    uint32_t has_last_known_good;
    uint64_t active_epoch;
    uint64_t last_known_good_epoch;
    uint32_t patched_fn_count;
    uint32_t rollback_count;
    uint32_t consecutive_traps;
} dong_tsfg_tpak_status_t;

// Pin (or clear with pubkey32 == NULL) the 32-byte Ed25519 public key used to verify `.tpak` archives.
DONG_API dong_result_t dong_engine_set_tsfg_tpak_public_key(
    dong_engine_t* engine,
    const uint8_t pubkey32[32]);

// Pin (or clear with base_hash32 == NULL) the 32-byte base build hash required by `.tpak` archives.
DONG_API dong_result_t dong_engine_set_tsfg_tpak_base_hash(
    dong_engine_t* engine,
    const uint8_t base_hash32[32]);

// Cold-mount a signed `.tpak` live-patch archive from memory (fail-closed without pinned public key).
// Writes the newly active patch epoch to *out_epoch when non-NULL.
DONG_API dong_result_t dong_engine_mount_tsfg_tpak(
    dong_engine_t* engine,
    const uint8_t* tpak_ptr,
    size_t tpak_len,
    uint64_t* out_epoch);

// Cold-mount a signed `.tpak` live-patch archive from disk (relative to resource_root or absolute path).
// Writes the newly active patch epoch to *out_epoch when non-NULL.
DONG_API dong_result_t dong_engine_mount_tsfg_tpak_file(
    dong_engine_t* engine,
    const char* tpak_path,
    uint64_t* out_epoch);

// Atomically roll back the active `.tpak` to last-known-good (or unpatched base).
// Writes the post-rollback active epoch (0 if restored to unpatched base) to *out_epoch when non-NULL.
DONG_API dong_result_t dong_engine_rollback_tsfg_tpak(
    dong_engine_t* engine,
    uint64_t* out_epoch);

// Query current `.tpak` live-patch status, epochs, and rollback/trap counters.
DONG_API dong_result_t dong_engine_get_tsfg_tpak_status(
    const dong_engine_t* engine,
    dong_tsfg_tpak_status_t* out_status);

// =============================================================================
// tsfg Frame-End Quiescent Batch Hot-Reload Commit (ECP-0013)
// =============================================================================

typedef struct dong_tsfg_hot_reload_stats_t {
    uint64_t batch_id;
    uint32_t functions_swapped;
    uint32_t modules_committed;
    uint32_t rollback_count;
} dong_tsfg_hot_reload_stats_t;

// Query whether a staged tsfg hot-reload batch is pending commit (returns 1 if pending, 0 otherwise).
// Steady-state O(1): single relaxed atomic flag load with zero locks and zero allocations.
DONG_API int dong_engine_has_pending_tsfg_hot_reload(const dong_engine_t* engine);

// Commit any staged tsfg hot-reload batch at a quiescent boundary.
// Succeeds with zeroed stats when no batch is pending.
DONG_API dong_result_t dong_engine_commit_pending_tsfg_hot_reload(
    dong_engine_t* engine,
    dong_tsfg_hot_reload_stats_t* out_stats);

// Discard any staged uncommitted tsfg hot-reload batch cleanly.
DONG_API dong_result_t dong_engine_discard_pending_tsfg_hot_reload(dong_engine_t* engine);

// =============================================================================
// tsfg Host Allocator Delegation (ECP-0014)
// =============================================================================

typedef void* (*dong_tsfg_alloc_fn)(void* user_data, size_t size, size_t alignment);
typedef void* (*dong_tsfg_realloc_fn)(void* user_data, void* ptr, size_t old_size, size_t new_size, size_t alignment);
typedef void  (*dong_tsfg_free_fn)(void* user_data, void* ptr, size_t size, size_t alignment);

typedef struct dong_tsfg_allocator_t {
    dong_tsfg_alloc_fn   alloc;
    dong_tsfg_realloc_fn realloc; // optional; NULL falls back to alloc + memcpy + free
    dong_tsfg_free_fn    free;
    void*                user_data;
} dong_tsfg_allocator_t;

// Install (or clear with allocator == NULL to restore default) a custom host allocator
// for the engine's tsfg script runtime. Must be called before scripts are loaded.
DONG_API dong_result_t dong_engine_set_tsfg_allocator(
    dong_engine_t* engine,
    const dong_tsfg_allocator_t* allocator);

// =============================================================================
// Multi-View Shared Script Engine
// =============================================================================

// Create an engine that shares the tsfg ScriptEngine (TsfgEngineHandle)
// with an existing engine. The new engine has its own DOM/Layout/Render but runs
// scripts in the same runtime as script_source.
//
// In TypeScript, the default view targets script_source's DOM.
// The new view is accessible via `getView(view_name)`.
//
// The underlying ScriptEngine is reference-counted across sharing views, so
// views may be destroyed in any order.
DONG_API dong_result_t dong_engine_create_shared_script(
    const dong_engine_desc_t* desc,
    dong_engine_t* script_source,
    const char* view_name,
    dong_engine_t** out_engine);

// =============================================================================
// Text Renderer Mode
// =============================================================================

typedef enum dong_text_renderer_mode_t {
    DONG_TEXT_RENDERER_AUTO = 0,   // Engine picks best available (default: MSDF)
    DONG_TEXT_RENDERER_MSDF = 1,   // Force MSDF atlas-based rendering
    DONG_TEXT_RENDERER_SLUG = 2,   // Force Slug analytical rendering (fallback to MSDF)
} dong_text_renderer_mode_t;

// Set text renderer mode for the engine.
// Can be called at any time; takes effect on next tick.
DONG_API dong_result_t dong_engine_set_text_renderer_mode(dong_engine_t* engine,
                                                          dong_text_renderer_mode_t mode);

// Query current text renderer mode.
DONG_API dong_text_renderer_mode_t dong_engine_get_text_renderer_mode(dong_engine_t* engine);

// =============================================================================
// Rendering (GPU command list access)
// =============================================================================

// Get the current GPU command list (opaque pointer).
// Returns NULL if no commands have been generated.
// The pointer is valid until the next dong_engine_tick() call.
// External renderers can cast this to GPUCommandList* and execute it.
DONG_API const void* dong_engine_get_command_list(dong_engine_t* engine);

// Force regeneration of GPU commands on next tick.
DONG_API void dong_engine_invalidate_commands(dong_engine_t* engine);

// =============================================================================
// View API (legacy / advanced)
// =============================================================================
// Not included by default.
// If you need the view API, include "dong_view.h" explicitly.


// =============================================================================
// Gamepad & Spatial Navigation (P0-4)
// =============================================================================

typedef enum dong_nav_dir_t {
    DONG_NAV_UP = 0,
    DONG_NAV_DOWN = 1,
    DONG_NAV_LEFT = 2,
    DONG_NAV_RIGHT = 3,
    DONG_NAV_NEXT = 4,   // Tab order forward
    DONG_NAV_PREV = 5,   // Tab order backward
} dong_nav_dir_t;

// Programmatic focus navigation. Moves focus from current element in the given direction.
// Returns DONG_OK if focus moved, DONG_ERR_INVALID_ARG if no focusable candidate found.
DONG_API dong_result_t dong_engine_focus_nav(dong_engine_t* engine, dong_nav_dir_t dir);

typedef enum dong_gamepad_button_t {
    DONG_GAMEPAD_DPAD_UP = 0,
    DONG_GAMEPAD_DPAD_DOWN = 1,
    DONG_GAMEPAD_DPAD_LEFT = 2,
    DONG_GAMEPAD_DPAD_RIGHT = 3,
    DONG_GAMEPAD_BUTTON_A = 4,     // confirm / click
    DONG_GAMEPAD_BUTTON_B = 5,     // cancel / back
    DONG_GAMEPAD_BUTTON_X = 6,
    DONG_GAMEPAD_BUTTON_Y = 7,
    DONG_GAMEPAD_LB = 8,
    DONG_GAMEPAD_RB = 9,
    DONG_GAMEPAD_START = 10,
    DONG_GAMEPAD_BACK = 11,
} dong_gamepad_button_t;

// Send gamepad button press/release. Default behaviors:
// - DPad -> spatial focus navigation
// - A -> click focused element
// - B -> dispatch 'gamepadcancel' event (default: close topmost dialog)
// All default behaviors can be intercepted via 'gamepadbutton' script listeners.
DONG_API dong_result_t dong_engine_send_gamepad_button(dong_engine_t* engine,
                                                       int32_t gamepad_id,
                                                       dong_gamepad_button_t button,
                                                       int pressed);

// =============================================================================
// DevTools Diagnostics & Live Inspector (Priority 1.2)
// =============================================================================

typedef struct dong_devtools_frame_stats_t {
    float    frame_ms;
    float    layout_ms;
    float    paint_ms;
    float    script_ms;
    uint32_t dom_node_count;
    uint32_t layout_dirty_nodes;
    uint32_t gpu_draw_calls;
    uint32_t gpu_uber_instances;
    uint32_t atlas_pages;
    float    atlas_occupancy;
    uint64_t tsfg_gc_alloc_total;
    uint32_t tsfg_gc_alloc_frame_delta;
    uint64_t tsfg_fuel_used_frame;
    int32_t  tsfg_last_trap_code;
} dong_devtools_frame_stats_t;

// Query latest per-frame timing, DOM/layout/GPU command list, atlas, and tsfg script stats.
DONG_API dong_result_t dong_engine_get_devtools_stats(
    const dong_engine_t* engine,
    dong_devtools_frame_stats_t* out_stats);

// Hit-test the DOM tree at viewport coordinates (x, y) and return the topmost hit element's node_id.
// Sets *out_node_id = 0 if no element is hit.
DONG_API dong_result_t dong_engine_hit_test_node(
    dong_engine_t* engine,
    int32_t x,
    int32_t y,
    uint64_t* out_node_id);

// Inspect a DOM node by node_id (0 = document body / root) and serialize a UTF-8 JSON snapshot
// containing tag, id, classes, attributes, box model, computedStyle, inlineStyle, and children.
// Writes the full byte length (excluding NUL) to *out_len when non-NULL.
// If out_buf is NULL or out_cap is 0, performs a size query only (requires out_len != NULL).
DONG_API dong_result_t dong_engine_inspect_node_json(
    dong_engine_t* engine,
    uint64_t node_id,
    char* out_buf,
    size_t out_cap,
    size_t* out_len);

// Override a single inline style property on a live DOM node (kebab-case or camelCase),
// immediately triggering incremental style recomputation, layout (when needed), and repaint.
// Passing NULL or empty string "" removes the inline style property.
DONG_API dong_result_t dong_engine_devtools_set_inline_style(
    dong_engine_t* engine,
    uint64_t node_id,
    const char* prop,
    const char* value);

#ifdef __cplusplus
}
#endif

#endif // DONG_H
