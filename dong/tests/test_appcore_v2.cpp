#include "dong_app.h"
#include "dong_dom_abi.h"
#include "dong_overlay.h"
#include "dong_platform.h"
#include "dong_render_v2.h"
#include "dong_scene3d.h"
#include "dong_tsfg_abi.h"
#include "dong_view_v2.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool cond, const char* expr, int line, const char* msg = nullptr) {
    ++g_checks;
    if (!cond) {
        ++g_failures;
        if (msg) {
            std::fprintf(stderr, "[FAIL] line %d: %s (%s)\n", line, expr, msg);
        } else {
            std::fprintf(stderr, "[FAIL] line %d: %s\n", line, expr);
        }
    }
}

#define CHECK(cond) check((cond), #cond, __LINE__)
#define CHECK_MSG(cond, msg) check((cond), #cond, __LINE__, (msg))

DongStringView sv(const char* s) noexcept {
    return DongStringView{s, s ? std::strlen(s) : 0u};
}

DongStringView sv(const std::string& s) noexcept {
    return DongStringView{s.data(), s.size()};
}

struct EventRecorder {
    std::vector<DongUiEvent> events;

    bool has(DongUiEventKind kind, DongNodeHandle target) const noexcept {
        for (const auto& e : events) {
            if (e.kind == kind &&
                e.target.index == target.index &&
                e.target.generation == target.generation) {
                return true;
            }
        }
        return false;
    }

    int count(DongUiEventKind kind) const noexcept {
        int n = 0;
        for (const auto& e : events) {
            if (e.kind == kind) ++n;
        }
        return n;
    }
};

uint8_t recordEventCb(void* user_data, DongView* /*view*/, const DongUiEvent* event) {
    if (user_data && event) {
        static_cast<EventRecorder*>(user_data)->events.push_back(*event);
    }
    return DONG_EVT_ACTION_NONE;
}

struct MemoryVfsState {
    std::unordered_map<std::string, std::string> files;
    int exists_calls = 0;
    int read_calls = 0;
};

int memVfsExists(DongFileSystem* fs, const char* path) {
    if (!fs || !fs->user_data || !path) return 0;
    auto* st = static_cast<MemoryVfsState*>(fs->user_data);
    ++st->exists_calls;
    return st->files.find(path) != st->files.end() ? 1 : 0;
}

DongFileSystemResult memVfsReadAll(DongFileSystem* fs, const char* path, DongFileData* out_data) {
    if (!fs || !fs->user_data || !path || !out_data) return DONG_FS_ERR_INVALID_ARG;
    auto* st = static_cast<MemoryVfsState*>(fs->user_data);
    ++st->read_calls;
    auto it = st->files.find(path);
    if (it == st->files.end()) return DONG_FS_ERR_NOT_FOUND;
    const std::string& bytes = it->second;
    if (!bytes.empty()) {
        void* buf = std::malloc(bytes.size());
        if (!buf) return DONG_FS_ERR_IO;
        std::memcpy(buf, bytes.data(), bytes.size());
        out_data->data = buf;
    }
    out_data->size = bytes.size();
    return DONG_FS_OK;
}

void memVfsFree(DongFileSystem* /*fs*/, DongFileData* data) {
    if (data && data->data) {
        std::free(data->data);
        data->data = nullptr;
        data->size = 0;
    }
}

const DongFileSystemVTable kMemVfsVTable = {
    &memVfsExists,
    &memVfsReadAll,
    &memVfsFree,
};

bool fileHasPngHeader(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs.is_open()) return false;
    uint8_t sig[8]{};
    ifs.read(reinterpret_cast<char*>(sig), sizeof(sig));
    if (ifs.gcount() != 8) return false;
    const uint8_t kPng[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    return std::memcmp(sig, kPng, sizeof(kPng)) == 0;
}

bool readFileBytes(const std::filesystem::path& p, std::vector<uint8_t>& out) {
    std::ifstream ifs(p, std::ios::binary | std::ios::ate);
    if (!ifs.is_open()) return false;
    const std::streamsize sz = ifs.tellg();
    if (sz <= 0) return false;
    ifs.seekg(0, std::ios::beg);
    out.resize(static_cast<size_t>(sz));
    return static_cast<bool>(ifs.read(reinterpret_cast<char*>(out.data()), sz));
}

void testHeadlessLifecycleAndDpi() {
    std::printf("  [1] Headless AppCore lifecycle, HiDPI scale API, and frame dump...\n");
    dong_app_config_t cfg{};
    cfg.title = "test_appcore_v2";
    cfg.width = 640u;
    cfg.height = 480u;
    cfg.enable_dong = 1;
    cfg.headless = 1;

    dong_app_t* app = dong_app_create(&cfg);
    CHECK_MSG(app != nullptr, "dong_app_create headless must succeed");
    if (!app) return;

    CHECK(dong_app_is_headless(app) == 1);
    CHECK(dong_app_is_running(app) == 1);
    CHECK(dong_app_get_window(app) == nullptr);
    CHECK(dong_app_get_render_context(app) != nullptr);
    CHECK(dong_app_get_gpu_device(app) != nullptr);
    CHECK(dong_app_get_view(app) != nullptr);

    uint32_t w = 0u, h = 0u;
    dong_app_get_size(app, &w, &h);
    CHECK(w == 640u && h == 480u);

    const float dpi_scale = dong_app_get_dpi_scale(app);
    CHECK(std::isfinite(dpi_scale) && dpi_scale > 0.0f && dpi_scale <= 8.0f);
    CHECK(dong_app_set_fullscreen(app, 1) == 0);
    CHECK(dong_app_is_fullscreen(app) == 0);

    const char* html =
        "<!doctype html><html><body style='margin:0;background:#0f172a;'>"
        "<div style='width:200px;height:120px;margin:24px;background:#38bdf8;'></div>"
        "</body></html>";
    CHECK(dong_app_load_html(app, html) != 0);

    for (int i = 0; i < 3; ++i) {
        CHECK(dong_app_poll_events(app) == 1);
        CHECK(dong_app_get_delta_time(app) >= 0.0f);
        CHECK(dong_app_begin_frame(app) != 0);
        dong_app_present(app);
    }

    const std::filesystem::path png_path =
        std::filesystem::temp_directory_path() / "dong_test_appcore_v2_life.png";
    std::error_code ec;
    std::filesystem::remove(png_path, ec);
    CHECK(dong_app_dump_frame(app, png_path.string().c_str()) != 0);
    CHECK(fileHasPngHeader(png_path));
    std::filesystem::remove(png_path, ec);

    dong_app_quit(app);
    CHECK(dong_app_is_running(app) == 0);
    dong_app_destroy(app);
}

void testImeCompositionForwarding(dong_app_t* app) {
    std::printf("  [2] IME composition forwarding via Scene3D overlay & DongView...\n");
    dong_scene3d_t* scene = dong_scene3d_create(app);
    CHECK(scene != nullptr);
    if (!scene) return;

    const char* ov_html =
        "<!doctype html><html><body style='margin:0;background:transparent;'>"
        "<input id='inp' type='text' value='ab' "
        "style='position:absolute;left:40px;top:30px;width:240px;height:36px;font-size:18px;'>"
        "</body></html>";
    dong_overlay_t* ov = dong_scene3d_add_overlay(scene, ov_html, 360u, 120u);
    CHECK(ov != nullptr);
    dong_overlay_set_position(ov, 10, 20);
    dong_scene3d_update(scene, 0.016f);

    DongView* view = dong_overlay_get_view(ov);
    CHECK(view != nullptr);
    DongNodeHandle inp = DONG_NODE_HANDLE_INVALID;
    CHECK(dong_dom_query_id_str(view, sv("inp"), &inp) == DONG_RESULT_OK);

    // Click inside overlay input (pos 10,20 + input 40,30 -> click at 100, 68).
    dong_app_event_t down{};
    down.type = DONG_APP_EVENT_MOUSE_BUTTON;
    down.mouse_button = {1, 1, 100, 68};
    dong_scene3d_process_event(scene, &down);
    dong_app_event_t up = down;
    up.mouse_button.pressed = 0;
    dong_scene3d_process_event(scene, &up);
    CHECK(dong_scene3d_is_text_input_focused(scene) == 1);

    float x0 = 0.0f, y0 = 0.0f, w0 = 0.0f, h0 = 0.0f;
    CHECK(dong_view_v2_get_ime_caret_rect(view, &x0, &y0, &w0, &h0) == DONG_RESULT_OK);
    CHECK(std::isfinite(x0) && std::isfinite(y0) && w0 > 0.0f && h0 >= 10.0f);

    // Forward pre-edit composition via Scene3D DONG_APP_EVENT_TEXT_EDITING.
    dong_app_event_t comp{};
    comp.type = DONG_APP_EVENT_TEXT_EDITING;
    comp.text_editing = {"hello", 5, 0};
    dong_scene3d_process_event(scene, &comp);

    float x1 = 0.0f, y1 = 0.0f, w1 = 0.0f, h1 = 0.0f;
    CHECK(dong_view_v2_get_ime_caret_rect(view, &x1, &y1, &w1, &h1) == DONG_RESULT_OK);
    CHECK_MSG(x1 >= x0, "IME caret rect should advance or hold during pre-edit composition");
    CHECK(std::fabs(y1 - y0) < 2.0f && h1 >= 10.0f);

    // Clear composition via empty TEXT_EDITING event.
    comp.text_editing = {"", 0, 0};
    dong_scene3d_process_event(scene, &comp);
    float x2 = 0.0f, y2 = 0.0f, w2 = 0.0f, h2 = 0.0f;
    CHECK(dong_view_v2_get_ime_caret_rect(view, &x2, &y2, &w2, &h2) == DONG_RESULT_OK);
    CHECK(std::fabs(x2 - x0) < 2.0f);

    // Direct C API set/clear round-trip on the view.
    CHECK(dong_view_v2_set_text_composition(view, sv("xyz"), 2, 1) == DONG_RESULT_OK);
    CHECK(dong_view_v2_clear_text_composition(view) == DONG_RESULT_OK);

    // Commit text through Scene3D event routing and verify DOM value updated.
    dong_app_event_t txt{};
    txt.type = DONG_APP_EVENT_TEXT;
    txt.text = {"Z"};
    dong_scene3d_process_event(scene, &txt);

    DongAtomId val_atom = 0;
    CHECK(dong_atom_intern(view, sv("value"), &val_atom) == DONG_RESULT_OK);
    DongStringView val_out{};
    CHECK(dong_dom_get_attr(view, inp, val_atom, &val_out) == DONG_RESULT_OK);
    std::string val_str(val_out.ptr ? val_out.ptr : "", val_out.len);
    CHECK_MSG(val_str.find('Z') != std::string::npos, "committed text should appear in input value");

    dong_scene3d_destroy(scene);
}

void testDynamicScene3DCapacity(dong_app_t* app) {
    std::printf("  [3] Dynamic Scene3D capacity (70 screens > 64, 10 overlays > 8) on Lavapipe...\n");
    dong_scene3d_t* scene = dong_scene3d_create(app);
    CHECK(scene != nullptr);
    if (!scene) return;

    dong_scene3d_set_camera_position(scene, 0.0f, 0.0f, 12.0f);
    dong_scene3d_set_camera_rotation(scene, -3.14159265f, 0.0f);

    constexpr int kNumScreens = 70;
    constexpr int kNumOverlays = 10;

    std::vector<dong_screen3d_t*> added_screens;
    added_screens.reserve(kNumScreens);
    for (int i = 0; i < kNumScreens; ++i) {
        const int col = i % 10;
        const int row = i / 10;
        const uint8_t r = static_cast<uint8_t>(40 + (i * 19) % 200);
        const uint8_t g = static_cast<uint8_t>(60 + (i * 31) % 180);
        const uint8_t b = static_cast<uint8_t>(80 + (i * 47) % 160);
        char html[256];
        std::snprintf(
            html, sizeof(html),
            "<!doctype html><html><body style='margin:0;background:rgb(%u,%u,%u);'></body></html>",
            r, g, b);
        dong_screen3d_config_t sc{};
        sc.html_content = html;
        sc.width = 64u;
        sc.height = 64u;
        sc.pos_x = (static_cast<float>(col) - 4.5f) * 1.4f;
        sc.pos_y = (3.0f - static_cast<float>(row)) * 1.2f;
        sc.pos_z = -2.0f;
        sc.screen_width = 1.1f;
        sc.screen_height = 0.9f;
        dong_screen3d_t* scr = dong_scene3d_add_screen(scene, &sc);
        CHECK(scr != nullptr);
        added_screens.push_back(scr);
    }
    CHECK(dong_scene3d_get_screen_count(scene) == kNumScreens);
    CHECK(dong_scene3d_get_screen(scene, 69) == added_screens[69]);

    for (int i = 0; i < kNumOverlays; ++i) {
        const uint8_t r = static_cast<uint8_t>((i * 29) % 255);
        const uint8_t g = static_cast<uint8_t>(220 - (i * 17) % 180);
        char html[256];
        std::snprintf(
            html, sizeof(html),
            "<!doctype html><html><body style='margin:0;background:rgb(%u,%u,255);'></body></html>",
            r, g);
        dong_overlay_t* ov = dong_scene3d_add_overlay(scene, html, 48u, 28u);
        CHECK(ov != nullptr);
        dong_overlay_set_position(ov, 12 + i * 56, 12);
    }
    CHECK(dong_scene3d_get_overlay_count(scene) == kNumOverlays);
    CHECK(dong_scene3d_get_overlay(scene, 9) != nullptr);

    dong_scene3d_update(scene, 0.016f);
    dong_scene3d_render(scene);

    const std::filesystem::path dump_path =
        std::filesystem::temp_directory_path() / "dong_test_appcore_v2_cap.png";
    std::error_code ec;
    std::filesystem::remove(dump_path, ec);
    CHECK(dong_scene3d_dump_frame(scene, dump_path.string().c_str()) != 0);
    std::vector<uint8_t> png_bytes;
    CHECK(readFileBytes(dump_path, png_bytes));
    CHECK(png_bytes.size() > 1000u && fileHasPngHeader(dump_path));
    std::filesystem::remove(dump_path, ec);

    // Dynamic shrink check.
    for (int i = 0; i < 5; ++i) {
        dong_scene3d_remove_screen(scene, added_screens.back());
        added_screens.pop_back();
    }
    CHECK(dong_scene3d_get_screen_count(scene) == kNumScreens - 5);

    dong_scene3d_destroy(scene);
}

void testRayPickingAccuracy(dong_app_t* app) {
    std::printf("  [4] 3D ray-picking accuracy (nearest hit, occlusion, backface cull, click)...\n");
    dong_scene3d_t* scene = dong_scene3d_create(app);
    CHECK(scene != nullptr);
    if (!scene) return;

    dong_scene3d_set_camera_controls_enabled(scene, 0);
    dong_scene3d_set_camera_position(scene, 0.0f, 0.0f, 5.0f);
    dong_scene3d_set_camera_rotation(scene, -3.14159265f, 0.0f);

    auto makeScreen = [&](float x, float y, float z, float yaw, const char* id, const char* bg) {
        char html[320];
        std::snprintf(
            html, sizeof(html),
            "<!doctype html><html><body style='margin:0;width:200px;height:200px;'>"
            "<button id='%s' style='width:200px;height:200px;border:0;background:%s;'></button>"
            "</body></html>",
            id, bg);
        dong_screen3d_config_t sc{};
        sc.html_content = html;
        sc.width = 200u;
        sc.height = 200u;
        sc.pos_x = x;
        sc.pos_y = y;
        sc.pos_z = z;
        sc.yaw = yaw;
        sc.screen_width = 2.0f;
        sc.screen_height = 2.0f;
        return dong_scene3d_add_screen(scene, &sc);
    };

    dong_screen3d_t* s0 = makeScreen(-2.0f, 0.0f, 0.0f, 0.0f, "b0", "#e11d48");
    dong_screen3d_t* s1 = makeScreen(0.0f, 0.0f, 0.0f, 0.0f, "b1", "#2563eb");
    dong_screen3d_t* s2 = makeScreen(0.0f, 0.0f, -4.0f, 0.0f, "b2", "#16a34a"); // occluded behind s1
    dong_screen3d_t* s3 = makeScreen(2.0f, 0.0f, 0.0f, 3.14159265f, "b3", "#f59e0b"); // backface
    CHECK(s0 && s1 && s2 && s3);

    dong_scene3d_update(scene, 0.016f);

    DongView* v0 = static_cast<DongView*>(dong_screen3d_get_view(s0));
    DongView* v1 = static_cast<DongView*>(dong_screen3d_get_view(s1));
    DongView* v2 = static_cast<DongView*>(dong_screen3d_get_view(s2));
    CHECK(v0 && v1 && v2);

    EventRecorder rec0, rec1, rec2;
    CHECK(dong_event_set_callback(v0, &recordEventCb, &rec0) == DONG_RESULT_OK);
    CHECK(dong_event_set_callback(v1, &recordEventCb, &rec1) == DONG_RESULT_OK);
    CHECK(dong_event_set_callback(v2, &recordEventCb, &rec2) == DONG_RESULT_OK);

    DongNodeHandle b0 = DONG_NODE_HANDLE_INVALID;
    DongNodeHandle b1 = DONG_NODE_HANDLE_INVALID;
    DongNodeHandle b2 = DONG_NODE_HANDLE_INVALID;
    CHECK(dong_dom_query_id_str(v0, sv("b0"), &b0) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(v1, sv("b1"), &b1) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(v2, sv("b2"), &b2) == DONG_RESULT_OK);
    uint64_t lid = 0;
    CHECK(dong_event_listen(v0, b0, DONG_EVT_CLICK, DONG_EVT_MASK_ALL, &lid) == DONG_RESULT_OK);
    CHECK(dong_event_listen(v1, b1, DONG_EVT_CLICK, DONG_EVT_MASK_ALL, &lid) == DONG_RESULT_OK);
    CHECK(dong_event_listen(v2, b2, DONG_EVT_CLICK, DONG_EVT_MASK_ALL, &lid) == DONG_RESULT_OK);

    auto moveMouse = [&](int32_t mx, int32_t my) {
        dong_app_event_t ev{};
        ev.type = DONG_APP_EVENT_MOUSE_MOVE;
        ev.mouse_move = {mx, my};
        dong_scene3d_process_event(scene, &ev);
    };

    // Center (320, 240) hits s1 (index 1), NOT occluded s2 (index 2).
    moveMouse(320, 240);
    CHECK(dong_scene3d_get_hovered_screen_index(scene) == 1);

    // Compute exact projected pixel for (-2.0, 0, 0) from cam (0, 0, 5), fov 60 deg, 640x480.
    const float aspect = 640.0f / 480.0f;
    const float half_w_at_5 = 5.0f * std::tan(30.0f * 3.14159265f / 180.0f) * aspect;
    const int32_t mx_left = static_cast<int32_t>(std::lround(((-2.0f / half_w_at_5) * 0.5f + 0.5f) * 640.0f));
    const int32_t mx_right = 640 - mx_left;

    moveMouse(mx_left, 240);
    CHECK(dong_scene3d_get_hovered_screen_index(scene) == 0);

    // Right screen s3 faces away (+Z rotated by pi -> -Z normal), must be backface culled!
    moveMouse(mx_right, 240);
    CHECK(dong_scene3d_get_hovered_screen_index(scene) == -1);

    // Far top corner misses all screens.
    moveMouse(10, 10);
    CHECK(dong_scene3d_get_hovered_screen_index(scene) == -1);

    // Click center (320, 240) -> only b1 on screen 1 receives CLICK.
    dong_app_event_t click{};
    click.type = DONG_APP_EVENT_MOUSE_BUTTON;
    click.mouse_button = {1, 1, 320, 240};
    dong_scene3d_process_event(scene, &click);
    click.mouse_button.pressed = 0;
    dong_scene3d_process_event(scene, &click);
    CHECK(dong_view_v2_tick_events(v0) == DONG_RESULT_OK);
    CHECK(dong_view_v2_tick_events(v1) == DONG_RESULT_OK);
    CHECK(dong_view_v2_tick_events(v2) == DONG_RESULT_OK);
    CHECK(rec1.has(DONG_EVT_CLICK, b1));
    CHECK(!rec0.has(DONG_EVT_CLICK, b0));
    CHECK(!rec2.has(DONG_EVT_CLICK, b2));

    dong_scene3d_destroy(scene);
}

void testOverlayVfsSandboxing(dong_app_t* app) {
    std::printf("  [5] Strict VFS sandboxing for overlay HTML/asset loads...\n");
    const std::filesystem::path secret_path =
        std::filesystem::temp_directory_path() / "dong_appcore_vfs_secret.html";
    {
        std::ofstream ofs(secret_path, std::ios::binary | std::ios::trunc);
        ofs << "<!doctype html><html><body><div id='secret'>ESCAPED</div></body></html>";
    }

    DongPlatform* plat = dong_platform_get();
    DongFileSystem* prev_fs = dong_platform_get_file_system(plat);

    MemoryVfsState vfs_state{};
    vfs_state.files["sandbox/allowed.html"] =
        "<!doctype html><html><body><div id='ok'>SANDBOX_OK</div></body></html>";
    DongFileSystem mem_fs{&kMemVfsVTable, &vfs_state};
    dong_platform_set_file_system(plat, &mem_fs);

    dong_scene3d_t* scene = dong_scene3d_create(app);
    CHECK(scene != nullptr);
    if (scene) {
        dong_scene3d_set_resource_root(scene, "sandbox");

        // Allowed VFS-backed overlay succeeds.
        dong_overlay_t* ov_ok = dong_scene3d_add_overlay_file(scene, "allowed.html", 200u, 80u);
        CHECK_MSG(ov_ok != nullptr, "VFS-registered overlay HTML must load");
        if (ov_ok) {
            DongNodeHandle ok_node = DONG_NODE_HANDLE_INVALID;
            CHECK(dong_dom_query_id_str(dong_overlay_get_view(ov_ok), sv("ok"), &ok_node) == DONG_RESULT_OK);
            // Direct overlay load of real on-disk secret file MUST fail closed under active VFS.
            CHECK_MSG(dong_overlay_load_file(ov_ok, secret_path.string().c_str()) == 0,
                      "dong_overlay_load_file must reject real disk paths absent from VFS");
        }

        // Relative traversal and absolute disk escape MUST fail closed.
        CHECK_MSG(dong_scene3d_add_overlay_file(scene, "../dong_appcore_vfs_secret.html", 200u, 80u) == nullptr,
                  "overlay VFS must reject ../ traversal");
        CHECK_MSG(dong_scene3d_add_overlay_file(scene, secret_path.string().c_str(), 200u, 80u) == nullptr,
                  "overlay VFS must reject absolute host file path");
        CHECK(vfs_state.read_calls >= 3);
        CHECK(dong_scene3d_get_overlay_count(scene) == 1);

        dong_scene3d_destroy(scene);
    }

    dong_platform_set_file_system(plat, prev_fs);
    std::error_code ec;
    std::filesystem::remove(secret_path, ec);
}

} // namespace

int main() {
    std::printf("Running test_appcore_v2...\n");
    testHeadlessLifecycleAndDpi();

    dong_app_config_t cfg{};
    cfg.title = "test_appcore_v2_scene";
    cfg.width = 640u;
    cfg.height = 480u;
    cfg.enable_dong = 1;
    cfg.headless = 1;
    dong_app_t* app = dong_app_create(&cfg);
    CHECK(app != nullptr);
    if (app) {
        testImeCompositionForwarding(app);
        testDynamicScene3DCapacity(app);
        testRayPickingAccuracy(app);
        testOverlayVfsSandboxing(app);
        dong_app_destroy(app);
    }

    if (g_failures == 0) {
        std::printf("PASS: test_appcore_v2 (%d checks, 0 failures)\n", g_checks);
        return 0;
    }
    std::fprintf(stderr, "FAIL: test_appcore_v2 (%d/%d failures)\n", g_failures, g_checks);
    return 1;
}
