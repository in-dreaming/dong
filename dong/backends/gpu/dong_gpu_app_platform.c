#include "dong_gpu_app_platform.h"

#include "dong_backend.h"
#include "dong_gpu_backend_driver.h"
#include "dong_gpu_image_decoder.h"
#include "dong_platform.h"
#include "dong.h"
#include "dong_ui_graph.h"

#include "gpu/gpu.h"
#include "gpu/core/gpu_backend.h"
#include "gpu/platform/gpu_platform.h"
#include "gpu/platform/gpu_surface.h"

#include <stdio.h>
#include <string.h>

#define DONG_MOUSE_BUTTON_LEFT 1
#define DONG_MOUSE_BUTTON_RIGHT 3

/* Dong's UI pipeline produces already display-ready (gamma-encoded) colors, not linear light
 * values. Configuring the swapchain with an _SRGB surface format makes the GPU's render-output
 * stage re-apply a linear->sRGB encode on every write, double-gamma-correcting the already-
 * encoded UI colors into a washed-out/hazy image. gpuSurfaceGetPreferredFormat() commonly
 * returns an _SRGB variant, so strip it back to the plain UNORM equivalent before configuring
 * the surface. */
static GpuFormat dong_gpu_app_strip_srgb_format(GpuFormat fmt) {
    switch (fmt) {
    case GPU_FORMAT_RGBA8_UNORM_SRGB: return GPU_FORMAT_RGBA8_UNORM;
    case GPU_FORMAT_BGRA8_UNORM_SRGB: return GPU_FORMAT_BGRA8_UNORM;
    default: return fmt;
    }
}

static GpuSurfaceType dong_gpu_app_surface_type_for_device(GpuDevice device) {
    switch (gpuGetBackendType(device)) {
    case GPU_BACKEND_D3D12:
    case GPU_BACKEND_D3D11:
        return GPU_SURFACE_TYPE_D3D12;
    case GPU_BACKEND_METAL:
        return GPU_SURFACE_TYPE_METAL;
    case GPU_BACKEND_WGPU:
        return GPU_SURFACE_TYPE_WEBGPU;
    case GPU_BACKEND_VULKAN:
    default:
        return GPU_SURFACE_TYPE_VULKAN;
    }
}

/* Map raw keycodes surfaced by in-dreaming/gpu's platform layer (SDL3 keycodes)
 * into Dong's platform-neutral dong_key_code_t enum (dong/include/dong.h). */
static uint32_t map_platform_keycode_to_dong(uint32_t raw_key) {
    /* Printable ASCII: normalize uppercase letters to lowercase per dong_key_code_t contract. */
    if (raw_key >= 'A' && raw_key <= 'Z') {
        return raw_key + ('a' - 'A');
    }
    if (raw_key >= 0x21u && raw_key <= 0x7Eu) {
        return raw_key;
    }

    switch (raw_key) {
    /* ASCII control & whitespace */
    case 0x00000008u: return DONG_KEY_BACKSPACE;
    case 0x00000009u: return DONG_KEY_TAB;
    case 0x0000000Du: return DONG_KEY_ENTER;
    case 0x0000001Bu: return DONG_KEY_ESCAPE;
    case 0x00000020u: return DONG_KEY_SPACE;
    case 0x0000007Fu: return DONG_KEY_DELETE;

    /* Navigation & editing (SDL3 SDLK_* scancode-masked values) */
    case 0x40000049u: return DONG_KEY_INSERT;
    case 0x4000004Au: return DONG_KEY_HOME;
    case 0x4000004Bu: return DONG_KEY_PAGE_UP;
    case 0x4000004Du: return DONG_KEY_END;
    case 0x4000004Eu: return DONG_KEY_PAGE_DOWN;
    case 0x4000004Fu: return DONG_KEY_RIGHT;
    case 0x40000050u: return DONG_KEY_LEFT;
    case 0x40000051u: return DONG_KEY_DOWN;
    case 0x40000052u: return DONG_KEY_UP;
    case 0x40000058u: return DONG_KEY_KP_ENTER;

    /* Function keys F1..F12 */
    case 0x4000003Au: return DONG_KEY_F1;
    case 0x4000003Bu: return DONG_KEY_F2;
    case 0x4000003Cu: return DONG_KEY_F3;
    case 0x4000003Du: return DONG_KEY_F4;
    case 0x4000003Eu: return DONG_KEY_F5;
    case 0x4000003Fu: return DONG_KEY_F6;
    case 0x40000040u: return DONG_KEY_F7;
    case 0x40000041u: return DONG_KEY_F8;
    case 0x40000042u: return DONG_KEY_F9;
    case 0x40000043u: return DONG_KEY_F10;
    case 0x40000044u: return DONG_KEY_F11;
    case 0x40000045u: return DONG_KEY_F12;

    /* Modifiers */
    case 0x400000E0u: return DONG_KEY_LEFT_CTRL;
    case 0x400000E1u: return DONG_KEY_LEFT_SHIFT;
    case 0x400000E2u: return DONG_KEY_LEFT_ALT;
    case 0x400000E3u: return DONG_KEY_LEFT_META;
    case 0x400000E4u: return DONG_KEY_RIGHT_CTRL;
    case 0x400000E5u: return DONG_KEY_RIGHT_SHIFT;
    case 0x400000E6u: return DONG_KEY_RIGHT_ALT;
    case 0x400000E7u: return DONG_KEY_RIGHT_META;

    default:
        return DONG_KEY_UNKNOWN;
    }
}

static uint32_t fallback_scancode_for_dong_key(uint32_t dong_key) {
    /* USB HID usage codes (matching SDL_Scancode) used by 3D camera controls. */
    switch (dong_key) {
    case 'w': return 26u;
    case 'a': return 4u;
    case 's': return 22u;
    case 'd': return 7u;
    case 'q': return 20u;
    case 'e': return 8u;
    case DONG_KEY_SPACE: return 44u;
    case DONG_KEY_LEFT_CTRL: return 224u;
    case DONG_KEY_LEFT_SHIFT: return 225u;
    case DONG_KEY_RIGHT_CTRL: return 228u;
    case DONG_KEY_RIGHT_SHIFT: return 229u;
    default: return 0u;
    }
}

int dong_gpu_app_platform_init(DongGpuAppPlatform* ctx, const DongGpuAppPlatformConfig* cfg) {
    if (!ctx || !cfg) {
        return 0;
    }
    memset(ctx, 0, sizeof(*ctx));
    ctx->width = cfg->width > 0 ? cfg->width : 800;
    ctx->height = cfg->height > 0 ? cfg->height : 600;
    ctx->vsync = cfg->vsync ? 1 : 0;

    fprintf(stderr, "[DongApp] backend=gpu (in-dreaming/gpu native)\n");

    GpuWindow window = NULL;
    GpuDevice device = NULL;
    GpuSurface surface = NULL;
    GpuCommandQueue queue = NULL;
    DongGPUDriver* driver = NULL;
    int surface_configured = 0;
    int driver_initialized = 0;

    if (gpuPlatformInit() != GPU_SUCCESS) {
        fprintf(stderr, "[DongGpuAppPlatform] gpuPlatformInit failed\n");
        goto fail;
    }
    ctx->platform_ready = 1;

    GpuWindowDesc win_desc = {
        .title = cfg->title ? cfg->title : "Dong",
        .width = ctx->width,
        .height = ctx->height,
        .vsync = ctx->vsync ? true : false,
        .resizable = cfg->resizable ? true : false,
        .fullscreen = cfg->fullscreen ? true : false,
    };
    if (gpuCreateWindow(&win_desc, &window) != GPU_SUCCESS) {
        fprintf(stderr, "[DongGpuAppPlatform] gpuCreateWindow failed\n");
        goto fail;
    }
    /* Enable native UTF-8 / CJK / IME text input events from the window system. */
    gpuWindowStartTextInput(window);

    ctx->width = gpuWindowGetWidthInPixels(window);
    ctx->height = gpuWindowGetHeightInPixels(window);
    if (ctx->width == 0 || ctx->height == 0) {
        ctx->width = win_desc.width;
        ctx->height = win_desc.height;
    }

    GpuDeviceDesc dev_desc = {.appName = "dong_app"};
    if (gpuCreateDevice(&dev_desc, &device) != GPU_SUCCESS) {
        fprintf(stderr, "[DongGpuAppPlatform] gpuCreateDevice failed\n");
        goto fail;
    }

    if (gpuCreateSurface(device, window, dong_gpu_app_surface_type_for_device(device), &surface) != GPU_SUCCESS) {
        fprintf(stderr, "[DongGpuAppPlatform] gpuCreateSurface failed\n");
        goto fail;
    }

    ctx->surface_fmt = (uint32_t)dong_gpu_app_strip_srgb_format(gpuSurfaceGetPreferredFormat(surface));
    if (gpuSurfaceConfigure(surface, ctx->width, ctx->height, (GpuFormat)ctx->surface_fmt,
                            ctx->vsync ? true : false) != GPU_SUCCESS) {
        fprintf(stderr, "[DongGpuAppPlatform] gpuSurfaceConfigure failed\n");
        goto fail;
    }
    surface_configured = 1;

    if (gpuGetQueue(device, GPU_QUEUE_TYPE_GRAPHICS, &queue) != GPU_SUCCESS) {
        fprintf(stderr, "[DongGpuAppPlatform] gpuGetQueue failed\n");
        goto fail;
    }

    driver = dong_gpu_backend_create_driver();
    if (!driver) {
        fprintf(stderr, "[DongGpuAppPlatform] dong_gpu_backend_create_driver failed\n");
        goto fail;
    }

    dong_gpu_driver_set_external_device(driver, device, 0);
    dong_gpu_driver_set_external_swapchain(driver, surface, queue, 0);
    dong_gpu_driver_set_external_window(driver, window);
    dong_gpu_driver_set_embedded_mode(driver, 0);
    if (!dong_gpu_driver_initialize(driver)) {
        fprintf(stderr, "[DongGpuAppPlatform] dong_gpu_driver_initialize failed\n");
        goto fail;
    }
    driver_initialized = 1;

    DongPlatform* platform = dong_platform_get();
    if (!platform) {
        fprintf(stderr, "[DongGpuAppPlatform] dong_platform_get failed\n");
        goto fail;
    }
    dong_platform_set_gpu_driver(platform, driver);

    DongImageDecoder* image_decoder = dong_gpu_image_decoder_create();
    if (image_decoder) {
        dong_platform_set_image_decoder(platform, image_decoder);
    } else {
        fprintf(stderr, "[DongGpuAppPlatform] dong_gpu_image_decoder_create failed (images will not decode)\n");
    }

    ctx->window = window;
    ctx->device = device;
    ctx->surface = surface;
    ctx->queue = queue;
    ctx->driver = driver;
    ctx->image_decoder = image_decoder;
    ctx->text_input_enabled = 1;
    return 1;

fail:
    if (driver) {
        if (driver_initialized) {
            dong_gpu_driver_shutdown(driver);
        }
        dong_gpu_backend_destroy_driver(driver);
    }
    if (surface && device) {
        if (surface_configured) {
            gpuSurfaceUnconfigure(surface);
        }
        gpuDestroySurface(device, surface);
    }
    if (device) {
        gpuDestroyDevice(device);
    }
    if (window) {
        gpuDestroyWindow(window);
    }
    if (ctx->platform_ready) {
        gpuPlatformShutdown();
        ctx->platform_ready = 0;
    }
    return 0;
}

void dong_gpu_app_platform_shutdown(DongGpuAppPlatform* ctx) {
    if (!ctx) {
        return;
    }

    if (ctx->queue) {
        gpuQueueWaitOnHost((GpuCommandQueue)ctx->queue);
    }

    if (ctx->image_decoder) {
        DongPlatform* platform = dong_platform_get();
        if (platform) {
            dong_platform_set_image_decoder(platform, NULL);
        }
        dong_gpu_image_decoder_destroy((DongImageDecoder*)ctx->image_decoder);
        ctx->image_decoder = NULL;
    }

    if (ctx->driver) {
        DongPlatform* platform = dong_platform_get();
        if (platform) {
            dong_platform_set_gpu_driver(platform, NULL);
        }
        dong_gpu_driver_shutdown(ctx->driver);
        dong_gpu_backend_destroy_driver(ctx->driver);
        ctx->driver = NULL;
    }

    if (ctx->surface && ctx->device) {
        gpuSurfaceUnconfigure((GpuSurface)ctx->surface);
        gpuDestroySurface((GpuDevice)ctx->device, (GpuSurface)ctx->surface);
        ctx->surface = NULL;
    }
    if (ctx->device) {
        gpuDestroyDevice((GpuDevice)ctx->device);
        ctx->device = NULL;
    }
    if (ctx->window) {
        gpuDestroyWindow((GpuWindow)ctx->window);
        ctx->window = NULL;
    }
    if (ctx->platform_ready) {
        gpuPlatformShutdown();
        ctx->platform_ready = 0;
    }
    ctx->queue = NULL;
}

int dong_gpu_app_platform_poll_event(DongGpuAppPlatform* ctx, dong_app_event_t* out_event,
                                     dong_engine_t* engine) {
    if (!ctx || !out_event) {
        return 0;
    }

    memset(out_event, 0, sizeof(*out_event));
    out_event->type = DONG_APP_EVENT_NONE;

    GpuPlatformEvent ev;
    if (!gpuPollEvent(&ev)) {
        return ctx->quit ? 0 : 1;
    }

    switch (ev.type) {
    case GPU_PLATFORM_EVENT_QUIT:
        ctx->quit = 1;
        out_event->type = DONG_APP_EVENT_QUIT;
        break;
    case GPU_PLATFORM_EVENT_RESIZE: {
        uint32_t new_w = 0;
        uint32_t new_h = 0;
        if (ctx->window) {
            new_w = gpuWindowGetWidthInPixels((GpuWindow)ctx->window);
            new_h = gpuWindowGetHeightInPixels((GpuWindow)ctx->window);
        }
        if (new_w == 0 || new_h == 0) {
            new_w = ev.resize.width;
            new_h = ev.resize.height;
        }
        /* Skip minimized 0x0 resize events to avoid invalid swapchain reconfiguration. */
        if (new_w == 0 || new_h == 0) {
            break;
        }
        ctx->width = new_w;
        ctx->height = new_h;
        if (ctx->surface) {
            if (ctx->queue) {
                gpuQueueWaitOnHost((GpuCommandQueue)ctx->queue);
            }
            gpuSurfaceConfigure((GpuSurface)ctx->surface, ctx->width, ctx->height,
                                (GpuFormat)ctx->surface_fmt, ctx->vsync ? true : false);
        }
        out_event->type = DONG_APP_EVENT_WINDOW_RESIZED;
        out_event->window_resized.width = ctx->width;
        out_event->window_resized.height = ctx->height;
        if (engine) {
            (void)dong_engine_resize(engine, ctx->width, ctx->height);
        }
        break;
    }
    case GPU_PLATFORM_EVENT_MOUSE_MOVE:
        out_event->type = DONG_APP_EVENT_MOUSE_MOVE;
        out_event->mouse_move.x = ev.mouse.x;
        out_event->mouse_move.y = ev.mouse.y;
        break;
    case GPU_PLATFORM_EVENT_MOUSE_BUTTON_DOWN:
    case GPU_PLATFORM_EVENT_MOUSE_BUTTON_UP:
        out_event->type = DONG_APP_EVENT_MOUSE_BUTTON;
        out_event->mouse_button.button = (int32_t)ev.mouse.button;
        out_event->mouse_button.pressed = (ev.type == GPU_PLATFORM_EVENT_MOUSE_BUTTON_DOWN) ? 1 : 0;
        out_event->mouse_button.x = ev.mouse.x;
        out_event->mouse_button.y = ev.mouse.y;
        if (ev.mouse.button == DONG_MOUSE_BUTTON_RIGHT) {
            ctx->right_mouse_down = out_event->mouse_button.pressed;
        }
        break;
    case GPU_PLATFORM_EVENT_KEY_DOWN:
    case GPU_PLATFORM_EVENT_KEY_UP: {
        const uint32_t dong_key = map_platform_keycode_to_dong(ev.key.keycode);
        out_event->type = DONG_APP_EVENT_KEY;
        out_event->key.key_code = dong_key;
        out_event->key.scancode = ev.key.scancode ? ev.key.scancode : fallback_scancode_for_dong_key(dong_key);
        out_event->key.pressed = (ev.type == GPU_PLATFORM_EVENT_KEY_DOWN) ? 1 : 0;
        out_event->key.repeat = ev.key.repeat ? 1 : 0;
        break;
    }
    case GPU_PLATFORM_EVENT_MOUSE_WHEEL:
        out_event->type = DONG_APP_EVENT_MOUSE_WHEEL;
        out_event->mouse_wheel.x = ev.wheel.x;
        out_event->mouse_wheel.y = ev.wheel.y;
        out_event->mouse_wheel.delta_x = ev.wheel.delta_x;
        out_event->mouse_wheel.delta_y = ev.wheel.delta_y;
        break;
    case GPU_PLATFORM_EVENT_TEXT_INPUT:
        if (ctx->text_input_enabled && ev.text_input.text[0] != '\0') {
            out_event->type = DONG_APP_EVENT_TEXT;
            size_t copy_len = sizeof(ev.text_input.text);
            if (copy_len >= sizeof(ctx->text_buf)) {
                copy_len = sizeof(ctx->text_buf) - 1;
            }
            memcpy(ctx->text_buf, ev.text_input.text, copy_len);
            ctx->text_buf[copy_len] = '\0';
            out_event->text.text = ctx->text_buf;
        }
        break;
    case GPU_PLATFORM_EVENT_TEXT_EDITING:
        if (ctx->text_input_enabled) {
            out_event->type = DONG_APP_EVENT_TEXT_EDITING;
            size_t copy_len = sizeof(ev.text_editing.text);
            if (copy_len >= sizeof(ctx->edit_buf)) {
                copy_len = sizeof(ctx->edit_buf) - 1;
            }
            memcpy(ctx->edit_buf, ev.text_editing.text, copy_len);
            ctx->edit_buf[copy_len] = '\0';
            out_event->text_editing.text = ctx->edit_buf;
            out_event->text_editing.cursor = ev.text_editing.start;
            out_event->text_editing.selection_length = ev.text_editing.length;
        }
        break;
    default:
        break;
    }

    return ctx->quit ? 0 : 1;
}

void dong_gpu_app_platform_present_clear(DongGpuAppPlatform* ctx) {
    if (!ctx || !ctx->device || !ctx->surface || !ctx->queue) {
        return;
    }

    GpuSurfaceTexture backbuffer = NULL;
    if (gpuSurfaceAcquireNextImage((GpuSurface)ctx->surface, &backbuffer) != GPU_SUCCESS) {
        return;
    }

    GpuCommandEncoder encoder = gpuBeginCommandEncoder((GpuDevice)ctx->device, (GpuCommandQueue)ctx->queue);
    if (!encoder) {
        gpuSurfaceTextureRelease(backbuffer);
        return;
    }

    GpuRenderPassColorAttachment color = {0};
    color.attachment = backbuffer;
    color.loadOp = GPU_LOAD_OP_CLEAR;
    color.storeOp = GPU_STORE_OP_STORE;
    color.clearValue[0] = 0.1f;
    color.clearValue[1] = 0.1f;
    color.clearValue[2] = 0.1f;
    color.clearValue[3] = 1.0f;

    GpuRenderPassDesc rp = {0};
    rp.colorAttachmentCount = 1;
    rp.colorAttachments = &color;

    GpuRenderPassEncoder pass = gpuCmdBeginRenderPass(encoder, &rp);
    if (pass) {
        gpuCmdEndRenderPass(pass);
    }

    GpuCommandBuffer cmd = gpuFinishCommandEncoder(encoder);
    if (cmd) {
        gpuQueueSubmit((GpuCommandQueue)ctx->queue, 1, &cmd);
    }

    gpuSurfacePresent((GpuSurface)ctx->surface);
    gpuSurfaceTextureRelease(backbuffer);
}

void dong_gpu_app_platform_set_text_input(DongGpuAppPlatform* ctx, int enable) {
    if (!ctx) {
        return;
    }
    ctx->text_input_enabled = enable ? 1 : 0;
    if (ctx->window) {
        if (ctx->text_input_enabled) {
            gpuWindowStartTextInput((GpuWindow)ctx->window);
        } else {
            gpuWindowStopTextInput((GpuWindow)ctx->window);
        }
    }
}

void dong_gpu_app_platform_set_cursor(DongGpuAppPlatform* ctx, const char* css_cursor) {
    if (!ctx || !ctx->window) {
        return;
    }
    gpuWindowSetCursor((GpuWindow)ctx->window, css_cursor);
}

void dong_gpu_app_platform_set_window_title(DongGpuAppPlatform* ctx, const char* title) {
    if (!ctx || !ctx->window || !title) {
        return;
    }
    gpuWindowSetTitle((GpuWindow)ctx->window, title);
}
