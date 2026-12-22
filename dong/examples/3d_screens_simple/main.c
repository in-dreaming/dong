/**
 * Dong v2 - 3D HTML Gallery (Pure C11, AppCore v2 + Native C ABI DOM HUD)
 *
 * Zero SDL3, zero QuickJS, zero legacy dong.h.
 *
 * Showcases 6 curated zones (24 real HTML/CSS panels + 6 glowing zone title
 * billboards = 30 live 3D screens) plus a live HUD overlay driven directly via
 * the zero-marshal `dong_dom_*` / `dong_style_*` C ABI.
 *
 * Controls:
 *   - Right mouse + mouse: Look around
 *   - WASD: Move forward/back/left/right
 *   - Space/E: Up, Ctrl/Q: Down
 *   - Shift: Sprint
 *   - Left click / Scroll: Interact with HTML screens
 *   - F1 / H: Toggle help panel (via native dong_style_* C ABI)
 *   - ESC: Exit
 *
 * Usage:
 *   3d_screens_simple [--width W] [--height H] [--headless] [--frames N]
 *                     [--dump <file.png|bmp>] [--dump-dir <dir>]
 *                     [--camera x,y,z,yaw,pitch]
 */

#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "dong_app.h"
#include "dong_math.h"
#include "dong_scene3d.h"
#include "dong_overlay.h"
#include "dong_view_v2.h"
#include "dong_tsfg_abi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

static dong_scene3d_t* g_scene = NULL;
static dong_app_t* g_app = NULL;
static int g_toggle_help_requested = 0;

static DongStringView make_sv(const char* s) {
    DongStringView sv;
    sv.ptr = s;
    sv.len = s ? strlen(s) : 0u;
    return sv;
}

static void on_app_event(void* user_data, const dong_app_event_t* event) {
    (void)user_data;
    if (g_scene) {
        dong_scene3d_process_event(g_scene, event);
    }
    if (event && event->type == DONG_APP_EVENT_KEY && event->key.pressed && !event->key.repeat) {
        const int typing = g_scene ? dong_scene3d_is_text_input_focused(g_scene) : 0;
        if (event->key.key_code == DONG_APP_KEY_F1 ||
            (!typing && (event->key.key_code == 'h' || event->key.key_code == 'H'))) {
            g_toggle_help_requested = 1;
        } else if (event->key.key_code == DONG_APP_KEY_ESCAPE && g_app) {
            dong_app_quit(g_app);
        }
    }
}

/* ============================================================================
 * Inline Dong v2 Showcase Card (Zone 1, Panel 1)
 * ============================================================================ */

static const char DONG_V2_SHOWCASE_HTML[] =
    "<!DOCTYPE html>\n"
    "<html>\n"
    "<head>\n"
    "<meta charset=\"utf-8\">\n"
    "<style>\n"
    "  * { box-sizing: border-box; margin: 0; padding: 0; }\n"
    "  body {\n"
    "    width: 800px; height: 540px; padding: 24px;\n"
    "    font-family: sans-serif; color: #f8fafc;\n"
    "    background: linear-gradient(135deg, #0b1120 0%, #172554 55%, #311042 100%);\n"
    "    display: flex; flex-direction: column; gap: 16px;\n"
    "  }\n"
    "  .hero {\n"
    "    padding: 18px 22px;\n"
    "    border-radius: 26px 8px 26px 8px;\n"
    "    background: radial-gradient(circle at 20% 25%, #2563eb, #0f172a 85%);\n"
    "    border: 2px solid rgba(56, 189, 248, 0.55);\n"
    "    box-shadow: inset 0 0 28px rgba(56, 189, 248, 0.35), 0 12px 24px rgba(0, 0, 0, 0.45);\n"
    "  }\n"
    "  .hero h1 { font-size: 32px; color: #e0f2fe; margin-bottom: 6px; }\n"
    "  .hero p { font-size: 16px; color: #bae6fd; }\n"
    "  .grid {\n"
    "    display: grid;\n"
    "    grid-template-columns: 1fr 1fr;\n"
    "    grid-template-rows: 1fr 1fr;\n"
    "    gap: 14px;\n"
    "    flex: 1;\n"
    "  }\n"
    "  .card {\n"
    "    padding: 16px 18px;\n"
    "    border-radius: 18px 6px 18px 6px;\n"
    "    background: rgba(15, 23, 42, 0.72);\n"
    "    border: 1px solid rgba(148, 163, 184, 0.35);\n"
    "    box-shadow: inset 0 2px 14px rgba(15, 23, 42, 0.9);\n"
    "  }\n"
    "  .card-a { background: linear-gradient(145deg, rgba(14, 165, 233, 0.28), rgba(15, 23, 42, 0.85)); border-color: #38bdf8; }\n"
    "  .card-b { background: linear-gradient(145deg, rgba(16, 185, 129, 0.28), rgba(15, 23, 42, 0.85)); border-color: #34d399; }\n"
    "  .card-c { background: linear-gradient(145deg, rgba(245, 158, 11, 0.28), rgba(15, 23, 42, 0.85)); border-color: #fbbf24; }\n"
    "  .card-d { background: linear-gradient(145deg, rgba(217, 70, 239, 0.28), rgba(15, 23, 42, 0.85)); border-color: #e879f9; }\n"
    "  .card h2 { font-size: 20px; margin-bottom: 6px; color: #ffffff; }\n"
    "  .card p { font-size: 14px; color: #cbd5e1; line-height: 1.4; }\n"
    "</style>\n"
    "</head>\n"
    "<body>\n"
    "  <div class=\"hero\">\n"
    "    <h1>Dong v2 Engine \xF0\x9F\x9A\x80 \xE6\xB8\xB2\xE6\x9F\x93\xE5\xBC\x95\xE6\x93\x8E</h1>\n"
    "    <p>Vulkan + Slug Vector Text + Taffy CSS Grid/Flex + Zero-Marshal C ABI \xE2\x9C\xA8</p>\n"
    "  </div>\n"
    "  <div class=\"grid\">\n"
    "    <div class=\"card card-a\">\n"
    "      <h2>CSS Grid &amp; Flex</h2>\n"
    "      <p>Taffy 0.17 layout with track sizing, gaps, and asymmetric rounded cards.</p>\n"
    "    </div>\n"
    "    <div class=\"card card-b\">\n"
    "      <h2>Slug Vector Text</h2>\n"
    "      <p>\xE4\xB8\xAD\xE6\x96\x87\xE6\x8E\x92\xE7\x89\x88 + Latin + Color Emoji \xF0\x9F\x8E\xA8 \xF0\x9F\x94\xA5 \xF0\x9F\x98\x80</p>\n"
    "    </div>\n"
    "    <div class=\"card card-c\">\n"
    "      <h2>Gradients &amp; Shadows</h2>\n"
    "      <p>Linear &amp; radial gradients, inset box-shadows, and analytical SDF AA.</p>\n"
    "    </div>\n"
    "    <div class=\"card card-d\">\n"
    "      <h2>Zero-QuickJS HUD</h2>\n"
    "      <p>Direct native C11 DOM/style mutation via dong_tsfg_abi.h (0 JS runtime).</p>\n"
    "    </div>\n"
    "  </div>\n"
    "</body>\n"
    "</html>\n";

/* Inline CSS Animation + Backdrop-Filter + Filter + Multi-Shadow Showcase */
static const char DONG_V2_EFFECTS_ANIM_HTML[] =
    "<!DOCTYPE html>\n"
    "<html>\n"
    "<head>\n"
    "<meta charset=\"utf-8\">\n"
    "<style>\n"
    "  * { box-sizing: border-box; margin: 0; padding: 0; }\n"
    "  body {\n"
    "    position: relative; width: 800px; height: 540px; padding: 24px; font-family: sans-serif; color: #f8fafc;\n"
    "    background: conic-gradient(from 45deg at 50% 50%, #1e1b4b, #0ea5e9, #9333ea, #f59e0b, #1e1b4b);\n"
    "    display: flex; flex-direction: column; gap: 18px; justify-content: center; align-items: center;\n"
    "    overflow: hidden;\n"
    "  }\n"
    "  .bg-orb-a {\n"
    "    position: absolute; top: 36px; left: 52px; width: 220px; height: 220px; border-radius: 50%;\n"
    "    background: linear-gradient(135deg, #facc15, #f97316); border: 10px solid #ffffff;\n"
    "  }\n"
    "  .bg-orb-b {\n"
    "    position: absolute; bottom: 28px; right: 64px; width: 240px; height: 150px; border-radius: 28px;\n"
    "    background: linear-gradient(135deg, #22d3ee, #ec4899); border: 8px solid #fef08a;\n"
    "  }\n"
    "  @keyframes pulseGlow {\n"
    "    0%   { transform: scale(0.96); opacity: 0.85; }\n"
    "    50%  { transform: scale(1.04); opacity: 1.0; }\n"
    "    100% { transform: scale(0.96); opacity: 0.85; }\n"
    "  }\n"
    "  @keyframes driftBar {\n"
    "    0%   { transform: translateX(-40px); }\n"
    "    50%  { transform: translateX(40px); }\n"
    "    100% { transform: translateX(-40px); }\n"
    "  }\n"
    "  .glass {\n"
    "    position: relative; z-index: 2; width: 720px; padding: 26px 32px; border-radius: 22px;\n"
    "    background: rgba(15, 23, 42, 0.42);\n"
    "    backdrop-filter: blur(14px) saturate(140%);\n"
    "    border: 2px solid rgba(255, 255, 255, 0.35);\n"
    "    box-shadow: 0 24px 48px rgba(0,0,0,0.45), 0 0 24px rgba(56,189,248,0.4), inset 0 1px 1px rgba(255,255,255,0.4);\n"
    "  }\n"
    "  .glass h1 { font-size: 30px; margin-bottom: 8px; color: #ffffff; }\n"
    "  .glass p { font-size: 15px; color: #e2e8f0; margin-bottom: 18px; }\n"
    "  .row { display: flex; gap: 16px; align-items: center; }\n"
    "  .pill {\n"
    "    flex: 1; padding: 14px 18px; border-radius: 14px; text-align: center;\n"
    "    background: linear-gradient(135deg, #38bdf8, #818cf8); font-weight: bold; font-size: 16px;\n"
    "    animation: pulseGlow 2.4s ease-in-out infinite;\n"
    "    box-shadow: 0 8px 20px rgba(56,189,248,0.45);\n"
    "  }\n"
    "  .sepia-card {\n"
    "    flex: 1; padding: 14px 18px; border-radius: 14px; text-align: center;\n"
    "    background: linear-gradient(135deg, #f43f5e, #f59e0b); font-weight: bold; font-size: 16px;\n"
    "    filter: hue-rotate(40deg) saturate(1.3);\n"
    "    animation: driftBar 3.0s ease-in-out infinite;\n"
    "  }\n"
    "</style>\n"
    "</head>\n"
    "<body>\n"
    "  <div class=\"bg-orb-a\"></div>\n"
    "  <div class=\"bg-orb-b\"></div>\n"
    "  <div class=\"glass\">\n"
    "    <h1>GPU Backdrop-Filter + @keyframes</h1>\n"
    "    <p>Separable 13-tap Gaussian Blur &bull; Conic Gradient &bull; Multi Box-Shadow &bull; CSS Filter Matrix</p>\n"
    "    <div class=\"row\">\n"
    "      <div class=\"pill\">@keyframes pulseGlow</div>\n"
    "      <div class=\"sepia-card\">filter + driftBar</div>\n"
    "    </div>\n"
    "  </div>\n"
    "</body>\n"
    "</html>\n";

/* Inline Native <video controls> + object-fit Showcase (Zone 2) */
static const char DONG_V2_VIDEO_CONTROLS_HTML[] =
    "<!DOCTYPE html>\n"
    "<html>\n"
    "<head>\n"
    "<meta charset=\"utf-8\">\n"
    "<style>\n"
    "  * { box-sizing: border-box; margin: 0; padding: 0; }\n"
    "  body {\n"
    "    width: 800px; height: 540px; padding: 20px; font-family: sans-serif; color: #f8fafc;\n"
    "    background: linear-gradient(160deg, #0b1120 0%, #111827 100%);\n"
    "    display: flex; flex-direction: column; gap: 14px;\n"
    "  }\n"
    "  h1 { font-size: 20px; color: #f8fafc; }\n"
    "  .sub { font-size: 13px; color: #94a3b8; }\n"
    "  .main-vid {\n"
    "    width: 760px; height: 420px; border-radius: 14px; object-fit: cover;\n"
    "    background: #020617; border: 2px solid rgba(244, 63, 94, 0.5);\n"
    "  }\n"
    "</style>\n"
    "</head>\n"
    "<body>\n"
    "  <div>\n"
    "    <h1>Native &lt;video controls&gt; (Media Foundation NV12 &rarr; GPU YUV)</h1>\n"
    "    <div class=\"sub\">Click video to play/pause &bull; Click progress bar to seek &bull; Continuous loop</div>\n"
    "  </div>\n"
    "  <video class=\"main-vid\" src=\"video/snow.mp4\" poster=\"images/bg.png\" autoplay loop muted controls></video>\n"
    "</body>\n"
    "</html>\n";

/* ============================================================================
 * Curated 6-Zone Gallery Definitions (24 floor panels + 6 zone billboards)
 * ============================================================================ */

typedef struct {
    const char* html_file;     /* NULL for inline html_content */
    const char* html_content;  /* Used when html_file == NULL */
    const char* label;         /* Log label */
    uint32_t rt_width;
    uint32_t rt_height;
    float screen_width;
    float screen_height;
} FloorPanel;

typedef struct {
    const char* zone_title;
    const char* zone_subtitle;
    const char* accent_hex;
    const char* glow_rgba;
    int panel_count;
    const FloorPanel* panels;
} ZoneRow;

static const FloorPanel k_zone_tsfg[] = {
    {NULL, DONG_V2_SHOWCASE_HTML, "inline:dong_v2_showcase", 800, 540, 3.85f, 2.60f},
    {"tsfg-counter/index.html", NULL, "tsfg-counter/index.html", 800, 540, 3.85f, 2.60f},
    {"tsfg-game-hud/index.html", NULL, "tsfg-game-hud/index.html", 800, 540, 3.85f, 2.60f},
    {"tsfg-todo/index.html", NULL, "tsfg-todo/index.html", 800, 540, 3.85f, 2.60f},
};

static const FloorPanel k_zone_video[] = {
    {NULL, DONG_V2_VIDEO_CONTROLS_HTML, "inline:video_controls_showcase", 800, 540, 3.85f, 2.60f},
    {"video/video_play_test.html", NULL, "video/video_play_test.html", 980, 540, 4.00f, 2.40f},
    {"video/video_acceptance.html", NULL, "video/video_acceptance.html", 800, 540, 3.85f, 2.60f},
    {"video/video_test.html", NULL, "video/video_test.html", 800, 540, 3.85f, 2.60f},
};

static const FloorPanel k_zone_effects[] = {
    {NULL, DONG_V2_EFFECTS_ANIM_HTML, "inline:css_anim_backdrop_filter", 800, 540, 3.85f, 2.60f},
    {"tests/test_conic_basic.html", NULL, "tests/test_conic_basic.html", 800, 540, 3.85f, 2.60f},
    {"tests/text_shadow_test.html", NULL, "tests/text_shadow_test.html", 800, 540, 3.85f, 2.60f},
    {"tests/outline_test.html", NULL, "tests/outline_test.html", 800, 540, 3.85f, 2.60f},
};

static const FloorPanel k_zone_controls[] = {
    {"tests/test_select_keyboard.html", NULL, "tests/test_select_keyboard.html", 800, 540, 3.85f, 2.60f},
    {"tests/test_details_summary_basic.html", NULL, "tests/test_details_summary_basic.html", 800, 540, 3.85f, 2.60f},
    {"tests/test_table_layout.html", NULL, "tests/test_table_layout.html", 800, 540, 3.85f, 2.60f},
    {"dong-ui/demo.html", NULL, "dong-ui/demo.html", 800, 540, 3.85f, 2.60f},
};

static const FloorPanel k_zone_layout[] = {
    {"tests/test_grid_basic.html", NULL, "tests/test_grid_basic.html", 800, 540, 3.85f, 2.60f},
    {"tests/test_aspect_ratio_flex.html", NULL, "tests/test_aspect_ratio_flex.html", 800, 540, 3.85f, 2.60f},
    {"tests/test_display_contents_layout.html", NULL, "tests/test_display_contents_layout.html", 800, 540, 3.85f, 2.60f},
    {"tests/test_sticky_scroll_top.html", NULL, "tests/test_sticky_scroll_top.html", 800, 540, 3.85f, 2.60f},
};

static const FloorPanel k_zone_typography[] = {
    {"tests/chinese_font_sizes_test.html", NULL, "tests/chinese_font_sizes_test.html", 800, 540, 3.85f, 2.60f},
    {"tests/test_colr_emoji.html", NULL, "tests/test_colr_emoji.html", 800, 540, 3.85f, 2.60f},
    {"gamelikeui/game_ui_offline.html", NULL, "gamelikeui/game_ui_offline.html", 960, 600, 4.00f, 2.50f},
    {"tests/image_test.html", NULL, "tests/image_test.html", 800, 540, 3.85f, 2.60f},
};

static const ZoneRow ZONE_ROWS[] = {
    {
        "tsfg Apps / v2 Core",
        "ZONE 01",
        "#38bdf8",
        "rgba(56, 189, 248, 0.45)",
        (int)(sizeof(k_zone_tsfg) / sizeof(k_zone_tsfg[0])),
        k_zone_tsfg
    },
    {
        "Video (MF + YUV)",
        "ZONE 02",
        "#f43f5e",
        "rgba(244, 63, 94, 0.45)",
        (int)(sizeof(k_zone_video) / sizeof(k_zone_video[0])),
        k_zone_video
    },
    {
        "CSS Anim & Effects",
        "ZONE 03",
        "#e879f9",
        "rgba(232, 121, 249, 0.45)",
        (int)(sizeof(k_zone_effects) / sizeof(k_zone_effects[0])),
        k_zone_effects
    },
    {
        "Controls & Tables",
        "ZONE 04",
        "#fbbf24",
        "rgba(251, 191, 36, 0.45)",
        (int)(sizeof(k_zone_controls) / sizeof(k_zone_controls[0])),
        k_zone_controls
    },
    {
        "Layout / Grid",
        "ZONE 05",
        "#34d399",
        "rgba(52, 211, 153, 0.45)",
        (int)(sizeof(k_zone_layout) / sizeof(k_zone_layout[0])),
        k_zone_layout
    },
    {
        "Typography / Game UI",
        "ZONE 06",
        "#a78bfa",
        "rgba(167, 139, 250, 0.45)",
        (int)(sizeof(k_zone_typography) / sizeof(k_zone_typography[0])),
        k_zone_typography
    },
};

static const int NUM_ZONE_ROWS = (int)(sizeof(ZONE_ROWS) / sizeof(ZONE_ROWS[0]));

/* ============================================================================
 * Portable Data Root Discovery (Zero SDL)
 * ============================================================================ */

static int is_data_dir(const char* dir) {
    if (!dir || !dir[0]) return 0;
    char probe[1024];
    snprintf(probe, sizeof(probe), "%s/tests/test_grid_basic.html", dir);
    FILE* f = fopen(probe, "r");
    if (f) {
        fclose(f);
        return 1;
    }
    snprintf(probe, sizeof(probe), "%s/hud.html", dir);
    f = fopen(probe, "r");
    if (f) {
        fclose(f);
        return 1;
    }
    return 0;
}

static void try_set_data_path(const char* candidate, char* out, size_t out_size) {
    if (!candidate || !candidate[0] || out[0]) return;
    if (!is_data_dir(candidate)) return;
    snprintf(out, out_size, "%s", candidate);
    printf("[Scene3D] Found data directory: %s\n", out);
}

static void try_set_data_path_from_base(const char* base, const char* suffix, char* out, size_t out_size) {
    if (!base || !base[0] || !suffix || !suffix[0] || out[0]) return;
    char candidate[1024];
    snprintf(candidate, sizeof(candidate), "%s%s", base, suffix);
    try_set_data_path(candidate, out, out_size);
}

static void get_exe_dir(char* out, size_t out_size) {
    if (!out || out_size == 0) return;
    out[0] = '\0';
#if defined(_WIN32)
    DWORD n = GetModuleFileNameA(NULL, out, (DWORD)out_size);
    if (n == 0 || n >= out_size) {
        out[0] = '\0';
        return;
    }
    for (int i = (int)n - 1; i >= 0; --i) {
        if (out[i] == '\\' || out[i] == '/') {
            out[i] = '\0';
            return;
        }
    }
#else
    ssize_t n = readlink("/proc/self/exe", out, out_size - 1);
    if (n <= 0) {
        out[0] = '\0';
        return;
    }
    out[n] = '\0';
    for (ssize_t i = n - 1; i >= 0; --i) {
        if (out[i] == '/') {
            out[i] = '\0';
            return;
        }
    }
#endif
}

static const char* get_data_path(void) {
    static char path[1024] = {0};
    if (path[0] == '\0') {
        const char* env_root = getenv("DONG_DATA_ROOT");
        try_set_data_path(env_root, path, sizeof(path));

        /* Prefer data directory adjacent to the built executable (contains compiled .tbc/.dll + HTML). */
        if (path[0] == '\0') {
            char exe_dir[1024];
            get_exe_dir(exe_dir, sizeof(exe_dir));
            if (exe_dir[0]) {
                try_set_data_path_from_base(exe_dir, "/data", path, sizeof(path));
                try_set_data_path_from_base(exe_dir, "/../data", path, sizeof(path));
            }
        }

        static const char* const candidates[] = {
            "data",
            "../data",
            "examples/data",
            "../examples/data",
            "../../examples/data",
            "dong/examples/data",
            "../dong/examples/data",
        };
        for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); ++i) {
            try_set_data_path(candidates[i], path, sizeof(path));
        }

        if (path[0] == '\0') {
            char exe_dir[1024];
            get_exe_dir(exe_dir, sizeof(exe_dir));
            if (exe_dir[0]) {
                try_set_data_path_from_base(exe_dir, "/../examples/data", path, sizeof(path));
                try_set_data_path_from_base(exe_dir, "/../../examples/data", path, sizeof(path));
            }
        }

        if (path[0] == '\0') {
            snprintf(path, sizeof(path), "examples/data");
        }
    }
    return path;
}

static void set_env_var(const char* key, const char* value) {
    if (!key || !value) return;
#if defined(_WIN32)
    _putenv_s(key, value);
#else
    setenv(key, value, 1);
#endif
}

/* ============================================================================
 * Native Zero-QuickJS HUD Control via dong_dom_* / dong_style_* C ABI
 * ============================================================================ */

static const char* FALLBACK_HUD =
    "<!DOCTYPE html><html><head><meta charset=\"utf-8\"><style>"
    "* { margin: 0; padding: 0; box-sizing: border-box; }"
    "body { background: transparent; color: #ffffff; font-family: sans-serif; width: 100%; height: 100%; }"
    "#fps { position: absolute; top: 12px; left: 12px; color: #00ff88; font-size: 18px; font-weight: bold; }"
    "#fps-value { color: #ffff00; font-weight: bold; background: rgba(0,0,0,0.65); padding: 2px 8px; border-radius: 4px; }"
    "#help-panel { position: absolute; top: 50%; left: 50%; transform: translate(-50%, -50%);"
    "  background: rgba(10, 15, 30, 0.9); border: 2px solid rgba(56, 189, 248, 0.7);"
    "  border-radius: 12px; padding: 22px 30px; min-width: 320px; display: none; }"
    "#help-panel.visible { display: block; }"
    "#help-panel h2 { color: #7dd3fc; margin-bottom: 12px; font-size: 20px; }"
    "#help-panel p { color: #e2e8f0; font-size: 14px; margin-bottom: 6px; }"
    "#help-hint { position: absolute; bottom: 12px; left: 12px; font-size: 14px; color: #e2e8f0;"
    "  background: rgba(0,0,0,0.6); padding: 6px 12px; border-radius: 4px; }"
    "</style></head><body>"
    "<div id=\"fps\">FPS: <span id=\"fps-value\">0</span></div>"
    "<div id=\"help-panel\">"
    "  <h2>Dong v2 Gallery Controls</h2>"
    "  <p>RMB + Mouse: Look around</p>"
    "  <p>WASD / QE / Space / Ctrl: Fly camera (Shift = Sprint)</p>"
    "  <p>LMB / Wheel: Interact with 3D HTML panels</p>"
    "  <p>F1 / H: Toggle help | ESC: Exit</p>"
    "</div>"
    "<div id=\"help-hint\">Press F1 or H for help</div>"
    "</body></html>";

static void hud_update_fps_cabi(dong_overlay_t* hud, int fps_int) {
    if (!hud) return;
    DongView* view = dong_overlay_get_view(hud);
    if (!view) return;

    DongNodeHandle fps_elem = DONG_NODE_HANDLE_INVALID;
    if (dong_dom_query_id_str(view, make_sv("fps-value"), &fps_elem) != DONG_RESULT_OK) {
        return;
    }

    char buf[32];
    snprintf(buf, sizeof(buf), "%d", fps_int);
    DongStringView text_sv = make_sv(buf);

    DongNodeHandle text_node = DONG_NODE_HANDLE_INVALID;
    if (dong_dom_get_first_child(view, fps_elem, &text_node) == DONG_RESULT_OK &&
        text_node.generation != 0u) {
        (void)dong_dom_set_text(view, text_node, text_sv);
    } else if (dong_dom_create_text(view, text_sv, &text_node) == DONG_RESULT_OK) {
        (void)dong_dom_append_child(view, fps_elem, text_node);
    }
    dong_view_v2_mark_dirty(view);
}

static void hud_set_help_visible_cabi(dong_overlay_t* hud, int visible) {
    if (!hud) return;
    DongView* view = dong_overlay_get_view(hud);
    if (!view) return;

    DongAtomId visible_atom = DONG_ATOM_INVALID;
    if (dong_atom_intern(view, make_sv("visible"), &visible_atom) == DONG_RESULT_OK) {
        DongNodeHandle panel = DONG_NODE_HANDLE_INVALID;
        if (dong_dom_query_id_str(view, make_sv("help-panel"), &panel) == DONG_RESULT_OK) {
            if (visible) {
                (void)dong_style_add_class_atom(view, panel, visible_atom);
            } else {
                (void)dong_style_remove_class_atom(view, panel, visible_atom);
            }
        }
    }

    DongNodeHandle hint = DONG_NODE_HANDLE_INVALID;
    if (dong_dom_query_id_str(view, make_sv("help-hint"), &hint) == DONG_RESULT_OK) {
        (void)dong_style_set_enum(
            view, hint, DONG_PROP_DISPLAY,
            visible ? (uint16_t)DONG_DISPLAY_NONE : (uint16_t)DONG_DISPLAY_BLOCK);
    }

    dong_view_v2_mark_dirty(view);
}

static void print_usage(void) {
    fprintf(stderr,
            "Usage: 3d_screens_simple [--width W] [--height H] [--headless] [--frames N]\n"
            "                         [--dump <file.png|bmp>] [--dump-dir <dir>]\n"
            "                         [--camera x,y,z,yaw,pitch]\n");
}

int main(int argc, char* argv[]) {
    uint32_t win_width = 1600;
    uint32_t win_height = 900;
    int headless = 0;
    int auto_quit_frames = 0;
    const char* dump_file = NULL;
    const char* dump_dir = NULL;

    float cam_x = 0.0f;
    float cam_y = 6.0f;
    float cam_z = 12.8f;
    float cam_yaw = -DONG_PI;
    float cam_pitch = -0.36f;

    const char* aq_env = getenv("DONG_AUTO_QUIT");
    if (aq_env && aq_env[0]) {
        auto_quit_frames = atoi(aq_env);
    }

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--width") == 0 && i + 1 < argc) {
            int v = atoi(argv[++i]);
            if (v > 0) win_width = (uint32_t)v;
        } else if (strcmp(argv[i], "--height") == 0 && i + 1 < argc) {
            int v = atoi(argv[++i]);
            if (v > 0) win_height = (uint32_t)v;
        } else if (strcmp(argv[i], "--headless") == 0) {
            headless = 1;
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            auto_quit_frames = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--dump") == 0 && i + 1 < argc) {
            dump_file = argv[++i];
        } else if (strcmp(argv[i], "--dump-dir") == 0 && i + 1 < argc) {
            dump_dir = argv[++i];
        } else if (strcmp(argv[i], "--camera") == 0 && i + 1 < argc) {
            float cx, cy, cz, cyaw, cpitch;
            if (sscanf(argv[++i], "%f,%f,%f,%f,%f", &cx, &cy, &cz, &cyaw, &cpitch) == 5) {
                cam_x = cx;
                cam_y = cy;
                cam_z = cz;
                cam_yaw = cyaw;
                cam_pitch = cpitch;
            } else {
                fprintf(stderr, "[Scene3D] Invalid --camera format (expected x,y,z,yaw,pitch)\n");
                return 1;
            }
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            print_usage();
            return 0;
        } else {
            fprintf(stderr, "[Scene3D] Unknown option: %s\n", argv[i]);
            print_usage();
            return 1;
        }
    }

    if (dump_dir && dump_dir[0]) {
        set_env_var("DONG_GPU_DUMP_WORLD_DIR", dump_dir);
    }

    int total_floor = 0;
    for (int r = 0; r < NUM_ZONE_ROWS; ++r) {
        total_floor += ZONE_ROWS[r].panel_count;
    }

    printf("=== Dong v2 3D HTML Gallery ===\n");
    printf("Zones: %d, floor panels: %d (+ %d glowing zone billboards = %d live 3D screens)\n",
           NUM_ZONE_ROWS, total_floor, NUM_ZONE_ROWS, total_floor + NUM_ZONE_ROWS);
    printf("Controls: RMB+Mouse=Look, WASD=Move, Space/E=Up, Ctrl/Q=Down, Shift=Sprint, F1/H=Help, ESC=Exit\n");

    dong_app_config_t config = {0};
    config.title = "Dong v2 3D HTML Gallery";
    config.width = win_width;
    config.height = win_height;
    config.resizable = 1;
    config.enable_dong = 1;
    config.vsync = 1;
    config.headless = headless;

    dong_app_t* app = dong_app_create(&config);
    if (!app) {
        fprintf(stderr, "[Scene3D] Failed to create application\n");
        return 1;
    }
    g_app = app;

    dong_scene3d_t* scene = dong_scene3d_create(app);
    if (!scene) {
        fprintf(stderr, "[Scene3D] Failed to create 3D scene\n");
        dong_app_destroy(app);
        return 1;
    }
    g_scene = scene;

    dong_app_set_event_callback(app, on_app_event, app);
    dong_app_enable_text_input(app, 1);

    const char* data_path = get_data_path();
    dong_scene3d_set_resource_root(scene, data_path);

    /* Gallery layout tuned for overview camera (0, 7.5, 15), yaw=-pi, pitch=-0.38 */
    const float floor_y = 1.35f;
    const float row_step_z = 5.8f;
    const float col_spacing = 4.3f;
    const float first_row_z = 1.0f;
    const float panel_start_x = -5.0f;
    const float label_x = -9.6f;
    const float label_y = 2.25f;
    const float floor_pitch = -DONG_PI * 0.28f;

    int screen_index = 0;

    for (int row = 0; row < NUM_ZONE_ROWS; ++row) {
        const ZoneRow* zr = &ZONE_ROWS[row];
        const float row_z = first_row_z - (float)row * row_step_z;

        /* Glowing zone title billboard on the left of each zone row */
        {
            char label_html[1024];
            snprintf(label_html, sizeof(label_html),
                "<!DOCTYPE html><html><head><meta charset=\"utf-8\"/></head>"
                "<body style=\"margin:0;width:720px;height:220px;padding:18px 24px;"
                "box-sizing:border-box;display:flex;flex-direction:column;justify-content:center;"
                "background:linear-gradient(135deg,#0f172a 0%%,#1e293b 100%%);"
                "border:3px solid %s;border-left:12px solid %s;border-radius:16px;"
                "box-shadow:inset 0 0 28px %s;\">"
                "<div style=\"font-family:sans-serif;font-size:24px;font-weight:bold;"
                "color:%s;letter-spacing:2px;margin-bottom:8px;\">%s</div>"
                "<div style=\"font-family:sans-serif;font-size:52px;font-weight:bold;"
                "color:#f8fafc;\">%s</div>"
                "</body></html>",
                zr->accent_hex, zr->accent_hex, zr->glow_rgba,
                zr->accent_hex, zr->zone_subtitle, zr->zone_title);

            dong_screen3d_config_t lcfg = {0};
            lcfg.html_content = label_html;
            lcfg.width = 720;
            lcfg.height = 220;
            lcfg.pos_x = label_x;
            lcfg.pos_y = label_y;
            lcfg.pos_z = row_z;
            lcfg.yaw = 0.20f;
            lcfg.pitch = 0.0f;
            lcfg.screen_width = 3.2f;
            lcfg.screen_height = 0.98f;

            dong_screen3d_t* lab = dong_scene3d_add_screen(scene, &lcfg);
            if (lab) {
                printf("  [%2d] ZONE \"%s\" billboard @ (%.1f, %.1f, %.1f)\n",
                       screen_index++, zr->zone_title, label_x, label_y, row_z);
            } else {
                fprintf(stderr, "[Scene3D] Warning: failed zone billboard \"%s\"\n", zr->zone_title);
            }
        }

        for (int col = 0; col < zr->panel_count; ++col) {
            const FloorPanel* p = &zr->panels[col];
            dong_screen3d_config_t scfg = {0};
            scfg.html_file = p->html_file;
            scfg.html_content = p->html_content;
            scfg.width = p->rt_width;
            scfg.height = p->rt_height;
            scfg.pos_x = panel_start_x + (float)col * col_spacing;
            scfg.pos_y = floor_y;
            scfg.pos_z = row_z;
            scfg.yaw = 0.0f;
            scfg.pitch = floor_pitch;
            scfg.screen_width = p->screen_width;
            scfg.screen_height = p->screen_height;

            dong_screen3d_t* scr = dong_scene3d_add_screen(scene, &scfg);
            if (scr) {
                printf("  [%2d] panel \"%s\" [%s] (%ux%u) @ (%.1f, %.1f, %.1f)\n",
                       screen_index++, zr->zone_title, p->label,
                       p->rt_width, p->rt_height,
                       scfg.pos_x, scfg.pos_y, scfg.pos_z);
            } else {
                fprintf(stderr, "[Scene3D] Warning: failed panel %s\n", p->label);
            }
        }
    }

    dong_scene3d_set_camera_position(scene, cam_x, cam_y, cam_z);
    dong_scene3d_set_camera_rotation(scene, cam_yaw, cam_pitch);

    printf("Created 3D gallery with %d live screens (resource root: %s, %s)\n",
           dong_scene3d_get_screen_count(scene), data_path,
           dong_app_is_headless(app) ? "headless" : "windowed");

    dong_overlay_t* hud = dong_scene3d_add_overlay_file(scene, "hud.html", 0, 0);
    if (!hud) {
        hud = dong_scene3d_add_overlay(scene, FALLBACK_HUD, 0, 0);
        if (hud) {
            printf("[HUD] Loaded fallback HUD (C ABI DOM control)\n");
        }
    } else {
        printf("[HUD] Loaded hud.html (C ABI DOM control)\n");
    }

    if (dong_app_is_headless(app) && auto_quit_frames <= 0) {
        auto_quit_frames = 1;
    }

    int help_visible = 0;
    int frame_count = 0;
    float fps_timer = 0.0f;
    int total_frames = 0;
    int dumped = 0;
    int exit_code = 0;

    while (dong_app_is_running(app)) {
        if (!dong_app_poll_events(app)) {
            break;
        }

        float dt = dong_app_get_delta_time(app);

        if (g_toggle_help_requested) {
            g_toggle_help_requested = 0;
            help_visible = !help_visible;
            hud_set_help_visible_cabi(hud, help_visible);
        }

        frame_count++;
        fps_timer += dt;
        if (fps_timer >= 1.0f) {
            float fps = (float)frame_count / fps_timer;
            frame_count = 0;
            fps_timer = 0.0f;
            hud_update_fps_cabi(hud, (int)(fps + 0.5f));
            printf("[FPS] %.1f\n", fps);
            fflush(stdout);
        }

        dong_scene3d_update(scene, dt);
        dong_scene3d_render(scene);
        total_frames++;

        if (dump_file && !dumped && (auto_quit_frames <= 0 || total_frames >= auto_quit_frames)) {
            if (dong_scene3d_dump_frame(scene, dump_file)) {
                printf("[Scene3D] Dumped frame %d -> %s\n", total_frames, dump_file);
            } else {
                fprintf(stderr, "[Scene3D] Failed to dump frame -> %s\n", dump_file);
                exit_code = 1;
            }
            dumped = 1;
        }

        if (auto_quit_frames > 0 && total_frames >= auto_quit_frames) {
            printf("[Scene3D] Auto-quit after %d frames\n", total_frames);
            break;
        }
    }

    printf("Shutting down...\n");
    g_scene = NULL;
    g_app = NULL;
    dong_scene3d_destroy(scene);
    dong_app_destroy(app);

    printf("=== Dong v2 3D HTML Gallery Complete ===\n");
    return exit_code;
}
