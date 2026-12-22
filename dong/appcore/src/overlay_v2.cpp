// DongOverlay v2 Implementation - Transparent HTML HUD overlay sharing DongRenderContextV2.
// Zero SDL3, zero QuickJS, zero exceptions, zero RTTI.

#include "dong_overlay.h"
#include "dong_render_v2.h"
#include "dong_script_v2.h"
#include "dong_view_v2.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace {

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

} // namespace

struct dong_overlay_t {
    dong_app_t* app = nullptr;
    DongRenderContextV2* ctx = nullptr;
    DongView* view = nullptr;
    DongScriptEngineV2* script = nullptr;
    DongRenderTargetV2 target = DONG_INVALID_RENDER_TARGET_V2;

    uint32_t width = 0u;
    uint32_t height = 0u;
    bool auto_match_window = false;

    int32_t pos_x = 0;
    int32_t pos_y = 0;
    float opacity = 1.0f;
    int enabled = 1;
    bool rendered_once = false;
    bool props_dirty = false;

    int32_t last_mouse_x = 0;
    int32_t last_mouse_y = 0;

    std::string resource_root;
};

namespace dong::appcore_v2 {

uint32_t translateAppKeyToHid(uint32_t app_key) noexcept;
int32_t translateAppMouseButtonToW3c(int32_t app_btn) noexcept;

void clearOverlayHover(dong_overlay_t* ov) noexcept {
    if (!ov || !ov->view) return;
    (void)dong_view_v2_send_mouse_move(ov->view, -1, -1);
}

bool getOverlayDrawInfo(dong_overlay_t* ov,
                        DongRenderTargetV2& out_target,
                        float& out_x,
                        float& out_y,
                        float& out_w,
                        float& out_h,
                        float& out_opacity,
                        bool& out_enabled) noexcept {
    if (!ov) return false;
    out_target = ov->target;
    out_x = static_cast<float>(ov->pos_x);
    out_y = static_cast<float>(ov->pos_y);
    out_w = static_cast<float>(ov->width);
    out_h = static_cast<float>(ov->height);
    out_opacity = ov->opacity;
    out_enabled = (ov->enabled != 0) && (ov->target != DONG_INVALID_RENDER_TARGET_V2);
    return true;
}

bool updateOverlayAndCheckDirty(dong_overlay_t* ov, float dt) {
    if (!ov) return false;
    const bool had_prop_change = ov->props_dirty;
    ov->props_dirty = false;
    if (!ov->enabled || !ov->ctx || !ov->view ||
        ov->target == DONG_INVALID_RENDER_TARGET_V2) {
        return had_prop_change;
    }
    if (dt >= 0.0f) {
        (void)dong_view_v2_tick(ov->view, static_cast<double>(dt));
    }
    if (ov->script && dt >= 0.0f) {
        (void)dong_script_v2_tick_view(ov->script, ov->view, dt * 1000.0f);
    }
    if (ov->rendered_once && !dong_view_v2_is_dirty(ov->view)) {
        return had_prop_change;
    }
    const float clear_transparent[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    if (dong_render_ctx_v2_render_view(ov->ctx, ov->view, ov->target,
                                       clear_transparent, DONG_TRUE, nullptr) != DONG_RESULT_OK) {
        return had_prop_change;
    }
    ov->rendered_once = true;
    return true;
}

void resizeOverlayIfAuto(dong_overlay_t* ov, uint32_t width, uint32_t height) {
    if (!ov || !ov->auto_match_window || !ov->ctx || !ov->view || width == 0u || height == 0u) {
        return;
    }
    if (ov->width == width && ov->height == height) return;
    if (ov->target != DONG_INVALID_RENDER_TARGET_V2) {
        dong_render_ctx_v2_destroy_target(ov->ctx, ov->target);
        ov->target = DONG_INVALID_RENDER_TARGET_V2;
    }
    ov->target = dong_render_ctx_v2_create_target(ov->ctx, width, height);
    if (ov->target != DONG_INVALID_RENDER_TARGET_V2) {
        ov->width = width;
        ov->height = height;
        (void)dong_view_v2_resize(ov->view, width, height);
        ov->rendered_once = false;
    }
}

} // namespace dong::appcore_v2

extern "C" {

DONG_APPCORE_API dong_overlay_t* dong_overlay_create(dong_app_t* app, uint32_t width, uint32_t height) {
    if (!app) return nullptr;
    DongRenderContextV2* ctx = dong_app_get_render_context(app);
    if (!ctx) return nullptr;

    const bool auto_size = (width == 0u && height == 0u);
    if (width == 0u || height == 0u) {
        uint32_t ww = 0u, wh = 0u;
        dong_app_get_size(app, &ww, &wh);
        if (width == 0u) width = (ww > 0u) ? ww : 800u;
        if (height == 0u) height = (wh > 0u) ? wh : 600u;
    }

    auto* ov = new dong_overlay_t();
    ov->app = app;
    ov->ctx = ctx;
    ov->width = width;
    ov->height = height;
    ov->auto_match_window = auto_size;
    ov->opacity = 1.0f;
    ov->enabled = 1;

    ov->view = dong_view_v2_create(width, height);
    if (!ov->view) {
        delete ov;
        return nullptr;
    }
    if (dong_render_ctx_v2_attach_view(ctx, ov->view) != DONG_RESULT_OK) {
        dong_view_v2_destroy(ov->view);
        delete ov;
        return nullptr;
    }
    ov->target = dong_render_ctx_v2_create_target(ctx, width, height);
    if (ov->target == DONG_INVALID_RENDER_TARGET_V2) {
        (void)dong_render_ctx_v2_detach_view(ctx, ov->view);
        dong_view_v2_destroy(ov->view);
        delete ov;
        return nullptr;
    }
    return ov;
}

DONG_APPCORE_API void dong_overlay_destroy(dong_overlay_t* overlay) {
    if (!overlay) return;
    if (overlay->script) {
        dong_script_v2_destroy(overlay->script);
        overlay->script = nullptr;
    }
    if (overlay->ctx) {
        if (overlay->target != DONG_INVALID_RENDER_TARGET_V2) {
            dong_render_ctx_v2_destroy_target(overlay->ctx, overlay->target);
            overlay->target = DONG_INVALID_RENDER_TARGET_V2;
        }
        if (overlay->view) {
            (void)dong_render_ctx_v2_detach_view(overlay->ctx, overlay->view);
        }
    }
    if (overlay->view) {
        dong_view_v2_destroy(overlay->view);
        overlay->view = nullptr;
    }
    delete overlay;
}

DONG_APPCORE_API int dong_overlay_load_html(dong_overlay_t* overlay, const char* html) {
    if (!overlay || !overlay->view || !html) return 0;
    if (overlay->script) {
        dong_script_v2_destroy(overlay->script);
        overlay->script = nullptr;
    }
    DongStringView sv{html, std::strlen(html)};
    if (dong_view_v2_load_html(overlay->view, sv) != DONG_RESULT_OK) {
        return 0;
    }
    overlay->script = dong_script_v2_create(overlay->view, "overlay");
    if (overlay->script) {
        (void)dong_script_v2_load_scripts_from_view(overlay->script, overlay->view);
    }
    overlay->rendered_once = false;
    dong_view_v2_mark_dirty(overlay->view);
    return 1;
}

DONG_APPCORE_API int dong_overlay_load_file(dong_overlay_t* overlay, const char* file_path) {
    if (!overlay || !overlay->view || !file_path || !file_path[0]) return 0;

    std::string dir;
    extractDirFromPath(file_path, dir);
    if (!dir.empty()) {
        dong_overlay_set_resource_root(overlay, dir.c_str());
    }

    std::string html;
    if (!readWholeFile(file_path, html)) {
        std::fprintf(stderr, "[Overlay/v2] Failed to open %s\n", file_path);
        return 0;
    }
    return dong_overlay_load_html(overlay, html.c_str());
}

DONG_APPCORE_API void dong_overlay_set_resource_root(dong_overlay_t* overlay, const char* root) {
    if (!overlay || !overlay->view || !root) return;
    overlay->resource_root = root;
    DongStringView sv{root, std::strlen(root)};
    (void)dong_view_v2_set_resource_root(overlay->view, sv);
}

DONG_APPCORE_API int dong_overlay_eval_script(dong_overlay_t* overlay, const char* script) {
    (void)overlay;
    (void)script;
    // Dong v2 is zero-QuickJS; use dong_overlay_get_view() + dong_dom_* C ABI instead.
    return 0;
}

DONG_APPCORE_API void dong_overlay_update(dong_overlay_t* overlay, float dt) {
    (void)dong::appcore_v2::updateOverlayAndCheckDirty(overlay, dt);
}

DONG_APPCORE_API void dong_overlay_render(dong_overlay_t* overlay) {
    // Composited directly in VulkanOpsV2::renderScene3DFrame; ensure offscreen texture is up to date.
    dong_overlay_update(overlay, 0.0f);
}

DONG_APPCORE_API int dong_overlay_hit_test(dong_overlay_t* overlay, int32_t x, int32_t y) {
    if (!overlay || !overlay->enabled || !overlay->view) return 0;
    const int32_t lx = x - overlay->pos_x;
    const int32_t ly = y - overlay->pos_y;
    if (lx < 0 || ly < 0 ||
        lx >= static_cast<int32_t>(overlay->width) ||
        ly >= static_cast<int32_t>(overlay->height)) {
        return 0;
    }
    DongNodeHandle hit = DONG_NODE_HANDLE_INVALID;
    const DongResult r = dong_view_v2_hit_test(overlay->view, lx, ly, DONG_TRUE, &hit);
    return (r == DONG_RESULT_OK && hit.generation != 0u) ? 1 : 0;
}

DONG_APPCORE_API void dong_overlay_send_mouse_move(dong_overlay_t* overlay, int32_t x, int32_t y) {
    if (!overlay || !overlay->view) return;
    const int32_t lx = x - overlay->pos_x;
    const int32_t ly = y - overlay->pos_y;
    overlay->last_mouse_x = lx;
    overlay->last_mouse_y = ly;
    (void)dong_view_v2_send_mouse_move(overlay->view, lx, ly);
}

DONG_APPCORE_API void dong_overlay_send_mouse_button(dong_overlay_t* overlay, int32_t button, int pressed) {
    if (!overlay || !overlay->view) return;
    (void)dong_view_v2_send_mouse_button(overlay->view,
                                         dong::appcore_v2::translateAppMouseButtonToW3c(button),
                                         pressed,
                                         overlay->last_mouse_x, overlay->last_mouse_y);
}

DONG_APPCORE_API void dong_overlay_send_mouse_wheel(dong_overlay_t* overlay, float delta_x, float delta_y) {
    if (!overlay || !overlay->view) return;
    (void)dong_view_v2_send_mouse_wheel(overlay->view, overlay->last_mouse_x, overlay->last_mouse_y,
                                        delta_x, delta_y);
}

DONG_APPCORE_API void dong_overlay_send_key(dong_overlay_t* overlay, uint32_t key_code, int pressed) {
    if (!overlay || !overlay->view) return;
    (void)dong_view_v2_send_key(overlay->view,
                                dong::appcore_v2::translateAppKeyToHid(key_code),
                                pressed);
}

DONG_APPCORE_API void dong_overlay_send_text(dong_overlay_t* overlay, const char* text) {
    if (!overlay || !overlay->view || !text || !text[0]) return;
    DongStringView sv{text, std::strlen(text)};
    (void)dong_view_v2_send_text(overlay->view, sv);
}

DONG_APPCORE_API void dong_overlay_send_text_editing(dong_overlay_t* overlay,
                                                     const char* text,
                                                     int32_t cursor,
                                                     int32_t selection_length) {
    (void)overlay;
    (void)text;
    (void)cursor;
    (void)selection_length;
}

DONG_APPCORE_API void dong_overlay_set_position(dong_overlay_t* overlay, int32_t x, int32_t y) {
    if (!overlay) return;
    if (overlay->pos_x != x || overlay->pos_y != y) {
        overlay->pos_x = x;
        overlay->pos_y = y;
        overlay->props_dirty = true;
    }
}

DONG_APPCORE_API void dong_overlay_set_opacity(dong_overlay_t* overlay, float opacity) {
    if (!overlay) return;
    if (opacity < 0.0f) opacity = 0.0f;
    if (opacity > 1.0f) opacity = 1.0f;
    if (overlay->opacity != opacity) {
        overlay->opacity = opacity;
        overlay->props_dirty = true;
    }
}

DONG_APPCORE_API void dong_overlay_set_enabled(dong_overlay_t* overlay, int enabled) {
    if (!overlay) return;
    const int e = enabled ? 1 : 0;
    if (overlay->enabled != e) {
        overlay->enabled = e;
        overlay->props_dirty = true;
    }
}

DONG_APPCORE_API void* dong_overlay_get_texture(dong_overlay_t* overlay) {
    if (!overlay || overlay->target == DONG_INVALID_RENDER_TARGET_V2) return nullptr;
    return reinterpret_cast<void*>(static_cast<uintptr_t>(overlay->target));
}

DONG_APPCORE_API DongView* dong_overlay_get_view(dong_overlay_t* overlay) {
    return overlay ? overlay->view : nullptr;
}

} // extern "C"
