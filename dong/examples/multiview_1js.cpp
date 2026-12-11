/**
 * Multi-View Shared tsfg Script Demo (in-dreaming/gpu native)
 *
 * Demonstrates multiple EngineViews sharing a single tsfg ScriptEngine.
 * - "main" view (left):    control panel with buttons and text input
 * - "display" view (right): display panel driven by tsfg from the main view
 *
 * Both views render to offscreen DongGPUTexture targets and are composited
 * side-by-side onto the swapchain via dong_gpu_backend_blit_texture_rect.
 *
 * @dong/ui API:
 *   getDocument()          -> main view (default)
 *   getView("display")     -> display view's Document
 */

#include "dong_app.h"
#include "dong.h"
#include "dong_platform.h"
#include "dong_gpu_driver.h"
#include "dong_gpu_backend_driver.h"

#include "gpu/gpu.h"
#include "gpu/platform/gpu_surface.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#else
#include <unistd.h>
#endif

/* ------------------------------------------------------------------ */
/* HTML content                                                        */
/* ------------------------------------------------------------------ */

static const char* MAIN_HTML =
    "<!DOCTYPE html><html><head><style>"
    "* { box-sizing: border-box; }"
    "body { margin: 0; padding: 16px; background-color: #1e293b; color: #e2e8f0; font-family: Arial, sans-serif; }"
    "h2 { font-size: 20px; color: #38bdf8; margin: 0 0 16px 0; }"
    ".btn-row { display: flex; gap: 10px; margin-bottom: 12px; }"
    "button { padding: 10px 20px; background-color: #3b82f6; color: #fff; border-radius: 6px; font-size: 14px; }"
    "#status { margin-top: 12px; padding: 10px; background-color: #0f172a; border-radius: 6px; font-size: 13px; color: #94a3b8; }"
    "input { width: 100%; padding: 10px; background-color: #0f172a; color: #e2e8f0; border-radius: 6px; font-size: 14px; margin-bottom: 12px; }"
    "</style></head><body>"
    "<h2>Control Panel (main)</h2>"
    "<div class=\"btn-row\">"
    "  <button id=\"btn-hello\">Say Hello</button>"
    "  <button id=\"btn-ping\">Send Ping</button>"
    "  <button id=\"btn-clear\">Clear</button>"
    "</div>"
    "<input id=\"msg-input\" type=\"text\" placeholder=\"Type a message for display view...\" />"
    "<div id=\"status\">Ready.</div>"
    "</body></html>";

static const char* DISPLAY_HTML =
    "<!DOCTYPE html><html><head><style>"
    "* { box-sizing: border-box; }"
    "body { margin: 0; padding: 16px; background-color: #0f172a; color: #e2e8f0; font-family: Arial, sans-serif; }"
    "h2 { font-size: 20px; color: #a78bfa; margin: 0 0 16px 0; }"
    "#content { padding: 16px; background-color: #1e1b4b; border-radius: 8px; font-size: 16px; min-height: 80px; color: #c4b5fd; }"
    "#counter { margin-top: 12px; font-size: 13px; color: #64748b; }"
    "</style></head><body>"
    "<h2>Display Panel (display)</h2>"
    "<div id=\"content\">Waiting for input from control panel...</div>"
    "<div id=\"counter\">Messages received: 0</div>"
    "</body></html>";

static void get_exe_dir(char* out, size_t out_size) {
    if (!out || out_size == 0) return;
    out[0] = 0;
#if defined(_WIN32)
    DWORD n = GetModuleFileNameA(NULL, out, (DWORD)out_size);
    if (n == 0 || n >= out_size) {
        out[0] = 0;
        return;
    }
    size_t len = (size_t)n;
#elif defined(__APPLE__)
    uint32_t sz = (uint32_t)out_size;
    if (_NSGetExecutablePath(out, &sz) != 0) {
        out[0] = 0;
        return;
    }
    size_t len = strlen(out);
#else
    ssize_t n = readlink("/proc/self/exe", out, out_size - 1);
    if (n <= 0) {
        out[0] = 0;
        return;
    }
    out[n] = 0;
    size_t len = (size_t)n;
#endif
    for (size_t i = len; i > 0; --i) {
        if (out[i - 1] == '\\' || out[i - 1] == '/') {
            out[i - 1] = 0;
            return;
        }
    }
    out[0] = 0;
}

static const char* resolve_multiview_root(char* buf, size_t buf_size) {
    char base[1024];
    get_exe_dir(base, sizeof(base));
    if (base[0]) {
        snprintf(buf, buf_size, "%s/data/multiview_1js", base);
        char probe[1280];
        snprintf(probe, sizeof(probe), "%s/multiview.tbc", buf);
        FILE* f = fopen(probe, "rb");
        if (f) { fclose(f); return buf; }
    }
    const char* candidates[] = {
        "data/multiview_1js",
        "examples/data/multiview_1js",
        "zig-out/bin/data/multiview_1js",
    };
    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); ++i) {
        char probe[1024];
        snprintf(probe, sizeof(probe), "%s/multiview.tbc", candidates[i]);
        FILE* f = fopen(probe, "rb");
        if (f) {
            fclose(f);
            snprintf(buf, buf_size, "%s", candidates[i]);
            return buf;
        }
    }
    snprintf(buf, buf_size, "data/multiview_1js");
    return buf;
}

/* ------------------------------------------------------------------ */
/* Global state for event routing                                      */
/* ------------------------------------------------------------------ */

static const uint32_t WIN_W = 900, WIN_H = 500;
static const uint32_t VIEW_W = WIN_W / 2, VIEW_H = WIN_H;

static dong_engine_t* g_eng_main    = NULL;
static dong_engine_t* g_eng_display = NULL;

static dong_engine_t* pick_engine(int32_t x) {
    return (x < (int32_t)VIEW_W) ? g_eng_main : g_eng_display;
}

static int32_t to_local_x(dong_engine_t* eng, int32_t x) {
    return (eng == g_eng_main) ? x : x - (int32_t)VIEW_W;
}

static void event_callback(void* /*user_data*/, const dong_app_event_t* ev) {
    if (!ev) return;

    dong_engine_t* eng;
    int32_t lx;

    switch (ev->type) {
        case DONG_APP_EVENT_MOUSE_MOVE:
            eng = pick_engine(ev->mouse_move.x);
            lx  = to_local_x(eng, ev->mouse_move.x);
            dong_engine_send_mouse_move(eng, lx, ev->mouse_move.y);
            break;

        case DONG_APP_EVENT_MOUSE_BUTTON:
            eng = pick_engine(ev->mouse_button.x);
            lx  = to_local_x(eng, ev->mouse_button.x);
            dong_engine_send_mouse_move(eng, lx, ev->mouse_button.y);
            dong_engine_send_mouse_button(eng, ev->mouse_button.button, ev->mouse_button.pressed);
            break;

        case DONG_APP_EVENT_MOUSE_WHEEL:
            eng = pick_engine(ev->mouse_wheel.x);
            lx  = to_local_x(eng, ev->mouse_wheel.x);
            dong_engine_send_mouse_move(eng, lx, ev->mouse_wheel.y);
            dong_engine_send_mouse_wheel(eng, ev->mouse_wheel.delta_x, ev->mouse_wheel.delta_y);
            break;

        case DONG_APP_EVENT_KEY:
            dong_engine_send_key(g_eng_main, ev->key.key_code, ev->key.pressed);
            break;

        case DONG_APP_EVENT_TEXT:
            dong_engine_send_text(g_eng_main, ev->text.text);
            break;

        case DONG_APP_EVENT_TEXT_EDITING:
            dong_engine_send_text_editing(g_eng_main, ev->text_editing.text,
                                          ev->text_editing.cursor,
                                          ev->text_editing.selection_length);
            break;

        default:
            break;
    }
}

/* ------------------------------------------------------------------ */
/* Offscreen texture helper                                            */
/* ------------------------------------------------------------------ */

static DongGPUTexture create_offscreen_texture(DongGPUDriver* driver, uint32_t w, uint32_t h, const char* label) {
    if (!driver) return NULL;
    DongGPUTextureDesc desc{};
    desc.width = w;
    desc.height = h;
    desc.format = DONG_GPU_TEXTURE_FORMAT_RGBA8_UNORM;
    desc.usage = DONG_GPU_TEXTURE_USAGE_COLOR_TARGET | DONG_GPU_TEXTURE_USAGE_SAMPLER;
    desc.mip_levels = 1;
    desc.debug_name = label;
    return dong_gpu_create_texture(driver, &desc);
}

/* ------------------------------------------------------------------ */
/* Main                                                                */
/* ------------------------------------------------------------------ */

int main(void) {
    printf("=== Multi-View Shared tsfg Demo ===\n");

    /* 1. Create AppCore window (no built-in dong engine; AppCore initializes in-dreaming/gpu driver) */
    dong_app_config_t cfg{};
    cfg.title       = "Multi-View Shared tsfg";
    cfg.width       = WIN_W;
    cfg.height      = WIN_H;
    cfg.enable_dong = 0;
    cfg.resizable   = 0;

    dong_app_t* app = dong_app_create(&cfg);
    if (!app) { fprintf(stderr, "dong_app_create failed\n"); return 1; }

    GpuDevice       dev     = static_cast<GpuDevice>(dong_app_get_gpu_device(app));
    void*           win     = dong_app_get_window(app);
    GpuSurface      surface = static_cast<GpuSurface>(dong_app_get_gpu_surface(app));
    GpuCommandQueue queue   = static_cast<GpuCommandQueue>(dong_app_get_gpu_queue(app));
    DongGPUDriver*  driver  = dong_platform_get_gpu_driver(dong_platform_get());
    if (!dev || !surface || !queue || !driver) {
        fprintf(stderr, "GPU platform handles missing\n");
        dong_app_destroy(app);
        return 1;
    }

    /* 2. Create primary engine ("main", owns tsfg ScriptEngine) */
    dong_engine_desc_t desc{};
    desc.api_version        = DONG_API_VERSION;
    desc.plugin_api_version = DONG_PLUGIN_API_VERSION;
    desc.width  = VIEW_W;
    desc.height = VIEW_H;

    if (dong_engine_create(&desc, &g_eng_main) != DONG_OK) {
        fprintf(stderr, "main engine create failed\n");
        dong_app_destroy(app);
        return 1;
    }
    dong_engine_set_gpu(g_eng_main, dev, win);

    /* 3. Create secondary engine ("display", shares tsfg ScriptEngine) */
    if (dong_engine_create_shared_script(&desc, g_eng_main, "display", &g_eng_display) != DONG_OK) {
        fprintf(stderr, "display engine create failed\n");
        dong_engine_destroy(g_eng_main);
        dong_app_destroy(app);
        return 1;
    }
    dong_engine_set_gpu(g_eng_display, dev, win);

    /* 4. Load HTML for both views, then load shared tsfg module */
    char mv_root[1024];
    resolve_multiview_root(mv_root, sizeof(mv_root));
    dong_engine_set_resource_root(g_eng_main, mv_root);
    dong_engine_set_resource_root(g_eng_display, mv_root);

    dong_engine_load_html(g_eng_main, MAIN_HTML);
    dong_engine_load_html(g_eng_display, DISPLAY_HTML);
    const char* mod_file = "multiview.tbc";
    if (dong_engine_load_tsfg_module(g_eng_main, mod_file) != DONG_OK) {
        fprintf(stderr, "WARN: failed to load shared tsfg module '%s' from '%s'\n", mod_file, mv_root);
    }

    /* 5. Create offscreen textures */
    DongGPUTexture tex_main    = create_offscreen_texture(driver, VIEW_W, VIEW_H, "multiview_main");
    DongGPUTexture tex_display = create_offscreen_texture(driver, VIEW_W, VIEW_H, "multiview_display");
    if (!tex_main || !tex_display) {
        fprintf(stderr, "offscreen texture creation failed\n");
        if (tex_display) dong_gpu_destroy_texture(driver, tex_display);
        if (tex_main)    dong_gpu_destroy_texture(driver, tex_main);
        dong_engine_destroy(g_eng_display);
        dong_engine_destroy(g_eng_main);
        dong_app_destroy(app);
        return 1;
    }

    /* 6. Set up input routing via event callback */
    dong_app_set_event_callback(app, event_callback, NULL);
    dong_app_enable_text_input(app, 1);

    printf("Running. Left = control, Right = display. Close window to exit.\n");

    /* 7. Main loop */
    while (dong_app_is_running(app)) {
        if (!dong_app_poll_events(app)) break;

        /* --- offscreen render: main view --- */
        if (dong_gpu_begin_frame_offscreen(driver, tex_main, VIEW_W, VIEW_H)) {
            dong_engine_tick(g_eng_main);
            dong_gpu_end_frame_offscreen(driver);
        }

        /* --- offscreen render: display view --- */
        if (dong_gpu_begin_frame_offscreen(driver, tex_display, VIEW_W, VIEW_H)) {
            dong_engine_tick(g_eng_display);
            dong_gpu_end_frame_offscreen(driver);
        }

        /* --- composite side-by-side to swapchain --- */
        GpuSurfaceTexture backbuffer = nullptr;
        if (gpuSurfaceAcquireNextImage(surface, &backbuffer) != GPU_SUCCESS || !backbuffer) {
            continue;
        }

        GpuCommandEncoder encoder = gpuBeginCommandEncoder(dev, queue);
        if (!encoder) {
            gpuSurfaceTextureRelease(backbuffer);
            continue;
        }

        uint32_t win_w = WIN_W, win_h = WIN_H;
        dong_app_get_size(app, &win_w, &win_h);
        if (win_w == 0) win_w = WIN_W;
        if (win_h == 0) win_h = WIN_H;

        GpuRenderPassColorAttachment color_att{};
        color_att.attachment = backbuffer;
        color_att.loadOp = GPU_LOAD_OP_CLEAR;
        color_att.storeOp = GPU_STORE_OP_STORE;
        color_att.clearValue[0] = 0.08f;
        color_att.clearValue[1] = 0.08f;
        color_att.clearValue[2] = 0.12f;
        color_att.clearValue[3] = 1.0f;

        GpuRenderPassDesc rp_desc{};
        rp_desc.colorAttachmentCount = 1;
        rp_desc.colorAttachments = &color_att;
        rp_desc.depthAttachment = nullptr;

        GpuRenderPassEncoder pass = gpuCmdBeginRenderPass(encoder, &rp_desc);
        if (pass) {
            gpuCmdSetViewport(pass, 0.0f, 0.0f, static_cast<float>(win_w), static_cast<float>(win_h));
            const float half_w = static_cast<float>(win_w) * 0.5f;
            const float full_h = static_cast<float>(win_h);
            (void)dong_gpu_backend_blit_texture_rect(
                driver, pass, tex_main,
                0.0f, 0.0f, half_w, full_h,
                static_cast<float>(win_w), full_h,
                1.0f, 1);
            (void)dong_gpu_backend_blit_texture_rect(
                driver, pass, tex_display,
                half_w, 0.0f, static_cast<float>(win_w) - half_w, full_h,
                static_cast<float>(win_w), full_h,
                1.0f, 1);
            gpuCmdEndRenderPass(pass);
        }

        GpuCommandBuffer cmd = gpuFinishCommandEncoder(encoder);
        if (cmd) {
            gpuQueueSubmit(queue, 1, &cmd);
        }

        gpuSurfacePresent(surface);
        gpuSurfaceTextureRelease(backbuffer);
    }

    /* 8. Cleanup */
    gpuQueueWaitOnHost(queue);
    if (tex_display) dong_gpu_destroy_texture(driver, tex_display);
    if (tex_main)    dong_gpu_destroy_texture(driver, tex_main);
    dong_engine_destroy(g_eng_display);
    dong_engine_destroy(g_eng_main);
    dong_app_destroy(app);

    printf("=== Demo Complete ===\n");
    return 0;
}
