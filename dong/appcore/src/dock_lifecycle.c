// dock_lifecycle.c - Dock bootstrap, creation, and teardown (in-dreaming/gpu native)

#include "dock_internal.h"
#include "appcore_time.h"
#include "dong.h"
#include "dong_platform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// =============================================================================
// Helpers
// =============================================================================

static DongGPUTexture dock_create_solid_texture(
    DongGPUDriver* driver, uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    if (!driver) return NULL;

    DongGPUTextureDesc desc;
    memset(&desc, 0, sizeof(desc));
    desc.width = 1;
    desc.height = 1;
    desc.format = DONG_GPU_TEXTURE_FORMAT_RGBA8_UNORM;
    desc.usage = DONG_GPU_TEXTURE_USAGE_SAMPLER | DONG_GPU_TEXTURE_USAGE_TRANSFER_DST;
    desc.mip_levels = 1;
    desc.debug_name = "dock_chrome_1x1";

    DongGPUTexture tex = dong_gpu_create_texture(driver, &desc);
    if (!tex) return NULL;

    uint8_t pixel[4] = {r, g, b, a};
    if (dong_gpu_upload_texture_subrect(driver, tex, pixel, 0, 0, 1, 1, 4, NULL) != 0) {
        dong_gpu_destroy_texture(driver, tex);
        return NULL;
    }

    return tex;
}

static void dock_destroy_chrome_textures(dong_dock_t* dock) {
    if (!dock || !dock->driver) return;

    DongGPUTexture* textures[] = {
        &dock->tex_tab_bg,
        &dock->tex_tab_active,
        &dock->tex_drop_indicator,
        &dock->tex_focus_border,
        &dock->tex_btn_close,
        &dock->tex_btn_maximize,
        &dock->tex_btn_minimize,
        &dock->tex_btn_hover,
        &dock->tex_divider,
        &dock->tex_divider_hover,
        &dock->tex_close_hover_bg,
    };

    for (size_t i = 0; i < sizeof(textures) / sizeof(textures[0]); ++i) {
        if (*textures[i]) {
            dong_gpu_destroy_texture(dock->driver, *textures[i]);
            *textures[i] = NULL;
        }
    }
}

dong_engine_t* dock_create_engine(dong_dock_t* dock,
                                  uint32_t w, uint32_t h,
                                  dong_engine_t* shared_script,
                                  const char* view_name) {
    if (!dock) return NULL;

    dong_engine_desc_t desc;
    memset(&desc, 0, sizeof(desc));
    desc.api_version = DONG_API_VERSION;
    desc.plugin_api_version = DONG_PLUGIN_API_VERSION;
    desc.width = w > 0 ? w : 1;
    desc.height = h > 0 ? h : 1;
    desc.context = dock->context;

    dong_engine_t* engine = NULL;
    dong_result_t rc;

    if (shared_script) {
        rc = dong_engine_create_shared_script(&desc, shared_script, view_name, &engine);
    } else {
        rc = dong_engine_create(&desc, &engine);
    }

    if (rc != DONG_OK || !engine) {
        fprintf(stderr, "[DongDock] dong_engine_create failed\n");
        return NULL;
    }

    if (dong_engine_set_gpu(engine, dock->platform.device, dock->platform.window) != DONG_OK) {
        fprintf(stderr, "[DongDock] dong_engine_set_gpu failed\n");
        dong_engine_destroy(engine);
        return NULL;
    }

    return engine;
}

// =============================================================================
// Dock Lifecycle
// =============================================================================

DONG_APPCORE_API dong_dock_t* dong_dock_create(const dong_dock_config_t* config) {
    if (!config) return NULL;

    dong_dock_t* dock = (dong_dock_t*)calloc(1, sizeof(dong_dock_t));
    if (!dock) return NULL;

    uint32_t w = config->width  ? config->width  : 1280;
    uint32_t h = config->height ? config->height : 720;
    const char* title = config->title ? config->title : "Dong Dock";

    DongGpuAppPlatformConfig pcfg;
    memset(&pcfg, 0, sizeof(pcfg));
    pcfg.title = title;
    pcfg.width = w;
    pcfg.height = h;
    pcfg.vsync = 1;
    pcfg.resizable = 1;
    pcfg.fullscreen = 0;

    if (!dong_gpu_app_platform_init(&dock->platform, &pcfg)) {
        fprintf(stderr, "[DongDock] dong_gpu_app_platform_init failed\n");
        free(dock);
        return NULL;
    }

    dock->driver = dock->platform.driver;
    {
        dong_context_desc_t ctx_desc;
        memset(&ctx_desc, 0, sizeof(ctx_desc));
        ctx_desc.api_version = DONG_API_VERSION;
        ctx_desc.gpu_driver = dock->driver;
        if (dong_context_create(&ctx_desc, &dock->context) != DONG_OK) {
            dock->context = NULL;
        }
    }
    dock->running = 1;
    dock->last_frame_sec = appcore_now_sec();
    dock->delta_time = 0.016f;
    dock->focused_pane_index = -1;
    dock->current_cursor = "default";

    // Create chrome textures (1x1 solid colors)
    dock->tex_tab_bg         = dock_create_solid_texture(dock->driver, 0x2b, 0x2b, 0x2b, 0xff);
    dock->tex_tab_active     = dock_create_solid_texture(dock->driver, 0x3c, 0x3c, 0x3c, 0xff);
    dock->tex_drop_indicator = dock_create_solid_texture(dock->driver, 0x22, 0x44, 0x88, 0xb0);
    dock->tex_focus_border   = dock_create_solid_texture(dock->driver, 0x00, 0x78, 0xd4, 0xff);
    dock->tex_btn_close      = dock_create_solid_texture(dock->driver, 0xc4, 0x2b, 0x1c, 0xff);
    dock->tex_btn_maximize   = dock_create_solid_texture(dock->driver, 0x55, 0x55, 0x55, 0xff);
    dock->tex_btn_minimize   = dock_create_solid_texture(dock->driver, 0x55, 0x55, 0x55, 0xff);
    dock->tex_btn_hover      = dock_create_solid_texture(dock->driver, 0x44, 0x44, 0x44, 0xff);
    dock->tex_divider        = dock_create_solid_texture(dock->driver, 0x55, 0x55, 0x55, 0xff);
    dock->tex_divider_hover  = dock_create_solid_texture(dock->driver, 0x00, 0x78, 0xd4, 0xff);
    dock->tex_close_hover_bg = dock_create_solid_texture(dock->driver, 0xe8, 0x11, 0x23, 0xff);

    // Init hover state
    dock->hover.type = DOCK_HOVER_NONE;
    dock->hover.window_index = -1;
    dock->hover.node = NULL;
    dock->hover.tab_index = -1;

    // Init drag state
    dock->drag.state = DOCK_DRAG_NONE;
    dock->drag.source_pane_index = -1;
    dock->drag.source_window_index = -1;
    dock->drag.source_tab_index = -1;
    dock->drag.hover_window_index = -1;
    dock->drag.reorder_insert_pos = -1;

    // Init divider drag state
    dock->divider.state = DOCK_DIV_IDLE;
    dock->divider.node = NULL;
    dock->divider.window_index = -1;
    dock->divider.last_click_time = 0;
    dock->divider.last_click_node = NULL;

    // Allocate primary window slot
    int wi = dock_alloc_window_slot(dock);
    if (wi < 0) {
        dock_destroy_chrome_textures(dock);
        if (dock->context) {
            dong_context_destroy(dock->context);
            dock->context = NULL;
        }
        dong_gpu_app_platform_shutdown(&dock->platform);
        free(dock);
        return NULL;
    }

    dock->windows[wi].alive = 1;
    dock->windows[wi].index = wi;
    dock->windows[wi].window = dock->platform.window;
    dock->windows[wi].surface = dock->platform.surface;
    dock->windows[wi].root = NULL;
    dock->windows[wi].width = dock->platform.width;
    dock->windows[wi].height = dock->platform.height;
    dock->windows[wi].is_primary = 1;

    printf("[DongDock] Created (%ux%u, backend=gpu)\n",
           dock->windows[wi].width, dock->windows[wi].height);
    return dock;
}

DONG_APPCORE_API void dong_dock_destroy(dong_dock_t* dock) {
    if (!dock) return;

    if (dock->platform.queue) {
        gpuQueueWaitOnHost((GpuCommandQueue)dock->platform.queue);
    }

    // Destroy all panes
    for (int i = 0; i < dock->pane_count; i++) {
        dong_dock_pane_t* p = &dock->panes[i];
        if (!p->alive) continue;
        if (p->engine) dong_engine_destroy(p->engine);
        if (p->offscreen_tex && dock->driver)
            dong_gpu_destroy_texture(dock->driver, p->offscreen_tex);
        if (p->title_tex && dock->driver)
            dong_gpu_destroy_texture(dock->driver, p->title_tex);
        p->alive = 0;
    }
    free(dock->panes);
    dock->panes = NULL;

    // Destroy all windows (free split trees, destroy secondary GPU surfaces/windows)
    for (int i = 0; i < dock->window_count; i++) {
        dong_dock_window_t* wn = &dock->windows[i];
        if (!wn->alive) continue;
        dock_node_free(wn->root);
        wn->root = NULL;
        if (!wn->is_primary) {
            dock_destroy_secondary_window(dock, wn);
        } else {
            wn->alive = 0;
        }
    }
    free(dock->windows);
    dock->windows = NULL;

    // Release chrome textures and shared context before shutting down the GPU driver
    dock_destroy_chrome_textures(dock);
    if (dock->context) {
        dong_context_destroy(dock->context);
        dock->context = NULL;
    }

    dong_gpu_app_platform_shutdown(&dock->platform);
    free(dock);
}
