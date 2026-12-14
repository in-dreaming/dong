/**
 * Standalone C++20 Unit Test Suite for Dong tsfg Script Engine (VM .tbc & AOT .dll/.so).
 *
 * Links `dong.dll` directly via `include/dong.h` (no SDL / GPU window required).
 * Exit code: 0 on full pass across both VM and AOT modes, non-zero on any failure.
 */

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include <dong.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace {

// Matches TsfgTrapCode in tsfg_runtime.h
constexpr int32_t kTsfgTrapNone   = 0;
constexpr int32_t kTsfgTrapFuel   = 1;
constexpr int32_t kTsfgTrapBounds = 4;

static int g_passed = 0;
static int g_failed = 0;
static int64_t g_vm_layout_text_probe = 0;
static int64_t g_vm_stateless_scratch_bytes = 0;
static int64_t g_vm_rpg_hud_bytes = 0;
static int64_t g_vm_devtools_sparkline_bytes = 0;

static std::string queryLastTsfgError(dong_engine_t* engine) {
    size_t len = 0;
    if (dong_engine_get_last_tsfg_error(engine, nullptr, 0, &len) != DONG_OK || len == 0) {
        return {};
    }
    std::string buf(len, '\0');
    size_t out_len = 0;
    if (dong_engine_get_last_tsfg_error(engine, buf.data(), buf.size() + 1, &out_len) != DONG_OK) {
        return {};
    }
    buf.resize(out_len);
    return buf;
}

static void setEnvVar(const char* name, const char* value) {
#if defined(_WIN32)
    _putenv_s(name, value ? value : "");
#else
    if (value) {
        setenv(name, value, 1);
    } else {
        unsetenv(name);
    }
#endif
}

static std::string getEnvVar(const char* name) {
    const char* v = std::getenv(name);
    return v ? std::string(v) : std::string();
}

static std::string readTextFile(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

static fs::path getExecutableDir() {
#if defined(_WIN32)
    char buf[MAX_PATH] = {0};
    DWORD n = GetModuleFileNameA(nullptr, buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        return fs::path(buf).parent_path();
    }
#endif
    std::error_code ec;
    return fs::current_path(ec);
}

static fs::path resolveTsfgTestDir(const std::string& explicit_dir) {
    std::error_code ec;
    if (!explicit_dir.empty() && fs::exists(explicit_dir, ec)) {
        return fs::absolute(explicit_dir, ec);
    }

    const fs::path exe_dir = getExecutableDir();
    const std::vector<fs::path> candidates = {
        exe_dir / "data" / "tests" / "tsfg",
        fs::path("data") / "tests" / "tsfg",
        fs::path("zig-out") / "bin" / "data" / "tests" / "tsfg",
        exe_dir / ".." / "bin" / "data" / "tests" / "tsfg",
        fs::path("..") / "data" / "tests" / "tsfg",
    };

    for (const auto& c : candidates) {
        if (fs::exists(c / "test_fuel_trap.html", ec)) {
            return fs::absolute(c, ec);
        }
    }
    return {};
}

struct ScopedEngine {
    dong_engine_t* handle = nullptr;
    ~ScopedEngine() {
        if (handle) {
            dong_engine_destroy(handle);
            handle = nullptr;
        }
    }
    ScopedEngine() = default;
    ScopedEngine(const ScopedEngine&) = delete;
    ScopedEngine& operator=(const ScopedEngine&) = delete;
};

static fs::path resolveDataSubdir(const fs::path& test_dir, const char* subdir_name, const char* probe_file) {
    std::error_code ec;
    const fs::path exe_dir = getExecutableDir();
    const std::vector<fs::path> candidates = {
        test_dir / ".." / ".." / subdir_name,
        exe_dir / "data" / subdir_name,
        fs::path("data") / subdir_name,
        fs::path("zig-out") / "bin" / "data" / subdir_name,
        exe_dir / ".." / "bin" / "data" / subdir_name,
    };
    for (const auto& c : candidates) {
        if (fs::exists(c / probe_file, ec)) {
            return fs::weakly_canonical(c, ec);
        }
    }
    return {};
}

static bool createHeadlessEngine(const fs::path& resource_root,
                                 const fs::path& html_path,
                                 ScopedEngine& out,
                                 uint32_t width = 800,
                                 uint32_t height = 600) {
    const std::string html = readTextFile(html_path);
    if (html.empty()) {
        fprintf(stderr, "  [FAIL] Cannot read HTML file: %s\n", html_path.string().c_str());
        return false;
    }

    dong_engine_desc_t desc{};
    desc.api_version = DONG_API_VERSION;
    desc.plugin_api_version = DONG_PLUGIN_API_VERSION;
    desc.width = width;
    desc.height = height;

    if (dong_engine_create(&desc, &out.handle) != DONG_OK || !out.handle) {
        fprintf(stderr, "  [FAIL] dong_engine_create failed\n");
        return false;
    }
    if (dong_engine_set_resource_root(out.handle, resource_root.string().c_str()) != DONG_OK) {
        fprintf(stderr, "  [FAIL] dong_engine_set_resource_root failed\n");
        return false;
    }
    if (dong_engine_load_html(out.handle, html.c_str()) != DONG_OK) {
        fprintf(stderr, "  [FAIL] dong_engine_load_html failed for %s\n", html_path.string().c_str());
        return false;
    }
    return true;
}

static bool reportResult(const char* mode, const char* name, bool ok, const std::string& detail = {}) {
    if (ok) {
        ++g_passed;
        printf("[PASS] [%s] %s%s%s\n", mode, name, detail.empty() ? "" : " - ", detail.c_str());
    } else {
        ++g_failed;
        fprintf(stderr, "[FAIL] [%s] %s%s%s\n", mode, name, detail.empty() ? "" : " - ", detail.c_str());
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 1. Exact Trap Distinction (TSFG_TRAP_FUEL vs TSFG_TRAP_BOUNDS) + Recovery
// ---------------------------------------------------------------------------
static void testFuelAndBoundsTraps(const char* mode, const fs::path& test_dir) {
    ScopedEngine eng;
    if (!createHeadlessEngine(test_dir, test_dir / "test_fuel_trap.html", eng)) {
        reportResult(mode, "fuel_and_bounds_trap_distinction", false, "engine init failed");
        return;
    }

    int64_t fuel_ret = 0;
    dong_result_t fuel_rc = dong_engine_call_tsfg(eng.handle, "triggerInfiniteLoop", nullptr, 0, &fuel_ret);
    int32_t fuel_trap = dong_engine_get_last_tsfg_trap(eng.handle);
    dong_tsfg_trap_info_t fuel_info{};
    int fuel_has_info = dong_engine_get_last_tsfg_trap_info(eng.handle, &fuel_info);
    std::string fuel_err = queryLastTsfgError(eng.handle);
    if (fuel_rc == DONG_OK || fuel_trap != kTsfgTrapFuel ||
        fuel_has_info != 1 || fuel_info.trap_code != kTsfgTrapFuel ||
        fuel_info.trap_name[0] == '\0' || fuel_err.empty()) {
        reportResult(mode, "fuel_and_bounds_trap_distinction", false,
                     "expected TSFG_TRAP_FUEL (1) with rich trap_info, got rc=" + std::to_string((int)fuel_rc) +
                     " trap=" + std::to_string(fuel_trap) +
                     " hasInfo=" + std::to_string(fuel_has_info) +
                     " trapName=" + std::string(fuel_info.trap_name));
        return;
    }
    const bool fuel_loc_ok =
        (fuel_info.function_name[0] != '\0' && fuel_info.line > 0u && fuel_info.column > 0u);

    int64_t rec1 = 0;
    dong_result_t rec1_rc = dong_engine_call_tsfg(eng.handle, "verifyPostTrapRecovery", nullptr, 0, &rec1);
    int32_t rec1_trap = dong_engine_get_last_tsfg_trap(eng.handle);
    dong_tsfg_trap_info_t rec1_info{};
    int rec1_has_info = dong_engine_get_last_tsfg_trap_info(eng.handle, &rec1_info);

    int64_t bounds_ret = 0;
    dong_result_t bounds_rc = dong_engine_call_tsfg(eng.handle, "triggerBoundsTrap", nullptr, 0, &bounds_ret);
    int32_t bounds_trap = dong_engine_get_last_tsfg_trap(eng.handle);
    dong_tsfg_trap_info_t bounds_info{};
    int bounds_has_info = dong_engine_get_last_tsfg_trap_info(eng.handle, &bounds_info);
    std::string bounds_err = queryLastTsfgError(eng.handle);
    if (bounds_rc == DONG_OK || bounds_trap != kTsfgTrapBounds ||
        bounds_has_info != 1 || bounds_info.trap_code != kTsfgTrapBounds ||
        bounds_info.trap_name[0] == '\0' || bounds_err.empty()) {
        reportResult(mode, "fuel_and_bounds_trap_distinction", false,
                     "expected TSFG_TRAP_BOUNDS (4) with rich trap_info, got rc=" + std::to_string((int)bounds_rc) +
                     " trap=" + std::to_string(bounds_trap) +
                     " hasInfo=" + std::to_string(bounds_has_info) +
                     " trapName=" + std::string(bounds_info.trap_name));
        return;
    }
    const bool bounds_loc_ok =
        (bounds_info.function_name[0] != '\0' && bounds_info.line > 0u && bounds_info.column > 0u);

    int64_t rec2 = 0;
    dong_result_t rec2_rc = dong_engine_call_tsfg(eng.handle, "verifyPostTrapRecovery", nullptr, 0, &rec2);
    int32_t rec2_trap = dong_engine_get_last_tsfg_trap(eng.handle);
    dong_tsfg_trap_info_t rec2_info{};
    int rec2_has_info = dong_engine_get_last_tsfg_trap_info(eng.handle, &rec2_info);
    dong_result_t tick_rc = dong_engine_tick(eng.handle);

    const bool ok = (fuel_trap == kTsfgTrapFuel &&
                     bounds_trap == kTsfgTrapBounds &&
                     fuel_trap != bounds_trap &&
                     fuel_loc_ok && bounds_loc_ok &&
                     rec1_rc == DONG_OK && rec1 == 1 && rec1_trap == kTsfgTrapNone && rec1_has_info == 0 &&
                     rec2_rc == DONG_OK && rec2 == 2 && rec2_trap == kTsfgTrapNone && rec2_has_info == 0 &&
                     tick_rc == DONG_OK);
    reportResult(mode, "fuel_and_bounds_trap_distinction", ok,
                 "fuelTrap=" + std::string(fuel_info.trap_name) +
                 "(fn=" + std::string(fuel_info.function_name) +
                 ",loc=" + std::to_string(fuel_info.line) + ":" + std::to_string(fuel_info.column) +
                 ",pc=" + std::to_string(fuel_info.pc) + ")" +
                 " boundsTrap=" + std::string(bounds_info.trap_name) +
                 "(fn=" + std::string(bounds_info.function_name) +
                 ",loc=" + std::to_string(bounds_info.line) + ":" + std::to_string(bounds_info.column) +
                 ",pc=" + std::to_string(bounds_info.pc) + ")" +
                 " rec1=" + std::to_string((long long)rec1) +
                 " rec2=" + std::to_string((long long)rec2));
}

// ---------------------------------------------------------------------------
// 2. Uncaught managed exception isolation + post-exception recovery
// ---------------------------------------------------------------------------
static void testExceptionIsolation(const char* mode, const fs::path& test_dir) {
    ScopedEngine eng;
    if (!createHeadlessEngine(test_dir, test_dir / "test_exception_isolation.html", eng)) {
        reportResult(mode, "exception_isolation_and_recovery", false, "engine init failed");
        return;
    }

    int64_t exc_ret = 0;
    dong_result_t exc_rc = dong_engine_call_tsfg(eng.handle, "throwUncaught", nullptr, 0, &exc_ret);
    if (exc_rc == DONG_OK) {
        reportResult(mode, "exception_isolation_and_recovery", false, "expected uncaught exception error, got DONG_OK");
        return;
    }
    const std::string formatted_exc = queryLastTsfgError(eng.handle);
    const bool exc_msg_ok = (formatted_exc.find("intentional uncaught managed exception from tsfg") != std::string::npos);

    int64_t rec1 = 0;
    dong_result_t rec1_rc = dong_engine_call_tsfg(eng.handle, "verifyPostExceptionRecovery", nullptr, 0, &rec1);
    const std::string after_rec_err = queryLastTsfgError(eng.handle);
    int64_t rec2 = 0;
    dong_result_t rec2_rc = dong_engine_call_tsfg(eng.handle, "verifyPostExceptionRecovery", nullptr, 0, &rec2);
    dong_result_t tick_rc = dong_engine_tick(eng.handle);

    const bool ok = (exc_msg_ok && after_rec_err.empty() &&
                     rec1_rc == DONG_OK && rec1 == 1 && rec2_rc == DONG_OK && rec2 == 2 && tick_rc == DONG_OK);
    reportResult(mode, "exception_isolation_and_recovery", ok,
                 "exc_rc=" + std::to_string((int)exc_rc) +
                 " excMsg=\"" + formatted_exc + "\"" +
                 " rec1=" + std::to_string((long long)rec1) +
                 " rec2=" + std::to_string((long long)rec2));
}

// ---------------------------------------------------------------------------
// 3. 1,000-frame Zero-Copy ScratchSpan<u8> Direct Draw (gcAllocDelta == 0)
// ---------------------------------------------------------------------------
static void testZeroGcDirectDraw(const char* mode, const fs::path& test_dir) {
    ScopedEngine eng;
    if (!createHeadlessEngine(test_dir, test_dir / "test_zero_gc_direct_draw.html", eng)) {
        reportResult(mode, "zero_gc_direct_draw_1000_frames", false, "engine init failed");
        return;
    }

    // Warm up initial layout/tick and scratch direct draw path
    (void)dong_engine_tick(eng.handle);
    (void)dong_engine_tick(eng.handle);
    {
        dong_script_arg_t warm_arg{};
        warm_arg.kind = DONG_SCRIPT_ARG_I32;
        warm_arg.i32_val = 1;
        int64_t warm_bytes = 0;
        if (dong_engine_call_tsfg(eng.handle, "runZeroGcFrames", &warm_arg, 1, &warm_bytes) != DONG_OK || warm_bytes <= 0) {
            reportResult(mode, "zero_gc_direct_draw_1000_frames", false, "warmup runZeroGcFrames(1) failed");
            return;
        }
    }

    // (a) 1,000 zero-copy ScratchSpan<u8> Direct Draw frames (100x10 batches)
    const uint64_t gc_before_batch = dong_engine_get_gc_alloc_count(eng.handle);
    dong_script_arg_t count_arg{};
    count_arg.kind = DONG_SCRIPT_ARG_I32;
    count_arg.i32_val = 10;
    int64_t total_bytes = 0;
    bool batch_ok = true;
    for (int b = 0; b < 100; ++b) {
        int64_t batch_bytes = 0;
        if (dong_engine_call_tsfg(eng.handle, "runZeroGcFrames", &count_arg, 1, &batch_bytes) != DONG_OK ||
            batch_bytes <= 0) {
            batch_ok = false;
            break;
        }
        total_bytes += batch_bytes;
    }
    const uint64_t gc_after_batch = dong_engine_get_gc_alloc_count(eng.handle);
    const uint64_t batch_gc_delta = gc_after_batch - gc_before_batch;

    // (b) 1,000 consecutive engine ticks exercising per-frame onFrame zero-copy ScratchSpan Direct Draw
    const uint64_t gc_before_ticks = dong_engine_get_gc_alloc_count(eng.handle);
    bool ticks_ok = true;
    for (int i = 0; i < 1000; ++i) {
        if (dong_engine_tick(eng.handle) != DONG_OK) {
            ticks_ok = false;
            break;
        }
    }
    const uint64_t gc_after_ticks = dong_engine_get_gc_alloc_count(eng.handle);
    const uint64_t ticks_gc_delta = gc_after_ticks - gc_before_ticks;

    // 1,000 frames of 12 rects + 12 circles + 1 int text produces ~510,000+ bytes
    const bool ok = (batch_ok &&
                     total_bytes > 400000 &&
                     batch_gc_delta == 0 &&
                     ticks_ok &&
                     ticks_gc_delta == 0);
    reportResult(mode, "zero_gc_direct_draw_1000_frames", ok,
                 "totalBytes=" + std::to_string((long long)total_bytes) +
                 " batchGcDelta=" + std::to_string((unsigned long long)batch_gc_delta) +
                 " tick1000GcDelta=" + std::to_string((unsigned long long)ticks_gc_delta));
}

// ---------------------------------------------------------------------------
// 4. Reentrant CMD_DOM_ACTION_CLICK + Event Stack + CJK/Emoji UTF-8 Round-Trip
// ---------------------------------------------------------------------------
static void testReentrantClickAndUnicode(const char* mode, const fs::path& test_dir) {
    ScopedEngine eng;
    if (!createHeadlessEngine(test_dir, test_dir / "test_reentrant_unicode.html", eng)) {
        reportResult(mode, "reentrant_click_and_unicode_utf8", false, "engine init failed");
        return;
    }

    int64_t trig_ret = 0;
    dong_result_t trig_rc = dong_engine_call_tsfg(eng.handle, "triggerReentrantClick", nullptr, 0, &trig_ret);

    int64_t reent_res = 0;
    dong_result_t reent_rc = dong_engine_call_tsfg(eng.handle, "getReentrantResult", nullptr, 0, &reent_res);

    dong_result_t tick_rc = dong_engine_tick(eng.handle);

    int64_t uni_mask = 0;
    dong_result_t uni_rc = dong_engine_call_tsfg(eng.handle, "verifyUnicodeAndParity", nullptr, 0, &uni_mask);

    const bool ok = (trig_rc == DONG_OK &&
                     reent_rc == DONG_OK && reent_res == 1 &&
                     tick_rc == DONG_OK &&
                     uni_rc == DONG_OK && uni_mask == 15);
    reportResult(mode, "reentrant_click_and_unicode_utf8", ok,
                 "reent=" + std::to_string((long long)reent_res) +
                 " unicodeParityMask=" + std::to_string((long long)uni_mask) + "/15");
}

// ---------------------------------------------------------------------------
// 5. Null-Args Safety + Shared ScriptEngine Multi-View State & Per-View onFrame
// ---------------------------------------------------------------------------
static void testNullArgsAndMultiView(const char* mode, const fs::path& test_dir) {
    const std::string primary_html = readTextFile(test_dir / "test_multiview.html");
    const std::string display_html = readTextFile(test_dir / "test_multiview_display.html");
    if (primary_html.empty() || display_html.empty()) {
        reportResult(mode, "null_args_and_multiview_onframe", false, "cannot read multiview HTML fixtures");
        return;
    }

    dong_engine_desc_t desc{};
    desc.api_version = DONG_API_VERSION;
    desc.plugin_api_version = DONG_PLUGIN_API_VERSION;
    desc.width = 400;
    desc.height = 300;

    ScopedEngine eng_main;
    if (dong_engine_create(&desc, &eng_main.handle) != DONG_OK || !eng_main.handle) {
        reportResult(mode, "null_args_and_multiview_onframe", false, "main engine create failed");
        return;
    }

    // Declare eng_display AFTER eng_main so eng_display is destroyed BEFORE eng_main!
    ScopedEngine eng_display;
    if (dong_engine_create_shared_script(&desc, eng_main.handle, "display", &eng_display.handle) != DONG_OK ||
        !eng_display.handle) {
        reportResult(mode, "null_args_and_multiview_onframe", false, "shared display engine create failed");
        return;
    }

    const std::string root_str = test_dir.string();
    (void)dong_engine_set_resource_root(eng_main.handle, root_str.c_str());
    (void)dong_engine_set_resource_root(eng_display.handle, root_str.c_str());

    // Load display HTML first so getView("display") finds #display-status during primary main()
    if (dong_engine_load_html(eng_display.handle, display_html.c_str()) != DONG_OK ||
        dong_engine_load_html(eng_main.handle, primary_html.c_str()) != DONG_OK) {
        reportResult(mode, "null_args_and_multiview_onframe", false, "HTML load failed");
        return;
    }

    // Null-args safety check: args == nullptr with argc > 0 must safely return DONG_ERR_INVALID_ARG
    int64_t null_res = 0;
    dong_result_t null_rc = dong_engine_call_tsfg(eng_main.handle, "broadcastMessage", nullptr, 2, &null_res);

    // Broadcast across shared ScriptEngine
    dong_script_arg_t seq_arg{};
    seq_arg.kind = DONG_SCRIPT_ARG_I32;
    seq_arg.i32_val = 7;
    int64_t msg_count1 = 0;
    dong_result_t bc1_rc = dong_engine_call_tsfg(eng_main.handle, "broadcastMessage", &seq_arg, 1, &msg_count1);
    seq_arg.i32_val = 8;
    int64_t msg_count2 = 0;
    dong_result_t bc2_rc = dong_engine_call_tsfg(eng_main.handle, "broadcastMessage", &seq_arg, 1, &msg_count2);

    // Independent per-view onFrame ticks: 3 ticks on main, 2 ticks on display
    for (int i = 0; i < 3; ++i) (void)dong_engine_tick(eng_main.handle);
    for (int i = 0; i < 2; ++i) (void)dong_engine_tick(eng_display.handle);

    int64_t fc1 = 0;
    dong_result_t fc1_rc = dong_engine_call_tsfg(eng_main.handle, "getFrameCounts", nullptr, 0, &fc1);

    // 4 more ticks on display ONLY (main must remain 3, display must become 6)
    for (int i = 0; i < 4; ++i) (void)dong_engine_tick(eng_display.handle);

    int64_t fc2 = 0;
    dong_result_t fc2_rc = dong_engine_call_tsfg(eng_main.handle, "getFrameCounts", nullptr, 0, &fc2);

    const bool ok = (null_rc == DONG_ERR_INVALID_ARG &&
                     bc1_rc == DONG_OK && msg_count1 == 1 &&
                     bc2_rc == DONG_OK && msg_count2 == 2 &&
                     fc1_rc == DONG_OK && fc1 == 3002 &&
                     fc2_rc == DONG_OK && fc2 == 3006);
    reportResult(mode, "null_args_and_multiview_onframe", ok,
                 "nullRc=" + std::to_string((int)null_rc) +
                 " bc=" + std::to_string((long long)msg_count2) +
                 " frames1=" + std::to_string((long long)fc1) +
                 " frames2=" + std::to_string((long long)fc2));
}

// ---------------------------------------------------------------------------
// 6. preventDefault() / stopPropagation() + DOM Subtree Removal Clean Teardown
// ---------------------------------------------------------------------------
static void testPropagationAndSubtreeRemoval(const char* mode, const fs::path& test_dir) {
    ScopedEngine eng;
    if (!createHeadlessEngine(test_dir, test_dir / "test_reentrant_unicode.html", eng)) {
        reportResult(mode, "propagation_and_subtree_teardown", false, "engine init failed");
        return;
    }

    int64_t sp_trig = 0;
    dong_result_t sp_trig_rc = dong_engine_call_tsfg(eng.handle, "triggerStopPropagation", nullptr, 0, &sp_trig);

    int64_t sp_res = 0;
    dong_result_t sp_res_rc = dong_engine_call_tsfg(eng.handle, "getStopPropagationResult", nullptr, 0, &sp_res);

    int64_t sub_res = 0;
    dong_result_t sub_rc = dong_engine_call_tsfg(eng.handle, "testSubtreeRemoval", nullptr, 0, &sub_res);

    dong_result_t tick_rc = dong_engine_tick(eng.handle);

    const bool ok = (sp_trig_rc == DONG_OK &&
                     sp_res_rc == DONG_OK && sp_res == 1 &&
                     sub_rc == DONG_OK && sub_res == 1 &&
                     tick_rc == DONG_OK);
    reportResult(mode, "propagation_and_subtree_teardown", ok,
                 "stopProp=" + std::to_string((long long)sp_res) +
                 " subtree=" + std::to_string((long long)sub_res));
}

// ---------------------------------------------------------------------------
// 7. RC2 VM === AOT Parity: Real querySelector, getMetric, measureText,
//    computedStyle, cloneNode, and Multi-Arg (i32, i64, f64, bool, utf8)
// ---------------------------------------------------------------------------
static void testRc2DomMetricsAndMultiArg(const char* mode, const fs::path& test_dir) {
    ScopedEngine eng;
    if (!createHeadlessEngine(test_dir, test_dir / "test_dom_mutation.html", eng)) {
        reportResult(mode, "rc2_dom_metrics_and_multi_arg", false, "engine init failed");
        return;
    }

    // Tick once to compute styles & Yoga layout before querying rects/computedStyle
    dong_result_t tick_rc = dong_engine_tick(eng.handle);

    int64_t parity_mask = 0;
    dong_result_t parity_rc = dong_engine_call_tsfg(eng.handle, "verifyRc2DomParity", nullptr, 0, &parity_mask);

    int64_t probe_val = 0;
    dong_result_t probe_rc = dong_engine_call_tsfg(eng.handle, "probeRc2LayoutAndText", nullptr, 0, &probe_val);

    bool cross_mode_match = true;
    if (std::strcmp(mode, "VM") == 0) {
        g_vm_layout_text_probe = probe_val;
    } else if (g_vm_layout_text_probe > 0) {
        cross_mode_match = (probe_val == g_vm_layout_text_probe);
    }

    // Multi-arg typed call: (i32, i64, f64, bool, utf8_string)
    // Expected: -7 + 1000 + floor(12.5 * 2.0) + 100 + "你好🚀Dong".length(8) = 1126
    dong_script_arg_t margs[5]{};
    margs[0].kind = DONG_SCRIPT_ARG_I32;
    margs[0].i32_val = -7;
    margs[1].kind = DONG_SCRIPT_ARG_I64;
    margs[1].i64_val = 1000;
    margs[2].kind = DONG_SCRIPT_ARG_F64;
    margs[2].f64_val = 12.5;
    margs[3].kind = DONG_SCRIPT_ARG_BOOL;
    margs[3].bool_val = 1;
    margs[4].kind = DONG_SCRIPT_ARG_UTF8;
    margs[4].utf8_str = "\xE4\xBD\xA0\xE5\xA5\xBD\xF0\x9F\x9A\x80" "Dong"; // "你好🚀Dong"

    int64_t multi_res = 0;
    dong_result_t multi_rc = dong_engine_call_tsfg(eng.handle, "verifyMultiArgCall", margs, 5, &multi_res);

    const bool ok = (tick_rc == DONG_OK &&
                     parity_rc == DONG_OK && parity_mask == 63 &&
                     probe_rc == DONG_OK && probe_val > 0 && cross_mode_match &&
                     multi_rc == DONG_OK && multi_res == 1126);
    reportResult(mode, "rc2_dom_metrics_and_multi_arg", ok,
                 "mask=" + std::to_string((long long)parity_mask) + "/63" +
                 " layoutTextProbe=" + std::to_string((long long)probe_val) +
                 " multiArg=" + std::to_string((long long)multi_res) + "/1126");
}

// ---------------------------------------------------------------------------
// 8. DONG_PROFILER=1 Chrome Trace JSON Export (dong_engine_export_tsfg_profile_json)
// ---------------------------------------------------------------------------
static void testProfilerChromeTraceExport(const char* mode, const fs::path& test_dir) {
    const std::string prev_prof = getEnvVar("DONG_PROFILER");
    setEnvVar("DONG_PROFILER", "1");

    bool ok = false;
    std::string detail;
    {
        ScopedEngine eng;
        if (!createHeadlessEngine(test_dir, test_dir / "test_dom_mutation.html", eng)) {
            detail = "engine init failed";
        } else {
            (void)dong_engine_tick(eng.handle);
            int64_t mask = 0;
            (void)dong_engine_call_tsfg(eng.handle, "verifyRc2DomParity", nullptr, 0, &mask);

            size_t json_len = 0;
            dong_result_t sz_rc = dong_engine_export_tsfg_profile_json(eng.handle, nullptr, 0, &json_len);
            if (sz_rc != DONG_OK || json_len < 2) {
                detail = "size query failed rc=" + std::to_string((int)sz_rc) +
                         " len=" + std::to_string((unsigned long long)json_len);
            } else {
                std::string json(json_len, '\0');
                size_t out_len = 0;
                dong_result_t rd_rc = dong_engine_export_tsfg_profile_json(
                    eng.handle, json.data(), json.size() + 1, &out_len);
                const bool valid_shape =
                    !json.empty() &&
                    ((json.front() == '{' && json.back() == '}') ||
                     (json.front() == '[' && json.back() == ']'));
                const bool has_trace_content =
                    (json.find("traceEvents") != std::string::npos ||
                     json.find("\"ph\"") != std::string::npos);
                ok = (rd_rc == DONG_OK && out_len == json_len && valid_shape && has_trace_content);
                detail = "bytes=" + std::to_string((unsigned long long)out_len) +
                         " validShape=" + std::to_string(valid_shape ? 1 : 0);
            }
        }
    }

    setEnvVar("DONG_PROFILER", prev_prof.empty() ? "" : prev_prof.c_str());
    reportResult(mode, "profiler_chrome_trace_export", ok, detail);
}

// ---------------------------------------------------------------------------
// 9. RC3 ScratchByteWriter.reset()/writeUtf8() + Stateless scratchWrite*
//    + Zero-Copy tsfg_rt_scratch_span_bytes (1,000 frames, 0 GC allocs)
// ---------------------------------------------------------------------------
static void testRc3ScratchWriteAndReset(const char* mode, const fs::path& test_dir) {
    ScopedEngine eng;
    if (!createHeadlessEngine(test_dir, test_dir / "test_zero_gc_direct_draw.html", eng)) {
        reportResult(mode, "rc3_scratch_write_and_reset_1000_frames", false, "engine init failed");
        return;
    }

    (void)dong_engine_tick(eng.handle);
    {
        dong_script_arg_t warm_arg{};
        warm_arg.kind = DONG_SCRIPT_ARG_I32;
        warm_arg.i32_val = 1;
        int64_t warm_bytes = 0;
        if (dong_engine_call_tsfg(eng.handle, "runScratchWriteAndResetFrames", &warm_arg, 1, &warm_bytes) != DONG_OK ||
            warm_bytes <= 0) {
            reportResult(mode, "rc3_scratch_write_and_reset_1000_frames", false, "warmup failed");
            return;
        }
    }

    const uint64_t gc_before = dong_engine_get_gc_alloc_count(eng.handle);
    dong_script_arg_t count_arg{};
    count_arg.kind = DONG_SCRIPT_ARG_I32;
    count_arg.i32_val = 10;
    int64_t total_bytes = 0;
    bool batch_ok = true;
    for (int b = 0; b < 100; ++b) {
        int64_t batch_bytes = 0;
        if (dong_engine_call_tsfg(eng.handle, "runScratchWriteAndResetFrames", &count_arg, 1, &batch_bytes) != DONG_OK ||
            batch_bytes <= 0) {
            batch_ok = false;
            break;
        }
        total_bytes += batch_bytes;
    }
    const uint64_t gc_after = dong_engine_get_gc_alloc_count(eng.handle);
    const uint64_t gc_delta = gc_after - gc_before;

    bool cross_mode_match = true;
    if (std::strcmp(mode, "VM") == 0) {
        g_vm_stateless_scratch_bytes = total_bytes;
    } else if (g_vm_stateless_scratch_bytes > 0) {
        cross_mode_match = (total_bytes == g_vm_stateless_scratch_bytes);
    }

    // 1,000 frames of (1 clear + 25 rect + 19+13 text = 58 bytes/frame) = 58,000 bytes
    const bool ok = (batch_ok && total_bytes == 58000 && gc_delta == 0 && cross_mode_match);
    reportResult(mode, "rc3_scratch_write_and_reset_1000_frames", ok,
                 "totalBytes=" + std::to_string((long long)total_bytes) +
                 " gcDelta=" + std::to_string((unsigned long long)gc_delta));
}

// ---------------------------------------------------------------------------
// 10. RC3 Unified Loader Auto-Init Parity
//     (tsfg_engine_load_module_ex vs tsfg_engine_load_hot_library_ex + TSFG_LOAD_AUTO_INIT)
// ---------------------------------------------------------------------------
static void testRc3AutoInitParity(const char* mode, const fs::path& test_dir) {
    ScopedEngine eng;
    if (!createHeadlessEngine(test_dir, test_dir / "test_dom_mutation.html", eng)) {
        reportResult(mode, "rc3_unified_loader_auto_init_parity", false, "engine init failed");
        return;
    }

    int64_t init_val = 0;
    dong_result_t rc = dong_engine_call_tsfg(eng.handle, "getAutoInitCheck", nullptr, 0, &init_val);
    const bool ok = (rc == DONG_OK && init_val == 1337);
    reportResult(mode, "rc3_unified_loader_auto_init_parity", ok,
                 "autoInitCheck=" + std::to_string((long long)init_val) + "/1337");
}

// ---------------------------------------------------------------------------
// 11. Priority 1.2: DevTools Frame Stats, Hit-Test, Node Inspector JSON & Live Style
// ---------------------------------------------------------------------------
static void testP1DevtoolsStatsAndInspector(const char* mode, const fs::path& test_dir) {
    ScopedEngine eng;
    if (!createHeadlessEngine(test_dir, test_dir / "test_dom_mutation.html", eng)) {
        reportResult(mode, "p1_devtools_stats_and_inspector", false, "engine init failed");
        return;
    }

    dong_result_t tick_rc = dong_engine_tick(eng.handle);

    dong_devtools_frame_stats_t stats{};
    dong_result_t stats_rc = dong_engine_get_devtools_stats(eng.handle, &stats);
    const bool stats_ok = (stats_rc == DONG_OK &&
                           stats.dom_node_count >= 5 &&
                           stats.frame_ms >= 0.0f &&
                           stats.layout_ms >= 0.0f &&
                           stats.paint_ms >= 0.0f &&
                           stats.tsfg_last_trap_code == kTsfgTrapNone);

    // Hit-test inside #target-box region (x=100, y=80)
    uint64_t hit_id = 0;
    dong_result_t hit_rc = dong_engine_hit_test_node(eng.handle, 100, 80, &hit_id);

    // Inspect body (node_id == 0) and hit node
    size_t body_len = 0;
    dong_result_t body_sz_rc = dong_engine_inspect_node_json(eng.handle, 0, nullptr, 0, &body_len);
    std::string body_json(body_len, '\0');
    size_t body_out = 0;
    dong_result_t body_rd_rc = (body_sz_rc == DONG_OK && body_len > 2)
        ? dong_engine_inspect_node_json(eng.handle, 0, body_json.data(), body_json.size() + 1, &body_out)
        : DONG_ERR_INTERNAL;

    const uint64_t inspect_target = (hit_id != 0) ? hit_id : 0;
    size_t node_len = 0;
    dong_result_t node_sz_rc = dong_engine_inspect_node_json(eng.handle, inspect_target, nullptr, 0, &node_len);
    std::string node_json(node_len, '\0');
    size_t node_out = 0;
    dong_result_t node_rd_rc = (node_sz_rc == DONG_OK && node_len > 2)
        ? dong_engine_inspect_node_json(eng.handle, inspect_target, node_json.data(), node_json.size() + 1, &node_out)
        : DONG_ERR_INTERNAL;

    const bool json_ok = (body_rd_rc == DONG_OK && body_out == body_len &&
                          body_json.find("\"tag\"") != std::string::npos &&
                          node_rd_rc == DONG_OK && node_out == node_len &&
                          node_json.find("\"nodeId\"") != std::string::npos &&
                          node_json.find("\"box\"") != std::string::npos &&
                          node_json.find("\"computedStyle\"") != std::string::npos &&
                          node_json.find("\"inlineStyle\"") != std::string::npos);

    // Live inline style override (kebab-case + camelCase) and clear
    dong_result_t set1_rc = dong_engine_devtools_set_inline_style(eng.handle, inspect_target, "background-color", "#112233");
    dong_result_t set2_rc = dong_engine_devtools_set_inline_style(eng.handle, inspect_target, "borderRadius", "14px");

    size_t after_len = 0;
    dong_result_t after_sz_rc = dong_engine_inspect_node_json(eng.handle, inspect_target, nullptr, 0, &after_len);
    std::string after_json(after_len, '\0');
    size_t after_out = 0;
    dong_result_t after_rd_rc = (after_sz_rc == DONG_OK && after_len > 2)
        ? dong_engine_inspect_node_json(eng.handle, inspect_target, after_json.data(), after_json.size() + 1, &after_out)
        : DONG_ERR_INTERNAL;

    const bool style_applied_ok =
        (set1_rc == DONG_OK && set2_rc == DONG_OK && after_rd_rc == DONG_OK &&
         (after_json.find("14px") != std::string::npos || after_json.find("border-radius") != std::string::npos));

    dong_result_t clr_rc = dong_engine_devtools_set_inline_style(eng.handle, inspect_target, "borderRadius", "");
    dong_result_t tick2_rc = dong_engine_tick(eng.handle);

    const bool ok = (tick_rc == DONG_OK && stats_ok && hit_rc == DONG_OK && hit_id != 0 &&
                     json_ok && style_applied_ok && clr_rc == DONG_OK && tick2_rc == DONG_OK);
    reportResult(mode, "p1_devtools_stats_and_inspector", ok,
                 "domNodes=" + std::to_string(stats.dom_node_count) +
                 " hitId=" + std::to_string((unsigned long long)hit_id) +
                 " jsonBytes=" + std::to_string((unsigned long long)node_out) +
                 " styleOk=" + std::to_string(style_applied_ok ? 1 : 0));
}

// ---------------------------------------------------------------------------
// 12. Priority 1.3 + 1.4: tsfg-rpg-hud VirtualList (10,000 items, pool <= 40)
//     & 1,000-frame 0-GC Combat HUD Direct Draw (gcDelta == 0) in VM & AOT
// ---------------------------------------------------------------------------
static void testP1RpgHudVirtlistAndZeroGc(const char* mode, const fs::path& test_dir) {
    const fs::path rpg_dir = resolveDataSubdir(test_dir, "tsfg-rpg-hud", "index.html");
    if (rpg_dir.empty()) {
        reportResult(mode, "p1_rpg_hud_virtlist_and_zero_gc_1000_frames", false,
                     "cannot locate data/tsfg-rpg-hud/index.html");
        return;
    }

    ScopedEngine eng;
    if (!createHeadlessEngine(rpg_dir, rpg_dir / "index.html", eng, 800, 600)) {
        reportResult(mode, "p1_rpg_hud_virtlist_and_zero_gc_1000_frames", false, "engine init failed");
        return;
    }

    dong_result_t tick0_rc = dong_engine_tick(eng.handle);

    int64_t inv_count = 0;
    int64_t inv_pool = 0;
    int64_t log_pool = 0;
    dong_result_t rc_cnt = dong_engine_call_tsfg(eng.handle, "getInventoryCount", nullptr, 0, &inv_count);
    dong_result_t rc_pool = dong_engine_call_tsfg(eng.handle, "getInventoryPoolSize", nullptr, 0, &inv_pool);
    dong_result_t rc_lpool = dong_engine_call_tsfg(eng.handle, "getCombatLogPoolSize", nullptr, 0, &log_pool);

    // Scroll accuracy across full 10,000-item range
    dong_script_arg_t idx_arg{};
    idx_arg.kind = DONG_SCRIPT_ARG_I32;

    int64_t id_first = 0, id_mid = 0, id_last = 0;
    idx_arg.i32_val = 0;
    dong_result_t rc_s0 = dong_engine_call_tsfg(eng.handle, "scrollInventoryTo", &idx_arg, 1, &id_first);
    idx_arg.i32_val = 4999;
    dong_result_t rc_s1 = dong_engine_call_tsfg(eng.handle, "scrollInventoryTo", &idx_arg, 1, &id_mid);
    idx_arg.i32_val = 9999;
    dong_result_t rc_s2 = dong_engine_call_tsfg(eng.handle, "scrollInventoryTo", &idx_arg, 1, &id_last);

    int64_t pool_after_scroll = 0;
    (void)dong_engine_call_tsfg(eng.handle, "getInventoryPoolSize", nullptr, 0, &pool_after_scroll);

    // Rarity filter accuracy: 4=Legendary(500), 3=Epic(1500), 2=Rare(3000), 1=Common(5000), 0=All(10000)
    dong_script_arg_t rar_arg{};
    rar_arg.kind = DONG_SCRIPT_ARG_I32;
    int64_t cnt_leg = 0, cnt_epic = 0, cnt_rare = 0, cnt_com = 0, cnt_all = 0;
    int64_t leg_last_id = 0;

    rar_arg.i32_val = 4;
    (void)dong_engine_call_tsfg(eng.handle, "filterInventoryRarity", &rar_arg, 1, &cnt_leg);
    idx_arg.i32_val = 499;
    (void)dong_engine_call_tsfg(eng.handle, "scrollInventoryTo", &idx_arg, 1, &leg_last_id);

    rar_arg.i32_val = 3;
    (void)dong_engine_call_tsfg(eng.handle, "filterInventoryRarity", &rar_arg, 1, &cnt_epic);
    rar_arg.i32_val = 2;
    (void)dong_engine_call_tsfg(eng.handle, "filterInventoryRarity", &rar_arg, 1, &cnt_rare);
    rar_arg.i32_val = 1;
    (void)dong_engine_call_tsfg(eng.handle, "filterInventoryRarity", &rar_arg, 1, &cnt_com);
    rar_arg.i32_val = 0;
    (void)dong_engine_call_tsfg(eng.handle, "filterInventoryRarity", &rar_arg, 1, &cnt_all);

    const bool virtlist_ok =
        (tick0_rc == DONG_OK &&
         rc_cnt == DONG_OK && inv_count == 10000 &&
         rc_pool == DONG_OK && inv_pool > 0 && inv_pool <= 40 &&
         pool_after_scroll == inv_pool &&
         rc_lpool == DONG_OK && log_pool > 0 && log_pool <= 40 &&
         rc_s0 == DONG_OK && id_first == 1 &&
         rc_s1 == DONG_OK && id_mid == 5000 &&
         rc_s2 == DONG_OK && id_last == 10000 &&
         cnt_leg == 500 && leg_last_id == 9981 &&
         cnt_epic == 1500 && cnt_rare == 3000 && cnt_com == 5000 && cnt_all == 10000);

    // Warmup combat overlay
    dong_script_arg_t warm_arg{};
    warm_arg.kind = DONG_SCRIPT_ARG_I32;
    warm_arg.i32_val = 1;
    int64_t warm_bytes = 0;
    dong_result_t warm_rc = dong_engine_call_tsfg(eng.handle, "tickCombatFrames", &warm_arg, 1, &warm_bytes);

    // 1,000 combat HUD frames (single call or batched within semantic fuel budget) — assert gcDelta == 0
    const uint64_t gc_before = dong_engine_get_gc_alloc_count(eng.handle);
    int64_t total_bytes = 0;
    bool frames_ok = (warm_rc == DONG_OK && warm_bytes > 0);
    std::vector<double> frame_times_ms;
    frame_times_ms.reserve(100);

    dong_script_arg_t batch_arg{};
    batch_arg.kind = DONG_SCRIPT_ARG_I32;
    batch_arg.i32_val = 10;
    for (int b = 0; b < 100 && frames_ok; ++b) {
        int64_t batch_bytes = 0;
        const auto t0 = std::chrono::steady_clock::now();
        dong_result_t brc = dong_engine_call_tsfg(eng.handle, "tickCombatFrames", &batch_arg, 1, &batch_bytes);
        const auto t1 = std::chrono::steady_clock::now();
        if (brc != DONG_OK || batch_bytes <= 0) {
            frames_ok = false;
            break;
        }
        total_bytes += batch_bytes;
        const double batch_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        frame_times_ms.push_back(batch_ms / 10.0);
    }
    const uint64_t gc_after = dong_engine_get_gc_alloc_count(eng.handle);
    const uint64_t gc_delta = gc_after - gc_before;

    bool cross_mode_match = true;
    if (std::strcmp(mode, "VM") == 0) {
        g_vm_rpg_hud_bytes = total_bytes;
    } else if (g_vm_rpg_hud_bytes > 0) {
        cross_mode_match = (total_bytes == g_vm_rpg_hud_bytes);
    }

    double p50_ms = 0.0, p99_ms = 0.0;
    if (!frame_times_ms.empty()) {
        std::sort(frame_times_ms.begin(), frame_times_ms.end());
        p50_ms = frame_times_ms[frame_times_ms.size() / 2];
        p99_ms = frame_times_ms[(frame_times_ms.size() * 99) / 100];
    }

    // 1080p full-tick DevTools telemetry baseline (60 steady-state frames)
    (void)dong_engine_resize(eng.handle, 1920, 1080);
    (void)dong_engine_tick(eng.handle); // warmup 1080p layout
    std::vector<float> f1080_frame, f1080_layout, f1080_paint, f1080_script;
    f1080_frame.reserve(60);
    f1080_layout.reserve(60);
    f1080_paint.reserve(60);
    f1080_script.reserve(60);
    dong_devtools_frame_stats_t last_stats{};
    for (int f = 0; f < 60; ++f) {
        if (dong_engine_tick(eng.handle) == DONG_OK &&
            dong_engine_get_devtools_stats(eng.handle, &last_stats) == DONG_OK) {
            f1080_frame.push_back(last_stats.frame_ms);
            f1080_layout.push_back(last_stats.layout_ms);
            f1080_paint.push_back(last_stats.paint_ms);
            f1080_script.push_back(last_stats.script_ms);
        }
    }
    auto pct = [](std::vector<float>& v, double q) -> float {
        if (v.empty()) return 0.0f;
        std::sort(v.begin(), v.end());
        size_t idx = static_cast<size_t>(q * static_cast<double>(v.size() - 1));
        return v[idx];
    };
    const float fr_p50 = pct(f1080_frame, 0.50), fr_p99 = pct(f1080_frame, 0.99);
    const float ly_p50 = pct(f1080_layout, 0.50), ly_p99 = pct(f1080_layout, 0.99);
    const float pt_p50 = pct(f1080_paint, 0.50), pt_p99 = pct(f1080_paint, 0.99);
    const float sc_p50 = pct(f1080_script, 0.50), sc_p99 = pct(f1080_script, 0.99);

    const bool ok = (virtlist_ok && frames_ok && total_bytes > 3000000 && gc_delta == 0 && cross_mode_match);
    char timing_buf[256];
    snprintf(timing_buf, sizeof(timing_buf),
             "ddP50=%.3fms ddP99=%.3fms | 1080p(ms) frame=%.3f/%.3f layout=%.3f/%.3f paint=%.3f/%.3f script=%.3f/%.3f dom=%u draws=%u uber=%u",
             p50_ms, p99_ms,
             fr_p50, fr_p99, ly_p50, ly_p99, pt_p50, pt_p99, sc_p50, sc_p99,
             last_stats.dom_node_count, last_stats.gpu_draw_calls, last_stats.gpu_uber_instances);
    reportResult(mode, "p1_rpg_hud_virtlist_and_zero_gc_1000_frames", ok,
                 "inv=" + std::to_string((long long)inv_count) +
                 " pool=" + std::to_string((long long)inv_pool) +
                 " logPool=" + std::to_string((long long)log_pool) +
                 " bytes=" + std::to_string((long long)total_bytes) +
                 " gcDelta=" + std::to_string((unsigned long long)gc_delta) +
                 " " + std::string(timing_buf));
}

// ---------------------------------------------------------------------------
// 13. Priority 1.2: Self-Hosted DevTools Overlay Module Smoke & 0-GC Sparkline
// ---------------------------------------------------------------------------
static void testP1DevtoolsOverlayModuleSmoke(const char* mode, const fs::path& test_dir) {
    const fs::path dt_dir = resolveDataSubdir(test_dir, "devtools", "index.html");
    if (dt_dir.empty()) {
        reportResult(mode, "p1_devtools_overlay_module_smoke", false,
                     "cannot locate data/devtools/index.html");
        return;
    }

    ScopedEngine eng;
    if (!createHeadlessEngine(dt_dir, dt_dir / "index.html", eng, 800, 600)) {
        reportResult(mode, "p1_devtools_overlay_module_smoke", false, "engine init failed");
        return;
    }

    dong_result_t tick0_rc = dong_engine_tick(eng.handle);

    // Switch to Perf & GPU tab (1)
    dong_script_arg_t tab_arg{};
    tab_arg.kind = DONG_SCRIPT_ARG_I32;
    tab_arg.i32_val = 1;
    dong_result_t tab_rc = dong_engine_call_tsfg(eng.handle, "setActiveTab", &tab_arg, 1, nullptr);
    int64_t active_tab = -1;
    dong_result_t get_tab_rc = dong_engine_call_tsfg(eng.handle, "getActiveTab", nullptr, 0, &active_tab);

    // Push realistic frame stats via updateDevtoolsStats (14 args)
    dong_script_arg_t sargs[14]{};
    sargs[0].kind = DONG_SCRIPT_ARG_F64; sargs[0].f64_val = 16.4;
    sargs[1].kind = DONG_SCRIPT_ARG_F64; sargs[1].f64_val = 1.1;
    sargs[2].kind = DONG_SCRIPT_ARG_F64; sargs[2].f64_val = 2.2;
    sargs[3].kind = DONG_SCRIPT_ARG_F64; sargs[3].f64_val = 0.35;
    sargs[4].kind = DONG_SCRIPT_ARG_I32; sargs[4].i32_val = 142;
    sargs[5].kind = DONG_SCRIPT_ARG_I32; sargs[5].i32_val = 3;
    sargs[6].kind = DONG_SCRIPT_ARG_I32; sargs[6].i32_val = 14;
    sargs[7].kind = DONG_SCRIPT_ARG_I32; sargs[7].i32_val = 280;
    sargs[8].kind = DONG_SCRIPT_ARG_I32; sargs[8].i32_val = 2;
    sargs[9].kind = DONG_SCRIPT_ARG_F64; sargs[9].f64_val = 0.38;
    sargs[10].kind = DONG_SCRIPT_ARG_I64; sargs[10].i64_val = 4096;
    sargs[11].kind = DONG_SCRIPT_ARG_I32; sargs[11].i32_val = 0;
    sargs[12].kind = DONG_SCRIPT_ARG_I64; sargs[12].i64_val = 18400;
    sargs[13].kind = DONG_SCRIPT_ARG_I32; sargs[13].i32_val = 0;
    dong_result_t stats_rc = dong_engine_call_tsfg(eng.handle, "updateDevtoolsStats", sargs, 14, nullptr);

    // Push inspected node JSON
    dong_script_arg_t node_arg{};
    node_arg.kind = DONG_SCRIPT_ARG_UTF8;
    node_arg.utf8_str =
        "{\"nodeId\":7,\"tag\":\"div\",\"id\":\"inv-panel\",\"className\":\"panel\","
        "\"textPreview\":\"INVENTORY\",\"childCount\":4,"
        "\"box\":{\"x\":10,\"y\":62,\"width\":276,\"height\":460,"
        "\"padding\":{\"top\":8,\"right\":8,\"bottom\":8,\"left\":8},"
        "\"border\":{\"top\":1,\"right\":1,\"bottom\":1,\"left\":1},"
        "\"margin\":{\"top\":0,\"right\":0,\"bottom\":0,\"left\":0}},"
        "\"computedStyle\":{\"display\":\"flex\",\"position\":\"absolute\"}}";
    dong_result_t insp_rc = dong_engine_call_tsfg(eng.handle, "updateInspectedNode", &node_arg, 1, nullptr);

    // Warmup & verify 0-GC 120-frame rolling sparkline DirectDraw
    dong_script_arg_t warm_arg{};
    warm_arg.kind = DONG_SCRIPT_ARG_I32;
    warm_arg.i32_val = 1;
    int64_t warm_bytes = 0;
    dong_result_t warm_rc = dong_engine_call_tsfg(eng.handle, "runZeroGcSparklineFrames", &warm_arg, 1, &warm_bytes);

    const uint64_t gc_before = dong_engine_get_gc_alloc_count(eng.handle);
    dong_script_arg_t spark_arg{};
    spark_arg.kind = DONG_SCRIPT_ARG_I32;
    spark_arg.i32_val = 120;
    int64_t spark_bytes = 0;
    dong_result_t spark_rc = dong_engine_call_tsfg(eng.handle, "runZeroGcSparklineFrames", &spark_arg, 1, &spark_bytes);
    const uint64_t gc_after = dong_engine_get_gc_alloc_count(eng.handle);
    const uint64_t gc_delta = gc_after - gc_before;

    int64_t sample_count = 0;
    dong_result_t cnt_rc = dong_engine_call_tsfg(eng.handle, "getSparklineSampleCount", nullptr, 0, &sample_count);
    dong_result_t tick1_rc = dong_engine_tick(eng.handle);

    bool cross_mode_match = true;
    if (std::strcmp(mode, "VM") == 0) {
        g_vm_devtools_sparkline_bytes = spark_bytes;
    } else if (g_vm_devtools_sparkline_bytes > 0) {
        cross_mode_match = (spark_bytes == g_vm_devtools_sparkline_bytes);
    }

    const bool ok = (tick0_rc == DONG_OK && tab_rc == DONG_OK &&
                     get_tab_rc == DONG_OK && active_tab == 1 &&
                     stats_rc == DONG_OK && insp_rc == DONG_OK &&
                     warm_rc == DONG_OK && warm_bytes > 0 &&
                     spark_rc == DONG_OK && spark_bytes > 100000 &&
                     gc_delta == 0 && cross_mode_match &&
                     cnt_rc == DONG_OK && sample_count == 120 &&
                     tick1_rc == DONG_OK);
    reportResult(mode, "p1_devtools_overlay_module_smoke", ok,
                 "tab=" + std::to_string((long long)active_tab) +
                 " samples=" + std::to_string((long long)sample_count) +
                 " sparkBytes=" + std::to_string((long long)spark_bytes) +
                 " gcDelta=" + std::to_string((unsigned long long)gc_delta));
}

// ---------------------------------------------------------------------------
// 14. Priority 3 Regression: Host Event Callback + Shared ScriptEngine
//     Lifetime (destroying script_source BEFORE dependent view must not UAF)
// ---------------------------------------------------------------------------
static void testP3HostEventAndSharedScriptLifetime(const char* mode, const fs::path& test_dir) {
    // Part A: emitHostEvent("open_3d_gallery", "ok") -> C host callback
    struct HostEventCapture {
        std::string name;
        std::string payload;
        int calls = 0;
    };
    HostEventCapture cap{};
    auto cb = [](const char* ev_name, const char* payload, void* user_data) {
        auto* c = static_cast<HostEventCapture*>(user_data);
        if (!c) return;
        c->name = ev_name ? ev_name : "";
        c->payload = payload ? payload : "";
        ++c->calls;
    };

    bool host_event_ok = false;
    {
        ScopedEngine eng;
        if (createHeadlessEngine(test_dir, test_dir / "test_reentrant_unicode.html", eng)) {
            dong_result_t set_rc = dong_engine_set_host_event_callback(eng.handle, cb, &cap);
            int64_t call_ret = 0;
            dong_result_t call_rc = dong_engine_call_tsfg(eng.handle, "triggerHostEvent", nullptr, 0, &call_ret);
            (void)dong_engine_set_host_event_callback(eng.handle, nullptr, nullptr);
            host_event_ok = (set_rc == DONG_OK && call_rc == DONG_OK && call_ret == 1 &&
                             cap.calls == 1 && cap.name == "open_3d_gallery" && cap.payload == "ok");
        }
    }

    // Part B: Destroy script_source BEFORE dependent shared-script view
    bool shared_lifetime_ok = false;
    const std::string primary_html = readTextFile(test_dir / "test_multiview.html");
    const std::string display_html = readTextFile(test_dir / "test_multiview_display.html");
    if (!primary_html.empty() && !display_html.empty()) {
        dong_engine_desc_t desc{};
        desc.api_version = DONG_API_VERSION;
        desc.plugin_api_version = DONG_PLUGIN_API_VERSION;
        desc.width = 400;
        desc.height = 300;

        dong_engine_t* eng_main = nullptr;
        dong_engine_t* eng_display = nullptr;
        if (dong_engine_create(&desc, &eng_main) == DONG_OK && eng_main != nullptr &&
            dong_engine_create_shared_script(&desc, eng_main, "display", &eng_display) == DONG_OK &&
            eng_display != nullptr) {
            const std::string root_str = test_dir.string();
            (void)dong_engine_set_resource_root(eng_main, root_str.c_str());
            (void)dong_engine_set_resource_root(eng_display, root_str.c_str());
            const bool loaded = (dong_engine_load_html(eng_display, display_html.c_str()) == DONG_OK &&
                                 dong_engine_load_html(eng_main, primary_html.c_str()) == DONG_OK);
            // Explicitly destroy script_source FIRST!
            dong_engine_destroy(eng_main);
            eng_main = nullptr;

            // Dependent view must continue ticking and executing tsfg cleanly without UAF.
            dong_result_t t1 = dong_engine_tick(eng_display);
            dong_result_t t2 = dong_engine_tick(eng_display);
            int64_t fc = 0;
            dong_result_t fc_rc = dong_engine_call_tsfg(eng_display, "getFrameCounts", nullptr, 0, &fc);
            dong_engine_destroy(eng_display);
            eng_display = nullptr;

            shared_lifetime_ok = (loaded && t1 == DONG_OK && t2 == DONG_OK && fc_rc == DONG_OK && fc == 2);
        } else {
            if (eng_display) dong_engine_destroy(eng_display);
            if (eng_main) dong_engine_destroy(eng_main);
        }
    }

    reportResult(mode, "p3_host_event_and_shared_script_lifetime", host_event_ok && shared_lifetime_ok,
                 "hostEvent=" + std::to_string(host_event_ok ? 1 : 0) +
                 "(" + cap.name + ":" + cap.payload + ")" +
                 " sharedLifetime=" + std::to_string(shared_lifetime_ok ? 1 : 0));
}

static void runSuiteForMode(const char* mode_label, const char* prefer_aot_val, const fs::path& test_dir) {
    printf("\n=== Running tsfg Unit Tests (%s, DONG_TSFG_PREFER_AOT=%s) ===\n", mode_label, prefer_aot_val);
    setEnvVar("DONG_TSFG_PREFER_AOT", prefer_aot_val);

    testFuelAndBoundsTraps(mode_label, test_dir);
    testExceptionIsolation(mode_label, test_dir);
    testZeroGcDirectDraw(mode_label, test_dir);
    testReentrantClickAndUnicode(mode_label, test_dir);
    testNullArgsAndMultiView(mode_label, test_dir);
    testPropagationAndSubtreeRemoval(mode_label, test_dir);
    testRc2DomMetricsAndMultiArg(mode_label, test_dir);
    testProfilerChromeTraceExport(mode_label, test_dir);
    testRc3ScratchWriteAndReset(mode_label, test_dir);
    testRc3AutoInitParity(mode_label, test_dir);
    testP1DevtoolsStatsAndInspector(mode_label, test_dir);
    testP1RpgHudVirtlistAndZeroGc(mode_label, test_dir);
    testP1DevtoolsOverlayModuleSmoke(mode_label, test_dir);
    testP3HostEventAndSharedScriptLifetime(mode_label, test_dir);
}

} // namespace

int main(int argc, char** argv) {
    std::string mode = "both";
    std::string explicit_dir;

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--mode" && i + 1 < argc) {
            mode = argv[++i];
        } else if (a == "--data-dir" && i + 1 < argc) {
            explicit_dir = argv[++i];
        } else if (a == "-h" || a == "--help") {
            printf("Usage: tsfg_unit_tests [--mode vm|aot|both] [--data-dir <path/to/tests/tsfg>]\n");
            return 0;
        }
    }

    if (dong_get_api_version() != DONG_API_VERSION) {
        fprintf(stderr, "FATAL: dong ABI version mismatch (got %u, expected %u)\n",
                dong_get_api_version(), DONG_API_VERSION);
        return 1;
    }

    const fs::path test_dir = resolveTsfgTestDir(explicit_dir);
    if (test_dir.empty()) {
        fprintf(stderr, "FATAL: Cannot locate data/tests/tsfg fixture directory.\n"
                        "       Run `zig build tsfg-ui -Dtsfg-aot=true` first or pass --data-dir.\n");
        return 1;
    }
    printf("[tsfg_unit_tests] Fixture directory: %s\n", test_dir.string().c_str());

    if (mode == "vm" || mode == "both") {
        runSuiteForMode("VM", "0", test_dir);
    }
    if (mode == "aot" || mode == "both") {
        runSuiteForMode("AOT", "1", test_dir);
    }

    printf("\n=== Summary: %d passed, %d failed ===\n", g_passed, g_failed);
    return (g_failed == 0 && g_passed > 0) ? 0 : 1;
}
