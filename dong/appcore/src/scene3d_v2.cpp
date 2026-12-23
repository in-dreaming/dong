// DongScene3D v2 Implementation - Shared DongRenderContextV2 + VulkanOpsV2 3D World + HUD Overlays.
// Zero SDL3, zero QuickJS, zero exceptions, zero RTTI.

#include "appcore_internal.h"
#include "dong_scene3d.h"
#include "dong_math.h"
#include "dong_overlay.h"
#include "dong_render_v2.h"
#include "dong_script_v2.h"
#include "dong_view_v2.h"
#if defined(DONG_ENABLE_VULKAN)
#include "dong_gpu_vk_ops_v2.hpp"
#endif
#if defined(__APPLE__) && defined(DONG_ENABLE_METAL)
#include "dong_gpu_mtl_ops_v2.hpp"
#endif

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#if defined(DONG_ENABLE_VULKAN) || (defined(__APPLE__) && defined(DONG_ENABLE_METAL))
using dong::gpu_backend::v2::Scene3DOverlayDrawV2;
using dong::gpu_backend::v2::Scene3DPassDescV2;
using dong::gpu_backend::v2::Scene3DQuadDrawV2;
#endif
#if defined(DONG_ENABLE_VULKAN)
using dong::gpu_backend::v2::VulkanOpsV2;
#endif
#if defined(__APPLE__) && defined(DONG_ENABLE_METAL)
using dong::gpu_backend::v2::MetalOpsV2;
#endif

namespace {

constexpr int32_t kMouseCoordUnset = static_cast<int32_t>(0x80000000);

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

std::string joinPath(const std::string& root, const char* file) {
    if (!file || !file[0]) return {};
    if (file[0] == '/' || file[0] == '\\' ||
        (std::strlen(file) >= 2u && file[1] == ':')) {
        return std::string(file);
    }
    if (root.empty()) return std::string(file);
    if (root.back() == '/' || root.back() == '\\') {
        return root + file;
    }
    return root + "/" + file;
}

#if defined(DONG_ENABLE_VULKAN) || (defined(__APPLE__) && defined(DONG_ENABLE_METAL))
template <typename Q>
void setQuadTranslucent(Q& q, bool translucent) noexcept {
    if constexpr (requires { q.translucent = translucent; }) {
        q.translucent = translucent;
    }
}

template <typename Q>
void setQuadMipmapsDirty(Q& q, bool mipmaps_dirty) noexcept {
    if constexpr (requires { q.mipmaps_dirty = mipmaps_dirty; }) {
        q.mipmaps_dirty = mipmaps_dirty;
    }
}
#endif

struct DongRay {
    dong_vec3_t origin;
    dong_vec3_t dir;
};

} // namespace

struct dong_screen3d_t {
    dong_scene3d_t* owner = nullptr;
    DongView* view = nullptr;
    DongScriptEngineV2* script = nullptr;
    DongRenderTargetV2 target = DONG_INVALID_RENDER_TARGET_V2;
    uint32_t tex_width = 800u;
    uint32_t tex_height = 600u;

    float pos_x = 0.0f;
    float pos_y = 0.0f;
    float pos_z = 0.0f;
    float yaw = 0.0f;
    float pitch = 0.0f;
    float screen_width = 4.0f;
    float screen_height = 3.0f;
    float alpha = 1.0f;

    int hovered = 0;
    int focused = 0;
    int32_t mouse_x = 0;
    int32_t mouse_y = 0;
    bool rendered_once = false;
    bool mipmap_dirty = true;
    bool translucent = false;

    std::string resource_root;
    std::string debug_name;
};

struct dong_scene3d_t {
    dong_app_t* app = nullptr;
    DongRenderContextV2* ctx = nullptr;
#if defined(DONG_ENABLE_VULKAN)
    VulkanOpsV2* vk_ops = nullptr;
#endif
#if defined(__APPLE__) && defined(DONG_ENABLE_METAL)
    MetalOpsV2* mtl_ops = nullptr;
#endif

    DongRenderTargetV2 world_rt = DONG_INVALID_RENDER_TARGET_V2;
    uint32_t world_w = 0u;
    uint32_t world_h = 0u;
    bool world_rendered_once = false;

    std::vector<dong_screen3d_t*> screens;
    std::vector<dong_overlay_t*> overlays;
#if defined(DONG_ENABLE_VULKAN) || (defined(__APPLE__) && defined(DONG_ENABLE_METAL))
    std::vector<Scene3DQuadDrawV2> frame_quads;
    std::vector<Scene3DOverlayDrawV2> frame_overlays;
#endif

    std::string resource_root;

    // Camera state
    float cam_x = 0.0f;
    float cam_y = 2.5f;
    float cam_z = 5.0f;
    float cam_yaw = -DONG_PI;
    float cam_pitch = 0.0f;
    float cam_speed = 5.0f;
    float cam_sensitivity = 0.002f;
    int cam_controls_enabled = 1;

    // Camera input keys
    int key_w = 0;
    int key_a = 0;
    int key_s = 0;
    int key_d = 0;
    int key_q = 0;
    int key_e = 0;
    int key_space = 0;
    int key_shift = 0;
    int key_ctrl = 0;

    int right_mouse_down = 0;
    int32_t last_drag_x = kMouseCoordUnset;
    int32_t last_drag_y = kMouseCoordUnset;

    // Background & depth
    float bg_r = 0.08f;
    float bg_g = 0.09f;
    float bg_b = 0.14f;
    float bg_a = 1.0f;
    int depth_test_enabled = 1;

    // Input routing state
    int hovered_idx = -1;
    int focused_idx = -1;
    int pressed_idx = -1;
    int hovered_overlay_idx = -1;
    int focused_overlay_idx = -1;
    int pressed_overlay_idx = -1;

    bool dirty = true;
    uint64_t world_dump_counter = 0u;
};

namespace {

int screenCount(const dong_scene3d_t* scene) noexcept {
    return scene ? static_cast<int>(scene->screens.size()) : 0;
}

int overlayCount(const dong_scene3d_t* scene) noexcept {
    return scene ? static_cast<int>(scene->overlays.size()) : 0;
}

dong_mat4_t buildCameraVp(const dong_scene3d_t* scene, uint32_t w, uint32_t h) noexcept {
    const float aspect = (h > 0u) ? (static_cast<float>(w) / static_cast<float>(h)) : 1.0f;
    const dong_vec3_t eye = dong_vec3(scene->cam_x, scene->cam_y, scene->cam_z);
    const dong_vec3_t fwd = dong_vec3(
        std::cos(scene->cam_pitch) * std::sin(scene->cam_yaw),
        std::sin(scene->cam_pitch),
        std::cos(scene->cam_pitch) * std::cos(scene->cam_yaw));
    const dong_mat4_t view = dong_mat4_look_at(eye, dong_vec3_add(eye, fwd), dong_vec3(0.0f, 1.0f, 0.0f));
    const dong_mat4_t proj = dong_mat4_perspective(DONG_DEG_TO_RAD(60.0f), aspect, 0.1f, 1000.0f);
    return dong_mat4_multiply(proj, view);
}

#if defined(DONG_ENABLE_VULKAN) || (defined(__APPLE__) && defined(DONG_ENABLE_METAL))
bool sceneImeCaretProvider(void* user_data, float* out_x, float* out_y, float* out_w, float* out_h) {
    auto* scene = static_cast<dong_scene3d_t*>(user_data);
    if (!scene) return false;

    if (scene->focused_overlay_idx >= 0 && scene->focused_overlay_idx < overlayCount(scene)) {
        dong_overlay_t* ov = scene->overlays[static_cast<size_t>(scene->focused_overlay_idx)];
        DongView* v = ov ? dong_overlay_get_view(ov) : nullptr;
        float x = 0.0f, y = 0.0f, w = 2.0f, h = 16.0f;
        if (v && dong_view_v2_get_ime_caret_rect(v, &x, &y, &w, &h) == DONG_RESULT_OK) {
            int32_t ox = 0, oy = 0;
            (void)dong::appcore_v2::getOverlayPosition(ov, ox, oy);
            if (out_x) *out_x = x + static_cast<float>(ox);
            if (out_y) *out_y = y + static_cast<float>(oy);
            if (out_w) *out_w = w;
            if (out_h) *out_h = h;
            return true;
        }
    }

    if (scene->focused_idx >= 0 && scene->focused_idx < screenCount(scene)) {
        const dong_screen3d_t* scr = scene->screens[static_cast<size_t>(scene->focused_idx)];
        if (scr && scr->view && scr->tex_width > 0u && scr->tex_height > 0u) {
            float cx = 0.0f, cy = 0.0f, cw = 2.0f, ch = 16.0f;
            if (dong_view_v2_get_ime_caret_rect(scr->view, &cx, &cy, &cw, &ch) == DONG_RESULT_OK) {
                uint32_t vw = 0u, vh = 0u;
                dong_app_get_size(scene->app, &vw, &vh);
                if (vw > 0u && vh > 0u) {
                    const float u = cx / static_cast<float>(scr->tex_width);
                    const float v = 1.0f - (cy / static_cast<float>(scr->tex_height));
                    const float lx = (u - 0.5f) * scr->screen_width;
                    const float ly = (v - 0.5f) * scr->screen_height;
                    const dong_mat4_t rot = dong_mat4_multiply(
                        dong_mat4_rotate_y(scr->yaw), dong_mat4_rotate_x(scr->pitch));
                    const dong_mat4_t trans = dong_mat4_translate(scr->pos_x, scr->pos_y, scr->pos_z);
                    const dong_mat4_t vp = buildCameraVp(scene, vw, vh);
                    const dong_vec4_t wp = dong_mat4_transform(
                        dong_mat4_multiply(trans, rot), dong_vec4(lx, ly, 0.0f, 1.0f));
                    const dong_vec4_t clip = dong_mat4_transform(vp, wp);
                    if (clip.w > 1e-4f) {
                        const float ndc_x = clip.x / clip.w;
                        const float ndc_y = clip.y / clip.w;
                        if (out_x) *out_x = (ndc_x * 0.5f + 0.5f) * static_cast<float>(vw);
                        if (out_y) *out_y = (0.5f - ndc_y * 0.5f) * static_cast<float>(vh);
                        if (out_w) *out_w = std::max(1.0f, cw);
                        if (out_h) *out_h = std::max(12.0f, ch);
                        return true;
                    }
                }
            }
        }
    }
    return false;
}
#endif

#if defined(DONG_ENABLE_VULKAN) || (defined(__APPLE__) && defined(DONG_ENABLE_METAL))
bool ensureWorldTarget(dong_scene3d_t* scene, uint32_t w, uint32_t h) {
    if (!scene || !scene->ctx || w == 0u || h == 0u) return false;
    if (scene->world_rt != DONG_INVALID_RENDER_TARGET_V2 &&
        scene->world_w == w && scene->world_h == h) {
        return true;
    }
    if (scene->world_rt != DONG_INVALID_RENDER_TARGET_V2) {
        dong_render_ctx_v2_destroy_target(scene->ctx, scene->world_rt);
        scene->world_rt = DONG_INVALID_RENDER_TARGET_V2;
    }
    scene->world_rt = dong_render_ctx_v2_create_target(scene->ctx, w, h);
    if (scene->world_rt == DONG_INVALID_RENDER_TARGET_V2) return false;
    scene->world_w = w;
    scene->world_h = h;
    scene->world_rendered_once = false;
    return true;
}
#endif

void refreshScreenTranslucency(dong_screen3d_t* scr) noexcept {
    if (!scr) return;
    const bool transparent_card =
        scr->view && (dong_view_v2_wants_transparent_canvas(scr->view) != DONG_FALSE);
    scr->translucent = (scr->alpha < 0.999f) || transparent_card;
}

bool renderScreenIfNeeded(dong_scene3d_t* scene, dong_screen3d_t* scr) {
    if (!scene || !scene->ctx || !scr || !scr->view ||
        scr->target == DONG_INVALID_RENDER_TARGET_V2) {
        return false;
    }
    if (scr->rendered_once && !dong_view_v2_is_dirty(scr->view)) {
        return false;
    }
    // Clear rounded-card billboards to transparent so corners discard cleanly in 3D;
    // standard pages keep browser-default opaque white canvas.
    const bool transparent_card = (dong_view_v2_wants_transparent_canvas(scr->view) != DONG_FALSE);
    scr->translucent = (scr->alpha < 0.999f) || transparent_card;
    const float clear_v = transparent_card ? 0.0f : 1.0f;
    const float clear_col[4] = {clear_v, clear_v, clear_v, clear_v};
    if (dong_render_ctx_v2_render_view(scene->ctx, scr->view, scr->target,
                                       clear_col, DONG_TRUE, nullptr) != DONG_RESULT_OK) {
        return false;
    }
    scr->rendered_once = true;
    scr->mipmap_dirty = true;
    return true;
}

DongRay makeMouseRay(const dong_scene3d_t* scene, int32_t mx, int32_t my, uint32_t w, uint32_t h) {
    DongRay ray{};
    ray.origin = dong_vec3(scene->cam_x, scene->cam_y, scene->cam_z);

    const float ndc_x = (2.0f * static_cast<float>(mx) / static_cast<float>(w)) - 1.0f;
    const float ndc_y = 1.0f - (2.0f * static_cast<float>(my) / static_cast<float>(h));
    const dong_mat4_t inv_vp = dong_mat4_inverse(buildCameraVp(scene, w, h));

    const dong_vec4_t far4 = dong_mat4_transform(inv_vp, dong_vec4(ndc_x, ndc_y, 1.0f, 1.0f));
    dong_vec3_t far_p = ray.origin;
    if (std::fabs(far4.w) > 1e-5f) {
        far_p = dong_vec3(far4.x / far4.w, far4.y / far4.w, far4.z / far4.w);
    }
    ray.dir = dong_vec3_normalize(dong_vec3_sub(far_p, ray.origin));
    return ray;
}

bool rayHitScreen(const DongRay& ray, const dong_screen3d_t* scr,
                  float& out_t, float& out_u, float& out_v) {
    const float sw = scr->screen_width;
    const float sh = scr->screen_height;
    if (sw <= 1e-5f || sh <= 1e-5f) return false;

    const dong_mat4_t r_mat = dong_mat4_multiply(
        dong_mat4_rotate_y(scr->yaw), dong_mat4_rotate_x(scr->pitch));
    const dong_mat4_t inv_r = dong_mat4_inverse(r_mat);

    const dong_vec3_t o1 = dong_vec3_sub(ray.origin, dong_vec3(scr->pos_x, scr->pos_y, scr->pos_z));
    const dong_vec4_t w4 = dong_mat4_transform(inv_r, dong_vec4(o1.x, o1.y, o1.z, 1.0f));
    const dong_vec4_t e4 = dong_mat4_transform(inv_r, dong_vec4(ray.dir.x, ray.dir.y, ray.dir.z, 0.0f));

    // Reject parallel rays and backface hits (local quad front face points along +Z -> ray dir.z < 0).
    if (e4.z >= -1e-5f) return false;
    const float t = -w4.z / e4.z;
    if (t <= 0.0f) return false;

    const float px = w4.x + t * e4.x;
    const float py = w4.y + t * e4.y;
    const float vx = px / sw;
    const float vy = py / sh;
    if (vx < -0.5f - 1e-4f || vx > 0.5f + 1e-4f ||
        vy < -0.5f - 1e-4f || vy > 0.5f + 1e-4f) {
        return false;
    }

    out_t = t;
    out_u = std::clamp(vx + 0.5f, 0.0f, 1.0f);
    out_v = std::clamp(vy + 0.5f, 0.0f, 1.0f);
    return true;
}

// Nearest positive t ray intersection across all 3D screens.
int pickHoveredScreen(const dong_scene3d_t* scene, const DongRay& ray, float& out_u, float& out_v) {
    float best_t = 1e30f;
    int best_idx = -1;
    float best_u = 0.0f;
    float best_v = 0.0f;

    const int n = screenCount(scene);
    for (int i = 0; i < n; ++i) {
        const dong_screen3d_t* scr = scene->screens[static_cast<size_t>(i)];
        if (!scr) continue;
        float t = 0.0f, u = 0.0f, v = 0.0f;
        if (rayHitScreen(ray, scr, t, u, v) && t > 0.0f && t < best_t) {
            best_t = t;
            best_idx = i;
            best_u = u;
            best_v = v;
        }
    }
    if (best_idx >= 0) {
        out_u = best_u;
        out_v = best_v;
    }
    return best_idx;
}

int pickHitOverlay(const dong_scene3d_t* scene, int32_t x, int32_t y) {
    if (!scene) return -1;
    for (int i = overlayCount(scene) - 1; i >= 0; --i) {
        dong_overlay_t* ov = scene->overlays[static_cast<size_t>(i)];
        if (ov && dong_overlay_hit_test(ov, x, y)) {
            return i;
        }
    }
    return -1;
}

void clearScreenHover(dong_scene3d_t* scene) {
    if (!scene) return;
    if (scene->hovered_idx >= 0 && scene->hovered_idx < screenCount(scene)) {
        dong_screen3d_t* prev = scene->screens[static_cast<size_t>(scene->hovered_idx)];
        if (prev && prev->view) {
            (void)dong_view_v2_send_mouse_move(prev->view, -1, -1);
        }
    }
    for (dong_screen3d_t* scr : scene->screens) {
        if (scr) scr->hovered = 0;
    }
    scene->hovered_idx = -1;
}

void updateHoverFromMouse(dong_scene3d_t* scene, int32_t mx, int32_t my, uint32_t w, uint32_t h) {
    if (!scene || w == 0u || h == 0u) return;

    // Check enabled HUD overlays first.
    const int ov_idx = pickHitOverlay(scene, mx, my);
    if (ov_idx != scene->hovered_overlay_idx && scene->hovered_overlay_idx >= 0 &&
        scene->hovered_overlay_idx < overlayCount(scene)) {
        dong::appcore_v2::clearOverlayHover(
            scene->overlays[static_cast<size_t>(scene->hovered_overlay_idx)]);
    }
    if (ov_idx >= 0) {
        if (scene->hovered_idx >= 0) {
            clearScreenHover(scene);
        }
        scene->hovered_overlay_idx = ov_idx;
        dong_overlay_send_mouse_move(scene->overlays[static_cast<size_t>(ov_idx)], mx, my);
        return;
    }
    scene->hovered_overlay_idx = -1;

    const DongRay ray = makeMouseRay(scene, mx, my, w, h);
    float u = 0.0f, v = 0.0f;
    const int hovered = pickHoveredScreen(scene, ray, u, v);

    if (hovered != scene->hovered_idx && scene->hovered_idx >= 0 &&
        scene->hovered_idx < screenCount(scene)) {
        dong_screen3d_t* prev = scene->screens[static_cast<size_t>(scene->hovered_idx)];
        if (prev && prev->view) {
            (void)dong_view_v2_send_mouse_move(prev->view, -1, -1);
        }
    }

    const int n = screenCount(scene);
    for (int i = 0; i < n; ++i) {
        if (scene->screens[static_cast<size_t>(i)]) {
            scene->screens[static_cast<size_t>(i)]->hovered = (i == hovered) ? 1 : 0;
        }
    }
    scene->hovered_idx = hovered;
    if (hovered < 0) return;

    dong_screen3d_t* scr = scene->screens[static_cast<size_t>(hovered)];
    if (!scr || !scr->view) return;

    const int32_t sx = std::clamp(
        static_cast<int32_t>(u * static_cast<float>(scr->tex_width)),
        0, static_cast<int32_t>(scr->tex_width) - 1);
    const int32_t sy = std::clamp(
        static_cast<int32_t>((1.0f - v) * static_cast<float>(scr->tex_height)),
        0, static_cast<int32_t>(scr->tex_height) - 1);
    scr->mouse_x = sx;
    scr->mouse_y = sy;
    (void)dong_view_v2_send_mouse_move(scr->view, sx, sy);
}

void updateCameraKey(dong_scene3d_t* scene, uint32_t key, int down) {
    if (!scene) return;
    const int v = down ? 1 : 0;
    uint32_t k = key;
    if (k >= 'A' && k <= 'Z') k += ('a' - 'A');
    switch (k) {
        case 'w':                scene->key_w = v; break;
        case 'a':                scene->key_a = v; break;
        case 's':                scene->key_s = v; break;
        case 'd':                scene->key_d = v; break;
        case 'q':                scene->key_q = v; break;
        case 'e':                scene->key_e = v; break;
        case DONG_APP_KEY_SPACE: scene->key_space = v; break;
        case DONG_APP_KEY_SHIFT: scene->key_shift = v; break;
        case DONG_APP_KEY_CTRL:  scene->key_ctrl = v; break;
        default: break;
    }
}

void updateCameraControls(dong_scene3d_t* scene, float dt) {
    if (!scene || !scene->cam_controls_enabled) return;

    bool cam_moved = false;
    if (scene->right_mouse_down) {
        int32_t mx = 0, my = 0;
        dong_app_get_mouse_position(scene->app, &mx, &my);
        if (scene->last_drag_x != kMouseCoordUnset) {
            const float dx = static_cast<float>(mx - scene->last_drag_x);
            const float dy = static_cast<float>(my - scene->last_drag_y);
            if (dx != 0.0f || dy != 0.0f) {
                scene->cam_yaw -= dx * scene->cam_sensitivity;
                scene->cam_pitch -= dy * scene->cam_sensitivity;
                scene->cam_pitch = std::clamp(scene->cam_pitch, -1.5f, 1.5f);
                scene->dirty = true;
                cam_moved = true;
            }
        }
        scene->last_drag_x = mx;
        scene->last_drag_y = my;
    } else {
        scene->last_drag_x = kMouseCoordUnset;
        scene->last_drag_y = kMouseCoordUnset;
    }

    float spd = scene->cam_speed * dt;
    if (scene->key_shift) spd *= 2.0f;
    if (spd > 0.0f) {
        const float fx = std::sin(scene->cam_yaw);
        const float fz = std::cos(scene->cam_yaw);
        const float rx = -std::cos(scene->cam_yaw);
        const float rz = std::sin(scene->cam_yaw);

        if (scene->key_w) { scene->cam_x += fx * spd; scene->cam_z += fz * spd; scene->dirty = true; cam_moved = true; }
        if (scene->key_s) { scene->cam_x -= fx * spd; scene->cam_z -= fz * spd; scene->dirty = true; cam_moved = true; }
        if (scene->key_d) { scene->cam_x += rx * spd; scene->cam_z += rz * spd; scene->dirty = true; cam_moved = true; }
        if (scene->key_a) { scene->cam_x -= rx * spd; scene->cam_z -= rz * spd; scene->dirty = true; cam_moved = true; }
        if (scene->key_space || scene->key_e) { scene->cam_y += spd; scene->dirty = true; cam_moved = true; }
        if (scene->key_ctrl || scene->key_q)  { scene->cam_y -= spd; scene->dirty = true; cam_moved = true; }
    }

    if (cam_moved && scene->hovered_idx >= 0) {
        clearScreenHover(scene);
    }
}

#if defined(DONG_ENABLE_VULKAN) || (defined(__APPLE__) && defined(DONG_ENABLE_METAL))
void maybeDumpWorldEnv(dong_scene3d_t* scene) {
    if (!scene || !scene->ctx || scene->world_rt == DONG_INVALID_RENDER_TARGET_V2) return;
    const char* dir = std::getenv("DONG_GPU_DUMP_WORLD_DIR");
    if (!dir || !dir[0]) return;

    const char* every_env = std::getenv("DONG_GPU_DUMP_WORLD_EVERY");
    const long every_val = (every_env && every_env[0]) ? std::strtol(every_env, nullptr, 10) : 30L;
    const uint64_t every = (every_val > 0L) ? static_cast<uint64_t>(every_val) : 0u;
    const uint64_t current = scene->world_dump_counter++;
    if (every == 0u || (current % every) != 0u) return;

    char png_path[1024];
    char bmp_path[1024];
    std::snprintf(png_path, sizeof(png_path), "%s/world_backbuffer_%06llu.png",
                  dir, static_cast<unsigned long long>(current));
    std::snprintf(bmp_path, sizeof(bmp_path), "%s/world_backbuffer_%06llu.bmp",
                  dir, static_cast<unsigned long long>(current));
    if (dong_render_ctx_v2_save_png(scene->ctx, scene->world_rt, png_path) == DONG_RESULT_OK) {
        std::fprintf(stderr, "[Scene3D/v2] Dumped world frame -> %s\n", png_path);
    }
    if (dong_render_ctx_v2_save_bmp(scene->ctx, scene->world_rt, bmp_path) == DONG_RESULT_OK) {
        std::fprintf(stderr, "[Scene3D/v2] Dumped world frame -> %s\n", bmp_path);
    }
}
#endif

void destroyScreenObj(dong_scene3d_t* scene, dong_screen3d_t* scr) {
    if (!scr) return;
    if (scr->script) {
        dong_script_v2_destroy(scr->script);
        scr->script = nullptr;
    }
    if (scene && scene->ctx) {
        if (scr->target != DONG_INVALID_RENDER_TARGET_V2) {
            dong_render_ctx_v2_destroy_target(scene->ctx, scr->target);
            scr->target = DONG_INVALID_RENDER_TARGET_V2;
        }
        if (scr->view) {
            (void)dong_render_ctx_v2_detach_view(scene->ctx, scr->view);
        }
    }
    if (scr->view) {
        dong_view_v2_destroy(scr->view);
        scr->view = nullptr;
    }
    delete scr;
}

} // namespace

extern "C" {

DONG_APPCORE_API dong_scene3d_t* dong_scene3d_create(dong_app_t* app) {
    if (!app) return nullptr;
    DongRenderContextV2* ctx = dong_app_get_render_context(app);
    if (!ctx) return nullptr;

#if defined(DONG_ENABLE_VULKAN)
    auto* vk_ops = static_cast<VulkanOpsV2*>(dong_app_get_gpu_device(app));
#else
    void* vk_ops = nullptr;
#endif
#if defined(__APPLE__) && defined(DONG_ENABLE_METAL)
    auto* mtl_ops = static_cast<MetalOpsV2*>(dong_render_ctx_v2_get_metal_ops(ctx));
#else
    void* mtl_ops = nullptr;
#endif

#if defined(DONG_ENABLE_VULKAN) || (defined(__APPLE__) && defined(DONG_ENABLE_METAL))
    if (!vk_ops && !mtl_ops) return nullptr;

    auto* scene = new dong_scene3d_t();
    scene->app = app;
    scene->ctx = ctx;
#if defined(DONG_ENABLE_VULKAN)
    scene->vk_ops = vk_ops;
#endif
#if defined(__APPLE__) && defined(DONG_ENABLE_METAL)
    scene->mtl_ops = mtl_ops;
#endif
    dong::appcore_v2::setImeCaretProvider(app, &sceneImeCaretProvider, scene);
    const char* backend_name = vk_ops ? "Vulkan" : (mtl_ops ? "Metal" : "none");
    std::printf("[Scene3D/v2] Created (shared %s context: %s)\n",
                backend_name,
                dong_render_ctx_v2_device_name(ctx));
    return scene;
#else
    (void)vk_ops;
    (void)mtl_ops;
    return nullptr;
#endif
}

DONG_APPCORE_API void dong_scene3d_destroy(dong_scene3d_t* scene) {
    if (!scene) return;
    if (scene->app) {
        dong::appcore_v2::setImeCaretProvider(scene->app, nullptr, nullptr);
    }
    for (dong_screen3d_t* scr : scene->screens) {
        destroyScreenObj(scene, scr);
    }
    scene->screens.clear();

    for (dong_overlay_t* ov : scene->overlays) {
        if (ov) {
            dong_overlay_destroy(ov);
        }
    }
    scene->overlays.clear();

    if (scene->ctx && scene->world_rt != DONG_INVALID_RENDER_TARGET_V2) {
        dong_render_ctx_v2_destroy_target(scene->ctx, scene->world_rt);
        scene->world_rt = DONG_INVALID_RENDER_TARGET_V2;
    }
    delete scene;
}

DONG_APPCORE_API dong_screen3d_t* dong_scene3d_add_screen(
    dong_scene3d_t* scene,
    const dong_screen3d_config_t* config) {
    if (!scene || !config || !scene->ctx) return nullptr;

    auto* scr = new dong_screen3d_t();
    scr->owner = scene;
    scr->tex_width = (config->width > 0u) ? config->width : 800u;
    scr->tex_height = (config->height > 0u) ? config->height : 600u;
    scr->screen_width = (config->screen_width > 0.0f) ? config->screen_width : 4.0f;
    scr->screen_height = (config->screen_height > 0.0f) ? config->screen_height : 3.0f;
    scr->pos_x = config->pos_x;
    scr->pos_y = config->pos_y;
    scr->pos_z = config->pos_z;
    scr->yaw = config->yaw;
    scr->pitch = config->pitch;
    scr->mipmap_dirty = true;

    scr->view = dong_view_v2_create(scr->tex_width, scr->tex_height);
    if (!scr->view) {
        delete scr;
        return nullptr;
    }
    if (dong_render_ctx_v2_attach_view(scene->ctx, scr->view) != DONG_RESULT_OK) {
        dong_view_v2_destroy(scr->view);
        delete scr;
        return nullptr;
    }
    scr->target = dong_render_ctx_v2_create_target_mipmapped(scene->ctx, scr->tex_width, scr->tex_height);
    if (scr->target == DONG_INVALID_RENDER_TARGET_V2) {
        destroyScreenObj(scene, scr);
        return nullptr;
    }

    const std::string base_root =
        (config->resource_root && config->resource_root[0])
            ? std::string(config->resource_root)
            : scene->resource_root;

    if (config->html_file && config->html_file[0]) {
        const std::string full_path = joinPath(base_root, config->html_file);
        std::string file_dir;
        dong::appcore_v2::extractDirFromPath(full_path.c_str(), file_dir);
        scr->resource_root = !file_dir.empty() ? file_dir : base_root;
        scr->debug_name = config->html_file;

        if (!scr->resource_root.empty()) {
            DongStringView rsv{scr->resource_root.c_str(), scr->resource_root.size()};
            (void)dong_view_v2_set_resource_root(scr->view, rsv);
        }

        std::string html;
        if (dong::appcore_v2::readWholeFileVfs(full_path.c_str(), html)) {
            DongStringView hsv{html.c_str(), html.size()};
            if (dong_view_v2_load_html(scr->view, hsv) == DONG_RESULT_OK) {
                scr->script = dong_script_v2_create(scr->view, scr->debug_name.c_str());
                if (scr->script) {
                    (void)dong_script_v2_load_scripts_from_view(scr->script, scr->view);
                }
            }
        } else {
            std::fprintf(stderr, "[Scene3D/v2] Warning: Failed to open %s\n", full_path.c_str());
        }
    } else if (config->html_content && config->html_content[0]) {
        scr->resource_root = base_root;
        scr->debug_name = "inline";
        if (!scr->resource_root.empty()) {
            DongStringView rsv{scr->resource_root.c_str(), scr->resource_root.size()};
            (void)dong_view_v2_set_resource_root(scr->view, rsv);
        }
        DongStringView hsv{config->html_content, std::strlen(config->html_content)};
        if (dong_view_v2_load_html(scr->view, hsv) == DONG_RESULT_OK) {
            scr->script = dong_script_v2_create(scr->view, "inline");
            if (scr->script) {
                (void)dong_script_v2_load_scripts_from_view(scr->script, scr->view);
            }
        }
    }

    refreshScreenTranslucency(scr);
    scene->screens.push_back(scr);
    scene->dirty = true;
    return scr;
}

DONG_APPCORE_API dong_screen3d_t* dong_scene3d_add_screen_simple(
    dong_scene3d_t* scene,
    const char* html_file,
    uint32_t width, uint32_t height,
    float pos_x, float pos_y, float pos_z) {
    dong_screen3d_config_t cfg{};
    cfg.html_file = html_file;
    cfg.width = width;
    cfg.height = height;
    cfg.pos_x = pos_x;
    cfg.pos_y = pos_y;
    cfg.pos_z = pos_z;
    return dong_scene3d_add_screen(scene, &cfg);
}

DONG_APPCORE_API void dong_scene3d_remove_screen(dong_scene3d_t* scene, dong_screen3d_t* screen) {
    if (!scene || !screen) return;
    const int n = screenCount(scene);
    for (int i = 0; i < n; ++i) {
        if (scene->screens[static_cast<size_t>(i)] == screen) {
            destroyScreenObj(scene, screen);
            scene->screens.erase(scene->screens.begin() + i);
            if (scene->hovered_idx == i) scene->hovered_idx = -1;
            else if (scene->hovered_idx > i) --scene->hovered_idx;
            if (scene->focused_idx == i) scene->focused_idx = -1;
            else if (scene->focused_idx > i) --scene->focused_idx;
            if (scene->pressed_idx == i) scene->pressed_idx = -1;
            else if (scene->pressed_idx > i) --scene->pressed_idx;
            scene->dirty = true;
            break;
        }
    }
}

DONG_APPCORE_API int dong_scene3d_get_screen_count(dong_scene3d_t* scene) {
    return screenCount(scene);
}

DONG_APPCORE_API dong_screen3d_t* dong_scene3d_get_screen(dong_scene3d_t* scene, int index) {
    return (scene && index >= 0 && index < screenCount(scene))
               ? scene->screens[static_cast<size_t>(index)]
               : nullptr;
}

DONG_APPCORE_API void dong_screen3d_set_position(dong_screen3d_t* screen, float x, float y, float z) {
    if (!screen) return;
    screen->pos_x = x;
    screen->pos_y = y;
    screen->pos_z = z;
    if (screen->owner) screen->owner->dirty = true;
}

DONG_APPCORE_API void dong_screen3d_set_yaw(dong_screen3d_t* screen, float yaw) {
    if (!screen) return;
    screen->yaw = yaw;
    if (screen->owner) screen->owner->dirty = true;
}

DONG_APPCORE_API void dong_screen3d_set_pitch(dong_screen3d_t* screen, float pitch) {
    if (!screen) return;
    screen->pitch = pitch;
    if (screen->owner) screen->owner->dirty = true;
}

DONG_APPCORE_API int dong_screen3d_eval_script(dong_screen3d_t* screen, const char* script) {
    (void)screen;
    (void)script;
    // Legacy no-op: Dong v2 has no QuickJS runtime.
    // Use dong_screen3d_get_view() with dong_dom_* / dong_style_* C ABI or attached tsfg scripts.
    return 0;
}

DONG_APPCORE_API void* dong_screen3d_get_view(dong_screen3d_t* screen) {
    return screen ? static_cast<void*>(screen->view) : nullptr;
}

DONG_APPCORE_API dong_overlay_t* dong_scene3d_add_overlay(
    dong_scene3d_t* scene,
    const char* html_content,
    uint32_t width, uint32_t height) {
    if (!scene) return nullptr;
    dong_overlay_t* ov = dong_overlay_create(scene->app, width, height);
    if (!ov) return nullptr;
    if (!scene->resource_root.empty()) {
        dong_overlay_set_resource_root(ov, scene->resource_root.c_str());
    }
    if (html_content && html_content[0]) {
        (void)dong_overlay_load_html(ov, html_content);
    }
    scene->overlays.push_back(ov);
    scene->dirty = true;
    return ov;
}

DONG_APPCORE_API dong_overlay_t* dong_scene3d_add_overlay_file(
    dong_scene3d_t* scene,
    const char* html_file,
    uint32_t width, uint32_t height) {
    if (!scene || !html_file || !html_file[0]) {
        return nullptr;
    }
    const std::string full_path = joinPath(scene->resource_root, html_file);
    std::string html;
    if (!dong::appcore_v2::readWholeFileVfs(full_path.c_str(), html)) {
        std::fprintf(stderr, "[Scene3D/v2] Warning: Failed to open overlay %s\n", full_path.c_str());
        return nullptr;
    }
    dong_overlay_t* ov = dong_overlay_create(scene->app, width, height);
    if (!ov) return nullptr;

    std::string dir;
    dong::appcore_v2::extractDirFromPath(full_path.c_str(), dir);
    if (!dir.empty()) {
        dong_overlay_set_resource_root(ov, dir.c_str());
    } else if (!scene->resource_root.empty()) {
        dong_overlay_set_resource_root(ov, scene->resource_root.c_str());
    }
    if (!dong_overlay_load_html(ov, html.c_str())) {
        dong_overlay_destroy(ov);
        return nullptr;
    }
    scene->overlays.push_back(ov);
    scene->dirty = true;
    return ov;
}

DONG_APPCORE_API dong_overlay_t* dong_scene3d_get_overlay(dong_scene3d_t* scene, int index) {
    return (scene && index >= 0 && index < overlayCount(scene))
               ? scene->overlays[static_cast<size_t>(index)]
               : nullptr;
}

DONG_APPCORE_API int dong_scene3d_get_overlay_count(dong_scene3d_t* scene) {
    return overlayCount(scene);
}

DONG_APPCORE_API dong_screen3d_t* dong_scene3d_handle_input(dong_scene3d_t* scene) {
    (void)scene;
    return nullptr;
}

DONG_APPCORE_API void dong_scene3d_process_event(dong_scene3d_t* scene, const dong_app_event_t* event) {
    if (!scene || !event) return;

    uint32_t w = 0u, h = 0u;
    dong_app_get_size(scene->app, &w, &h);
    scene->dirty = true;

    switch (event->type) {
        case DONG_APP_EVENT_WINDOW_RESIZED:
            for (dong_overlay_t* ov : scene->overlays) {
                dong::appcore_v2::resizeOverlayIfAuto(
                    ov, event->window_resized.width, event->window_resized.height);
            }
            break;

        case DONG_APP_EVENT_MOUSE_MOVE:
            if (!scene->right_mouse_down) {
                updateHoverFromMouse(scene, event->mouse_move.x, event->mouse_move.y, w, h);
            }
            break;

        case DONG_APP_EVENT_MOUSE_BUTTON: {
            const int32_t btn = event->mouse_button.button;
            const int pressed = event->mouse_button.pressed ? 1 : 0;
            const int32_t mx = event->mouse_button.x;
            const int32_t my = event->mouse_button.y;

            if (btn == 3) { // Right mouse button: camera look
                scene->right_mouse_down = pressed;
                scene->last_drag_x = kMouseCoordUnset;
                scene->last_drag_y = kMouseCoordUnset;
                break;
            }

            if (pressed) {
                const int ov_idx = pickHitOverlay(scene, mx, my);
                if (ov_idx >= 0) {
                    scene->pressed_overlay_idx = ov_idx;
                    scene->focused_overlay_idx = ov_idx;
                    scene->focused_idx = -1;
                    scene->pressed_idx = -1;
                    for (dong_screen3d_t* scr : scene->screens) {
                        if (scr) scr->focused = 0;
                    }
                    dong_overlay_t* ov = scene->overlays[static_cast<size_t>(ov_idx)];
                    dong_overlay_send_mouse_move(ov, mx, my);
                    dong_overlay_send_mouse_button(ov, btn, 1);
                    break;
                }
                scene->pressed_overlay_idx = -1;
                scene->focused_overlay_idx = -1;
                updateHoverFromMouse(scene, mx, my, w, h);
                if (scene->hovered_idx >= 0 && scene->hovered_idx < screenCount(scene)) {
                    dong_screen3d_t* scr = scene->screens[static_cast<size_t>(scene->hovered_idx)];
                    scene->focused_idx = scene->hovered_idx;
                    scene->pressed_idx = scene->hovered_idx;
                    const int n = screenCount(scene);
                    for (int i = 0; i < n; ++i) {
                        if (scene->screens[static_cast<size_t>(i)]) {
                            scene->screens[static_cast<size_t>(i)]->focused = (i == scene->focused_idx) ? 1 : 0;
                        }
                    }
                    if (scr && scr->view) {
                        const int32_t w3c_btn = dong::appcore_v2::translateAppMouseButtonToW3c(btn);
                        (void)dong_view_v2_send_mouse_move(scr->view, scr->mouse_x, scr->mouse_y);
                        (void)dong_view_v2_send_mouse_button(scr->view, w3c_btn, 1, scr->mouse_x, scr->mouse_y);
                    }
                } else {
                    scene->focused_idx = -1;
                    scene->pressed_idx = -1;
                    for (dong_screen3d_t* scr : scene->screens) {
                        if (scr) scr->focused = 0;
                    }
                }
            } else {
                if (scene->pressed_overlay_idx >= 0 && scene->pressed_overlay_idx < overlayCount(scene)) {
                    dong_overlay_t* ov = scene->overlays[static_cast<size_t>(scene->pressed_overlay_idx)];
                    dong_overlay_send_mouse_move(ov, mx, my);
                    dong_overlay_send_mouse_button(ov, btn, 0);
                    scene->pressed_overlay_idx = -1;
                    break;
                }
                updateHoverFromMouse(scene, mx, my, w, h);
                const int target = (scene->pressed_idx >= 0) ? scene->pressed_idx : scene->hovered_idx;
                if (target >= 0 && target < screenCount(scene)) {
                    dong_screen3d_t* scr = scene->screens[static_cast<size_t>(target)];
                    if (scr && scr->view) {
                        const int32_t w3c_btn = dong::appcore_v2::translateAppMouseButtonToW3c(btn);
                        if (scene->pressed_idx >= 0 && scene->hovered_idx != scene->pressed_idx) {
                            // Dragged outside the originally pressed 3D screen: release off-screen to avoid false click.
                            (void)dong_view_v2_send_mouse_move(scr->view, -1, -1);
                            (void)dong_view_v2_send_mouse_button(scr->view, w3c_btn, 0, -1, -1);
                        } else {
                            (void)dong_view_v2_send_mouse_button(scr->view, w3c_btn, 0, scr->mouse_x, scr->mouse_y);
                        }
                    }
                }
                scene->pressed_idx = -1;
            }
            break;
        }

        case DONG_APP_EVENT_MOUSE_WHEEL: {
            const int32_t mx = event->mouse_wheel.x;
            const int32_t my = event->mouse_wheel.y;
            const float dx = event->mouse_wheel.delta_x * dong::appcore_v2::kWheelPxPerNotch;
            const float dy = event->mouse_wheel.delta_y * dong::appcore_v2::kWheelPxPerNotch;
            const int ov_idx = pickHitOverlay(scene, mx, my);
            if (ov_idx >= 0) {
                dong_overlay_t* ov = scene->overlays[static_cast<size_t>(ov_idx)];
                dong_overlay_send_mouse_move(ov, mx, my);
                dong_overlay_send_mouse_wheel(ov, dx, dy);
                break;
            }
            updateHoverFromMouse(scene, mx, my, w, h);
            if (scene->hovered_idx >= 0 && scene->hovered_idx < screenCount(scene)) {
                dong_screen3d_t* scr = scene->screens[static_cast<size_t>(scene->hovered_idx)];
                if (scr && scr->view) {
                    (void)dong_view_v2_send_mouse_wheel(scr->view, scr->mouse_x, scr->mouse_y, dx, dy);
                }
            }
            break;
        }

        case DONG_APP_EVENT_KEY: {
            const bool typing = (dong_scene3d_is_text_input_focused(scene) != 0);
            // Block WASD/QE/Space camera flight while typing into an <input>/<textarea>; always allow key-up release.
            if (!typing || !event->key.pressed) {
                updateCameraKey(scene, event->key.key_code, event->key.pressed);
            }
            if (scene->focused_overlay_idx >= 0 && scene->focused_overlay_idx < overlayCount(scene)) {
                dong_overlay_send_key(scene->overlays[static_cast<size_t>(scene->focused_overlay_idx)],
                                      event->key.key_code, event->key.pressed);
            } else if (scene->focused_idx >= 0 && scene->focused_idx < screenCount(scene)) {
                dong_screen3d_t* scr = scene->screens[static_cast<size_t>(scene->focused_idx)];
                if (scr && scr->view) {
                    (void)dong_view_v2_send_key(
                        scr->view,
                        dong::appcore_v2::translateAppKeyToHid(event->key.key_code),
                        event->key.pressed);
                }
            }
            break;
        }

        case DONG_APP_EVENT_TEXT:
            if (event->text.text && event->text.text[0]) {
                if (scene->focused_overlay_idx >= 0 && scene->focused_overlay_idx < overlayCount(scene)) {
                    dong_overlay_send_text(scene->overlays[static_cast<size_t>(scene->focused_overlay_idx)],
                                           event->text.text);
                } else if (scene->focused_idx >= 0 && scene->focused_idx < screenCount(scene)) {
                    dong_screen3d_t* scr = scene->screens[static_cast<size_t>(scene->focused_idx)];
                    if (scr && scr->view) {
                        DongStringView sv{event->text.text, std::strlen(event->text.text)};
                        (void)dong_view_v2_send_text(scr->view, sv);
                    }
                }
            }
            break;

        case DONG_APP_EVENT_TEXT_EDITING:
            if (scene->focused_overlay_idx >= 0 && scene->focused_overlay_idx < overlayCount(scene)) {
                dong_overlay_send_text_editing(
                    scene->overlays[static_cast<size_t>(scene->focused_overlay_idx)],
                    event->text_editing.text,
                    event->text_editing.cursor,
                    event->text_editing.selection_length);
            } else if (scene->focused_idx >= 0 && scene->focused_idx < screenCount(scene)) {
                dong_screen3d_t* scr = scene->screens[static_cast<size_t>(scene->focused_idx)];
                if (scr && scr->view) {
                    if (event->text_editing.text && event->text_editing.text[0]) {
                        DongStringView sv{event->text_editing.text, std::strlen(event->text_editing.text)};
                        (void)dong_view_v2_set_text_composition(
                            scr->view, sv, event->text_editing.cursor, event->text_editing.selection_length);
                    } else {
                        (void)dong_view_v2_clear_text_composition(scr->view);
                    }
                }
            }
            break;

        default:
            break;
    }
}

DONG_APPCORE_API void dong_scene3d_update(dong_scene3d_t* scene, float dt) {
    if (!scene) return;

    updateCameraControls(scene, dt);

    for (dong_screen3d_t* scr : scene->screens) {
        if (scr && scr->view) {
            (void)dong_view_v2_tick(scr->view, static_cast<double>(dt));
            if (scr->script) {
                (void)dong_script_v2_tick_view(scr->script, scr->view, dt * 1000.0f);
            }
        }
        if (renderScreenIfNeeded(scene, scr)) {
            scene->dirty = true;
        }
    }

    for (dong_overlay_t* ov : scene->overlays) {
        if (dong::appcore_v2::updateOverlayAndCheckDirty(ov, dt)) {
            scene->dirty = true;
        }
    }
}

DONG_APPCORE_API void dong_scene3d_render(dong_scene3d_t* scene) {
#if !defined(DONG_ENABLE_VULKAN) && !(defined(__APPLE__) && defined(DONG_ENABLE_METAL))
    (void)scene;
    return;
#else
    if (!scene || !scene->ctx) return;
    bool has_backend = false;
#if defined(DONG_ENABLE_VULKAN)
    if (scene->vk_ops) has_backend = true;
#endif
#if defined(__APPLE__) && defined(DONG_ENABLE_METAL)
    if (scene->mtl_ops) has_backend = true;
#endif
    if (!has_backend) return;

    auto hasSurfaceAndPresent = [&]() -> bool {
        if (dong_app_is_headless(scene->app)) return false;
#if defined(DONG_ENABLE_VULKAN)
        if (scene->vk_ops && scene->vk_ops->hasSwapchain()) {
            return scene->vk_ops->presentTexture(scene->world_rt);
        }
#endif
#if defined(__APPLE__) && defined(DONG_ENABLE_METAL)
        if (scene->mtl_ops && scene->mtl_ops->hasSurface()) {
            return scene->mtl_ops->presentTexture(scene->world_rt);
        }
#endif
        return false;
    };

    if (dong::appcore_v2::isWindowMinimized(scene->app)) {
        return;
    }

    uint32_t lw = 0u, lh = 0u;
    dong_app_get_size(scene->app, &lw, &lh);
    uint32_t pw = 0u, ph = 0u;
    dong::appcore_v2::getPhysicalSize(scene->app, &pw, &ph);
    if (pw == 0u || ph == 0u) {
        pw = lw;
        ph = lh;
    }
    if (pw == 0u || ph == 0u) return;

    const float dpi_scale = dong_app_get_dpi_scale(scene->app);

    if (!ensureWorldTarget(scene, pw, ph)) return;

    // Ensure every screen & overlay has rendered at least once even if render() is called before update().
    for (dong_screen3d_t* scr : scene->screens) {
        if (scr && !scr->rendered_once && scr->view) {
            (void)dong_view_v2_tick(scr->view, 0.0);
            if (scr->script) {
                (void)dong_script_v2_tick_view(scr->script, scr->view, 0.0f);
            }
        }
        if (renderScreenIfNeeded(scene, scr)) {
            scene->dirty = true;
        }
    }
    for (dong_overlay_t* ov : scene->overlays) {
        if (dong::appcore_v2::updateOverlayAndCheckDirty(ov, 0.0f)) {
            scene->dirty = true;
        }
    }

    const char* dump_dir = std::getenv("DONG_GPU_DUMP_WORLD_DIR");
    const bool want_dump_env = (dump_dir && dump_dir[0] != '\0');
    const bool force_present = dong::appcore_v2::consumeForceRedraw(scene->app);
    if (scene->world_rendered_once && !scene->dirty && !want_dump_env) {
        if (force_present && hasSurfaceAndPresent()) {
            dong::appcore_v2::notifyFramePresented(scene->app);
        }
        return;
    }

    const dong_mat4_t vp = buildCameraVp(scene, pw, ph);

    scene->frame_quads.clear();
    scene->frame_quads.reserve(scene->screens.size() + 1u);

    // 1. Studio floor grid first.
    {
        const dong_mat4_t floor_model = dong_mat4_multiply(
            dong_mat4_translate(0.0f, 0.0f, -14.0f),
            dong_mat4_multiply(dong_mat4_rotate_x(-DONG_PI * 0.5f),
                               dong_mat4_scale(80.0f, 80.0f, 1.0f)));
        const dong_mat4_t floor_mvp = dong_mat4_multiply(vp, floor_model);
        Scene3DQuadDrawV2 fq{};
        fq.texture = dong::gpu_backend::v2::kInvalidGpuHandleV2;
        std::memcpy(fq.mvp, floor_mvp.m, sizeof(fq.mvp));
        std::memcpy(fq.model, floor_model.m, sizeof(fq.model));
        fq.color[0] = fq.color[1] = fq.color[2] = fq.color[3] = 1.0f;
        fq.highlighted = false;
        fq.is_floor_grid = true;
        setQuadTranslucent(fq, false);
        setQuadMipmapsDirty(fq, false);
        scene->frame_quads.push_back(fq);
    }

    // 2. Partition opaque screens (depth-write ON, front-to-back) vs translucent screens (depth-read-only, back-to-front).
    struct SortedScreen {
        dong_screen3d_t* scr;
        dong_mat4_t model;
        dong_mat4_t mvp;
        float ndc_z;
    };
    std::vector<SortedScreen> opaque_screens;
    std::vector<SortedScreen> translucent_screens;
    opaque_screens.reserve(scene->screens.size());
    translucent_screens.reserve(scene->screens.size());

    for (dong_screen3d_t* scr : scene->screens) {
        if (!scr || scr->target == DONG_INVALID_RENDER_TARGET_V2) continue;
        const dong_mat4_t scale = dong_mat4_scale(scr->screen_width, scr->screen_height, 1.0f);
        const dong_mat4_t rot = dong_mat4_multiply(
            dong_mat4_rotate_y(scr->yaw), dong_mat4_rotate_x(scr->pitch));
        const dong_mat4_t trans = dong_mat4_translate(scr->pos_x, scr->pos_y, scr->pos_z);
        const dong_mat4_t model = dong_mat4_multiply(trans, dong_mat4_multiply(rot, scale));
        const dong_mat4_t mvp = dong_mat4_multiply(vp, model);
        const float cz = mvp.m[14];
        const float cw = mvp.m[15];
        const float ndc_z = (std::fabs(cw) > 1e-5f) ? (cz / cw) : 1.0f;

        SortedScreen entry{scr, model, mvp, ndc_z};
        if (scr->translucent) {
            translucent_screens.push_back(entry);
        } else {
            opaque_screens.push_back(entry);
        }
    }

    std::stable_sort(opaque_screens.begin(), opaque_screens.end(),
                     [](const SortedScreen& a, const SortedScreen& b) { return a.ndc_z < b.ndc_z; });
    std::stable_sort(translucent_screens.begin(), translucent_screens.end(),
                     [](const SortedScreen& a, const SortedScreen& b) { return a.ndc_z > b.ndc_z; });

    auto emitScreen = [&](const SortedScreen& entry) {
        const dong_screen3d_t* scr = entry.scr;
        Scene3DQuadDrawV2 q{};
        q.texture = scr->target;
        std::memcpy(q.mvp, entry.mvp.m, sizeof(q.mvp));
        std::memcpy(q.model, entry.model.m, sizeof(q.model));
        q.color[0] = q.color[1] = q.color[2] = q.color[3] = scr->alpha;
        q.highlighted = (scr->hovered != 0);
        q.is_floor_grid = false;
        setQuadTranslucent(q, scr->translucent);
        setQuadMipmapsDirty(q, scr->mipmap_dirty);
        scene->frame_quads.push_back(q);
    };

    for (const SortedScreen& e : opaque_screens) {
        emitScreen(e);
    }
    for (const SortedScreen& e : translucent_screens) {
        emitScreen(e);
    }

    scene->frame_overlays.clear();
    scene->frame_overlays.reserve(scene->overlays.size());
    for (dong_overlay_t* ov : scene->overlays) {
        DongRenderTargetV2 ov_target = DONG_INVALID_RENDER_TARGET_V2;
        float ox = 0.0f, oy = 0.0f, ow = 0.0f, oh = 0.0f, opacity = 1.0f;
        bool enabled = false;
        if (dong::appcore_v2::getOverlayDrawInfo(
                ov, ov_target, ox, oy, ow, oh, opacity, enabled) &&
            enabled) {
            Scene3DOverlayDrawV2 od{};
            od.texture = ov_target;
            od.x = ox * dpi_scale;
            od.y = oy * dpi_scale;
            od.w = ow * dpi_scale;
            od.h = oh * dpi_scale;
            od.opacity = opacity;
            scene->frame_overlays.push_back(od);
        }
    }

    Scene3DPassDescV2 pass{};
    pass.width = pw;
    pass.height = ph;
    pass.bg_color[0] = scene->bg_r;
    pass.bg_color[1] = scene->bg_g;
    pass.bg_color[2] = scene->bg_b;
    pass.bg_color[3] = scene->bg_a;
    pass.depth_test = (scene->depth_test_enabled != 0);
    pass.quads = scene->frame_quads.data();
    pass.quad_count = scene->frame_quads.size();
    pass.overlays = scene->frame_overlays.empty() ? nullptr : scene->frame_overlays.data();
    pass.overlay_count = scene->frame_overlays.size();

    bool rendered = false;
#if defined(DONG_ENABLE_VULKAN)
    if (scene->vk_ops) {
        rendered = scene->vk_ops->renderScene3DFrame(scene->world_rt, pass);
    }
#endif
#if defined(__APPLE__) && defined(DONG_ENABLE_METAL)
    if (!rendered && scene->mtl_ops) {
        rendered = scene->mtl_ops->renderScene3DFrame(scene->world_rt, pass);
    }
#endif

    if (rendered) {
        for (dong_screen3d_t* scr : scene->screens) {
            if (scr) scr->mipmap_dirty = false;
        }
        scene->world_rendered_once = true;
        scene->dirty = false;
        dong::appcore_v2::setLastPresentedTarget(scene->app, scene->world_rt);

        if (want_dump_env) {
            maybeDumpWorldEnv(scene);
        }

        if (!dong_app_is_headless(scene->app)) {
            bool swap_active = false;
#if defined(DONG_ENABLE_VULKAN)
            if (scene->vk_ops && scene->vk_ops->hasSwapchain()) swap_active = true;
#endif
#if defined(__APPLE__) && defined(DONG_ENABLE_METAL)
            if (scene->mtl_ops && scene->mtl_ops->hasSurface()) swap_active = true;
#endif
            if (swap_active) {
                if (hasSurfaceAndPresent()) {
                    dong::appcore_v2::notifyFramePresented(scene->app);
                }
            } else {
                dong::appcore_v2::notifyFramePresented(scene->app);
            }
        } else {
            dong::appcore_v2::notifyFramePresented(scene->app);
        }
    }
#endif
}

DONG_APPCORE_API void dong_scene3d_get_camera_position(dong_scene3d_t* s, float* x, float* y, float* z) {
    if (!s) return;
    if (x) *x = s->cam_x;
    if (y) *y = s->cam_y;
    if (z) *z = s->cam_z;
}

DONG_APPCORE_API void dong_scene3d_set_camera_position(dong_scene3d_t* s, float x, float y, float z) {
    if (!s) return;
    s->cam_x = x;
    s->cam_y = y;
    s->cam_z = z;
    s->dirty = true;
}

DONG_APPCORE_API void dong_scene3d_get_camera_rotation(dong_scene3d_t* s, float* yaw, float* pitch) {
    if (!s) return;
    if (yaw) *yaw = s->cam_yaw;
    if (pitch) *pitch = s->cam_pitch;
}

DONG_APPCORE_API void dong_scene3d_set_camera_rotation(dong_scene3d_t* s, float yaw, float pitch) {
    if (!s) return;
    s->cam_yaw = yaw;
    s->cam_pitch = pitch;
    s->dirty = true;
}

DONG_APPCORE_API void dong_scene3d_set_camera_controls_enabled(dong_scene3d_t* s, int enabled) {
    if (s) s->cam_controls_enabled = enabled ? 1 : 0;
}

DONG_APPCORE_API void dong_scene3d_set_camera_speed(dong_scene3d_t* s, float speed) {
    if (s) s->cam_speed = speed;
}

DONG_APPCORE_API void dong_scene3d_set_camera_sensitivity(dong_scene3d_t* s, float sensitivity) {
    if (s) s->cam_sensitivity = sensitivity;
}

DONG_APPCORE_API void dong_scene3d_set_background_color(dong_scene3d_t* s, float r, float g, float b, float a) {
    if (!s) return;
    s->bg_r = r;
    s->bg_g = g;
    s->bg_b = b;
    s->bg_a = a;
    s->dirty = true;
}

DONG_APPCORE_API void dong_scene3d_set_depth_test_enabled(dong_scene3d_t* s, int enabled) {
    if (!s) return;
    s->depth_test_enabled = enabled ? 1 : 0;
    s->dirty = true;
}

DONG_APPCORE_API void dong_scene3d_set_resource_root(dong_scene3d_t* s, const char* root) {
    if (!s || !root) return;
    s->resource_root = root;
}

DONG_APPCORE_API void dong_scene3d_arrange_screens(dong_scene3d_t* scene,
                                                   float spacing_x,
                                                   float spacing_y,
                                                   int max_per_row) {
    const int count = screenCount(scene);
    if (!scene || count <= 0) return;
    if (spacing_x <= 0.0f) spacing_x = 4.0f;
    if (spacing_y <= 0.0f) spacing_y = 2.8f;
    if (max_per_row <= 0) max_per_row = 5;

    const int total_rows = (count + max_per_row - 1) / max_per_row;
    const float base_y = 5.5f - static_cast<float>(total_rows - 1) * spacing_y * 0.5f;

    for (int i = 0; i < count; ++i) {
        dong_screen3d_t* scr = scene->screens[static_cast<size_t>(i)];
        if (!scr) continue;
        const int row = i / max_per_row;
        const int col = i % max_per_row;
        int screens_in_row = max_per_row;
        if (count - row * max_per_row < max_per_row) {
            screens_in_row = count - row * max_per_row;
        }
        const float row_width = static_cast<float>(screens_in_row - 1) * spacing_x;
        const float start_x = -row_width * 0.5f;

        scr->pos_x = start_x + static_cast<float>(col) * spacing_x;
        scr->pos_y = base_y + static_cast<float>(row) * spacing_y;
        scr->pos_z = -3.0f;
        scr->yaw = std::clamp(-scr->pos_x * 0.08f, -0.4f, 0.4f);
        scr->pitch = 0.0f;
    }
    scene->dirty = true;
}

DONG_APPCORE_API int dong_scene3d_dump_frame(dong_scene3d_t* scene, const char* path) {
    if (!scene || !scene->ctx || !path || !path[0]) return 0;
    if (!scene->world_rendered_once || scene->world_rt == DONG_INVALID_RENDER_TARGET_V2) {
        dong_scene3d_update(scene, 0.0f);
        dong_scene3d_render(scene);
    }
    if (scene->world_rt == DONG_INVALID_RENDER_TARGET_V2) return 0;

    const DongResult r = endsWithPng(path)
                             ? dong_render_ctx_v2_save_png(scene->ctx, scene->world_rt, path)
                             : dong_render_ctx_v2_save_bmp(scene->ctx, scene->world_rt, path);
    return (r == DONG_RESULT_OK) ? 1 : 0;
}

DONG_APPCORE_API int dong_scene3d_get_hovered_screen_index(dong_scene3d_t* scene) {
    return scene ? scene->hovered_idx : -1;
}

DONG_APPCORE_API int dong_scene3d_is_text_input_focused(dong_scene3d_t* scene) {
    if (!scene) return 0;
    if (scene->focused_overlay_idx >= 0 && scene->focused_overlay_idx < overlayCount(scene)) {
        DongView* v = dong_overlay_get_view(scene->overlays[static_cast<size_t>(scene->focused_overlay_idx)]);
        if (v && dong_view_v2_has_focused_text_input(v) != DONG_FALSE) return 1;
    }
    if (scene->focused_idx >= 0 && scene->focused_idx < screenCount(scene)) {
        dong_screen3d_t* scr = scene->screens[static_cast<size_t>(scene->focused_idx)];
        if (scr && scr->view && dong_view_v2_has_focused_text_input(scr->view) != DONG_FALSE) return 1;
    }
    return 0;
}

} // extern "C"
