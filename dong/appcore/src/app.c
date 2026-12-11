// DongApp Implementation
// High-level application framework on in-dreaming/gpu + dong_engine_* integration.

#include "dong_app.h"
#include "overlay_internal.h"
#include "appcore_time.h"

#include "dong.h"
#include "dong_gpu_app_platform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_PATH_LEN 1024
#define DONG_APP_MAX_BUFFERED_EVENTS 64
#define DONG_APP_MAX_BUFFERED_TEXT 256

static void extract_dir_from_path(const char* path, char* out_dir, size_t out_size) {
    if (!out_dir || out_size == 0) return;
    out_dir[0] = 0;
    if (!path) return;

    const char* last_slash = strrchr(path, '/');
    const char* last_backslash = strrchr(path, '\\');
    const char* last_sep = last_slash;
    if (!last_sep || (last_backslash && last_backslash > last_sep)) {
        last_sep = last_backslash;
    }
    if (!last_sep) return;

    size_t len = (size_t)(last_sep - path);
    if (len >= out_size) len = out_size - 1;
    memcpy(out_dir, path, len);
    out_dir[len] = 0;
}

typedef struct dong_app_impl_t {
    DongGpuAppPlatform gpu;

    uint32_t width;
    uint32_t height;
    int enable_dong;
    int running;
    int vsync;
    int enable_hdr;
    int hdr_enabled;
    float hdr_max_luminance;

    double last_frame_time_sec;
    float delta_time;

    int32_t mouse_x;
    int32_t mouse_y;

    dong_context_t* context;
    dong_engine_t* engine;

    dong_app_event_callback_t event_callback;
    void* event_callback_user_data;

    // FPS tracking
    char base_title[256];
    uint32_t fps_frame_count;
    double fps_last_time_sec;
    float fps_value;

    // Bench autostop
    int bench_autostop;
    uint32_t bench_warmup_ms;
    uint32_t bench_run_ms;
    double bench_start_time_sec;

    // Live reload (poll file modification time)
    int hot_reload;
    char hot_reload_path[MAX_PATH_LEN];
    uint64_t hot_reload_last_check_ms;
    int64_t hot_reload_mtime;

    // Set by subsystems (e.g. dong_scene3d_render / dong_overlay_render) when they
    // already presented the current frame to the swapchain.
    int frame_presented;

    // Events polled in dong_app_poll_events() when no event_callback is registered,
    // enabling pull-style consumers such as dong_scene3d_handle_input().
    dong_app_event_t buffered_events[DONG_APP_MAX_BUFFERED_EVENTS];
    char buffered_event_text[DONG_APP_MAX_BUFFERED_EVENTS][DONG_APP_MAX_BUFFERED_TEXT];
    int buffered_event_head;
    int buffered_event_count;
} dong_app_impl_t;

static void app_send_event_callback(dong_app_impl_t* app, const dong_app_event_t* ev) {
    if (!app || !app->event_callback || !ev) {
        return;
    }
    app->event_callback(app->event_callback_user_data, ev);
}

static void app_forward_event_to_engine(dong_app_impl_t* app, const dong_app_event_t* ev) {
    if (!app || !app->engine || !ev) {
        return;
    }

    switch (ev->type) {
        case DONG_APP_EVENT_WINDOW_RESIZED:
            (void)dong_engine_resize(app->engine, ev->window_resized.width, ev->window_resized.height);
            break;
        case DONG_APP_EVENT_MOUSE_MOVE:
            (void)dong_engine_send_mouse_move(app->engine, ev->mouse_move.x, ev->mouse_move.y);
            break;
        case DONG_APP_EVENT_MOUSE_BUTTON:
            (void)dong_engine_send_mouse_move(app->engine, ev->mouse_button.x, ev->mouse_button.y);
            (void)dong_engine_send_mouse_button(app->engine, ev->mouse_button.button, ev->mouse_button.pressed);
            break;
        case DONG_APP_EVENT_MOUSE_WHEEL:
            (void)dong_engine_send_mouse_move(app->engine, ev->mouse_wheel.x, ev->mouse_wheel.y);
            (void)dong_engine_send_mouse_wheel(app->engine, ev->mouse_wheel.delta_x, ev->mouse_wheel.delta_y);
            break;
        case DONG_APP_EVENT_KEY:
            (void)dong_engine_send_key(app->engine, ev->key.key_code, ev->key.pressed);
            break;
        case DONG_APP_EVENT_TEXT:
            (void)dong_engine_send_text(app->engine, ev->text.text);
            break;
        case DONG_APP_EVENT_TEXT_EDITING:
            (void)dong_engine_send_text_editing(app->engine, ev->text_editing.text,
                                                ev->text_editing.cursor,
                                                ev->text_editing.selection_length);
            break;
        case DONG_APP_EVENT_GAMEPAD_BUTTON:
            (void)dong_engine_send_gamepad_button(app->engine, ev->gamepad_button.gamepad_id,
                                                  (dong_gamepad_button_t)ev->gamepad_button.button,
                                                  ev->gamepad_button.pressed);
            break;
        default:
            break;
    }
}

static int app_create_engine(dong_app_impl_t* app) {
    if (!app) {
        return 0;
    }

    dong_engine_desc_t desc;
    memset(&desc, 0, sizeof(desc));
    desc.api_version = DONG_API_VERSION;
    desc.plugin_api_version = DONG_PLUGIN_API_VERSION;
    desc.plugin = NULL;
    desc.plugin_user = NULL;
    desc.html = NULL;
    desc.width = app->width;
    desc.height = app->height;
    desc.context = app->context;

    if (dong_engine_create(&desc, &app->engine) != DONG_OK || !app->engine) {
        fprintf(stderr, "[DongApp] dong_engine_create failed\n");
        return 0;
    }

    if (dong_engine_set_gpu(app->engine, app->gpu.device, app->gpu.window) != DONG_OK) {
        fprintf(stderr, "[DongApp] dong_engine_set_gpu failed\n");
        dong_engine_destroy(app->engine);
        app->engine = NULL;
        return 0;
    }

    printf("[DongApp] dong_engine created (in-dreaming/gpu enabled)\n");
    return 1;
}

static void app_update_cursor(dong_app_impl_t* app) {
    if (!app || !app->engine || !app->gpu.window) {
        return;
    }
    if (app->event_callback) {
        return;
    }
    const char* css_cursor = dong_engine_get_cursor_at(app->engine, app->mouse_x, app->mouse_y);
    dong_gpu_app_platform_set_cursor(&app->gpu, css_cursor);
}

static int app_check_bench_autostop(dong_app_impl_t* app) {
    if (!app || !app->bench_autostop || !app->running) {
        return 0;
    }
    double elapsed_ms = (appcore_now_sec() - app->bench_start_time_sec) * 1000.0;
    uint32_t total_ms = app->bench_warmup_ms + app->bench_run_ms;
    if (elapsed_ms >= (double)total_ms) {
        printf("[DongApp] BENCH_AUTOSTOP: elapsed %.0fms >= %ums, exiting\n",
               elapsed_ms, total_ms);
        app->running = 0;
        return 1;
    }
    return 0;
}

DONG_APPCORE_API dong_app_t* dong_app_create(const dong_app_config_t* config) {
    if (!config) return NULL;

    dong_app_impl_t* app = (dong_app_impl_t*)calloc(1, sizeof(dong_app_impl_t));
    if (!app) return NULL;

    app->width = config->width > 0 ? config->width : 800;
    app->height = config->height > 0 ? config->height : 600;
    app->enable_dong = config->enable_dong;
    app->vsync = config->vsync;
    app->enable_hdr = config->enable_hdr;
    app->hdr_enabled = 0;
    app->hdr_max_luminance = config->hdr_max_luminance > 0.0f ? config->hdr_max_luminance : 1000.0f;

    const char* title = config->title ? config->title : "Dong Application";

    DongGpuAppPlatformConfig gpu_cfg;
    memset(&gpu_cfg, 0, sizeof(gpu_cfg));
    gpu_cfg.title = title;
    gpu_cfg.width = app->width;
    gpu_cfg.height = app->height;
    gpu_cfg.vsync = config->vsync;
    gpu_cfg.resizable = config->resizable;
    gpu_cfg.fullscreen = config->fullscreen;
    if (!dong_gpu_app_platform_init(&app->gpu, &gpu_cfg)) {
        free(app);
        return NULL;
    }
    app->width = app->gpu.width;
    app->height = app->gpu.height;

    {
        dong_context_desc_t ctx_desc;
        memset(&ctx_desc, 0, sizeof(ctx_desc));
        ctx_desc.api_version = DONG_API_VERSION;
        ctx_desc.gpu_driver = app->gpu.driver;
        if (dong_context_create(&ctx_desc, &app->context) != DONG_OK) {
            app->context = NULL;
        }
    }

    if (app->enable_dong) {
        if (!app_create_engine(app)) {
            if (app->context) {
                dong_context_destroy(app->context);
                app->context = NULL;
            }
            dong_gpu_app_platform_shutdown(&app->gpu);
            free(app);
            return NULL;
        }
    }

    double now = appcore_now_sec();
    app->last_frame_time_sec = now;
    app->fps_last_time_sec = now;
    app->delta_time = 0.016f;
    app->running = 1;

    strncpy(app->base_title, title, sizeof(app->base_title) - 1);
    app->base_title[sizeof(app->base_title) - 1] = '\0';
    app->fps_frame_count = 0;
    app->fps_value = 0.0f;

    const char* autostop = getenv("DONG_BENCH_AUTOSTOP");
    if (autostop && autostop[0] == '1') {
        app->bench_autostop = 1;
        const char* warmup = getenv("DONG_BENCH_WARMUP_MS");
        const char* run = getenv("DONG_BENCH_RUN_MS");
        app->bench_warmup_ms = warmup ? (uint32_t)atoi(warmup) : 2000;
        app->bench_run_ms = run ? (uint32_t)atoi(run) : 5000;
        app->bench_start_time_sec = now;
        printf("[DongApp] BENCH_AUTOSTOP: warmup=%ums run=%ums\n",
               app->bench_warmup_ms, app->bench_run_ms);
    }

    return (dong_app_t*)app;
}

DONG_APPCORE_API void dong_app_destroy(dong_app_t* app_handle) {
    dong_app_impl_t* app = (dong_app_impl_t*)app_handle;
    if (!app) return;

    if (app->engine) {
        dong_engine_destroy(app->engine);
        app->engine = NULL;
    }

    if (app->context) {
        dong_context_destroy(app->context);
        app->context = NULL;
    }

    dong_gpu_app_platform_shutdown(&app->gpu);
    free(app);
}

dong_context_t* dong_app_get_context_internal(dong_app_t* app_handle) {
    dong_app_impl_t* app = (dong_app_impl_t*)app_handle;
    return app ? app->context : NULL;
}

void dong_app_mark_frame_presented_internal(dong_app_t* app_handle) {
    dong_app_impl_t* app = (dong_app_impl_t*)app_handle;
    if (app) {
        app->frame_presented = 1;
    }
}

int dong_app_pop_buffered_event_internal(dong_app_t* app_handle, dong_app_event_t* out_event) {
    dong_app_impl_t* app = (dong_app_impl_t*)app_handle;
    if (!app || !out_event || app->buffered_event_head >= app->buffered_event_count) {
        return 0;
    }
    *out_event = app->buffered_events[app->buffered_event_head++];
    return 1;
}

DONG_APPCORE_API int dong_app_is_running(dong_app_t* app_handle) {
    dong_app_impl_t* app = (dong_app_impl_t*)app_handle;
    if (!app) return 0;
    (void)app_check_bench_autostop(app);
    return app->running;
}

DONG_APPCORE_API void dong_app_quit(dong_app_t* app_handle) {
    dong_app_impl_t* app = (dong_app_impl_t*)app_handle;
    if (app) app->running = 0;
}

DONG_APPCORE_API void dong_app_run(dong_app_t* app_handle, dong_app_tick_fn tick, void* user_data) {
    dong_app_impl_t* app = (dong_app_impl_t*)app_handle;
    if (!app) return;

    while (app->running) {
        if (!dong_app_poll_events(app_handle)) {
            break;
        }
        if (app_check_bench_autostop(app)) {
            break;
        }

        float dt = dong_app_get_delta_time(app_handle);
        if (tick) {
            tick(app_handle, dt, user_data);
        }

        if (app->hot_reload && app->hot_reload_path[0]) {
            uint64_t now_ms = appcore_now_ms();
            if (now_ms - app->hot_reload_last_check_ms >= 500) {
                app->hot_reload_last_check_ms = now_ms;
                int64_t mtime = 0;
                if (appcore_file_mtime(app->hot_reload_path, &mtime) && mtime != app->hot_reload_mtime) {
                    app->hot_reload_mtime = mtime;
                    printf("[DongApp] HOT_RELOAD: file changed, reloading %s\n", app->hot_reload_path);
                    dong_app_load_html_file(app_handle, app->hot_reload_path);
                }
            }
        }

        dong_app_present(app_handle);
    }
}

DONG_APPCORE_API int dong_app_poll_events(dong_app_t* app_handle) {
    dong_app_impl_t* app = (dong_app_impl_t*)app_handle;
    if (!app) return 0;

    app->frame_presented = 0;
    app->buffered_event_head = 0;
    app->buffered_event_count = 0;

    for (;;) {
        dong_app_event_t ev;
        int alive = dong_gpu_app_platform_poll_event(&app->gpu, &ev, app->engine);
        if (!alive) {
            app->running = 0;
            return 0;
        }
        if (ev.type == DONG_APP_EVENT_NONE) {
            break;
        }

        if (ev.type == DONG_APP_EVENT_QUIT) {
            app->running = 0;
            return 0;
        }

        if (ev.type == DONG_APP_EVENT_WINDOW_RESIZED) {
            app->width = ev.window_resized.width;
            app->height = ev.window_resized.height;
        }

        if (ev.type == DONG_APP_EVENT_MOUSE_MOVE) {
            app->mouse_x = ev.mouse_move.x;
            app->mouse_y = ev.mouse_move.y;
        } else if (ev.type == DONG_APP_EVENT_MOUSE_BUTTON) {
            app->mouse_x = ev.mouse_button.x;
            app->mouse_y = ev.mouse_button.y;
        } else if (ev.type == DONG_APP_EVENT_MOUSE_WHEEL) {
            app->mouse_x = ev.mouse_wheel.x;
            app->mouse_y = ev.mouse_wheel.y;
        }

        if (!app->event_callback) {
            app_forward_event_to_engine(app, &ev);
            if (app->buffered_event_count < DONG_APP_MAX_BUFFERED_EVENTS) {
                int slot = app->buffered_event_count++;
                app->buffered_events[slot] = ev;
                if (ev.type == DONG_APP_EVENT_TEXT && ev.text.text) {
                    strncpy(app->buffered_event_text[slot], ev.text.text, DONG_APP_MAX_BUFFERED_TEXT - 1);
                    app->buffered_event_text[slot][DONG_APP_MAX_BUFFERED_TEXT - 1] = '\0';
                    app->buffered_events[slot].text.text = app->buffered_event_text[slot];
                } else if (ev.type == DONG_APP_EVENT_TEXT_EDITING && ev.text_editing.text) {
                    strncpy(app->buffered_event_text[slot], ev.text_editing.text, DONG_APP_MAX_BUFFERED_TEXT - 1);
                    app->buffered_event_text[slot][DONG_APP_MAX_BUFFERED_TEXT - 1] = '\0';
                    app->buffered_events[slot].text_editing.text = app->buffered_event_text[slot];
                }
            }
        }
        app_send_event_callback(app, &ev);
    }

    double now = appcore_now_sec();
    app->delta_time = (float)(now - app->last_frame_time_sec);
    if (app->delta_time < 0.0f) app->delta_time = 0.0f;
    app->last_frame_time_sec = now;

    app->fps_frame_count++;
    double fps_elapsed = now - app->fps_last_time_sec;
    if (fps_elapsed >= 1.0) {
        app->fps_value = (float)((double)app->fps_frame_count / fps_elapsed);
        app->fps_frame_count = 0;
        app->fps_last_time_sec = now;

        char title_buf[320];
        snprintf(title_buf, sizeof(title_buf), "%s  |  %.1f fps", app->base_title, (double)app->fps_value);
        dong_gpu_app_platform_set_window_title(&app->gpu, title_buf);
    }

    app_update_cursor(app);
    return app->running;
}

DONG_APPCORE_API float dong_app_get_delta_time(dong_app_t* app_handle) {
    dong_app_impl_t* app = (dong_app_impl_t*)app_handle;
    return app ? app->delta_time : 0.016f;
}

DONG_APPCORE_API int dong_app_begin_frame(dong_app_t* app_handle) {
    dong_app_impl_t* app = (dong_app_impl_t*)app_handle;
    if (app) {
        app->frame_presented = 0;
    }
    return 1;
}

DONG_APPCORE_API void dong_app_present(dong_app_t* app_handle) {
    dong_app_impl_t* app = (dong_app_impl_t*)app_handle;
    if (!app) return;

    if (app->frame_presented) {
        app->frame_presented = 0;
        return;
    }

    if (app->engine) {
        (void)dong_engine_tick(app->engine);
        return;
    }
    dong_gpu_app_platform_present_clear(&app->gpu);
}

DONG_APPCORE_API void dong_app_get_size(dong_app_t* app_handle, uint32_t* out_width, uint32_t* out_height) {
    dong_app_impl_t* app = (dong_app_impl_t*)app_handle;
    if (out_width) *out_width = app ? app->width : 0;
    if (out_height) *out_height = app ? app->height : 0;
}

DONG_APPCORE_API void dong_app_get_mouse_position(dong_app_t* app_handle, int32_t* out_x, int32_t* out_y) {
    dong_app_impl_t* app = (dong_app_impl_t*)app_handle;
    if (out_x) *out_x = app ? app->mouse_x : 0;
    if (out_y) *out_y = app ? app->mouse_y : 0;
}

DONG_APPCORE_API dong_renderer_t* dong_app_get_renderer(dong_app_t* app_handle) {
    (void)app_handle;
    return NULL;
}

DONG_APPCORE_API void* dong_app_get_gpu_device(dong_app_t* app_handle) {
    dong_app_impl_t* app = (dong_app_impl_t*)app_handle;
    return app ? app->gpu.device : NULL;
}

DONG_APPCORE_API void* dong_app_get_window(dong_app_t* app_handle) {
    dong_app_impl_t* app = (dong_app_impl_t*)app_handle;
    return app ? app->gpu.window : NULL;
}

DONG_APPCORE_API void* dong_app_get_gpu_surface(dong_app_t* app_handle) {
    dong_app_impl_t* app = (dong_app_impl_t*)app_handle;
    return app ? app->gpu.surface : NULL;
}

DONG_APPCORE_API void* dong_app_get_gpu_queue(dong_app_t* app_handle) {
    dong_app_impl_t* app = (dong_app_impl_t*)app_handle;
    return app ? app->gpu.queue : NULL;
}

DONG_APPCORE_API uint32_t dong_app_get_gpu_surface_format(dong_app_t* app_handle) {
    dong_app_impl_t* app = (dong_app_impl_t*)app_handle;
    return app ? app->gpu.surface_fmt : 0;
}

DONG_APPCORE_API void* dong_app_get_dong_engine(dong_app_t* app_handle) {
    dong_app_impl_t* app = (dong_app_impl_t*)app_handle;
    return app ? app->engine : NULL;
}

DONG_APPCORE_API int dong_app_load_html(dong_app_t* app_handle, const char* html) {
    dong_app_impl_t* app = (dong_app_impl_t*)app_handle;
    if (!app || !app->engine || !html) return 0;
    return (dong_engine_load_html(app->engine, html) == DONG_OK) ? 1 : 0;
}

DONG_APPCORE_API int dong_app_load_html_file(dong_app_t* app_handle, const char* path) {
    if (!app_handle || !path) return 0;

    dong_app_impl_t* app = (dong_app_impl_t*)app_handle;
    if (!app || !app->engine) return 0;

    char dir[MAX_PATH_LEN];
    extract_dir_from_path(path, dir, sizeof(dir));
    if (dir[0]) {
        (void)dong_engine_set_resource_root(app->engine, dir);
    }

    FILE* f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "[DongApp] Failed to open file: %s\n", path);
        return 0;
    }

    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < 0) {
        fclose(f);
        return 0;
    }

    char* content = (char*)malloc((size_t)size + 1);
    if (!content) {
        fclose(f);
        return 0;
    }

    size_t read_bytes = fread(content, 1, (size_t)size, f);
    content[read_bytes] = '\0';
    fclose(f);

    int result = dong_app_load_html(app_handle, content);
    free(content);

    if (result) {
        const char* hot = getenv("DONG_HOT_RELOAD");
        const char* live = getenv("DONG_LIVE_RELOAD");
        if ((hot && hot[0] == '1') || (live && live[0] == '1')) {
            app->hot_reload = 1;
            strncpy(app->hot_reload_path, path, MAX_PATH_LEN - 1);
            app->hot_reload_path[MAX_PATH_LEN - 1] = '\0';
            app->hot_reload_last_check_ms = appcore_now_ms();
            (void)appcore_file_mtime(path, &app->hot_reload_mtime);
            printf("[DongApp] HOT_RELOAD: watching %s\n", path);
        }
    }

    return result;
}

DONG_APPCORE_API void dong_app_enable_text_input(dong_app_t* app_handle, int enable) {
    dong_app_impl_t* app = (dong_app_impl_t*)app_handle;
    if (!app) return;
    dong_gpu_app_platform_set_text_input(&app->gpu, enable);
}

DONG_APPCORE_API void dong_app_set_event_callback(dong_app_t* app_handle, dong_app_event_callback_t callback, void* user_data) {
    dong_app_impl_t* app = (dong_app_impl_t*)app_handle;
    if (!app) return;
    app->event_callback = callback;
    app->event_callback_user_data = user_data;
}

DONG_APPCORE_API int dong_app_is_hdr_enabled(dong_app_t* app_handle) {
    dong_app_impl_t* app = (dong_app_impl_t*)app_handle;
    return app ? app->hdr_enabled : 0;
}

DONG_APPCORE_API float dong_app_get_hdr_max_luminance(dong_app_t* app_handle) {
    dong_app_impl_t* app = (dong_app_impl_t*)app_handle;
    if (!app || !app->hdr_enabled) return 0.0f;
    return app->hdr_max_luminance;
}
