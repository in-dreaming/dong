#include "../core/dong_runtime_v2.hpp"
#include "../../include/dong_drawlist_v2.h"
#include "../../include/dong_platform.h"
#include "../../include/dong_script_v2.h"
#include "../../include/dong_tsfg_abi.h"
#include "../../include/dong_view_v2.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>
#include <string_view>
#include <vector>

#if defined(__wasm__)
#define DONG_WASM_IMPORT(mod, name) __attribute__((import_module(mod), import_name(name)))
#define DONG_WASM_EXPORT(name) __attribute__((visibility("default"), export_name(name)))
#else
#define DONG_WASM_IMPORT(mod, name)
#define DONG_WASM_EXPORT(name) DONG_API
#endif

extern "C" {

#if defined(__wasm__)
DONG_WASM_IMPORT("dong_host", "log")
void dong_host_log(int32_t level, const char* ptr, uint32_t len);

DONG_WASM_IMPORT("dong_host", "fs_exists")
int32_t dong_host_fs_exists(const char* path_ptr, uint32_t path_len);

DONG_WASM_IMPORT("dong_host", "fs_read_all")
int32_t dong_host_fs_read_all(const char* path_ptr, uint32_t path_len,
                              uint32_t* out_ptr, uint32_t* out_len);

DONG_WASM_IMPORT("dong_host", "fetch_async")
int32_t dong_host_fetch_async(uint32_t view_id, uint32_t req_id,
                              const char* url_ptr, uint32_t url_len);

DONG_WASM_IMPORT("dong_host", "host_event")
void dong_host_event(const char* name_ptr, uint32_t name_len,
                     const char* payload_ptr, uint32_t payload_len);

DONG_WASM_IMPORT("dong_host", "can_handle_codepoint")
int32_t dong_host_can_handle_codepoint(uint32_t cp, const char* fam_ptr, uint32_t fam_len);

DONG_WASM_IMPORT("dong_host", "text_measure")
int32_t dong_host_text_measure(const char* txt_ptr, uint32_t txt_len,
                               const char* fam_ptr, uint32_t fam_len,
                               int32_t weight, int32_t italic, float size_px,
                               float* out_metrics);

DONG_WASM_IMPORT("dong_host", "request_font_load")
void dong_host_request_font_load(const char* fam_ptr, uint32_t fam_len,
                                 int32_t weight, int32_t italic,
                                 const char* src_ptr, uint32_t src_len);

DONG_WASM_IMPORT("dong_host", "clipboard_get_text")
int32_t dong_host_clipboard_get_text(uint32_t* out_ptr, uint32_t* out_len);

DONG_WASM_IMPORT("dong_host", "clipboard_set_text")
int32_t dong_host_clipboard_set_text(const char* text_ptr, uint32_t text_len);

DONG_WASM_IMPORT("dong_host", "clipboard_has_text")
int32_t dong_host_clipboard_has_text(void);
#else
static void dong_host_log(int32_t, const char*, uint32_t) {}
static int32_t dong_host_fs_exists(const char*, uint32_t) { return 0; }
static int32_t dong_host_fs_read_all(const char*, uint32_t, uint32_t*, uint32_t*) { return 1; }
static int32_t dong_host_fetch_async(uint32_t, uint32_t, const char*, uint32_t) { return 0; }
static void dong_host_event(const char*, uint32_t, const char*, uint32_t) {}
static int32_t dong_host_can_handle_codepoint(uint32_t, const char*, uint32_t) { return 0; }
static int32_t dong_host_text_measure(const char*, uint32_t, const char*, uint32_t,
                                      int32_t, int32_t, float, float*) { return 0; }
static void dong_host_request_font_load(const char*, uint32_t, int32_t, int32_t,
                                        const char*, uint32_t) {}
static int32_t dong_host_clipboard_get_text(uint32_t*, uint32_t*) { return 0; }
static int32_t dong_host_clipboard_set_text(const char*, uint32_t) { return 0; }
static int32_t dong_host_clipboard_has_text(void) { return 0; }
#endif

} // extern "C"

namespace {

constexpr uint32_t kDongWebAbiVersion = 2u;
constexpr float kDefaultTickDtMs = 16.6667f;
constexpr float kMaxTickDtMs = 100.0f;

struct StoredMemoryFont {
    std::string family;
    int32_t weight = 400;
    int32_t italic = 0;
    std::vector<uint8_t> bytes;
};

struct DongWebInstance {
    DongHostContextV2* host_ctx = nullptr;
    DongView* view = nullptr;
    DongScriptEngineV2* script = nullptr;
    int32_t last_mouse_x = 0;
    int32_t last_mouse_y = 0;
    uint32_t width = 0u;
    uint32_t height = 0u;
    size_t active_composition_codepoints = 0u;
    DongDrawListV2 drawlist{};
};

std::vector<DongWebInstance*> g_instances;
std::vector<StoredMemoryFont> g_memory_fonts;
bool g_platform_bound = false;

size_t countUtf8Codepoints(const char* ptr, size_t len) {
    if (!ptr || len == 0u) return 0u;
    size_t count = 0u;
    for (size_t i = 0u; i < len; ++i) {
        const auto byte = static_cast<uint8_t>(ptr[i]);
        if ((byte & 0xC0u) != 0x80u) {
            ++count;
        }
    }
    return count;
}

void eraseActiveComposition(DongWebInstance* inst) {
    if (!inst || !inst->view || inst->active_composition_codepoints == 0u) return;
    const size_t n = inst->active_composition_codepoints;
    inst->active_composition_codepoints = 0u;
    for (size_t i = 0u; i < n; ++i) {
        (void)dong_view_v2_send_key(inst->view, DONG_KEY_BACKSPACE, 1);
        (void)dong_view_v2_send_key(inst->view, DONG_KEY_BACKSPACE, 0);
    }
}

std::string_view trimAscii(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) {
        s.remove_prefix(1u);
    }
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
        s.remove_suffix(1u);
    }
    return s;
}

bool equalsAsciiIgnoreCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0u; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

const char* cursorEnumToCss(uint8_t cursor_val) {
    switch (cursor_val) {
        case DONG_CURSOR_DEFAULT:     return "default";
        case DONG_CURSOR_POINTER:     return "pointer";
        case DONG_CURSOR_TEXT:        return "text";
        case DONG_CURSOR_MOVE:        return "move";
        case DONG_CURSOR_NOT_ALLOWED: return "not-allowed";
        case DONG_CURSOR_CROSSHAIR:   return "crosshair";
        case DONG_CURSOR_WAIT:        return "wait";
        case DONG_CURSOR_HELP:        return "help";
        case DONG_CURSOR_E_RESIZE:    return "e-resize";
        case DONG_CURSOR_W_RESIZE:    return "w-resize";
        case DONG_CURSOR_N_RESIZE:    return "n-resize";
        case DONG_CURSOR_S_RESIZE:    return "s-resize";
        case DONG_CURSOR_GRAB:        return "grab";
        case DONG_CURSOR_GRABBING:    return "grabbing";
        default:                      return nullptr;
    }
}

const char* matchCursorKeyword(std::string_view raw) {
    static constexpr const char* kCursors[] = {
        "default", "pointer", "text", "move", "not-allowed",
        "crosshair", "wait", "help", "e-resize", "w-resize",
        "n-resize", "s-resize", "grab", "grabbing",
    };
    for (const char* kw : kCursors) {
        if (equalsAsciiIgnoreCase(raw, kw)) {
            return kw;
        }
    }
    return nullptr;
}

const char* parseCursorFromStyle(std::string_view style_val, bool* out_explicit_auto) {
    if (out_explicit_auto) *out_explicit_auto = false;
    const char* result = nullptr;
    size_t pos = 0u;
    while (pos < style_val.size()) {
        const size_t semi = style_val.find(';', pos);
        const std::string_view decl = (semi == std::string_view::npos)
                                          ? style_val.substr(pos)
                                          : style_val.substr(pos, semi - pos);
        pos = (semi == std::string_view::npos) ? style_val.size() : (semi + 1u);

        const size_t colon = decl.find(':');
        if (colon == std::string_view::npos) continue;
        const std::string_view prop = trimAscii(decl.substr(0u, colon));
        if (!equalsAsciiIgnoreCase(prop, "cursor")) continue;

        std::string_view val = trimAscii(decl.substr(colon + 1u));
        constexpr std::string_view kImportant = "!important";
        if (val.size() >= kImportant.size() &&
            equalsAsciiIgnoreCase(val.substr(val.size() - kImportant.size()), kImportant)) {
            val = trimAscii(val.substr(0u, val.size() - kImportant.size()));
        }
        if (equalsAsciiIgnoreCase(val, "auto")) {
            result = nullptr;
            if (out_explicit_auto) *out_explicit_auto = true;
        } else if (const char* matched = matchCursorKeyword(val)) {
            result = matched;
            if (out_explicit_auto) *out_explicit_auto = false;
        }
    }
    return result;
}

bool getAttrValue(DongView* view, DongNodeHandle node, std::string_view name, std::string_view* out_val) {
    DongAtomId atom = DONG_ATOM_INVALID;
    if (dong_atom_intern(view, DongStringView{name.data(), name.size()}, &atom) != DONG_RESULT_OK) {
        return false;
    }
    DongStringView sv{};
    if (dong_dom_get_attr(view, node, atom, &sv) != DONG_RESULT_OK) {
        return false;
    }
    if (out_val) {
        *out_val = (sv.ptr && sv.len > 0u) ? std::string_view(sv.ptr, sv.len) : std::string_view{};
    }
    return true;
}

int wasmFsExists(DongFileSystem*, const char* path) {
    if (!path || !path[0]) return 0;
    return dong_host_fs_exists(path, static_cast<uint32_t>(std::strlen(path)));
}

DongFileSystemResult wasmFsReadAll(DongFileSystem*, const char* path, DongFileData* out_data) {
    if (!out_data) return DONG_FS_ERR_INVALID_ARG;
    out_data->data = nullptr;
    out_data->size = 0u;
    if (!path || !path[0]) return DONG_FS_ERR_INVALID_ARG;

    uint32_t ptr_u32 = 0u;
    uint32_t len_u32 = 0u;
    const int32_t rc = dong_host_fs_read_all(
        path, static_cast<uint32_t>(std::strlen(path)), &ptr_u32, &len_u32);
    if (rc != 0) return DONG_FS_ERR_NOT_FOUND;
    out_data->data = reinterpret_cast<void*>(static_cast<uintptr_t>(ptr_u32));
    out_data->size = static_cast<size_t>(len_u32);
    return DONG_FS_OK;
}

void wasmFsFreeData(DongFileSystem*, DongFileData* data) {
    if (!data || !data->data) return;
    std::free(data->data);
    data->data = nullptr;
    data->size = 0u;
}

const DongFileSystemVTable g_wasm_fs_vtable = {
    wasmFsExists,
    wasmFsReadAll,
    wasmFsFreeData,
};

DongFileSystem g_wasm_fs = {
    &g_wasm_fs_vtable,
    nullptr,
};

void wasmLogWrite(DongLogger*, DongLoggerLevel level, const char* message) {
    const char* msg = message ? message : "";
    dong_host_log(static_cast<int32_t>(level), msg, static_cast<uint32_t>(std::strlen(msg)));
}

const DongLoggerVTable g_wasm_logger_vtable = {
    wasmLogWrite,
};

DongLogger g_wasm_logger = {
    &g_wasm_logger_vtable,
    nullptr,
};

char* wasmClipboardGetText(DongClipboard*) {
    uint32_t ptr_u32 = 0u;
    uint32_t len_u32 = 0u;
    if (!dong_host_clipboard_get_text(&ptr_u32, &len_u32) || ptr_u32 == 0u) {
        return nullptr;
    }
    return reinterpret_cast<char*>(static_cast<uintptr_t>(ptr_u32));
}

int wasmClipboardSetText(DongClipboard*, const char* text) {
    if (!text) return 0;
    return dong_host_clipboard_set_text(text, static_cast<uint32_t>(std::strlen(text)));
}

int wasmClipboardHasText(DongClipboard*) {
    return dong_host_clipboard_has_text();
}

const DongClipboardVTable g_wasm_clipboard_vtable = {
    wasmClipboardGetText,
    wasmClipboardSetText,
    wasmClipboardHasText,
};

DongClipboard g_wasm_clipboard = {
    &g_wasm_clipboard_vtable,
    nullptr,
};

void ensurePlatformBound() {
    if (g_platform_bound) return;
    g_platform_bound = true;
    if (DongPlatform* plat = dong_platform_get()) {
        dong_platform_set_file_system(plat, &g_wasm_fs);
        dong_platform_set_logger(plat, &g_wasm_logger);
        dong_platform_set_clipboard(plat, &g_wasm_clipboard);
    }
}

int hostCanHandleCp(void*, uint32_t cp, const char* family, size_t family_len) {
    return dong_host_can_handle_codepoint(cp, family ? family : "", static_cast<uint32_t>(family_len));
}

int hostMeasureText(void*, const char* text, size_t text_len,
                    const char* family, size_t family_len,
                    int32_t weight, int32_t italic, float size_px,
                    float out_metrics[4]) {
    return dong_host_text_measure(
        text ? text : "", static_cast<uint32_t>(text_len),
        family ? family : "", static_cast<uint32_t>(family_len),
        weight, italic, size_px, out_metrics);
}

void hostRequestFontLoad(void*, const char* family, size_t family_len,
                         int32_t weight, int32_t italic,
                         const char* src, size_t src_len) {
    dong_host_request_font_load(
        family ? family : "", static_cast<uint32_t>(family_len),
        weight, italic,
        src ? src : "", static_cast<uint32_t>(src_len));
}

void scriptHostEventCb(const char* name, const char* payload, void*) {
    const char* n = name ? name : "";
    const char* p = payload ? payload : "";
    dong_host_event(n, static_cast<uint32_t>(std::strlen(n)),
                    p, static_cast<uint32_t>(std::strlen(p)));
}

void scriptFetchCb(DongScriptEngineV2*, uint32_t view_id, uint32_t req_id, const char* url, void*) {
    const char* u = url ? url : "";
    (void)dong_host_fetch_async(view_id, req_id, u, static_cast<uint32_t>(std::strlen(u)));
}

float clampDtMs(float dt_ms) {
    if (!std::isfinite(dt_ms) || dt_ms < 0.0f) return 0.0f;
    return std::min(dt_ms, kMaxTickDtMs);
}

} // namespace

extern "C" {

DONG_WASM_EXPORT("dong_web_abi_version")
uint32_t dong_web_abi_version(void) {
    return kDongWebAbiVersion;
}

DONG_WASM_EXPORT("dong_web_drawlist_layout_info")
uint32_t dong_web_drawlist_layout_info(uint32_t* out_u32, uint32_t max_count) {
    return dong_drawlist_v2_layout_info(out_u32, max_count);
}

DONG_WASM_EXPORT("dong_web_alloc")
void* dong_web_alloc(uint32_t size) {
    return std::malloc(size > 0u ? static_cast<size_t>(size) : 1u);
}

DONG_WASM_EXPORT("dong_web_free")
void dong_web_free(void* ptr) {
    std::free(ptr);
}

DONG_WASM_EXPORT("dong_web_set_script_quota")
void dong_web_set_script_quota(uint32_t heap_bytes, uint32_t arena_bytes) {
    dong_script_v2_set_default_heap_quota(static_cast<size_t>(heap_bytes),
                                          static_cast<size_t>(arena_bytes));
}

DONG_WASM_EXPORT("dong_web_create")
DongWebInstance* dong_web_create(uint32_t width, uint32_t height) {
    ensurePlatformBound();
    const uint32_t w = width > 0u ? width : 1u;
    const uint32_t h = height > 0u ? height : 1u;

    auto* inst = new (std::nothrow) DongWebInstance();
    if (!inst) return nullptr;
    inst->width = w;
    inst->height = h;
    inst->host_ctx = dong_host_ctx_v2_create();
    inst->view = dong_view_v2_create(w, h);
    if (!inst->host_ctx || !inst->view) {
        if (inst->view) dong_view_v2_destroy(inst->view);
        if (inst->host_ctx) dong_host_ctx_v2_destroy(inst->host_ctx);
        delete inst;
        return nullptr;
    }

    DongHostTextProviderV2 provider{};
    provider.can_handle_codepoint = hostCanHandleCp;
    provider.measure_text = hostMeasureText;
    provider.request_font_load = hostRequestFontLoad;
    (void)dong_host_ctx_v2_set_text_provider(inst->host_ctx, &provider);

    for (const auto& mf : g_memory_fonts) {
        (void)dong_host_ctx_v2_register_memory_font(
            inst->host_ctx, mf.family.c_str(), mf.weight, mf.italic,
            mf.bytes.data(), mf.bytes.size());
    }

    (void)dong_host_ctx_v2_attach_view(inst->host_ctx, inst->view);

    inst->script = dong_script_v2_create(inst->view, "main");
    if (inst->script) {
        (void)dong_script_v2_set_host_event_callback(inst->script, scriptHostEventCb, nullptr);
        (void)dong_script_v2_set_fetch_callback(inst->script, scriptFetchCb, nullptr);
    }

    g_instances.push_back(inst);
    return inst;
}

DONG_WASM_EXPORT("dong_web_destroy")
void dong_web_destroy(DongWebInstance* inst) {
    if (!inst) return;
    g_instances.erase(std::remove(g_instances.begin(), g_instances.end(), inst), g_instances.end());
    if (inst->script) {
        dong_script_v2_destroy(inst->script);
        inst->script = nullptr;
    }
    if (inst->host_ctx && inst->view) {
        (void)dong_host_ctx_v2_detach_view(inst->host_ctx, inst->view);
    }
    if (inst->view) {
        dong_view_v2_destroy(inst->view);
        inst->view = nullptr;
    }
    if (inst->host_ctx) {
        dong_host_ctx_v2_destroy(inst->host_ctx);
        inst->host_ctx = nullptr;
    }
    delete inst;
}

DONG_WASM_EXPORT("dong_web_load_html")
int32_t dong_web_load_html(DongWebInstance* inst, const char* html_ptr, uint32_t html_len) {
    if (!inst || !inst->view) return DONG_RESULT_ERR_INVALID_ARG;
    inst->active_composition_codepoints = 0u;
    const DongStringView sv{html_ptr ? html_ptr : "", static_cast<size_t>(html_len)};
    const DongResult rc = dong_view_v2_load_html(inst->view, sv);
    if (rc == DONG_RESULT_OK) {
        dong_host_ctx_v2_invalidate_view(inst->host_ctx, inst->view);
        if (inst->script) {
            (void)dong_script_v2_load_scripts_from_view(inst->script, inst->view);
        }
    }
    return static_cast<int32_t>(rc);
}

DONG_WASM_EXPORT("dong_web_resize")
int32_t dong_web_resize(DongWebInstance* inst, uint32_t width, uint32_t height) {
    if (!inst || !inst->view) return DONG_RESULT_ERR_INVALID_ARG;
    inst->width = width > 0u ? width : 1u;
    inst->height = height > 0u ? height : 1u;
    return static_cast<int32_t>(dong_view_v2_resize(inst->view, inst->width, inst->height));
}

DONG_WASM_EXPORT("dong_web_tick_dt")
int32_t dong_web_tick_dt(DongWebInstance* inst, float dt_ms) {
    if (!inst || !inst->view || !inst->host_ctx) return DONG_RESULT_ERR_INVALID_ARG;
    const float clamped_dt_ms = clampDtMs(dt_ms);
    (void)dong_view_v2_tick(inst->view, static_cast<double>(clamped_dt_ms) * 0.001);
    if (inst->script) {
        (void)dong_script_v2_tick_view(inst->script, inst->view, clamped_dt_ms);
    }
    (void)dong_view_v2_tick_events(inst->view);
    const DongResult rc = dong_host_ctx_v2_build_drawlist(inst->host_ctx, inst->view, &inst->drawlist);
    return static_cast<int32_t>(rc);
}

DONG_WASM_EXPORT("dong_web_tick")
int32_t dong_web_tick(DongWebInstance* inst) {
    return dong_web_tick_dt(inst, kDefaultTickDtMs);
}

DONG_WASM_EXPORT("dong_web_mouse_move")
int32_t dong_web_mouse_move(DongWebInstance* inst, int32_t x, int32_t y) {
    if (!inst || !inst->view) return DONG_RESULT_ERR_INVALID_ARG;
    inst->last_mouse_x = x;
    inst->last_mouse_y = y;
    return static_cast<int32_t>(dong_view_v2_send_mouse_move(inst->view, x, y));
}

DONG_WASM_EXPORT("dong_web_mouse_button")
int32_t dong_web_mouse_button(DongWebInstance* inst, int32_t button, int32_t pressed) {
    if (!inst || !inst->view) return DONG_RESULT_ERR_INVALID_ARG;
    return static_cast<int32_t>(dong_view_v2_send_mouse_button(
        inst->view, button, pressed, inst->last_mouse_x, inst->last_mouse_y));
}

DONG_WASM_EXPORT("dong_web_mouse_wheel")
int32_t dong_web_mouse_wheel(DongWebInstance* inst, float dx, float dy) {
    if (!inst || !inst->view) return DONG_RESULT_ERR_INVALID_ARG;
    return static_cast<int32_t>(dong_view_v2_send_mouse_wheel(
        inst->view, inst->last_mouse_x, inst->last_mouse_y, dx, dy));
}

DONG_WASM_EXPORT("dong_web_key")
int32_t dong_web_key(DongWebInstance* inst, uint32_t key_code, int32_t pressed) {
    if (!inst || !inst->view) return DONG_RESULT_ERR_INVALID_ARG;
    return static_cast<int32_t>(dong_view_v2_send_key(inst->view, key_code, pressed));
}

DONG_WASM_EXPORT("dong_web_text")
int32_t dong_web_text(DongWebInstance* inst, const char* text_ptr, uint32_t text_len) {
    if (!inst || !inst->view) return DONG_RESULT_ERR_INVALID_ARG;
    eraseActiveComposition(inst);
    return static_cast<int32_t>(dong_view_v2_send_text(
        inst->view, DongStringView{text_ptr ? text_ptr : "", static_cast<size_t>(text_len)}));
}

DONG_WASM_EXPORT("dong_web_text_editing")
int32_t dong_web_text_editing(DongWebInstance* inst, const char* text_ptr, uint32_t text_len,
                              int32_t /*cursor*/, int32_t /*selection_len*/) {
    if (!inst || !inst->view) return DONG_RESULT_ERR_INVALID_ARG;
    eraseActiveComposition(inst);
    if (!text_ptr || text_len == 0u) return DONG_RESULT_OK;
    const DongResult rc = dong_view_v2_send_text(
        inst->view, DongStringView{text_ptr, static_cast<size_t>(text_len)});
    if (rc == DONG_RESULT_OK) {
        inst->active_composition_codepoints = countUtf8Codepoints(text_ptr, static_cast<size_t>(text_len));
    }
    return static_cast<int32_t>(rc);
}

DONG_WASM_EXPORT("dong_web_get_cursor")
const char* dong_web_get_cursor(DongWebInstance* inst, int32_t x, int32_t y) {
    if (!inst || !inst->view) return "default";
    auto& impl = inst->view->impl;
    if (impl.isStylesDirty() || impl.isLayoutDirty()) {
        (void)dong_view_v2_layout(inst->view);
    }

    DongNodeHandle node = DONG_NODE_HANDLE_INVALID;
    if (dong_view_v2_hit_test(inst->view, x, y, DONG_FALSE, &node) != DONG_RESULT_OK) {
        return "default";
    }
    if (!impl.arena().isAlive(node)) {
        return "default";
    }

    const auto& arena = impl.arena();
    const auto* styles = impl.stylesData();
    const size_t style_count = impl.stylesCount();
    bool saw_text = false;

    for (int depth = 0; depth < 64 && arena.isAlive(node); ++depth) {
        const DongNodeKind kind = arena.nodeKind(node);
        if (kind == DONG_NODE_TEXT) {
            saw_text = true;
        } else if (kind == DONG_NODE_ELEMENT) {
            const dong::dom::ElementData* el = arena.getElement(node);
            std::string_view val;
            bool has_inline_cursor = false;
            bool explicit_auto = false;
            const char* inline_cursor = nullptr;
            if (getAttrValue(inst->view, node, "style", &val)) {
                inline_cursor = parseCursorFromStyle(val, &explicit_auto);
                has_inline_cursor = (inline_cursor != nullptr) || explicit_auto;
            }
            if (inline_cursor) {
                return inline_cursor;
            }
            if (getAttrValue(inst->view, node, "disabled", nullptr) && !has_inline_cursor) {
                return "not-allowed";
            }
            if (el && el->style_index < style_count && styles) {
                if (const char* css_cursor = cursorEnumToCss(styles[el->style_index].cursor)) {
                    return css_cursor;
                }
            }
            if (explicit_auto) {
                return saw_text ? "text" : "default";
            }
            if (el) {
                using B = dong::dom::BuiltinAtom;
                const DongAtomId tag = el->tag;
                if (tag == static_cast<DongAtomId>(B::A) ||
                    tag == static_cast<DongAtomId>(B::Button) ||
                    tag == static_cast<DongAtomId>(B::Select) ||
                    tag == static_cast<DongAtomId>(B::Summary)) {
                    return "pointer";
                }
                if (tag == static_cast<DongAtomId>(B::Textarea)) {
                    return "text";
                }
                if (tag == static_cast<DongAtomId>(B::Input)) {
                    if (getAttrValue(inst->view, node, "type", &val) &&
                        (equalsAsciiIgnoreCase(val, "button") ||
                         equalsAsciiIgnoreCase(val, "submit") ||
                         equalsAsciiIgnoreCase(val, "reset") ||
                         equalsAsciiIgnoreCase(val, "checkbox") ||
                         equalsAsciiIgnoreCase(val, "radio") ||
                         equalsAsciiIgnoreCase(val, "range") ||
                         equalsAsciiIgnoreCase(val, "color") ||
                         equalsAsciiIgnoreCase(val, "file"))) {
                        return "pointer";
                    }
                    return "text";
                }
            }
            if (getAttrValue(inst->view, node, "href", nullptr) ||
                getAttrValue(inst->view, node, "onclick", nullptr)) {
                return "pointer";
            }
            if (getAttrValue(inst->view, node, "role", &val)) {
                if (equalsAsciiIgnoreCase(val, "button") ||
                    equalsAsciiIgnoreCase(val, "link") ||
                    equalsAsciiIgnoreCase(val, "tab") ||
                    equalsAsciiIgnoreCase(val, "menuitem") ||
                    equalsAsciiIgnoreCase(val, "checkbox") ||
                    equalsAsciiIgnoreCase(val, "radio") ||
                    equalsAsciiIgnoreCase(val, "switch")) {
                    return "pointer";
                }
                if (equalsAsciiIgnoreCase(val, "textbox")) {
                    return "text";
                }
            }
            if (getAttrValue(inst->view, node, "contenteditable", &val)) {
                if (val.empty() || equalsAsciiIgnoreCase(val, "true") ||
                    equalsAsciiIgnoreCase(val, "plaintext-only")) {
                    return "text";
                }
            }
            if (getAttrValue(inst->view, node, "placeholder", nullptr)) {
                return "text";
            }
            if (getAttrValue(inst->view, node, "type", &val)) {
                if (equalsAsciiIgnoreCase(val, "text") ||
                    equalsAsciiIgnoreCase(val, "password") ||
                    equalsAsciiIgnoreCase(val, "email") ||
                    equalsAsciiIgnoreCase(val, "search") ||
                    equalsAsciiIgnoreCase(val, "url") ||
                    equalsAsciiIgnoreCase(val, "tel") ||
                    equalsAsciiIgnoreCase(val, "number")) {
                    return "text";
                }
                if (equalsAsciiIgnoreCase(val, "button") ||
                    equalsAsciiIgnoreCase(val, "submit") ||
                    equalsAsciiIgnoreCase(val, "reset") ||
                    equalsAsciiIgnoreCase(val, "checkbox") ||
                    equalsAsciiIgnoreCase(val, "radio") ||
                    equalsAsciiIgnoreCase(val, "range") ||
                    equalsAsciiIgnoreCase(val, "color") ||
                    equalsAsciiIgnoreCase(val, "file")) {
                    return "pointer";
                }
            }
        }
        DongNodeHandle parent = arena.parent(node);
        if (!arena.isAlive(parent)) break;
        node = parent;
    }

    return saw_text ? "text" : "default";
}

DONG_WASM_EXPORT("dong_web_register_memory_font")
int32_t dong_web_register_memory_font(const char* fam_ptr, uint32_t fam_len,
                                      int32_t weight, int32_t italic,
                                      const uint8_t* data_ptr, uint32_t data_len) {
    if (!data_ptr || data_len == 0u) return DONG_RESULT_ERR_INVALID_ARG;
    const std::string fam = (fam_ptr && fam_len > 0u) ? std::string(fam_ptr, fam_len) : std::string("sans-serif");
    const int32_t norm_italic = italic ? 1 : 0;

    bool found = false;
    bool unchanged = false;
    for (auto& existing : g_memory_fonts) {
        if (existing.family == fam && existing.weight == weight && existing.italic == norm_italic) {
            found = true;
            if (existing.bytes.size() == static_cast<size_t>(data_len) &&
                std::memcmp(existing.bytes.data(), data_ptr, static_cast<size_t>(data_len)) == 0) {
                unchanged = true;
            } else {
                existing.bytes.assign(data_ptr, data_ptr + data_len);
            }
            break;
        }
    }
    if (unchanged) {
        return DONG_RESULT_OK;
    }
    if (!found) {
        StoredMemoryFont sf{};
        sf.family = fam;
        sf.weight = weight;
        sf.italic = norm_italic;
        sf.bytes.assign(data_ptr, data_ptr + data_len);
        g_memory_fonts.push_back(std::move(sf));
    }

    DongResult rc = DONG_RESULT_OK;
    for (DongWebInstance* inst : g_instances) {
        if (inst && inst->host_ctx) {
            const DongResult r = dong_host_ctx_v2_register_memory_font(
                inst->host_ctx, fam.c_str(), weight, norm_italic, data_ptr, static_cast<size_t>(data_len));
            if (r != DONG_RESULT_OK) rc = r;
        }
    }
    return static_cast<int32_t>(rc);
}

DONG_WASM_EXPORT("dong_web_clear_memory_fonts")
void dong_web_clear_memory_fonts(void) {
    g_memory_fonts.clear();
    g_memory_fonts.shrink_to_fit();
}

DONG_WASM_EXPORT("dong_web_invalidate_commands")
void dong_web_invalidate_commands(DongWebInstance* inst) {
    if (inst && inst->host_ctx && inst->view) {
        dong_host_ctx_v2_invalidate_view(inst->host_ctx, inst->view);
    }
}

DONG_WASM_EXPORT("dong_web_get_drawlist")
int32_t dong_web_get_drawlist(DongWebInstance* inst, DongDrawListV2* out_list) {
    if (!inst || !inst->host_ctx || !inst->view || !out_list) return DONG_RESULT_ERR_INVALID_ARG;
    return static_cast<int32_t>(dong_host_ctx_v2_get_drawlist(inst->host_ctx, inst->view, out_list));
}

DONG_WASM_EXPORT("dong_web_get_texture_info")
int32_t dong_web_get_texture_info(DongWebInstance* inst, uint32_t image_id, DongDrawTextureInfoV2* out_info) {
    if (!inst || !inst->host_ctx || !out_info) return 0;
    return dong_host_ctx_v2_get_texture_info(inst->host_ctx, image_id, out_info) ? 1 : 0;
}

DONG_WASM_EXPORT("dong_web_set_image_dimensions")
void dong_web_set_image_dimensions(DongWebInstance* inst, uint32_t image_id, uint32_t width, uint32_t height) {
    if (inst && inst->host_ctx) {
        dong_host_ctx_v2_set_external_image_dimensions(inst->host_ctx, image_id, width, height);
    }
}

DONG_WASM_EXPORT("dong_web_get_font_path")
const char* dong_web_get_font_path(DongWebInstance* inst, uint32_t font_id) {
    if (!inst || !inst->host_ctx) return "";
    return dong_host_ctx_v2_get_font_path(inst->host_ctx, font_id);
}

DONG_WASM_EXPORT("dong_web_rasterize_glyph")
int32_t dong_web_rasterize_glyph(DongWebInstance* inst,
                                 uint32_t font_id,
                                 uint32_t glyph_id,
                                 float px_size,
                                 uint8_t* out_pixels,
                                 uint32_t out_capacity,
                                 DongGlyphBitmapInfoV2* out_info) {
    if (!inst || !inst->host_ctx || !out_info) return 0;
    return dong_host_ctx_v2_rasterize_glyph(
               inst->host_ctx, font_id, glyph_id, px_size, out_pixels, out_capacity, out_info)
               ? 1
               : 0;
}

// ============================================================================
// tsfg Script Engine Web Exports
// ============================================================================

DONG_WASM_EXPORT("dong_web_load_tbc")
int32_t dong_web_load_tbc(DongWebInstance* inst,
                          const char* name_ptr, uint32_t name_len,
                          const uint8_t* data_ptr, uint32_t data_len) {
    if (!inst || !inst->script) return DONG_RESULT_ERR_INVALID_ARG;
    const std::string name = (name_ptr && name_len > 0u) ? std::string(name_ptr, name_len) : std::string("main");
    return static_cast<int32_t>(dong_script_v2_load_bytecode(
        inst->script, name.c_str(), data_ptr, static_cast<size_t>(data_len)));
}

DONG_WASM_EXPORT("dong_web_hot_reload_tbc")
int32_t dong_web_hot_reload_tbc(DongWebInstance* inst,
                                const char* name_ptr, uint32_t name_len,
                                const uint8_t* data_ptr, uint32_t data_len) {
    if (!inst || !inst->script) return DONG_RESULT_ERR_INVALID_ARG;
    const std::string name = (name_ptr && name_len > 0u) ? std::string(name_ptr, name_len) : std::string("main");
    return static_cast<int32_t>(dong_script_v2_hot_reload_bytecode(
        inst->script, name.c_str(), data_ptr, static_cast<size_t>(data_len)));
}

DONG_WASM_EXPORT("dong_web_load_static_module")
int32_t dong_web_load_static_module(DongWebInstance* inst, const char* slug_ptr, uint32_t slug_len) {
    if (!inst || !inst->script || !slug_ptr || slug_len == 0u) return DONG_RESULT_ERR_INVALID_ARG;
    const std::string slug(slug_ptr, slug_len);
    return static_cast<int32_t>(dong_script_v2_load_static_module(inst->script, slug.c_str()));
}

DONG_WASM_EXPORT("dong_web_call_tsfg")
int32_t dong_web_call_tsfg(DongWebInstance* inst,
                           const char* name_ptr, uint32_t name_len,
                           int64_t* out_val) {
    if (!inst || !inst->script || !name_ptr || name_len == 0u) return DONG_RESULT_ERR_INVALID_ARG;
    const std::string name(name_ptr, name_len);
    return static_cast<int32_t>(dong_script_v2_call(inst->script, name.c_str(), nullptr, 0u, out_val));
}

DONG_WASM_EXPORT("dong_web_call_tsfg_i32")
int32_t dong_web_call_tsfg_i32(DongWebInstance* inst,
                               const char* name_ptr, uint32_t name_len,
                               uint32_t argc, int32_t a0, int32_t a1,
                               int64_t* out_val) {
    if (!inst || !inst->script || !name_ptr || name_len == 0u) return DONG_RESULT_ERR_INVALID_ARG;
    const std::string name(name_ptr, name_len);
    DongScriptArgV2 args[2]{};
    args[0].type = DONG_SCRIPT_ARG_I32;
    args[0].value.i32 = a0;
    args[1].type = DONG_SCRIPT_ARG_I32;
    args[1].value.i32 = a1;
    const uint32_t n = std::min<uint32_t>(argc, 2u);
    return static_cast<int32_t>(dong_script_v2_call(inst->script, name.c_str(), args, n, out_val));
}

DONG_WASM_EXPORT("dong_web_set_tpak_pubkey")
int32_t dong_web_set_tpak_pubkey(DongWebInstance* inst, const uint8_t* pubkey32) {
    if (!inst || !inst->script) return DONG_RESULT_ERR_INVALID_ARG;
    return static_cast<int32_t>(dong_script_v2_set_tpak_public_key(inst->script, pubkey32));
}

DONG_WASM_EXPORT("dong_web_mount_tpak")
int32_t dong_web_mount_tpak(DongWebInstance* inst,
                            const uint8_t* data_ptr, uint32_t data_len,
                            uint64_t* out_epoch) {
    if (!inst || !inst->script) return DONG_RESULT_ERR_INVALID_ARG;
    return static_cast<int32_t>(dong_script_v2_mount_tpak(
        inst->script, data_ptr, static_cast<size_t>(data_len), out_epoch));
}

DONG_WASM_EXPORT("dong_web_rollback_tpak")
int32_t dong_web_rollback_tpak(DongWebInstance* inst, uint64_t* out_epoch) {
    if (!inst || !inst->script) return DONG_RESULT_ERR_INVALID_ARG;
    return static_cast<int32_t>(dong_script_v2_rollback_tpak(inst->script, out_epoch));
}

DONG_WASM_EXPORT("dong_web_commit_pending_hot_reload")
int32_t dong_web_commit_pending_hot_reload(DongWebInstance* inst) {
    if (!inst || !inst->script) return DONG_RESULT_ERR_INVALID_ARG;
    DongTsfgHotReloadStatsV2 stats{};
    return static_cast<int32_t>(dong_script_v2_commit_pending_hot_reload(inst->script, &stats));
}

DONG_WASM_EXPORT("dong_web_get_gc_alloc_count")
uint64_t dong_web_get_gc_alloc_count(DongWebInstance* inst) {
    if (!inst || !inst->script) return 0u;
    return dong_script_v2_get_gc_alloc_count(inst->script);
}

DONG_WASM_EXPORT("dong_web_get_last_trap")
uint32_t dong_web_get_last_trap(DongWebInstance* inst) {
    if (!inst || !inst->script) return 0u;
    return dong_script_v2_get_last_trap(inst->script);
}

DONG_WASM_EXPORT("dong_web_complete_fetch")
int32_t dong_web_complete_fetch(DongWebInstance* inst,
                                uint32_t req_id,
                                int32_t status_code,
                                const uint8_t* body_ptr,
                                uint32_t body_len,
                                const char* err_ptr,
                                uint32_t err_len) {
    if (!inst || !inst->script) return DONG_RESULT_ERR_INVALID_ARG;
    std::string err_str;
    const char* err_cstr = nullptr;
    if (err_ptr && err_len > 0u) {
        err_str.assign(err_ptr, static_cast<size_t>(err_len));
        err_cstr = err_str.c_str();
    }
    return static_cast<int32_t>(dong_script_v2_complete_fetch(
        inst->script, req_id, status_code, body_ptr, static_cast<size_t>(body_len), err_cstr));
}

} // extern "C"
