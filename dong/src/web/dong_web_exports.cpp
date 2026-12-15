#include "dong.h"
#include "dong_drawlist.h"
#include "dong_platform.h"
#include "dong_file_system.h"
#include "dong_logger.h"
#include "dong_host_text.h"

#include "../core/dong_threading.hpp"
#include "../core/engine_view.hpp"
#include "../render/font_resolver.hpp"
#include "../script/script_host_bridge.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_set>

#if defined(__wasm__)
#define DONG_WEB_IMPORT(name) __attribute__((import_module("dong_host"), import_name(name)))
#define DONG_WEB_EXPORT(name) __attribute__((export_name(name), visibility("default")))
#else
#define DONG_WEB_IMPORT(name)
#define DONG_WEB_EXPORT(name) DONG_API
#endif

namespace {

constexpr uint32_t kMinWebViewportDim = 1u;
constexpr uint32_t kMaxWebViewportDim = 16384u;

uint32_t clampWebViewportDim(uint32_t v, uint32_t fallback_if_zero) {
    const uint32_t base = (v == 0u) ? fallback_if_zero : v;
    return std::clamp(base, kMinWebViewportDim, kMaxWebViewportDim);
}

// ============================================================================
// Live Web Engine Handle Registry (guards double-destroy & stale async callbacks)
// ============================================================================

dong::Mutex& webEngineRegistryMutex() {
    static dong::Mutex s_mtx;
    return s_mtx;
}

std::unordered_set<dong_engine_t*>& liveWebEngines() {
    static std::unordered_set<dong_engine_t*> s_engines;
    return s_engines;
}

bool isLiveWebEngine(dong_engine_t* engine) {
    if (!engine) {
        return false;
    }
    dong::LockGuard<dong::Mutex> lock(webEngineRegistryMutex());
    return liveWebEngines().find(engine) != liveWebEngines().end();
}

bool hasEmbeddedNul(const char* ptr, uint32_t len) {
    return ptr != nullptr && len > 0u && std::memchr(ptr, '\0', static_cast<size_t>(len)) != nullptr;
}

std::string sanitizeUtf8NoNul(const char* ptr, uint32_t len) {
    if (!ptr || len == 0u) {
        return {};
    }
    std::string out;
    out.reserve(static_cast<size_t>(len));
    for (uint32_t i = 0; i < len; ++i) {
        if (ptr[i] == '\0') {
            out.append("\xEF\xBF\xBD", 3u); // U+FFFD replacement instead of silent C-string truncation
        } else {
            out.push_back(ptr[i]);
        }
    }
    return out;
}

// ============================================================================
// Wasm Imports from JS Host ("dong_host" module)
// ============================================================================
#if defined(__wasm__)
extern "C" {
DONG_WEB_IMPORT("log")
void dong_host_log(int32_t level, const char* ptr, uint32_t len);

DONG_WEB_IMPORT("fs_exists")
int32_t dong_host_fs_exists(const char* path_ptr, uint32_t path_len);

DONG_WEB_IMPORT("fs_read_all")
int32_t dong_host_fs_read_all(const char* path_ptr,
                              uint32_t path_len,
                              uint32_t* out_ptr,
                              uint32_t* out_len);

DONG_WEB_IMPORT("fetch_async")
int32_t dong_host_fetch_async(uint32_t view_id,
                              uint32_t req_id,
                              const char* url_ptr,
                              uint32_t url_len);

DONG_WEB_IMPORT("host_event")
void dong_host_host_event(const char* name_ptr,
                          uint32_t name_len,
                          const char* payload_ptr,
                          uint32_t payload_len);

DONG_WEB_IMPORT("can_handle_codepoint")
int32_t dong_host_can_handle_codepoint(uint32_t codepoint,
                                       const char* fam_ptr,
                                       uint32_t fam_len);

DONG_WEB_IMPORT("text_measure")
int32_t dong_host_text_measure(const char* txt_ptr,
                               uint32_t txt_len,
                               const char* fam_ptr,
                               uint32_t fam_len,
                               int32_t weight,
                               int32_t italic,
                               float size_px,
                               float* out_4f32);

DONG_WEB_IMPORT("request_font_load")
void dong_host_request_font_load(const char* fam_ptr,
                                 uint32_t fam_len,
                                 int32_t weight,
                                 int32_t italic,
                                 const char* src_ptr,
                                 uint32_t src_len);
}
#else
// Non-Wasm build fallback stubs (allows syntax/compile verification on native hosts).
inline void dong_host_log(int32_t, const char*, uint32_t) {}
inline int32_t dong_host_fs_exists(const char*, uint32_t) { return 0; }
inline int32_t dong_host_fs_read_all(const char*, uint32_t, uint32_t*, uint32_t*) { return -1; }
inline int32_t dong_host_fetch_async(uint32_t, uint32_t, const char*, uint32_t) { return -1; }
inline void dong_host_host_event(const char*, uint32_t, const char*, uint32_t) {}
inline int32_t dong_host_can_handle_codepoint(uint32_t, const char*, uint32_t) { return 0; }
inline int32_t dong_host_text_measure(const char*, uint32_t, const char*, uint32_t,
                                      int32_t, int32_t, float, float*) { return 0; }
inline void dong_host_request_font_load(const char*, uint32_t, int32_t, int32_t,
                                        const char*, uint32_t) {}
#endif

// ============================================================================
// Platform VTables Bridging Core -> "dong_host"
// ============================================================================

void webLoggerLog(DongLogger*, DongLoggerLevel level, const char* message) {
    if (!message) return;
    dong_host_log(static_cast<int32_t>(level), message, static_cast<uint32_t>(std::strlen(message)));
}

const DongLoggerVTable g_web_logger_vtable = {
    webLoggerLog,
};
DongLogger g_web_logger = {&g_web_logger_vtable, nullptr};

int webFsExists(DongFileSystem*, const char* path) {
    if (!path || !path[0]) return 0;
    return dong_host_fs_exists(path, static_cast<uint32_t>(std::strlen(path))) != 0 ? 1 : 0;
}

DongFileSystemResult webFsReadAll(DongFileSystem*, const char* path, DongFileData* out_data) {
    if (!out_data) return DONG_FS_ERR_INVALID_ARG;
    out_data->data = nullptr;
    out_data->size = 0;
    if (!path || !path[0]) return DONG_FS_ERR_INVALID_ARG;

    uint32_t buf_ptr = 0;
    uint32_t buf_len = 0;
    const int32_t rc = dong_host_fs_read_all(
        path, static_cast<uint32_t>(std::strlen(path)), &buf_ptr, &buf_len);
    if (rc != 0) {
        return DONG_FS_ERR_NOT_FOUND;
    }
    if (buf_len > 0u && buf_ptr == 0u) {
        return DONG_FS_ERR_IO;
    }
    out_data->data = reinterpret_cast<void*>(static_cast<uintptr_t>(buf_ptr));
    out_data->size = static_cast<size_t>(buf_len);
    return DONG_FS_OK;
}

void webFsFreeData(DongFileSystem*, DongFileData* data) {
    if (!data) return;
    if (data->data) {
        std::free(data->data);
        data->data = nullptr;
    }
    data->size = 0;
}

const DongFileSystemVTable g_web_fs_vtable = {
    webFsExists,
    webFsReadAll,
    webFsFreeData,
};
DongFileSystem g_web_fs = {&g_web_fs_vtable, nullptr};

int webHostTextCanHandle(DongHostTextProvider*, uint32_t codepoint, const char* family) {
    const char* fam = family ? family : "";
    return dong_host_can_handle_codepoint(
        codepoint, fam, static_cast<uint32_t>(std::strlen(fam))) != 0 ? 1 : 0;
}

int webHostTextMeasure(DongHostTextProvider*,
                       const char* text_utf8,
                       size_t text_len,
                       const char* family,
                       int weight,
                       int italic,
                       float font_size_px,
                       DongHostTextMetrics* out_metrics) {
    if (!text_utf8 || !out_metrics) return 0;
    const char* fam = family ? family : "";
    float vals[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    const int32_t ok = dong_host_text_measure(
        text_utf8,
        static_cast<uint32_t>(text_len),
        fam,
        static_cast<uint32_t>(std::strlen(fam)),
        static_cast<int32_t>(weight),
        italic ? 1 : 0,
        font_size_px,
        vals);
    if (!ok) {
        return 0;
    }
    out_metrics->width_px = vals[0];
    out_metrics->ascent_px = vals[1];
    out_metrics->descent_px = vals[2];
    out_metrics->line_height_px = vals[3];
    return 1;
}

void webHostTextRequestFont(DongHostTextProvider*,
                            const char* family,
                            int weight,
                            int italic,
                            const char* src_url) {
    if (!src_url || !src_url[0]) return;
    const char* fam = family ? family : "";
    dong_host_request_font_load(
        fam,
        static_cast<uint32_t>(std::strlen(fam)),
        static_cast<int32_t>(weight),
        italic ? 1 : 0,
        src_url,
        static_cast<uint32_t>(std::strlen(src_url)));
}

const DongHostTextProviderVTable g_web_host_text_vtable = {
    webHostTextCanHandle,
    webHostTextMeasure,
    webHostTextRequestFont,
};
DongHostTextProvider g_web_host_text = {&g_web_host_text_vtable, nullptr};

bool webAsyncFetchDispatch(uint32_t view_id,
                           uint32_t req_id,
                           const char* url,
                           size_t url_len,
                           void*) {
    if (!url || url_len == 0) return false;
    return dong_host_fetch_async(view_id, req_id, url, static_cast<uint32_t>(url_len)) == 0;
}

void webHostEventForward(const char* event_name, const char* payload, void*) {
    const char* name = event_name ? event_name : "";
    const char* data = payload ? payload : "";
    dong_host_host_event(
        name, static_cast<uint32_t>(std::strlen(name)),
        data, static_cast<uint32_t>(std::strlen(data)));
}

bool g_web_default_quota_applied = false;
bool g_web_quota_overridden = false;

void ensureWebPlatformInitialized() {
    // Default to a mobile/minigame-friendly 8 MiB heap + 512 KiB arena unless overridden.
    if (!g_web_quota_overridden && !g_web_default_quota_applied) {
        g_web_default_quota_applied = true;
        dong_engine_set_tsfg_default_heap_quota(8u * 1024u * 1024u, 512u * 1024u);
    }

#if defined(__wasm__)
    DongPlatform* platform = dong_platform_get();
    if (dong_platform_get_host_text_provider(platform) != &g_web_host_text) {
        dong_platform_set_logger(platform, &g_web_logger);
        dong_platform_set_file_system(platform, &g_web_fs);
        dong_platform_set_host_text_provider(platform, &g_web_host_text);
        dong::script::ScriptHostBridge::setGlobalAsyncFetchHandler(webAsyncFetchDispatch, nullptr);
    }
#endif
}

} // namespace

// ============================================================================
// Wasm Reactor Exports ("dong_web_*")
// ============================================================================

extern "C" {

DONG_WEB_EXPORT("dong_web_abi_version")
uint32_t dong_web_abi_version(void) {
    return 1u;
}

DONG_WEB_EXPORT("dong_web_alloc")
void* dong_web_alloc(uint32_t size) {
    return std::malloc(size > 0u ? static_cast<size_t>(size) : 1u);
}

DONG_WEB_EXPORT("dong_web_free")
void dong_web_free(void* ptr) {
    std::free(ptr);
}

DONG_WEB_EXPORT("dong_web_drawlist_layout_info")
uint32_t dong_web_drawlist_layout_info(uint32_t* out_u32, uint32_t cap_u32) {
    const uint32_t table[32] = {
        /* [0]  */ DONG_DRAWLIST_ABI_VERSION,
        /* [1]  */ static_cast<uint32_t>(sizeof(dong_draw_cmd_t)),
        /* [2]  */ static_cast<uint32_t>(offsetof(dong_draw_cmd_t, type)),
        /* [3]  */ static_cast<uint32_t>(offsetof(dong_draw_cmd_t, rect)),
        /* [4]  */ static_cast<uint32_t>(offsetof(dong_draw_cmd_t, color)),
        /* [5]  */ static_cast<uint32_t>(offsetof(dong_draw_cmd_t, radius)),
        /* [6]  */ static_cast<uint32_t>(offsetof(dong_draw_cmd_t, stroke_width)),
        /* [7]  */ static_cast<uint32_t>(offsetof(dong_draw_cmd_t, blur)),
        /* [8]  */ static_cast<uint32_t>(offsetof(dong_draw_cmd_t, opacity)),
        /* [9]  */ static_cast<uint32_t>(offsetof(dong_draw_cmd_t, image_id)),
        /* [10] */ static_cast<uint32_t>(offsetof(dong_draw_cmd_t, uv)),
        /* [11] */ static_cast<uint32_t>(offsetof(dong_draw_cmd_t, glyph_count)),
        /* [12] */ static_cast<uint32_t>(offsetof(dong_draw_cmd_t, glyph_data)),
        /* [13] */ static_cast<uint32_t>(offsetof(dong_draw_cmd_t, gradient_angle)),
        /* [14] */ static_cast<uint32_t>(offsetof(dong_draw_cmd_t, stop_count)),
        /* [15] */ static_cast<uint32_t>(offsetof(dong_draw_cmd_t, stop_data)),
        /* [16] */ static_cast<uint32_t>(offsetof(dong_draw_cmd_t, host_view_id)),
        /* [17] */ static_cast<uint32_t>(offsetof(dong_draw_cmd_t, text_font_size)),
        /* [18] */ static_cast<uint32_t>(offsetof(dong_draw_cmd_t, text_baseline_x)),
        /* [19] */ static_cast<uint32_t>(offsetof(dong_draw_cmd_t, text_baseline_y)),
        /* [20] */ static_cast<uint32_t>(sizeof(dong_draw_glyph_t)),
        /* [21] */ static_cast<uint32_t>(sizeof(dong_draw_gradient_stop_t)),
        /* [22] */ static_cast<uint32_t>(sizeof(dong_drawlist_texture_info_t)),
        /* [23] */ static_cast<uint32_t>(sizeof(dong_glyph_bitmap_info_t)),
        /* [24] */ static_cast<uint32_t>(offsetof(dong_draw_glyph_t, glyph_id)),
        /* [25] */ static_cast<uint32_t>(offsetof(dong_draw_glyph_t, pen_x_units)),
        /* [26] */ static_cast<uint32_t>(offsetof(dong_draw_glyph_t, pen_y_units)),
        /* [27] */ static_cast<uint32_t>(offsetof(dong_draw_glyph_t, font_path_index)),
        /* [28] */ static_cast<uint32_t>(offsetof(dong_draw_glyph_t, units_per_em)),
        /* [29] */ static_cast<uint32_t>(offsetof(dong_draw_gradient_stop_t, color)),
        /* [30] */ static_cast<uint32_t>(offsetof(dong_drawlist_texture_info_t, source_path)),
        /* [31] */ static_cast<uint32_t>(offsetof(dong_glyph_bitmap_info_t, required_bytes)),
    };
    if (out_u32 && cap_u32 > 0u) {
        const uint32_t n = cap_u32 < 32u ? cap_u32 : 32u;
        std::memcpy(out_u32, table, static_cast<size_t>(n) * sizeof(uint32_t));
    }
    return 32u;
}

DONG_WEB_EXPORT("dong_web_set_script_quota")
void dong_web_set_script_quota(uint32_t heap_bytes, uint32_t arena_bytes) {
    g_web_quota_overridden = true;
    dong_engine_set_tsfg_default_heap_quota(
        static_cast<size_t>(heap_bytes),
        static_cast<size_t>(arena_bytes));
}

DONG_WEB_EXPORT("dong_web_create")
dong_engine_t* dong_web_create(uint32_t width, uint32_t height) {
    ensureWebPlatformInitialized();

    dong_engine_desc_t desc{};
    desc.api_version = DONG_API_VERSION;
    desc.width = clampWebViewportDim(width, 960u);
    desc.height = clampWebViewportDim(height, 540u);

    dong_engine_t* engine = nullptr;
    if (dong_engine_create(&desc, &engine) != DONG_OK || !engine) {
        return nullptr;
    }
    {
        dong::LockGuard<dong::Mutex> lock(webEngineRegistryMutex());
        liveWebEngines().insert(engine);
    }
    (void)dong_engine_set_host_event_callback(engine, webHostEventForward, nullptr);
    return engine;
}

DONG_WEB_EXPORT("dong_web_destroy")
void dong_web_destroy(dong_engine_t* engine) {
    if (!engine) {
        return;
    }
    {
        dong::LockGuard<dong::Mutex> lock(webEngineRegistryMutex());
        if (liveWebEngines().erase(engine) == 0u) {
            return; // Reject double-free or unknown handle
        }
    }
    dong_engine_destroy(engine);
}

DONG_WEB_EXPORT("dong_web_resize")
int32_t dong_web_resize(dong_engine_t* engine, uint32_t width, uint32_t height) {
    if (!isLiveWebEngine(engine)) {
        return static_cast<int32_t>(DONG_ERR_INVALID_ARG);
    }
    const uint32_t w = clampWebViewportDim(width, kMinWebViewportDim);
    const uint32_t h = clampWebViewportDim(height, kMinWebViewportDim);
    return static_cast<int32_t>(dong_engine_resize(engine, w, h));
}

DONG_WEB_EXPORT("dong_web_load_html")
int32_t dong_web_load_html(dong_engine_t* engine, const char* ptr, uint32_t len) {
    if (!isLiveWebEngine(engine) || (len > 0u && !ptr)) {
        return static_cast<int32_t>(DONG_ERR_INVALID_ARG);
    }
    std::string html = sanitizeUtf8NoNul(ptr, len);
    return static_cast<int32_t>(dong_engine_load_html(engine, html.c_str()));
}

DONG_WEB_EXPORT("dong_web_tick")
int32_t dong_web_tick(dong_engine_t* engine) {
    if (!isLiveWebEngine(engine)) {
        return static_cast<int32_t>(DONG_ERR_INVALID_ARG);
    }
    return static_cast<int32_t>(dong_engine_tick(engine));
}

DONG_WEB_EXPORT("dong_web_mouse_move")
void dong_web_mouse_move(dong_engine_t* engine, int32_t x, int32_t y) {
    if (!isLiveWebEngine(engine)) return;
    (void)dong_engine_send_mouse_move(engine, x, y);
}

DONG_WEB_EXPORT("dong_web_mouse_button")
void dong_web_mouse_button(dong_engine_t* engine, int32_t button, int32_t pressed) {
    if (!isLiveWebEngine(engine)) return;
    (void)dong_engine_send_mouse_button(engine, button, pressed != 0 ? 1 : 0);
}

DONG_WEB_EXPORT("dong_web_mouse_wheel")
void dong_web_mouse_wheel(dong_engine_t* engine, float dx, float dy) {
    if (!isLiveWebEngine(engine)) return;
    (void)dong_engine_send_mouse_wheel(engine, dx, dy);
}

DONG_WEB_EXPORT("dong_web_key")
void dong_web_key(dong_engine_t* engine, uint32_t key_code, int32_t pressed) {
    if (!isLiveWebEngine(engine)) return;
    (void)dong_engine_send_key(engine, key_code, pressed != 0 ? 1 : 0);
}

DONG_WEB_EXPORT("dong_web_text")
void dong_web_text(dong_engine_t* engine, const char* ptr, uint32_t len) {
    if (!isLiveWebEngine(engine) || !ptr || len == 0u) return;
    std::string txt = sanitizeUtf8NoNul(ptr, len);
    (void)dong_engine_send_text(engine, txt.c_str());
}

DONG_WEB_EXPORT("dong_web_text_editing")
void dong_web_text_editing(dong_engine_t* engine,
                           const char* ptr,
                           uint32_t len,
                           int32_t cursor,
                           int32_t sel_len) {
    if (!isLiveWebEngine(engine)) return;
    std::string txt = (ptr && len > 0u) ? sanitizeUtf8NoNul(ptr, len) : std::string{};
    (void)dong_engine_send_text_editing(engine, txt.c_str(), cursor, sel_len);
}

DONG_WEB_EXPORT("dong_web_get_cursor")
const char* dong_web_get_cursor(dong_engine_t* engine, int32_t x, int32_t y) {
    if (!isLiveWebEngine(engine)) return "auto";
    return dong_engine_get_cursor_at(engine, x, y);
}

DONG_WEB_EXPORT("dong_web_set_image_dimensions")
int32_t dong_web_set_image_dimensions(dong_engine_t* engine,
                                      uint32_t img_id,
                                      uint32_t width,
                                      uint32_t height) {
    if (!isLiveWebEngine(engine)) {
        return static_cast<int32_t>(DONG_ERR_INVALID_ARG);
    }
    return dong_engine_set_drawlist_image_dimensions(engine, img_id, width, height)
        ? static_cast<int32_t>(DONG_OK)
        : static_cast<int32_t>(DONG_ERR_INVALID_ARG);
}

DONG_WEB_EXPORT("dong_web_complete_fetch")
int32_t dong_web_complete_fetch(dong_engine_t* engine,
                                uint32_t req_id,
                                int32_t status,
                                const char* body_ptr,
                                uint32_t body_len) {
    if (!isLiveWebEngine(engine) || (body_len > 0u && !body_ptr)) {
        return static_cast<int32_t>(DONG_ERR_INVALID_ARG);
    }
    dong::EngineView* view = dong::getEngineView(engine);
    if (!view) {
        return static_cast<int32_t>(DONG_ERR_INVALID_ARG);
    }
    return view->completeAsyncFetch(req_id, status, body_ptr, static_cast<size_t>(body_len))
        ? static_cast<int32_t>(DONG_OK)
        : static_cast<int32_t>(DONG_ERR_INTERNAL);
}

DONG_WEB_EXPORT("dong_web_load_tbc")
int32_t dong_web_load_tbc(dong_engine_t* engine,
                          const char* name_p,
                          uint32_t name_n,
                          const uint8_t* data_p,
                          uint32_t data_n) {
    if (!isLiveWebEngine(engine) || !data_p || data_n == 0u || hasEmbeddedNul(name_p, name_n)) {
        return static_cast<int32_t>(DONG_ERR_INVALID_ARG);
    }
    std::string name = (name_p && name_n > 0u)
        ? std::string(name_p, static_cast<size_t>(name_n))
        : std::string("module.tbc");
    return static_cast<int32_t>(
        dong_engine_load_tsfg_bytecode(engine, name.c_str(), data_p, static_cast<size_t>(data_n)));
}

DONG_WEB_EXPORT("dong_web_load_static_module")
int32_t dong_web_load_static_module(dong_engine_t* engine,
                                    const char* slug_p,
                                    uint32_t slug_n) {
    if (!isLiveWebEngine(engine) || !slug_p || slug_n == 0u || hasEmbeddedNul(slug_p, slug_n)) {
        return static_cast<int32_t>(DONG_ERR_INVALID_ARG);
    }
    std::string slug(slug_p, static_cast<size_t>(slug_n));
    return static_cast<int32_t>(dong_engine_load_tsfg_static_module(engine, slug.c_str()));
}

DONG_WEB_EXPORT("dong_web_hot_reload_tbc")
int32_t dong_web_hot_reload_tbc(dong_engine_t* engine,
                                const char* name_p,
                                uint32_t name_n,
                                const uint8_t* data_p,
                                uint32_t data_n) {
    if (!isLiveWebEngine(engine) || !data_p || data_n == 0u || hasEmbeddedNul(name_p, name_n)) {
        return static_cast<int32_t>(DONG_ERR_INVALID_ARG);
    }
    std::string name = (name_p && name_n > 0u)
        ? std::string(name_p, static_cast<size_t>(name_n))
        : std::string("module.tbc");
    return static_cast<int32_t>(
        dong_engine_hot_reload_tsfg_bytecode(engine, name.c_str(), data_p, static_cast<size_t>(data_n)));
}

DONG_WEB_EXPORT("dong_web_call_tsfg")
int32_t dong_web_call_tsfg(dong_engine_t* engine,
                           const char* name_p,
                           uint32_t name_n,
                           int64_t* out_i64_ptr) {
    if (!isLiveWebEngine(engine) || !name_p || name_n == 0u || hasEmbeddedNul(name_p, name_n)) {
        return static_cast<int32_t>(DONG_ERR_INVALID_ARG);
    }
    std::string export_name(name_p, static_cast<size_t>(name_n));
    return static_cast<int32_t>(
        dong_engine_call_tsfg(engine, export_name.c_str(), nullptr, 0u, out_i64_ptr));
}

DONG_WEB_EXPORT("dong_web_call_tsfg_i32")
int32_t dong_web_call_tsfg_i32(dong_engine_t* engine,
                               const char* name_p,
                               uint32_t name_n,
                               uint32_t argc,
                               int32_t a0,
                               int32_t a1,
                               int64_t* out_i64_ptr) {
    if (!isLiveWebEngine(engine) || !name_p || name_n == 0u || argc > 2u || hasEmbeddedNul(name_p, name_n)) {
        return static_cast<int32_t>(DONG_ERR_INVALID_ARG);
    }
    dong_script_arg_t args[2]{};
    args[0].kind = DONG_SCRIPT_ARG_I32;
    args[0].i32_val = a0;
    args[1].kind = DONG_SCRIPT_ARG_I32;
    args[1].i32_val = a1;
    std::string export_name(name_p, static_cast<size_t>(name_n));
    return static_cast<int32_t>(
        dong_engine_call_tsfg(engine, export_name.c_str(), args, argc, out_i64_ptr));
}

DONG_WEB_EXPORT("dong_web_set_tpak_pubkey")
int32_t dong_web_set_tpak_pubkey(dong_engine_t* engine, const uint8_t* pk32) {
    if (!isLiveWebEngine(engine)) {
        return static_cast<int32_t>(DONG_ERR_INVALID_ARG);
    }
    return static_cast<int32_t>(dong_engine_set_tsfg_tpak_public_key(engine, pk32));
}

DONG_WEB_EXPORT("dong_web_mount_tpak")
int32_t dong_web_mount_tpak(dong_engine_t* engine,
                            const uint8_t* data_p,
                            uint32_t data_n,
                            uint64_t* out_epoch_ptr) {
    if (!isLiveWebEngine(engine)) {
        return static_cast<int32_t>(DONG_ERR_INVALID_ARG);
    }
    return static_cast<int32_t>(
        dong_engine_mount_tsfg_tpak(engine, data_p, static_cast<size_t>(data_n), out_epoch_ptr));
}

DONG_WEB_EXPORT("dong_web_rollback_tpak")
int32_t dong_web_rollback_tpak(dong_engine_t* engine, uint64_t* out_epoch_ptr) {
    if (!isLiveWebEngine(engine)) {
        return static_cast<int32_t>(DONG_ERR_INVALID_ARG);
    }
    return static_cast<int32_t>(dong_engine_rollback_tsfg_tpak(engine, out_epoch_ptr));
}

DONG_WEB_EXPORT("dong_web_commit_pending_hot_reload")
int32_t dong_web_commit_pending_hot_reload(dong_engine_t* engine) {
    if (!isLiveWebEngine(engine)) {
        return static_cast<int32_t>(DONG_ERR_INVALID_ARG);
    }
    dong_tsfg_hot_reload_stats_t stats{};
    return static_cast<int32_t>(dong_engine_commit_pending_tsfg_hot_reload(engine, &stats));
}

DONG_WEB_EXPORT("dong_web_get_gc_alloc_count")
uint64_t dong_web_get_gc_alloc_count(dong_engine_t* engine) {
    if (!isLiveWebEngine(engine)) return 0u;
    return dong_engine_get_gc_alloc_count(engine);
}

DONG_WEB_EXPORT("dong_web_get_last_trap")
int32_t dong_web_get_last_trap(dong_engine_t* engine) {
    if (!isLiveWebEngine(engine)) return 0;
    return dong_engine_get_last_tsfg_trap(engine);
}

DONG_WEB_EXPORT("dong_web_register_memory_font")
int32_t dong_web_register_memory_font(const char* fam_p,
                                      uint32_t fam_n,
                                      int32_t weight,
                                      int32_t italic,
                                      const uint8_t* data_p,
                                      uint32_t data_n) {
    if (!fam_p || fam_n == 0u || !data_p || data_n == 0u || hasEmbeddedNul(fam_p, fam_n)) {
        return static_cast<int32_t>(DONG_ERR_INVALID_ARG);
    }
    std::string family(fam_p, static_cast<size_t>(fam_n));
    return static_cast<int32_t>(
        dong_font_register_memory(family.c_str(), weight, italic, data_p, static_cast<size_t>(data_n)));
}

} // extern "C"
