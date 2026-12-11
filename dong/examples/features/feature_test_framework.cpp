#include "feature_test_framework.hpp"

#include <dong.h>
#include <dong_platform.h>
#include <dong_gpu_driver.h>
#include <dong_gpu_backend_driver.h>
#include <dong_gpu_image_decoder.h>
#include <dong_ui_graph.h>

#include "gpu/gpu.h"
#include "gpu/platform/gpu_platform.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>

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

namespace dong::test {

// Static renderer state (in-dreaming/gpu native)
static bool s_platform_ready = false;
static GpuDevice s_device = nullptr;
static GpuWindow s_window = nullptr;
static DongGPUDriver* s_driver = nullptr;
static DongImageDecoder* s_image_decoder = nullptr;
static DongGPUTexture s_offscreen_texture = nullptr;
static int s_offscreen_w = 0;
static int s_offscreen_h = 0;
static dong_engine_t* s_engine = nullptr;
static int s_current_width = 0;
static int s_current_height = 0;

FeatureTestRunner::FeatureTestRunner() = default;

FeatureTestRunner::~FeatureTestRunner() {
    cleanupRenderer();
}

void FeatureTestRunner::addTest(const FeatureTestCase& test) {
    tests_.push_back(test);
}

void FeatureTestRunner::addTests(const std::vector<FeatureTestCase>& tests) {
    tests_.insert(tests_.end(), tests.begin(), tests.end());
}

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

static std::string findResourceRoot() {
    std::vector<fs::path> candidates;
    candidates.emplace_back("data/tests");
    candidates.emplace_back("zig-out/bin/data/tests");
    candidates.emplace_back("examples/data/tests");

    const fs::path exe_dir = getExeDir();
    if (!exe_dir.empty()) {
        candidates.emplace_back(exe_dir / "data/tests");
        candidates.emplace_back(exe_dir / "../data/tests");
        candidates.emplace_back(exe_dir / "../../examples/data/tests");
    }

    std::error_code ec;
    for (const auto& p : candidates) {
        if (fs::exists(p, ec) && fs::is_directory(p, ec)) {
            return p.lexically_normal().string();
        }
    }

    return std::string();
}

static DongGPUTexture ensureOffscreenTexture(DongGPUDriver* driver, int width, int height) {
    if (!driver || width <= 0 || height <= 0) return nullptr;

    if (s_offscreen_texture && s_offscreen_w == width && s_offscreen_h == height) {
        return s_offscreen_texture;
    }

    if (s_offscreen_texture) {
        dong_gpu_destroy_texture(driver, s_offscreen_texture);
        s_offscreen_texture = nullptr;
    }

    DongGPUTextureDesc desc{};
    desc.width = static_cast<uint32_t>(width);
    desc.height = static_cast<uint32_t>(height);
    desc.format = DONG_GPU_TEXTURE_FORMAT_RGBA8_UNORM;
    desc.usage = DONG_GPU_TEXTURE_USAGE_COLOR_TARGET |
                 DONG_GPU_TEXTURE_USAGE_SAMPLER |
                 DONG_GPU_TEXTURE_USAGE_TRANSFER_SRC;
    desc.mip_levels = 1;
    desc.debug_name = "feature_test_rt";

    s_offscreen_texture = dong_gpu_create_texture(driver, &desc);
    if (!s_offscreen_texture) {
        std::fprintf(stderr, "ERROR: Failed to create offscreen texture (%dx%d)\n", width, height);
        return nullptr;
    }

    s_offscreen_w = width;
    s_offscreen_h = height;
    return s_offscreen_texture;
}

static bool ensureEngineInitialized(int width, int height) {
    if (s_engine && s_driver && s_device && s_window) {
        return true;
    }

    if (!s_platform_ready) {
        if (gpuPlatformInit() != GPU_SUCCESS) {
            std::fprintf(stderr, "ERROR: gpuPlatformInit failed\n");
            return false;
        }
        s_platform_ready = true;
    }

    if (!s_device) {
        GpuDeviceDesc dev_desc{};
        dev_desc.appName = "dong_feature_tests";
        if (gpuCreateDevice(&dev_desc, &s_device) != GPU_SUCCESS || !s_device) {
            std::fprintf(stderr, "ERROR: gpuCreateDevice failed\n");
            return false;
        }
    }

    if (!s_window) {
        GpuWindowDesc win_desc{};
        win_desc.title = "Feature Test";
        win_desc.width = 1;
        win_desc.height = 1;
        win_desc.vsync = false;
        if (gpuCreateWindow(&win_desc, &s_window) != GPU_SUCCESS || !s_window) {
            std::fprintf(stderr, "ERROR: gpuCreateWindow failed\n");
            return false;
        }
    }

    if (!s_driver) {
        s_driver = dong_gpu_backend_create_driver();
        if (!s_driver) {
            std::fprintf(stderr, "ERROR: dong_gpu_backend_create_driver failed\n");
            return false;
        }
        dong_gpu_driver_set_external_device(s_driver, s_device, 0);
        dong_gpu_driver_set_embedded_mode(s_driver, 0);
        if (!dong_gpu_driver_initialize(s_driver)) {
            std::fprintf(stderr, "ERROR: dong_gpu_driver_initialize failed\n");
            dong_gpu_backend_destroy_driver(s_driver);
            s_driver = nullptr;
            return false;
        }
        DongPlatform* platform = dong_platform_get();
        dong_platform_set_gpu_driver(platform, s_driver);

        s_image_decoder = dong_gpu_image_decoder_create();
        if (s_image_decoder) {
            dong_platform_set_image_decoder(platform, s_image_decoder);
        }
    }

    dong_engine_desc_t desc{};
    desc.api_version = DONG_API_VERSION;
    desc.plugin_api_version = DONG_PLUGIN_API_VERSION;
    desc.width = static_cast<uint32_t>(width);
    desc.height = static_cast<uint32_t>(height);

    if (dong_engine_create(&desc, &s_engine) != DONG_OK || !s_engine) {
        std::fprintf(stderr, "ERROR: dong_engine_create failed\n");
        return false;
    }

    if (dong_engine_set_gpu(s_engine, s_device, s_window) != DONG_OK) {
        std::fprintf(stderr, "ERROR: dong_engine_set_gpu failed\n");
        dong_engine_destroy(s_engine);
        s_engine = nullptr;
        return false;
    }

    s_current_width = width;
    s_current_height = height;

    const std::string root = findResourceRoot();
    if (!root.empty()) {
        dong_gpu_set_resource_root(s_driver, root.c_str());
        (void)dong_engine_set_resource_root(s_engine, root.c_str());
    }

    return true;
}

bool FeatureTestRunner::initializeRenderer(int width, int height) {
    cleanupRenderer();
    return ensureEngineInitialized(width, height);
}

void FeatureTestRunner::cleanupRenderer() {
    if (s_offscreen_texture && s_driver) {
        dong_gpu_destroy_texture(s_driver, s_offscreen_texture);
        s_offscreen_texture = nullptr;
    }
    if (s_engine) {
        dong_engine_destroy(s_engine);
        s_engine = nullptr;
    }
    DongPlatform* platform = dong_platform_get();
    if (s_image_decoder) {
        if (platform) dong_platform_set_image_decoder(platform, nullptr);
        dong_gpu_image_decoder_destroy(s_image_decoder);
        s_image_decoder = nullptr;
    }
    if (s_driver) {
        if (platform) dong_platform_set_gpu_driver(platform, nullptr);
        dong_gpu_driver_shutdown(s_driver);
        dong_gpu_backend_destroy_driver(s_driver);
        s_driver = nullptr;
    }
    if (s_window) {
        gpuDestroyWindow(s_window);
        s_window = nullptr;
    }
    if (s_device) {
        gpuDestroyDevice(s_device);
        s_device = nullptr;
    }
    if (s_platform_ready) {
        gpuPlatformShutdown();
        s_platform_ready = false;
    }
    s_current_width = 0;
    s_current_height = 0;
    s_offscreen_w = 0;
    s_offscreen_h = 0;
}

bool FeatureTestRunner::renderToPixels(const std::string& html, int width, int height,
                                       std::vector<uint8_t>& pixels) {
    if (width <= 0 || height <= 0) {
        return false;
    }
    if (!ensureEngineInitialized(width, height)) {
        return false;
    }

    if (s_current_width != width || s_current_height != height) {
        dong_engine_resize(s_engine, static_cast<uint32_t>(width), static_cast<uint32_t>(height));
        s_current_width = width;
        s_current_height = height;
    }

    if (dong_engine_load_html(s_engine, html.c_str()) != DONG_OK) {
        return false;
    }

    DongGPUTexture target = ensureOffscreenTexture(s_driver, width, height);
    if (!target) {
        return false;
    }

    const uint32_t uw = static_cast<uint32_t>(width);
    const uint32_t uh = static_cast<uint32_t>(height);

    if (!dong_gpu_begin_frame_offscreen(s_driver, target, uw, uh)) {
        return false;
    }
    dong_gpu_prepare_resources(s_driver, nullptr);
    if (dong_engine_tick(s_engine) != DONG_OK) {
        dong_gpu_end_frame_offscreen(s_driver);
        return false;
    }
    dong_gpu_end_frame_offscreen(s_driver);
    dong_gpu_wait_for_gpu(s_driver);

    pixels.assign(static_cast<size_t>(uw) * static_cast<size_t>(uh) * 4u, 0);
    return dong_gpu_backend_readback_texture_rgba(s_driver, target, uw, uh, pixels.data(), pixels.size()) == 0;
}

bool FeatureTestRunner::saveBMP(const std::string& path, int width, int height, const uint8_t* pixels) {
    if (!pixels || width <= 0 || height <= 0) return false;

    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;

    const uint32_t uw = static_cast<uint32_t>(width);
    const uint32_t uh = static_cast<uint32_t>(height);
    const uint32_t row_bytes = ((uw * 3u + 3u) / 4u) * 4u; // 4-byte aligned BMP stride
    const uint32_t pixel_bytes = row_bytes * uh;
    const uint32_t filesize = 54u + pixel_bytes;

    uint8_t bmpfileheader[14] = {'B', 'M', 0, 0, 0, 0, 0, 0, 0, 0, 54, 0, 0, 0};
    bmpfileheader[2] = static_cast<uint8_t>(filesize);
    bmpfileheader[3] = static_cast<uint8_t>(filesize >> 8);
    bmpfileheader[4] = static_cast<uint8_t>(filesize >> 16);
    bmpfileheader[5] = static_cast<uint8_t>(filesize >> 24);

    uint8_t bmpinfoheader[40] = {40, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 24, 0};
    bmpinfoheader[4]  = static_cast<uint8_t>(uw);
    bmpinfoheader[5]  = static_cast<uint8_t>(uw >> 8);
    bmpinfoheader[6]  = static_cast<uint8_t>(uw >> 16);
    bmpinfoheader[7]  = static_cast<uint8_t>(uw >> 24);
    bmpinfoheader[8]  = static_cast<uint8_t>(uh);
    bmpinfoheader[9]  = static_cast<uint8_t>(uh >> 8);
    bmpinfoheader[10] = static_cast<uint8_t>(uh >> 16);
    bmpinfoheader[11] = static_cast<uint8_t>(uh >> 24);
    bmpinfoheader[20] = static_cast<uint8_t>(pixel_bytes);
    bmpinfoheader[21] = static_cast<uint8_t>(pixel_bytes >> 8);
    bmpinfoheader[22] = static_cast<uint8_t>(pixel_bytes >> 16);
    bmpinfoheader[23] = static_cast<uint8_t>(pixel_bytes >> 24);

    std::fwrite(bmpfileheader, 1, 14, f);
    std::fwrite(bmpinfoheader, 1, 40, f);

    std::vector<uint8_t> row(row_bytes, 0);
    for (int y = height - 1; y >= 0; --y) {
        for (uint32_t x = 0; x < uw; ++x) {
            const size_t idx = (static_cast<size_t>(y) * uw + x) * 4u;
            row[x * 3u + 0u] = pixels[idx + 2u]; // B
            row[x * 3u + 1u] = pixels[idx + 1u]; // G
            row[x * 3u + 2u] = pixels[idx + 0u]; // R
        }
        std::fwrite(row.data(), 1, row_bytes, f);
    }

    std::fclose(f);
    return true;
}

static bool hasNonZeroPixels(const uint8_t* pixels, int width, int height) {
    if (!pixels || width <= 0 || height <= 0) return false;
    const size_t total = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
    for (size_t i = 0; i < total; ++i) {
        if (pixels[i] != 0) return true;
    }
    return false;
}

FeatureTestResult FeatureTestRunner::runTest(const FeatureTestCase& test, const std::string& output_dir) {
    FeatureTestResult result;
    result.name = test.name;
    result.category = test.category;
    result.description = test.description;

    std::filesystem::create_directories(output_dir);

    std::string safe_name = test.name;
    for (char& c : safe_name) {
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_' && c != '-') c = '_';
    }
    result.screenshot_path = output_dir + "/" + test.category + "_" + safe_name + ".bmp";

    std::vector<uint8_t> pixels;
    if (!renderToPixels(test.html, test.width, test.height, pixels)) {
        result.passed = false;
        result.error_message = "Failed to render HTML";
        return result;
    }

    if (!saveBMP(result.screenshot_path, test.width, test.height, pixels.data())) {
        result.passed = false;
        result.error_message = "Failed to save screenshot";
        return result;
    }

    if (test.validator) {
        result.passed = test.validator(pixels.data(), test.width, test.height);
        if (!result.passed) {
            result.error_message = "Pixel validation failed";
        }
    } else {
        result.passed = hasNonZeroPixels(pixels.data(), test.width, test.height);
        if (!result.passed) {
            result.error_message = "Rendered framebuffer is completely zero/empty";
        }
    }

    return result;
}

std::vector<FeatureTestResult> FeatureTestRunner::runAll(const std::string& output_dir) {
    std::vector<FeatureTestResult> results;

    std::printf("Running %zu feature tests...\n", tests_.size());

    for (size_t i = 0; i < tests_.size(); ++i) {
        std::printf("[%zu/%zu] Testing: %s - %s\n",
                    i + 1, tests_.size(), tests_[i].category.c_str(), tests_[i].name.c_str());

        auto result = runTest(tests_[i], output_dir);
        results.push_back(result);

        std::printf("  %s: %s\n", result.passed ? "PASS" : "FAIL",
                    result.error_message.empty() ? result.screenshot_path.c_str() : result.error_message.c_str());
    }

    int passed = 0, failed = 0;
    for (const auto& r : results) {
        if (r.passed) ++passed;
        else ++failed;
    }
    std::printf("\n=== Test Summary ===\n");
    std::printf("Passed: %d, Failed: %d, Total: %zu\n", passed, failed, results.size());

    return results;
}

void FeatureTestRunner::generateReport(const std::vector<FeatureTestResult>& results,
                                       const std::string& output_path) {
    std::ofstream file(output_path);
    if (!file) return;

    auto now = std::chrono::system_clock::now();
    auto time = std::chrono::system_clock::to_time_t(now);

    file << "<!DOCTYPE html>\n<html>\n<head>\n";
    file << "<meta charset=\"UTF-8\">\n";
    file << "<title>Feature Test Report</title>\n";
    file << "<style>\n";
    file << "body { font-family: Arial, sans-serif; margin: 20px; background: #1a1a2e; color: #eee; }\n";
    file << "h1 { color: #e94560; }\n";
    file << ".summary { background: #16213e; padding: 15px; border-radius: 8px; margin-bottom: 20px; }\n";
    file << ".test { background: #16213e; padding: 15px; border-radius: 8px; margin-bottom: 10px; }\n";
    file << ".pass { border-left: 4px solid #00ff88; }\n";
    file << ".fail { border-left: 4px solid #e94560; }\n";
    file << ".category { color: #00d4ff; font-size: 12px; }\n";
    file << ".name { font-weight: bold; margin: 5px 0; }\n";
    file << ".screenshot { max-width: 400px; margin-top: 10px; border-radius: 4px; }\n";
    file << ".error { color: #e94560; font-size: 12px; }\n";
    file << "</style>\n</head>\n<body>\n";

    file << "<h1>Feature Test Report</h1>\n";
    file << "<p>Generated: " << std::put_time(std::localtime(&time), "%Y-%m-%d %H:%M:%S") << "</p>\n";

    int passed = 0, failed = 0;
    for (const auto& r : results) {
        if (r.passed) ++passed;
        else ++failed;
    }

    file << "<div class=\"summary\">\n";
    file << "<p>Total Tests: " << results.size() << "</p>\n";
    file << "<p>Passed: " << passed << "</p>\n";
    file << "<p>Failed: " << failed << "</p>\n";
    file << "</div>\n";

    for (const auto& r : results) {
        file << "<div class=\"test " << (r.passed ? "pass" : "fail") << "\">\n";
        file << "<div class=\"category\">" << r.category << "</div>\n";
        file << "<div class=\"name\">" << r.name << "</div>\n";
        file << "<div class=\"description\">" << r.description << "</div>\n";
        if (r.passed) {
            file << "<img class=\"screenshot\" src=\"" << r.screenshot_path << "\" />\n";
        } else {
            file << "<div class=\"error\">" << r.error_message << "</div>\n";
        }
        file << "</div>\n";
    }

    file << "</body>\n</html>\n";
}

namespace tests {

static const uint8_t* samplePixel(const uint8_t* pixels, int width, int height, int x, int y) {
    if (!pixels || x < 0 || y < 0 || x >= width || y >= height) return nullptr;
    return pixels + (static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 4u;
}

static bool isNearlyWhite(const uint8_t* p) {
    return p && p[0] > 220 && p[1] > 220 && p[2] > 220;
}

static bool isPredominantlyRed(const uint8_t* p) {
    return p && p[0] > 180 && p[1] < 90 && p[2] < 90;
}

static bool isPredominantlyGreen(const uint8_t* p) {
    return p && p[1] > 110 && p[0] < 90 && p[2] < 90;
}

static bool isPredominantlyBlue(const uint8_t* p) {
    return p && p[2] > 180 && p[0] < 90 && p[1] < 130;
}

static std::string readTextFile(const fs::path& path) {
    std::ifstream file(path);
    if (!file.is_open()) {
        return "";
    }
    std::stringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
}

static std::vector<FeatureTestCase> buildTestsFromDir(const fs::path& dir) {
    std::vector<FeatureTestCase> tests;
    if (dir.empty()) {
        return tests;
    }

    std::error_code ec;
    if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) {
        return tests;
    }

    std::vector<fs::path> entries;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (entry.path().extension() == ".html") {
            entries.push_back(entry.path());
        }
    }
    std::sort(entries.begin(), entries.end());

    for (const auto& p : entries) {
        FeatureTestCase test;
        test.name = p.stem().string();
        test.category = "auto";
        test.description = "Auto-loaded HTML test";
        test.width = 800;
        test.height = 600;
        test.html = readTextFile(p);
        if (!test.html.empty()) {
            tests.push_back(std::move(test));
        }
    }

    return tests;
}

std::vector<FeatureTestCase> getBoxModelTests() {
    FeatureTestCase tc;
    tc.name = "margin_and_background";
    tc.category = "box_model";
    tc.description = "Verify margin offset and solid fill box geometry (odd width tests BMP stride padding)";
    tc.width = 401;
    tc.height = 300;
    tc.html =
        "<!DOCTYPE html><html><body style=\"margin:0;background:#ffffff;\">"
        "<div style=\"margin-left:40px;margin-top:30px;width:160px;height:120px;background:#e53935;\"></div>"
        "</body></html>";
    tc.validator = [](const uint8_t* px, int w, int h) {
        return isNearlyWhite(samplePixel(px, w, h, 10, 10)) &&
               isPredominantlyRed(samplePixel(px, w, h, 120, 90)) &&
               isNearlyWhite(samplePixel(px, w, h, 260, 90));
    };
    return {tc};
}

std::vector<FeatureTestCase> getFlexboxTests() {
    FeatureTestCase tc;
    tc.name = "flex_row_two_boxes";
    tc.category = "flexbox";
    tc.description = "Verify horizontal flex row placement of sibling boxes";
    tc.width = 400;
    tc.height = 200;
    tc.html =
        "<!DOCTYPE html><html><body style=\"margin:0;background:#ffffff;\">"
        "<div style=\"display:flex;flex-direction:row;width:400px;height:200px;\">"
        "  <div style=\"width:200px;height:200px;background:#2e7d32;\"></div>"
        "  <div style=\"width:200px;height:200px;background:#1565c0;\"></div>"
        "</div></body></html>";
    tc.validator = [](const uint8_t* px, int w, int h) {
        return isPredominantlyGreen(samplePixel(px, w, h, 100, 100)) &&
               isPredominantlyBlue(samplePixel(px, w, h, 300, 100));
    };
    return {tc};
}

std::vector<FeatureTestCase> getTransformTests() {
    FeatureTestCase tc;
    tc.name = "translate_offset";
    tc.category = "transform";
    tc.description = "Verify CSS transform translate(200px, 100px) shifts rendered quad";
    tc.width = 400;
    tc.height = 300;
    tc.html =
        "<!DOCTYPE html><html><body style=\"margin:0;background:#ffffff;\">"
        "<div style=\"width:120px;height:120px;background:#e53935;transform:translate(200px, 100px);\"></div>"
        "</body></html>";
    tc.validator = [](const uint8_t* px, int w, int h) {
        return isNearlyWhite(samplePixel(px, w, h, 40, 40)) &&
               isPredominantlyRed(samplePixel(px, w, h, 260, 160));
    };
    return {tc};
}

std::vector<FeatureTestCase> getAnimationTests() {
    return {};
}

std::vector<FeatureTestCase> getVisualEffectsTests() {
    FeatureTestCase tc;
    tc.name = "opacity_and_border_radius";
    tc.category = "visual_effects";
    tc.description = "Verify alpha compositing and border-radius corner clipping";
    tc.width = 400;
    tc.height = 300;
    tc.html =
        "<!DOCTYPE html><html><body style=\"margin:0;background:#ffffff;\">"
        "<div style=\"width:200px;height:200px;background:#ff0000;opacity:0.5;border-radius:100px;\"></div>"
        "</body></html>";
    tc.validator = [](const uint8_t* px, int w, int h) {
        const uint8_t* corner = samplePixel(px, w, h, 2, 2);
        const uint8_t* center = samplePixel(px, w, h, 100, 100);
        if (!corner || !center) return false;
        const bool corner_clipped = isNearlyWhite(corner);
        const bool center_blended = (center[0] > 200) && (center[1] > 80 && center[1] < 185) &&
                                    (center[2] > 80 && center[2] < 185);
        return corner_clipped && center_blended;
    };
    return {tc};
}

std::vector<FeatureTestCase> getTextTests() {
    FeatureTestCase tc;
    tc.name = "basic_text_rendering";
    tc.category = "text";
    tc.description = "Verify dark glyph pixels render on bright page background";
    tc.width = 400;
    tc.height = 160;
    tc.html =
        "<!DOCTYPE html><html><body style=\"margin:24px;background:#ffffff;color:#000000;\">"
        "<div style=\"font-size:48px;font-weight:bold;\">Dong Engine</div>"
        "</body></html>";
    tc.validator = [](const uint8_t* px, int w, int h) {
        int dark_pixels = 0;
        int bright_pixels = 0;
        const size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
        for (size_t i = 0; i < n; ++i) {
            const uint8_t* p = px + i * 4u;
            if (p[0] < 90 && p[1] < 90 && p[2] < 90) ++dark_pixels;
            else if (p[0] > 220 && p[1] > 220 && p[2] > 220) ++bright_pixels;
        }
        return dark_pixels > 50 && bright_pixels > 1000;
    };
    return {tc};
}

std::vector<FeatureTestCase> getDOMAPITests() {
    return {};
}

std::vector<FeatureTestCase> getAllTests() {
    std::vector<FeatureTestCase> all;
    auto append = [&](std::vector<FeatureTestCase> v) {
        for (auto& tc : v) all.push_back(std::move(tc));
    };
    append(getBoxModelTests());
    append(getFlexboxTests());
    append(getTransformTests());
    append(getVisualEffectsTests());
    append(getTextTests());

    const std::string root = findResourceRoot();
    append(buildTestsFromDir(fs::path(root)));
    return all;
}

} // namespace tests

} // namespace dong::test
