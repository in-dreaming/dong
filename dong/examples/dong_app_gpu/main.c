/**
 * Dong App (AppCore v2) - Standalone HTML/CSS viewer.
 *
 * Pure C11 using AppCore v2 (dong_app.h): zero SDL3, zero QuickJS, zero dong.h.
 *
 * Usage:
 *   dong_app [--html <file.html>] [--width <w>] [--height <h>]
 *            [--headless] [--frames <n>] [--dump <path.png|bmp>]
 */

#include "dong_app.h"
#include "dong_view_v2.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char* DEFAULT_HTML =
    "<!DOCTYPE html>\n"
    "<html>\n"
    "<head>\n"
    "    <meta charset=\"utf-8\">\n"
    "    <style>\n"
    "        body {\n"
    "            background: linear-gradient(135deg, #0f172a 0%, #1e1b4b 55%, #16213e 100%);\n"
    "            color: #e2e8f0;\n"
    "            font-family: sans-serif;\n"
    "            display: flex;\n"
    "            justify-content: center;\n"
    "            align-items: center;\n"
    "            width: 100vw;\n"
    "            height: 100vh;\n"
    "            margin: 0;\n"
    "        }\n"
    "        .container {\n"
    "            text-align: center;\n"
    "            padding: 44px 56px;\n"
    "            background: rgba(255, 255, 255, 0.06);\n"
    "            border: 1px solid rgba(56, 189, 248, 0.35);\n"
    "            border-radius: 20px;\n"
    "            box-shadow: 0 24px 60px rgba(0, 0, 0, 0.45);\n"
    "        }\n"
    "        h1 {\n"
    "            color: #38bdf8;\n"
    "            margin: 0 0 12px 0;\n"
    "            font-size: 40px;\n"
    "        }\n"
    "        p {\n"
    "            margin: 0;\n"
    "            font-size: 18px;\n"
    "            color: #cbd5e1;\n"
    "        }\n"
    "    </style>\n"
    "</head>\n"
    "<body>\n"
    "    <div class=\"container\">\n"
    "        <h1>Dong UI Engine v2</h1>\n"
    "        <p>Vulkan + Slug Vector Text + Taffy Layout</p>\n"
    "    </div>\n"
    "</body>\n"
    "</html>\n";

static void print_usage(void) {
    fprintf(stderr,
            "Usage: dong_app [--html <file.html>] [--width <w>] [--height <h>]\n"
            "                [--watch] [--headless] [--frames <n>] [--dump <path.png|bmp>]\n");
}

static void on_app_event(void* user_data, const dong_app_event_t* event) {
    dong_app_t* app = (dong_app_t*)user_data;
    if (app && event && event->type == DONG_APP_EVENT_KEY && event->key.pressed) {
        if (event->key.key_code == DONG_APP_KEY_ESCAPE) {
            dong_app_quit(app);
        }
    }
}

int main(int argc, char** argv) {
    const char* html_file = NULL;
    const char* dump_path = NULL;
    uint32_t width = 960;
    uint32_t height = 540;
    int headless = 0;
    int watch = 0;
    int auto_quit_frames = 0;

    const char* aq_env = getenv("DONG_AUTO_QUIT");
    if (aq_env && aq_env[0]) {
        auto_quit_frames = atoi(aq_env);
    }

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--html") == 0 && i + 1 < argc) {
            html_file = argv[++i];
        } else if (strcmp(argv[i], "--width") == 0 && i + 1 < argc) {
            int v = atoi(argv[++i]);
            if (v > 0) {
                width = (uint32_t)v;
            }
        } else if (strcmp(argv[i], "--height") == 0 && i + 1 < argc) {
            int v = atoi(argv[++i]);
            if (v > 0) {
                height = (uint32_t)v;
            }
        } else if (strcmp(argv[i], "--headless") == 0) {
            headless = 1;
        } else if (strcmp(argv[i], "--watch") == 0) {
            watch = 1;
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            auto_quit_frames = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--dump") == 0 && i + 1 < argc) {
            dump_path = argv[++i];
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            print_usage();
            return 0;
        } else {
            fprintf(stderr, "[dong_app] Unknown argument: %s\n", argv[i]);
            print_usage();
            return 1;
        }
    }

    dong_app_config_t cfg = {0};
    cfg.title = html_file ? html_file : "Dong App v2";
    cfg.width = width;
    cfg.height = height;
    cfg.resizable = 1;
    cfg.enable_dong = 1;
    cfg.vsync = 1;
    cfg.headless = headless;

    dong_app_t* app = dong_app_create(&cfg);
    if (!app) {
        fprintf(stderr, "[dong_app] Failed to create application\n");
        return 1;
    }

    dong_app_set_event_callback(app, on_app_event, app);
    dong_app_enable_text_input(app, 1);

    if (html_file) {
        if (!dong_app_load_html_file(app, html_file)) {
            fprintf(stderr, "[dong_app] Failed to load HTML file: %s\n", html_file);
            dong_app_destroy(app);
            return 1;
        }
        printf("[dong_app] Loaded: %s\n", html_file);
        if (watch) {
            DongView* v = dong_app_get_view(app);
            if (v) {
                DongStringView psv = {html_file, strlen(html_file)};
                (void)dong_view_v2_enable_live_reload(v, psv);
                printf("[dong_app] Live reload enabled for: %s\n", html_file);
            }
        }
    } else {
        if (!dong_app_load_html(app, DEFAULT_HTML)) {
            fprintf(stderr, "[dong_app] Failed to load default HTML\n");
            dong_app_destroy(app);
            return 1;
        }
    }

    if (dong_app_is_headless(app) && auto_quit_frames <= 0) {
        auto_quit_frames = 1;
    }

    printf("[dong_app] Running (%ux%u, %s)...\n",
           width, height, dong_app_is_headless(app) ? "headless" : "windowed");

    int frame = 0;
    int dumped = 0;
    int exit_code = 0;

    while (dong_app_is_running(app) && dong_app_poll_events(app)) {
        dong_app_present(app);
        ++frame;

        if (dump_path && !dumped && (auto_quit_frames <= 0 || frame >= auto_quit_frames)) {
            if (dong_app_dump_frame(app, dump_path)) {
                printf("[dong_app] Dumped frame %d -> %s\n", frame, dump_path);
            } else {
                fprintf(stderr, "[dong_app] Failed to dump frame -> %s\n", dump_path);
                exit_code = 1;
            }
            dumped = 1;
        }

        if (auto_quit_frames > 0 && frame >= auto_quit_frames) {
            printf("[dong_app] Auto-quit after %d frames\n", frame);
            break;
        }
    }

    printf("[dong_app] Shutting down...\n");
    dong_app_destroy(app);
    return exit_code;
}
