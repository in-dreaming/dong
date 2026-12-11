/**
 * HTML Render Test - Headless HTML-to-BMP rendering tool (in-dreaming/gpu native)
 *
 * Usage:
 *   html_render_test <html_file> [output.bmp] [width] [height] [frames]
 *   html_render_test <html_file> [output.bmp] [width] [height] --frames N [--frame-ms MS] [--no-update]
 *
 * Supports multi-frame capture, --call-after-frame0, --call-repeat, --zero-gc-frames,
 * --stitch-horizontal, --stitch-output, DONG_TEXT_RENDERER, and synthetic input
 * injection env vars (DONG_TEST_CLICK, DONG_TEST_CLICKS, DONG_TEST_WHEEL, DONG_TEST_KEYS).
 */

#include <algorithm>
#include <cctype>
#include <chrono>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <dong.h>
#include <dong_platform.h>
#include <dong_gpu_driver.h>
#include <dong_gpu_backend_driver.h>
#include <dong_gpu_image_decoder.h>
#include <dong_ui_graph.h>

#include "gpu/gpu.h"
#include "gpu/platform/gpu_platform.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;

static fs::path getExeDir() {
    char buf[1024] = {0};
#if defined(_WIN32)
    DWORD n = GetModuleFileNameA(NULL, buf, static_cast<DWORD>(sizeof(buf)));
    if (n == 0 || n >= sizeof(buf)) return {};
    return fs::path(buf).parent_path();
#elif defined(__APPLE__)
    uint32_t sz = static_cast<uint32_t>(sizeof(buf));
    if (_NSGetExecutablePath(buf, &sz) != 0) return {};
    return fs::path(buf).parent_path();
#else
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0) return {};
    buf[n] = '\0';
    return fs::path(buf).parent_path();
#endif
}

static bool writeBMP(const char* filename, uint32_t width, uint32_t height, const uint8_t* rgba) {
    if (!filename || !rgba || width == 0 || height == 0) {
        return false;
    }
    const uint32_t row_bytes = ((width * 3 + 3) / 4) * 4;
    const uint32_t pixel_bytes = row_bytes * height;
    const uint32_t file_size = 14 + 40 + pixel_bytes;

    FILE* f = std::fopen(filename, "wb");
    if (!f) {
        return false;
    }

    uint8_t header[14] = {'B', 'M'};
    header[2] = static_cast<uint8_t>(file_size);
    header[3] = static_cast<uint8_t>(file_size >> 8);
    header[4] = static_cast<uint8_t>(file_size >> 16);
    header[5] = static_cast<uint8_t>(file_size >> 24);
    header[10] = 54;
    std::fwrite(header, 1, 14, f);

    uint8_t info[40] = {0};
    info[0] = 40;
    info[4] = static_cast<uint8_t>(width);
    info[5] = static_cast<uint8_t>(width >> 8);
    info[6] = static_cast<uint8_t>(width >> 16);
    info[7] = static_cast<uint8_t>(width >> 24);
    info[8] = static_cast<uint8_t>(height);
    info[9] = static_cast<uint8_t>(height >> 8);
    info[10] = static_cast<uint8_t>(height >> 16);
    info[11] = static_cast<uint8_t>(height >> 24);
    info[12] = 1;
    info[14] = 24;
    std::fwrite(info, 1, 40, f);

    std::vector<uint8_t> row(row_bytes, 0);
    for (int32_t y = static_cast<int32_t>(height) - 1; y >= 0; --y) {
        for (uint32_t x = 0; x < width; ++x) {
            const uint8_t* p = rgba + (static_cast<uint32_t>(y) * width + x) * 4;
            row[x * 3 + 0] = p[2];
            row[x * 3 + 1] = p[1];
            row[x * 3 + 2] = p[0];
        }
        std::fwrite(row.data(), 1, row_bytes, f);
    }
    std::fclose(f);
    return true;
}

static bool stitchHorizontalRGBA(uint32_t width, uint32_t height,
                                 const uint8_t* left, const uint8_t* right,
                                 std::vector<uint8_t>& out_rgba) {
    if (!left || !right || width == 0 || height == 0) {
        return false;
    }
    out_rgba.resize(static_cast<size_t>(width) * 2u * static_cast<size_t>(height) * 4u);
    for (uint32_t y = 0; y < height; ++y) {
        const size_t row = static_cast<size_t>(y) * static_cast<size_t>(width) * 4u;
        const size_t dst = static_cast<size_t>(y) * static_cast<size_t>(width) * 2u * 4u;
        std::memcpy(out_rgba.data() + dst, left + row, static_cast<size_t>(width) * 4u);
        std::memcpy(out_rgba.data() + dst + static_cast<size_t>(width) * 4u, right + row,
                    static_cast<size_t>(width) * 4u);
    }
    return true;
}

static std::string readFile(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return {};
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

static std::vector<std::string> listTestFiles(const fs::path& dir) {
    std::vector<std::string> files;
    std::error_code ec;
    if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) {
        return files;
    }
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (entry.path().extension() == ".html") {
            files.push_back(entry.path().filename().string());
        }
    }
    std::sort(files.begin(), files.end());
    return files;
}

static fs::path resolveHtmlPath(const char* html_file, const fs::path& exe_dir) {
    fs::path p(html_file);
    std::error_code ec;
    if (fs::exists(p, ec)) {
        return p;
    }
    if (!p.is_absolute()) {
        if (!exe_dir.empty()) {
            fs::path e1 = exe_dir / p;
            if (fs::exists(e1, ec)) return e1;
            fs::path e2 = exe_dir / "data" / p;
            if (fs::exists(e2, ec)) return e2;
        }
        fs::path c1 = fs::path("zig-out/bin") / p;
        if (fs::exists(c1, ec)) return c1;
        fs::path c2 = fs::path("zig-out/bin/data") / p;
        if (fs::exists(c2, ec)) return c2;
        fs::path c3 = fs::path("examples/data") / p;
        if (fs::exists(c3, ec)) return c3;
    }
    return p;
}

static uint32_t parseU32OrDefault(const char* s, uint32_t default_value) {
    if (!s || !*s) return default_value;
    char* end = nullptr;
    unsigned long v = std::strtoul(s, &end, 10);
    if (end == s || *end != '\0') return default_value;
    if (v > 0xFFFFFFFFu) return default_value;
    return static_cast<uint32_t>(v);
}

static uint32_t parseEnvU32(const char* name, uint32_t default_value) {
    if (const char* s = std::getenv(name)) {
        unsigned v = 0;
        if (std::sscanf(s, "%u", &v) == 1) {
            return static_cast<uint32_t>(v);
        }
    }
    return default_value;
}

static int frameIndexWidth(uint32_t frames) {
    if (frames <= 1) return 1;
    return static_cast<int>(std::to_string(frames - 1).size());
}

static fs::path getFrameOutputPath(const std::string& output_file, const std::string& html_stem,
                                   uint32_t frame_index, uint32_t frames) {
    fs::path out_path(output_file);
    if (frames <= 1) return out_path;

    const int pad = frameIndexWidth(frames);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%0*u", pad, static_cast<unsigned>(frame_index));
    const std::string suffix = std::string("_f") + buf;

    std::error_code ec;
    bool treat_as_dir = false;
    if (!output_file.empty()) {
        char last = output_file.back();
        if (last == '/' || last == '\\') {
            treat_as_dir = true;
        }
    }
    if (fs::exists(out_path, ec) && fs::is_directory(out_path, ec)) {
        treat_as_dir = true;
    }
    if (!out_path.has_extension()) {
        treat_as_dir = true;
    }

    const std::string ext = out_path.has_extension() ? out_path.extension().string() : ".bmp";
    if (treat_as_dir) {
        return out_path / fs::path(html_stem + suffix + ext);
    }

    fs::path parent = out_path.parent_path();
    const std::string base = out_path.stem().string();
    return parent / fs::path(base + suffix + ext);
}

static fs::path resolveStitchedBMPPath(const std::string& stitch_output_path,
                                       const std::string& output_file) {
    if (!stitch_output_path.empty()) {
        return fs::path(stitch_output_path);
    }
    fs::path of(output_file);
    std::error_code ec;
    if (of.has_extension() && !fs::is_directory(of, ec)) {
        return of;
    }
    const std::string ext = of.has_extension() ? of.extension().string() : ".bmp";
    return of.parent_path() / fs::path(of.stem().string() + "_stitched" + ext);
}

static void ensureParentDir(const fs::path& p) {
    std::error_code ec;
    fs::path parent = p.parent_path();
    if (!parent.empty()) {
        fs::create_directories(parent, ec);
    }
}

struct CallAfterFrame0Spec {
    std::string export_name;
    std::vector<std::string> str_storage;
    std::vector<dong_script_arg_t> args;
};

static bool parseCallAfterFrame0Spec(const std::string& raw, CallAfterFrame0Spec& out) {
    out = CallAfterFrame0Spec{};
    if (raw.empty()) return false;
    const size_t colon = raw.find(':');
    out.export_name = (colon == std::string::npos) ? raw : raw.substr(0, colon);
    if (out.export_name.empty()) return false;
    if (colon == std::string::npos || colon + 1 >= raw.size()) {
        return true;
    }

    const std::string arg_str = raw.substr(colon + 1);
    std::vector<std::string> tokens;
    size_t start = 0;
    while (start <= arg_str.size()) {
        size_t end = arg_str.find(',', start);
        if (end == std::string::npos) end = arg_str.size();
        tokens.push_back(arg_str.substr(start, end - start));
        if (end == arg_str.size()) break;
        start = end + 1;
    }

    out.str_storage.reserve(tokens.size());
    out.args.reserve(tokens.size());
    for (const auto& tok : tokens) {
        if (tok.empty()) continue;
        dong_script_arg_t a{};
        if (tok == "true" || tok == "false") {
            a.kind = DONG_SCRIPT_ARG_BOOL;
            a.bool_val = (tok == "true") ? 1 : 0;
        } else if (tok.rfind("str:", 0) == 0) {
            out.str_storage.push_back(tok.substr(4));
            a.kind = DONG_SCRIPT_ARG_UTF8;
            a.utf8_str = out.str_storage.back().c_str();
        } else if (tok.find('.') != std::string::npos) {
            char* endptr = nullptr;
            double v = std::strtod(tok.c_str(), &endptr);
            if (endptr && endptr != tok.c_str() && *endptr == '\0') {
                a.kind = DONG_SCRIPT_ARG_F64;
                a.f64_val = v;
            } else {
                out.str_storage.push_back(tok);
                a.kind = DONG_SCRIPT_ARG_UTF8;
                a.utf8_str = out.str_storage.back().c_str();
            }
        } else {
            char* endptr = nullptr;
            long long v = std::strtoll(tok.c_str(), &endptr, 0);
            if (endptr && endptr != tok.c_str() && *endptr == '\0') {
                if (v >= INT32_MIN && v <= INT32_MAX) {
                    a.kind = DONG_SCRIPT_ARG_I32;
                    a.i32_val = static_cast<int32_t>(v);
                } else {
                    a.kind = DONG_SCRIPT_ARG_I64;
                    a.i64_val = static_cast<int64_t>(v);
                }
            } else {
                out.str_storage.push_back(tok);
                a.kind = DONG_SCRIPT_ARG_UTF8;
                a.utf8_str = out.str_storage.back().c_str();
            }
        }
        out.args.push_back(a);
    }
    return true;
}

static uint32_t getClickFrameIndex(uint32_t total_frames) {
    if (total_frames <= 1) return 0;
    return parseEnvU32("DONG_TEST_CLICK_FRAME", 1);
}

static void injectSyntheticKeys(dong_engine_t* engine, uint32_t frame_index, uint32_t total_frames) {
    if (!engine) return;
    if (const char* keys = std::getenv("DONG_TEST_KEYS")) {
        const uint32_t key_frame = (total_frames <= 1) ? 0 : parseEnvU32("DONG_TEST_KEY_FRAME", 1);
        if (frame_index != key_frame) return;

        // Format: "13;264;..." (dong_key_code_t values)
        std::string s(keys);
        size_t start = 0;
        while (start < s.size()) {
            size_t end = s.find(';', start);
            if (end == std::string::npos) end = s.size();
            std::string token = s.substr(start, end - start);
            unsigned long key = std::strtoul(token.c_str(), nullptr, 0);
            if (key > 0) {
                std::fprintf(stderr, "[TestKey] Injecting key=%lu\n", key);
                dong_engine_send_key(engine, static_cast<uint32_t>(key), 1);
                dong_engine_send_key(engine, static_cast<uint32_t>(key), 0);
            }
            start = end + 1;
        }
    }
}

static void injectSyntheticInputs(dong_engine_t* engine, uint32_t frame_index, uint32_t total_frames) {
    if (!engine) return;

    const uint32_t click_frame = getClickFrameIndex(total_frames);
    if (frame_index == click_frame) {
        if (const char* seq = std::getenv("DONG_TEST_CLICKS")) {
            std::string s(seq);
            size_t start = 0;
            while (start < s.size()) {
                size_t end = s.find(';', start);
                if (end == std::string::npos) end = s.size();
                std::string token = s.substr(start, end - start);
                int x = 0, y = 0, button = 1;
                if (std::sscanf(token.c_str(), "%d,%d,%d", &x, &y, &button) >= 2) {
                    std::fprintf(stderr, "[TestClick] Injecting click at (%d, %d) button=%d\n", x, y, button);
                    dong_engine_send_mouse_move(engine, x, y);
                    dong_engine_send_mouse_button(engine, button, 1);
                    dong_engine_send_mouse_button(engine, button, 0);
                }
                start = end + 1;
            }
        } else if (const char* s = std::getenv("DONG_TEST_CLICK")) {
            int x = 0, y = 0, button = 1;
            if (std::sscanf(s, "%d,%d,%d", &x, &y, &button) >= 2) {
                std::fprintf(stderr, "[TestClick] Injecting click at (%d, %d) button=%d\n", x, y, button);
                dong_engine_send_mouse_move(engine, x, y);
                dong_engine_send_mouse_button(engine, button, 1);
                dong_engine_send_mouse_button(engine, button, 0);
            }
        }
    }

    if (frame_index > 0) {
        if (const char* s = std::getenv("DONG_TEST_WHEEL")) {
            int x = 0, y = 0;
            float dy = 0.0f;
            if (std::sscanf(s, "%d,%d,%f", &x, &y, &dy) == 3) {
                dong_engine_send_mouse_move(engine, x, y);
                dong_engine_send_mouse_wheel(engine, 0.0f, dy);
            }
        }
    }

    injectSyntheticKeys(engine, frame_index, total_frames);
}

static void printUsage(const char* prog, const fs::path& exe_dir) {
    std::fprintf(
        stderr,
        "Usage:\n"
        "  %s <html_file> [output.bmp] [width] [height] [frames]\n"
        "Options:\n"
        "  --frames N                         Render N frames\n"
        "  --frame-ms MS                      Sleep MS milliseconds between frames\n"
        "  --no-update                        Skip engine updates after frame 0\n"
        "  --call-after-frame0 EXPORT[:ARGS]  Call exported tsfg function after frame 0 (repeatable)\n"
        "  --call-repeat N                    Repeat each --call-after-frame0 call N times\n"
        "  --zero-gc-frames N                 Run N consecutive offscreen ticks after frame 0\n"
        "  --stitch-horizontal                Stitch 2 frames side-by-side\n"
        "  --stitch-output PATH               Override stitched BMP output path\n"
        "\n"
        "Test input injection (env vars):\n"
        "  DONG_TEST_CLICK=x,y[,button]\n"
        "  DONG_TEST_CLICKS=x1,y1[,...];x2,y2[,...]\n"
        "  DONG_TEST_CLICK_FRAME=N (default: 1; forced to 0 when frames==1)\n"
        "  DONG_TEST_WHEEL=x,y,dy (injects on frame_index > 0)\n"
        "  DONG_TEST_KEYS=k1[;k2...] (dong_key_code_t values)\n"
        "  DONG_TEST_KEY_FRAME=N (default: 1; forced to 0 when frames==1)\n"
        "  DONG_TEXT_RENDERER=auto|slug|msdf\n",
        prog);

    auto files = listTestFiles("data/tests");
    if (files.empty()) files = listTestFiles("zig-out/bin/data/tests");
    if (files.empty() && !exe_dir.empty()) files = listTestFiles(exe_dir / "data/tests");
    if (!files.empty()) {
        std::fprintf(stderr, "\nAvailable test files in data/tests/:\n");
        for (const auto& f : files) {
            std::fprintf(stderr, "  - data/tests/%s\n", f.c_str());
        }
    }
}

int main(int argc, char** argv) {
    const fs::path exe_dir = getExeDir();

    if (argc < 2) {
        printUsage(argv[0], exe_dir);
        return 1;
    }

    std::string html_arg = argv[1];
    if (html_arg == "-h" || html_arg == "--help") {
        printUsage(argv[0], exe_dir);
        return 0;
    }

    std::string output_file = "zig-out/tmp/render_test.bmp";
    bool output_specified = false;
    uint32_t width = 800;
    uint32_t height = 600;
    uint32_t frames = 1;
    uint32_t frame_ms = 0;
    bool do_update = true;
    std::vector<std::string> call_after_frame0_list;
    uint32_t call_repeat = 1;
    uint32_t zero_gc_frames = 0;
    bool stitch_horizontal = false;
    std::string stitch_output_path;

    int positional_index = 0;
    for (int i = 2; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "-h" || a == "--help") {
            printUsage(argv[0], exe_dir);
            return 0;
        }
        if (a == "--no-update") {
            do_update = false;
            continue;
        }
        if (a == "--frames") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "ERROR: --frames requires a value\n");
                return 1;
            }
            frames = parseU32OrDefault(argv[++i], frames);
            continue;
        }
        if (a == "--frame-ms") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "ERROR: --frame-ms requires a value\n");
                return 1;
            }
            frame_ms = parseU32OrDefault(argv[++i], frame_ms);
            continue;
        }
        if (a == "--call-after-frame0") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "ERROR: --call-after-frame0 requires <export>[:args]\n");
                return 1;
            }
            call_after_frame0_list.push_back(argv[++i]);
            continue;
        }
        if (a == "--call-repeat") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "ERROR: --call-repeat requires a positive integer\n");
                return 1;
            }
            call_repeat = parseU32OrDefault(argv[++i], 1);
            if (call_repeat == 0) call_repeat = 1;
            continue;
        }
        if (a == "--zero-gc-frames") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "ERROR: --zero-gc-frames requires a count\n");
                return 1;
            }
            zero_gc_frames = parseU32OrDefault(argv[++i], 0);
            continue;
        }
        if (a == "--stitch-horizontal") {
            stitch_horizontal = true;
            continue;
        }
        if (a == "--stitch-output") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "ERROR: --stitch-output requires a path\n");
                return 1;
            }
            stitch_output_path = argv[++i];
            continue;
        }

        switch (positional_index) {
            case 0:
                output_file = a;
                output_specified = true;
                break;
            case 1:
                width = parseU32OrDefault(argv[i], width);
                break;
            case 2:
                height = parseU32OrDefault(argv[i], height);
                break;
            case 3:
                frames = parseU32OrDefault(argv[i], frames);
                break;
            default:
                std::fprintf(stderr, "ERROR: Too many positional arguments: %s\n", a.c_str());
                return 1;
        }
        positional_index++;
    }

    if (width == 0 || height == 0 || frames == 0) {
        std::fprintf(stderr, "ERROR: invalid dimensions or frames\n");
        return 1;
    }
    const bool has_after_frame0 = !call_after_frame0_list.empty() || zero_gc_frames > 0;
    if (has_after_frame0 && frames == 1) {
        frames = 2;
        std::fprintf(stderr, "[Config] --call-after-frame0/--zero-gc-frames: frames set to 2\n");
    }
    if (stitch_horizontal && frames != 2) {
        std::fprintf(stderr, "ERROR: --stitch-horizontal requires exactly 2 frames (got %u)\n", frames);
        return 1;
    }
    if (has_after_frame0 && !do_update) {
        std::fprintf(stderr, "ERROR: --call-after-frame0/--zero-gc-frames is incompatible with --no-update\n");
        return 1;
    }

    if (!output_specified && !exe_dir.empty()) {
        std::error_code ec;
        if (fs::exists(exe_dir / "data", ec)) {
            output_file = (exe_dir / ".." / "tmp" / "render_test.bmp").lexically_normal().string();
        }
    }

    const fs::path html_path = resolveHtmlPath(html_arg.c_str(), exe_dir);
    const std::string html_content = readFile(html_path);
    if (html_content.empty()) {
        std::fprintf(stderr, "ERROR: cannot read HTML: %s\n", html_path.string().c_str());
        return 1;
    }
    const std::string html_stem = html_path.stem().string();

    std::vector<CallAfterFrame0Spec> call_specs;
    call_specs.reserve(call_after_frame0_list.size());
    for (const auto& raw_spec : call_after_frame0_list) {
        CallAfterFrame0Spec spec{};
        if (!parseCallAfterFrame0Spec(raw_spec, spec)) {
            std::fprintf(stderr, "ERROR: invalid --call-after-frame0 spec: %s\n", raw_spec.c_str());
            return 1;
        }
        call_specs.push_back(std::move(spec));
    }

    if (gpuPlatformInit() != GPU_SUCCESS) {
        std::fprintf(stderr, "ERROR: gpuPlatformInit failed\n");
        return 1;
    }

    GpuDevice device = nullptr;
    GpuDeviceDesc dev_desc{};
    dev_desc.appName = "html_render_test";
    if (gpuCreateDevice(&dev_desc, &device) != GPU_SUCCESS) {
        std::fprintf(stderr, "ERROR: gpuCreateDevice failed\n");
        gpuPlatformShutdown();
        return 1;
    }

    GpuWindow window = nullptr;
    GpuWindowDesc win_desc{};
    win_desc.title = "html_render_test";
    win_desc.width = 1;
    win_desc.height = 1;
    win_desc.vsync = false;
    if (gpuCreateWindow(&win_desc, &window) != GPU_SUCCESS) {
        std::fprintf(stderr, "ERROR: gpuCreateWindow failed\n");
        gpuDestroyDevice(device);
        gpuPlatformShutdown();
        return 1;
    }

    DongGPUDriver* driver = dong_gpu_backend_create_driver();
    if (!driver) {
        std::fprintf(stderr, "ERROR: dong_gpu_backend_create_driver failed\n");
        gpuDestroyWindow(window);
        gpuDestroyDevice(device);
        gpuPlatformShutdown();
        return 1;
    }

    dong_gpu_driver_set_external_device(driver, device, 0);
    dong_gpu_driver_set_embedded_mode(driver, 0);
    if (!dong_gpu_driver_initialize(driver)) {
        std::fprintf(stderr, "ERROR: dong_gpu_driver_initialize failed\n");
        dong_gpu_backend_destroy_driver(driver);
        gpuDestroyWindow(window);
        gpuDestroyDevice(device);
        gpuPlatformShutdown();
        return 1;
    }

    DongPlatform* platform = dong_platform_get();
    dong_platform_set_gpu_driver(platform, driver);

    DongImageDecoder* image_decoder = dong_gpu_image_decoder_create();
    if (image_decoder) {
        dong_platform_set_image_decoder(platform, image_decoder);
    }

    const std::string resource_root = fs::absolute(html_path).parent_path().string();
    dong_gpu_set_resource_root(driver, resource_root.c_str());

    dong_engine_desc_t desc{};
    desc.api_version = DONG_API_VERSION;
    desc.plugin_api_version = DONG_PLUGIN_API_VERSION;
    desc.width = width;
    desc.height = height;

    dong_engine_t* engine = nullptr;
    auto shutdown_all = [&]() {
        if (engine) {
            dong_engine_destroy(engine);
            engine = nullptr;
        }
        if (image_decoder) {
            dong_platform_set_image_decoder(platform, nullptr);
            dong_gpu_image_decoder_destroy(image_decoder);
            image_decoder = nullptr;
        }
        dong_platform_set_gpu_driver(platform, nullptr);
        dong_gpu_driver_shutdown(driver);
        dong_gpu_backend_destroy_driver(driver);
        gpuDestroyWindow(window);
        gpuDestroyDevice(device);
        gpuPlatformShutdown();
    };

    if (dong_engine_create(&desc, &engine) != DONG_OK || !engine) {
        std::fprintf(stderr, "ERROR: dong_engine_create failed\n");
        shutdown_all();
        return 1;
    }

    if (!resource_root.empty()) {
        (void)dong_engine_set_resource_root(engine, resource_root.c_str());
    }
    if (dong_engine_set_gpu(engine, device, window) != DONG_OK) {
        std::fprintf(stderr, "ERROR: dong_engine_set_gpu failed\n");
        shutdown_all();
        return 1;
    }

    // Apply text renderer mode from environment variable
    if (const char* tr_env = std::getenv("DONG_TEXT_RENDERER")) {
        std::string tr_val(tr_env);
        while (!tr_val.empty() && (tr_val.back() == ' ' || tr_val.back() == '\t')) {
            tr_val.pop_back();
        }
        std::transform(tr_val.begin(), tr_val.end(), tr_val.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

        dong_text_renderer_mode_t tr_mode = DONG_TEXT_RENDERER_AUTO;
        if (tr_val == "slug") {
            tr_mode = DONG_TEXT_RENDERER_SLUG;
        } else if (tr_val == "msdf") {
            tr_mode = DONG_TEXT_RENDERER_MSDF;
        }
        dong_engine_set_text_renderer_mode(engine, tr_mode);
        std::fprintf(stderr, "[Config] Text renderer mode: %s (from DONG_TEXT_RENDERER='%s')\n",
                     tr_mode == DONG_TEXT_RENDERER_SLUG ? "Slug" :
                     tr_mode == DONG_TEXT_RENDERER_MSDF ? "MSDF" : "Auto",
                     tr_val.c_str());
    }

    if (dong_engine_load_html(engine, html_content.c_str()) != DONG_OK) {
        std::fprintf(stderr, "ERROR: dong_engine_load_html failed\n");
        shutdown_all();
        return 1;
    }

    DongGPUTextureDesc tex_desc{};
    tex_desc.width = width;
    tex_desc.height = height;
    tex_desc.format = DONG_GPU_TEXTURE_FORMAT_RGBA8_UNORM;
    tex_desc.usage = DONG_GPU_TEXTURE_USAGE_COLOR_TARGET | DONG_GPU_TEXTURE_USAGE_SAMPLER |
                     DONG_GPU_TEXTURE_USAGE_TRANSFER_SRC;
    tex_desc.mip_levels = 1;
    tex_desc.debug_name = "html_render_test_rt";
    DongGPUTexture rt = dong_gpu_create_texture(driver, &tex_desc);
    if (!rt) {
        std::fprintf(stderr, "ERROR: create offscreen texture failed\n");
        shutdown_all();
        return 1;
    }

    std::vector<uint8_t> pixels(static_cast<size_t>(width) * static_cast<size_t>(height) * 4u);
    std::vector<uint8_t> pixels_frame0;
    const void* cached_cmd_list = nullptr;
    const bool need_stitch = stitch_horizontal && frames == 2;
    uint32_t frames_saved = 0;
    int exit_code = 0;

    for (uint32_t fi = 0; fi < frames; ++fi) {
        injectSyntheticInputs(engine, fi, frames);

        if (!dong_gpu_begin_frame_offscreen(driver, rt, width, height)) {
            std::fprintf(stderr, "ERROR: begin_frame_offscreen failed (frame=%u)\n", fi);
            exit_code = 1;
            break;
        }
        dong_gpu_prepare_resources(driver, nullptr);
        if (do_update || !cached_cmd_list) {
            if (dong_engine_tick(engine) != DONG_OK) {
                std::fprintf(stderr, "WARN: dong_engine_tick returned error (frame=%u)\n", fi);
            }
            if (!do_update) {
                cached_cmd_list = dong_engine_get_command_list(engine);
            }
        } else {
            (void)dong_gpu_execute(driver, cached_cmd_list);
        }
        dong_gpu_end_frame_offscreen(driver);
        dong_gpu_wait_for_gpu(driver);

        if (dong_gpu_backend_readback_texture_rgba(driver, rt, width, height, pixels.data(), pixels.size()) != 0) {
            std::fprintf(stderr, "ERROR: texture readback failed (frame=%u)\n", fi);
            exit_code = 1;
            break;
        }

        const fs::path out_path = getFrameOutputPath(output_file, html_stem, fi, frames);
        ensureParentDir(out_path);
        if (!writeBMP(out_path.string().c_str(), width, height, pixels.data())) {
            std::fprintf(stderr, "ERROR: write BMP failed: %s\n", out_path.string().c_str());
            exit_code = 1;
            break;
        }
        frames_saved = fi + 1;
        std::fprintf(stderr, "[html_render_test] wrote %s (%ux%u)\n", out_path.string().c_str(), width, height);

        if (need_stitch && fi == 0) {
            pixels_frame0 = pixels;
        }

        if (fi == 0 && !call_specs.empty()) {
            cached_cmd_list = nullptr;
            for (const auto& call_spec : call_specs) {
                int64_t last_ret = 0;
                uint32_t ok_count = 0;
                uint32_t fail_count = 0;
                const uint64_t gc_before = dong_engine_get_gc_alloc_count(engine);
                for (uint32_t rep = 0; rep < call_repeat; ++rep) {
                    int64_t call_ret = 0;
                    dong_result_t call_rc = dong_engine_call_tsfg(
                        engine,
                        call_spec.export_name.c_str(),
                        call_spec.args.empty() ? nullptr : call_spec.args.data(),
                        static_cast<uint32_t>(call_spec.args.size()),
                        &call_ret);
                    if (call_rc == DONG_OK) {
                        ok_count++;
                        last_ret = call_ret;
                    } else {
                        fail_count++;
                        if (call_repeat == 1 || rep == 0) {
                            std::fprintf(stderr, "WARN: dong_engine_call_tsfg('%s') after frame 0 returned %d\n",
                                         call_spec.export_name.c_str(), static_cast<int>(call_rc));
                        }
                    }
                }
                const uint64_t gc_after = dong_engine_get_gc_alloc_count(engine);
                if (call_repeat == 1) {
                    if (ok_count > 0) {
                        std::fprintf(stderr, "[Call] '%s' returned %lld (gcAllocDelta=%llu)\n",
                                     call_spec.export_name.c_str(),
                                     static_cast<long long>(last_ret),
                                     static_cast<unsigned long long>(gc_after - gc_before));
                    }
                } else {
                    std::fprintf(stderr, "[CallRepeat] '%s' x %u ok=%u fail=%u lastRet=%lld totalGcAllocDelta=%llu\n",
                                 call_spec.export_name.c_str(),
                                 call_repeat,
                                 ok_count,
                                 fail_count,
                                 static_cast<long long>(last_ret),
                                 static_cast<unsigned long long>(gc_after - gc_before));
                }
            }
        }

        if (fi == 0 && zero_gc_frames > 0) {
            cached_cmd_list = nullptr;
            const uint64_t gc_before = dong_engine_get_gc_alloc_count(engine);
            uint32_t tick_ok = 0;
            for (uint32_t zf = 0; zf < zero_gc_frames; ++zf) {
                if (!dong_gpu_begin_frame_offscreen(driver, rt, width, height)) {
                    std::fprintf(stderr, "ERROR: begin_frame_offscreen failed during zero-gc loop at frame %u\n", zf);
                    break;
                }
                dong_gpu_prepare_resources(driver, nullptr);
                if (dong_engine_tick(engine) == DONG_OK) {
                    tick_ok++;
                }
                dong_gpu_end_frame_offscreen(driver);
            }
            dong_gpu_wait_for_gpu(driver);
            const uint64_t gc_after = dong_engine_get_gc_alloc_count(engine);
            std::fprintf(stderr, "[ZeroGcFrames] %u/%u frame ticks complete (totalGcAllocDelta=%llu)\n",
                         tick_ok,
                         zero_gc_frames,
                         static_cast<unsigned long long>(gc_after - gc_before));
        }

        if (frame_ms > 0 && fi + 1 < frames) {
            std::this_thread::sleep_for(std::chrono::milliseconds(frame_ms));
        }
    }

    if (exit_code == 0 && need_stitch && frames_saved == 2 && pixels_frame0.size() == pixels.size()) {
        std::vector<uint8_t> stitched;
        if (stitchHorizontalRGBA(width, height, pixels_frame0.data(), pixels.data(), stitched)) {
            const fs::path sp = resolveStitchedBMPPath(stitch_output_path, output_file);
            ensureParentDir(sp);
            if (!writeBMP(sp.string().c_str(), width * 2, height, stitched.data())) {
                std::fprintf(stderr, "ERROR: Failed to write stitched BMP: %s\n", sp.string().c_str());
                exit_code = 1;
            } else {
                std::fprintf(stderr, "[Stitch] %s (%ux%u)\n", sp.string().c_str(), width * 2, height);
            }
        }
    }

    dong_gpu_destroy_texture(driver, rt);
    shutdown_all();
    return exit_code;
}
