/**
 * Standalone C++20 Unit Test Suite for Dong tsfg Script Engine (VM .tbc & AOT .dll/.so).
 *
 * Links `dong.dll` directly via `include/dong.h` (no SDL / GPU window required).
 * Exit code: 0 on full pass across both VM and AOT modes, non-zero on any failure.
 */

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

static bool createHeadlessEngine(const fs::path& resource_root,
                                 const fs::path& html_path,
                                 ScopedEngine& out) {
    const std::string html = readTextFile(html_path);
    if (html.empty()) {
        fprintf(stderr, "  [FAIL] Cannot read HTML file: %s\n", html_path.string().c_str());
        return false;
    }

    dong_engine_desc_t desc{};
    desc.api_version = DONG_API_VERSION;
    desc.plugin_api_version = DONG_PLUGIN_API_VERSION;
    desc.width = 800;
    desc.height = 600;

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
    if (fuel_rc == DONG_OK || fuel_trap != kTsfgTrapFuel) {
        reportResult(mode, "fuel_and_bounds_trap_distinction", false,
                     "expected TSFG_TRAP_FUEL (1), got rc=" + std::to_string((int)fuel_rc) +
                     " trap=" + std::to_string(fuel_trap));
        return;
    }

    int64_t rec1 = 0;
    dong_result_t rec1_rc = dong_engine_call_tsfg(eng.handle, "verifyPostTrapRecovery", nullptr, 0, &rec1);
    int32_t rec1_trap = dong_engine_get_last_tsfg_trap(eng.handle);

    int64_t bounds_ret = 0;
    dong_result_t bounds_rc = dong_engine_call_tsfg(eng.handle, "triggerBoundsTrap", nullptr, 0, &bounds_ret);
    int32_t bounds_trap = dong_engine_get_last_tsfg_trap(eng.handle);
    if (bounds_rc == DONG_OK || bounds_trap != kTsfgTrapBounds) {
        reportResult(mode, "fuel_and_bounds_trap_distinction", false,
                     "expected TSFG_TRAP_BOUNDS (4), got rc=" + std::to_string((int)bounds_rc) +
                     " trap=" + std::to_string(bounds_trap));
        return;
    }

    int64_t rec2 = 0;
    dong_result_t rec2_rc = dong_engine_call_tsfg(eng.handle, "verifyPostTrapRecovery", nullptr, 0, &rec2);
    int32_t rec2_trap = dong_engine_get_last_tsfg_trap(eng.handle);
    dong_result_t tick_rc = dong_engine_tick(eng.handle);

    const bool ok = (fuel_trap == kTsfgTrapFuel &&
                     bounds_trap == kTsfgTrapBounds &&
                     fuel_trap != bounds_trap &&
                     rec1_rc == DONG_OK && rec1 == 1 && rec1_trap == kTsfgTrapNone &&
                     rec2_rc == DONG_OK && rec2 == 2 && rec2_trap == kTsfgTrapNone &&
                     tick_rc == DONG_OK);
    reportResult(mode, "fuel_and_bounds_trap_distinction", ok,
                 "fuelTrap=" + std::to_string(fuel_trap) +
                 " boundsTrap=" + std::to_string(bounds_trap) +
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

    int64_t rec1 = 0;
    dong_result_t rec1_rc = dong_engine_call_tsfg(eng.handle, "verifyPostExceptionRecovery", nullptr, 0, &rec1);
    int64_t rec2 = 0;
    dong_result_t rec2_rc = dong_engine_call_tsfg(eng.handle, "verifyPostExceptionRecovery", nullptr, 0, &rec2);
    dong_result_t tick_rc = dong_engine_tick(eng.handle);

    const bool ok = (rec1_rc == DONG_OK && rec1 == 1 && rec2_rc == DONG_OK && rec2 == 2 && tick_rc == DONG_OK);
    reportResult(mode, "exception_isolation_and_recovery", ok,
                 "exc_rc=" + std::to_string((int)exc_rc) +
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
