// DongApp v2 Implementation - Native Win32 / X11 / macOS window + headless fallback + VulkanOpsV2.
// Zero SDL3, zero QuickJS, zero exceptions, zero RTTI.

#include "appcore_internal.h"
#include "dong_app.h"
#include "dong_platform.h"
#include "dong_render_v2.h"
#include "dong_script_v2.h"
#include "dong_view_v2.h"
#if defined(DONG_ENABLE_VULKAN)
#include "dong_gpu_vk_ops_v2.hpp"
#endif

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#if DONG_APPCORE_HAS_WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <windowsx.h>
#include <imm.h>
#elif DONG_APPCORE_HAS_X11
#include <locale.h>
#include <sys/select.h>
#include <time.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xresource.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#if defined(__linux__)
#include <errno.h>
#include <fcntl.h>
#include <linux/joystick.h>
#include <unistd.h>
#endif
#else
#include <time.h>
#endif

#if defined(DONG_ENABLE_VULKAN)
using dong::gpu_backend::v2::VulkanOpsV2;
#endif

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

uint64_t monotonicNowNs() noexcept {
#if DONG_APPCORE_HAS_WIN32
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

#if !DONG_APPCORE_HAS_WIN32 && !DONG_APPCORE_HAS_MACOS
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

DongClipboard* fallbackClipboard() noexcept {
    static const DongClipboardVTable kVtable = {
        &fallbackClipboardGetText,
        &fallbackClipboardSetText,
        &fallbackClipboardHasText,
    };
    static DongClipboard s_cb = {&kVtable, nullptr};
    return &s_cb;
}
#endif

#if DONG_APPCORE_HAS_WIN32
constexpr UINT_PTR kLiveResizeTimerId = 1u;
constexpr uint64_t kXInputProbeIntervalNs = 1000000000ULL;

struct DongXInputGamepad {
    WORD wButtons;
    BYTE bLeftTrigger;
    BYTE bRightTrigger;
    SHORT sThumbLX;
    SHORT sThumbLY;
    SHORT sThumbRX;
    SHORT sThumbRY;
};

struct DongXInputState {
    DWORD dwPacketNumber;
    DongXInputGamepad Gamepad;
};

struct Win32ImmApi {
    using GetContextFn = HIMC(WINAPI*)(HWND);
    using ReleaseContextFn = BOOL(WINAPI*)(HWND, HIMC);
    using GetCompStrWFn = LONG(WINAPI*)(HIMC, DWORD, LPVOID, DWORD);
    using SetCompWinFn = BOOL(WINAPI*)(HIMC, LPCOMPOSITIONFORM);
    using SetCandWinFn = BOOL(WINAPI*)(HIMC, LPCANDIDATEFORM);

    bool attempted = false;
    HMODULE dll = nullptr;
    GetContextFn get_context = nullptr;
    ReleaseContextFn release_context = nullptr;
    GetCompStrWFn get_comp_str_w = nullptr;
    SetCompWinFn set_comp_win = nullptr;
    SetCandWinFn set_cand_win = nullptr;

    void ensureLoaded() noexcept {
        if (attempted) return;
        attempted = true;
        dll = LoadLibraryW(L"imm32.dll");
        if (!dll) return;
        get_context = reinterpret_cast<GetContextFn>(
            reinterpret_cast<void*>(GetProcAddress(dll, "ImmGetContext")));
        release_context = reinterpret_cast<ReleaseContextFn>(
            reinterpret_cast<void*>(GetProcAddress(dll, "ImmReleaseContext")));
        get_comp_str_w = reinterpret_cast<GetCompStrWFn>(
            reinterpret_cast<void*>(GetProcAddress(dll, "ImmGetCompositionStringW")));
        set_comp_win = reinterpret_cast<SetCompWinFn>(
            reinterpret_cast<void*>(GetProcAddress(dll, "ImmSetCompositionWindow")));
        set_cand_win = reinterpret_cast<SetCandWinFn>(
            reinterpret_cast<void*>(GetProcAddress(dll, "ImmSetCandidateWindow")));
    }

    bool ready() const noexcept {
        return get_context && release_context && get_comp_str_w;
    }
};

Win32ImmApi& getImmApi() noexcept {
    static Win32ImmApi s_imm;
    s_imm.ensureLoaded();
    return s_imm;
}

struct Win32XInputApi {
    using GetStateFn = DWORD(WINAPI*)(DWORD, DongXInputState*);

    bool attempted = false;
    HMODULE dll = nullptr;
    GetStateFn get_state = nullptr;

    void ensureLoaded() noexcept {
        if (attempted) return;
        attempted = true;
        static const wchar_t* const kDlls[] = {
            L"xinput1_4.dll",
            L"xinput9_1_0.dll",
            L"xinput1_3.dll",
        };
        for (const wchar_t* name : kDlls) {
            dll = LoadLibraryW(name);
            if (!dll) continue;
            get_state = reinterpret_cast<GetStateFn>(
                reinterpret_cast<void*>(GetProcAddress(dll, "XInputGetState")));
            if (get_state) return;
        }
    }
};

Win32XInputApi& getXInputApi() noexcept {
    static Win32XInputApi s_xi;
    s_xi.ensureLoaded();
    return s_xi;
}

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

UINT queryWin32DpiForWindow(HWND hwnd) noexcept {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32 && hwnd) {
        using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
        auto fn = reinterpret_cast<GetDpiForWindowFn>(
            reinterpret_cast<void*>(GetProcAddress(user32, "GetDpiForWindow")));
        if (fn) {
            const UINT dpi = fn(hwnd);
            if (dpi > 0u) return dpi;
        }
    }
    return 96u;
}

UINT queryWin32SystemDpi() noexcept {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        using GetDpiForSystemFn = UINT(WINAPI*)();
        auto fn = reinterpret_cast<GetDpiForSystemFn>(
            reinterpret_cast<void*>(GetProcAddress(user32, "GetDpiForSystem")));
        if (fn) {
            const UINT dpi = fn();
            if (dpi > 0u) return dpi;
        }
    }
    return 96u;
}

void adjustWin32WindowRectForDpi(RECT* rc, DWORD style, UINT dpi) noexcept {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        using AdjustFn = BOOL(WINAPI*)(LPRECT, DWORD, BOOL, DWORD, UINT);
        auto fn = reinterpret_cast<AdjustFn>(
            reinterpret_cast<void*>(GetProcAddress(user32, "AdjustWindowRectExForDpi")));
        if (fn && fn(rc, style, FALSE, 0u, dpi)) {
            return;
        }
    }
    AdjustWindowRect(rc, style, FALSE);
}

std::wstring utf8ToWide(const std::string& utf8) {
    if (utf8.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), n);
    return out;
}

std::string wideToUtf8(const wchar_t* wstr, int wlen) {
    if (!wstr || wlen <= 0) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, wstr, wlen, nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wstr, wlen, out.data(), n, nullptr, nullptr);
    return out;
}

int32_t utf16OffsetToCodepointOffset(const wchar_t* wstr, int wlen, int utf16_pos) noexcept {
    if (!wstr || wlen <= 0 || utf16_pos <= 0) return 0;
    const int clamped = std::min(utf16_pos, wlen);
    int32_t cps = 0;
    for (int i = 0; i < clamped; ++i) {
        const uint16_t u = static_cast<uint16_t>(wstr[i]);
        if (u >= 0xDC00u && u <= 0xDFFFu && i > 0) {
            const uint16_t prev = static_cast<uint16_t>(wstr[i - 1]);
            if (prev >= 0xD800u && prev <= 0xDBFFu) {
                continue;
            }
        }
        ++cps;
    }
    return cps;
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

std::wstring readImmCompStringW(HIMC himc, DWORD index) {
    Win32ImmApi& imm = getImmApi();
    if (!imm.ready() || !himc) return {};
    const LONG bytes = imm.get_comp_str_w(himc, index, nullptr, 0u);
    if (bytes <= 0) return {};
    std::wstring out(static_cast<size_t>(bytes) / sizeof(wchar_t), L'\0');
    const LONG got = imm.get_comp_str_w(himc, index, out.data(), static_cast<DWORD>(bytes));
    if (got <= 0) return {};
    out.resize(static_cast<size_t>(got) / sizeof(wchar_t));
    return out;
}

void readImmTargetClause(HIMC himc, const std::wstring& comp, int32_t& out_cursor_cp, int32_t& out_sel_cp) noexcept {
    Win32ImmApi& imm = getImmApi();
    LONG cursor_u16 = 0;
    if (imm.ready() && himc) {
        const LONG raw_cur = imm.get_comp_str_w(himc, GCS_CURSORPOS, nullptr, 0u);
        if (raw_cur > 0) cursor_u16 = raw_cur;
    }
    const int wlen = static_cast<int>(comp.size());
    out_cursor_cp = utf16OffsetToCodepointOffset(comp.data(), wlen, static_cast<int>(cursor_u16));
    out_sel_cp = 0;

    if (!imm.ready() || !himc || comp.empty()) return;
    const LONG attr_bytes = imm.get_comp_str_w(himc, GCS_COMPATTR, nullptr, 0u);
    if (attr_bytes <= 0) return;
    std::vector<uint8_t> attrs(static_cast<size_t>(attr_bytes));
    const LONG got = imm.get_comp_str_w(himc, GCS_COMPATTR, attrs.data(), static_cast<DWORD>(attr_bytes));
    if (got <= 0) return;
    const int n = std::min(static_cast<int>(got), wlen);
    int start = -1;
    int end = -1;
    for (int i = 0; i < n; ++i) {
        if (attrs[static_cast<size_t>(i)] == ATTR_TARGET_CONVERTED ||
            attrs[static_cast<size_t>(i)] == ATTR_TARGET_NOTCONVERTED) {
            if (start < 0) start = i;
            end = i + 1;
        } else if (start >= 0) {
            break;
        }
    }
    if (start >= 0 && end > start) {
        out_cursor_cp = utf16OffsetToCodepointOffset(comp.data(), wlen, start);
        const int32_t end_cp = utf16OffsetToCodepointOffset(comp.data(), wlen, end);
        out_sel_cp = std::max<int32_t>(0, end_cp - out_cursor_cp);
    }
}
#elif DONG_APPCORE_HAS_X11
float queryX11DpiScale(Display* dpy) noexcept {
    if (!dpy) return 1.0f;
    char* rms = XResourceManagerString(dpy);
    if (!rms) return 1.0f;
    XrmInitialize();
    XrmDatabase db = XrmGetStringDatabase(rms);
    if (!db) return 1.0f;
    char* type = nullptr;
    XrmValue val{};
    float dpi = 96.0f;
    if (XrmGetResource(db, "Xft.dpi", "Xft.Dpi", &type, &val) && val.addr) {
        char* end = nullptr;
        const double parsed = std::strtod(val.addr, &end);
        if (end && end != val.addr && parsed >= 48.0 && parsed <= 768.0) {
            dpi = static_cast<float>(parsed);
        }
    }
    XrmDestroyDatabase(db);
    return dong::appcore_v2::clampDpiScale(dpi / 96.0f);
}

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

bool isValidUtf8TextInput(const char* buf, int len) noexcept {
    if (!buf || len <= 0) return false;
    const unsigned char c0 = static_cast<unsigned char>(buf[0]);
    return c0 >= 0x20u && c0 != 0x7Fu;
}
#endif

} // namespace

struct dong_app_t {
    uint32_t width = 800u;          // logical CSS pixels
    uint32_t height = 600u;         // logical CSS pixels
    uint32_t physical_width = 800u; // physical framebuffer/swapchain pixels
    uint32_t physical_height = 600u;
    float dpi_scale = 1.0f;
    int enable_dong = 0;
    int vsync = 0;
    int resizable = 1;
    int fullscreen = 0;
    int headless = 0;
    int running = 1;
    int text_input_enabled = 1;

    std::string base_title;

    DongRenderContextV2* ctx = nullptr;
    const DongGpuSurfaceOpsV2* surface_ops = nullptr;
#if defined(DONG_ENABLE_VULKAN)
    VulkanOpsV2* vk_ops = nullptr;
#else
    void* vk_ops = nullptr;
#endif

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
    dong::appcore_v2::ImeCaretProviderFn ime_caret_provider = nullptr;
    void* ime_caret_user_data = nullptr;

    dong_app_tick_fn active_tick = nullptr;
    void* active_tick_user_data = nullptr;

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
    bool pending_resize = false;
    uint32_t pending_phys_w = 0u;
    uint32_t pending_phys_h = 0u;
    uint8_t held_mouse_mask = 0u;
    std::vector<uint32_t> held_keys;

#if DONG_APPCORE_HAS_WIN32
    HINSTANCE hinstance = nullptr;
    HWND hwnd = nullptr;
    uint16_t high_surrogate = 0u;
    bool in_sizemove = false;
    bool in_modal_timer_tick = false;
    bool ime_composing = false;
    DWORD saved_style = 0u;
    WINDOWPLACEMENT saved_placement{};
    uint16_t xinput_prev_buttons[4]{};
    bool xinput_connected[4]{};
    uint64_t xinput_next_probe_ns[4]{};
#elif DONG_APPCORE_HAS_X11
    Display* x_display = nullptr;
    Window x_window = 0ul;
    XIM x_im = nullptr;
    XIC x_ic = nullptr;
    Atom wm_delete_window = 0ul;
    Atom atom_net_wm_state = 0ul;
    Atom atom_net_wm_state_fullscreen = 0ul;
    Atom atom_clipboard = 0ul;
    Atom atom_targets = 0ul;
    Atom atom_utf8_string = 0ul;
    Atom atom_text = 0ul;
    Atom atom_dong_clip_prop = 0ul;
    std::string clip_owned_text;
    DongClipboard x11_clipboard{};
#if defined(__linux__)
    int js_fds[4]{-1, -1, -1, -1};
    uint8_t js_dpad_mask[4]{};
    uint64_t js_next_probe_ns = 0u;
#endif
#elif DONG_APPCORE_HAS_MACOS
    dong::appcore_v2::MacOsWindowState* macos = nullptr;
#endif
};

namespace dong::appcore_v2 {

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

void getPhysicalSize(const dong_app_t* app, uint32_t* out_w, uint32_t* out_h) noexcept {
    if (out_w) *out_w = app ? app->physical_width : 0u;
    if (out_h) *out_h = app ? app->physical_height : 0u;
}

void setImeCaretProvider(dong_app_t* app, ImeCaretProviderFn fn, void* user_data) noexcept {
    if (!app) return;
    app->ime_caret_provider = fn;
    app->ime_caret_user_data = user_data;
}

bool queryImeCaretRect(dong_app_t* app, float* out_x, float* out_y, float* out_w, float* out_h) noexcept {
    if (!app) return false;
    if (app->ime_caret_provider &&
        app->ime_caret_provider(app->ime_caret_user_data, out_x, out_y, out_w, out_h)) {
        return true;
    }
    if (app->main_view &&
        dong_view_v2_get_ime_caret_rect(app->main_view, out_x, out_y, out_w, out_h) == DONG_RESULT_OK) {
        return true;
    }
    return false;
}

} // namespace dong::appcore_v2

namespace {

void closeNativeWindow(dong_app_t* app) {
    if (!app) return;
    if (app->surface_ops && app->surface_ops->detach_surface) {
        app->surface_ops->detach_surface(app->surface_ops->user_data);
    }
#if defined(DONG_ENABLE_VULKAN)
    else if (app->vk_ops) {
        app->vk_ops->detachSwapchain();
    }
#endif
#if DONG_APPCORE_HAS_WIN32
    if (app->hwnd) {
        if (app->in_sizemove) {
            KillTimer(app->hwnd, kLiveResizeTimerId);
            app->in_sizemove = false;
        }
        DestroyWindow(app->hwnd);
        app->hwnd = nullptr;
    }
#elif DONG_APPCORE_HAS_X11
#if defined(__linux__)
    for (int& fd : app->js_fds) {
        if (fd >= 0) {
            close(fd);
            fd = -1;
        }
    }
#endif
    if (DongPlatform* plat = dong_platform_get()) {
        if (dong_platform_get_clipboard(plat) == &app->x11_clipboard) {
            dong_platform_set_clipboard(plat, nullptr);
        }
    }
    app->x11_clipboard.user_data = nullptr;
    if (app->x_ic) {
        XDestroyIC(app->x_ic);
        app->x_ic = nullptr;
    }
    if (app->x_im) {
        XCloseIM(app->x_im);
        app->x_im = nullptr;
    }
    if (app->x_display) {
        if (app->x_window) {
            XDestroyWindow(app->x_display, app->x_window);
            app->x_window = 0ul;
        }
        XCloseDisplay(app->x_display);
        app->x_display = nullptr;
    }
#elif DONG_APPCORE_HAS_MACOS
    if (app->macos) {
        dong::appcore_v2::macosDestroyWindow(app->macos);
        app->macos = nullptr;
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
        case DONG_APP_EVENT_TEXT_EDITING:
            if (ev.text_editing.text && ev.text_editing.text[0]) {
                DongStringView sv{ev.text_editing.text, std::strlen(ev.text_editing.text)};
                (void)dong_view_v2_set_text_composition(
                    app->main_view, sv, ev.text_editing.cursor, ev.text_editing.selection_length);
            } else {
                (void)dong_view_v2_clear_text_composition(app->main_view);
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
        if (ev.type == DONG_APP_EVENT_TEXT_EDITING) {
            // Also mirror into main_view if caller didn't create a Scene3D caret provider.
            if (app->main_view && !app->ime_caret_provider) {
                forwardEventToMainView(app, ev);
            }
        }
    } else {
        if (ev.type == DONG_APP_EVENT_KEY && ev.key.pressed && ev.key.key_code == DONG_APP_KEY_ESCAPE) {
            app->running = 0;
            return;
        }
        forwardEventToMainView(app, ev);
    }
}

void emitEmptyTextEditing(dong_app_t* app) {
    if (!app) return;
    dong_app_event_t ev{};
    ev.type = DONG_APP_EVENT_TEXT_EDITING;
    ev.text_editing.text = "";
    ev.text_editing.cursor = 0;
    ev.text_editing.selection_length = 0;
    dispatchAppEvent(app, ev);
}

#if DONG_APPCORE_HAS_WIN32 || (DONG_APPCORE_HAS_X11 && defined(__linux__))
void emitGamepadButtonAndDpad(dong_app_t* app, int32_t pad_id, int button, bool pressed, uint32_t dpad_key) {
    dong_app_event_t gev{};
    gev.type = DONG_APP_EVENT_GAMEPAD_BUTTON;
    gev.gamepad_button.gamepad_id = pad_id;
    gev.gamepad_button.button = button;
    gev.gamepad_button.pressed = pressed ? 1 : 0;
    dispatchAppEvent(app, gev);

    if (dpad_key != 0u) {
        dong_app_event_t kev{};
        kev.type = DONG_APP_EVENT_KEY;
        kev.key.key_code = dpad_key;
        kev.key.pressed = pressed ? 1 : 0;
        kev.key.repeat = 0;
        dispatchAppEvent(app, kev);
    }
}
#endif

#if DONG_APPCORE_HAS_WIN32 || DONG_APPCORE_HAS_X11
void flushPendingResize(dong_app_t* app) {
    if (!app || !app->pending_resize) return;
    app->pending_resize = false;
    const uint32_t pw = app->pending_phys_w;
    const uint32_t ph = app->pending_phys_h;
    if (pw == 0u || ph == 0u) return;

    const bool phys_changed = (pw != app->physical_width || ph != app->physical_height);
    app->physical_width = pw;
    app->physical_height = ph;

    if (phys_changed && app->surface_ops && app->surface_ops->has_surface &&
        app->surface_ops->has_surface(app->surface_ops->user_data) && app->surface_ops->resize_surface) {
        (void)app->surface_ops->resize_surface(app->surface_ops->user_data, pw, ph, app->dpi_scale);
    }
#if defined(DONG_ENABLE_VULKAN)
    else if (phys_changed && app->vk_ops && app->vk_ops->hasSwapchain()) {
        (void)app->vk_ops->resizeSwapchain(pw, ph);
    }
#endif

    const uint32_t lw = dong::appcore_v2::toLogicalDim(pw, app->dpi_scale);
    const uint32_t lh = dong::appcore_v2::toLogicalDim(ph, app->dpi_scale);
    const bool logical_changed = (lw != app->width || lh != app->height);

    if (phys_changed || logical_changed) {
        app->force_redraw = true;
        dong_app_event_t ev{};
        ev.type = DONG_APP_EVENT_WINDOW_RESIZED;
        ev.window_resized.width = lw;
        ev.window_resized.height = lh;
        dispatchAppEvent(app, ev);
    }
}
#endif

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

#if DONG_APPCORE_HAS_WIN32 || DONG_APPCORE_HAS_X11 || DONG_APPCORE_HAS_MACOS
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
#endif

void pollGamepads(dong_app_t* app) {
    if (!app || app->headless) return;
#if DONG_APPCORE_HAS_WIN32
    Win32XInputApi& xi = getXInputApi();
    if (!xi.get_state) return;
    const uint64_t now = monotonicNowNs();
    for (DWORD user = 0u; user < 4u; ++user) {
        if (!app->xinput_connected[user] && now < app->xinput_next_probe_ns[user]) {
            continue;
        }
        DongXInputState st{};
        if (xi.get_state(user, &st) != ERROR_SUCCESS) {
            if (app->xinput_connected[user]) {
                app->xinput_connected[user] = false;
                app->xinput_prev_buttons[user] = 0u;
            }
            app->xinput_next_probe_ns[user] = now + kXInputProbeIntervalNs;
            continue;
        }
        app->xinput_connected[user] = true;
        const uint16_t cur = st.Gamepad.wButtons;
        const uint16_t prev = app->xinput_prev_buttons[user];
        const uint16_t diff = static_cast<uint16_t>(cur ^ prev);
        if (diff == 0u) continue;
        app->xinput_prev_buttons[user] = cur;
        for (int bit = 0; bit < 16; ++bit) {
            const uint16_t mask = static_cast<uint16_t>(1u << bit);
            if (!(diff & mask)) continue;
            uint32_t dpad_key = 0u;
            if (bit == 0) dpad_key = DONG_APP_KEY_UP;
            else if (bit == 1) dpad_key = DONG_APP_KEY_DOWN;
            else if (bit == 2) dpad_key = DONG_APP_KEY_LEFT;
            else if (bit == 3) dpad_key = DONG_APP_KEY_RIGHT;
            emitGamepadButtonAndDpad(app, static_cast<int32_t>(user), bit, (cur & mask) != 0u, dpad_key);
        }
    }
#elif DONG_APPCORE_HAS_X11 && defined(__linux__)
    const uint64_t now = monotonicNowNs();
    if (now >= app->js_next_probe_ns) {
        app->js_next_probe_ns = now + 2000000000ULL;
        char path[32];
        for (int i = 0; i < 4; ++i) {
            if (app->js_fds[i] >= 0) continue;
            std::snprintf(path, sizeof(path), "/dev/input/js%d", i);
            const int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
            if (fd >= 0) {
                app->js_fds[i] = fd;
                app->js_dpad_mask[i] = 0u;
            }
        }
    }
    for (int i = 0; i < 4; ++i) {
        const int fd = app->js_fds[i];
        if (fd < 0) continue;
        struct js_event ev{};
        for (;;) {
            const ssize_t n = read(fd, &ev, sizeof(ev));
            if (n == static_cast<ssize_t>(sizeof(ev))) {
                const bool is_init = (ev.type & JS_EVENT_INIT) != 0;
                const uint8_t kind = static_cast<uint8_t>(ev.type & ~JS_EVENT_INIT);
                if (kind == JS_EVENT_BUTTON && !is_init) {
                    emitGamepadButtonAndDpad(app, i, static_cast<int>(ev.number), ev.value != 0, 0u);
                } else if (kind == JS_EVENT_AXIS && (ev.number == 6 || ev.number == 7)) {
                    const uint8_t prev = app->js_dpad_mask[i];
                    uint8_t next = prev;
                    constexpr int16_t kDeadzone = 16000;
                    if (ev.number == 6) {
                        next = static_cast<uint8_t>(next & ~(0x04u | 0x08u));
                        if (ev.value < -kDeadzone) next |= 0x04u;
                        else if (ev.value > kDeadzone) next |= 0x08u;
                    } else {
                        next = static_cast<uint8_t>(next & ~(0x01u | 0x02u));
                        if (ev.value < -kDeadzone) next |= 0x01u;
                        else if (ev.value > kDeadzone) next |= 0x02u;
                    }
                    app->js_dpad_mask[i] = next;
                    if (!is_init && next != prev) {
                        const uint8_t diff = static_cast<uint8_t>(next ^ prev);
                        if (diff & 0x01u) emitGamepadButtonAndDpad(app, i, 0, (next & 0x01u) != 0u, DONG_APP_KEY_UP);
                        if (diff & 0x02u) emitGamepadButtonAndDpad(app, i, 1, (next & 0x02u) != 0u, DONG_APP_KEY_DOWN);
                        if (diff & 0x04u) emitGamepadButtonAndDpad(app, i, 2, (next & 0x04u) != 0u, DONG_APP_KEY_LEFT);
                        if (diff & 0x08u) emitGamepadButtonAndDpad(app, i, 3, (next & 0x08u) != 0u, DONG_APP_KEY_RIGHT);
                    }
                }
            } else {
                if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
                    close(fd);
                    app->js_fds[i] = -1;
                    app->js_dpad_mask[i] = 0u;
                }
                break;
            }
        }
    }
#endif
}

#if DONG_APPCORE_HAS_WIN32
void positionWin32ImeWindows(dong_app_t* app, HWND hwnd) noexcept {
    Win32ImmApi& imm = getImmApi();
    if (!app || !hwnd || !imm.ready()) return;
    float cx = 0.0f, cy = 0.0f, cw = 2.0f, ch = 16.0f;
    if (!dong::appcore_v2::queryImeCaretRect(app, &cx, &cy, &cw, &ch)) return;
    HIMC himc = imm.get_context(hwnd);
    if (!himc) return;

    const int32_t px = dong::appcore_v2::toPhysicalCoord(static_cast<int32_t>(std::lround(cx)), app->dpi_scale);
    const int32_t py = dong::appcore_v2::toPhysicalCoord(static_cast<int32_t>(std::lround(cy)), app->dpi_scale);
    const int32_t pw = std::max<int32_t>(1, dong::appcore_v2::toPhysicalCoord(static_cast<int32_t>(std::lround(cw)), app->dpi_scale));
    const int32_t ph = std::max<int32_t>(1, dong::appcore_v2::toPhysicalCoord(static_cast<int32_t>(std::lround(ch)), app->dpi_scale));

    if (imm.set_comp_win) {
        COMPOSITIONFORM cf{};
        cf.dwStyle = CFS_POINT;
        cf.ptCurrentPos = {px, py};
        (void)imm.set_comp_win(himc, &cf);
    }
    if (imm.set_cand_win) {
        CANDIDATEFORM cand{};
        cand.dwIndex = 0u;
        cand.dwStyle = CFS_EXCLUDE;
        cand.ptCurrentPos = {px, py + ph};
        cand.rcArea = {px, py, px + pw, py + ph};
        if (!imm.set_cand_win(himc, &cand)) {
            cand.dwStyle = CFS_CANDIDATEPOS;
            (void)imm.set_cand_win(himc, &cand);
        }
    }
    (void)imm.release_context(hwnd, himc);
}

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
        case WM_ENTERSIZEMOVE:
            app->in_sizemove = true;
            SetTimer(hwnd, kLiveResizeTimerId, 16u, nullptr);
            return 0;
        case WM_EXITSIZEMOVE:
            app->in_sizemove = false;
            KillTimer(hwnd, kLiveResizeTimerId);
            flushPendingResize(app);
            return 0;
        case WM_TIMER:
            if (wp == kLiveResizeTimerId && app->in_sizemove && !app->in_modal_timer_tick) {
                app->in_modal_timer_tick = true;
                flushPendingResize(app);
                const uint64_t now_ns = monotonicNowNs();
                if (app->last_frame_ns > 0u && now_ns >= app->last_frame_ns) {
                    const double sec = static_cast<double>(now_ns - app->last_frame_ns) * 1e-9;
                    app->delta_time = static_cast<float>(std::clamp(sec, 0.0, 0.25));
                }
                app->last_frame_ns = now_ns;
                if (app->active_tick) {
                    app->active_tick(app, app->delta_time, app->active_tick_user_data);
                    dong_app_present(app);
                } else if (app->main_view) {
                    app->force_redraw = true;
                    dong_app_present(app);
                }
                app->in_modal_timer_tick = false;
            }
            return 0;
        case WM_DPICHANGED: {
            const UINT new_dpi = (HIWORD(wp) > 0u) ? HIWORD(wp) : LOWORD(wp);
            app->dpi_scale = dong::appcore_v2::clampDpiScale(static_cast<float>(new_dpi) / 96.0f);
            if (lp != 0) {
                const auto* suggested = reinterpret_cast<const RECT*>(lp);
                SetWindowPos(hwnd, nullptr,
                             suggested->left, suggested->top,
                             suggested->right - suggested->left,
                             suggested->bottom - suggested->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            }
            RECT rc{};
            if (GetClientRect(hwnd, &rc) && rc.right > rc.left && rc.bottom > rc.top) {
                app->pending_phys_w = static_cast<uint32_t>(rc.right - rc.left);
                app->pending_phys_h = static_cast<uint32_t>(rc.bottom - rc.top);
                app->pending_resize = true;
                app->force_redraw = true;
            }
            return 0;
        }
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
            if (nw != app->physical_width || nh != app->physical_height || app->pending_resize) {
                app->pending_phys_w = nw;
                app->pending_phys_h = nh;
                app->pending_resize = true;
                app->force_redraw = true;
            }
            return 0;
        }
        case WM_KILLFOCUS:
            app->high_surrogate = 0u;
            if (app->ime_composing) {
                app->ime_composing = false;
                emitEmptyTextEditing(app);
            }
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
            ev.mouse_move.x = dong::appcore_v2::toLogicalCoord(GET_X_LPARAM(lp), app->dpi_scale);
            ev.mouse_move.y = dong::appcore_v2::toLogicalCoord(GET_Y_LPARAM(lp), app->dpi_scale);
            dispatchAppEvent(app, ev);
            return 0;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
        case WM_MBUTTONDOWN:
        case WM_MBUTTONUP:
        case WM_RBUTTONDOWN:
        case WM_RBUTTONUP: {
            ev.type = DONG_APP_EVENT_MOUSE_BUTTON;
            ev.mouse_button.x = dong::appcore_v2::toLogicalCoord(GET_X_LPARAM(lp), app->dpi_scale);
            ev.mouse_button.y = dong::appcore_v2::toLogicalCoord(GET_Y_LPARAM(lp), app->dpi_scale);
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
            ev.mouse_wheel.x = dong::appcore_v2::toLogicalCoord(pt.x, app->dpi_scale);
            ev.mouse_wheel.y = dong::appcore_v2::toLogicalCoord(pt.y, app->dpi_scale);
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
        case WM_IME_SETCONTEXT:
            // Dong renders inline composition text itself; suppress duplicate OS composition UI.
            lp &= ~static_cast<LPARAM>(ISC_SHOWUICOMPOSITIONWINDOW);
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_IME_STARTCOMPOSITION:
            if (app->text_input_enabled) {
                app->ime_composing = true;
                positionWin32ImeWindows(app, hwnd);
            }
            return 0;
        case WM_IME_COMPOSITION: {
            if (!app->text_input_enabled) {
                return DefWindowProcW(hwnd, msg, wp, lp);
            }
            Win32ImmApi& imm = getImmApi();
            if (!imm.ready()) {
                return DefWindowProcW(hwnd, msg, wp, lp);
            }
            HIMC himc = imm.get_context(hwnd);
            if (!himc) {
                return 0;
            }
            bool handled_result = false;
            if ((lp & GCS_RESULTSTR) != 0) {
                const std::wstring res_w = readImmCompStringW(himc, GCS_RESULTSTR);
                const std::string res_utf8 = wideToUtf8(res_w.data(), static_cast<int>(res_w.size()));
                app->ime_composing = false;
                emitEmptyTextEditing(app);
                if (!res_utf8.empty()) {
                    dong_app_event_t tev{};
                    tev.type = DONG_APP_EVENT_TEXT;
                    tev.text.text = res_utf8.c_str();
                    dispatchAppEvent(app, tev);
                }
                handled_result = true;
            }
            if ((lp & GCS_COMPSTR) != 0) {
                const std::wstring comp_w = readImmCompStringW(himc, GCS_COMPSTR);
                const std::string comp_utf8 = wideToUtf8(comp_w.data(), static_cast<int>(comp_w.size()));
                if (!comp_utf8.empty()) {
                    int32_t cursor_cp = 0;
                    int32_t sel_cp = 0;
                    readImmTargetClause(himc, comp_w, cursor_cp, sel_cp);
                    app->ime_composing = true;
                    dong_app_event_t eev{};
                    eev.type = DONG_APP_EVENT_TEXT_EDITING;
                    eev.text_editing.text = comp_utf8.c_str();
                    eev.text_editing.cursor = cursor_cp;
                    eev.text_editing.selection_length = sel_cp;
                    dispatchAppEvent(app, eev);
                    positionWin32ImeWindows(app, hwnd);
                } else if (app->ime_composing) {
                    app->ime_composing = false;
                    emitEmptyTextEditing(app);
                }
            }
            (void)imm.release_context(hwnd, himc);
            return handled_result ? 0 : DefWindowProcW(hwnd, msg, wp, lp);
        }
        case WM_IME_ENDCOMPOSITION:
            if (app->ime_composing) {
                app->ime_composing = false;
                emitEmptyTextEditing(app);
            }
            return 0;
        case WM_IME_CHAR:
            if (app->text_input_enabled) {
                return 0;
            }
            break;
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

#if DONG_APPCORE_HAS_X11
void handleX11SelectionRequest(dong_app_t* app, const XSelectionRequestEvent* req) {
    if (!app || !app->x_display || !req) return;
    XEvent reply{};
    reply.xselection.type = SelectionNotify;
    reply.xselection.serial = req->serial;
    reply.xselection.send_event = True;
    reply.xselection.display = req->display;
    reply.xselection.requestor = req->requestor;
    reply.xselection.selection = req->selection;
    reply.xselection.target = req->target;
    reply.xselection.property = None;
    reply.xselection.time = req->time;

    const Atom prop = (req->property != None) ? req->property : req->target;
    if (req->selection == app->atom_clipboard) {
        if (req->target == app->atom_targets) {
            const Atom targets[4] = {
                app->atom_targets,
                app->atom_utf8_string,
                app->atom_text,
                XA_STRING,
            };
            XChangeProperty(req->display, req->requestor, prop, XA_ATOM, 32, PropModeReplace,
                            reinterpret_cast<const unsigned char*>(targets), 4);
            reply.xselection.property = prop;
        } else if (req->target == app->atom_utf8_string ||
                   req->target == app->atom_text ||
                   req->target == XA_STRING) {
            XChangeProperty(req->display, req->requestor, prop, req->target, 8, PropModeReplace,
                            reinterpret_cast<const unsigned char*>(app->clip_owned_text.data()),
                            static_cast<int>(app->clip_owned_text.size()));
            reply.xselection.property = prop;
        }
    }
    XSendEvent(req->display, req->requestor, False, 0L, &reply);
    XFlush(req->display);
}

char* x11ClipboardRequestTarget(dong_app_t* app, Atom target) {
    if (!app || !app->x_display || !app->x_window) return nullptr;
    XDeleteProperty(app->x_display, app->x_window, app->atom_dong_clip_prop);
    XConvertSelection(app->x_display, app->atom_clipboard, target,
                      app->atom_dong_clip_prop, app->x_window, CurrentTime);
    XFlush(app->x_display);

    const uint64_t deadline = monotonicNowNs() + 150000000ULL;
    const int xfd = ConnectionNumber(app->x_display);
    while (monotonicNowNs() < deadline) {
        XEvent ev{};
        while (XCheckTypedWindowEvent(app->x_display, app->x_window, SelectionRequest, &ev)) {
            handleX11SelectionRequest(app, &ev.xselectionrequest);
        }
        if (XCheckTypedWindowEvent(app->x_display, app->x_window, SelectionNotify, &ev)) {
            if (ev.xselection.selection != app->atom_clipboard) continue;
            if (ev.xselection.property == None) return nullptr;
            Atom actual_type = None;
            int actual_fmt = 0;
            unsigned long nitems = 0ul;
            unsigned long bytes_after = 0ul;
            unsigned char* data = nullptr;
            const int rc = XGetWindowProperty(
                app->x_display, app->x_window, app->atom_dong_clip_prop,
                0L, 1024L * 1024L, True, AnyPropertyType,
                &actual_type, &actual_fmt, &nitems, &bytes_after, &data);
            char* out = nullptr;
            if (rc == Success && data && actual_fmt == 8) {
                out = static_cast<char*>(std::malloc(nitems + 1u));
                if (out) {
                    if (nitems > 0ul) std::memcpy(out, data, nitems);
                    out[nitems] = '\0';
                }
            }
            if (data) XFree(data);
            return out;
        }
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(xfd, &rfds);
        struct timeval tv{};
        tv.tv_usec = 10000L;
        (void)select(xfd + 1, &rfds, nullptr, nullptr, &tv);
    }
    return nullptr;
}

char* x11ClipboardGetText(DongClipboard* cb) {
    auto* app = cb ? static_cast<dong_app_t*>(cb->user_data) : nullptr;
    if (!app || !app->x_display || !app->x_window) return fallbackClipboardGetText(cb);
    const Window owner = XGetSelectionOwner(app->x_display, app->atom_clipboard);
    if (owner == None) return nullptr;
    if (owner == app->x_window) {
        if (app->clip_owned_text.empty()) return nullptr;
        char* out = static_cast<char*>(std::malloc(app->clip_owned_text.size() + 1u));
        if (out) {
            std::memcpy(out, app->clip_owned_text.data(), app->clip_owned_text.size());
            out[app->clip_owned_text.size()] = '\0';
        }
        return out;
    }
    char* text = x11ClipboardRequestTarget(app, app->atom_utf8_string);
    if (!text) {
        text = x11ClipboardRequestTarget(app, XA_STRING);
    }
    return text;
}

int x11ClipboardSetText(DongClipboard* cb, const char* text) {
    auto* app = cb ? static_cast<dong_app_t*>(cb->user_data) : nullptr;
    if (!app || !app->x_display || !app->x_window) return fallbackClipboardSetText(cb, text);
    app->clip_owned_text.assign(text ? text : "");
    XSetSelectionOwner(app->x_display, app->atom_clipboard, app->x_window, CurrentTime);
    XFlush(app->x_display);
    return (XGetSelectionOwner(app->x_display, app->atom_clipboard) == app->x_window) ? 1 : 0;
}

int x11ClipboardHasText(DongClipboard* cb) {
    auto* app = cb ? static_cast<dong_app_t*>(cb->user_data) : nullptr;
    if (!app || !app->x_display || !app->x_window) return fallbackClipboardHasText(cb);
    const Window owner = XGetSelectionOwner(app->x_display, app->atom_clipboard);
    if (owner == None) return 0;
    if (owner == app->x_window) return app->clip_owned_text.empty() ? 0 : 1;
    return 1;
}

void initX11Clipboard(dong_app_t* app) noexcept {
    static const DongClipboardVTable kVtable = {
        &x11ClipboardGetText,
        &x11ClipboardSetText,
        &x11ClipboardHasText,
    };
    app->x11_clipboard.vtable = &kVtable;
    app->x11_clipboard.user_data = app;
}
#endif

#if DONG_APPCORE_HAS_MACOS
void macosDispatchEventCb(dong_app_t* app, const dong_app_event_t& ev) {
    if (app && ev.type == DONG_APP_EVENT_MOUSE_BUTTON &&
        ev.mouse_button.button >= 1 && ev.mouse_button.button <= 3) {
        const uint8_t bit = static_cast<uint8_t>(1u << ev.mouse_button.button);
        if (ev.mouse_button.pressed) {
            app->held_mouse_mask |= bit;
        } else {
            app->held_mouse_mask &= static_cast<uint8_t>(~bit);
        }
    }
    dispatchAppEvent(app, ev);
}
void macosReleaseInputsCb(dong_app_t* app) {
    releaseAllHeldInputs(app);
}
void macosTrackKeyCb(dong_app_t* app, uint32_t key_code, bool pressed) {
    trackKeyState(app, key_code, pressed);
}
bool macosIsTextInputEnabledCb(const dong_app_t* app) {
    return app && app->text_input_enabled != 0;
}
void macosOnDpiChangedCb(dong_app_t* app, float dpi_scale, uint32_t phys_w, uint32_t phys_h,
                         uint32_t logical_w, uint32_t logical_h) {
    if (!app) return;
    app->dpi_scale = dong::appcore_v2::clampDpiScale(dpi_scale);
    const bool phys_changed = (phys_w != app->physical_width || phys_h != app->physical_height);
    if (phys_w > 0u && phys_h > 0u) {
        app->physical_width = phys_w;
        app->physical_height = phys_h;
        if (phys_changed && app->surface_ops && app->surface_ops->has_surface &&
            app->surface_ops->has_surface(app->surface_ops->user_data) && app->surface_ops->resize_surface) {
            (void)app->surface_ops->resize_surface(app->surface_ops->user_data, phys_w, phys_h, app->dpi_scale);
        }
#if defined(DONG_ENABLE_VULKAN)
        else if (phys_changed && app->vk_ops && app->vk_ops->hasSwapchain()) {
            (void)app->vk_ops->resizeSwapchain(phys_w, phys_h);
        }
#endif
    }
    if (logical_w > 0u && logical_h > 0u) {
        app->force_redraw = true;
        dong_app_event_t ev{};
        ev.type = DONG_APP_EVENT_WINDOW_RESIZED;
        ev.window_resized.width = logical_w;
        ev.window_resized.height = logical_h;
        dispatchAppEvent(app, ev);
    }
}
void macosOnFullscreenChangedCb(dong_app_t* app, bool fullscreen) {
    if (app) app->fullscreen = fullscreen ? 1 : 0;
}
#endif

} // namespace

extern "C" {

DONG_APPCORE_API dong_app_t* dong_app_create(const dong_app_config_t* config) {
    if (!config) return nullptr;

    auto* app = new dong_app_t();
    app->width = (config->width > 0u) ? config->width : 800u;
    app->height = (config->height > 0u) ? config->height : 600u;
    app->physical_width = app->width;
    app->physical_height = app->height;
    app->dpi_scale = 1.0f;
    app->enable_dong = config->enable_dong;
    app->vsync = config->vsync;
    app->resizable = config->resizable;
    app->fullscreen = config->fullscreen ? 1 : 0;
    app->base_title = (config->title && config->title[0]) ? config->title : "Dong Application";
    app->headless = (config->headless || envFlagTrue("DONG_HEADLESS")) ? 1 : 0;

    if (const char* aq = std::getenv("DONG_AUTO_QUIT")) {
        const long v = std::strtol(aq, nullptr, 10);
        if (v > 0) app->auto_quit_frames = static_cast<uint64_t>(v);
    }

    // Attempt to open a native OS window when not explicitly headless.
    if (!app->headless) {
#if DONG_APPCORE_HAS_WIN32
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
        const UINT init_dpi = queryWin32SystemDpi();
        const float init_scale = dong::appcore_v2::clampDpiScale(static_cast<float>(init_dpi) / 96.0f);
        const uint32_t init_pw = dong::appcore_v2::toPhysicalDim(app->width, init_scale);
        const uint32_t init_ph = dong::appcore_v2::toPhysicalDim(app->height, init_scale);
        RECT rc{0, 0, static_cast<LONG>(init_pw), static_cast<LONG>(init_ph)};
        adjustWin32WindowRectForDpi(&rc, style, init_dpi);
        const std::wstring wtitle = utf8ToWide(app->base_title);
        app->hwnd = CreateWindowExW(
            0, wc.lpszClassName, wtitle.empty() ? L"Dong Application" : wtitle.c_str(), style,
            CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top,
            nullptr, nullptr, app->hinstance, nullptr);
        if (!app->hwnd) {
            app->headless = 1;
        } else {
            SetWindowLongPtrW(app->hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
            app->dpi_scale = dong::appcore_v2::clampDpiScale(
                static_cast<float>(queryWin32DpiForWindow(app->hwnd)) / 96.0f);
            app->saved_style = static_cast<DWORD>(GetWindowLongW(app->hwnd, GWL_STYLE));
            app->saved_placement.length = sizeof(WINDOWPLACEMENT);
            GetWindowPlacement(app->hwnd, &app->saved_placement);
            ShowWindow(app->hwnd, SW_SHOW);
            if (app->fullscreen) {
                app->fullscreen = 0; // reset so dong_app_set_fullscreen performs transition
                (void)dong_app_set_fullscreen(app, 1);
            }
            RECT crc{};
            if (GetClientRect(app->hwnd, &crc) && crc.right > crc.left && crc.bottom > crc.top) {
                app->physical_width = static_cast<uint32_t>(crc.right - crc.left);
                app->physical_height = static_cast<uint32_t>(crc.bottom - crc.top);
                app->width = dong::appcore_v2::toLogicalDim(app->physical_width, app->dpi_scale);
                app->height = dong::appcore_v2::toLogicalDim(app->physical_height, app->dpi_scale);
            }
            app->pending_resize = false;
        }
#elif DONG_APPCORE_HAS_X11
        setlocale(LC_CTYPE, "");
        app->x_display = XOpenDisplay(nullptr);
        if (!app->x_display) {
            std::fprintf(stderr, "[DongApp/v2] No X11 DISPLAY available; falling back to headless mode\n");
            app->headless = 1;
        } else {
            app->dpi_scale = queryX11DpiScale(app->x_display);
            const uint32_t init_pw = dong::appcore_v2::toPhysicalDim(app->width, app->dpi_scale);
            const uint32_t init_ph = dong::appcore_v2::toPhysicalDim(app->height, app->dpi_scale);
            const int screen = DefaultScreen(app->x_display);
            Window root = RootWindow(app->x_display, screen);
            app->x_window = XCreateSimpleWindow(
                app->x_display, root, 0, 0, init_pw, init_ph, 0,
                BlackPixel(app->x_display, screen), BlackPixel(app->x_display, screen));
            if (!app->x_window) {
                XCloseDisplay(app->x_display);
                app->x_display = nullptr;
                app->headless = 1;
            } else {
                app->physical_width = init_pw;
                app->physical_height = init_ph;
                XStoreName(app->x_display, app->x_window, app->base_title.c_str());
                if (!app->resizable) {
                    XSizeHints hints{};
                    hints.flags = PMinSize | PMaxSize;
                    hints.min_width = hints.max_width = static_cast<int>(init_pw);
                    hints.min_height = hints.max_height = static_cast<int>(init_ph);
                    XSetWMNormalHints(app->x_display, app->x_window, &hints);
                }
                app->wm_delete_window = XInternAtom(app->x_display, "WM_DELETE_WINDOW", False);
                app->atom_net_wm_state = XInternAtom(app->x_display, "_NET_WM_STATE", False);
                app->atom_net_wm_state_fullscreen = XInternAtom(app->x_display, "_NET_WM_STATE_FULLSCREEN", False);
                app->atom_clipboard = XInternAtom(app->x_display, "CLIPBOARD", False);
                app->atom_targets = XInternAtom(app->x_display, "TARGETS", False);
                app->atom_utf8_string = XInternAtom(app->x_display, "UTF8_STRING", False);
                app->atom_text = XInternAtom(app->x_display, "TEXT", False);
                app->atom_dong_clip_prop = XInternAtom(app->x_display, "DONG_CLIPBOARD", False);
                XSetWMProtocols(app->x_display, app->x_window, &app->wm_delete_window, 1);
                XSelectInput(app->x_display, app->x_window,
                             ExposureMask | StructureNotifyMask | FocusChangeMask |
                             KeyPressMask | KeyReleaseMask |
                             ButtonPressMask | ButtonReleaseMask |
                             PointerMotionMask);
                if (XSupportsLocale()) {
                    XSetLocaleModifiers("");
                    app->x_im = XOpenIM(app->x_display, nullptr, nullptr, nullptr);
                    if (app->x_im) {
                        app->x_ic = XCreateIC(
                            app->x_im,
                            XNInputStyle, XIMPreeditNothing | XIMStatusNothing,
                            XNClientWindow, app->x_window,
                            XNFocusWindow, app->x_window,
                            nullptr);
                    }
                }
                XMapWindow(app->x_display, app->x_window);
                if (app->fullscreen) {
                    app->fullscreen = 0;
                    (void)dong_app_set_fullscreen(app, 1);
                }
                XFlush(app->x_display);
                initX11Clipboard(app);
            }
        }
#elif DONG_APPCORE_HAS_MACOS
        dong::appcore_v2::MacOsCallbacks cbs{};
        cbs.dispatch_event = &macosDispatchEventCb;
        cbs.release_inputs = &macosReleaseInputsCb;
        cbs.track_key = &macosTrackKeyCb;
        cbs.is_text_input_enabled = &macosIsTextInputEnabledCb;
        cbs.on_dpi_changed = &macosOnDpiChangedCb;
        cbs.on_fullscreen_changed = &macosOnFullscreenChangedCb;
        app->macos = dong::appcore_v2::macosCreateWindow(
            app, app->base_title.c_str(), app->width, app->height,
            app->resizable != 0, app->fullscreen != 0, cbs,
            &app->dpi_scale, &app->physical_width, &app->physical_height);
        if (!app->macos) {
            app->headless = 1;
        }
#else
        app->headless = 1;
#endif
    }

    DongRenderCtxConfigV2 ctx_cfg{};
    ctx_cfg.backend = DONG_GPU_BACKEND_AUTO;
    ctx_cfg.prefer_software_device = envFlagTrue("DONG_PREFER_SOFTWARE") ? 1u : 0u;
    ctx_cfg.enable_surface = app->headless ? 0u : 1u;
    app->ctx = dong_render_ctx_v2_create(&ctx_cfg);
    if (!app->ctx) {
        std::fprintf(stderr, "[DongApp/v2] dong_render_ctx_v2_create failed\n");
        closeNativeWindow(app);
        delete app;
        return nullptr;
    }

    app->surface_ops = dong_render_ctx_v2_get_surface_ops(app->ctx);
#if defined(DONG_ENABLE_VULKAN)
    app->vk_ops = static_cast<VulkanOpsV2*>(dong_render_ctx_v2_get_vulkan_ops(app->ctx));
#else
    app->vk_ops = dong_render_ctx_v2_get_vulkan_ops(app->ctx);
#endif
    if (!app->headless && (app->surface_ops || app->vk_ops)) {
        if (app->surface_ops && app->surface_ops->set_vsync) {
            app->surface_ops->set_vsync(app->surface_ops->user_data, app->vsync ? DONG_TRUE : DONG_FALSE);
        }
#if defined(DONG_ENABLE_VULKAN)
        else if (app->vk_ops) {
            app->vk_ops->setVsync(app->vsync != 0);
        }
#endif
        bool attached = false;
        DongGpuSurfaceDescV2 sdesc{};
        sdesc.struct_size = static_cast<uint32_t>(sizeof(DongGpuSurfaceDescV2));
        sdesc.width = app->physical_width;
        sdesc.height = app->physical_height;
        sdesc.dpi_scale = app->dpi_scale;
        sdesc.vsync = app->vsync ? DONG_TRUE : DONG_FALSE;
#if DONG_APPCORE_HAS_WIN32
        if (app->hwnd) {
            sdesc.kind = DONG_GPU_SURFACE_WIN32;
            sdesc.handle_a = static_cast<void*>(app->hinstance);
            sdesc.handle_b = static_cast<void*>(app->hwnd);
        }
#elif DONG_APPCORE_HAS_X11
        if (app->x_display && app->x_window) {
            sdesc.kind = DONG_GPU_SURFACE_XLIB;
            sdesc.handle_a = static_cast<void*>(app->x_display);
            sdesc.handle_b = reinterpret_cast<void*>(static_cast<uintptr_t>(app->x_window));
        }
#elif DONG_APPCORE_HAS_MACOS
        if (app->macos) {
            sdesc.kind = DONG_GPU_SURFACE_CAMETALLAYER;
            sdesc.handle_a = dong::appcore_v2::macosGetMetalLayer(app->macos);
        }
#endif
        if (sdesc.kind != DONG_GPU_SURFACE_NONE && app->surface_ops && app->surface_ops->attach_surface) {
            attached = app->surface_ops->attach_surface(app->surface_ops->user_data, &sdesc) != DONG_FALSE;
        }
#if defined(DONG_ENABLE_VULKAN)
        else if (app->vk_ops) {
#if DONG_APPCORE_HAS_WIN32
            if (app->hwnd) {
                attached = app->vk_ops->attachWin32Window(
                    app->hinstance, app->hwnd, app->physical_width, app->physical_height);
            }
#elif DONG_APPCORE_HAS_X11
            if (app->x_display && app->x_window) {
                attached = app->vk_ops->attachXlibWindow(
                    app->x_display, static_cast<unsigned long>(app->x_window),
                    app->physical_width, app->physical_height);
            }
#endif
        }
#endif
        if (!attached) {
            std::fprintf(stderr, "[DongApp/v2] GPU swapchain attach unavailable; continuing headless\n");
            closeNativeWindow(app);
            app->headless = 1;
            app->dpi_scale = 1.0f;
            app->physical_width = app->width;
            app->physical_height = app->height;
        }
    }

    if (DongPlatform* plat = dong_platform_get()) {
        if (!dong_platform_get_clipboard(plat)) {
#if DONG_APPCORE_HAS_WIN32
            dong_platform_set_clipboard(plat, defaultNativeClipboard());
#elif DONG_APPCORE_HAS_X11
            if (!app->headless && app->x_display && app->x_window) {
                dong_platform_set_clipboard(plat, &app->x11_clipboard);
            } else {
                dong_platform_set_clipboard(plat, fallbackClipboard());
            }
#elif DONG_APPCORE_HAS_MACOS
            dong_platform_set_clipboard(plat, dong::appcore_v2::macosDefaultClipboard());
#else
            dong_platform_set_clipboard(plat, fallbackClipboard());
#endif
        }
    }

    app->last_frame_ns = monotonicNowNs();
    app->fps_last_ns = app->last_frame_ns;
    app->delta_time = 0.016f;
    app->running = 1;

    std::printf("[DongApp/v2] Created %ux%u logical / %ux%u phys @ %.2fx (device=%s, mode=%s)\n",
                app->width, app->height, app->physical_width, app->physical_height,
                static_cast<double>(app->dpi_scale),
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
    // Detach swapchain BEFORE destroying X11/Win32/macOS window and BEFORE destroying Vulkan instance.
    closeNativeWindow(app);
    if (app->ctx) {
        dong_render_ctx_v2_destroy(app->ctx);
        app->ctx = nullptr;
        app->surface_ops = nullptr;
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
    app->active_tick = tick;
    app->active_tick_user_data = user_data;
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
    app->active_tick = nullptr;
    app->active_tick_user_data = nullptr;
}

DONG_APPCORE_API int dong_app_poll_events(dong_app_t* app) {
    if (!app) return 0;

    app->presented_last_frame = app->presented_this_frame;
    app->presented_this_frame = false;

#if DONG_APPCORE_HAS_WIN32 || DONG_APPCORE_HAS_X11 || DONG_APPCORE_HAS_MACOS
    // When idle (previous frame had nothing to present and not benchmarking auto-quit), wait briefly
    // for OS window input so idle CPU drops to <0.5% with 0ms wakeup latency.
    const bool allow_idle_wait = !app->headless && app->auto_quit_frames == 0u &&
                                 !app->presented_last_frame && !app->force_redraw &&
                                 (app->total_frames > 0u || app->minimized);
    const uint32_t idle_wait_ms = app->minimized ? 33u : 16u;
#endif

#if DONG_APPCORE_HAS_WIN32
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
        flushPendingResize(app);
    }
#elif DONG_APPCORE_HAS_X11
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
        std::vector<char> utf8_overflow;
        while (XPending(app->x_display) > 0) {
            XEvent xev{};
            XNextEvent(app->x_display, &xev);
            if (xev.type == SelectionRequest) {
                handleX11SelectionRequest(app, &xev.xselectionrequest);
                continue;
            }
            if (xev.type == SelectionClear) {
                app->clip_owned_text.clear();
                continue;
            }
            if (XFilterEvent(&xev, None)) {
                continue;
            }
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
                case FocusIn:
                    if (app->x_ic) XSetICFocus(app->x_ic);
                    break;
                case FocusOut:
                    if (app->x_ic) XUnsetICFocus(app->x_ic);
                    emitEmptyTextEditing(app);
                    releaseAllHeldInputs(app);
                    break;
                case ConfigureNotify: {
                    const uint32_t nw = static_cast<uint32_t>(std::max(xev.xconfigure.width, 0));
                    const uint32_t nh = static_cast<uint32_t>(std::max(xev.xconfigure.height, 0));
                    if (nw > 0u && nh > 0u && (nw != app->physical_width || nh != app->physical_height || app->pending_resize)) {
                        app->pending_phys_w = nw;
                        app->pending_phys_h = nh;
                        app->pending_resize = true;
                        app->force_redraw = true;
                    }
                    break;
                }
                case MotionNotify:
                    ev.type = DONG_APP_EVENT_MOUSE_MOVE;
                    ev.mouse_move.x = dong::appcore_v2::toLogicalCoord(xev.xmotion.x, app->dpi_scale);
                    ev.mouse_move.y = dong::appcore_v2::toLogicalCoord(xev.xmotion.y, app->dpi_scale);
                    dispatchAppEvent(app, ev);
                    break;
                case ButtonPress:
                case ButtonRelease: {
                    const unsigned int btn = xev.xbutton.button;
                    if (btn >= 4u && btn <= 7u) {
                        if (xev.type == ButtonPress) {
                            ev.type = DONG_APP_EVENT_MOUSE_WHEEL;
                            ev.mouse_wheel.x = dong::appcore_v2::toLogicalCoord(xev.xbutton.x, app->dpi_scale);
                            ev.mouse_wheel.y = dong::appcore_v2::toLogicalCoord(xev.xbutton.y, app->dpi_scale);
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
                        ev.mouse_button.x = dong::appcore_v2::toLogicalCoord(xev.xbutton.x, app->dpi_scale);
                        ev.mouse_button.y = dong::appcore_v2::toLogicalCoord(xev.xbutton.y, app->dpi_scale);
                        dispatchAppEvent(app, ev);
                    }
                    break;
                }
                case KeyPress: {
                    char stack_buf[64]{};
                    char* text_ptr = stack_buf;
                    int nchars = 0;
                    KeySym ks = NoSymbol;
                    Status status = 0;
                    if (app->x_ic) {
                        nchars = Xutf8LookupString(app->x_ic, &xev.xkey, stack_buf,
                                                   static_cast<int>(sizeof(stack_buf) - 1u),
                                                   &ks, &status);
                        if (status == XBufferOverflow && nchars > 0) {
                            utf8_overflow.resize(static_cast<size_t>(nchars) + 1u);
                            nchars = Xutf8LookupString(app->x_ic, &xev.xkey, utf8_overflow.data(),
                                                       nchars, &ks, &status);
                            text_ptr = utf8_overflow.data();
                        }
                    } else {
                        nchars = XLookupString(&xev.xkey, stack_buf,
                                               static_cast<int>(sizeof(stack_buf) - 1u),
                                               &ks, nullptr);
                        status = (ks != NoSymbol && nchars > 0) ? XLookupBoth
                                 : (ks != NoSymbol)             ? XLookupKeySym
                                                                : XLookupChars;
                    }
                    if (status == XLookupKeySym || status == XLookupBoth) {
                        ev.type = DONG_APP_EVENT_KEY;
                        ev.key.key_code = translateX11KeySym(ks);
                        ev.key.scancode = static_cast<uint32_t>(xev.xkey.keycode);
                        ev.key.pressed = 1;
                        ev.key.repeat = 0;
                        trackKeyState(app, ev.key.key_code, true);
                        dispatchAppEvent(app, ev);
                    }
                    if (app->text_input_enabled && nchars > 0 &&
                        (status == XLookupChars || status == XLookupBoth)) {
                        text_ptr[nchars] = '\0';
                        if (isValidUtf8TextInput(text_ptr, nchars)) {
                            dong_app_event_t tev{};
                            tev.type = DONG_APP_EVENT_TEXT;
                            tev.text.text = text_ptr;
                            dispatchAppEvent(app, tev);
                        }
                    }
                    break;
                }
                case KeyRelease: {
                    // Filter X11 auto-repeat synthetic KeyRelease paired with an immediate KeyPress.
                    if (XEventsQueued(app->x_display, QueuedAfterReading) > 0) {
                        XEvent next_ev{};
                        XPeekEvent(app->x_display, &next_ev);
                        if (next_ev.type == KeyPress &&
                            next_ev.xkey.time == xev.xkey.time &&
                            next_ev.xkey.keycode == xev.xkey.keycode) {
                            break;
                        }
                    }
                    const KeySym ks = XLookupKeysym(&xev.xkey, 0);
                    ev.type = DONG_APP_EVENT_KEY;
                    ev.key.key_code = translateX11KeySym(ks);
                    ev.key.scancode = static_cast<uint32_t>(xev.xkey.keycode);
                    ev.key.pressed = 0;
                    ev.key.repeat = 0;
                    trackKeyState(app, ev.key.key_code, false);
                    dispatchAppEvent(app, ev);
                    break;
                }
                default:
                    break;
            }
        }
        flushPendingResize(app);
    }
#elif DONG_APPCORE_HAS_MACOS
    if (!app->headless && app->macos) {
        dong::appcore_v2::macosPollEvents(app->macos, allow_idle_wait, idle_wait_ms);
    }
#endif

    pollGamepads(app);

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
#if DONG_APPCORE_HAS_X11
        if (!app->headless && app->x_display && app->x_window) {
            char title_buf[320];
            std::snprintf(title_buf, sizeof(title_buf), "%s  |  %.1f fps", app->base_title.c_str(), fps);
            XStoreName(app->x_display, app->x_window, title_buf);
        }
#elif DONG_APPCORE_HAS_MACOS
        if (!app->headless && app->macos) {
            char title_buf[320];
            std::snprintf(title_buf, sizeof(title_buf), "%s  |  %.1f fps", app->base_title.c_str(), fps);
            dong::appcore_v2::macosSetTitle(app->macos, title_buf);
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
            if (!app->headless && app->surface_ops && app->surface_ops->has_surface &&
                app->surface_ops->has_surface(app->surface_ops->user_data) && app->surface_ops->present_texture) {
                if (app->surface_ops->present_texture(app->surface_ops->user_data, app->main_target) != DONG_FALSE) {
                    app->presented_this_frame = true;
                }
            }
#if defined(DONG_ENABLE_VULKAN)
            else if (!app->headless && app->vk_ops && app->vk_ops->hasSwapchain()) {
                if (app->vk_ops->presentTexture(app->main_target)) {
                    app->presented_this_frame = true;
                }
            }
#endif
            else {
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

DONG_APPCORE_API float dong_app_get_dpi_scale(dong_app_t* app) {
    return app ? dong::appcore_v2::clampDpiScale(app->dpi_scale) : 1.0f;
}

DONG_APPCORE_API int dong_app_set_fullscreen(dong_app_t* app, int fullscreen) {
    if (!app || app->headless) return 0;
    const int want = fullscreen ? 1 : 0;
    if (app->fullscreen == want) return 1;
#if DONG_APPCORE_HAS_WIN32
    if (!app->hwnd) return 0;
    if (want) {
        app->saved_style = static_cast<DWORD>(GetWindowLongW(app->hwnd, GWL_STYLE));
        app->saved_placement.length = sizeof(WINDOWPLACEMENT);
        GetWindowPlacement(app->hwnd, &app->saved_placement);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (!GetMonitorInfoW(MonitorFromWindow(app->hwnd, MONITOR_DEFAULTTONEAREST), &mi)) {
            return 0;
        }
        SetWindowLongW(app->hwnd, GWL_STYLE,
                       static_cast<LONG>((app->saved_style & ~WS_OVERLAPPEDWINDOW) | WS_POPUP | WS_VISIBLE));
        SetWindowPos(app->hwnd, HWND_TOP,
                     mi.rcMonitor.left, mi.rcMonitor.top,
                     mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top,
                     SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    } else {
        SetWindowLongW(app->hwnd, GWL_STYLE, static_cast<LONG>(app->saved_style));
        SetWindowPlacement(app->hwnd, &app->saved_placement);
        SetWindowPos(app->hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
    app->fullscreen = want;
    app->force_redraw = true;
    return 1;
#elif DONG_APPCORE_HAS_X11
    if (!app->x_display || !app->x_window) return 0;
    XEvent xev{};
    xev.xclient.type = ClientMessage;
    xev.xclient.window = app->x_window;
    xev.xclient.message_type = app->atom_net_wm_state;
    xev.xclient.format = 32;
    xev.xclient.data.l[0] = want ? 1L : 0L; // _NET_WM_STATE_ADD / _NET_WM_STATE_REMOVE
    xev.xclient.data.l[1] = static_cast<long>(app->atom_net_wm_state_fullscreen);
    xev.xclient.data.l[2] = 0L;
    xev.xclient.data.l[3] = 1L;
    const Window root = RootWindow(app->x_display, DefaultScreen(app->x_display));
    XSendEvent(app->x_display, root, False,
               SubstructureRedirectMask | SubstructureNotifyMask, &xev);
    XFlush(app->x_display);
    app->fullscreen = want;
    app->force_redraw = true;
    return 1;
#elif DONG_APPCORE_HAS_MACOS
    if (!app->macos) return 0;
    dong::appcore_v2::macosSetFullscreen(app->macos, want != 0);
    app->fullscreen = want;
    app->force_redraw = true;
    return 1;
#else
    return 0;
#endif
}

DONG_APPCORE_API int dong_app_is_fullscreen(dong_app_t* app) {
    return app ? app->fullscreen : 0;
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
#if DONG_APPCORE_HAS_WIN32
    return static_cast<void*>(app->hwnd);
#elif DONG_APPCORE_HAS_X11
    return reinterpret_cast<void*>(static_cast<uintptr_t>(app->x_window));
#elif DONG_APPCORE_HAS_MACOS
    return dong::appcore_v2::macosGetNativeWindow(app->macos);
#else
    return nullptr;
#endif
}

DONG_APPCORE_API void* dong_app_get_gpu_surface(dong_app_t* app) {
#if DONG_APPCORE_HAS_MACOS
    if (app && !app->headless && app->macos) {
        return dong::appcore_v2::macosGetMetalLayer(app->macos);
    }
#else
    (void)app;
#endif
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
    dong::appcore_v2::extractDirFromPath(path, dir);
    if (!dir.empty()) {
        DongStringView root_sv{dir.c_str(), dir.size()};
        (void)dong_view_v2_set_resource_root(app->main_view, root_sv);
    }

    std::string html;
    if (!dong::appcore_v2::readWholeFileVfs(path, html)) {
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
    if (!app) return;
    const int next = enable ? 1 : 0;
    if (app->text_input_enabled && !next) {
#if DONG_APPCORE_HAS_WIN32
        if (app->ime_composing) {
            app->ime_composing = false;
            emitEmptyTextEditing(app);
        }
#elif DONG_APPCORE_HAS_MACOS
        if (app->macos) {
            dong::appcore_v2::macosClearMarkedText(app->macos);
        }
        emitEmptyTextEditing(app);
#else
        emitEmptyTextEditing(app);
#endif
    }
    app->text_input_enabled = next;
}

DONG_APPCORE_API void dong_app_set_event_callback(dong_app_t* app,
                                                  dong_app_event_callback_t callback,
                                                  void* user_data) {
    if (!app) return;
    app->event_callback = callback;
    app->event_callback_user_data = user_data;
}

} // extern "C"
