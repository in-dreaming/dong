/**
 * Overlay Implementation - HUD and UI Layer (in-dreaming/gpu native)
 *
 * Renders HTML/tsfg overlays offscreen and composites them over the swapchain
 * using dong_gpu_backend's alpha-blended textured quad path.
 */

#include "dong_overlay.h"
#include "overlay_internal.h"
#include "dong.h"
#include "dong_platform.h"
#include "dong_gpu_driver.h"
#include "dong_gpu_backend_driver.h"

#include "gpu/gpu.h"
#include "gpu/platform/gpu_surface.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_PATH_LEN 1024

static void copy_string(char* dst, size_t dst_size, const char* src) {
    if (!dst || dst_size == 0) return;
    if (!src || !src[0]) {
        dst[0] = 0;
        return;
    }
    strncpy(dst, src, dst_size - 1);
    dst[dst_size - 1] = 0;
}

static void extract_dir_from_path(const char* path, char* out_dir, size_t out_size) {
    if (!out_dir || out_size == 0) return;
    out_dir[0] = 0;
    if (!path || !path[0]) return;

    copy_string(out_dir, out_size, path);
    char* last_slash = strrchr(out_dir, '/');
    char* last_backslash = strrchr(out_dir, '\\');
    char* last_sep = last_slash;
    if (!last_sep || (last_backslash && last_backslash > last_sep)) {
        last_sep = last_backslash;
    }
    if (last_sep) {
        *last_sep = 0;
    } else {
        out_dir[0] = 0;
    }
}

static char* read_text_file(const char* path, size_t* out_size) {
    if (out_size) *out_size = 0;
    if (!path || !path[0]) return NULL;

    FILE* f = fopen(path, "rb");
    if (!f) return NULL;

    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) {
        fclose(f);
        return NULL;
    }

    char* buf = (char*)malloc((size_t)sz + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }

    size_t read_bytes = fread(buf, 1, (size_t)sz, f);
    buf[read_bytes] = 0;
    fclose(f);

    if (out_size) *out_size = read_bytes;
    return buf;
}

struct dong_overlay_t {
    dong_app_t* app;
    dong_engine_t* engine;
    DongGPUDriver* driver;
    void* device;
    void* window;
    void* surface;
    void* queue;
    DongGPUTexture texture;

    uint32_t width;
    uint32_t height;
    uint32_t tex_width;
    uint32_t tex_height;
    int32_t pos_x;
    int32_t pos_y;
    float opacity;
    int enabled;
    int dirty;
    int initial_render_done;
    int just_updated;

    char resource_root[MAX_PATH_LEN];
};

static DongGPUTexture ensure_offscreen_texture(dong_overlay_t* overlay, uint32_t width, uint32_t height) {
    if (!overlay || !overlay->driver || width == 0 || height == 0) {
        return NULL;
    }
    if (overlay->texture && overlay->tex_width == width && overlay->tex_height == height) {
        return overlay->texture;
    }
    if (overlay->texture) {
        if (overlay->queue) {
            gpuQueueWaitOnHost((GpuCommandQueue)overlay->queue);
        }
        dong_gpu_destroy_texture(overlay->driver, overlay->texture);
        overlay->texture = NULL;
    }

    DongGPUTextureDesc desc;
    memset(&desc, 0, sizeof(desc));
    desc.width = width;
    desc.height = height;
    desc.format = DONG_GPU_TEXTURE_FORMAT_RGBA8_UNORM;
    desc.usage = DONG_GPU_TEXTURE_USAGE_COLOR_TARGET | DONG_GPU_TEXTURE_USAGE_SAMPLER;
    desc.mip_levels = 1;
    desc.debug_name = "dong_overlay_rt";

    overlay->texture = dong_gpu_create_texture(overlay->driver, &desc);
    if (overlay->texture) {
        overlay->tex_width = width;
        overlay->tex_height = height;
    }
    return overlay->texture;
}

DONG_APPCORE_API dong_overlay_t* dong_overlay_create(dong_app_t* app, uint32_t width, uint32_t height) {
    if (!app) return NULL;

    DongGPUDriver* driver = dong_platform_get_gpu_driver(dong_platform_get());
    void* device = dong_app_get_gpu_device(app);
    void* window = dong_app_get_window(app);
    if (!driver || !device || !window) {
        return NULL;
    }

    dong_overlay_t* overlay = (dong_overlay_t*)calloc(1, sizeof(dong_overlay_t));
    if (!overlay) return NULL;

    overlay->app = app;
    overlay->driver = driver;
    overlay->device = device;
    overlay->window = window;
    overlay->surface = dong_app_get_gpu_surface(app);
    overlay->queue = dong_app_get_gpu_queue(app);

    if (width == 0 || height == 0) {
        uint32_t ww = 0, wh = 0;
        dong_app_get_size(app, &ww, &wh);
        if (width == 0) width = ww ? ww : 800;
        if (height == 0) height = wh ? wh : 600;
    }
    overlay->width = width;
    overlay->height = height;
    overlay->opacity = 1.0f;
    overlay->enabled = 1;
    overlay->dirty = 1;

    dong_engine_desc_t desc;
    memset(&desc, 0, sizeof(desc));
    desc.api_version = DONG_API_VERSION;
    desc.plugin_api_version = DONG_PLUGIN_API_VERSION;
    desc.width = width;
    desc.height = height;
    desc.context = dong_app_get_context_internal(app);

    if (dong_engine_create(&desc, &overlay->engine) != DONG_OK || !overlay->engine) {
        free(overlay);
        return NULL;
    }

    if (dong_engine_set_gpu(overlay->engine, overlay->device, overlay->window) != DONG_OK) {
        dong_engine_destroy(overlay->engine);
        free(overlay);
        return NULL;
    }

    printf("[Overlay/GPU] Created %ux%u\n", width, height);
    return overlay;
}

DONG_APPCORE_API void dong_overlay_destroy(dong_overlay_t* overlay) {
    if (!overlay) return;
    if (overlay->texture && overlay->driver) {
        dong_gpu_destroy_texture(overlay->driver, overlay->texture);
        overlay->texture = NULL;
    }
    if (overlay->engine) {
        dong_engine_destroy(overlay->engine);
        overlay->engine = NULL;
    }
    free(overlay);
}

DONG_APPCORE_API int dong_overlay_load_html(dong_overlay_t* overlay, const char* html) {
    if (!overlay || !overlay->engine || !html) return 0;
    int ok = (dong_engine_load_html(overlay->engine, html) == DONG_OK) ? 1 : 0;
    if (ok) overlay->dirty = 1;
    return ok;
}

DONG_APPCORE_API int dong_overlay_load_file(dong_overlay_t* overlay, const char* file_path) {
    if (!overlay || !overlay->engine || !file_path) return 0;

    char dir[MAX_PATH_LEN];
    extract_dir_from_path(file_path, dir, sizeof(dir));
    if (dir[0]) {
        copy_string(overlay->resource_root, sizeof(overlay->resource_root), dir);
        (void)dong_engine_set_resource_root(overlay->engine, dir);
    }

    size_t size = 0;
    char* buf = read_text_file(file_path, &size);
    if (!buf || size == 0) {
        fprintf(stderr, "[Overlay/GPU] Failed to open %s\n", file_path);
        free(buf);
        return 0;
    }

    int ok = (dong_engine_load_html(overlay->engine, buf) == DONG_OK) ? 1 : 0;
    free(buf);
    if (ok) {
        overlay->dirty = 1;
        printf("[Overlay/GPU] Loaded %s\n", file_path);
    }
    return ok;
}

DONG_APPCORE_API void dong_overlay_set_resource_root(dong_overlay_t* overlay, const char* root) {
    if (!overlay || !overlay->engine || !root) return;
    copy_string(overlay->resource_root, sizeof(overlay->resource_root), root);
    (void)dong_engine_set_resource_root(overlay->engine, root);
}

DONG_APPCORE_API int dong_overlay_load_tsfg_module(dong_overlay_t* overlay, const char* module_path) {
    if (!overlay || !overlay->engine || !module_path) return 0;
    int ok = (dong_engine_load_tsfg_module(overlay->engine, module_path) == DONG_OK) ? 1 : 0;
    if (ok) overlay->dirty = 1;
    return ok;
}

DONG_APPCORE_API int dong_overlay_call_tsfg(dong_overlay_t* overlay,
                                            const char* export_name,
                                            const dong_script_arg_t* args,
                                            uint32_t argc) {
    if (!overlay || !overlay->engine || !export_name) return 0;
    int ok = (dong_engine_call_tsfg(overlay->engine, export_name, args, argc, NULL) == DONG_OK) ? 1 : 0;
    if (ok) overlay->dirty = 1;
    return ok;
}

DONG_APPCORE_API void dong_overlay_update(dong_overlay_t* overlay, float dt) {
    (void)dt;
    if (!overlay || !overlay->engine || !overlay->enabled || !overlay->driver) return;

    if (overlay->initial_render_done && !overlay->dirty) {
        return;
    }

    DongGPUTexture target = ensure_offscreen_texture(overlay, overlay->width, overlay->height);
    if (!target) return;

    if (!dong_gpu_begin_frame_offscreen(overlay->driver, target, overlay->width, overlay->height)) {
        return;
    }
    if (dong_engine_tick(overlay->engine) != DONG_OK) {
        dong_gpu_end_frame_offscreen(overlay->driver);
        return;
    }
    dong_gpu_end_frame_offscreen(overlay->driver);

    overlay->initial_render_done = 1;
    overlay->dirty = 0;
    overlay->just_updated = 1;
}

DONG_APPCORE_API void dong_overlay_render(dong_overlay_t* overlay) {
    if (!overlay || !overlay->enabled || !overlay->texture || !overlay->driver ||
        !overlay->device || !overlay->surface || !overlay->queue) {
        return;
    }

    uint32_t win_w = 0, win_h = 0;
    dong_app_get_size(overlay->app, &win_w, &win_h);
    if (win_w == 0 || win_h == 0) return;

    GpuSurfaceTexture backbuffer = NULL;
    if (gpuSurfaceAcquireNextImage((GpuSurface)overlay->surface, &backbuffer) != GPU_SUCCESS) {
        return;
    }

    GpuCommandEncoder encoder = gpuBeginCommandEncoder((GpuDevice)overlay->device, (GpuCommandQueue)overlay->queue);
    if (!encoder) {
        gpuSurfaceTextureRelease(backbuffer);
        return;
    }

    GpuRenderPassColorAttachment color_att;
    memset(&color_att, 0, sizeof(color_att));
    color_att.attachment = backbuffer;
    color_att.loadOp = GPU_LOAD_OP_LOAD;
    color_att.storeOp = GPU_STORE_OP_STORE;

    GpuRenderPassDesc rp_desc;
    memset(&rp_desc, 0, sizeof(rp_desc));
    rp_desc.colorAttachmentCount = 1;
    rp_desc.colorAttachments = &color_att;
    rp_desc.depthAttachment = NULL;

    GpuRenderPassEncoder pass = gpuCmdBeginRenderPass(encoder, &rp_desc);
    if (pass) {
        gpuCmdSetViewport(pass, 0.0f, 0.0f, (float)win_w, (float)win_h);
        (void)dong_gpu_backend_blit_texture_rect(
            overlay->driver,
            pass,
            overlay->texture,
            (float)overlay->pos_x,
            (float)overlay->pos_y,
            (float)overlay->width,
            (float)overlay->height,
            (float)win_w,
            (float)win_h,
            overlay->opacity,
            1);
        gpuCmdEndRenderPass(pass);
    }

    GpuCommandBuffer cmd = gpuFinishCommandEncoder(encoder);
    if (cmd) {
        gpuQueueSubmit((GpuCommandQueue)overlay->queue, 1, &cmd);
    }

    gpuSurfacePresent((GpuSurface)overlay->surface);
    gpuSurfaceTextureRelease(backbuffer);
    dong_app_mark_frame_presented_internal(overlay->app);
}

DONG_APPCORE_API int dong_overlay_hit_test(dong_overlay_t* overlay, int32_t x, int32_t y) {
    if (!overlay || !overlay->enabled) return 0;
    if (x < overlay->pos_x || y < overlay->pos_y) return 0;
    if (x >= overlay->pos_x + (int32_t)overlay->width || y >= overlay->pos_y + (int32_t)overlay->height) return 0;
    return 1;
}

DONG_APPCORE_API void dong_overlay_send_mouse_move(dong_overlay_t* overlay, int32_t x, int32_t y) {
    if (overlay && overlay->engine) {
        dong_engine_send_mouse_move(overlay->engine, x - overlay->pos_x, y - overlay->pos_y);
        overlay->dirty = 1;
    }
}

DONG_APPCORE_API void dong_overlay_send_mouse_button(dong_overlay_t* overlay, int32_t button, int pressed) {
    if (overlay && overlay->engine) {
        dong_engine_send_mouse_button(overlay->engine, button, pressed);
        overlay->dirty = 1;
    }
}

DONG_APPCORE_API void dong_overlay_send_mouse_wheel(dong_overlay_t* overlay, float delta_x, float delta_y) {
    if (overlay && overlay->engine) {
        dong_engine_send_mouse_wheel(overlay->engine, delta_x, delta_y);
        overlay->dirty = 1;
    }
}

DONG_APPCORE_API void dong_overlay_send_key(dong_overlay_t* overlay, uint32_t key_code, int pressed) {
    if (overlay && overlay->engine) {
        dong_engine_send_key(overlay->engine, key_code, pressed);
        overlay->dirty = 1;
    }
}

DONG_APPCORE_API void dong_overlay_send_text(dong_overlay_t* overlay, const char* text) {
    if (overlay && overlay->engine && text) {
        dong_engine_send_text(overlay->engine, text);
        overlay->dirty = 1;
    }
}

DONG_APPCORE_API void dong_overlay_send_text_editing(dong_overlay_t* overlay,
                                                      const char* text,
                                                      int32_t cursor,
                                                      int32_t selection_length) {
    if (overlay && overlay->engine) {
        dong_engine_send_text_editing(overlay->engine, text, cursor, selection_length);
        overlay->dirty = 1;
    }
}

DONG_APPCORE_API void dong_overlay_set_position(dong_overlay_t* overlay, int32_t x, int32_t y) {
    if (overlay) {
        overlay->pos_x = x;
        overlay->pos_y = y;
    }
}

DONG_APPCORE_API void dong_overlay_set_opacity(dong_overlay_t* overlay, float opacity) {
    if (overlay) overlay->opacity = opacity;
}

DONG_APPCORE_API void dong_overlay_set_enabled(dong_overlay_t* overlay, int enabled) {
    if (overlay) overlay->enabled = enabled;
}

DONG_APPCORE_API void* dong_overlay_get_texture(dong_overlay_t* overlay) {
    return overlay ? overlay->texture : NULL;
}

int dong_overlay_get_draw_desc(dong_overlay_t* overlay, DongOverlayDrawDesc* out_desc) {
    if (!overlay || !out_desc || !overlay->enabled || !overlay->texture) {
        return 0;
    }
    out_desc->texture = overlay->texture;
    out_desc->pos_x = overlay->pos_x;
    out_desc->pos_y = overlay->pos_y;
    out_desc->width = overlay->width;
    out_desc->height = overlay->height;
    out_desc->opacity = overlay->opacity;
    return 1;
}

int dong_overlay_consume_updated(dong_overlay_t* overlay) {
    if (!overlay) return 0;
    int v = overlay->just_updated;
    overlay->just_updated = 0;
    return v;
}

void dong_overlay_resize_internal(dong_overlay_t* overlay, uint32_t width, uint32_t height) {
    if (!overlay || width == 0 || height == 0) return;
    if (overlay->width == width && overlay->height == height) return;
    overlay->width = width;
    overlay->height = height;
    if (overlay->engine) {
        (void)dong_engine_resize(overlay->engine, width, height);
    }
    overlay->dirty = 1;
}
