/**
 * Minimal Dong v2 Demo (AppCore v2 + Vulkan + Slug vector text)
 *
 * Usage:
 *   minimal_dong_demo [--headless] [--frames N] [--dump <path.png|bmp>]
 */

#include "dong_app.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char* DEMO_HTML =
    "<!DOCTYPE html>\n"
    "<html>\n"
    "<head>\n"
    "  <meta charset='utf-8'>\n"
    "  <style>\n"
    "    body {\n"
    "      font-family: sans-serif;\n"
    "      display: flex;\n"
    "      justify-content: center;\n"
    "      align-items: center;\n"
    "      width: 100vw;\n"
    "      height: 100vh;\n"
    "      margin: 0;\n"
    "      background: linear-gradient(135deg, #667eea 0%, #764ba2 100%);\n"
    "    }\n"
    "    .card {\n"
    "      background: #ffffff;\n"
    "      color: #1e293b;\n"
    "      border-radius: 18px;\n"
    "      padding: 40px 56px;\n"
    "      text-align: center;\n"
    "      box-shadow: 0 20px 48px rgba(15, 23, 42, 0.35);\n"
    "    }\n"
    "    h1 { margin: 0 0 12px 0; font-size: 40px; color: #312e81; }\n"
    "    p { margin: 0; font-size: 18px; color: #475569; }\n"
    "  </style>\n"
    "</head>\n"
    "<body>\n"
    "  <div class='card'>\n"
    "    <h1>Hello Dong v2!</h1>\n"
    "    <p>Vulkan + Slug Vector Text + Taffy Layout</p>\n"
    "  </div>\n"
    "</body>\n"
    "</html>\n";

int main(int argc, char** argv) {
    int headless = 0;
    int auto_quit = 0;
    const char* dump_path = NULL;

    const char* aq_env = getenv("DONG_AUTO_QUIT");
    if (aq_env && aq_env[0]) {
        auto_quit = atoi(aq_env);
    }

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--headless") == 0) {
            headless = 1;
        } else if (strcmp(argv[i], "--dump") == 0 && i + 1 < argc) {
            dump_path = argv[++i];
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            auto_quit = atoi(argv[++i]);
        }
    }

    dong_app_config_t cfg = {0};
    cfg.title = "Minimal Dong v2 Demo";
    cfg.width = 800;
    cfg.height = 600;
    cfg.resizable = 1;
    cfg.enable_dong = 1;
    cfg.vsync = 1;
    cfg.headless = headless;

    dong_app_t* app = dong_app_create(&cfg);
    if (!app) {
        fprintf(stderr, "[minimal] dong_app_create failed\n");
        return 1;
    }
    if (!dong_app_load_html(app, DEMO_HTML)) {
        fprintf(stderr, "[minimal] dong_app_load_html failed\n");
        dong_app_destroy(app);
        return 1;
    }

    if (dong_app_is_headless(app) && auto_quit <= 0) {
        auto_quit = 1;
    }

    int frame = 0;
    int dumped = 0;
    int exit_code = 0;
    while (dong_app_is_running(app) && dong_app_poll_events(app)) {
        dong_app_present(app);
        ++frame;
        if (dump_path && !dumped && (auto_quit <= 0 || frame >= auto_quit)) {
            if (!dong_app_dump_frame(app, dump_path)) {
                fprintf(stderr, "[minimal] Failed to dump frame to %s\n", dump_path);
                exit_code = 1;
            }
            dumped = 1;
        }
        if (auto_quit > 0 && frame >= auto_quit) {
            break;
        }
    }

    dong_app_destroy(app);
    return exit_code;
}
