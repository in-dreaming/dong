/**
 * Standalone C++20 Unit Test Suite for Dong v2 tsfg Script Engine (VM .tbc & AOT .dll/.so).
 *
 * Uses pure Dong v2 C APIs (`dong_view_v2.h`, `dong_script_v2.h`, `dong_tsfg_abi.h`)
 * with zero GPU window or legacy v1 dependencies.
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

#include "dong_script_v2.h"
#include "dong_tsfg_abi.h"
#include "dong_view_v2.h"
#include "tsfg_runtime.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <malloc.h>
#endif

namespace fs = std::filesystem;

namespace {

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

static DongStringView toSv(const std::string& s) noexcept {
    return DongStringView{s.data(), s.size()};
}

static std::string queryLastTsfgError(const DongScriptEngineV2* eng) {
    size_t len = 0;
    if (dong_script_v2_get_last_error(eng, nullptr, 0, &len) != DONG_RESULT_OK || len == 0) {
        return {};
    }
    std::string buf(len, '\0');
    size_t out_len = 0;
    if (dong_script_v2_get_last_error(eng, buf.data(), buf.size() + 1, &out_len) != DONG_RESULT_OK) {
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

struct ScopedEngine {
    DongView* view = nullptr;
    DongScriptEngineV2* script = nullptr;

    ~ScopedEngine() {
        if (script) {
            dong_script_v2_destroy(script);
            script = nullptr;
        }
        if (view) {
            dong_view_v2_destroy(view);
            view = nullptr;
        }
    }
    ScopedEngine() = default;
    ScopedEngine(const ScopedEngine&) = delete;
    ScopedEngine& operator=(const ScopedEngine&) = delete;

    DongResult tick(float dt_ms = 16.0f) {
        DongResult rc = dong_script_v2_tick_view(script, view, dt_ms);
        if (rc != DONG_RESULT_OK) return rc;
        return dong_view_v2_layout(view);
    }
};

static bool verifyLoadedTiers(const char* mode, const DongScriptEngineV2* script, std::string& out_detail) {
    const uint32_t count = dong_script_v2_get_module_count(script);
    if (count == 0u) {
        out_detail = "no modules loaded";
        return false;
    }
    const DongScriptTierV2 expected =
        (std::strcmp(mode, "AOT") == 0) ? DONG_SCRIPT_TIER_AOT_DYNAMIC : DONG_SCRIPT_TIER_VM;
    for (uint32_t i = 0u; i < count; ++i) {
        const DongScriptTierV2 actual = dong_script_v2_get_loaded_tier(script, i);
        if (actual != expected) {
            out_detail = "module[" + std::to_string(i) + "] tier=" + std::to_string(static_cast<int>(actual)) +
                         " expected=" + std::to_string(static_cast<int>(expected));
            return false;
        }
    }
    return true;
}

static bool createHeadlessEngine(const fs::path& resource_root,
                                 const fs::path& html_path,
                                 ScopedEngine& out,
                                 uint32_t width = 800,
                                 uint32_t height = 600,
                                 const char* expected_mode = nullptr) {
    const std::string html = readTextFile(html_path);
    if (html.empty()) {
        std::fprintf(stderr, "  [FAIL] Cannot read HTML file: %s\n", html_path.string().c_str());
        return false;
    }

    out.view = dong_view_v2_create(width, height);
    if (!out.view) {
        std::fprintf(stderr, "  [FAIL] dong_view_v2_create failed\n");
        return false;
    }
    const std::string root_str = resource_root.string();
    if (dong_view_v2_set_resource_root(out.view, toSv(root_str)) != DONG_RESULT_OK) {
        std::fprintf(stderr, "  [FAIL] dong_view_v2_set_resource_root failed\n");
        return false;
    }
    if (dong_view_v2_load_html(out.view, toSv(html)) != DONG_RESULT_OK) {
        std::fprintf(stderr, "  [FAIL] dong_view_v2_load_html failed for %s\n", html_path.string().c_str());
        return false;
    }
    out.script = dong_script_v2_create(out.view, "main");
    if (!out.script) {
        std::fprintf(stderr, "  [FAIL] dong_script_v2_create failed\n");
        return false;
    }
    if (dong_script_v2_load_scripts_from_view(out.script, out.view) != DONG_RESULT_OK) {
        std::fprintf(stderr, "  [FAIL] dong_script_v2_load_scripts_from_view failed for %s (%s)\n",
                     html_path.string().c_str(), queryLastTsfgError(out.script).c_str());
        return false;
    }
    if (expected_mode != nullptr) {
        std::string tier_err;
        if (!verifyLoadedTiers(expected_mode, out.script, tier_err)) {
            std::fprintf(stderr, "  [FAIL] [%s] Hard tier check failed for %s: %s\n",
                         expected_mode, html_path.string().c_str(), tier_err.c_str());
            return false;
        }
    }
    return true;
}

static bool reportResult(const char* mode, const char* name, bool ok, const std::string& detail = {}) {
    if (ok) {
        ++g_passed;
        std::printf("[PASS] [%s] %s%s%s\n", mode, name, detail.empty() ? "" : " - ", detail.c_str());
    } else {
        ++g_failed;
        std::fprintf(stderr, "[FAIL] [%s] %s%s%s\n", mode, name, detail.empty() ? "" : " - ", detail.c_str());
    }
    return ok;
}

static DongScriptArgV2 argI32(int32_t v) noexcept {
    DongScriptArgV2 a{};
    a.type = DONG_SCRIPT_ARG_I32;
    a.value.i32 = v;
    return a;
}

static DongScriptArgV2 argI64(int64_t v) noexcept {
    DongScriptArgV2 a{};
    a.type = DONG_SCRIPT_ARG_I64;
    a.value.i64 = v;
    return a;
}

static DongScriptArgV2 argF64(double v) noexcept {
    DongScriptArgV2 a{};
    a.type = DONG_SCRIPT_ARG_F64;
    a.value.f64 = v;
    return a;
}

static DongScriptArgV2 argBool(bool v) noexcept {
    DongScriptArgV2 a{};
    a.type = DONG_SCRIPT_ARG_BOOL;
    a.value.boolean = v ? 1 : 0;
    return a;
}

static DongScriptArgV2 argStr(const char* s) noexcept {
    DongScriptArgV2 a{};
    a.type = DONG_SCRIPT_ARG_STRING;
    a.value.str = s;
    return a;
}

// ---------------------------------------------------------------------------
// 1. Exact Trap Distinction (TSFG_TRAP_FUEL vs TSFG_TRAP_BOUNDS) + Recovery
// ---------------------------------------------------------------------------
static void testFuelAndBoundsTraps(const char* mode, const fs::path& test_dir) {
    ScopedEngine eng;
    if (!createHeadlessEngine(test_dir, test_dir / "test_fuel_trap.html", eng, 800, 600, mode)) {
        reportResult(mode, "fuel_and_bounds_trap_distinction", false, "engine init failed");
        return;
    }

    int64_t fuel_ret = 0;
    DongResult fuel_rc = dong_script_v2_call(eng.script, "triggerInfiniteLoop", nullptr, 0, &fuel_ret);
    int32_t fuel_trap = dong_script_v2_get_last_trap(eng.script);
    DongTsfgTrapInfoV2 fuel_info{};
    DongBool fuel_has_info = dong_script_v2_get_last_trap_info(eng.script, &fuel_info);
    std::string fuel_err = queryLastTsfgError(eng.script);
    if (fuel_rc == DONG_RESULT_OK || fuel_trap != kTsfgTrapFuel ||
        fuel_has_info != DONG_TRUE || fuel_info.trap_code != kTsfgTrapFuel ||
        fuel_info.trap_name[0] == '\0' || fuel_err.empty()) {
        reportResult(mode, "fuel_and_bounds_trap_distinction", false,
                     "expected TSFG_TRAP_FUEL (1), got rc=" + std::to_string((int)fuel_rc) +
                     " trap=" + std::to_string(fuel_trap));
        return;
    }
    const bool fuel_loc_ok =
        (fuel_info.function_name[0] != '\0' && fuel_info.line > 0u && fuel_info.column > 0u);

    int64_t rec1 = 0;
    DongResult rec1_rc = dong_script_v2_call(eng.script, "verifyPostTrapRecovery", nullptr, 0, &rec1);
    int32_t rec1_trap = dong_script_v2_get_last_trap(eng.script);
    DongTsfgTrapInfoV2 rec1_info{};
    DongBool rec1_has_info = dong_script_v2_get_last_trap_info(eng.script, &rec1_info);

    int64_t bounds_ret = 0;
    DongResult bounds_rc = dong_script_v2_call(eng.script, "triggerBoundsTrap", nullptr, 0, &bounds_ret);
    int32_t bounds_trap = dong_script_v2_get_last_trap(eng.script);
    DongTsfgTrapInfoV2 bounds_info{};
    DongBool bounds_has_info = dong_script_v2_get_last_trap_info(eng.script, &bounds_info);
    std::string bounds_err = queryLastTsfgError(eng.script);
    if (bounds_rc == DONG_RESULT_OK || bounds_trap != kTsfgTrapBounds ||
        bounds_has_info != DONG_TRUE || bounds_info.trap_code != kTsfgTrapBounds ||
        bounds_info.trap_name[0] == '\0' || bounds_err.empty()) {
        reportResult(mode, "fuel_and_bounds_trap_distinction", false,
                     "expected TSFG_TRAP_BOUNDS (4), got rc=" + std::to_string((int)bounds_rc) +
                     " trap=" + std::to_string(bounds_trap));
        return;
    }
    const bool bounds_loc_ok =
        (bounds_info.function_name[0] != '\0' && bounds_info.line > 0u && bounds_info.column > 0u);

    int64_t rec2 = 0;
    DongResult rec2_rc = dong_script_v2_call(eng.script, "verifyPostTrapRecovery", nullptr, 0, &rec2);
    int32_t rec2_trap = dong_script_v2_get_last_trap(eng.script);
    DongTsfgTrapInfoV2 rec2_info{};
    DongBool rec2_has_info = dong_script_v2_get_last_trap_info(eng.script, &rec2_info);
    DongResult tick_rc = eng.tick();

    const bool ok = (fuel_trap == kTsfgTrapFuel &&
                     bounds_trap == kTsfgTrapBounds &&
                     fuel_trap != bounds_trap &&
                     fuel_loc_ok && bounds_loc_ok &&
                     rec1_rc == DONG_RESULT_OK && rec1 == 1 && rec1_trap == kTsfgTrapNone && rec1_has_info == DONG_FALSE &&
                     rec2_rc == DONG_RESULT_OK && rec2 == 2 && rec2_trap == kTsfgTrapNone && rec2_has_info == DONG_FALSE &&
                     tick_rc == DONG_RESULT_OK);
    reportResult(mode, "fuel_and_bounds_trap_distinction", ok,
                 "fuelTrap=" + std::string(fuel_info.trap_name) +
                 "(fn=" + std::string(fuel_info.function_name) +
                 ",loc=" + std::to_string(fuel_info.line) + ":" + std::to_string(fuel_info.column) + ")" +
                 " boundsTrap=" + std::string(bounds_info.trap_name) +
                 " rec1=" + std::to_string((long long)rec1) +
                 " rec2=" + std::to_string((long long)rec2));
}

// ---------------------------------------------------------------------------
// 2. Uncaught managed exception isolation + post-exception recovery
// ---------------------------------------------------------------------------
static void testExceptionIsolation(const char* mode, const fs::path& test_dir) {
    ScopedEngine eng;
    if (!createHeadlessEngine(test_dir, test_dir / "test_exception_isolation.html", eng, 800, 600, mode)) {
        reportResult(mode, "exception_isolation_and_recovery", false, "engine init failed");
        return;
    }

    int64_t exc_ret = 0;
    DongResult exc_rc = dong_script_v2_call(eng.script, "throwUncaught", nullptr, 0, &exc_ret);
    if (exc_rc == DONG_RESULT_OK) {
        reportResult(mode, "exception_isolation_and_recovery", false, "expected uncaught exception error");
        return;
    }
    const std::string formatted_exc = queryLastTsfgError(eng.script);
    const bool exc_msg_ok = (formatted_exc.find("intentional uncaught managed exception from tsfg") != std::string::npos);

    int64_t rec1 = 0;
    DongResult rec1_rc = dong_script_v2_call(eng.script, "verifyPostExceptionRecovery", nullptr, 0, &rec1);
    const std::string after_rec_err = queryLastTsfgError(eng.script);
    int64_t rec2 = 0;
    DongResult rec2_rc = dong_script_v2_call(eng.script, "verifyPostExceptionRecovery", nullptr, 0, &rec2);
    DongResult tick_rc = eng.tick();

    const bool ok = (exc_msg_ok && after_rec_err.empty() &&
                     rec1_rc == DONG_RESULT_OK && rec1 == 1 &&
                     rec2_rc == DONG_RESULT_OK && rec2 == 2 &&
                     tick_rc == DONG_RESULT_OK);
    reportResult(mode, "exception_isolation_and_recovery", ok,
                 "excMsg=\"" + formatted_exc + "\" rec1=" + std::to_string((long long)rec1) +
                 " rec2=" + std::to_string((long long)rec2));
}

// ---------------------------------------------------------------------------
// 3. 1,000-frame Zero-Copy ScratchSpan<u8> Direct Draw (gcAllocDelta == 0)
// ---------------------------------------------------------------------------
static void testZeroGcDirectDraw(const char* mode, const fs::path& test_dir) {
    ScopedEngine eng;
    if (!createHeadlessEngine(test_dir, test_dir / "test_zero_gc_direct_draw.html", eng, 800, 600, mode)) {
        reportResult(mode, "zero_gc_direct_draw_1000_frames", false, "engine init failed");
        return;
    }

    (void)eng.tick();
    (void)eng.tick();
    {
        DongScriptArgV2 warm_arg = argI32(1);
        int64_t warm_bytes = 0;
        if (dong_script_v2_call(eng.script, "runZeroGcFrames", &warm_arg, 1, &warm_bytes) != DONG_RESULT_OK || warm_bytes <= 0) {
            reportResult(mode, "zero_gc_direct_draw_1000_frames", false, "warmup failed");
            return;
        }
    }

    const uint64_t gc_before_batch = dong_script_v2_get_gc_alloc_count(eng.script);
    DongScriptArgV2 count_arg = argI32(10);
    int64_t total_bytes = 0;
    bool batch_ok = true;
    for (int b = 0; b < 100; ++b) {
        int64_t batch_bytes = 0;
        if (dong_script_v2_call(eng.script, "runZeroGcFrames", &count_arg, 1, &batch_bytes) != DONG_RESULT_OK ||
            batch_bytes <= 0) {
            batch_ok = false;
            break;
        }
        total_bytes += batch_bytes;
    }
    const uint64_t batch_gc_delta = dong_script_v2_get_gc_alloc_count(eng.script) - gc_before_batch;

    const uint64_t gc_before_ticks = dong_script_v2_get_gc_alloc_count(eng.script);
    bool ticks_ok = true;
    for (int i = 0; i < 1000; ++i) {
        if (dong_script_v2_tick_view(eng.script, eng.view, 16.0f) != DONG_RESULT_OK) {
            ticks_ok = false;
            break;
        }
    }
    const uint64_t ticks_gc_delta = dong_script_v2_get_gc_alloc_count(eng.script) - gc_before_ticks;

    const bool ok = (batch_ok && total_bytes > 400000 && batch_gc_delta == 0 &&
                     ticks_ok && ticks_gc_delta == 0);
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
    if (!createHeadlessEngine(test_dir, test_dir / "test_reentrant_unicode.html", eng, 800, 600, mode)) {
        reportResult(mode, "reentrant_click_and_unicode_utf8", false, "engine init failed");
        return;
    }

    int64_t trig_ret = 0;
    DongResult trig_rc = dong_script_v2_call(eng.script, "triggerReentrantClick", nullptr, 0, &trig_ret);

    int64_t reent_res = 0;
    DongResult reent_rc = dong_script_v2_call(eng.script, "getReentrantResult", nullptr, 0, &reent_res);

    DongResult tick_rc = eng.tick();

    int64_t uni_mask = 0;
    DongResult uni_rc = dong_script_v2_call(eng.script, "verifyUnicodeAndParity", nullptr, 0, &uni_mask);

    const bool ok = (trig_rc == DONG_RESULT_OK &&
                     reent_rc == DONG_RESULT_OK && reent_res == 1 &&
                     tick_rc == DONG_RESULT_OK &&
                     uni_rc == DONG_RESULT_OK && uni_mask == 15);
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

    DongView* v_main = dong_view_v2_create(400, 300);
    DongView* v_disp = dong_view_v2_create(400, 300);
    if (!v_main || !v_disp) {
        if (v_disp) dong_view_v2_destroy(v_disp);
        if (v_main) dong_view_v2_destroy(v_main);
        reportResult(mode, "null_args_and_multiview_onframe", false, "view create failed");
        return;
    }

    const std::string root_str = test_dir.string();
    (void)dong_view_v2_set_resource_root(v_main, toSv(root_str));
    (void)dong_view_v2_set_resource_root(v_disp, toSv(root_str));
    (void)dong_view_v2_load_html(v_disp, toSv(display_html));
    (void)dong_view_v2_load_html(v_main, toSv(primary_html));

    DongScriptEngineV2* script = dong_script_v2_create(v_main, "main");
    uint32_t disp_vid = 0;
    const DongResult att_rc = dong_script_v2_attach_view(script, v_disp, "display", &disp_vid);
    const DongResult load_rc = dong_script_v2_load_scripts_from_view(script, v_main);
    std::string tier_err;
    const bool tier_ok = (load_rc == DONG_RESULT_OK) && verifyLoadedTiers(mode, script, tier_err);

    int64_t null_res = 0;
    DongResult null_rc = dong_script_v2_call(script, "broadcastMessage", nullptr, 2, &null_res);

    DongScriptArgV2 seq_arg = argI32(7);
    int64_t msg_count1 = 0;
    DongResult bc1_rc = dong_script_v2_call(script, "broadcastMessage", &seq_arg, 1, &msg_count1);
    seq_arg = argI32(8);
    int64_t msg_count2 = 0;
    DongResult bc2_rc = dong_script_v2_call(script, "broadcastMessage", &seq_arg, 1, &msg_count2);

    for (int i = 0; i < 3; ++i) (void)dong_script_v2_tick_view(script, v_main, 16.0f);
    for (int i = 0; i < 2; ++i) (void)dong_script_v2_tick_view(script, v_disp, 16.0f);

    int64_t fc1 = 0;
    DongResult fc1_rc = dong_script_v2_call(script, "getFrameCounts", nullptr, 0, &fc1);

    for (int i = 0; i < 4; ++i) (void)dong_script_v2_tick_view(script, v_disp, 16.0f);

    int64_t fc2 = 0;
    DongResult fc2_rc = dong_script_v2_call(script, "getFrameCounts", nullptr, 0, &fc2);

    dong_script_v2_destroy(script);
    dong_view_v2_destroy(v_disp);
    dong_view_v2_destroy(v_main);

    const bool ok = (att_rc == DONG_RESULT_OK && disp_vid != 0u &&
                     load_rc == DONG_RESULT_OK && tier_ok &&
                     null_rc == DONG_RESULT_ERR_INVALID_ARG &&
                     bc1_rc == DONG_RESULT_OK && msg_count1 == 1 &&
                     bc2_rc == DONG_RESULT_OK && msg_count2 == 2 &&
                     fc1_rc == DONG_RESULT_OK && fc1 == 3002 &&
                     fc2_rc == DONG_RESULT_OK && fc2 == 3006);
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
    if (!createHeadlessEngine(test_dir, test_dir / "test_reentrant_unicode.html", eng, 800, 600, mode)) {
        reportResult(mode, "propagation_and_subtree_teardown", false, "engine init failed");
        return;
    }

    int64_t sp_trig = 0;
    DongResult sp_trig_rc = dong_script_v2_call(eng.script, "triggerStopPropagation", nullptr, 0, &sp_trig);

    int64_t sp_res = 0;
    DongResult sp_res_rc = dong_script_v2_call(eng.script, "getStopPropagationResult", nullptr, 0, &sp_res);

    int64_t sub_res = 0;
    DongResult sub_rc = dong_script_v2_call(eng.script, "testSubtreeRemoval", nullptr, 0, &sub_res);

    DongResult tick_rc = eng.tick();

    const bool ok = (sp_trig_rc == DONG_RESULT_OK &&
                     sp_res_rc == DONG_RESULT_OK && sp_res == 1 &&
                     sub_rc == DONG_RESULT_OK && sub_res == 1 &&
                     tick_rc == DONG_RESULT_OK);
    reportResult(mode, "propagation_and_subtree_teardown", ok,
                 "stopProp=" + std::to_string((long long)sp_res) +
                 " subtree=" + std::to_string((long long)sub_res));
}

// ---------------------------------------------------------------------------
// 7. RC2 VM === AOT Parity: querySelector, getMetric, measureText,
//    computedStyle, cloneNode, and Multi-Arg (i32, i64, f64, bool, utf8)
// ---------------------------------------------------------------------------
static void testRc2DomMetricsAndMultiArg(const char* mode, const fs::path& test_dir) {
    ScopedEngine eng;
    if (!createHeadlessEngine(test_dir, test_dir / "test_dom_mutation.html", eng, 800, 600, mode)) {
        reportResult(mode, "rc2_dom_metrics_and_multi_arg", false, "engine init failed");
        return;
    }

    DongResult tick_rc = eng.tick();

    int64_t parity_mask = 0;
    DongResult parity_rc = dong_script_v2_call(eng.script, "verifyRc2DomParity", nullptr, 0, &parity_mask);

    int64_t probe_val = 0;
    DongResult probe_rc = dong_script_v2_call(eng.script, "probeRc2LayoutAndText", nullptr, 0, &probe_val);

    bool cross_mode_match = true;
    if (std::strcmp(mode, "VM") == 0) {
        g_vm_layout_text_probe = probe_val;
    } else if (g_vm_layout_text_probe > 0) {
        cross_mode_match = (probe_val == g_vm_layout_text_probe);
    }

    DongScriptArgV2 margs[5] = {
        argI32(-7),
        argI64(1000),
        argF64(12.5),
        argBool(true),
        argStr("\xE4\xBD\xA0\xE5\xA5\xBD\xF0\x9F\x9A\x80" "Dong"),
    };
    int64_t multi_res = 0;
    DongResult multi_rc = dong_script_v2_call(eng.script, "verifyMultiArgCall", margs, 5, &multi_res);

    const bool ok = (tick_rc == DONG_RESULT_OK &&
                     parity_rc == DONG_RESULT_OK && parity_mask == 63 &&
                     probe_rc == DONG_RESULT_OK && probe_val > 0 && cross_mode_match &&
                     multi_rc == DONG_RESULT_OK && multi_res == 1126);
    reportResult(mode, "rc2_dom_metrics_and_multi_arg", ok,
                 "mask=" + std::to_string((long long)parity_mask) + "/63" +
                 " layoutTextProbe=" + std::to_string((long long)probe_val) +
                 " multiArg=" + std::to_string((long long)multi_res) + "/1126");
}

// ---------------------------------------------------------------------------
// 8. DONG_PROFILER=1 Chrome Trace JSON Export
// ---------------------------------------------------------------------------
static void testProfilerChromeTraceExport(const char* mode, const fs::path& test_dir) {
    const std::string prev_prof = getEnvVar("DONG_PROFILER");
    setEnvVar("DONG_PROFILER", "1");

    bool ok = false;
    std::string detail;
    {
        ScopedEngine eng;
        if (!createHeadlessEngine(test_dir, test_dir / "test_dom_mutation.html", eng, 800, 600, mode)) {
            detail = "engine init failed";
        } else {
            (void)eng.tick();
            int64_t mask = 0;
            (void)dong_script_v2_call(eng.script, "verifyRc2DomParity", nullptr, 0, &mask);

            size_t json_len = 0;
            DongResult sz_rc = dong_script_v2_export_profile_json(eng.script, nullptr, 0, &json_len);
            if (sz_rc != DONG_RESULT_OK || json_len < 2) {
                detail = "size query failed rc=" + std::to_string((int)sz_rc) +
                         " len=" + std::to_string((unsigned long long)json_len);
            } else {
                std::string json(json_len, '\0');
                size_t out_len = 0;
                DongResult rd_rc = dong_script_v2_export_profile_json(
                    eng.script, json.data(), json.size() + 1, &out_len);
                const bool valid_shape =
                    !json.empty() &&
                    ((json.front() == '{' && json.back() == '}') ||
                     (json.front() == '[' && json.back() == ']'));
                const bool has_trace_content =
                    (json.find("traceEvents") != std::string::npos ||
                     json.find("\"ph\"") != std::string::npos);
                ok = (rd_rc == DONG_RESULT_OK && out_len == json_len && valid_shape && has_trace_content);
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
// ---------------------------------------------------------------------------
static void testRc3ScratchWriteAndReset(const char* mode, const fs::path& test_dir) {
    ScopedEngine eng;
    if (!createHeadlessEngine(test_dir, test_dir / "test_zero_gc_direct_draw.html", eng, 800, 600, mode)) {
        reportResult(mode, "rc3_scratch_write_and_reset_1000_frames", false, "engine init failed");
        return;
    }

    (void)eng.tick();
    {
        DongScriptArgV2 warm_arg = argI32(1);
        int64_t warm_bytes = 0;
        if (dong_script_v2_call(eng.script, "runScratchWriteAndResetFrames", &warm_arg, 1, &warm_bytes) != DONG_RESULT_OK ||
            warm_bytes <= 0) {
            reportResult(mode, "rc3_scratch_write_and_reset_1000_frames", false, "warmup failed");
            return;
        }
    }

    const uint64_t gc_before = dong_script_v2_get_gc_alloc_count(eng.script);
    DongScriptArgV2 count_arg = argI32(10);
    int64_t total_bytes = 0;
    bool batch_ok = true;
    for (int b = 0; b < 100; ++b) {
        int64_t batch_bytes = 0;
        if (dong_script_v2_call(eng.script, "runScratchWriteAndResetFrames", &count_arg, 1, &batch_bytes) != DONG_RESULT_OK ||
            batch_bytes <= 0) {
            batch_ok = false;
            break;
        }
        total_bytes += batch_bytes;
    }
    const uint64_t gc_delta = dong_script_v2_get_gc_alloc_count(eng.script) - gc_before;

    bool cross_mode_match = true;
    if (std::strcmp(mode, "VM") == 0) {
        g_vm_stateless_scratch_bytes = total_bytes;
    } else if (g_vm_stateless_scratch_bytes > 0) {
        cross_mode_match = (total_bytes == g_vm_stateless_scratch_bytes);
    }

    const bool ok = (batch_ok && total_bytes == 58000 && gc_delta == 0 && cross_mode_match);
    reportResult(mode, "rc3_scratch_write_and_reset_1000_frames", ok,
                 "totalBytes=" + std::to_string((long long)total_bytes) +
                 " gcDelta=" + std::to_string((unsigned long long)gc_delta));
}

// ---------------------------------------------------------------------------
// 10. RC3 Unified Loader Auto-Init Parity
// ---------------------------------------------------------------------------
static void testRc3AutoInitParity(const char* mode, const fs::path& test_dir) {
    ScopedEngine eng;
    if (!createHeadlessEngine(test_dir, test_dir / "test_dom_mutation.html", eng, 800, 600, mode)) {
        reportResult(mode, "rc3_unified_loader_auto_init_parity", false, "engine init failed");
        return;
    }

    int64_t init_val = 0;
    DongResult rc = dong_script_v2_call(eng.script, "getAutoInitCheck", nullptr, 0, &init_val);
    const bool ok = (rc == DONG_RESULT_OK && init_val == 1337);
    reportResult(mode, "rc3_unified_loader_auto_init_parity", ok,
                 "autoInitCheck=" + std::to_string((long long)init_val) + "/1337");
}

// ---------------------------------------------------------------------------
// 11. Dong v2 Hit-Test + Inline Style Mutation + Layout Telemetry
// ---------------------------------------------------------------------------
static void testV2HitTestAndLiveStyle(const char* mode, const fs::path& test_dir) {
    ScopedEngine eng;
    if (!createHeadlessEngine(test_dir, test_dir / "test_dom_mutation.html", eng, 800, 600, mode)) {
        reportResult(mode, "v2_hit_test_and_live_style", false, "engine init failed");
        return;
    }

    DongResult tick_rc = eng.tick();

    DongNodeHandle hit = DONG_NODE_HANDLE_INVALID;
    DongResult hit_rc = dong_view_v2_hit_test(eng.view, 100, 80, DONG_TRUE, &hit);

    DongStringView css_sv{"background-color: #112233; border-radius: 14px;", 47};
    DongAtomId style_atom = 0u;
    DongResult style_rc = DONG_RESULT_ERR_NOT_FOUND;
    if (hit.generation != 0u &&
        dong_atom_intern(eng.view, DongStringView{"style", 5}, &style_atom) == DONG_RESULT_OK) {
        style_rc = dong_dom_set_attr(eng.view, hit, style_atom, css_sv);
    }

    DongResult tick2_rc = eng.tick();
    const bool ok = (tick_rc == DONG_RESULT_OK &&
                     hit_rc == DONG_RESULT_OK && hit.generation != 0u &&
                     style_rc == DONG_RESULT_OK &&
                     tick2_rc == DONG_RESULT_OK &&
                     dong_script_v2_get_last_trap(eng.script) == kTsfgTrapNone);
    reportResult(mode, "v2_hit_test_and_live_style", ok,
                 "hitIndex=" + std::to_string(hit.index));
}

// ---------------------------------------------------------------------------
// 12. tsfg-rpg-hud VirtualList (10,000 items, pool <= 40) & 0-GC Direct Draw
// ---------------------------------------------------------------------------
static void testP1RpgHudVirtlistAndZeroGc(const char* mode, const fs::path& test_dir) {
    const fs::path rpg_dir = resolveDataSubdir(test_dir, "tsfg-rpg-hud", "index.html");
    if (rpg_dir.empty()) {
        reportResult(mode, "p1_rpg_hud_virtlist_and_zero_gc_1000_frames", false,
                     "cannot locate data/tsfg-rpg-hud/index.html");
        return;
    }

    ScopedEngine eng;
    if (!createHeadlessEngine(rpg_dir, rpg_dir / "index.html", eng, 800, 600, mode)) {
        reportResult(mode, "p1_rpg_hud_virtlist_and_zero_gc_1000_frames", false, "engine init failed");
        return;
    }

    DongResult tick0_rc = eng.tick();

    int64_t inv_count = 0, inv_pool = 0, log_pool = 0;
    DongResult rc_cnt = dong_script_v2_call(eng.script, "getInventoryCount", nullptr, 0, &inv_count);
    DongResult rc_pool = dong_script_v2_call(eng.script, "getInventoryPoolSize", nullptr, 0, &inv_pool);
    DongResult rc_lpool = dong_script_v2_call(eng.script, "getCombatLogPoolSize", nullptr, 0, &log_pool);

    int64_t id_first = 0, id_mid = 0, id_last = 0;
    DongScriptArgV2 a0 = argI32(0), a4999 = argI32(4999), a9999 = argI32(9999);
    DongResult rc_s0 = dong_script_v2_call(eng.script, "scrollInventoryTo", &a0, 1, &id_first);
    DongResult rc_s1 = dong_script_v2_call(eng.script, "scrollInventoryTo", &a4999, 1, &id_mid);
    DongResult rc_s2 = dong_script_v2_call(eng.script, "scrollInventoryTo", &a9999, 1, &id_last);

    int64_t pool_after_scroll = 0;
    (void)dong_script_v2_call(eng.script, "getInventoryPoolSize", nullptr, 0, &pool_after_scroll);

    int64_t cnt_leg = 0, cnt_epic = 0, cnt_rare = 0, cnt_com = 0, cnt_all = 0, leg_last_id = 0;
    DongScriptArgV2 r4 = argI32(4), r3 = argI32(3), r2 = argI32(2), r1 = argI32(1), r0 = argI32(0), a499 = argI32(499);
    (void)dong_script_v2_call(eng.script, "filterInventoryRarity", &r4, 1, &cnt_leg);
    (void)dong_script_v2_call(eng.script, "scrollInventoryTo", &a499, 1, &leg_last_id);
    (void)dong_script_v2_call(eng.script, "filterInventoryRarity", &r3, 1, &cnt_epic);
    (void)dong_script_v2_call(eng.script, "filterInventoryRarity", &r2, 1, &cnt_rare);
    (void)dong_script_v2_call(eng.script, "filterInventoryRarity", &r1, 1, &cnt_com);
    (void)dong_script_v2_call(eng.script, "filterInventoryRarity", &r0, 1, &cnt_all);

    const bool virtlist_ok =
        (tick0_rc == DONG_RESULT_OK &&
         rc_cnt == DONG_RESULT_OK && inv_count == 10000 &&
         rc_pool == DONG_RESULT_OK && inv_pool > 0 && inv_pool <= 40 &&
         pool_after_scroll == inv_pool &&
         rc_lpool == DONG_RESULT_OK && log_pool > 0 && log_pool <= 40 &&
         rc_s0 == DONG_RESULT_OK && id_first == 1 &&
         rc_s1 == DONG_RESULT_OK && id_mid == 5000 &&
         rc_s2 == DONG_RESULT_OK && id_last == 10000 &&
         cnt_leg == 500 && leg_last_id == 9981 &&
         cnt_epic == 1500 && cnt_rare == 3000 && cnt_com == 5000 && cnt_all == 10000);

    DongScriptArgV2 warm_arg = argI32(1);
    int64_t warm_bytes = 0;
    DongResult warm_rc = dong_script_v2_call(eng.script, "tickCombatFrames", &warm_arg, 1, &warm_bytes);

    const uint64_t gc_before = dong_script_v2_get_gc_alloc_count(eng.script);
    int64_t total_bytes = 0;
    bool frames_ok = (warm_rc == DONG_RESULT_OK && warm_bytes > 0);
    DongScriptArgV2 batch_arg = argI32(10);
    for (int b = 0; b < 100 && frames_ok; ++b) {
        int64_t batch_bytes = 0;
        if (dong_script_v2_call(eng.script, "tickCombatFrames", &batch_arg, 1, &batch_bytes) != DONG_RESULT_OK ||
            batch_bytes <= 0) {
            frames_ok = false;
            break;
        }
        total_bytes += batch_bytes;
    }
    const uint64_t gc_delta = dong_script_v2_get_gc_alloc_count(eng.script) - gc_before;

    bool cross_mode_match = true;
    if (std::strcmp(mode, "VM") == 0) {
        g_vm_rpg_hud_bytes = total_bytes;
    } else if (g_vm_rpg_hud_bytes > 0) {
        cross_mode_match = (total_bytes == g_vm_rpg_hud_bytes);
    }

    (void)dong_view_v2_resize(eng.view, 1920, 1080);
    (void)eng.tick();

    const bool ok = (virtlist_ok && frames_ok && total_bytes > 3000000 && gc_delta == 0 && cross_mode_match);
    reportResult(mode, "p1_rpg_hud_virtlist_and_zero_gc_1000_frames", ok,
                 "inv=" + std::to_string((long long)inv_count) +
                 " pool=" + std::to_string((long long)inv_pool) +
                 " bytes=" + std::to_string((long long)total_bytes) +
                 " gcDelta=" + std::to_string((unsigned long long)gc_delta));
}

// ---------------------------------------------------------------------------
// 13. Self-Hosted DevTools Overlay Module Smoke & 0-GC Sparkline
// ---------------------------------------------------------------------------
static void testP1DevtoolsOverlayModuleSmoke(const char* mode, const fs::path& test_dir) {
    const fs::path dt_dir = resolveDataSubdir(test_dir, "devtools", "index.html");
    if (dt_dir.empty()) {
        reportResult(mode, "p1_devtools_overlay_module_smoke", false,
                     "cannot locate data/devtools/index.html");
        return;
    }

    ScopedEngine eng;
    if (!createHeadlessEngine(dt_dir, dt_dir / "index.html", eng, 800, 600, mode)) {
        reportResult(mode, "p1_devtools_overlay_module_smoke", false, "engine init failed");
        return;
    }

    DongResult tick0_rc = eng.tick();
    DongScriptArgV2 tab_arg = argI32(1);
    DongResult tab_rc = dong_script_v2_call(eng.script, "setActiveTab", &tab_arg, 1, nullptr);
    int64_t active_tab = -1;
    DongResult get_tab_rc = dong_script_v2_call(eng.script, "getActiveTab", nullptr, 0, &active_tab);

    DongScriptArgV2 sargs[14] = {
        argF64(16.4), argF64(1.1), argF64(2.2), argF64(0.35),
        argI32(142), argI32(3), argI32(14), argI32(280), argI32(2),
        argF64(0.38), argI64(4096), argI32(0), argI64(18400), argI32(0),
    };
    DongResult stats_rc = dong_script_v2_call(eng.script, "updateDevtoolsStats", sargs, 14, nullptr);

    DongScriptArgV2 node_arg = argStr(
        "{\"nodeId\":7,\"tag\":\"div\",\"id\":\"inv-panel\",\"className\":\"panel\","
        "\"textPreview\":\"INVENTORY\",\"childCount\":4,"
        "\"box\":{\"x\":10,\"y\":62,\"width\":276,\"height\":460,"
        "\"padding\":{\"top\":8,\"right\":8,\"bottom\":8,\"left\":8},"
        "\"border\":{\"top\":1,\"right\":1,\"bottom\":1,\"left\":1},"
        "\"margin\":{\"top\":0,\"right\":0,\"bottom\":0,\"left\":0}},"
        "\"computedStyle\":{\"display\":\"flex\",\"position\":\"absolute\"}}");
    DongResult insp_rc = dong_script_v2_call(eng.script, "updateInspectedNode", &node_arg, 1, nullptr);

    DongScriptArgV2 warm_arg = argI32(1);
    int64_t warm_bytes = 0;
    DongResult warm_rc = dong_script_v2_call(eng.script, "runZeroGcSparklineFrames", &warm_arg, 1, &warm_bytes);

    const uint64_t gc_before = dong_script_v2_get_gc_alloc_count(eng.script);
    DongScriptArgV2 spark_arg = argI32(120);
    int64_t spark_bytes = 0;
    DongResult spark_rc = dong_script_v2_call(eng.script, "runZeroGcSparklineFrames", &spark_arg, 1, &spark_bytes);
    const uint64_t gc_delta = dong_script_v2_get_gc_alloc_count(eng.script) - gc_before;

    int64_t sample_count = 0;
    DongResult cnt_rc = dong_script_v2_call(eng.script, "getSparklineSampleCount", nullptr, 0, &sample_count);
    DongResult tick1_rc = eng.tick();

    bool cross_mode_match = true;
    if (std::strcmp(mode, "VM") == 0) {
        g_vm_devtools_sparkline_bytes = spark_bytes;
    } else if (g_vm_devtools_sparkline_bytes > 0) {
        cross_mode_match = (spark_bytes == g_vm_devtools_sparkline_bytes);
    }

    const bool ok = (tick0_rc == DONG_RESULT_OK && tab_rc == DONG_RESULT_OK &&
                     get_tab_rc == DONG_RESULT_OK && active_tab == 1 &&
                     stats_rc == DONG_RESULT_OK && insp_rc == DONG_RESULT_OK &&
                     warm_rc == DONG_RESULT_OK && warm_bytes > 0 &&
                     spark_rc == DONG_RESULT_OK && spark_bytes > 100000 &&
                     gc_delta == 0 && cross_mode_match &&
                     cnt_rc == DONG_RESULT_OK && sample_count == 120 &&
                     tick1_rc == DONG_RESULT_OK);
    reportResult(mode, "p1_devtools_overlay_module_smoke", ok,
                 "tab=" + std::to_string((long long)active_tab) +
                 " samples=" + std::to_string((long long)sample_count) +
                 " sparkBytes=" + std::to_string((long long)spark_bytes) +
                 " gcDelta=" + std::to_string((unsigned long long)gc_delta));
}

// ---------------------------------------------------------------------------
// 14. Host Event Callback + Shared ScriptEngine View Detach Lifetime
// ---------------------------------------------------------------------------
static void testP3HostEventAndSharedScriptLifetime(const char* mode, const fs::path& test_dir) {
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
        if (createHeadlessEngine(test_dir, test_dir / "test_reentrant_unicode.html", eng, 800, 600, mode)) {
            DongResult set_rc = dong_script_v2_set_host_event_callback(eng.script, cb, &cap);
            int64_t call_ret = 0;
            DongResult call_rc = dong_script_v2_call(eng.script, "triggerHostEvent", nullptr, 0, &call_ret);
            (void)dong_script_v2_set_host_event_callback(eng.script, nullptr, nullptr);
            host_event_ok = (set_rc == DONG_RESULT_OK && call_rc == DONG_RESULT_OK && call_ret == 1 &&
                             cap.calls == 1 && cap.name == "open_3d_gallery" && cap.payload == "ok");
        }
    }

    bool shared_lifetime_ok = false;
    const std::string primary_html = readTextFile(test_dir / "test_multiview.html");
    const std::string display_html = readTextFile(test_dir / "test_multiview_display.html");
    if (!primary_html.empty() && !display_html.empty()) {
        DongView* v_main = dong_view_v2_create(400, 300);
        DongView* v_disp = dong_view_v2_create(400, 300);
        if (v_main && v_disp) {
            const std::string root_str = test_dir.string();
            (void)dong_view_v2_set_resource_root(v_main, toSv(root_str));
            (void)dong_view_v2_set_resource_root(v_disp, toSv(root_str));
            (void)dong_view_v2_load_html(v_disp, toSv(display_html));
            (void)dong_view_v2_load_html(v_main, toSv(primary_html));
            DongScriptEngineV2* script = dong_script_v2_create(v_main, "main");
            (void)dong_script_v2_attach_view(script, v_disp, "display", nullptr);
            const bool loaded = (dong_script_v2_load_scripts_from_view(script, v_main) == DONG_RESULT_OK);

            // Detach and destroy primary view FIRST!
            (void)dong_script_v2_detach_view(script, v_main);
            dong_view_v2_destroy(v_main);
            v_main = nullptr;

            DongResult t1 = dong_script_v2_tick_view(script, v_disp, 16.0f);
            DongResult t2 = dong_script_v2_tick_view(script, v_disp, 16.0f);
            int64_t fc = 0;
            DongResult fc_rc = dong_script_v2_call(script, "getFrameCounts", nullptr, 0, &fc);

            dong_script_v2_destroy(script);
            dong_view_v2_destroy(v_disp);
            shared_lifetime_ok = (loaded && t1 == DONG_RESULT_OK && t2 == DONG_RESULT_OK &&
                                  fc_rc == DONG_RESULT_OK && fc == 2);
        } else {
            if (v_disp) dong_view_v2_destroy(v_disp);
            if (v_main) dong_view_v2_destroy(v_main);
        }
    }

    reportResult(mode, "p3_host_event_and_shared_script_lifetime", host_event_ok && shared_lifetime_ok,
                 "hostEvent=" + std::to_string(host_event_ok ? 1 : 0) +
                 " sharedLifetime=" + std::to_string(shared_lifetime_ok ? 1 : 0));
}

// ---------------------------------------------------------------------------
// 15. ECP-0013/0014: Mixed-Tier `@interpreted` AOT<->VM + 0-ULP Det Math
// ---------------------------------------------------------------------------
static void testEcpMixedTierAndDetMath(const char* mode, const fs::path& test_dir) {
    ScopedEngine eng;
    if (!createHeadlessEngine(test_dir, test_dir / "test_mixed_tier_tpak.html", eng, 800, 600, mode)) {
        reportResult(mode, "ecp_mixed_tier_and_det_math", false, "engine init failed");
        return;
    }

    DongScriptArgV2 x_arg = argI32(12);
    int64_t probe1 = 0, probe2 = 0;
    const DongResult p1_rc = dong_script_v2_call(eng.script, "computeMixedTierProbe", &x_arg, 1, &probe1);
    const DongResult p2_rc = dong_script_v2_call(eng.script, "computeMixedTierProbe", &x_arg, 1, &probe2);

    DongScriptArgV2 banner_args[2] = { argI32(7), argStr("ui") };
    const DongResult direct_interp_rc = dong_script_v2_call(eng.script, "formatMixedBanner", banner_args, 2, nullptr);

    int64_t math_bits = 0;
    const DongResult math_rc = dong_script_v2_call(eng.script, "computeDeterministicMathBits", nullptr, 0, &math_bits);

    const DongResult tick_rc = eng.tick();
    const int32_t last_trap = dong_script_v2_get_last_trap(eng.script);

    bool cross_mode_probe_ok = true;
    bool cross_mode_math_ok = true;
    if (std::strcmp(mode, "VM") == 0) {
        g_has_vm_mixed_tier_probe = (p1_rc == DONG_RESULT_OK);
        g_vm_mixed_tier_probe = probe1;
        g_has_vm_det_math_bits = (math_rc == DONG_RESULT_OK);
        g_vm_det_math_bits = math_bits;
    } else {
        if (g_has_vm_mixed_tier_probe) cross_mode_probe_ok = (probe1 == g_vm_mixed_tier_probe);
        if (g_has_vm_det_math_bits) cross_mode_math_ok = (math_bits == g_vm_det_math_bits);
    }

    const bool ok = (p1_rc == DONG_RESULT_OK && probe1 == 8113 &&
                     p2_rc == DONG_RESULT_OK && probe2 == 8213 &&
                     direct_interp_rc == DONG_RESULT_OK &&
                     math_rc == DONG_RESULT_OK && math_bits != 0 &&
                     cross_mode_probe_ok && cross_mode_math_ok &&
                     tick_rc == DONG_RESULT_OK && last_trap == kTsfgTrapNone);
    char hex_buf[32];
    std::snprintf(hex_buf, sizeof(hex_buf), "0x%016llx", static_cast<unsigned long long>(math_bits));
    reportResult(mode, "ecp_mixed_tier_and_det_math", ok,
                 "probe1=" + std::to_string((long long)probe1) +
                 " probe2=" + std::to_string((long long)probe2) +
                 " detMath=" + std::string(hex_buf));
}

// ---------------------------------------------------------------------------
// 16. Signed `.tpak` Live-Patch Fail-Closed Verify, Mount & Rollback
// ---------------------------------------------------------------------------
static void testEcpSignedTpakLivePatchAndRollback(const char* mode, const fs::path& test_dir) {
    ScopedEngine eng;
    if (!createHeadlessEngine(test_dir, test_dir / "test_mixed_tier_tpak.html", eng, 800, 600, mode)) {
        reportResult(mode, "ecp_signed_tpak_live_patch_and_rollback", false, "engine init failed");
        return;
    }

    std::vector<uint8_t> tpak_bytes;
    uint8_t pubkey32[32]{};
    const fs::path tpak_path = test_dir / "test_mixed_tier_tpak_v2.tpak";
    const fs::path pubkey_path = test_dir / "test_mixed_tier_tpak.pubkey";
    if (!readBinaryFileVec(tpak_path, tpak_bytes) || !readEd25519Pubkey32(pubkey_path, pubkey32)) {
        reportResult(mode, "ecp_signed_tpak_live_patch_and_rollback", false,
                     "missing .tpak/.pubkey fixture");
        return;
    }

    DongScriptArgV2 arg5 = argI32(5);

    int64_t bonus_base = 0;
    const DongResult base_rc = dong_script_v2_call(eng.script, "getPatchableBonus", &arg5, 1, &bonus_base);

    uint64_t no_key_epoch = 99u;
    const DongResult no_key_rc = dong_script_v2_mount_tpak(
        eng.script, tpak_bytes.data(), tpak_bytes.size(), &no_key_epoch);
    DongTsfgTpakStatusV2 st_no_key{};
    const DongResult st_nk_rc = dong_script_v2_get_tpak_status(eng.script, &st_no_key);
    int64_t bonus_after_nokey = 0;
    (void)dong_script_v2_call(eng.script, "getPatchableBonus", &arg5, 1, &bonus_after_nokey);
    const bool fail_closed_nokey =
        (no_key_rc != DONG_RESULT_OK && st_nk_rc == DONG_RESULT_OK &&
         st_no_key.has_pubkey == 0u && st_no_key.mounted == 0u && bonus_after_nokey == 51);

    const DongResult pin_rc = dong_script_v2_set_tpak_public_key(eng.script, pubkey32);
    std::vector<uint8_t> tampered = tpak_bytes;
    tampered[tampered.size() - 8u] ^= 0x01u;
    uint64_t tamper_epoch = 99u;
    const DongResult tamper_rc = dong_script_v2_mount_tpak(
        eng.script, tampered.data(), tampered.size(), &tamper_epoch);
    DongTsfgTpakStatusV2 st_tamper{};
    (void)dong_script_v2_get_tpak_status(eng.script, &st_tamper);
    int64_t bonus_after_tamper = 0;
    (void)dong_script_v2_call(eng.script, "getPatchableBonus", &arg5, 1, &bonus_after_tamper);
    const bool fail_closed_tamper =
        (pin_rc == DONG_RESULT_OK && tamper_rc != DONG_RESULT_OK &&
         st_tamper.has_pubkey == 1u && st_tamper.mounted == 0u && bonus_after_tamper == 51);

    uint8_t wrong_hash[32];
    std::memset(wrong_hash, 0xAA, sizeof(wrong_hash));
    const DongResult pin_bh_rc = dong_script_v2_set_tpak_base_hash(eng.script, wrong_hash);
    DongTsfgTpakStatusV2 st_bh{};
    (void)dong_script_v2_get_tpak_status(eng.script, &st_bh);
    const DongResult wrong_bh_mount_rc = dong_script_v2_mount_tpak(
        eng.script, tpak_bytes.data(), tpak_bytes.size(), nullptr);
    const DongResult clr_bh_rc = dong_script_v2_set_tpak_base_hash(eng.script, nullptr);
    DongTsfgTpakStatusV2 st_bh_clr{};
    (void)dong_script_v2_get_tpak_status(eng.script, &st_bh_clr);
    const bool base_hash_guard_ok =
        (pin_bh_rc == DONG_RESULT_OK && st_bh.has_base_hash == 1u &&
         wrong_bh_mount_rc != DONG_RESULT_OK &&
         clr_bh_rc == DONG_RESULT_OK && st_bh_clr.has_base_hash == 0u);

    uint64_t mounted_epoch = 0u;
    const DongResult mount_rc = dong_script_v2_mount_tpak(
        eng.script, tpak_bytes.data(), tpak_bytes.size(), &mounted_epoch);
    DongTsfgTpakStatusV2 st_mounted{};
    const DongResult st_m_rc = dong_script_v2_get_tpak_status(eng.script, &st_mounted);
    int64_t bonus_v2 = 0;
    bool repeat_calls_ok = true;
    for (int i = 0; i < 10; ++i) {
        int64_t iter_bonus = 0;
        if (dong_script_v2_call(eng.script, "getPatchableBonus", &arg5, 1, &iter_bonus) != DONG_RESULT_OK ||
            iter_bonus != 507) {
            repeat_calls_ok = false;
            bonus_v2 = iter_bonus;
            break;
        }
        bonus_v2 = iter_bonus;
    }

    DongScriptArgV2 probe_arg = argI32(12);
    int64_t probe_while_patched = 0;
    const DongResult probe_patched_rc = dong_script_v2_call(
        eng.script, "computeMixedTierProbe", &probe_arg, 1, &probe_while_patched);
    const DongResult tick_patched_rc = eng.tick();
    const int32_t trap_while_patched = dong_script_v2_get_last_trap(eng.script);
    DongTsfgTpakStatusV2 st_after_calls{};
    const DongResult st_ac_rc = dong_script_v2_get_tpak_status(eng.script, &st_after_calls);
    const DongResult downgrade_rc = dong_script_v2_mount_tpak(
        eng.script, tpak_bytes.data(), tpak_bytes.size(), nullptr);

    const bool mount_ok =
        (mount_rc == DONG_RESULT_OK && mounted_epoch == 1u &&
         st_m_rc == DONG_RESULT_OK && st_mounted.mounted == 1u &&
         st_mounted.current_epoch == 1u && st_mounted.patched_fn_count >= 1u &&
         repeat_calls_ok && bonus_v2 == 507 &&
         probe_patched_rc == DONG_RESULT_OK && probe_while_patched == 8113 &&
         tick_patched_rc == DONG_RESULT_OK &&
         trap_while_patched == kTsfgTrapNone &&
         st_ac_rc == DONG_RESULT_OK && st_after_calls.consecutive_traps == 0u &&
         downgrade_rc != DONG_RESULT_OK);

    uint64_t rb_epoch = 99u;
    const DongResult rb_rc = dong_script_v2_rollback_tpak(eng.script, &rb_epoch);
    DongTsfgTpakStatusV2 st_rb{};
    const DongResult st_rb_rc = dong_script_v2_get_tpak_status(eng.script, &st_rb);
    int64_t bonus_restored = 0;
    const DongResult rb_call_rc = dong_script_v2_call(eng.script, "getPatchableBonus", &arg5, 1, &bonus_restored);

    const bool rollback_ok =
        (rb_rc == DONG_RESULT_OK && rb_epoch == 0u &&
         st_rb_rc == DONG_RESULT_OK && st_rb.mounted == 0u &&
         st_rb.current_epoch == 0u && st_rb.rollback_count >= 1u &&
         st_rb.consecutive_traps == 0u &&
         rb_call_rc == DONG_RESULT_OK && bonus_restored == 51 &&
         dong_script_v2_get_last_trap(eng.script) == kTsfgTrapNone);

    uint64_t file_epoch = 0u;
    const DongResult file_mount_rc = dong_script_v2_mount_tpak_file(
        eng.script, "test_mixed_tier_tpak_v2.tpak", &file_epoch);
    int64_t bonus_file_v2 = 0;
    (void)dong_script_v2_call(eng.script, "getPatchableBonus", &arg5, 1, &bonus_file_v2);
    const DongResult file_rb_rc = dong_script_v2_rollback_tpak(eng.script, nullptr);
    int64_t bonus_file_restored = 0;
    (void)dong_script_v2_call(eng.script, "getPatchableBonus", &arg5, 1, &bonus_file_restored);
    const bool file_mount_ok =
        (file_mount_rc == DONG_RESULT_OK && file_epoch == 1u && bonus_file_v2 == 507 &&
         file_rb_rc == DONG_RESULT_OK && bonus_file_restored == 51 &&
         dong_script_v2_get_last_trap(eng.script) == kTsfgTrapNone);

    const bool ok = (base_rc == DONG_RESULT_OK && bonus_base == 51 &&
                     fail_closed_nokey && fail_closed_tamper &&
                     base_hash_guard_ok && mount_ok && rollback_ok && file_mount_ok);
    reportResult(mode, "ecp_signed_tpak_live_patch_and_rollback", ok,
                 "base=" + std::to_string((long long)bonus_base) +
                 " v2=" + std::to_string((long long)bonus_v2) +
                 " restored=" + std::to_string((long long)bonus_restored) +
                 " rollbacks=" + std::to_string(st_rb.rollback_count));
}

// ---------------------------------------------------------------------------
// 17. Custom Host Allocator Delegation (Zero Leak) & Quiescent Hot-Reload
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
            while (eff_align < alignment) eff_align <<= 1u;
#if defined(_WIN32)
            return _aligned_malloc(eff_size, eff_align);
#else
            void* p = nullptr;
            if (posix_memalign(&p, eff_align, eff_size) != 0) return nullptr;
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
            if (!ptr) return allocCb(ud, new_size, alignment);
            void* np = alignedAllocRaw(new_size, alignment);
            if (!np) return nullptr;
            const size_t copy_n = std::min(old_size, new_size);
            if (copy_n > 0u) std::memcpy(np, ptr, copy_n);
            alignedFreeRaw(ptr);
            self->realloc_calls.fetch_add(1u, std::memory_order_acq_rel);
            self->live_bytes.fetch_add(static_cast<int64_t>(new_size) - static_cast<int64_t>(old_size),
                                       std::memory_order_acq_rel);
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
        ScopedEngine eng;
        eng.view = dong_view_v2_create(800, 600);
        eng.script = dong_script_v2_create(eng.view, "main");
        if (eng.view && eng.script) {
            DongTsfgAllocatorV2 bad_no_alloc{};
            bad_no_alloc.free = &CountingAllocator::freeCb;
            bad_no_alloc.user_data = &tracker;
            DongTsfgAllocatorV2 bad_no_free{};
            bad_no_free.alloc = &CountingAllocator::allocCb;
            bad_no_free.user_data = &tracker;
            invalid_alloc_reject_ok =
                (dong_script_v2_set_allocator(eng.script, &bad_no_alloc) == DONG_RESULT_ERR_INVALID_ARG &&
                 dong_script_v2_set_allocator(eng.script, &bad_no_free) == DONG_RESULT_ERR_INVALID_ARG);

            DongTsfgAllocatorV2 alloc_desc{};
            alloc_desc.alloc = &CountingAllocator::allocCb;
            alloc_desc.realloc = &CountingAllocator::reallocCb;
            alloc_desc.free = &CountingAllocator::freeCb;
            alloc_desc.user_data = &tracker;

            const DongResult set_alloc_rc = dong_script_v2_set_allocator(eng.script, &alloc_desc);

            const DongBool pending_before = dong_script_v2_has_pending_hot_reload(eng.script);
            DongTsfgHotReloadStatsV2 idle_stats{};
            const DongResult commit_idle_rc = dong_script_v2_commit_pending_hot_reload(eng.script, &idle_stats);
            const DongResult discard_idle_rc = dong_script_v2_discard_pending_hot_reload(eng.script);

            const std::string root_str = test_dir.string();
            const DongResult root_rc = dong_view_v2_set_resource_root(eng.view, toSv(root_str));
            const DongResult html_rc = dong_view_v2_load_html(eng.view, toSv(html));
            const DongResult load_rc = dong_script_v2_load_scripts_from_view(eng.script, eng.view);
            std::string alloc_tier_err;
            const bool alloc_tier_ok = (load_rc == DONG_RESULT_OK) && verifyLoadedTiers(mode, eng.script, alloc_tier_err);

            DongScriptArgV2 arg5 = argI32(5);
            int64_t bonus = 0;
            const DongResult call_rc = dong_script_v2_call(eng.script, "getPatchableBonus", &arg5, 1, &bonus);
            const DongResult tick1_rc = eng.tick();
            const DongResult tick2_rc = eng.tick();

            busy_reject_ok = (dong_script_v2_set_allocator(eng.script, nullptr) != DONG_RESULT_OK);

            const DongBool pending_after = dong_script_v2_has_pending_hot_reload(eng.script);
            DongTsfgHotReloadStatsV2 post_stats{};
            const DongResult commit_post_rc = dong_script_v2_commit_pending_hot_reload(eng.script, &post_stats);
            const DongResult discard_post_rc = dong_script_v2_discard_pending_hot_reload(eng.script);

            setup_and_run_ok = (set_alloc_rc == DONG_RESULT_OK && root_rc == DONG_RESULT_OK &&
                                html_rc == DONG_RESULT_OK && load_rc == DONG_RESULT_OK && alloc_tier_ok &&
                                call_rc == DONG_RESULT_OK && bonus == 51 &&
                                tick1_rc == DONG_RESULT_OK && tick2_rc == DONG_RESULT_OK);
            hot_reload_idle_ok = (pending_before == DONG_FALSE && commit_idle_rc == DONG_RESULT_OK &&
                                  idle_stats.batch_id == 0u && idle_stats.functions_committed == 0u &&
                                  idle_stats.committed_modules == 0u && discard_idle_rc == DONG_RESULT_OK &&
                                  pending_after == DONG_FALSE && commit_post_rc == DONG_RESULT_OK &&
                                  post_stats.batch_id == 0u && discard_post_rc == DONG_RESULT_OK);
        }
    }

    const uint64_t allocs = tracker.alloc_calls.load(std::memory_order_acquire);
    const uint64_t frees = tracker.free_calls.load(std::memory_order_acquire);
    const int64_t live = tracker.live_bytes.load(std::memory_order_acquire);
    const bool zero_leak_ok = (allocs > 0u && frees > 0u && allocs == frees && live == 0);

    const bool ok = (invalid_alloc_reject_ok && setup_and_run_ok && busy_reject_ok &&
                     hot_reload_idle_ok && zero_leak_ok);
    reportResult(mode, "ecp_host_allocator_and_quiescent_hot_reload", ok,
                 "allocs=" + std::to_string((unsigned long long)allocs) +
                 " frees=" + std::to_string((unsigned long long)frees) +
                 " liveBytes=" + std::to_string((long long)live));
}

// ---------------------------------------------------------------------------
// 18. Trap 17 (TSFG_TRAP_CAPABILITY_DENIED) & Dynamic-AOT Recovery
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

    bool raw_trap17_ok = false;
    TsfgEngineHandle raw_eng = tsfg_engine_create(4u * 1024u * 1024u, 256u * 1024u, 1u);
    if (raw_eng) {
        tsfg_rt_clear_trap_if_idle(raw_eng);
        tsfg_rt_set_trap(raw_eng, TSFG_TRAP_CAPABILITY_DENIED);
        const int32_t armed = tsfg_rt_get_trap(raw_eng);
        TsfgTrapInfo raw_info{};
        const bool got_info = tsfg_engine_get_last_trap_info(raw_eng, &raw_info);
        tsfg_rt_clear_trap_if_idle(raw_eng);
        const int32_t after_clear = tsfg_rt_get_trap(raw_eng);
        tsfg_engine_destroy(raw_eng);
        raw_trap17_ok = (armed == kTsfgTrapCapabilityDenied &&
                         got_info &&
                         raw_info.trap_code == kTsfgTrapCapabilityDenied &&
                         raw_info.trap_name != nullptr &&
                         std::strcmp(raw_info.trap_name, "r01-t-capability-denied") == 0 &&
                         after_clear == kTsfgTrapNone);
    }

    ScopedEngine eng;
    if (!createHeadlessEngine(test_dir, test_dir / "test_fuel_trap.html", eng, 800, 600, mode)) {
        reportResult(mode, "capability_denied_trap17_and_dynamic_aot_recovery", false, "engine init failed");
        return;
    }

    const DongResult bad_load_rc =
        dong_script_v2_load_module(eng.script, "/nonexistent/capability_denied_probe.so");
    const std::string load_err = queryLastTsfgError(eng.script);
    const bool diag_ok = (bad_load_rc != DONG_RESULT_OK && !load_err.empty());

    int64_t rec = 0;
    const DongResult rec_rc =
        dong_script_v2_call(eng.script, "verifyPostTrapRecovery", nullptr, 0, &rec);
    const int32_t trap_after_rec = dong_script_v2_get_last_trap(eng.script);
    const DongResult tick_rc = eng.tick();
    const bool recovery_ok = (rec_rc == DONG_RESULT_OK && rec == 1 &&
                              trap_after_rec == kTsfgTrapNone && tick_rc == DONG_RESULT_OK);

    const bool ok = (name_ok && cap_query_ok && raw_trap17_ok && diag_ok && recovery_ok);
    reportResult(mode, "capability_denied_trap17_and_dynamic_aot_recovery", ok,
                 "dynAllowed=" + std::to_string(dyn_allowed) +
                 " rawTrap17=" + std::to_string(raw_trap17_ok ? 1 : 0) +
                 " rec=" + std::to_string((long long)rec));
}

// ---------------------------------------------------------------------------
// 19. Wave 2: Two-Module Listener / Timer / rAF / Fetch ID Isolation + Capture
// ---------------------------------------------------------------------------
static void testMultiModuleIsolationAndCapturePhase(const char* mode, const fs::path& test_dir) {
    const std::string html = readTextFile(test_dir / "test_isolation.html");
    if (html.empty()) {
        reportResult(mode, "w2_multi_module_isolation_and_capture", false, "cannot read test_isolation.html");
        return;
    }

    ScopedEngine eng;
    eng.view = dong_view_v2_create(800, 600);
    if (!eng.view) {
        reportResult(mode, "w2_multi_module_isolation_and_capture", false, "view create failed");
        return;
    }
    const std::string root_str = test_dir.string();
    (void)dong_view_v2_set_resource_root(eng.view, toSv(root_str));
    (void)dong_view_v2_load_html(eng.view, toSv(html));
    eng.script = dong_script_v2_create(eng.view, "main");
    if (!eng.script) {
        reportResult(mode, "w2_multi_module_isolation_and_capture", false, "script create failed");
        return;
    }

    struct FetchRec {
        uint32_t req_id = 0u;
        std::string url;
    };
    std::vector<FetchRec> fetches;
    auto fetch_cb = [](DongScriptEngineV2*, uint32_t, uint32_t req_id, const char* url, void* ud) {
        auto* vec = static_cast<std::vector<FetchRec>*>(ud);
        vec->push_back(FetchRec{req_id, url ? url : ""});
    };
    (void)dong_script_v2_set_fetch_callback(eng.script, fetch_cb, &fetches);

    const bool is_aot = (std::strcmp(mode, "AOT") == 0);
    const fs::path mod_a = test_dir / (is_aot ? "test_isolation_a.dll" : "test_isolation_a.tbc");
    const fs::path mod_b = test_dir / (is_aot ? "test_isolation_b.dll" : "test_isolation_b.tbc");
    const DongResult la = dong_script_v2_load_module(eng.script, mod_a.string().c_str());
    const DongResult lb = dong_script_v2_load_module(eng.script, mod_b.string().c_str());

    std::string tier_err;
    const bool tiers_ok = (la == DONG_RESULT_OK && lb == DONG_RESULT_OK &&
                           dong_script_v2_get_module_count(eng.script) == 2u &&
                           verifyLoadedTiers(mode, eng.script, tier_err));
    if (!tiers_ok) {
        reportResult(mode, "w2_multi_module_isolation_and_capture", false,
                     "load/tier failed: " + tier_err + " err=" + queryLastTsfgError(eng.script));
        return;
    }

    const bool fetch_ids_distinct = (fetches.size() == 2u && fetches[0].req_id != fetches[1].req_id);
    if (fetch_ids_distinct) {
        const char* body_b = "FROM_B";
        const char* body_a = "FROM_A";
        (void)dong_script_v2_complete_fetch(
            eng.script, fetches[1].req_id, 200,
            reinterpret_cast<const uint8_t*>(body_b), std::strlen(body_b), nullptr);
        (void)dong_script_v2_complete_fetch(
            eng.script, fetches[0].req_id, 200,
            reinterpret_cast<const uint8_t*>(body_a), std::strlen(body_a), nullptr);
    }

    DongNodeHandle btn_a = DONG_NODE_HANDLE_INVALID;
    DongNodeHandle btn_b = DONG_NODE_HANDLE_INVALID;
    DongNodeHandle cap_inner = DONG_NODE_HANDLE_INVALID;
    (void)dong_dom_query_id_str(eng.view, DongStringView{"btn-a", 5}, &btn_a);
    (void)dong_dom_query_id_str(eng.view, DongStringView{"btn-b", 5}, &btn_b);
    (void)dong_dom_query_id_str(eng.view, DongStringView{"cap-inner", 9}, &cap_inner);

    DongUiEvent click_a{};
    click_a.kind = DONG_EVT_CLICK;
    click_a.target = btn_a;
    click_a.flags = DONG_EVT_FLAG_BUBBLES | DONG_EVT_FLAG_CANCELABLE;
    (void)dong_event_dispatch(eng.view, &click_a, nullptr);

    (void)eng.tick(15.0f);
    int64_t mid_a = 0, mid_b = 0;
    (void)dong_script_v2_call(eng.script, "getStateA", nullptr, 0, &mid_a);
    (void)dong_script_v2_call(eng.script, "getStateB", nullptr, 0, &mid_b);

    DongUiEvent click_b{};
    click_b.kind = DONG_EVT_CLICK;
    click_b.target = btn_b;
    click_b.flags = DONG_EVT_FLAG_BUBBLES | DONG_EVT_FLAG_CANCELABLE;
    (void)dong_event_dispatch(eng.view, &click_b, nullptr);
    (void)eng.tick(35.0f);

    DongUiEvent click_cap{};
    click_cap.kind = DONG_EVT_CLICK;
    click_cap.target = cap_inner;
    click_cap.flags = DONG_EVT_FLAG_BUBBLES | DONG_EVT_FLAG_CANCELABLE;
    (void)dong_event_dispatch(eng.view, &click_cap, nullptr);

    int64_t end_a = 0, end_b = 0, cap_ord = 0;
    (void)dong_script_v2_call(eng.script, "getStateA", nullptr, 0, &end_a);
    (void)dong_script_v2_call(eng.script, "getStateB", nullptr, 0, &end_b);
    (void)dong_script_v2_call(eng.script, "getCaptureOrderA", nullptr, 0, &cap_ord);

    const bool ok = (fetch_ids_distinct &&
                     mid_a == 1101 && mid_b == 11 &&
                     end_a == 1101 && end_b == 1111 &&
                     cap_ord == 123);
    reportResult(mode, "w2_multi_module_isolation_and_capture", ok,
                 "midA=" + std::to_string((long long)mid_a) +
                 " midB=" + std::to_string((long long)mid_b) +
                 " endA=" + std::to_string((long long)end_a) +
                 " endB=" + std::to_string((long long)end_b) +
                 " capOrd=" + std::to_string((long long)cap_ord));
}

// ---------------------------------------------------------------------------
// 20. Wave 2: .tpak Live Patch Redirecting Active __dong_on_event & __dong_on_timer
// ---------------------------------------------------------------------------
static void testTpakLivePatchLifecycleCallbacks(const char* mode, const fs::path& test_dir) {
    ScopedEngine eng;
    if (!createHeadlessEngine(test_dir, test_dir / "test_tpak_callbacks.html", eng, 800, 600, mode)) {
        reportResult(mode, "w2_tpak_live_patch_lifecycle_callbacks", false, "engine init failed");
        return;
    }

    std::vector<uint8_t> tpak_bytes;
    uint8_t pubkey32[32]{};
    if (!readBinaryFileVec(test_dir / "test_tpak_callbacks_v2.tpak", tpak_bytes) ||
        !readEd25519Pubkey32(test_dir / "test_tpak_callbacks.pubkey", pubkey32)) {
        reportResult(mode, "w2_tpak_live_patch_lifecycle_callbacks", false, "missing .tpak/.pubkey fixture");
        return;
    }

    std::vector<std::string> emitted;
    auto host_cb = [](const char* ev, const char* payload, void* ud) {
        if (ev && std::strcmp(ev, "tpak_cb") == 0) {
            static_cast<std::vector<std::string>*>(ud)->emplace_back(payload ? payload : "");
        }
    };
    (void)dong_script_v2_set_host_event_callback(eng.script, host_cb, &emitted);

    DongNodeHandle btn = DONG_NODE_HANDLE_INVALID;
    (void)dong_dom_query_id_str(eng.view, DongStringView{"tpak-btn", 8}, &btn);
    DongUiEvent click_ev{};
    click_ev.kind = DONG_EVT_CLICK;
    click_ev.target = btn;
    click_ev.flags = DONG_EVT_FLAG_BUBBLES | DONG_EVT_FLAG_CANCELABLE;

    uint8_t base_act = 0u;
    (void)dong_event_dispatch(eng.view, &click_ev, &base_act);
    (void)dong_script_v2_call(eng.script, "scheduleTestTimer", nullptr, 0, nullptr);
    (void)eng.tick(10.0f);
    int64_t base_counts = 0;
    (void)dong_script_v2_call(eng.script, "getBaseCounts", nullptr, 0, &base_counts);
    const bool base_ok = (emitted.size() == 2u && emitted[0] == "event_base" && emitted[1] == "timer_base" &&
                          base_act == 0u && base_counts == 101);

    emitted.clear();
    const DongResult pin_rc = dong_script_v2_set_tpak_public_key(eng.script, pubkey32);
    uint64_t epoch = 0u;
    const DongResult mount_rc = dong_script_v2_mount_tpak(eng.script, tpak_bytes.data(), tpak_bytes.size(), &epoch);
    uint8_t patched_act = 0u;
    (void)dong_event_dispatch(eng.view, &click_ev, &patched_act);
    (void)dong_script_v2_call(eng.script, "scheduleTestTimer", nullptr, 0, nullptr);
    (void)eng.tick(10.0f);
    int64_t counts_during_patch = 0;
    (void)dong_script_v2_call(eng.script, "getBaseCounts", nullptr, 0, &counts_during_patch);
    const bool patch_ok = (pin_rc == DONG_RESULT_OK && mount_rc == DONG_RESULT_OK && epoch == 1u &&
                           emitted.size() == 2u && emitted[0] == "event_patched" &&
                           emitted[1].rfind("timer_patched:", 0) == 0 &&
                           (patched_act & (DONG_EVT_ACTION_PREVENT_DEFAULT | DONG_EVT_ACTION_STOP_PROPAGATION)) ==
                               (DONG_EVT_ACTION_PREVENT_DEFAULT | DONG_EVT_ACTION_STOP_PROPAGATION) &&
                           counts_during_patch == 101);

    emitted.clear();
    const DongResult rb_rc = dong_script_v2_rollback_tpak(eng.script, nullptr);
    uint8_t rb_act = 0u;
    (void)dong_event_dispatch(eng.view, &click_ev, &rb_act);
    (void)dong_script_v2_call(eng.script, "scheduleTestTimer", nullptr, 0, nullptr);
    (void)eng.tick(10.0f);
    int64_t counts_after_rb = 0;
    (void)dong_script_v2_call(eng.script, "getBaseCounts", nullptr, 0, &counts_after_rb);
    const bool rb_ok = (rb_rc == DONG_RESULT_OK && emitted.size() == 2u &&
                        emitted[0] == "event_base" && emitted[1] == "timer_base" &&
                        rb_act == 0u && counts_after_rb == 202);

    reportResult(mode, "w2_tpak_live_patch_lifecycle_callbacks", base_ok && patch_ok && rb_ok,
                 "base=" + std::to_string(base_ok ? 1 : 0) +
                 " patch=" + std::to_string(patch_ok ? 1 : 0) +
                 " rb=" + std::to_string(rb_ok ? 1 : 0) +
                 " act=" + std::to_string(patched_act));
}

// ---------------------------------------------------------------------------
// 21. Wave 2: Sticky Trap Code Retained Across flushAllModuleCmds()
// ---------------------------------------------------------------------------
static void testStickyTrapAfterFlush(const char* mode, const fs::path& test_dir) {
    ScopedEngine eng;
    if (!createHeadlessEngine(test_dir, test_dir / "test_fuel_trap.html", eng, 800, 600, mode)) {
        reportResult(mode, "w2_sticky_trap_after_flush", false, "engine init failed");
        return;
    }

    (void)dong_script_v2_call(eng.script, "scheduleBoundsTrapTimer", nullptr, 0, nullptr);
    (void)eng.tick(16.0f);
    const int32_t timer_trap = dong_script_v2_get_last_trap(eng.script);
    DongTsfgTrapInfoV2 timer_info{};
    const bool timer_has_info = (dong_script_v2_get_last_trap_info(eng.script, &timer_info) == DONG_TRUE);

    dong_script_v2_clear_last_error(eng.script);
    const int32_t after_clear = dong_script_v2_get_last_trap(eng.script);

    (void)dong_script_v2_call(eng.script, "bindBoundsTrapClick", nullptr, 0, nullptr);
    DongNodeHandle phase = DONG_NODE_HANDLE_INVALID;
    (void)dong_dom_query_id_str(eng.view, DongStringView{"phase", 5}, &phase);
    DongUiEvent click_ev{};
    click_ev.kind = DONG_EVT_CLICK;
    click_ev.target = phase;
    click_ev.flags = DONG_EVT_FLAG_BUBBLES | DONG_EVT_FLAG_CANCELABLE;
    (void)dong_event_dispatch(eng.view, &click_ev, nullptr);
    const int32_t ev_trap = dong_script_v2_get_last_trap(eng.script);

    dong_script_v2_clear_last_error(eng.script);
    int64_t rec = 0;
    const DongResult rec_rc = dong_script_v2_call(eng.script, "verifyPostTrapRecovery", nullptr, 0, &rec);

    const bool ok = (timer_trap == kTsfgTrapBounds && timer_has_info &&
                     after_clear == kTsfgTrapNone &&
                     ev_trap == kTsfgTrapBounds &&
                     rec_rc == DONG_RESULT_OK && rec == 1);
    reportResult(mode, "w2_sticky_trap_after_flush", ok,
                 "timerTrap=" + std::to_string(timer_trap) +
                 " afterClear=" + std::to_string(after_clear) +
                 " evTrap=" + std::to_string(ev_trap));
}

// ---------------------------------------------------------------------------
// 22. Wave 2: >65,535-Byte Mutation + Traversal + ComputedStyle + SceneGraph
// ---------------------------------------------------------------------------
static void testLargeMutationAndExtendedUiApis(const char* mode, const fs::path& test_dir) {
    ScopedEngine eng;
    if (!createHeadlessEngine(test_dir, test_dir / "test_dom_mutation.html", eng, 800, 600, mode)) {
        reportResult(mode, "w2_large_mutation_and_extended_ui_apis", false, "engine init failed");
        return;
    }

    constexpr int32_t kLargeLen = 70000;
    DongScriptArgV2 len_arg = argI32(kLargeLen);
    int64_t large_ret = 0;
    const DongResult large_rc = dong_script_v2_call(eng.script, "verifyLargeMutation", &len_arg, 1, &large_ret);

    DongNodeHandle box = DONG_NODE_HANDLE_INVALID;
    DongAtomId data_big_atom = DONG_ATOM_INVALID;
    DongStringView attr_sv{};
    const bool cpp_readback_ok =
        (dong_dom_query_id_str(eng.view, DongStringView{"target-box", 10}, &box) == DONG_RESULT_OK &&
         dong_atom_intern(eng.view, DongStringView{"data-big", 8}, &data_big_atom) == DONG_RESULT_OK &&
         dong_dom_get_attr(eng.view, box, data_big_atom, &attr_sv) == DONG_RESULT_OK &&
         attr_sv.len == static_cast<size_t>(kLargeLen) &&
         std::memcmp(attr_sv.ptr + attr_sv.len - 4u, "END!", 4u) == 0);

    int64_t ext_mask = 0;
    const DongResult ext_rc = dong_script_v2_call(eng.script, "verifyExtendedUiApis", nullptr, 0, &ext_mask);

    const bool ok = (large_rc == DONG_RESULT_OK && large_ret == kLargeLen && cpp_readback_ok &&
                     ext_rc == DONG_RESULT_OK && ext_mask == 7);
    reportResult(mode, "w2_large_mutation_and_extended_ui_apis", ok,
                 "largeBytes=" + std::to_string((long long)large_ret) +
                 " cppAttrLen=" + std::to_string((unsigned long long)attr_sv.len) +
                 " extMask=" + std::to_string((long long)ext_mask) + "/7");
}

// ---------------------------------------------------------------------------
// 23. Wave 2: VirtualList PageUp / PageDown via Real DongUiEvent
// ---------------------------------------------------------------------------
static void testVirtualListPageKeys(const char* mode, const fs::path& test_dir) {
    ScopedEngine eng;
    if (!createHeadlessEngine(test_dir, test_dir / "test_virtlist_keys.html", eng, 400, 300, mode)) {
        reportResult(mode, "w2_virtlist_page_up_down_keys", false, "engine init failed");
        return;
    }
    (void)eng.tick();

    DongNodeHandle list = DONG_NODE_HANDLE_INVALID;
    (void)dong_dom_query_id_str(eng.view, DongStringView{"list", 4}, &list);

    auto sendKey = [&](DongKeyCode kc) {
        DongUiEvent ev{};
        ev.kind = DONG_EVT_KEY_DOWN;
        ev.target = list;
        ev.key_code = kc;
        ev.flags = DONG_EVT_FLAG_BUBBLES | DONG_EVT_FLAG_CANCELABLE;
        (void)dong_event_dispatch(eng.view, &ev, nullptr);
    };

    sendKey(DONG_KEY_PAGE_DOWN);
    int64_t idx1 = -1;
    (void)dong_script_v2_call(eng.script, "getFocusedIndex", nullptr, 0, &idx1);
    sendKey(DONG_KEY_PAGE_DOWN);
    int64_t idx2 = -1, top2 = -1;
    (void)dong_script_v2_call(eng.script, "getFocusedIndex", nullptr, 0, &idx2);
    (void)dong_script_v2_call(eng.script, "getScrollTopInt", nullptr, 0, &top2);
    sendKey(DONG_KEY_PAGE_UP);
    int64_t idx3 = -1;
    (void)dong_script_v2_call(eng.script, "getFocusedIndex", nullptr, 0, &idx3);

    const bool ok = (idx1 == 5 && idx2 == 10 && top2 > 0 && idx3 == 5);
    reportResult(mode, "w2_virtlist_page_up_down_keys", ok,
                 "idx1=" + std::to_string((long long)idx1) +
                 " idx2=" + std::to_string((long long)idx2) +
                 " top2=" + std::to_string((long long)top2) +
                 " idx3=" + std::to_string((long long)idx3));
}

// ---------------------------------------------------------------------------
// 24. Wave 2: Self-Hosted DevTools Live Target-View Style Editor
// ---------------------------------------------------------------------------
static void testDevtoolsLiveStyleEditor(const char* mode, const fs::path& test_dir) {
    const fs::path dt_dir = resolveDataSubdir(test_dir, "devtools", "index.html");
    if (dt_dir.empty()) {
        reportResult(mode, "w2_devtools_live_style_editor", false, "cannot locate data/devtools/index.html");
        return;
    }

    DongView* target_view = dong_view_v2_create(400, 300);
    DongView* dt_view = dong_view_v2_create(800, 600);
    if (!target_view || !dt_view) {
        if (dt_view) dong_view_v2_destroy(dt_view);
        if (target_view) dong_view_v2_destroy(target_view);
        reportResult(mode, "w2_devtools_live_style_editor", false, "view create failed");
        return;
    }

    const std::string target_html = "<!DOCTYPE html><html><body><div id='hero' style='color:#ffffff;'>Hero</div></body></html>";
    (void)dong_view_v2_load_html(target_view, toSv(target_html));
    const std::string dt_root = dt_dir.string();
    const std::string dt_html = readTextFile(dt_dir / "index.html");
    (void)dong_view_v2_set_resource_root(dt_view, toSv(dt_root));
    (void)dong_view_v2_load_html(dt_view, toSv(dt_html));

    DongScriptEngineV2* script = dong_script_v2_create(dt_view, "devtools");
    uint32_t target_vid = 0u;
    (void)dong_script_v2_attach_view(script, target_view, "target", &target_vid);
    const DongResult load_rc = dong_script_v2_load_scripts_from_view(script, dt_view);
    std::string tier_err;
    const bool tier_ok = (load_rc == DONG_RESULT_OK) && verifyLoadedTiers(mode, script, tier_err);

    DongNodeHandle hero = DONG_NODE_HANDLE_INVALID;
    (void)dong_dom_query_id_str(target_view, DongStringView{"hero", 4}, &hero);
    const std::string node_json =
        "{\"nodeId\":" + std::to_string(hero.index) +
        ",\"nodeGen\":" + std::to_string(hero.generation) +
        ",\"tag\":\"div\",\"id\":\"hero\",\"className\":\"\","
        "\"textPreview\":\"Hero\",\"childCount\":0,"
        "\"box\":{\"x\":0,\"y\":0,\"width\":100,\"height\":40,"
        "\"padding\":{\"top\":0,\"right\":0,\"bottom\":0,\"left\":0},"
        "\"border\":{\"top\":0,\"right\":0,\"bottom\":0,\"left\":0},"
        "\"margin\":{\"top\":0,\"right\":0,\"bottom\":0,\"left\":0}},"
        "\"computedStyle\":{\"display\":\"block\"}}";

    DongScriptArgV2 tv_arg = argStr("target");
    DongScriptArgV2 json_arg = argStr(node_json.c_str());
    DongScriptArgV2 style_args[2] = {argStr("background-color"), argStr("#123456")};
    int64_t applied = 0;
    const DongResult r1 = dong_script_v2_call(script, "setTargetViewName", &tv_arg, 1, nullptr);
    const DongResult r2 = dong_script_v2_call(script, "updateInspectedNode", &json_arg, 1, nullptr);
    const DongResult r3 = dong_script_v2_call(script, "applyStyleOverrideToTarget", style_args, 2, &applied);
    const DongResult r4 = dong_script_v2_call(script, "__devtools_pending_style_node_id", nullptr, 0, nullptr);
    const DongResult lay_rc = dong_view_v2_layout(target_view);

    dong_script_v2_destroy(script);
    dong_view_v2_destroy(dt_view);
    dong_view_v2_destroy(target_view);

    const bool ok = (tier_ok && r1 == DONG_RESULT_OK && r2 == DONG_RESULT_OK &&
                     r3 == DONG_RESULT_OK && applied == 1 && r4 == DONG_RESULT_OK &&
                     lay_rc == DONG_RESULT_OK);
    reportResult(mode, "w2_devtools_live_style_editor", ok,
                 "tierOk=" + std::to_string(tier_ok ? 1 : 0) +
                 " applied=" + std::to_string((long long)applied));
}

static void runSuiteForMode(const char* mode_label, const char* prefer_aot_val, const fs::path& test_dir) {
    std::printf("\n=== Running Dong v2 tsfg Unit Tests (%s, DONG_TSFG_PREFER_AOT=%s) ===\n", mode_label, prefer_aot_val);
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
    testV2HitTestAndLiveStyle(mode_label, test_dir);
    testP1RpgHudVirtlistAndZeroGc(mode_label, test_dir);
    testP1DevtoolsOverlayModuleSmoke(mode_label, test_dir);
    testP3HostEventAndSharedScriptLifetime(mode_label, test_dir);
    testEcpMixedTierAndDetMath(mode_label, test_dir);
    testEcpSignedTpakLivePatchAndRollback(mode_label, test_dir);
    testEcpHostAllocatorAndQuiescentHotReload(mode_label, test_dir);
    testCapabilityDeniedTrapAndDynamicAotCheck(mode_label, test_dir);
    testMultiModuleIsolationAndCapturePhase(mode_label, test_dir);
    testTpakLivePatchLifecycleCallbacks(mode_label, test_dir);
    testStickyTrapAfterFlush(mode_label, test_dir);
    testLargeMutationAndExtendedUiApis(mode_label, test_dir);
    testVirtualListPageKeys(mode_label, test_dir);
    testDevtoolsLiveStyleEditor(mode_label, test_dir);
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
            std::printf("Usage: tsfg_unit_tests [--mode vm|aot|both] [--data-dir <path/to/tests/tsfg>]\n");
            return 0;
        }
    }

    const fs::path test_dir = resolveTsfgTestDir(explicit_dir);
    if (test_dir.empty()) {
        std::fprintf(stderr, "FATAL: Cannot locate data/tests/tsfg fixture directory.\n"
                             "       Run `zig build tsfg-ui -Dtsfg-aot=true` first or pass --data-dir.\n");
        return 1;
    }
    std::printf("[tsfg_unit_tests/v2] Fixture directory: %s\n", test_dir.string().c_str());

    if (mode == "vm" || mode == "both") {
        runSuiteForMode("VM", "0", test_dir);
    }
    if (mode == "aot" || mode == "both") {
        runSuiteForMode("AOT", "1", test_dir);
    }

    std::printf("\n=== Summary: %d passed, %d failed ===\n", g_passed, g_failed);
    return (g_failed == 0 && g_passed > 0) ? 0 : 1;
}
