// DongApp v2 Implementation - Native X11/Win32 window + headless fallback + VulkanOpsV2.
// Zero SDL3, zero QuickJS, zero exceptions, zero RTTI.

#include "dong_app.h"
#include "dong_platform.h"
#include "dong_render_v2.h"
#include "dong_script_v2.h"
#include "dong_view_v2.h"
#include "dong_gpu_vk_ops_v2.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <windowsx.h>
#elif !defined(__APPLE__)
#include <sys/select.h>
#include <time.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#else
#include <time.h>
#endif

using dong::gpu_backend::v2::VulkanOpsV2;

namespace {

bool envFlagTrue(const char* name) noexcept {
    const char* v = std::getenv(name);
    if (!v || !v[0]) return false;
    return !(v[0] == '0' && v[1] == '\0');
}

bool endsWithPng(const char* path) noexcept {
    if (!path) return false;
    const size_t len = std::strlen(path);
    if (len < 4u) return false;
    const char* ext = path + (len - 4u);
    return ext[0] == '.' &&
           (ext[1] == 'p' || ext[1] == 'P') &&
           (ext[2] == 'n' || ext[2] == 'N') &&
           (ext[3] == 'g' || ext[3] == 'G');
}

void extractDirFromPath(const char* path, std::string& out_dir) {
    out_dir.clear();
    if (!path || !path[0]) return;
    const char* slash = std::strrchr(path, '/');
    const char* bslash = std::strrchr(path, '\\');
    const char* sep = slash;
    if (!sep || (bslash && bslash > sep)) sep = bslash;
    if (!sep) return;
    out_dir.assign(path, static_cast<size_t>(sep - path));
}

bool readWholeFile(const char* path, std::string& out) {
    out.clear();
    if (!path || !path[0]) return false;
    FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    if (std::fseek(f, 0, SEEK_END) != 0) {
        std::fclose(f);
        return false;
    }
    const long sz = std::ftell(f);
    if (sz < 0) {
        std::fclose(f);
        return false;
    }
    std::fseek(f, 0, SEEK_SET);
    out.resize(static_cast<size_t>(sz));
    if (sz > 0) {
        const size_t n = std::fread(out.data(), 1u, static_cast<size_t>(sz), f);
        out.resize(n);
    }
    std::fclose(f);
    return true;
}

uint64_t monotonicNowNs() noexcept {
#if defined(_WIN32)
    static LARGE_INTEGER freq{};
    if (freq.QuadPart == 0) {
        QueryPerformanceFrequency(&freq);
    }
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    if (freq.QuadPart <= 0) return 0u;
    return static_cast<uint64_t>((static_cast<double>(now.QuadPart) / static_cast<double>(freq.QuadPart)) * 1e9);
#else
    struct timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000000000ULL + static_cast<uint64_t>(ts.tv_nsec);
#endif
}

#if !defined(_WIN32) && !defined(__APPLE__)
uint32_t translateX11KeySym(KeySym ks) noexcept {
    switch (ks) {
        case XK_Escape:    return DONG_APP_KEY_ESCAPE;
        case XK_F1:        return DONG_APP_KEY_F1;
        case XK_Shift_L:
        case XK_Shift_R:   return DONG_APP_KEY_SHIFT;
        case XK_Control_L:
        case XK_Control_R: return DONG_APP_KEY_CTRL;
        case XK_Home:      return DONG_APP_KEY_HOME;
        case XK_End:       return DONG_APP_KEY_END;
        case XK_Left:      return DONG_APP_KEY_LEFT;
        case XK_Up:        return DONG_APP_KEY_UP;
        case XK_Right:     return DONG_APP_KEY_RIGHT;
        case XK_Down:      return DONG_APP_KEY_DOWN;
        case XK_BackSpace: return DONG_APP_KEY_BACKSPACE;
        case XK_Tab:       return DONG_APP_KEY_TAB;
        case XK_Return:
        case XK_KP_Enter:  return DONG_APP_KEY_ENTER;
        case XK_space:     return DONG_APP_KEY_SPACE;
        case XK_Delete:    return DONG_APP_KEY_DELETE;
        default:
            break;
    }
    if (ks >= 'A' && ks <= 'Z') {
        return static_cast<uint32_t>(ks + ('a' - 'A'));
    }
    if (ks >= 0x20u && ks <= 0x7Eu) {
        return static_cast<uint32_t>(ks);
    }
    return static_cast<uint32_t>(ks & 0xFFFFu);
}
#endif

#if defined(_WIN32)
void enablePerMonitorDpiAwareness() noexcept {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (!user32) return;
    using SetDpiCtxFn = BOOL(WINAPI*)(HANDLE);
    auto fn = reinterpret_cast<SetDpiCtxFn>(
        reinterpret_cast<void*>(GetProcAddress(user32, "SetProcessDpiAwarenessContext")));
    if (fn) {
        // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 == ((HANDLE)-4)
        (void)fn(reinterpret_cast<HANDLE>(static_cast<intptr_t>(-4)));
    }
}

std::wstring utf8ToWide(const std::string& utf8) {
    if (utf8.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), n);
    return out;
}

size_t encodeCodepointUtf8(uint32_t cp, char out[5]) noexcept {
    if (cp <= 0x7Fu) {
        out[0] = static_cast<char>(cp);
        out[1] = '\0';
        return 1u;
    }
    if (cp <= 0x7FFu) {
        out[0] = static_cast<char>(0xC0u | (cp >> 6u));
        out[1] = static_cast<char>(0x80u | (cp & 0x3Fu));
        out[2] = '\0';
        return 2u;
    }
    if (cp <= 0xFFFFu) {
        out[0] = static_cast<char>(0xE0u | (cp >> 12u));
        out[1] = static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu));
        out[2] = static_cast<char>(0x80u | (cp & 0x3Fu));
        out[3] = '\0';
        return 3u;
    }
    if (cp <= 0x10FFFFu) {
        out[0] = static_cast<char>(0xF0u | (cp >> 18u));
        out[1] = static_cast<char>(0x80u | ((cp >> 12u) & 0x3Fu));
        out[2] = static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu));
        out[3] = static_cast<char>(0x80u | (cp & 0x3Fu));
        out[4] = '\0';
        return 4u;
    }
    out[0] = '\0';
    return 0u;
}

uint32_t translateWin32VKey(WPARAM vk) noexcept {
    switch (vk) {
        case VK_ESCAPE:   return DONG_APP_KEY_ESCAPE;
        case VK_F1:       return DONG_APP_KEY_F1;
        case VK_SHIFT:
        case VK_LSHIFT:
        case VK_RSHIFT:   return DONG_APP_KEY_SHIFT;
        case VK_CONTROL:
        case VK_LCONTROL:
        case VK_RCONTROL: return DONG_APP_KEY_CTRL;
        case VK_HOME:     return DONG_APP_KEY_HOME;
        case VK_END:      return DONG_APP_KEY_END;
        case VK_LEFT:     return DONG_APP_KEY_LEFT;
        case VK_UP:       return DONG_APP_KEY_UP;
        case VK_RIGHT:    return DONG_APP_KEY_RIGHT;
        case VK_DOWN:     return DONG_APP_KEY_DOWN;
        case VK_BACK:     return DONG_APP_KEY_BACKSPACE;
        case VK_TAB:      return DONG_APP_KEY_TAB;
        case VK_RETURN:   return DONG_APP_KEY_ENTER;
        case VK_SPACE:    return DONG_APP_KEY_SPACE;
        case VK_DELETE:   return DONG_APP_KEY_DELETE;
        default:
            break;
    }
    if (vk >= 'A' && vk <= 'Z') {
        return static_cast<uint32_t>(vk + ('a' - 'A'));
    }
    if (vk >= '0' && vk <= '9') {
        return static_cast<uint32_t>(vk);
    }
    return static_cast<uint32_t>(vk);
}
#endif

#if defined(_WIN32)
char* win32ClipboardGetText(DongClipboard* /*cb*/) {
    if (!OpenClipboard(nullptr)) return nullptr;
    char* result = nullptr;
    HANDLE hdata = GetClipboardData(CF_UNICODETEXT);
    if (hdata) {
        const wchar_t* wstr = static_cast<const wchar_t*>(GlobalLock(hdata));
        if (wstr) {
            const int needed = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, nullptr, 0, nullptr, nullptr);
            if (needed > 0) {
                result = static_cast<char*>(std::malloc(static_cast<size_t>(needed)));
                if (result) {
                    WideCharToMultiByte(CP_UTF8, 0, wstr, -1, result, needed, nullptr, nullptr);
                }
            }
            GlobalUnlock(hdata);
        }
    }
    CloseClipboard();
    return result;
}

int win32ClipboardSetText(DongClipboard* /*cb*/, const char* text) {
    if (!text) text = "";
    const int wlen = MultiByteToWideChar(CP_UTF8, 0, text, -1, nullptr, 0);
    if (wlen <= 0) return 0;
    if (!OpenClipboard(nullptr)) return 0;
    EmptyClipboard();
    HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, static_cast<size_t>(wlen) * sizeof(wchar_t));
    if (!hmem) {
        CloseClipboard();
        return 0;
    }
    wchar_t* dst = static_cast<wchar_t*>(GlobalLock(hmem));
    if (!dst) {
        GlobalFree(hmem);
        CloseClipboard();
        return 0;
    }
    MultiByteToWideChar(CP_UTF8, 0, text, -1, dst, wlen);
    GlobalUnlock(hmem);
    if (!SetClipboardData(CF_UNICODETEXT, hmem)) {
        GlobalFree(hmem);
        CloseClipboard();
        return 0;
    }
    CloseClipboard();
    return 1;
}

int win32ClipboardHasText(DongClipboard* /*cb*/) {
    return IsClipboardFormatAvailable(CF_UNICODETEXT) ? 1 : 0;
}

DongClipboard* defaultNativeClipboard() noexcept {
    static const DongClipboardVTable kVtable = {
        &win32ClipboardGetText,
        &win32ClipboardSetText,
        &win32ClipboardHasText,
    };
    static DongClipboard s_cb = {&kVtable, nullptr};
    return &s_cb;
}
#else
std::string& fallbackClipboardBuf() {
    static std::string s_buf;
    return s_buf;
}
char* fallbackClipboardGetText(DongClipboard* /*cb*/) {
    const std::string& b = fallbackClipboardBuf();
    if (b.empty()) return nullptr;
    char* out = static_cast<char*>(std::malloc(b.size() + 1u));
    if (out) {
        std::memcpy(out, b.data(), b.size());
        out[b.size()] = '\0';
    }
    return out;
}
int fallbackClipboardSetText(DongClipboard* /*cb*/, const char* text) {
    fallbackClipboardBuf().assign(text ? text : "");
    return 1;
}
int fallbackClipboardHasText(DongClipboard* /*cb*/) {
    return fallbackClipboardBuf().empty() ? 0 : 1;
}
DongClipboard* defaultNativeClipboard() noexcept {
    static const DongClipboardVTable kVtable = {
        &fallbackClipboardGetText,
        &fallbackClipboardSetText,
        &fallbackClipboardHasText,
    };
    static DongClipboard s_cb = {&kVtable, nullptr};
    return &s_cb;
}
#endif

} // namespace

struct dong_app_t {
    uint32_t width = 800u;
    uint32_t height = 600u;
    int enable_dong = 0;
    int vsync = 0;
    int resizable = 1;
    int headless = 0;
    int running = 1;
    int text_input_enabled = 1;

    std::string base_title;

    DongRenderContextV2* ctx = nullptr;
    VulkanOpsV2* vk_ops = nullptr;

    // Lazily created primary view + script engine + target (used by dong_app_load_html / minimal_gpu / dong_app_gpu).
    DongView* main_view = nullptr;
    DongScriptEngineV2* main_script = nullptr;
    DongRenderTargetV2 main_target = DONG_INVALID_RENDER_TARGET_V2;
    uint32_t main_target_w = 0u;
    uint32_t main_target_h = 0u;
    bool main_rendered_once = false;

    // Tracks last presented offscreen target (also updated by Scene3D for dong_app_dump_frame).
    DongRenderTargetV2 last_presented_target = DONG_INVALID_RENDER_TARGET_V2;

    dong_app_event_callback_t event_callback = nullptr;
    void* event_callback_user_data = nullptr;

    int32_t mouse_x = 0;
    int32_t mouse_y = 0;

    uint64_t last_frame_ns = 0u;
    float delta_time = 0.016f;
    uint64_t fps_last_ns = 0u;
    uint32_t fps_frames = 0u;

    uint64_t total_frames = 0u;
    uint64_t auto_quit_frames = 0u;
    bool env_frame_dumped = false;
    bool minimized = false;
    bool force_redraw = false;
    bool presented_this_frame = false;
    bool presented_last_frame = false;
    uint8_t held_mouse_mask = 0u;
    std::vector<uint32_t> held_keys;

#if defined(_WIN32)
    HINSTANCE hinstance = nullptr;
    HWND hwnd = nullptr;
    uint16_t high_surrogate = 0u;
#elif !defined(__APPLE__)
    Display* x_display = nullptr;
    Window x_window = 0ul;
    Atom wm_delete_window = 0ul;
#endif
};

namespace dong::appcore_v2 {

constexpr float kWheelPxPerNotch = 48.0f;

uint32_t translateAppKeyToHid(uint32_t app_key) noexcept {
    if (app_key >= 'a' && app_key <= 'z') {
        return static_cast<uint32_t>(DONG_KEY_A) + (app_key - 'a');
    }
    if (app_key >= 'A' && app_key <= 'Z') {
        return static_cast<uint32_t>(DONG_KEY_A) + (app_key - 'A');
    }
    if (app_key >= '1' && app_key <= '9') {
        return static_cast<uint32_t>(DONG_KEY_1) + (app_key - '1');
    }
    if (app_key == '0') return DONG_KEY_0;
    switch (app_key) {
        case DONG_APP_KEY_BACKSPACE: return DONG_KEY_BACKSPACE;
        case DONG_APP_KEY_TAB:       return DONG_KEY_TAB;
        case DONG_APP_KEY_ENTER:     return DONG_KEY_ENTER;
        case DONG_APP_KEY_SHIFT:     return DONG_KEY_LEFT_SHIFT;
        case DONG_APP_KEY_CTRL:      return DONG_KEY_LEFT_CTRL;
        case DONG_APP_KEY_ESCAPE:    return DONG_KEY_ESCAPE;
        case DONG_APP_KEY_SPACE:     return DONG_KEY_SPACE;
        case DONG_APP_KEY_HOME:      return DONG_KEY_HOME;
        case DONG_APP_KEY_END:       return DONG_KEY_END;
        case DONG_APP_KEY_LEFT:      return DONG_KEY_LEFT;
        case DONG_APP_KEY_UP:        return DONG_KEY_UP;
        case DONG_APP_KEY_RIGHT:     return DONG_KEY_RIGHT;
        case DONG_APP_KEY_DOWN:      return DONG_KEY_DOWN;
        case DONG_APP_KEY_DELETE:    return DONG_KEY_DELETE;
        case DONG_APP_KEY_F1:        return DONG_KEY_F1;
        case '-':  return DONG_KEY_MINUS;
        case '=':  return DONG_KEY_EQUAL;
        case '[':  return DONG_KEY_LBRACKET;
        case ']':  return DONG_KEY_RBRACKET;
        case '\\': return DONG_KEY_BACKSLASH;
        case ';':  return DONG_KEY_SEMICOLON;
        case '`':  return DONG_KEY_GRAVE;
        case ',':  return DONG_KEY_COMMA;
        case '/':  return DONG_KEY_SLASH;
        default:   return DONG_KEY_UNKNOWN;
    }
}

int32_t translateAppMouseButtonToW3c(int32_t app_btn) noexcept {
    // AppCore convention: 1=left, 2=middle, 3=right -> W3C DongViewV2 convention: 0=left, 1=middle, 2=right.
    if (app_btn >= 1 && app_btn <= 5) return app_btn - 1;
    return app_btn;
}

void setLastPresentedTarget(dong_app_t* app, DongRenderTargetV2 target) noexcept {
    if (app) {
        app->last_presented_target = target;
    }
}

void notifyFramePresented(dong_app_t* app) noexcept {
    if (app) {
        app->presented_this_frame = true;
        ++app->total_frames;
        if (app->auto_quit_frames > 0u && app->total_frames >= app->auto_quit_frames) {
            app->running = 0;
        }
    }
}

bool isWindowMinimized(const dong_app_t* app) noexcept {
    return app ? app->minimized : false;
}

bool consumeForceRedraw(dong_app_t* app) noexcept {
    if (!app || !app->force_redraw) return false;
    app->force_redraw = false;
    return true;
}

} // namespace dong::appcore_v2

namespace {

void closeNativeWindow(dong_app_t* app) {
    if (!app) return;
    if (app->vk_ops) {
        app->vk_ops->detachSwapchain();
    }
#if defined(_WIN32)
    if (app->hwnd) {
        DestroyWindow(app->hwnd);
        app->hwnd = nullptr;
    }
#elif !defined(__APPLE__)
    if (app->x_display) {
        if (app->x_window) {
            XDestroyWindow(app->x_display, app->x_window);
            app->x_window = 0ul;
        }
        XCloseDisplay(app->x_display);
        app->x_display = nullptr;
    }
#endif
}

bool ensureMainView(dong_app_t* app) {
    if (!app || !app->ctx) return false;
    if (!app->main_view) {
        app->main_view = dong_view_v2_create(app->width, app->height);
        if (!app->main_view) return false;
        if (dong_render_ctx_v2_attach_view(app->ctx, app->main_view) != DONG_RESULT_OK) {
            dong_view_v2_destroy(app->main_view);
            app->main_view = nullptr;
            return false;
        }
    }
    if (app->main_target == DONG_INVALID_RENDER_TARGET_V2 ||
        app->main_target_w != app->width ||
        app->main_target_h != app->height) {
        if (app->main_target != DONG_INVALID_RENDER_TARGET_V2) {
            dong_render_ctx_v2_destroy_target(app->ctx, app->main_target);
            app->main_target = DONG_INVALID_RENDER_TARGET_V2;
        }
        app->main_target = dong_render_ctx_v2_create_target(app->ctx, app->width, app->height);
        if (app->main_target == DONG_INVALID_RENDER_TARGET_V2) return false;
        app->main_target_w = app->width;
        app->main_target_h = app->height;
        app->main_rendered_once = false;
    }
    return true;
}

void forwardEventToMainView(dong_app_t* app, const dong_app_event_t& ev) {
    if (!app || !app->main_view) return;
    switch (ev.type) {
        case DONG_APP_EVENT_WINDOW_RESIZED:
            (void)dong_view_v2_resize(app->main_view, ev.window_resized.width, ev.window_resized.height);
            break;
        case DONG_APP_EVENT_MOUSE_MOVE:
            (void)dong_view_v2_send_mouse_move(app->main_view, ev.mouse_move.x, ev.mouse_move.y);
            break;
        case DONG_APP_EVENT_MOUSE_BUTTON:
            (void)dong_view_v2_send_mouse_button(
                app->main_view,
                dong::appcore_v2::translateAppMouseButtonToW3c(ev.mouse_button.button),
                ev.mouse_button.pressed,
                ev.mouse_button.x, ev.mouse_button.y);
            break;
        case DONG_APP_EVENT_MOUSE_WHEEL:
            (void)dong_view_v2_send_mouse_wheel(
                app->main_view, ev.mouse_wheel.x, ev.mouse_wheel.y,
                ev.mouse_wheel.delta_x * dong::appcore_v2::kWheelPxPerNotch,
                ev.mouse_wheel.delta_y * dong::appcore_v2::kWheelPxPerNotch);
            break;
        case DONG_APP_EVENT_KEY:
            (void)dong_view_v2_send_key(
                app->main_view,
                dong::appcore_v2::translateAppKeyToHid(ev.key.key_code),
                ev.key.pressed);
            break;
        case DONG_APP_EVENT_TEXT:
            if (ev.text.text && ev.text.text[0]) {
                DongStringView sv{ev.text.text, std::strlen(ev.text.text)};
                (void)dong_view_v2_send_text(app->main_view, sv);
            }
            break;
        default:
            break;
    }
}

void dispatchAppEvent(dong_app_t* app, const dong_app_event_t& ev) {
    if (!app || ev.type == DONG_APP_EVENT_NONE) return;
    if (ev.type == DONG_APP_EVENT_QUIT) {
        app->running = 0;
    } else if (ev.type == DONG_APP_EVENT_WINDOW_RESIZED) {
        if (ev.window_resized.width > 0u && ev.window_resized.height > 0u) {
            app->width = ev.window_resized.width;
            app->height = ev.window_resized.height;
            if (app->vk_ops && app->vk_ops->hasSwapchain()) {
                (void)app->vk_ops->resizeSwapchain(app->width, app->height);
            }
            if (app->main_view) {
                (void)dong_view_v2_resize(app->main_view, app->width, app->height);
                app->main_rendered_once = false;
            }
        }
    } else if (ev.type == DONG_APP_EVENT_MOUSE_MOVE) {
        app->mouse_x = ev.mouse_move.x;
        app->mouse_y = ev.mouse_move.y;
    } else if (ev.type == DONG_APP_EVENT_MOUSE_BUTTON) {
        app->mouse_x = ev.mouse_button.x;
        app->mouse_y = ev.mouse_button.y;
    } else if (ev.type == DONG_APP_EVENT_MOUSE_WHEEL) {
        app->mouse_x = ev.mouse_wheel.x;
        app->mouse_y = ev.mouse_wheel.y;
    }

    if (app->event_callback) {
        app->event_callback(app->event_callback_user_data, &ev);
    } else {
        if (ev.type == DONG_APP_EVENT_KEY && ev.key.pressed && ev.key.key_code == DONG_APP_KEY_ESCAPE) {
            app->running = 0;
            return;
        }
        forwardEventToMainView(app, ev);
    }
}

bool renderMainViewIfNeeded(dong_app_t* app) {
    if (!app || !app->ctx || !app->main_view) return false;
    if (!ensureMainView(app)) return false;
    if (!app->main_rendered_once || dong_view_v2_is_dirty(app->main_view)) {
        const float clear_white[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        if (dong_render_ctx_v2_render_view(app->ctx, app->main_view, app->main_target,
                                           clear_white, DONG_TRUE, nullptr) != DONG_RESULT_OK) {
            return false;
        }
        app->main_rendered_once = true;
    }
    app->last_presented_target = app->main_target;
    return true;
}

void trackKeyState(dong_app_t* app, uint32_t key_code, bool pressed) {
    if (!app) return;
    if (pressed) {
        if (std::find(app->held_keys.begin(), app->held_keys.end(), key_code) == app->held_keys.end()) {
            app->held_keys.push_back(key_code);
        }
    } else {
        app->held_keys.erase(
            std::remove(app->held_keys.begin(), app->held_keys.end(), key_code),
            app->held_keys.end());
    }
}

void releaseAllHeldInputs(dong_app_t* app) {
    if (!app) return;
    if (app->held_mouse_mask != 0u) {
        const uint8_t mask = app->held_mouse_mask;
        app->held_mouse_mask = 0u;
        for (int32_t b = 1; b <= 3; ++b) {
            if (mask & static_cast<uint8_t>(1u << b)) {
                dong_app_event_t ev{};
                ev.type = DONG_APP_EVENT_MOUSE_BUTTON;
                ev.mouse_button.button = b;
                ev.mouse_button.pressed = 0;
                ev.mouse_button.x = app->mouse_x;
                ev.mouse_button.y = app->mouse_y;
                dispatchAppEvent(app, ev);
            }
        }
    }
    if (!app->held_keys.empty()) {
        std::vector<uint32_t> keys = std::move(app->held_keys);
        app->held_keys.clear();
        for (uint32_t kc : keys) {
            dong_app_event_t ev{};
            ev.type = DONG_APP_EVENT_KEY;
            ev.key.key_code = kc;
            ev.key.pressed = 0;
            dispatchAppEvent(app, ev);
        }
    }
}

#if defined(_WIN32)
LRESULT CALLBACK dongWin32WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* app = reinterpret_cast<dong_app_t*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!app) {
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    dong_app_event_t ev{};
    switch (msg) {
        case WM_CLOSE:
        case WM_DESTROY:
            ev.type = DONG_APP_EVENT_QUIT;
            dispatchAppEvent(app, ev);
            return 0;
        case WM_PAINT:
            ValidateRect(hwnd, nullptr);
            app->force_redraw = true;
            return 0;
        case WM_SIZE: {
            const uint32_t nw = LOWORD(lp);
            const uint32_t nh = HIWORD(lp);
            if (wp == SIZE_MINIMIZED || nw == 0u || nh == 0u) {
                app->minimized = true;
                return 0;
            }
            const bool was_minimized = app->minimized;
            app->minimized = false;
            if (was_minimized) {
                app->force_redraw = true;
            }
            if (nw != app->width || nh != app->height) {
                ev.type = DONG_APP_EVENT_WINDOW_RESIZED;
                ev.window_resized.width = nw;
                ev.window_resized.height = nh;
                app->force_redraw = true;
                dispatchAppEvent(app, ev);
            }
            return 0;
        }
        case WM_KILLFOCUS:
            app->high_surrogate = 0u;
            if (GetCapture() == hwnd) {
                ReleaseCapture();
            }
            releaseAllHeldInputs(app);
            return 0;
        case WM_CAPTURECHANGED:
            if (reinterpret_cast<HWND>(lp) != hwnd && app->held_mouse_mask != 0u) {
                releaseAllHeldInputs(app);
            }
            return 0;
        case WM_MOUSEMOVE:
            ev.type = DONG_APP_EVENT_MOUSE_MOVE;
            ev.mouse_move.x = GET_X_LPARAM(lp);
            ev.mouse_move.y = GET_Y_LPARAM(lp);
            dispatchAppEvent(app, ev);
            return 0;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
        case WM_MBUTTONDOWN:
        case WM_MBUTTONUP:
        case WM_RBUTTONDOWN:
        case WM_RBUTTONUP: {
            ev.type = DONG_APP_EVENT_MOUSE_BUTTON;
            ev.mouse_button.x = GET_X_LPARAM(lp);
            ev.mouse_button.y = GET_Y_LPARAM(lp);
            int32_t btn = 3;
            if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP) btn = 1;
            else if (msg == WM_MBUTTONDOWN || msg == WM_MBUTTONUP) btn = 2;
            const bool is_down = (msg == WM_LBUTTONDOWN || msg == WM_MBUTTONDOWN || msg == WM_RBUTTONDOWN);
            ev.mouse_button.button = btn;
            ev.mouse_button.pressed = is_down ? 1 : 0;
            const uint8_t bit = static_cast<uint8_t>(1u << btn);
            if (is_down) {
                if (app->held_mouse_mask == 0u) SetCapture(hwnd);
                app->held_mouse_mask |= bit;
            } else {
                app->held_mouse_mask &= static_cast<uint8_t>(~bit);
                if (app->held_mouse_mask == 0u && GetCapture() == hwnd) ReleaseCapture();
            }
            dispatchAppEvent(app, ev);
            return 0;
        }
        case WM_MOUSEWHEEL: {
            const int delta = GET_WHEEL_DELTA_WPARAM(wp);
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd, &pt);
            ev.type = DONG_APP_EVENT_MOUSE_WHEEL;
            ev.mouse_wheel.x = pt.x;
            ev.mouse_wheel.y = pt.y;
            ev.mouse_wheel.delta_x = 0.0f;
            ev.mouse_wheel.delta_y = -static_cast<float>(delta) / 120.0f;
            dispatchAppEvent(app, ev);
            return 0;
        }
        case WM_SYSKEYDOWN:
        case WM_SYSKEYUP: {
            // Preserve Alt+F4 window close; suppress bare Alt/F10 system menu modal stall.
            if (wp == VK_F4 && ((lp & (1L << 29)) != 0)) {
                return DefWindowProcW(hwnd, msg, wp, lp);
            }
            ev.type = DONG_APP_EVENT_KEY;
            ev.key.key_code = translateWin32VKey(wp);
            ev.key.scancode = static_cast<uint32_t>((lp >> 16) & 0xFFu);
            ev.key.pressed = (msg == WM_SYSKEYDOWN) ? 1 : 0;
            ev.key.repeat = (msg == WM_SYSKEYDOWN && ((lp & 0x40000000) != 0)) ? 1 : 0;
            trackKeyState(app, ev.key.key_code, ev.key.pressed != 0);
            dispatchAppEvent(app, ev);
            return 0;
        }
        case WM_KEYDOWN:
        case WM_KEYUP:
            ev.type = DONG_APP_EVENT_KEY;
            ev.key.key_code = translateWin32VKey(wp);
            ev.key.scancode = static_cast<uint32_t>((lp >> 16) & 0xFFu);
            ev.key.pressed = (msg == WM_KEYDOWN) ? 1 : 0;
            ev.key.repeat = (msg == WM_KEYDOWN && ((lp & 0x40000000) != 0)) ? 1 : 0;
            trackKeyState(app, ev.key.key_code, ev.key.pressed != 0);
            dispatchAppEvent(app, ev);
            return 0;
        case WM_CHAR:
            if (app->text_input_enabled) {
                const uint16_t u16 = static_cast<uint16_t>(wp & 0xFFFFu);
                uint32_t cp = 0u;
                if (u16 >= 0xD800u && u16 <= 0xDBFFu) {
                    app->high_surrogate = u16;
                    return 0;
                } else if (u16 >= 0xDC00u && u16 <= 0xDFFFu) {
                    if (app->high_surrogate != 0u) {
                        cp = 0x10000u +
                             ((static_cast<uint32_t>(app->high_surrogate - 0xD800u) << 10u) |
                              static_cast<uint32_t>(u16 - 0xDC00u));
                        app->high_surrogate = 0u;
                    }
                } else {
                    app->high_surrogate = 0u;
                    cp = static_cast<uint32_t>(u16);
                }
                if (cp >= 0x20u && cp != 0x7Fu) {
                    char buf[5]{};
                    if (encodeCodepointUtf8(cp, buf) > 0u) {
                        ev.type = DONG_APP_EVENT_TEXT;
                        ev.text.text = buf;
                        dispatchAppEvent(app, ev);
                    }
                }
            }
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
#endif

} // namespace

extern "C" {

DONG_APPCORE_API dong_app_t* dong_app_create(const dong_app_config_t* config) {
    if (!config) return nullptr;

    auto* app = new dong_app_t();
    app->width = (config->width > 0u) ? config->width : 800u;
    app->height = (config->height > 0u) ? config->height : 600u;
    app->enable_dong = config->enable_dong;
    app->vsync = config->vsync;
    app->resizable = config->resizable;
    app->base_title = (config->title && config->title[0]) ? config->title : "Dong Application";
    app->headless = (config->headless || envFlagTrue("DONG_HEADLESS")) ? 1 : 0;

    if (const char* aq = std::getenv("DONG_AUTO_QUIT")) {
        const long v = std::strtol(aq, nullptr, 10);
        if (v > 0) app->auto_quit_frames = static_cast<uint64_t>(v);
    }

    // Attempt to open a native OS window when not explicitly headless.
    if (!app->headless) {
#if defined(_WIN32)
        enablePerMonitorDpiAwareness();
        app->hinstance = GetModuleHandleW(nullptr);
        WNDCLASSW wc{};
        wc.lpfnWndProc = dongWin32WndProc;
        wc.hInstance = app->hinstance;
        wc.lpszClassName = L"DongAppV2WindowClassW";
        wc.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
        RegisterClassW(&wc);

        DWORD style = WS_OVERLAPPEDWINDOW;
        if (!app->resizable) {
            style &= ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
        }
        RECT rc{0, 0, static_cast<LONG>(app->width), static_cast<LONG>(app->height)};
        AdjustWindowRect(&rc, style, FALSE);
        const std::wstring wtitle = utf8ToWide(app->base_title);
        app->hwnd = CreateWindowExW(
            0, wc.lpszClassName, wtitle.empty() ? L"Dong Application" : wtitle.c_str(), style,
            CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top,
            nullptr, nullptr, app->hinstance, nullptr);
        if (!app->hwnd) {
            app->headless = 1;
        } else {
            SetWindowLongPtrW(app->hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
            ShowWindow(app->hwnd, SW_SHOW);
        }
#elif !defined(__APPLE__)
        app->x_display = XOpenDisplay(nullptr);
        if (!app->x_display) {
            std::fprintf(stderr, "[DongApp/v2] No X11 DISPLAY available; falling back to headless mode\n");
            app->headless = 1;
        } else {
            const int screen = DefaultScreen(app->x_display);
            Window root = RootWindow(app->x_display, screen);
            app->x_window = XCreateSimpleWindow(
                app->x_display, root, 0, 0, app->width, app->height, 0,
                BlackPixel(app->x_display, screen), BlackPixel(app->x_display, screen));
            if (!app->x_window) {
                XCloseDisplay(app->x_display);
                app->x_display = nullptr;
                app->headless = 1;
            } else {
                XStoreName(app->x_display, app->x_window, app->base_title.c_str());
                if (!app->resizable) {
                    XSizeHints hints{};
                    hints.flags = PMinSize | PMaxSize;
                    hints.min_width = hints.max_width = static_cast<int>(app->width);
                    hints.min_height = hints.max_height = static_cast<int>(app->height);
                    XSetWMNormalHints(app->x_display, app->x_window, &hints);
                }
                app->wm_delete_window = XInternAtom(app->x_display, "WM_DELETE_WINDOW", False);
                XSetWMProtocols(app->x_display, app->x_window, &app->wm_delete_window, 1);
                XSelectInput(app->x_display, app->x_window,
                             ExposureMask | StructureNotifyMask | FocusChangeMask |
                             KeyPressMask | KeyReleaseMask |
                             ButtonPressMask | ButtonReleaseMask |
                             PointerMotionMask);
                XMapWindow(app->x_display, app->x_window);
                XFlush(app->x_display);
            }
        }
#else
        app->headless = 1;
#endif
    }

    DongRenderCtxVulkanConfigV2 vk_cfg{};
    vk_cfg.prefer_software_device = envFlagTrue("DONG_PREFER_SOFTWARE") ? 1u : 0u;
    vk_cfg.enable_surface = app->headless ? 0u : 1u;
    app->ctx = dong_render_ctx_v2_create_vulkan(&vk_cfg);
    if (!app->ctx) {
        std::fprintf(stderr, "[DongApp/v2] dong_render_ctx_v2_create_vulkan failed\n");
        closeNativeWindow(app);
        delete app;
        return nullptr;
    }

    app->vk_ops = static_cast<VulkanOpsV2*>(dong_render_ctx_v2_get_vulkan_ops(app->ctx));
    if (!app->headless && app->vk_ops) {
        app->vk_ops->setVsync(app->vsync != 0);
        bool attached = false;
#if defined(_WIN32)
        if (app->hwnd) {
            attached = app->vk_ops->attachWin32Window(app->hinstance, app->hwnd, app->width, app->height);
        }
#elif !defined(__APPLE__)
        if (app->x_display && app->x_window) {
            attached = app->vk_ops->attachXlibWindow(
                app->x_display, static_cast<unsigned long>(app->x_window), app->width, app->height);
        }
#endif
        if (!attached) {
            std::fprintf(stderr, "[DongApp/v2] Vulkan swapchain attach unavailable; continuing headless\n");
            closeNativeWindow(app);
            app->headless = 1;
        }
    }

    if (DongPlatform* plat = dong_platform_get()) {
        if (!dong_platform_get_clipboard(plat)) {
            dong_platform_set_clipboard(plat, defaultNativeClipboard());
        }
    }

    app->last_frame_ns = monotonicNowNs();
    app->fps_last_ns = app->last_frame_ns;
    app->delta_time = 0.016f;
    app->running = 1;

    std::printf("[DongApp/v2] Created %ux%u (device=%s, mode=%s)\n",
                app->width, app->height,
                dong_render_ctx_v2_device_name(app->ctx),
                app->headless ? "headless" : "windowed");
    return app;
}

DONG_APPCORE_API void dong_app_destroy(dong_app_t* app) {
    if (!app) return;
    if (app->main_script) {
        dong_script_v2_destroy(app->main_script);
        app->main_script = nullptr;
    }
    if (app->ctx) {
        if (app->main_target != DONG_INVALID_RENDER_TARGET_V2) {
            dong_render_ctx_v2_destroy_target(app->ctx, app->main_target);
            app->main_target = DONG_INVALID_RENDER_TARGET_V2;
        }
        if (app->main_view) {
            (void)dong_render_ctx_v2_detach_view(app->ctx, app->main_view);
            dong_view_v2_destroy(app->main_view);
            app->main_view = nullptr;
        }
    }
    // Detach swapchain BEFORE destroying X11/Win32 window and BEFORE destroying Vulkan instance!
    closeNativeWindow(app);
    if (app->ctx) {
        dong_render_ctx_v2_destroy(app->ctx);
        app->ctx = nullptr;
        app->vk_ops = nullptr;
    }
    delete app;
}

DONG_APPCORE_API int dong_app_is_running(dong_app_t* app) {
    return app ? app->running : 0;
}

DONG_APPCORE_API void dong_app_quit(dong_app_t* app) {
    if (app) app->running = 0;
}

DONG_APPCORE_API int dong_app_is_headless(dong_app_t* app) {
    return app ? app->headless : 1;
}

DONG_APPCORE_API void dong_app_run(dong_app_t* app, dong_app_tick_fn tick, void* user_data) {
    if (!app) return;
    while (app->running) {
        if (!dong_app_poll_events(app)) {
            break;
        }
        const float dt = dong_app_get_delta_time(app);
        if (tick) {
            tick(app, dt, user_data);
        }
        dong_app_present(app);
    }
}

DONG_APPCORE_API int dong_app_poll_events(dong_app_t* app) {
    if (!app) return 0;

    app->presented_last_frame = app->presented_this_frame;
    app->presented_this_frame = false;

    // When idle (previous frame had nothing to present and not benchmarking auto-quit), wait briefly
    // for OS window input so idle CPU drops from 100% spin (~570k FPS) to <0.5% with 0ms wakeup latency.
    const bool allow_idle_wait = !app->headless && app->auto_quit_frames == 0u &&
                                 !app->presented_last_frame && !app->force_redraw &&
                                 (app->total_frames > 0u || app->minimized);
    const uint32_t idle_wait_ms = app->minimized ? 33u : 16u;

#if defined(_WIN32)
    if (!app->headless && app->hwnd) {
        if (allow_idle_wait) {
            (void)MsgWaitForMultipleObjects(0u, nullptr, FALSE, idle_wait_ms, QS_ALLINPUT);
        }
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                app->running = 0;
                return 0;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
#elif !defined(__APPLE__)
    if (!app->headless && app->x_display) {
        if (allow_idle_wait && XPending(app->x_display) == 0) {
            const int xfd = ConnectionNumber(app->x_display);
            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(xfd, &rfds);
            struct timeval tv{};
            tv.tv_usec = static_cast<long>(idle_wait_ms) * 1000L;
            (void)select(xfd + 1, &rfds, nullptr, nullptr, &tv);
        }
        while (XPending(app->x_display) > 0) {
            XEvent xev{};
            XNextEvent(app->x_display, &xev);
            dong_app_event_t ev{};
            switch (xev.type) {
                case ClientMessage:
                    if (static_cast<Atom>(xev.xclient.data.l[0]) == app->wm_delete_window) {
                        ev.type = DONG_APP_EVENT_QUIT;
                        dispatchAppEvent(app, ev);
                        return 0;
                    }
                    break;
                case Expose:
                    if (xev.xexpose.count == 0) {
                        app->force_redraw = true;
                    }
                    break;
                case FocusOut:
                    releaseAllHeldInputs(app);
                    break;
                case ConfigureNotify: {
                    const uint32_t nw = static_cast<uint32_t>(std::max(xev.xconfigure.width, 0));
                    const uint32_t nh = static_cast<uint32_t>(std::max(xev.xconfigure.height, 0));
                    if (nw > 0u && nh > 0u && (nw != app->width || nh != app->height)) {
                        ev.type = DONG_APP_EVENT_WINDOW_RESIZED;
                        ev.window_resized.width = nw;
                        ev.window_resized.height = nh;
                        app->force_redraw = true;
                        dispatchAppEvent(app, ev);
                    }
                    break;
                }
                case MotionNotify:
                    ev.type = DONG_APP_EVENT_MOUSE_MOVE;
                    ev.mouse_move.x = xev.xmotion.x;
                    ev.mouse_move.y = xev.xmotion.y;
                    dispatchAppEvent(app, ev);
                    break;
                case ButtonPress:
                case ButtonRelease: {
                    const unsigned int btn = xev.xbutton.button;
                    if (btn >= 4u && btn <= 7u) {
                        if (xev.type == ButtonPress) {
                            ev.type = DONG_APP_EVENT_MOUSE_WHEEL;
                            ev.mouse_wheel.x = xev.xbutton.x;
                            ev.mouse_wheel.y = xev.xbutton.y;
                            // Convention: positive delta_y = scroll down (content moves up).
                            if (btn == 4u) ev.mouse_wheel.delta_y = -1.0f;
                            else if (btn == 5u) ev.mouse_wheel.delta_y = 1.0f;
                            else if (btn == 6u) ev.mouse_wheel.delta_x = -1.0f;
                            else if (btn == 7u) ev.mouse_wheel.delta_x = 1.0f;
                            dispatchAppEvent(app, ev);
                        }
                    } else if (btn >= 1u && btn <= 3u) {
                        const uint8_t bit = static_cast<uint8_t>(1u << btn);
                        if (xev.type == ButtonPress) app->held_mouse_mask |= bit;
                        else app->held_mouse_mask &= static_cast<uint8_t>(~bit);
                        ev.type = DONG_APP_EVENT_MOUSE_BUTTON;
                        ev.mouse_button.button = static_cast<int32_t>(btn);
                        ev.mouse_button.pressed = (xev.type == ButtonPress) ? 1 : 0;
                        ev.mouse_button.x = xev.xbutton.x;
                        ev.mouse_button.y = xev.xbutton.y;
                        dispatchAppEvent(app, ev);
                    }
                    break;
                }
                case KeyPress:
                case KeyRelease: {
                    // Filter X11 auto-repeat synthetic KeyRelease paired with an immediate KeyPress.
                    if (xev.type == KeyRelease && XEventsQueued(app->x_display, QueuedAfterReading) > 0) {
                        XEvent next_ev{};
                        XPeekEvent(app->x_display, &next_ev);
                        if (next_ev.type == KeyPress &&
                            next_ev.xkey.time == xev.xkey.time &&
                            next_ev.xkey.keycode == xev.xkey.keycode) {
                            break;
                        }
                    }
                    char text_buf[32]{};
                    KeySym ks = NoSymbol;
                    const int nchars = XLookupString(&xev.xkey, text_buf,
                                                     static_cast<int>(sizeof(text_buf) - 1u),
                                                     &ks, nullptr);
                    ev.type = DONG_APP_EVENT_KEY;
                    ev.key.key_code = translateX11KeySym(ks);
                    ev.key.scancode = static_cast<uint32_t>(xev.xkey.keycode);
                    ev.key.pressed = (xev.type == KeyPress) ? 1 : 0;
                    ev.key.repeat = 0;
                    trackKeyState(app, ev.key.key_code, ev.key.pressed != 0);
                    dispatchAppEvent(app, ev);

                    if (xev.type == KeyPress && app->text_input_enabled && nchars > 0) {
                        text_buf[nchars] = '\0';
                        const unsigned char c0 = static_cast<unsigned char>(text_buf[0]);
                        if (c0 >= 0x20u && c0 != 0x7Fu) {
                            dong_app_event_t tev{};
                            tev.type = DONG_APP_EVENT_TEXT;
                            tev.text.text = text_buf;
                            dispatchAppEvent(app, tev);
                        }
                    }
                    break;
                }
                default:
                    break;
            }
        }
    }
#endif

    const uint64_t now_ns = monotonicNowNs();
    if (app->last_frame_ns > 0u && now_ns >= app->last_frame_ns) {
        const double sec = static_cast<double>(now_ns - app->last_frame_ns) * 1e-9;
        app->delta_time = static_cast<float>(std::clamp(sec, 0.0, 0.25));
    } else {
        app->delta_time = 0.016f;
    }
    app->last_frame_ns = now_ns;

    ++app->fps_frames;
    if (now_ns > app->fps_last_ns && (now_ns - app->fps_last_ns) >= 1000000000ULL) {
        const double elapsed = static_cast<double>(now_ns - app->fps_last_ns) * 1e-9;
        const double fps = static_cast<double>(app->fps_frames) / elapsed;
        app->fps_frames = 0u;
        app->fps_last_ns = now_ns;
#if !defined(_WIN32) && !defined(__APPLE__)
        if (!app->headless && app->x_display && app->x_window) {
            char title_buf[320];
            std::snprintf(title_buf, sizeof(title_buf), "%s  |  %.1f fps", app->base_title.c_str(), fps);
            XStoreName(app->x_display, app->x_window, title_buf);
        }
#else
        (void)fps;
#endif
    }

    return app->running;
}

DONG_APPCORE_API float dong_app_get_delta_time(dong_app_t* app) {
    return app ? app->delta_time : 0.016f;
}

DONG_APPCORE_API int dong_app_begin_frame(dong_app_t* app) {
    return (app && app->running) ? 1 : 0;
}

DONG_APPCORE_API void dong_app_present(dong_app_t* app) {
    if (!app) return;

    if (app->main_view && !app->minimized) {
        if (dong_view_v2_poll_live_reload(app->main_view) != DONG_FALSE) {
            if (app->main_script) {
                dong_script_v2_destroy(app->main_script);
                app->main_script = dong_script_v2_create(app->main_view, "main");
                if (app->main_script) {
                    (void)dong_script_v2_load_scripts_from_view(app->main_script, app->main_view);
                }
            }
            app->main_rendered_once = false;
        }
        (void)dong_view_v2_tick(app->main_view, static_cast<double>(app->delta_time));
        if (app->main_script) {
            (void)dong_script_v2_tick_view(app->main_script, app->main_view, app->delta_time * 1000.0f);
        }
        const bool was_dirty = !app->main_rendered_once || dong_view_v2_is_dirty(app->main_view);
        const bool force = dong::appcore_v2::consumeForceRedraw(app);
        if ((was_dirty || force) && renderMainViewIfNeeded(app)) {
            if (!app->headless && app->vk_ops && app->vk_ops->hasSwapchain()) {
                if (app->vk_ops->presentTexture(app->main_target)) {
                    app->presented_this_frame = true;
                }
            } else {
                app->presented_this_frame = true;
            }
        }
    }

    if (!app->env_frame_dumped) {
        const char* dump_path = std::getenv("DONG_DUMP_FRAME");
        if (dump_path && dump_path[0]) {
            if (dong_app_dump_frame(app, dump_path)) {
                app->env_frame_dumped = true;
            }
        }
    }

    ++app->total_frames;
    if (app->auto_quit_frames > 0u && app->total_frames >= app->auto_quit_frames) {
        app->running = 0;
    }
}

DONG_APPCORE_API int dong_app_dump_frame(dong_app_t* app, const char* path) {
    if (!app || !app->ctx || !path || !path[0]) return 0;

    DongRenderTargetV2 target = DONG_INVALID_RENDER_TARGET_V2;
    if (app->main_view) {
        if (!renderMainViewIfNeeded(app)) return 0;
        target = app->main_target;
    } else {
        target = app->last_presented_target;
    }
    if (target == DONG_INVALID_RENDER_TARGET_V2) return 0;

    const DongResult r = endsWithPng(path)
                             ? dong_render_ctx_v2_save_png(app->ctx, target, path)
                             : dong_render_ctx_v2_save_bmp(app->ctx, target, path);
    return (r == DONG_RESULT_OK) ? 1 : 0;
}

DONG_APPCORE_API void dong_app_get_size(dong_app_t* app, uint32_t* out_width, uint32_t* out_height) {
    if (out_width) *out_width = app ? app->width : 0u;
    if (out_height) *out_height = app ? app->height : 0u;
}

DONG_APPCORE_API void dong_app_get_mouse_position(dong_app_t* app, int32_t* out_x, int32_t* out_y) {
    if (out_x) *out_x = app ? app->mouse_x : 0;
    if (out_y) *out_y = app ? app->mouse_y : 0;
}

DONG_APPCORE_API DongRenderContextV2* dong_app_get_render_context(dong_app_t* app) {
    return app ? app->ctx : nullptr;
}

DONG_APPCORE_API DongView* dong_app_get_view(dong_app_t* app) {
    if (!app) return nullptr;
    if (!app->main_view && app->enable_dong) {
        (void)ensureMainView(app);
    }
    return app->main_view;
}

DONG_APPCORE_API DongScriptEngineV2* dong_app_get_script_engine(dong_app_t* app) {
    return app ? app->main_script : nullptr;
}

DONG_APPCORE_API dong_renderer_t* dong_app_get_renderer(dong_app_t* app) {
    (void)app;
    return nullptr;
}

DONG_APPCORE_API void* dong_app_get_gpu_device(dong_app_t* app) {
    return app ? static_cast<void*>(app->vk_ops) : nullptr;
}

DONG_APPCORE_API void* dong_app_get_window(dong_app_t* app) {
    if (!app || app->headless) return nullptr;
#if defined(_WIN32)
    return static_cast<void*>(app->hwnd);
#elif !defined(__APPLE__)
    return reinterpret_cast<void*>(static_cast<uintptr_t>(app->x_window));
#else
    return nullptr;
#endif
}

DONG_APPCORE_API void* dong_app_get_gpu_surface(dong_app_t* app) {
    (void)app;
    return nullptr;
}

DONG_APPCORE_API void* dong_app_get_gpu_queue(dong_app_t* app) {
    (void)app;
    return nullptr;
}

DONG_APPCORE_API uint32_t dong_app_get_gpu_surface_format(dong_app_t* app) {
    (void)app;
    return 0u;
}

DONG_APPCORE_API void* dong_app_get_dong_engine(dong_app_t* app) {
    return static_cast<void*>(dong_app_get_view(app));
}

DONG_APPCORE_API int dong_app_is_hdr_enabled(dong_app_t* app) {
    (void)app;
    return 0;
}

DONG_APPCORE_API float dong_app_get_hdr_max_luminance(dong_app_t* app) {
    (void)app;
    return 0.0f;
}

DONG_APPCORE_API int dong_app_load_html(dong_app_t* app, const char* html) {
    if (!app || !html) return 0;
    if (!ensureMainView(app)) return 0;
    if (app->main_script) {
        dong_script_v2_destroy(app->main_script);
        app->main_script = nullptr;
    }
    DongStringView sv{html, std::strlen(html)};
    if (dong_view_v2_load_html(app->main_view, sv) != DONG_RESULT_OK) {
        return 0;
    }
    app->main_script = dong_script_v2_create(app->main_view, "main");
    if (app->main_script) {
        (void)dong_script_v2_load_scripts_from_view(app->main_script, app->main_view);
    }
    app->main_rendered_once = false;
    return 1;
}

DONG_APPCORE_API int dong_app_load_html_file(dong_app_t* app, const char* path) {
    if (!app || !path || !path[0]) return 0;
    if (!ensureMainView(app)) return 0;

    std::string dir;
    extractDirFromPath(path, dir);
    if (!dir.empty()) {
        DongStringView root_sv{dir.c_str(), dir.size()};
        (void)dong_view_v2_set_resource_root(app->main_view, root_sv);
    }

    std::string html;
    if (!readWholeFile(path, html)) {
        std::fprintf(stderr, "[DongApp/v2] Failed to open HTML file: %s\n", path);
        return 0;
    }
    if (!dong_app_load_html(app, html.c_str())) {
        return 0;
    }
    if (envFlagTrue("DONG_LIVE_RELOAD") && app->main_view) {
        DongStringView psv{path, std::strlen(path)};
        (void)dong_view_v2_enable_live_reload(app->main_view, psv);
    }
    return 1;
}

DONG_APPCORE_API void dong_app_enable_text_input(dong_app_t* app, int enable) {
    if (app) app->text_input_enabled = enable ? 1 : 0;
}

DONG_APPCORE_API void dong_app_set_event_callback(dong_app_t* app,
                                                  dong_app_event_callback_t callback,
                                                  void* user_data) {
    if (!app) return;
    app->event_callback = callback;
    app->event_callback_user_data = user_data;
}

} // extern "C"
