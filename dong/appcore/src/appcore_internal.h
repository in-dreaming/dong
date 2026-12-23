#pragma once

#include "dong_app.h"
#include "dong_overlay.h"
#include "dong_platform.h"
#include "dong_render_v2.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#if defined(_WIN32)
#define DONG_APPCORE_HAS_WIN32 1
#else
#define DONG_APPCORE_HAS_WIN32 0
#endif

#if defined(__APPLE__) && (!defined(TARGET_OS_IPHONE) || !TARGET_OS_IPHONE)
#define DONG_APPCORE_HAS_MACOS 1
#else
#define DONG_APPCORE_HAS_MACOS 0
#endif

#if (defined(__linux__) || defined(__FreeBSD__) || defined(__unix__)) && !defined(__APPLE__) && !defined(__ANDROID__)
#define DONG_APPCORE_HAS_X11 1
#else
#define DONG_APPCORE_HAS_X11 0
#endif

namespace dong::appcore_v2 {

constexpr float kWheelPxPerNotch = 48.0f;
constexpr size_t kMaxVfsFileBytes = 32u * 1024u * 1024u;

inline float clampDpiScale(float scale) noexcept {
    if (!(scale > 0.0f) || !std::isfinite(scale)) return 1.0f;
    return std::clamp(scale, 0.5f, 8.0f);
}

inline uint32_t toLogicalDim(uint32_t phys, float scale) noexcept {
    if (phys == 0u) return 0u;
    const float s = clampDpiScale(scale);
    const long v = std::lround(static_cast<double>(phys) / static_cast<double>(s));
    return static_cast<uint32_t>(std::max<long>(1L, v));
}

inline int32_t toLogicalCoord(int32_t phys, float scale) noexcept {
    const float s = clampDpiScale(scale);
    return static_cast<int32_t>(std::lround(static_cast<double>(phys) / static_cast<double>(s)));
}

inline uint32_t toPhysicalDim(uint32_t logical, float scale) noexcept {
    if (logical == 0u) return 0u;
    const float s = clampDpiScale(scale);
    const long v = std::lround(static_cast<double>(logical) * static_cast<double>(s));
    return static_cast<uint32_t>(std::max<long>(1L, v));
}

inline int32_t toPhysicalCoord(int32_t logical, float scale) noexcept {
    const float s = clampDpiScale(scale);
    return static_cast<int32_t>(std::lround(static_cast<double>(logical) * static_cast<double>(s)));
}

inline void extractDirFromPath(const char* path, std::string& out_dir) {
    out_dir.clear();
    if (!path || !path[0]) return;
    const char* slash = std::strrchr(path, '/');
    const char* bslash = std::strrchr(path, '\\');
    const char* sep = slash;
    if (!sep || (bslash && bslash > sep)) sep = bslash;
    if (!sep) return;
    out_dir.assign(path, static_cast<size_t>(sep - path));
}

// Strict DongFileSystem VFS read: never falls back to raw std::fopen when a VFS is registered.
inline bool readWholeFileVfs(const char* path, std::string& out) {
    out.clear();
    if (!path || !path[0]) return false;
    if (DongPlatform* plat = dong_platform_get()) {
        if (DongFileSystem* fs = dong_platform_get_file_system(plat)) {
            DongFileData fd{};
            const DongFileSystemResult rc = dong_fs_read_all(fs, path, &fd);
            if (rc == DONG_FS_OK) {
                if (fd.data && fd.size > 0u && fd.size <= kMaxVfsFileBytes) {
                    out.assign(static_cast<const char*>(fd.data), fd.size);
                    dong_fs_free_data(fs, &fd);
                    return true;
                }
                const bool empty_ok = (fd.size == 0u);
                if (fd.data) dong_fs_free_data(fs, &fd);
                return empty_ok;
            }
            if (fd.data) dong_fs_free_data(fs, &fd);
            return false;
        }
    }
    FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    if (std::fseek(f, 0, SEEK_END) != 0) {
        std::fclose(f);
        return false;
    }
    const long sz = std::ftell(f);
    if (sz < 0 || static_cast<size_t>(sz) > kMaxVfsFileBytes) {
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

uint32_t translateAppKeyToHid(uint32_t app_key) noexcept;
int32_t translateAppMouseButtonToW3c(int32_t app_btn) noexcept;
void setLastPresentedTarget(dong_app_t* app, DongRenderTargetV2 target) noexcept;
void notifyFramePresented(dong_app_t* app) noexcept;
bool isWindowMinimized(const dong_app_t* app) noexcept;
bool consumeForceRedraw(dong_app_t* app) noexcept;
void getPhysicalSize(const dong_app_t* app, uint32_t* out_w, uint32_t* out_h) noexcept;

using ImeCaretProviderFn = bool (*)(void* user_data, float* out_x, float* out_y, float* out_w, float* out_h);
void setImeCaretProvider(dong_app_t* app, ImeCaretProviderFn fn, void* user_data) noexcept;
bool queryImeCaretRect(dong_app_t* app, float* out_x, float* out_y, float* out_w, float* out_h) noexcept;

void clearOverlayHover(dong_overlay_t* ov) noexcept;
bool getOverlayDrawInfo(dong_overlay_t* ov,
                        DongRenderTargetV2& out_target,
                        float& out_x,
                        float& out_y,
                        float& out_w,
                        float& out_h,
                        float& out_opacity,
                        bool& out_enabled) noexcept;
bool getOverlayPosition(const dong_overlay_t* ov, int32_t& out_x, int32_t& out_y) noexcept;
bool updateOverlayAndCheckDirty(dong_overlay_t* ov, float dt);
void resizeOverlayIfAuto(dong_overlay_t* ov, uint32_t width, uint32_t height);

#if DONG_APPCORE_HAS_MACOS
struct MacOsWindowState;

struct MacOsCallbacks {
    void (*dispatch_event)(dong_app_t* app, const dong_app_event_t& ev);
    void (*release_inputs)(dong_app_t* app);
    void (*track_key)(dong_app_t* app, uint32_t key_code, bool pressed);
    bool (*is_text_input_enabled)(const dong_app_t* app);
    void (*on_dpi_changed)(dong_app_t* app, float dpi_scale, uint32_t phys_w, uint32_t phys_h,
                           uint32_t logical_w, uint32_t logical_h);
    void (*on_fullscreen_changed)(dong_app_t* app, bool fullscreen);
};

MacOsWindowState* macosCreateWindow(dong_app_t* app,
                                    const char* title,
                                    uint32_t logical_w,
                                    uint32_t logical_h,
                                    bool resizable,
                                    bool fullscreen,
                                    const MacOsCallbacks& cbs,
                                    float* out_dpi_scale,
                                    uint32_t* out_phys_w,
                                    uint32_t* out_phys_h);
void macosDestroyWindow(MacOsWindowState* state);
void macosPollEvents(MacOsWindowState* state, bool allow_idle_wait, uint32_t idle_wait_ms);
void* macosGetNativeWindow(MacOsWindowState* state);
void* macosGetMetalLayer(MacOsWindowState* state);
float macosGetDpiScale(MacOsWindowState* state);
void macosSetFullscreen(MacOsWindowState* state, bool fullscreen);
bool macosIsFullscreen(MacOsWindowState* state);
void macosSetTitle(MacOsWindowState* state, const char* title);
void macosClearMarkedText(MacOsWindowState* state);
DongClipboard* macosDefaultClipboard() noexcept;
#endif

} // namespace dong::appcore_v2
