/**
 * Standalone C++20 Unit Test Suite for Dong tsfg Script Engine (VM .tbc & AOT .dll/.so).
 *
 * Links `dong.dll` directly via `include/dong.h` (no SDL / GPU window required).
 * Exit code: 0 on full pass across both VM and AOT modes, non-zero on any failure.
 */

#include <algorithm>
#include <atomic>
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
#include <tsfg_runtime.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <malloc.h>
#endif

namespace fs = std::filesystem;

namespace {

// Matches TsfgTrapCode in tsfg_runtime.h
constexpr int32_t kTsfgTrapNone             = 0;
constexpr int32_t kTsfgTrapFuel             = 1;
constexpr int32_t kTsfgTrapBounds           = 4;
constexpr int32_t kTsfgTrapCapabilityDenied = 17;

static int g_passed = 0;
static int g_failed = 0;
static int64_t g_vm_layout_text_probe = 0;
static int64_t g_vm_stateless_scratch_bytes = 0;
static int64_t g_vm_rpg_hud_bytes = 0;
static int64_t g_vm_devtools_sparkline_bytes = 0;
static bool g_has_vm_mixed_tier_probe = false;
static int64_t g_vm_mixed_tier_probe = 0;
static bool g_has_vm_det_math_bits = false;
static int64_t g_vm_det_math_bits = 0;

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

static bool readBinaryFileVec(const fs::path& p, std::vector<uint8_t>& out) {
    out.clear();
    std::ifstream in(p, std::ios::binary | std::ios::ate);
    if (!in.is_open()) return false;
    const std::streamsize sz = in.tellg();
    if (sz <= 0) return false;
    in.seekg(0, std::ios::beg);
    out.resize(static_cast<size_t>(sz));
    return static_cast<bool>(in.read(reinterpret_cast<char*>(out.data()), sz));
}

static bool readEd25519Pubkey32(const fs::path& p, uint8_t out_key[32]) {
    std::vector<uint8_t> raw;
    if (!readBinaryFileVec(p, raw)) return false;
    if (raw.size() == 32u) {
        std::memcpy(out_key, raw.data(), 32u);
        return true;
    }
    // Also tolerate 64-char ASCII hex (with optional trailing newline)
    std::string hex;
    hex.reserve(raw.size());
    for (uint8_t ch : raw) {
        if (ch != '\r' && ch != '\n' && ch != ' ' && ch != '\t') {
            hex.push_back(static_cast<char>(ch));
        }
    }
    if (hex.size() != 64u) return false;
    auto hexNib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
        if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
        return -1;
    };
    for (size_t i = 0; i < 32u; ++i) {
        const int hi = hexNib(hex[i * 2u]);
        const int lo = hexNib(hex[i * 2u + 1u]);
        if (hi < 0 || lo < 0) return false;
        out_key[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    return true;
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

// ---------------------------------------------------------------------------
// 15. ECP-0013/0014: Mixed-Tier `@interpreted` AOT<->VM Execution + 0-ULP Det Math
// ---------------------------------------------------------------------------
static void testEcpMixedTierAndDetMath(const char* mode, const fs::path& test_dir) {
    ScopedEngine eng;
    if (!createHeadlessEngine(test_dir, test_dir / "test_mixed_tier_tpak.html", eng)) {
        reportResult(mode, "ecp_mixed_tier_and_det_math", false, "engine init failed");
        return;
    }

    dong_script_arg_t x_arg{};
    x_arg.kind = DONG_SCRIPT_ARG_I32;
    x_arg.i32_val = 12;

    // First probe: formatMixedBanner(12, "ecp") -> "ecp:43#1" (len=8), gMixedCalls=1 -> 8113
    int64_t probe1 = 0;
    const dong_result_t p1_rc = dong_engine_call_tsfg(eng.handle, "computeMixedTierProbe", &x_arg, 1, &probe1);

    // Second probe: proves shared module globals persist across AOT<->VM -> "ecp:43#2" -> 8213
    int64_t probe2 = 0;
    const dong_result_t p2_rc = dong_engine_call_tsfg(eng.handle, "computeMixedTierProbe", &x_arg, 1, &probe2);

    // Direct call into exported `@interpreted` function (verifies direct AOT->VM export thunk)
    dong_script_arg_t banner_args[2]{};
    banner_args[0].kind = DONG_SCRIPT_ARG_I32;
    banner_args[0].i32_val = 7;
    banner_args[1].kind = DONG_SCRIPT_ARG_UTF8;
    banner_args[1].utf8_str = "ui";
    const dong_result_t direct_interp_rc = dong_engine_call_tsfg(
        eng.handle, "formatMixedBanner", banner_args, 2, nullptr);

    // Pure-software deterministic Math (sin, cos, atan2, pow, sqrt) exact IEEE-754 64-bit digest
    int64_t math_bits = 0;
    const dong_result_t math_rc = dong_engine_call_tsfg(
        eng.handle, "computeDeterministicMathBits", nullptr, 0, &math_bits);

    const dong_result_t tick_rc = dong_engine_tick(eng.handle);
    const int32_t last_trap = dong_engine_get_last_tsfg_trap(eng.handle);

    bool cross_mode_probe_ok = true;
    bool cross_mode_math_ok = true;
    if (std::strcmp(mode, "VM") == 0) {
        g_has_vm_mixed_tier_probe = (p1_rc == DONG_OK);
        g_vm_mixed_tier_probe = probe1;
        g_has_vm_det_math_bits = (math_rc == DONG_OK);
        g_vm_det_math_bits = math_bits;
    } else {
        if (g_has_vm_mixed_tier_probe) {
            cross_mode_probe_ok = (probe1 == g_vm_mixed_tier_probe);
        }
        if (g_has_vm_det_math_bits) {
            cross_mode_math_ok = (math_bits == g_vm_det_math_bits);
        }
    }

    const bool ok = (p1_rc == DONG_OK && probe1 == 8113 &&
                     p2_rc == DONG_OK && probe2 == 8213 &&
                     direct_interp_rc == DONG_OK &&
                     math_rc == DONG_OK && math_bits != 0 &&
                     cross_mode_probe_ok && cross_mode_math_ok &&
                     tick_rc == DONG_OK && last_trap == kTsfgTrapNone);
    char hex_buf[32];
    snprintf(hex_buf, sizeof(hex_buf), "0x%016llx", static_cast<unsigned long long>(math_bits));
    reportResult(mode, "ecp_mixed_tier_and_det_math", ok,
                 "probe1=" + std::to_string((long long)probe1) +
                 " probe2=" + std::to_string((long long)probe2) +
                 " detMath=" + std::string(hex_buf) +
                 " parity=" + std::to_string((cross_mode_probe_ok && cross_mode_math_ok) ? 1 : 0));
}

// ---------------------------------------------------------------------------
// 16. ECP-0013/0014: Signed `.tpak` Live-Patch Fail-Closed Verify, Mount & Rollback
// ---------------------------------------------------------------------------
static void testEcpSignedTpakLivePatchAndRollback(const char* mode, const fs::path& test_dir) {
    ScopedEngine eng;
    if (!createHeadlessEngine(test_dir, test_dir / "test_mixed_tier_tpak.html", eng)) {
        reportResult(mode, "ecp_signed_tpak_live_patch_and_rollback", false, "engine init failed");
        return;
    }

    std::vector<uint8_t> tpak_bytes;
    uint8_t pubkey32[32]{};
    const fs::path tpak_path = test_dir / "test_mixed_tier_tpak_v2.tpak";
    const fs::path pubkey_path = test_dir / "test_mixed_tier_tpak.pubkey";
    if (!readBinaryFileVec(tpak_path, tpak_bytes) || !readEd25519Pubkey32(pubkey_path, pubkey32)) {
        reportResult(mode, "ecp_signed_tpak_live_patch_and_rollback", false,
                     "missing .tpak/.pubkey fixture under " + test_dir.string());
        return;
    }

    dong_script_arg_t arg5{};
    arg5.kind = DONG_SCRIPT_ARG_I32;
    arg5.i32_val = 5;

    // 1. Base behavior: getPatchableBonus(5) == 5 * 10 + 1 == 51
    int64_t bonus_base = 0;
    const dong_result_t base_rc = dong_engine_call_tsfg(eng.handle, "getPatchableBonus", &arg5, 1, &bonus_base);

    // 2. Fail closed without pinned public key
    uint64_t no_key_epoch = 99u;
    const dong_result_t no_key_rc = dong_engine_mount_tsfg_tpak(
        eng.handle, tpak_bytes.data(), tpak_bytes.size(), &no_key_epoch);
    dong_tsfg_tpak_status_t st_no_key{};
    const dong_result_t st_nk_rc = dong_engine_get_tsfg_tpak_status(eng.handle, &st_no_key);
    int64_t bonus_after_nokey = 0;
    (void)dong_engine_call_tsfg(eng.handle, "getPatchableBonus", &arg5, 1, &bonus_after_nokey);
    const bool fail_closed_nokey =
        (no_key_rc != DONG_OK && st_nk_rc == DONG_OK &&
         st_no_key.has_public_key == 0u && st_no_key.has_active_tpak == 0u &&
         bonus_after_nokey == 51);

    // 3. Pin Ed25519 public key and verify 1-byte tampered `.tpak` fails closed
    const dong_result_t pin_rc = dong_engine_set_tsfg_tpak_public_key(eng.handle, pubkey32);
    std::vector<uint8_t> tampered = tpak_bytes;
    tampered[tampered.size() - 8u] ^= 0x01u;
    uint64_t tamper_epoch = 99u;
    const dong_result_t tamper_rc = dong_engine_mount_tsfg_tpak(
        eng.handle, tampered.data(), tampered.size(), &tamper_epoch);
    dong_tsfg_tpak_status_t st_tamper{};
    (void)dong_engine_get_tsfg_tpak_status(eng.handle, &st_tamper);
    int64_t bonus_after_tamper = 0;
    (void)dong_engine_call_tsfg(eng.handle, "getPatchableBonus", &arg5, 1, &bonus_after_tamper);
    const bool fail_closed_tamper =
        (pin_rc == DONG_OK && tamper_rc != DONG_OK &&
         st_tamper.has_public_key == 1u && st_tamper.has_active_tpak == 0u &&
         bonus_after_tamper == 51);

    // 4. Verify mismatched base_hash fails closed, then clear base_hash
    uint8_t wrong_hash[32];
    std::memset(wrong_hash, 0xAA, sizeof(wrong_hash));
    const dong_result_t pin_bh_rc = dong_engine_set_tsfg_tpak_base_hash(eng.handle, wrong_hash);
    dong_tsfg_tpak_status_t st_bh{};
    (void)dong_engine_get_tsfg_tpak_status(eng.handle, &st_bh);
    const dong_result_t wrong_bh_mount_rc = dong_engine_mount_tsfg_tpak(
        eng.handle, tpak_bytes.data(), tpak_bytes.size(), nullptr);
    const dong_result_t clr_bh_rc = dong_engine_set_tsfg_tpak_base_hash(eng.handle, nullptr);
    dong_tsfg_tpak_status_t st_bh_clr{};
    (void)dong_engine_get_tsfg_tpak_status(eng.handle, &st_bh_clr);
    const bool base_hash_guard_ok =
        (pin_bh_rc == DONG_OK && st_bh.has_base_hash == 1u &&
         wrong_bh_mount_rc != DONG_OK &&
         clr_bh_rc == DONG_OK && st_bh_clr.has_base_hash == 0u);

    // 5. Mount valid signed `.tpak` (epoch 1) and verify patched behavior (5 * 100 + 7 == 507)
    uint64_t mounted_epoch = 0u;
    const dong_result_t mount_rc = dong_engine_mount_tsfg_tpak(
        eng.handle, tpak_bytes.data(), tpak_bytes.size(), &mounted_epoch);
    dong_tsfg_tpak_status_t st_mounted{};
    const dong_result_t st_m_rc = dong_engine_get_tsfg_tpak_status(eng.handle, &st_mounted);
    int64_t bonus_v2 = 0;
    bool repeat_calls_ok = true;
    for (int i = 0; i < 10; ++i) {
        int64_t iter_bonus = 0;
        if (dong_engine_call_tsfg(eng.handle, "getPatchableBonus", &arg5, 1, &iter_bonus) != DONG_OK ||
            iter_bonus != 507) {
            repeat_calls_ok = false;
            bonus_v2 = iter_bonus;
            break;
        }
        bonus_v2 = iter_bonus;
    }

    // Exercise unpatched mixed-tier export + DOM flush + frame tick while `.tpak` is mounted:
    // must succeed cleanly with ZERO traps and ZERO crash-sentinel increments.
    dong_script_arg_t probe_arg{};
    probe_arg.kind = DONG_SCRIPT_ARG_I32;
    probe_arg.i32_val = 12;
    int64_t probe_while_patched = 0;
    const dong_result_t probe_patched_rc = dong_engine_call_tsfg(
        eng.handle, "computeMixedTierProbe", &probe_arg, 1, &probe_while_patched);
    const dong_result_t tick_patched_rc = dong_engine_tick(eng.handle);
    const int32_t trap_while_patched = dong_engine_get_last_tsfg_trap(eng.handle);
    dong_tsfg_tpak_status_t st_after_calls{};
    const dong_result_t st_ac_rc = dong_engine_get_tsfg_tpak_status(eng.handle, &st_after_calls);

    // Anti-downgrade: re-mounting epoch 1 while epoch 1 is active must reject
    const dong_result_t downgrade_rc = dong_engine_mount_tsfg_tpak(
        eng.handle, tpak_bytes.data(), tpak_bytes.size(), nullptr);

    const bool mount_ok =
        (mount_rc == DONG_OK && mounted_epoch == 1u &&
         st_m_rc == DONG_OK && st_mounted.has_active_tpak == 1u &&
         st_mounted.active_epoch == 1u && st_mounted.patched_fn_count == 1u &&
         repeat_calls_ok && bonus_v2 == 507 &&
         probe_patched_rc == DONG_OK && probe_while_patched == 8113 &&
         tick_patched_rc == DONG_OK &&
         trap_while_patched == kTsfgTrapNone &&
         st_ac_rc == DONG_OK && st_after_calls.consecutive_traps == 0u &&
         downgrade_rc != DONG_OK);

    // 6. Rollback to unpatched base and verify restoration (51)
    uint64_t rb_epoch = 99u;
    const dong_result_t rb_rc = dong_engine_rollback_tsfg_tpak(eng.handle, &rb_epoch);
    dong_tsfg_tpak_status_t st_rb{};
    const dong_result_t st_rb_rc = dong_engine_get_tsfg_tpak_status(eng.handle, &st_rb);
    int64_t bonus_restored = 0;
    const dong_result_t rb_call_rc = dong_engine_call_tsfg(eng.handle, "getPatchableBonus", &arg5, 1, &bonus_restored);

    const bool rollback_ok =
        (rb_rc == DONG_OK && rb_epoch == 0u &&
         st_rb_rc == DONG_OK && st_rb.has_active_tpak == 0u &&
         st_rb.active_epoch == 0u && st_rb.rollback_count >= 1u &&
         st_rb.consecutive_traps == 0u &&
         rb_call_rc == DONG_OK && bonus_restored == 51 &&
         dong_engine_get_last_tsfg_trap(eng.handle) == kTsfgTrapNone);

    // 7. File-based cold-mount via resource_root relative path + clean rollback
    uint64_t file_epoch = 0u;
    const dong_result_t file_mount_rc = dong_engine_mount_tsfg_tpak_file(
        eng.handle, "test_mixed_tier_tpak_v2.tpak", &file_epoch);
    int64_t bonus_file_v2 = 0;
    (void)dong_engine_call_tsfg(eng.handle, "getPatchableBonus", &arg5, 1, &bonus_file_v2);
    const dong_result_t file_rb_rc = dong_engine_rollback_tsfg_tpak(eng.handle, nullptr);
    int64_t bonus_file_restored = 0;
    (void)dong_engine_call_tsfg(eng.handle, "getPatchableBonus", &arg5, 1, &bonus_file_restored);
    const bool file_mount_ok =
        (file_mount_rc == DONG_OK && file_epoch == 1u && bonus_file_v2 == 507 &&
         file_rb_rc == DONG_OK && bonus_file_restored == 51 &&
         dong_engine_get_last_tsfg_trap(eng.handle) == kTsfgTrapNone);

    const bool ok = (base_rc == DONG_OK && bonus_base == 51 &&
                     fail_closed_nokey && fail_closed_tamper &&
                     base_hash_guard_ok && mount_ok && rollback_ok && file_mount_ok);
    reportResult(mode, "ecp_signed_tpak_live_patch_and_rollback", ok,
                 "base=" + std::to_string((long long)bonus_base) +
                 " v2=" + std::to_string((long long)bonus_v2) +
                 " restored=" + std::to_string((long long)bonus_restored) +
                 " patchedFns=" + std::to_string(st_mounted.patched_fn_count) +
                 " traps=" + std::to_string(st_after_calls.consecutive_traps) +
                 " rollbacks=" + std::to_string(st_rb.rollback_count));
}

// ---------------------------------------------------------------------------
// 17. ECP-0013/0014: Custom Host Allocator Delegation (Zero Leak) & Quiescent Hot-Reload
// ---------------------------------------------------------------------------
static void testEcpHostAllocatorAndQuiescentHotReload(const char* mode, const fs::path& test_dir) {
    struct CountingAllocator {
        std::atomic<uint64_t> alloc_calls{0};
        std::atomic<uint64_t> realloc_calls{0};
        std::atomic<uint64_t> free_calls{0};
        std::atomic<int64_t> live_bytes{0};

        static void* alignedAllocRaw(size_t size, size_t alignment) {
            const size_t eff_size = std::max<size_t>(size, 1u);
            size_t eff_align = sizeof(void*);
            while (eff_align < alignment) {
                eff_align <<= 1u;
            }
#if defined(_WIN32)
            return _aligned_malloc(eff_size, eff_align);
#else
            void* p = nullptr;
            if (posix_memalign(&p, eff_align, eff_size) != 0) {
                return nullptr;
            }
            return p;
#endif
        }

        static void alignedFreeRaw(void* ptr) {
            if (!ptr) return;
#if defined(_WIN32)
            _aligned_free(ptr);
#else
            std::free(ptr);
#endif
        }

        static void* allocCb(void* ud, size_t size, size_t alignment) {
            auto* self = static_cast<CountingAllocator*>(ud);
            void* p = alignedAllocRaw(size, alignment);
            if (!p) return nullptr;
            self->alloc_calls.fetch_add(1u, std::memory_order_acq_rel);
            self->live_bytes.fetch_add(static_cast<int64_t>(size), std::memory_order_acq_rel);
            return p;
        }

        static void* reallocCb(void* ud, void* ptr, size_t old_size, size_t new_size, size_t alignment) {
            auto* self = static_cast<CountingAllocator*>(ud);
            if (!ptr) {
                return allocCb(ud, new_size, alignment);
            }
            void* np = alignedAllocRaw(new_size, alignment);
            if (!np) return nullptr;
            const size_t copy_n = std::min(old_size, new_size);
            if (copy_n > 0u) {
                std::memcpy(np, ptr, copy_n);
            }
            alignedFreeRaw(ptr);
            self->realloc_calls.fetch_add(1u, std::memory_order_acq_rel);
            const int64_t delta = static_cast<int64_t>(new_size) - static_cast<int64_t>(old_size);
            self->live_bytes.fetch_add(delta, std::memory_order_acq_rel);
            return np;
        }

        static void freeCb(void* ud, void* ptr, size_t size, size_t /*alignment*/) {
            if (!ptr) return;
            auto* self = static_cast<CountingAllocator*>(ud);
            alignedFreeRaw(ptr);
            self->free_calls.fetch_add(1u, std::memory_order_acq_rel);
            self->live_bytes.fetch_sub(static_cast<int64_t>(size), std::memory_order_acq_rel);
        }
    };

    CountingAllocator tracker{};
    bool invalid_alloc_reject_ok = false;
    bool setup_and_run_ok = false;
    bool busy_reject_ok = false;
    bool hot_reload_idle_ok = false;

    const std::string html = readTextFile(test_dir / "test_mixed_tier_tpak.html");
    if (!html.empty()) {
        dong_engine_desc_t desc{};
        desc.api_version = DONG_API_VERSION;
        desc.plugin_api_version = DONG_PLUGIN_API_VERSION;
        desc.width = 800;
        desc.height = 600;

        ScopedEngine eng;
        if (dong_engine_create(&desc, &eng.handle) == DONG_OK && eng.handle != nullptr) {
            // Invalid allocator descriptors (missing alloc or free) must return DONG_ERR_INVALID_ARG
            dong_tsfg_allocator_t bad_no_alloc{};
            bad_no_alloc.free = &CountingAllocator::freeCb;
            bad_no_alloc.user_data = &tracker;
            dong_tsfg_allocator_t bad_no_free{};
            bad_no_free.alloc = &CountingAllocator::allocCb;
            bad_no_free.user_data = &tracker;
            const dong_result_t bad_alloc_rc = dong_engine_set_tsfg_allocator(eng.handle, &bad_no_alloc);
            const dong_result_t bad_free_rc = dong_engine_set_tsfg_allocator(eng.handle, &bad_no_free);
            invalid_alloc_reject_ok =
                (bad_alloc_rc == DONG_ERR_INVALID_ARG && bad_free_rc == DONG_ERR_INVALID_ARG);

            dong_tsfg_allocator_t alloc_desc{};
            alloc_desc.alloc = &CountingAllocator::allocCb;
            alloc_desc.realloc = &CountingAllocator::reallocCb;
            alloc_desc.free = &CountingAllocator::freeCb;
            alloc_desc.user_data = &tracker;

            // Install custom allocator BEFORE loading scripts
            const dong_result_t set_alloc_rc = dong_engine_set_tsfg_allocator(eng.handle, &alloc_desc);

            // Verify idle quiescent hot-reload queries before load
            const int pending_before = dong_engine_has_pending_tsfg_hot_reload(eng.handle);
            dong_tsfg_hot_reload_stats_t idle_stats{};
            const dong_result_t commit_idle_rc = dong_engine_commit_pending_tsfg_hot_reload(eng.handle, &idle_stats);
            const dong_result_t discard_idle_rc = dong_engine_discard_pending_tsfg_hot_reload(eng.handle);

            const dong_result_t root_rc = dong_engine_set_resource_root(eng.handle, test_dir.string().c_str());
            const dong_result_t load_rc = dong_engine_load_html(eng.handle, html.c_str());

            dong_script_arg_t arg5{};
            arg5.kind = DONG_SCRIPT_ARG_I32;
            arg5.i32_val = 5;
            int64_t bonus = 0;
            const dong_result_t call_rc = dong_engine_call_tsfg(eng.handle, "getPatchableBonus", &arg5, 1, &bonus);
            const dong_result_t tick1_rc = dong_engine_tick(eng.handle);
            const dong_result_t tick2_rc = dong_engine_tick(eng.handle);

            // Switching allocator AFTER scripts are loaded must fail cleanly (engine busy)
            const dong_result_t busy_rc = dong_engine_set_tsfg_allocator(eng.handle, nullptr);
            busy_reject_ok = (busy_rc != DONG_OK);

            // Verify clean post-tick quiescent hot-reload state
            const int pending_after = dong_engine_has_pending_tsfg_hot_reload(eng.handle);
            dong_tsfg_hot_reload_stats_t post_stats{};
            const dong_result_t commit_post_rc = dong_engine_commit_pending_tsfg_hot_reload(eng.handle, &post_stats);
            const dong_result_t discard_post_rc = dong_engine_discard_pending_tsfg_hot_reload(eng.handle);

            setup_and_run_ok = (set_alloc_rc == DONG_OK && root_rc == DONG_OK && load_rc == DONG_OK &&
                                call_rc == DONG_OK && bonus == 51 &&
                                tick1_rc == DONG_OK && tick2_rc == DONG_OK);
            hot_reload_idle_ok = (pending_before == 0 && commit_idle_rc == DONG_OK &&
                                  idle_stats.batch_id == 0u && idle_stats.functions_swapped == 0u &&
                                  idle_stats.modules_committed == 0u && discard_idle_rc == DONG_OK &&
                                  pending_after == 0 && commit_post_rc == DONG_OK &&
                                  post_stats.batch_id == 0u && discard_post_rc == DONG_OK);
        }
        // ScopedEngine destroyed here: all custom-allocated tsfg memory must be released cleanly!
    }

    const uint64_t allocs = tracker.alloc_calls.load(std::memory_order_acquire);
    const uint64_t frees = tracker.free_calls.load(std::memory_order_acquire);
    const uint64_t reallocs = tracker.realloc_calls.load(std::memory_order_acquire);
    const int64_t live = tracker.live_bytes.load(std::memory_order_acquire);
    const bool zero_leak_ok = (allocs > 0u && frees > 0u && allocs == frees && live == 0);

    const bool ok = (invalid_alloc_reject_ok && setup_and_run_ok && busy_reject_ok &&
                     hot_reload_idle_ok && zero_leak_ok);
    reportResult(mode, "ecp_host_allocator_and_quiescent_hot_reload", ok,
                 "allocs=" + std::to_string((unsigned long long)allocs) +
                 " frees=" + std::to_string((unsigned long long)frees) +
                 " reallocs=" + std::to_string((unsigned long long)reallocs) +
                 " liveBytes=" + std::to_string((long long)live) +
                 " invalidReject=" + std::to_string(invalid_alloc_reject_ok ? 1 : 0) +
                 " busyReject=" + std::to_string(busy_reject_ok ? 1 : 0));
}

// ---------------------------------------------------------------------------
// 18. Trap 17 (TSFG_TRAP_CAPABILITY_DENIED) & Dynamic-AOT Rejection Recovery
// ---------------------------------------------------------------------------
static void testCapabilityDeniedTrapAndDynamicAotCheck(const char* mode, const fs::path& test_dir) {
    const uint32_t dyn_allowed = tsfg_runtime_dynamic_native_code_allowed();
#if defined(__wasm__) || (defined(__APPLE__) && defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE)
    const uint32_t expected_dyn_allowed = 0u;
#else
    const uint32_t expected_dyn_allowed = 1u;
#endif
    const char* trap17_name = tsfg_trap_code_name(kTsfgTrapCapabilityDenied);
    const bool name_ok = (trap17_name != nullptr && std::strcmp(trap17_name, "r01-t-capability-denied") == 0);
    const bool cap_query_ok = (dyn_allowed == expected_dyn_allowed);

    // Verify raw tsfg_runtime trap 17 recording + tsfg_rt_clear_trap_if_idle cleanup.
    bool raw_trap17_ok = false;
    TsfgEngineHandle raw_eng = tsfg_engine_create(4u * 1024u * 1024u, 256u * 1024u, 1u);
    if (raw_eng) {
        tsfg_rt_clear_trap_if_idle(raw_eng);
        tsfg_rt_set_trap(raw_eng, TSFG_TRAP_CAPABILITY_DENIED);
        const int32_t armed = tsfg_rt_get_trap(raw_eng);
        TsfgTrapInfo raw_info{};
        const int32_t got_info = tsfg_engine_get_last_trap_info(raw_eng, &raw_info);
        tsfg_rt_clear_trap_if_idle(raw_eng);
        const int32_t after_clear = tsfg_rt_get_trap(raw_eng);
        tsfg_engine_destroy(raw_eng);
        raw_trap17_ok = (armed == kTsfgTrapCapabilityDenied &&
                         got_info != 0 &&
                         raw_info.trap_code == kTsfgTrapCapabilityDenied &&
                         raw_info.trap_name != nullptr &&
                         std::strcmp(raw_info.trap_name, "r01-t-capability-denied") == 0 &&
                         after_clear == kTsfgTrapNone);
    }

    // Verify dong_engine dynamic-AOT rejection/failure leaves engine healthy & recoverable.
    ScopedEngine eng;
    if (!createHeadlessEngine(test_dir, test_dir / "test_fuel_trap.html", eng)) {
        reportResult(mode, "capability_denied_trap17_and_dynamic_aot_recovery", false, "engine init failed");
        return;
    }

    const dong_result_t bad_load_rc =
        dong_engine_load_tsfg_module(eng.handle, "/nonexistent/capability_denied_probe.so");
    const int32_t load_trap = dong_engine_get_last_tsfg_trap(eng.handle);
    dong_tsfg_trap_info_t load_info{};
    const int has_load_info = dong_engine_get_last_tsfg_trap_info(eng.handle, &load_info);
    const std::string load_err = queryLastTsfgError(eng.handle);

    bool diag_ok = (bad_load_rc != DONG_OK && !load_err.empty());
    if (dyn_allowed == 0u) {
        diag_ok = diag_ok &&
                  load_trap == kTsfgTrapCapabilityDenied &&
                  has_load_info == 1 &&
                  load_info.trap_code == kTsfgTrapCapabilityDenied &&
                  std::strcmp(load_info.trap_name, "r01-t-capability-denied") == 0 &&
                  std::strcmp(load_info.function_name, "tsfg_engine_load_hot_library") == 0 &&
                  load_err == std::string(load_info.message);
    }

    int64_t rec = 0;
    const dong_result_t rec_rc =
        dong_engine_call_tsfg(eng.handle, "verifyPostTrapRecovery", nullptr, 0, &rec);
    const int32_t trap_after_rec = dong_engine_get_last_tsfg_trap(eng.handle);
    const dong_result_t tick_rc = dong_engine_tick(eng.handle);
    const bool recovery_ok = (rec_rc == DONG_OK && rec == 1 &&
                              trap_after_rec == kTsfgTrapNone && tick_rc == DONG_OK);

    const bool ok = (name_ok && cap_query_ok && raw_trap17_ok && diag_ok && recovery_ok);
    reportResult(mode, "capability_denied_trap17_and_dynamic_aot_recovery", ok,
                 "dynAllowed=" + std::to_string(dyn_allowed) +
                 " rawTrap17=" + std::to_string(raw_trap17_ok ? 1 : 0) +
                 " loadTrap=" + std::to_string(load_trap) +
                 " err='" + load_err + "'" +
                 " rec=" + std::to_string((long long)rec));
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
    testEcpMixedTierAndDetMath(mode_label, test_dir);
    testEcpSignedTpakLivePatchAndRollback(mode_label, test_dir);
    testEcpHostAllocatorAndQuiescentHotReload(mode_label, test_dir);
    testCapabilityDeniedTrapAndDynamicAotCheck(mode_label, test_dir);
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
