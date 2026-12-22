// DongScene3D v2 Implementation - Shared DongRenderContextV2 + VulkanOpsV2 3D World + HUD Overlays.
// Zero SDL3, zero QuickJS, zero exceptions, zero RTTI.

#include "dong_scene3d.h"
#include "dong_math.h"
#include "dong_overlay.h"
#include "dong_render_v2.h"
#include "dong_script_v2.h"
#include "dong_view_v2.h"
#include "dong_gpu_vk_ops_v2.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using dong::gpu_backend::v2::Scene3DOverlayDrawV2;
using dong::gpu_backend::v2::Scene3DPassDescV2;
using dong::gpu_backend::v2::Scene3DQuadDrawV2;
using dong::gpu_backend::v2::VulkanOpsV2;

namespace dong::appcore_v2 {

uint32_t translateAppKeyToHid(uint32_t app_key) noexcept;
int32_t translateAppMouseButtonToW3c(int32_t app_btn) noexcept;
void setLastPresentedTarget(dong_app_t* app, DongRenderTargetV2 target) noexcept;
void notifyFramePresented(dong_app_t* app) noexcept;
bool isWindowMinimized(const dong_app_t* app) noexcept;
bool consumeForceRedraw(dong_app_t* app) noexcept;
void clearOverlayHover(dong_overlay_t* ov) noexcept;
bool getOverlayDrawInfo(dong_overlay_t* ov,
                        DongRenderTargetV2& out_target,
                        float& out_x,
                        float& out_y,
                        float& out_w,
                        float& out_h,
                        float& out_opacity,
                        bool& out_enabled) noexcept;
bool updateOverlayAndCheckDirty(dong_overlay_t* ov, float dt);
void resizeOverlayIfAuto(dong_overlay_t* ov, uint32_t width, uint32_t height);

} // namespace dong::appcore_v2

namespace {

constexpr int kMaxScreens = 64;
constexpr int kMaxOverlays = 8;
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

    int hovered = 0;
    int focused = 0;
    int32_t mouse_x = 0;
    int32_t mouse_y = 0;
    bool rendered_once = false;

    std::string resource_root;
    std::string debug_name;
};

struct dong_scene3d_t {
    dong_app_t* app = nullptr;
    DongRenderContextV2* ctx = nullptr;
    VulkanOpsV2* vk_ops = nullptr;

    DongRenderTargetV2 world_rt = DONG_INVALID_RENDER_TARGET_V2;
    uint32_t world_w = 0u;
    uint32_t world_h = 0u;
    bool world_rendered_once = false;

    dong_screen3d_t* screens[kMaxScreens]{};
    int screen_count = 0;

    dong_overlay_t* overlays[kMaxOverlays]{};
    int overlay_count = 0;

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
    const float clear_v = transparent_card ? 0.0f : 1.0f;
    const float clear_col[4] = {clear_v, clear_v, clear_v, clear_v};
    if (dong_render_ctx_v2_render_view(scene->ctx, scr->view, scr->target,
                                       clear_col, DONG_TRUE, nullptr) != DONG_RESULT_OK) {
        return false;
    }
    scr->rendered_once = true;
    return true;
}

DongRay makeMouseRay(const dong_scene3d_t* scene, int32_t mx, int32_t my, uint32_t w, uint32_t h) {
    DongRay ray{};
    ray.origin = dong_vec3(scene->cam_x, scene->cam_y, scene->cam_z);

    const float ndc_x = (2.0f * static_cast<float>(mx) / static_cast<float>(w)) - 1.0f;
    const float ndc_y = 1.0f - (2.0f * static_cast<float>(my) / static_cast<float>(h));
    const float aspect = static_cast<float>(w) / static_cast<float>(h);

    const dong_vec3_t eye = ray.origin;
    const dong_vec3_t fwd = dong_vec3(
        std::cos(scene->cam_pitch) * std::sin(scene->cam_yaw),
        std::sin(scene->cam_pitch),
        std::cos(scene->cam_pitch) * std::cos(scene->cam_yaw));
    const dong_vec3_t target = dong_vec3_add(eye, fwd);

    const dong_mat4_t view = dong_mat4_look_at(eye, target, dong_vec3(0.0f, 1.0f, 0.0f));
    const dong_mat4_t proj = dong_mat4_perspective(DONG_DEG_TO_RAD(60.0f), aspect, 0.1f, 1000.0f);
    const dong_mat4_t inv_vp = dong_mat4_inverse(dong_mat4_multiply(proj, view));

    const dong_vec4_t far4 = dong_mat4_transform(inv_vp, dong_vec4(ndc_x, ndc_y, 1.0f, 1.0f));
    dong_vec3_t far_p = eye;
    if (std::fabs(far4.w) > 1e-5f) {
        far_p = dong_vec3(far4.x / far4.w, far4.y / far4.w, far4.z / far4.w);
    }
    ray.dir = dong_vec3_normalize(dong_vec3_sub(far_p, eye));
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

    for (int i = 0; i < scene->screen_count; ++i) {
        const dong_screen3d_t* scr = scene->screens[i];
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
    for (int i = scene->overlay_count - 1; i >= 0; --i) {
        dong_overlay_t* ov = scene->overlays[i];
        if (ov && dong_overlay_hit_test(ov, x, y)) {
            return i;
        }
    }
    return -1;
}

void clearScreenHover(dong_scene3d_t* scene) {
    if (!scene) return;
    if (scene->hovered_idx >= 0 && scene->hovered_idx < scene->screen_count) {
        dong_screen3d_t* prev = scene->screens[scene->hovered_idx];
        if (prev && prev->view) {
            (void)dong_view_v2_send_mouse_move(prev->view, -1, -1);
        }
    }
    for (int i = 0; i < scene->screen_count; ++i) {
        if (scene->screens[i]) scene->screens[i]->hovered = 0;
    }
    scene->hovered_idx = -1;
}

void updateHoverFromMouse(dong_scene3d_t* scene, int32_t mx, int32_t my, uint32_t w, uint32_t h) {
    if (!scene || w == 0u || h == 0u) return;

    // Check enabled HUD overlays first!
    const int ov_idx = pickHitOverlay(scene, mx, my);
    if (ov_idx != scene->hovered_overlay_idx && scene->hovered_overlay_idx >= 0 &&
        scene->hovered_overlay_idx < scene->overlay_count) {
        dong::appcore_v2::clearOverlayHover(scene->overlays[scene->hovered_overlay_idx]);
    }
    if (ov_idx >= 0) {
        if (scene->hovered_idx >= 0) {
            clearScreenHover(scene);
        }
        scene->hovered_overlay_idx = ov_idx;
        dong_overlay_send_mouse_move(scene->overlays[ov_idx], mx, my);
        return;
    }
    scene->hovered_overlay_idx = -1;

    const DongRay ray = makeMouseRay(scene, mx, my, w, h);
    float u = 0.0f, v = 0.0f;
    const int hovered = pickHoveredScreen(scene, ray, u, v);

    if (hovered != scene->hovered_idx && scene->hovered_idx >= 0 &&
        scene->hovered_idx < scene->screen_count) {
        dong_screen3d_t* prev = scene->screens[scene->hovered_idx];
        if (prev && prev->view) {
            (void)dong_view_v2_send_mouse_move(prev->view, -1, -1);
        }
    }

    for (int i = 0; i < scene->screen_count; ++i) {
        if (scene->screens[i]) scene->screens[i]->hovered = (i == hovered) ? 1 : 0;
    }
    scene->hovered_idx = hovered;
    if (hovered < 0) return;

    dong_screen3d_t* scr = scene->screens[hovered];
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
    auto* vk_ops = static_cast<VulkanOpsV2*>(dong_app_get_gpu_device(app));
    if (!ctx || !vk_ops) return nullptr;

    auto* scene = new dong_scene3d_t();
    scene->app = app;
    scene->ctx = ctx;
    scene->vk_ops = vk_ops;
    std::printf("[Scene3D/v2] Created (shared Vulkan context: %s)\n",
                dong_render_ctx_v2_device_name(ctx));
    return scene;
}

DONG_APPCORE_API void dong_scene3d_destroy(dong_scene3d_t* scene) {
    if (!scene) return;
    for (int i = 0; i < scene->screen_count; ++i) {
        destroyScreenObj(scene, scene->screens[i]);
        scene->screens[i] = nullptr;
    }
    scene->screen_count = 0;

    for (int i = 0; i < scene->overlay_count; ++i) {
        if (scene->overlays[i]) {
            dong_overlay_destroy(scene->overlays[i]);
            scene->overlays[i] = nullptr;
        }
    }
    scene->overlay_count = 0;

    if (scene->ctx && scene->world_rt != DONG_INVALID_RENDER_TARGET_V2) {
        dong_render_ctx_v2_destroy_target(scene->ctx, scene->world_rt);
        scene->world_rt = DONG_INVALID_RENDER_TARGET_V2;
    }
    delete scene;
}

DONG_APPCORE_API dong_screen3d_t* dong_scene3d_add_screen(
    dong_scene3d_t* scene,
    const dong_screen3d_config_t* config) {
    if (!scene || !config || !scene->ctx || scene->screen_count >= kMaxScreens) return nullptr;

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
        extractDirFromPath(full_path.c_str(), file_dir);
        scr->resource_root = !file_dir.empty() ? file_dir : base_root;
        scr->debug_name = config->html_file;

        if (!scr->resource_root.empty()) {
            DongStringView rsv{scr->resource_root.c_str(), scr->resource_root.size()};
            (void)dong_view_v2_set_resource_root(scr->view, rsv);
        }

        std::string html;
        if (readWholeFile(full_path.c_str(), html)) {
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

    scene->screens[scene->screen_count++] = scr;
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
    for (int i = 0; i < scene->screen_count; ++i) {
        if (scene->screens[i] == screen) {
            destroyScreenObj(scene, screen);
            for (int j = i; j < scene->screen_count - 1; ++j) {
                scene->screens[j] = scene->screens[j + 1];
            }
            scene->screens[--scene->screen_count] = nullptr;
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
    return scene ? scene->screen_count : 0;
}

DONG_APPCORE_API dong_screen3d_t* dong_scene3d_get_screen(dong_scene3d_t* scene, int index) {
    return (scene && index >= 0 && index < scene->screen_count) ? scene->screens[index] : nullptr;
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
    // Dong v2 is zero-QuickJS; use dong_screen3d_get_view() + dong_dom_* C ABI instead.
    return 0;
}

DONG_APPCORE_API void* dong_screen3d_get_view(dong_screen3d_t* screen) {
    return screen ? static_cast<void*>(screen->view) : nullptr;
}

DONG_APPCORE_API dong_overlay_t* dong_scene3d_add_overlay(
    dong_scene3d_t* scene,
    const char* html_content,
    uint32_t width, uint32_t height) {
    if (!scene || scene->overlay_count >= kMaxOverlays) return nullptr;
    dong_overlay_t* ov = dong_overlay_create(scene->app, width, height);
    if (!ov) return nullptr;
    if (!scene->resource_root.empty()) {
        dong_overlay_set_resource_root(ov, scene->resource_root.c_str());
    }
    if (html_content && html_content[0]) {
        (void)dong_overlay_load_html(ov, html_content);
    }
    scene->overlays[scene->overlay_count++] = ov;
    scene->dirty = true;
    return ov;
}

DONG_APPCORE_API dong_overlay_t* dong_scene3d_add_overlay_file(
    dong_scene3d_t* scene,
    const char* html_file,
    uint32_t width, uint32_t height) {
    if (!scene || !html_file || !html_file[0] || scene->overlay_count >= kMaxOverlays) {
        return nullptr;
    }
    const std::string full_path = joinPath(scene->resource_root, html_file);
    std::string html;
    if (!readWholeFile(full_path.c_str(), html)) {
        std::fprintf(stderr, "[Scene3D/v2] Warning: Failed to open overlay %s\n", full_path.c_str());
        return nullptr;
    }
    dong_overlay_t* ov = dong_overlay_create(scene->app, width, height);
    if (!ov) return nullptr;

    std::string dir;
    extractDirFromPath(full_path.c_str(), dir);
    if (!dir.empty()) {
        dong_overlay_set_resource_root(ov, dir.c_str());
    } else if (!scene->resource_root.empty()) {
        dong_overlay_set_resource_root(ov, scene->resource_root.c_str());
    }
    if (!dong_overlay_load_html(ov, html.c_str())) {
        dong_overlay_destroy(ov);
        return nullptr;
    }
    scene->overlays[scene->overlay_count++] = ov;
    scene->dirty = true;
    return ov;
}

DONG_APPCORE_API dong_overlay_t* dong_scene3d_get_overlay(dong_scene3d_t* scene, int index) {
    return (scene && index >= 0 && index < scene->overlay_count) ? scene->overlays[index] : nullptr;
}

DONG_APPCORE_API int dong_scene3d_get_overlay_count(dong_scene3d_t* scene) {
    return scene ? scene->overlay_count : 0;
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
            for (int i = 0; i < scene->overlay_count; ++i) {
                dong::appcore_v2::resizeOverlayIfAuto(
                    scene->overlays[i], event->window_resized.width, event->window_resized.height);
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
                    for (int i = 0; i < scene->screen_count; ++i) {
                        if (scene->screens[i]) scene->screens[i]->focused = 0;
                    }
                    dong_overlay_send_mouse_move(scene->overlays[ov_idx], mx, my);
                    dong_overlay_send_mouse_button(scene->overlays[ov_idx], btn, 1);
                    break;
                }
                scene->pressed_overlay_idx = -1;
                scene->focused_overlay_idx = -1;
                updateHoverFromMouse(scene, mx, my, w, h);
                if (scene->hovered_idx >= 0 && scene->hovered_idx < scene->screen_count) {
                    dong_screen3d_t* scr = scene->screens[scene->hovered_idx];
                    scene->focused_idx = scene->hovered_idx;
                    scene->pressed_idx = scene->hovered_idx;
                    for (int i = 0; i < scene->screen_count; ++i) {
                        if (scene->screens[i]) scene->screens[i]->focused = (i == scene->focused_idx) ? 1 : 0;
                    }
                    if (scr && scr->view) {
                        const int32_t w3c_btn = dong::appcore_v2::translateAppMouseButtonToW3c(btn);
                        (void)dong_view_v2_send_mouse_move(scr->view, scr->mouse_x, scr->mouse_y);
                        (void)dong_view_v2_send_mouse_button(scr->view, w3c_btn, 1, scr->mouse_x, scr->mouse_y);
                    }
                } else {
                    scene->focused_idx = -1;
                    scene->pressed_idx = -1;
                    for (int i = 0; i < scene->screen_count; ++i) {
                        if (scene->screens[i]) scene->screens[i]->focused = 0;
                    }
                }
            } else {
                if (scene->pressed_overlay_idx >= 0 && scene->pressed_overlay_idx < scene->overlay_count) {
                    dong_overlay_t* ov = scene->overlays[scene->pressed_overlay_idx];
                    dong_overlay_send_mouse_move(ov, mx, my);
                    dong_overlay_send_mouse_button(ov, btn, 0);
                    scene->pressed_overlay_idx = -1;
                    break;
                }
                updateHoverFromMouse(scene, mx, my, w, h);
                const int target = (scene->pressed_idx >= 0) ? scene->pressed_idx : scene->hovered_idx;
                if (target >= 0 && target < scene->screen_count) {
                    dong_screen3d_t* scr = scene->screens[target];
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
            const float dx = event->mouse_wheel.delta_x * 48.0f;
            const float dy = event->mouse_wheel.delta_y * 48.0f;
            const int ov_idx = pickHitOverlay(scene, mx, my);
            if (ov_idx >= 0) {
                dong_overlay_send_mouse_move(scene->overlays[ov_idx], mx, my);
                dong_overlay_send_mouse_wheel(scene->overlays[ov_idx], dx, dy);
                break;
            }
            updateHoverFromMouse(scene, mx, my, w, h);
            if (scene->hovered_idx >= 0 && scene->hovered_idx < scene->screen_count) {
                dong_screen3d_t* scr = scene->screens[scene->hovered_idx];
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
            if (scene->focused_overlay_idx >= 0 && scene->focused_overlay_idx < scene->overlay_count) {
                dong_overlay_send_key(scene->overlays[scene->focused_overlay_idx],
                                      event->key.key_code, event->key.pressed);
            } else if (scene->focused_idx >= 0 && scene->focused_idx < scene->screen_count) {
                dong_screen3d_t* scr = scene->screens[scene->focused_idx];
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
                if (scene->focused_overlay_idx >= 0 && scene->focused_overlay_idx < scene->overlay_count) {
                    dong_overlay_send_text(scene->overlays[scene->focused_overlay_idx], event->text.text);
                } else if (scene->focused_idx >= 0 && scene->focused_idx < scene->screen_count) {
                    dong_screen3d_t* scr = scene->screens[scene->focused_idx];
                    if (scr && scr->view) {
                        DongStringView sv{event->text.text, std::strlen(event->text.text)};
                        (void)dong_view_v2_send_text(scr->view, sv);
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

    for (int i = 0; i < scene->screen_count; ++i) {
        if (scene->screens[i] && scene->screens[i]->view) {
            (void)dong_view_v2_tick(scene->screens[i]->view, static_cast<double>(dt));
            if (scene->screens[i]->script) {
                (void)dong_script_v2_tick_view(scene->screens[i]->script, scene->screens[i]->view, dt * 1000.0f);
            }
        }
        if (renderScreenIfNeeded(scene, scene->screens[i])) {
            scene->dirty = true;
        }
    }

    for (int i = 0; i < scene->overlay_count; ++i) {
        if (dong::appcore_v2::updateOverlayAndCheckDirty(scene->overlays[i], dt)) {
            scene->dirty = true;
        }
    }
}

DONG_APPCORE_API void dong_scene3d_render(dong_scene3d_t* scene) {
    if (!scene || !scene->ctx || !scene->vk_ops) return;

    if (dong::appcore_v2::isWindowMinimized(scene->app)) {
        return;
    }

    uint32_t sw = 0u, sh = 0u;
    dong_app_get_size(scene->app, &sw, &sh);
    if (sw == 0u || sh == 0u) return;

    if (!ensureWorldTarget(scene, sw, sh)) return;

    // Ensure every screen & overlay has rendered at least once even if render() is called before update().
    for (int i = 0; i < scene->screen_count; ++i) {
        if (scene->screens[i] && !scene->screens[i]->rendered_once && scene->screens[i]->view) {
            (void)dong_view_v2_tick(scene->screens[i]->view, 0.0);
            if (scene->screens[i]->script) {
                (void)dong_script_v2_tick_view(scene->screens[i]->script, scene->screens[i]->view, 0.0f);
            }
        }
        if (renderScreenIfNeeded(scene, scene->screens[i])) {
            scene->dirty = true;
        }
    }
    for (int i = 0; i < scene->overlay_count; ++i) {
        if (dong::appcore_v2::updateOverlayAndCheckDirty(scene->overlays[i], 0.0f)) {
            scene->dirty = true;
        }
    }

    const char* dump_dir = std::getenv("DONG_GPU_DUMP_WORLD_DIR");
    const bool want_dump_env = (dump_dir && dump_dir[0] != '\0');
    const bool force_present = dong::appcore_v2::consumeForceRedraw(scene->app);
    if (scene->world_rendered_once && !scene->dirty && !want_dump_env) {
        if (force_present && !dong_app_is_headless(scene->app) && scene->vk_ops->hasSwapchain()) {
            if (scene->vk_ops->presentTexture(scene->world_rt)) {
                dong::appcore_v2::notifyFramePresented(scene->app);
            }
        }
        return;
    }

    const float aspect = static_cast<float>(sw) / static_cast<float>(sh);
    const dong_vec3_t eye = dong_vec3(scene->cam_x, scene->cam_y, scene->cam_z);
    const dong_vec3_t fwd = dong_vec3(
        std::cos(scene->cam_pitch) * std::sin(scene->cam_yaw),
        std::sin(scene->cam_pitch),
        std::cos(scene->cam_pitch) * std::cos(scene->cam_yaw));
    const dong_mat4_t view = dong_mat4_look_at(eye, dong_vec3_add(eye, fwd), dong_vec3(0.0f, 1.0f, 0.0f));
    const dong_mat4_t proj = dong_mat4_perspective(DONG_DEG_TO_RAD(60.0f), aspect, 0.1f, 1000.0f);
    const dong_mat4_t vp = dong_mat4_multiply(proj, view);

    // 1 studio floor grid + up to kMaxScreens 3D HTML screen quads.
    Scene3DQuadDrawV2 quads[kMaxScreens + 1]{};
    size_t quad_count = 0u;

    {
        const dong_mat4_t floor_model = dong_mat4_multiply(
            dong_mat4_translate(0.0f, 0.0f, -14.0f),
            dong_mat4_multiply(dong_mat4_rotate_x(-DONG_PI * 0.5f),
                               dong_mat4_scale(80.0f, 80.0f, 1.0f)));
        const dong_mat4_t floor_mvp = dong_mat4_multiply(vp, floor_model);
        Scene3DQuadDrawV2& fq = quads[quad_count++];
        fq.texture = dong::gpu_backend::v2::kInvalidGpuHandleV2;
        std::memcpy(fq.mvp, floor_mvp.m, sizeof(fq.mvp));
        std::memcpy(fq.model, floor_model.m, sizeof(fq.model));
        fq.color[0] = fq.color[1] = fq.color[2] = fq.color[3] = 1.0f;
        fq.highlighted = false;
        fq.is_floor_grid = true;
    }

    for (int i = 0; i < scene->screen_count; ++i) {
        const dong_screen3d_t* scr = scene->screens[i];
        if (!scr || scr->target == DONG_INVALID_RENDER_TARGET_V2) continue;

        const dong_mat4_t scale = dong_mat4_scale(scr->screen_width, scr->screen_height, 1.0f);
        const dong_mat4_t rot = dong_mat4_multiply(
            dong_mat4_rotate_y(scr->yaw), dong_mat4_rotate_x(scr->pitch));
        const dong_mat4_t trans = dong_mat4_translate(scr->pos_x, scr->pos_y, scr->pos_z);
        const dong_mat4_t model = dong_mat4_multiply(trans, dong_mat4_multiply(rot, scale));
        const dong_mat4_t mvp = dong_mat4_multiply(vp, model);

        Scene3DQuadDrawV2& q = quads[quad_count++];
        q.texture = scr->target;
        std::memcpy(q.mvp, mvp.m, sizeof(q.mvp));
        std::memcpy(q.model, model.m, sizeof(q.model));
        q.color[0] = q.color[1] = q.color[2] = q.color[3] = 1.0f;
        q.highlighted = (scr->hovered != 0);
        q.is_floor_grid = false;
    }

    Scene3DOverlayDrawV2 overlay_draws[kMaxOverlays]{};
    size_t overlay_draw_count = 0u;
    for (int i = 0; i < scene->overlay_count; ++i) {
        DongRenderTargetV2 ov_target = DONG_INVALID_RENDER_TARGET_V2;
        float ox = 0.0f, oy = 0.0f, ow = 0.0f, oh = 0.0f, opacity = 1.0f;
        bool enabled = false;
        if (dong::appcore_v2::getOverlayDrawInfo(
                scene->overlays[i], ov_target, ox, oy, ow, oh, opacity, enabled) &&
            enabled) {
            Scene3DOverlayDrawV2& od = overlay_draws[overlay_draw_count++];
            od.texture = ov_target;
            od.x = ox;
            od.y = oy;
            od.w = ow;
            od.h = oh;
            od.opacity = opacity;
        }
    }

    Scene3DPassDescV2 pass{};
    pass.width = sw;
    pass.height = sh;
    pass.bg_color[0] = scene->bg_r;
    pass.bg_color[1] = scene->bg_g;
    pass.bg_color[2] = scene->bg_b;
    pass.bg_color[3] = scene->bg_a;
    pass.depth_test = (scene->depth_test_enabled != 0);
    pass.quads = quads;
    pass.quad_count = quad_count;
    pass.overlays = overlay_draws;
    pass.overlay_count = overlay_draw_count;

    if (scene->vk_ops->renderScene3DFrame(scene->world_rt, pass)) {
        scene->world_rendered_once = true;
        scene->dirty = false;
        dong::appcore_v2::setLastPresentedTarget(scene->app, scene->world_rt);

        if (want_dump_env) {
            maybeDumpWorldEnv(scene);
        }

        if (!dong_app_is_headless(scene->app) && scene->vk_ops->hasSwapchain()) {
            if (scene->vk_ops->presentTexture(scene->world_rt)) {
                dong::appcore_v2::notifyFramePresented(scene->app);
            }
        } else {
            dong::appcore_v2::notifyFramePresented(scene->app);
        }
    }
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
    if (!scene || scene->screen_count <= 0) return;
    if (spacing_x <= 0.0f) spacing_x = 4.0f;
    if (spacing_y <= 0.0f) spacing_y = 2.8f;
    if (max_per_row <= 0) max_per_row = 5;

    const int total_rows = (scene->screen_count + max_per_row - 1) / max_per_row;
    const float base_y = 5.5f - static_cast<float>(total_rows - 1) * spacing_y * 0.5f;

    for (int i = 0; i < scene->screen_count; ++i) {
        dong_screen3d_t* scr = scene->screens[i];
        if (!scr) continue;
        const int row = i / max_per_row;
        const int col = i % max_per_row;
        int screens_in_row = max_per_row;
        if (scene->screen_count - row * max_per_row < max_per_row) {
            screens_in_row = scene->screen_count - row * max_per_row;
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
    if (scene->focused_overlay_idx >= 0 && scene->focused_overlay_idx < scene->overlay_count) {
        DongView* v = dong_overlay_get_view(scene->overlays[scene->focused_overlay_idx]);
        if (v && dong_view_v2_has_focused_text_input(v) != DONG_FALSE) return 1;
    }
    if (scene->focused_idx >= 0 && scene->focused_idx < scene->screen_count) {
        dong_screen3d_t* scr = scene->screens[scene->focused_idx];
        if (scr && scr->view && dong_view_v2_has_focused_text_input(scr->view) != DONG_FALSE) return 1;
    }
    return 0;
}

} // extern "C"
