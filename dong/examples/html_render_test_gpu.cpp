/**
 * Dong v2 headless HTML render CLI (Vulkan / DongRenderContextV2).
 *
 * Pure Dong v2 C API (dong_render_v2.h + dong_view_v2.h):
 * zero dong.h, zero third_party/gpu, zero SDL3, zero exceptions/RTTI.
 *
 * Usage:
 *   Single-file mode:
 *     html_render_test <html_file> [output.bmp|output.png] [width] [height]
 *                      [--frames N] [--frame-ms MS] [--transparent] [--software]
 *
 *   Batch mode:
 *     html_render_test --batch <html_dir> <out_dir> [width] [height]
 *                      [--limit N] [--ext png|bmp] [--transparent] [--software]
 */

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "dong_render_v2.h"
#include "dong_script_v2.h"
#include "dong_view_v2.h"

namespace fs = std::filesystem;

namespace {

DongStringView toStringView(const std::string& s) noexcept {
    return DongStringView{s.data(), s.size()};
}

std::string toLowerAscii(std::string s) {
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

bool endsWithIgnoreCase(const std::string& s, const char* suffix) {
    const size_t slen = std::strlen(suffix);
    if (s.size() < slen) {
        return false;
    }
    const size_t offset = s.size() - slen;
    for (size_t i = 0; i < slen; ++i) {
        const auto a = static_cast<unsigned char>(s[offset + i]);
        const auto b = static_cast<unsigned char>(suffix[i]);
        if (std::tolower(a) != std::tolower(b)) {
            return false;
        }
    }
    return true;
}

bool readFileBytes(const fs::path& path, std::string& out) {
    out.clear();
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) {
        return false;
    }
    const std::streamoff size = in.tellg();
    if (size < 0) {
        return false;
    }
    in.seekg(0, std::ios::beg);
    out.resize(static_cast<size_t>(size));
    if (size > 0 && !in.read(out.data(), size)) {
        out.clear();
        return false;
    }
    return true;
}

fs::path resolveHtmlPath(const char* raw_path) {
    fs::path p(raw_path);
    std::error_code ec;
    if (fs::exists(p, ec)) {
        return p;
    }
    const fs::path candidates[] = {
        fs::path("zig-out/bin") / p,
        fs::path("zig-out/bin/data") / p,
        fs::path("examples/data") / p,
        fs::path("examples/data/tests") / p,
    };
    for (const fs::path& cand : candidates) {
        if (fs::exists(cand, ec)) {
            return cand;
        }
    }
    return p;
}

bool ensureParentDir(const fs::path& file_path) {
    const fs::path parent = file_path.parent_path();
    if (parent.empty()) {
        return true;
    }
    std::error_code ec;
    if (fs::exists(parent, ec)) {
        return true;
    }
    fs::create_directories(parent, ec);
    return !ec;
}

DongResult saveTargetAuto(DongRenderContextV2* ctx,
                          DongRenderTargetV2 target,
                          const fs::path& out_path,
                          bool force_png) {
    if (!ensureParentDir(out_path)) {
        return DONG_RESULT_ERR_INTERNAL;
    }
    const std::string path_str = out_path.string();
    const bool use_png = force_png || endsWithIgnoreCase(path_str, ".png");
    if (use_png) {
        return dong_render_ctx_v2_save_png(ctx, target, path_str.c_str());
    }
    return dong_render_ctx_v2_save_bmp(ctx, target, path_str.c_str());
}

void printUsage() {
    std::fprintf(
        stderr,
        "Usage:\n"
        "  Single-file mode:\n"
        "    html_render_test <html_file> [output.bmp|output.png] [width] [height]\n"
        "                     [--frames N] [--frame-ms MS] [--transparent] [--software]\n"
        "                     [--call-after-frame0 <export>[:arg1,arg2,...]]\n"
        "\n"
        "  Batch mode:\n"
        "    html_render_test --batch <html_dir> <out_dir> [width] [height]\n"
        "                     [--limit N] [--ext png|bmp] [--transparent] [--software]\n");
}

bool parsePositiveU32(const char* s, uint32_t& out) {
    if (!s || !s[0]) {
        return false;
    }
    char* end = nullptr;
    const unsigned long val = std::strtoul(s, &end, 10);
    if (!end || *end != '\0' || val == 0 || val > 16384ul) {
        return false;
    }
    out = static_cast<uint32_t>(val);
    return true;
}

bool parseNonNegativeU32(const char* s, uint32_t& out) {
    if (!s || !s[0]) {
        return false;
    }
    char* end = nullptr;
    const unsigned long val = std::strtoul(s, &end, 10);
    if (!end || *end != '\0' || val > 1000000ul) {
        return false;
    }
    out = static_cast<uint32_t>(val);
    return true;
}

bool envTruthy(const char* name) {
    const char* v = std::getenv(name);
    if (!v || !v[0]) {
        return false;
    }
    return std::strcmp(v, "1") == 0 || std::strcmp(v, "true") == 0 || std::strcmp(v, "TRUE") == 0;
}

struct SingleOptions {
    std::string html_file;
    std::string output = "output.bmp";
    uint32_t width = 800;
    uint32_t height = 600;
    uint32_t frames = 1;
    uint32_t frame_ms = 0;
    bool transparent = false;
    bool prefer_software = false;
    std::string call_after_frame0;
};

static bool invokeCallSpec(DongScriptEngineV2* script, const std::string& spec) {
    if (!script || spec.empty()) return false;
    const size_t colon = spec.find(':');
    const std::string fn = (colon == std::string::npos) ? spec : spec.substr(0, colon);
    std::vector<DongScriptArgV2> args;
    std::vector<std::string> str_storage;
    if (colon != std::string::npos) {
        std::string rest = spec.substr(colon + 1);
        size_t pos = 0;
        while (pos <= rest.size()) {
            size_t comma = rest.find(',', pos);
            std::string tok = (comma == std::string::npos) ? rest.substr(pos) : rest.substr(pos, comma - pos);
            if (!tok.empty()) {
                char* end = nullptr;
                const long long iv = std::strtoll(tok.c_str(), &end, 10);
                DongScriptArgV2 a{};
                if (end && *end == '\0') {
                    a.type = DONG_SCRIPT_ARG_I32;
                    a.value.i32 = static_cast<int32_t>(iv);
                } else {
                    str_storage.push_back(tok);
                    a.type = DONG_SCRIPT_ARG_STRING;
                    a.value.str = nullptr;
                }
                args.push_back(a);
            }
            if (comma == std::string::npos) break;
            pos = comma + 1;
        }
        size_t si = 0;
        for (auto& a : args) {
            if (a.type == DONG_SCRIPT_ARG_STRING && si < str_storage.size()) {
                a.value.str = str_storage[si++].c_str();
            }
        }
    }
    int64_t ret = 0;
    const DongResult rc = dong_script_v2_call(
        script, fn.c_str(), args.empty() ? nullptr : args.data(),
        static_cast<uint32_t>(args.size()), &ret);
    std::fprintf(stderr, "[html_render_test] call-after-frame0 %s -> rc=%d ret=%lld\n",
                 spec.c_str(), static_cast<int>(rc), static_cast<long long>(ret));
    return rc == DONG_RESULT_OK;
}

struct BatchOptions {
    std::string html_dir;
    std::string out_dir;
    uint32_t width = 800;
    uint32_t height = 600;
    uint32_t limit = 0;
    std::string ext = "png";
    bool transparent = false;
    bool prefer_software = false;
};

int runSingleMode(const SingleOptions& opt) {
    const fs::path html_path = resolveHtmlPath(opt.html_file.c_str());
    std::string html_content;
    if (!readFileBytes(html_path, html_content)) {
        std::fprintf(stderr, "ERROR: cannot read HTML: %s\n", html_path.string().c_str());
        return 1;
    }

    DongRenderCtxVulkanConfigV2 vk_cfg{};
    vk_cfg.prefer_software_device = opt.prefer_software ? 1u : 0u;
    vk_cfg.enable_surface = 0u;
    vk_cfg.reserved = 0u;

    DongRenderContextV2* ctx = dong_render_ctx_v2_create_vulkan(&vk_cfg);
    if (!ctx) {
        std::fprintf(stderr, "ERROR: dong_render_ctx_v2_create_vulkan failed\n");
        return 1;
    }

    const char* dev_name = dong_render_ctx_v2_device_name(ctx);
    std::fprintf(stderr, "[html_render_test] device=%s size=%ux%u frames=%u\n",
                 dev_name ? dev_name : "", opt.width, opt.height, opt.frames);

    DongRenderTargetV2 target = dong_render_ctx_v2_create_target(ctx, opt.width, opt.height);
    if (target == DONG_INVALID_RENDER_TARGET_V2) {
        std::fprintf(stderr, "ERROR: dong_render_ctx_v2_create_target(%u, %u) failed\n",
                     opt.width, opt.height);
        dong_render_ctx_v2_destroy(ctx);
        return 1;
    }

    DongView* view = dong_view_v2_create(opt.width, opt.height);
    if (!view) {
        std::fprintf(stderr, "ERROR: dong_view_v2_create failed\n");
        dong_render_ctx_v2_destroy_target(ctx, target);
        dong_render_ctx_v2_destroy(ctx);
        return 1;
    }

    std::error_code ec;
    const fs::path abs_html = fs::absolute(html_path, ec);
    const std::string resource_root = (ec ? html_path : abs_html).parent_path().string();
    if (!resource_root.empty()) {
        (void)dong_view_v2_set_resource_root(view, toStringView(resource_root));
    }

    if (dong_render_ctx_v2_attach_view(ctx, view) != DONG_RESULT_OK) {
        std::fprintf(stderr, "ERROR: dong_render_ctx_v2_attach_view failed\n");
        dong_view_v2_destroy(view);
        dong_render_ctx_v2_destroy_target(ctx, target);
        dong_render_ctx_v2_destroy(ctx);
        return 1;
    }

    if (dong_view_v2_load_html(view, toStringView(html_content)) != DONG_RESULT_OK) {
        std::fprintf(stderr, "ERROR: dong_view_v2_load_html failed\n");
        (void)dong_render_ctx_v2_detach_view(ctx, view);
        dong_view_v2_destroy(view);
        dong_render_ctx_v2_destroy_target(ctx, target);
        dong_render_ctx_v2_destroy(ctx);
        return 1;
    }

    DongScriptEngineV2* script = dong_script_v2_create(view, "main");
    if (script) {
        (void)dong_script_v2_load_scripts_from_view(script, view);
    }

    const float clear_color[4] = {
        opt.transparent ? 0.0f : 1.0f,
        opt.transparent ? 0.0f : 1.0f,
        opt.transparent ? 0.0f : 1.0f,
        opt.transparent ? 0.0f : 1.0f,
    };

    // Determine output path template (directory vs explicit filename)
    const bool out_is_dir =
        (!opt.output.empty() && (opt.output.back() == '/' || opt.output.back() == '\\')) ||
        fs::is_directory(fs::path(opt.output), ec);

    fs::path out_dir;
    std::string out_stem;
    std::string out_ext;
    if (out_is_dir) {
        out_dir = fs::path(opt.output);
        out_stem = html_path.stem().string();
        if (out_stem.empty()) {
            out_stem = "output";
        }
        out_ext = ".bmp";
    } else {
        const fs::path p(opt.output);
        out_dir = p.parent_path();
        out_stem = p.stem().string();
        out_ext = p.extension().string();
        if (out_ext.empty()) {
            out_ext = ".bmp";
        }
    }

    const uint32_t total_frames = opt.frames > 0 ? opt.frames : 1u;
    int exit_code = 0;

    for (uint32_t f = 0; f < total_frames; ++f) {
        const float dt_ms = opt.frame_ms > 0u ? static_cast<float>(opt.frame_ms) : 16.0f;
        (void)dong_view_v2_tick(view, (f == 0u) ? 0.0 : (static_cast<double>(dt_ms) * 1e-3));
        if (script) {
            if (f == 1u && !opt.call_after_frame0.empty()) {
                (void)invokeCallSpec(script, opt.call_after_frame0);
            }
            (void)dong_script_v2_tick_view(script, view, dt_ms);
        }
        DongRenderFrameStatsV2 stats{};
        const DongResult rr = dong_render_ctx_v2_render_view(
            ctx, view, target, clear_color, DONG_TRUE, &stats);
        if (rr != DONG_RESULT_OK) {
            std::fprintf(stderr, "ERROR: dong_render_ctx_v2_render_view failed (frame %u, res=%d)\n",
                         f, static_cast<int>(rr));
            exit_code = 1;
            break;
        }

        fs::path frame_path;
        if (total_frames == 1u) {
            frame_path = out_dir.empty() ? fs::path(out_stem + out_ext)
                                         : (out_dir / (out_stem + out_ext));
        } else {
            const std::string fname = out_stem + "_f" + std::to_string(f) + out_ext;
            frame_path = out_dir.empty() ? fs::path(fname) : (out_dir / fname);
        }

        const DongResult sr = saveTargetAuto(ctx, target, frame_path, false);
        if (sr != DONG_RESULT_OK) {
            std::fprintf(stderr, "ERROR: failed to save output %s (res=%d)\n",
                         frame_path.string().c_str(), static_cast<int>(sr));
            exit_code = 1;
            break;
        }

        std::fprintf(stderr,
                     "[html_render_test] frame=%u out=%s passes=%u uber=%u slug=%u "
                     "slug_bytes=%llu shaping=%llu emoji=%u image=%u\n",
                     f,
                     frame_path.string().c_str(),
                     stats.render_passes,
                     stats.uber_draws,
                     stats.slug_draws,
                     static_cast<unsigned long long>(stats.slug_bytes_uploaded),
                     static_cast<unsigned long long>(stats.shaping_passes),
                     stats.emoji_draws,
                     stats.image_draws);

        if (opt.frame_ms > 0u && f + 1u < total_frames) {
            std::this_thread::sleep_for(std::chrono::milliseconds(opt.frame_ms));
        }
    }

    if (script) {
        dong_script_v2_destroy(script);
    }
    (void)dong_render_ctx_v2_detach_view(ctx, view);
    dong_view_v2_destroy(view);
    dong_render_ctx_v2_destroy_target(ctx, target);
    dong_render_ctx_v2_destroy(ctx);
    return exit_code;
}

int runBatchMode(const BatchOptions& opt) {
    std::error_code ec;
    const fs::path in_dir(opt.html_dir);
    if (!fs::is_directory(in_dir, ec)) {
        std::fprintf(stderr, "ERROR: --batch input directory not found: %s\n", opt.html_dir.c_str());
        return 1;
    }

    const fs::path out_dir(opt.out_dir);
    fs::create_directories(out_dir, ec);
    if (ec) {
        std::fprintf(stderr, "ERROR: cannot create output directory: %s\n", opt.out_dir.c_str());
        return 1;
    }

    std::vector<fs::path> html_files;
    for (const fs::directory_entry& entry : fs::directory_iterator(in_dir, ec)) {
        if (ec) {
            break;
        }
        std::error_code item_ec;
        if (!entry.is_regular_file(item_ec)) {
            continue;
        }
        const fs::path p = entry.path();
        if (toLowerAscii(p.extension().string()) == ".html") {
            html_files.push_back(p);
        }
    }

    std::sort(html_files.begin(), html_files.end(),
              [](const fs::path& a, const fs::path& b) {
                  return a.filename().string() < b.filename().string();
              });

    if (html_files.empty()) {
        std::fprintf(stderr, "ERROR: no .html files found in %s\n", opt.html_dir.c_str());
        return 1;
    }

    if (opt.limit > 0u && html_files.size() > opt.limit) {
        html_files.resize(opt.limit);
    }

    const bool use_png = (toLowerAscii(opt.ext) == "png");
    const std::string dot_ext = use_png ? ".png" : ".bmp";

    DongRenderCtxVulkanConfigV2 vk_cfg{};
    vk_cfg.prefer_software_device = opt.prefer_software ? 1u : 0u;
    vk_cfg.enable_surface = 0u;
    vk_cfg.reserved = 0u;

    DongRenderContextV2* ctx = dong_render_ctx_v2_create_vulkan(&vk_cfg);
    if (!ctx) {
        std::fprintf(stderr, "ERROR: dong_render_ctx_v2_create_vulkan failed\n");
        return 1;
    }

    const char* dev_name = dong_render_ctx_v2_device_name(ctx);
    DongRenderTargetV2 target = dong_render_ctx_v2_create_target(ctx, opt.width, opt.height);
    if (target == DONG_INVALID_RENDER_TARGET_V2) {
        std::fprintf(stderr, "ERROR: dong_render_ctx_v2_create_target(%u, %u) failed\n",
                     opt.width, opt.height);
        dong_render_ctx_v2_destroy(ctx);
        return 1;
    }

    const float clear_color[4] = {
        opt.transparent ? 0.0f : 1.0f,
        opt.transparent ? 0.0f : 1.0f,
        opt.transparent ? 0.0f : 1.0f,
        opt.transparent ? 0.0f : 1.0f,
    };

    const auto t_start = std::chrono::steady_clock::now();
    size_t passed = 0;
    size_t failed = 0;

    std::fprintf(stderr, "[html_render_test] batch start: files=%zu size=%ux%u ext=%s device=%s\n",
                 html_files.size(), opt.width, opt.height, dot_ext.c_str(),
                 dev_name ? dev_name : "");

    for (size_t i = 0; i < html_files.size(); ++i) {
        const fs::path& html_path = html_files[i];
        std::string html_content;
        if (!readFileBytes(html_path, html_content)) {
            std::fprintf(stderr, "  [FAIL %zu/%zu] %s: cannot read file\n",
                         i + 1, html_files.size(), html_path.filename().string().c_str());
            ++failed;
            continue;
        }

        DongView* view = dong_view_v2_create(opt.width, opt.height);
        if (!view) {
            std::fprintf(stderr, "  [FAIL %zu/%zu] %s: dong_view_v2_create failed\n",
                         i + 1, html_files.size(), html_path.filename().string().c_str());
            ++failed;
            continue;
        }

        std::error_code abs_ec;
        const fs::path abs_html = fs::absolute(html_path, abs_ec);
        const std::string res_root = (abs_ec ? html_path : abs_html).parent_path().string();
        if (!res_root.empty()) {
            (void)dong_view_v2_set_resource_root(view, toStringView(res_root));
        }

        bool ok = true;
        DongRenderFrameStatsV2 stats{};
        const fs::path out_path = out_dir / (html_path.stem().string() + dot_ext);

        if (dong_render_ctx_v2_attach_view(ctx, view) != DONG_RESULT_OK) {
            std::fprintf(stderr, "  [FAIL %zu/%zu] %s: attach_view failed\n",
                         i + 1, html_files.size(), html_path.filename().string().c_str());
            ok = false;
        } else {
            if (dong_view_v2_load_html(view, toStringView(html_content)) != DONG_RESULT_OK) {
                std::fprintf(stderr, "  [FAIL %zu/%zu] %s: load_html failed\n",
                             i + 1, html_files.size(), html_path.filename().string().c_str());
                ok = false;
            } else if (dong_render_ctx_v2_render_view(ctx, view, target, clear_color, DONG_TRUE,
                                                      &stats) != DONG_RESULT_OK) {
                std::fprintf(stderr, "  [FAIL %zu/%zu] %s: render_view failed\n",
                             i + 1, html_files.size(), html_path.filename().string().c_str());
                ok = false;
            } else if (saveTargetAuto(ctx, target, out_path, use_png) != DONG_RESULT_OK) {
                std::fprintf(stderr, "  [FAIL %zu/%zu] %s: save failed -> %s\n",
                             i + 1, html_files.size(), html_path.filename().string().c_str(),
                             out_path.string().c_str());
                ok = false;
            }
            (void)dong_render_ctx_v2_detach_view(ctx, view);
        }

        dong_view_v2_destroy(view);

        if (ok) {
            ++passed;
            std::fprintf(stderr,
                         "  [OK   %zu/%zu] %s -> %s (passes=%u uber=%u slug=%u slug_bytes=%llu shaping=%llu)\n",
                         i + 1, html_files.size(),
                         html_path.filename().string().c_str(),
                         out_path.filename().string().c_str(),
                         stats.render_passes,
                         stats.uber_draws,
                         stats.slug_draws,
                         static_cast<unsigned long long>(stats.slug_bytes_uploaded),
                         static_cast<unsigned long long>(stats.shaping_passes));
        } else {
            ++failed;
        }
    }

    const auto t_end = std::chrono::steady_clock::now();
    const double elapsed_s =
        std::chrono::duration_cast<std::chrono::duration<double>>(t_end - t_start).count();

    std::fprintf(stderr,
                 "[html_render_test] batch done: passed=%zu failed=%zu total=%zu elapsed=%.2fs\n",
                 passed, failed, html_files.size(), elapsed_s);

    dong_render_ctx_v2_destroy_target(ctx, target);
    dong_render_ctx_v2_destroy(ctx);
    return (failed == 0u) ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        printUsage();
        return 1;
    }

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0) {
            printUsage();
            return 0;
        }
    }

    const bool default_software = envTruthy("DONG_PREFER_SOFTWARE");

    if (std::strcmp(argv[1], "--batch") == 0) {
        BatchOptions opt;
        opt.prefer_software = default_software;

        std::vector<const char*> positional;
        for (int i = 2; i < argc; ++i) {
            if (std::strcmp(argv[i], "--limit") == 0 && i + 1 < argc) {
                uint32_t v = 0;
                if (!parseNonNegativeU32(argv[++i], v)) {
                    std::fprintf(stderr, "ERROR: invalid --limit value\n");
                    return 1;
                }
                opt.limit = v;
            } else if (std::strcmp(argv[i], "--ext") == 0 && i + 1 < argc) {
                std::string ext = toLowerAscii(argv[++i]);
                if (!ext.empty() && ext[0] == '.') {
                    ext.erase(0, 1);
                }
                if (ext != "png" && ext != "bmp") {
                    std::fprintf(stderr, "ERROR: --ext must be png or bmp (got '%s')\n",
                                 ext.c_str());
                    return 1;
                }
                opt.ext = ext;
            } else if (std::strcmp(argv[i], "--transparent") == 0) {
                opt.transparent = true;
            } else if (std::strcmp(argv[i], "--software") == 0) {
                opt.prefer_software = true;
            } else if (argv[i][0] == '-') {
                std::fprintf(stderr, "ERROR: unknown option '%s'\n", argv[i]);
                printUsage();
                return 1;
            } else {
                positional.push_back(argv[i]);
            }
        }

        if (positional.size() < 2) {
            std::fprintf(stderr, "ERROR: --batch requires <html_dir> and <out_dir>\n");
            printUsage();
            return 1;
        }
        opt.html_dir = positional[0];
        opt.out_dir = positional[1];
        if (positional.size() >= 3 && !parsePositiveU32(positional[2], opt.width)) {
            std::fprintf(stderr, "ERROR: invalid width '%s'\n", positional[2]);
            return 1;
        }
        if (positional.size() >= 4 && !parsePositiveU32(positional[3], opt.height)) {
            std::fprintf(stderr, "ERROR: invalid height '%s'\n", positional[3]);
            return 1;
        }
        return runBatchMode(opt);
    }

    SingleOptions opt;
    opt.prefer_software = default_software;
    std::vector<const char*> positional;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            uint32_t v = 1;
            if (!parsePositiveU32(argv[++i], v)) {
                std::fprintf(stderr, "ERROR: invalid --frames value\n");
                return 1;
            }
            opt.frames = v;
        } else if (std::strcmp(argv[i], "--frame-ms") == 0 && i + 1 < argc) {
            uint32_t v = 0;
            if (!parseNonNegativeU32(argv[++i], v)) {
                std::fprintf(stderr, "ERROR: invalid --frame-ms value\n");
                return 1;
            }
            opt.frame_ms = v;
        } else if (std::strcmp(argv[i], "--no-update") == 0) {
            // Accepted for compatibility with legacy regression scripts.
        } else if (std::strcmp(argv[i], "--transparent") == 0) {
            opt.transparent = true;
        } else if (std::strcmp(argv[i], "--software") == 0) {
            opt.prefer_software = true;
        } else if (std::strcmp(argv[i], "--call-after-frame0") == 0 && i + 1 < argc) {
            opt.call_after_frame0 = argv[++i];
            if (opt.frames < 2u) opt.frames = 2u;
        } else if (argv[i][0] == '-') {
            std::fprintf(stderr, "ERROR: unknown option '%s'\n", argv[i]);
            printUsage();
            return 1;
        } else {
            positional.push_back(argv[i]);
        }
    }

    if (positional.empty()) {
        printUsage();
        return 1;
    }

    opt.html_file = positional[0];
    if (positional.size() >= 2) {
        opt.output = positional[1];
    }
    if (positional.size() >= 3 && !parsePositiveU32(positional[2], opt.width)) {
        std::fprintf(stderr, "ERROR: invalid width '%s'\n", positional[2]);
        return 1;
    }
    if (positional.size() >= 4 && !parsePositiveU32(positional[3], opt.height)) {
        std::fprintf(stderr, "ERROR: invalid height '%s'\n", positional[3]);
        return 1;
    }
    if (positional.size() >= 5 && !parsePositiveU32(positional[4], opt.frames)) {
        std::fprintf(stderr, "ERROR: invalid frames '%s'\n", positional[4]);
        return 1;
    }

    return runSingleMode(opt);
}
