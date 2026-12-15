#include "font_resolver.hpp"
#include "font_finder.hpp"
#include "font_metrics.hpp"
#include "embedded_fallback_font.hpp"
#include "text_shaper.hpp"
#include "../core/log.h"
#include "../core/dong_threading.hpp"
#include "../core/dong_parse_utils.hpp"
#include "../core/dong_path_utils.hpp"
#include "dong_platform.h"
#include "dong_host_text.h"
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_TRUETYPE_TABLES_H

#include <algorithm>
#include <atomic>
#include <cctype>
#if !defined(__wasm__)
#include <filesystem>
#endif
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace dong::render {

namespace {

bool fontFileExists(const std::string& path) {
    if (path.empty()) return false;
    if (path == kEmbeddedFallbackFontPath || hasMemoryFontBytes(path)) {
        return true;
    }
#if !defined(__wasm__)
    std::error_code ec;
    if (std::filesystem::exists(path, ec) && !ec) {
        return true;
    }
#endif
    return dong::path::existsViaPlatformFS(path);
}

// Forward declaration (defined later in this file)
std::string findClosestWeightFont(const std::vector<std::string>& candidates, int requested_weight, bool want_italic);

// Ensure font finder is initialized (lazy init, thread-safe)
void ensureFontFinderInitialized() {
    static const bool s_initialized = []() {
        initializeFontFinder();
        return true;
    }();
    (void)s_initialized;
}


std::string trimWhitespace(const std::string& input) {
    size_t start = 0;
    while (start < input.size() && std::isspace(static_cast<unsigned char>(input[start]))) {
        ++start;
    }
    size_t end = input.size();
    while (end > start && std::isspace(static_cast<unsigned char>(input[end - 1]))) {
        --end;
    }
    return input.substr(start, end - start);
}

std::string toLowerAscii(std::string input) {
    std::transform(input.begin(), input.end(), input.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return input;
}

// Preset font candidate list: key is canonical family (or generic family), value is candidate paths
const std::unordered_map<std::string, std::vector<std::string>> kFontCandidates = {
    // Inter font - modern sans-serif for English/numbers
    {"inter", {
        // Windows
        "C:/Windows/Fonts/Inter-Regular.ttf",
        "C:/Windows/Fonts/Inter-Medium.ttf",
        "C:/Windows/Fonts/inter.ttf",
        // macOS
        "/Library/Fonts/Inter-Regular.ttf",
        "/System/Library/Fonts/Inter.ttf",
        // Linux
        "/usr/share/fonts/truetype/inter/Inter-Regular.ttf",
        "/usr/share/fonts/opentype/inter/Inter-Regular.otf",
    }},
    // System UI font family: -apple-system / BlinkMacSystemFont / system-ui
    // Prefer Inter, then fallback to system fonts
    {"-apple-system", {
        // Inter first (English/numbers)
        "C:/Windows/Fonts/Inter-Regular.ttf",
        "/Library/Fonts/Inter-Regular.ttf",
        "/usr/share/fonts/truetype/inter/Inter-Regular.ttf",
        // macOS system fonts
        "/System/Library/Fonts/SFNS.ttf",
        "/System/Library/Fonts/SFNSDisplay.ttf",
        "/System/Library/Fonts/Helvetica.ttc",
        "/System/Library/Fonts/Supplemental/Arial.ttf",
        // Linux common alternatives
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        // Windows common alternatives
        "C:/Windows/Fonts/segoeui.ttf",
        "C:/Windows/Fonts/arial.ttf"
    }},
    {"system-ui", {
        // Inter first
        "C:/Windows/Fonts/Inter-Regular.ttf",
        "/Library/Fonts/Inter-Regular.ttf",
        "/usr/share/fonts/truetype/inter/Inter-Regular.ttf",
        // System fonts
        "/System/Library/Fonts/SFNS.ttf",
        "/System/Library/Fonts/SFNSDisplay.ttf",
        "/System/Library/Fonts/Helvetica.ttc",
        "/System/Library/Fonts/Supplemental/Arial.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "C:/Windows/Fonts/segoeui.ttf",
        "C:/Windows/Fonts/arial.ttf"
    }},
    {"blinkmacsystemfont", {
        // Inter first
        "C:/Windows/Fonts/Inter-Regular.ttf",
        "/Library/Fonts/Inter-Regular.ttf",
        "/usr/share/fonts/truetype/inter/Inter-Regular.ttf",
        // System fonts
        "/System/Library/Fonts/SFNS.ttf",
        "/System/Library/Fonts/SFNSDisplay.ttf",
        "/System/Library/Fonts/Helvetica.ttc",
        "/System/Library/Fonts/Supplemental/Arial.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "C:/Windows/Fonts/segoeui.ttf",
        "C:/Windows/Fonts/arial.ttf"
    }},
    {"sans-serif", {
        // Inter first (English/numbers)
        "C:/Windows/Fonts/Inter-Regular.ttf",
        "/Library/Fonts/Inter-Regular.ttf",
        "/usr/share/fonts/truetype/inter/Inter-Regular.ttf",
        // Fallback to system sans-serif
        "/System/Library/Fonts/Helvetica.ttc",
        "/System/Library/Fonts/Supplemental/Arial.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "C:/Windows/Fonts/arial.ttf"
    }},
    {"arial", {
        // Prefer actual Arial before generic fallbacks
        "C:/Windows/Fonts/arial.ttf",
        "/System/Library/Fonts/Supplemental/Arial.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"
    }},
    {"helvetica", {
        // Prefer actual Helvetica / Arial before generic fallbacks
        "/System/Library/Fonts/Helvetica.ttc",
        "/System/Library/Fonts/Supplemental/Arial.ttf",
        "C:/Windows/Fonts/arial.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"
    }},
    {"serif", {
        "/System/Library/Fonts/Supplemental/Times New Roman.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSerif.ttf",
        "C:/Windows/Fonts/times.ttf"
    }},
    {"times", {
        "/System/Library/Fonts/Supplemental/Times New Roman.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSerif.ttf",
        "C:/Windows/Fonts/times.ttf"
    }},
    {"times new roman", {
        "/System/Library/Fonts/Supplemental/Times New Roman.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSerif.ttf",
        "C:/Windows/Fonts/times.ttf"
    }},
    {"segoe ui", {
        // Prefer actual Segoe UI before generic fallbacks
        "C:/Windows/Fonts/segoeui.ttf",
        "C:/Windows/Fonts/arial.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/System/Library/Fonts/Supplemental/Arial.ttf"
    }},
    {"monospace", {
        "/System/Library/Fonts/Supplemental/Courier New.ttf",
        "/System/Library/Fonts/Supplemental/Menlo.ttc",
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
        "C:/Windows/Fonts/consola.ttf",
        "C:/Windows/Fonts/cour.ttf"
    }},
    {"courier", {
        "/System/Library/Fonts/Supplemental/Courier New.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
        "C:/Windows/Fonts/cour.ttf"
    }},
    {"courier new", {
        "/System/Library/Fonts/Supplemental/Courier New.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
        "C:/Windows/Fonts/cour.ttf"
    }},
    {"menlo", {
        "/System/Library/Fonts/Supplemental/Menlo.ttc"
    }},
    {"consolas", {
        "C:/Windows/Fonts/consola.ttf",
        "C:/Windows/Fonts/consolab.ttf",
        "/System/Library/Fonts/Supplemental/Courier New.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf"
    }},
    // Chinese fonts
    {"pingfang sc", {
        "/System/Library/Fonts/PingFang.ttc",
        "/Library/Fonts/PingFang.ttc",
    }},
    {"microsoft yahei ui", {
        "C:/Windows/Fonts/msyh.ttc",
        "C:/Windows/Fonts/msyhbd.ttc",
    }},
    {"microsoft yahei", {
        "C:/Windows/Fonts/msyh.ttc",
        "C:/Windows/Fonts/msyhbd.ttc",
    }},
};

// CJK font fallback list (sorted by priority)
// Platform-specific fonts are listed first for better performance
const std::vector<std::string> kCJKFallbackFonts = {
#if defined(__APPLE__) && defined(__MACH__)
    // macOS Chinese fonts - prioritize fonts that exist on most macOS systems
    "/System/Library/Fonts/STHeiti Light.ttc",      // STHeiti (macOS 10.6+, always present)
    "/System/Library/Fonts/STHeiti Medium.ttc",     // STHeiti Medium
    "/System/Library/Fonts/PingFang.ttc",           // PingFang SC (macOS 10.11+)
    "/Library/Fonts/PingFang.ttc",                  // PingFang SC (user-installed)
    "/System/Library/Fonts/Hiragino Sans GB.ttc",   // Hiragino Sans GB
    "/Library/Fonts/Songti.ttc",                    // Songti SC
    "/Library/Fonts/Kaiti.ttc",                     // Kaiti SC
    "/System/Library/Fonts/CJKSymbolsFallback.ttc", // CJK Symbols (fallback)
#elif defined(_WIN32) || defined(_WIN64)
    // Windows Chinese fonts - Microsoft YaHei UI first
    "C:/Windows/Fonts/msyh.ttc",      // Microsoft YaHei UI
    "C:/Windows/Fonts/msyhbd.ttc",    // Microsoft YaHei UI Bold
    "C:/Windows/Fonts/msjh.ttc",      // Microsoft JhengHei
    "C:/Windows/Fonts/simsun.ttc",    // SimSun
    "C:/Windows/Fonts/simhei.ttf",    // SimHei
    "C:/Windows/Fonts/simkai.ttf",    // KaiTi
    "C:/Windows/Fonts/STXIHEI.TTF",   // STXihei
    "C:/Windows/Fonts/mingliu.ttc",   // MingLiU
#else
    // Linux Chinese fonts
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf",
    "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc",
    "/usr/share/fonts/truetype/wqy/wqy-zenhei.ttc",
#endif
};

const std::vector<std::string> kEmojiFallbackFonts = {
#if defined(__APPLE__) && defined(__MACH__)
    "/System/Library/Fonts/Apple Color Emoji.ttc",
    "/Library/Fonts/Apple Color Emoji.ttc",
#elif defined(_WIN32) || defined(_WIN64)
    "C:/Windows/Fonts/seguiemj.ttf",   // Segoe UI Emoji (color, COLR v1)
    "C:/Windows/Fonts/segoeuiemoji.ttf", // Segoe UI Emoji (alternative path)
    "C:/Windows/Fonts/seguisym.ttf",   // Segoe UI Symbol (monochrome fallback)
#else
    "/usr/share/fonts/truetype/noto/NotoColorEmoji.ttf",
    "/usr/share/fonts/noto/NotoColorEmoji.ttf",
    "/usr/share/fonts/truetype/emoji/NotoColorEmoji.ttf",
#endif
};

// Normalize CSS font-weight to numeric 100-900, unknown values fallback to 400
int normalizeFontWeight(const std::string& css_weight) {
    std::string trimmed = trimWhitespace(css_weight);
    if (trimmed.empty()) {
        return 400;
    }
    std::string lower = toLowerAscii(trimmed);
    if (lower == "normal") {
        return 400;
    }
    if (lower == "bold") {
        return 700;
    }
    if (lower == "bolder") {
        return 700;
    }
    if (lower == "lighter") {
        return 300;
    }

    // Numeric form, e.g. "500", "700"
    int value = 400;
    if (!dong::parse::tryParseInt(lower, value)) {
        return 400;
    }
    if (value < 100) value = 100;
    if (value > 900) value = 900;
    // Normalize to multiples of 100
    int rem = value % 100;
    if (rem != 0) {
        value = value - rem + (rem >= 50 ? 100 : 0);
    }
    return value;
}

// Weight-based file paths for common font families.
// Returns candidates based on actual weight value (100-900), not just bold vs regular.
// Each entry is checked for existence at runtime; missing paths are silently
// skipped by findExistingFont().
void appendWeightedCandidatesForFamily(const std::string& canonical_family,
                                       int numeric_weight,
                                       std::vector<std::string>& out) {
    // Inter family - has multiple weights available
    auto appendInterWeights = [&] {
        switch (numeric_weight) {
            case 100:
                out.push_back("C:/Windows/Fonts/Inter-Thin.ttf");
                out.push_back("/Library/Fonts/Inter-Thin.ttf");
                out.push_back("/usr/share/fonts/truetype/inter/Inter-Thin.ttf");
                break;
            case 200:
                out.push_back("C:/Windows/Fonts/Inter-ExtraLight.ttf");
                out.push_back("/Library/Fonts/Inter-ExtraLight.ttf");
                out.push_back("/usr/share/fonts/truetype/inter/Inter-ExtraLight.ttf");
                break;
            case 300:
                out.push_back("C:/Windows/Fonts/Inter-Light.ttf");
                out.push_back("/Library/Fonts/Inter-Light.ttf");
                out.push_back("/usr/share/fonts/truetype/inter/Inter-Light.ttf");
                break;
            case 400:
            default:
                out.push_back("C:/Windows/Fonts/Inter-Regular.ttf");
                out.push_back("/Library/Fonts/Inter-Regular.ttf");
                out.push_back("/usr/share/fonts/truetype/inter/Inter-Regular.ttf");
                break;
            case 500:
                out.push_back("C:/Windows/Fonts/Inter-Medium.ttf");
                out.push_back("/Library/Fonts/Inter-Medium.ttf");
                out.push_back("/usr/share/fonts/truetype/inter/Inter-Medium.ttf");
                break;
            case 600:
                out.push_back("C:/Windows/Fonts/Inter-SemiBold.ttf");
                out.push_back("/Library/Fonts/Inter-SemiBold.ttf");
                out.push_back("/usr/share/fonts/truetype/inter/Inter-SemiBold.ttf");
                break;
            case 700:
                out.push_back("C:/Windows/Fonts/Inter-Bold.ttf");
                out.push_back("/Library/Fonts/Inter-Bold.ttf");
                out.push_back("/usr/share/fonts/truetype/inter/Inter-Bold.ttf");
                break;
            case 800:
                out.push_back("C:/Windows/Fonts/Inter-ExtraBold.ttf");
                out.push_back("/Library/Fonts/Inter-ExtraBold.ttf");
                out.push_back("/usr/share/fonts/truetype/inter/Inter-ExtraBold.ttf");
                break;
            case 900:
                out.push_back("C:/Windows/Fonts/Inter-Black.ttf");
                out.push_back("/Library/Fonts/Inter-Black.ttf");
                out.push_back("/usr/share/fonts/truetype/inter/Inter-Black.ttf");
                break;
        }
    };

    // Generic sans-serif / system UI families (prefer Inter when installed, else system sans)
    if (canonical_family == "-apple-system" || canonical_family == "sans-serif"
        || canonical_family == "system-ui" || canonical_family == "blinkmacsystemfont") {
        appendInterWeights();
        if (numeric_weight >= 700) {
            out.push_back("/System/Library/Fonts/Supplemental/Arial Bold.ttf");
            out.push_back("/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf");
            out.push_back("C:/Windows/Fonts/segoeuib.ttf");
            out.push_back("C:/Windows/Fonts/arialbd.ttf");
        } else {
            out.push_back("/System/Library/Fonts/Supplemental/Arial.ttf");
            out.push_back("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf");
            out.push_back("C:/Windows/Fonts/segoeui.ttf");
            out.push_back("C:/Windows/Fonts/arial.ttf");
        }
    } else if (canonical_family == "arial") {
        // Explicit Arial request: prefer Arial faces before any generic fallback.
        if (numeric_weight >= 600) {
            out.push_back("C:/Windows/Fonts/arialbd.ttf");
            out.push_back("/System/Library/Fonts/Supplemental/Arial Bold.ttf");
            out.push_back("C:/Windows/Fonts/arial.ttf");
            out.push_back("/System/Library/Fonts/Supplemental/Arial.ttf");
            out.push_back("/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf");
        } else {
            out.push_back("C:/Windows/Fonts/arial.ttf");
            out.push_back("/System/Library/Fonts/Supplemental/Arial.ttf");
            out.push_back("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf");
        }
    } else if (canonical_family == "helvetica") {
        out.push_back("/System/Library/Fonts/Helvetica.ttc");
        if (numeric_weight >= 600) {
            out.push_back("/System/Library/Fonts/Supplemental/Arial Bold.ttf");
            out.push_back("C:/Windows/Fonts/arialbd.ttf");
        } else {
            out.push_back("/System/Library/Fonts/Supplemental/Arial.ttf");
            out.push_back("C:/Windows/Fonts/arial.ttf");
        }
    } else if (canonical_family == "inter") {
        appendInterWeights();
    } else if (canonical_family == "segoe ui") {
        if (numeric_weight >= 700) {
            out.push_back("C:/Windows/Fonts/segoeuib.ttf");
            out.push_back("C:/Windows/Fonts/seguisb.ttf");
        } else if (numeric_weight >= 600) {
            out.push_back("C:/Windows/Fonts/seguisb.ttf");
            out.push_back("C:/Windows/Fonts/segoeuib.ttf");
        } else if (numeric_weight <= 300) {
            out.push_back("C:/Windows/Fonts/segoeuil.ttf");
            out.push_back("C:/Windows/Fonts/segoeui.ttf");
        } else {
            out.push_back("C:/Windows/Fonts/segoeui.ttf");
        }
        out.push_back("C:/Windows/Fonts/segoeui.ttf");
        out.push_back("C:/Windows/Fonts/arialbd.ttf");
        out.push_back("C:/Windows/Fonts/arial.ttf");
    } else if (canonical_family == "serif" || canonical_family == "times"
               || canonical_family == "times new roman") {
        if (numeric_weight >= 700) {
            out.push_back("/System/Library/Fonts/Supplemental/Times New Roman Bold.ttf");
            out.push_back("/usr/share/fonts/truetype/dejavu/DejaVuSerif-Bold.ttf");
            out.push_back("C:/Windows/Fonts/timesbd.ttf");
        } else {
            out.push_back("/System/Library/Fonts/Supplemental/Times New Roman.ttf");
            out.push_back("/usr/share/fonts/truetype/dejavu/DejaVuSerif.ttf");
            out.push_back("C:/Windows/Fonts/times.ttf");
        }
    } else if (canonical_family == "consolas") {
        if (numeric_weight >= 600) {
            out.push_back("C:/Windows/Fonts/consolab.ttf");
            out.push_back("C:/Windows/Fonts/consola.ttf");
        } else {
            out.push_back("C:/Windows/Fonts/consola.ttf");
        }
    } else if (canonical_family == "monospace" || canonical_family == "courier"
               || canonical_family == "courier new") {
        if (numeric_weight >= 700) {
            out.push_back("/System/Library/Fonts/Supplemental/Courier New Bold.ttf");
            out.push_back("/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf");
            out.push_back("C:/Windows/Fonts/consolab.ttf");
            out.push_back("C:/Windows/Fonts/courbd.ttf");
        } else {
            out.push_back("/System/Library/Fonts/Supplemental/Courier New.ttf");
            out.push_back("/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf");
            out.push_back("C:/Windows/Fonts/consola.ttf");
            out.push_back("C:/Windows/Fonts/cour.ttf");
        }
    }
}

std::string findExistingFont(const std::vector<std::string>& candidates,
                             int requested_weight = 400,
                             bool want_italic = false) {
    if (candidates.empty()) {
        return {};
    }

    // Collect existing font files preserving candidate priority and deduplicating paths
    std::vector<std::string> existing_fonts;
    std::unordered_set<std::string> seen;
    for (const auto& path : candidates) {
        if (path.empty() || !seen.insert(path).second) {
            continue;
        }
        if (fontFileExists(path)) {
            existing_fonts.push_back(path);
        }
    }

    if (existing_fonts.empty()) {
        return {};
    }

    if (existing_fonts.size() == 1) {
        return existing_fonts[0];
    }

    return findClosestWeightFont(existing_fonts, requested_weight, want_italic);
}

int base64DigitValue(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+' || c == '-') return 62;
    if (c == '/' || c == '_') return 63;
    return -1;
}

bool decodeBase64All(std::string_view input, std::vector<uint8_t>& out) {
    out.clear();
    out.reserve((input.size() * 3) / 4 + 4);
    uint32_t accum = 0;
    int bits = 0;
    for (unsigned char ch : input) {
        if (std::isspace(ch)) continue;
        if (ch == '=') break;
        const int v = base64DigitValue(ch);
        if (v < 0) return false;
        accum = (accum << 6) | static_cast<uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<uint8_t>((accum >> bits) & 0xFFu));
        }
    }
    return !out.empty();
}

std::string stripUrlQueryAndFragment(std::string_view url) {
    const size_t cut = url.find_first_of("?#");
    return (cut == std::string_view::npos) ? std::string(url) : std::string(url.substr(0, cut));
}

bool isUnsupportedWoff2Candidate(std::string_view url) {
    if (url.size() >= 5 &&
        std::tolower(static_cast<unsigned char>(url[0])) == 'd' &&
        std::tolower(static_cast<unsigned char>(url[1])) == 'a' &&
        std::tolower(static_cast<unsigned char>(url[2])) == 't' &&
        std::tolower(static_cast<unsigned char>(url[3])) == 'a' &&
        url[4] == ':') {
        const size_t comma = url.find(',');
        std::string_view hdr = (comma == std::string_view::npos) ? url : url.substr(0, comma);
        std::string lower = toLowerAscii(std::string(hdr));
        return lower.find("woff2") != std::string::npos;
    }
    const std::string clean = stripUrlQueryAndFragment(url);
    return dong::path::extensionLower(clean) == ".woff2";
}

bool hasFollowingWoff2FormatHint(const std::string& src_value, size_t after_url_pos) {
    size_t p = after_url_pos;
    while (p < src_value.size() && std::isspace(static_cast<unsigned char>(src_value[p]))) {
        ++p;
    }
    if (p + 7 > src_value.size()) {
        return false;
    }
    if (std::tolower(static_cast<unsigned char>(src_value[p + 0])) != 'f' ||
        std::tolower(static_cast<unsigned char>(src_value[p + 1])) != 'o' ||
        std::tolower(static_cast<unsigned char>(src_value[p + 2])) != 'r' ||
        std::tolower(static_cast<unsigned char>(src_value[p + 3])) != 'm' ||
        std::tolower(static_cast<unsigned char>(src_value[p + 4])) != 'a' ||
        std::tolower(static_cast<unsigned char>(src_value[p + 5])) != 't' ||
        src_value[p + 6] != '(') {
        return false;
    }
    const size_t close = src_value.find(')', p + 7);
    if (close == std::string::npos) {
        return false;
    }
    std::string fmt = trimWhitespace(src_value.substr(p + 7, close - (p + 7)));
    if (fmt.size() >= 2 &&
        ((fmt.front() == '\'' && fmt.back() == '\'') ||
         (fmt.front() == '"' && fmt.back() == '"'))) {
        fmt = fmt.substr(1, fmt.size() - 2);
    }
    return toLowerAscii(fmt) == "woff2";
}

std::vector<std::string> extractCssFontFaceUrls(const std::string& src_value) {
    std::vector<std::string> urls;
    size_t pos = 0;
    while (pos < src_value.size()) {
        // Case-insensitive search for "url("
        size_t found = std::string::npos;
        for (size_t i = pos; i + 3 < src_value.size(); ++i) {
            if (std::tolower(static_cast<unsigned char>(src_value[i])) == 'u' &&
                std::tolower(static_cast<unsigned char>(src_value[i + 1])) == 'r' &&
                std::tolower(static_cast<unsigned char>(src_value[i + 2])) == 'l' &&
                src_value[i + 3] == '(') {
                found = i;
                break;
            }
        }
        if (found == std::string::npos) break;
        size_t start = found + 4;
        while (start < src_value.size() && std::isspace(static_cast<unsigned char>(src_value[start]))) {
            ++start;
        }
        if (start >= src_value.size()) break;

        char quote = 0;
        if (src_value[start] == '\'' || src_value[start] == '"') {
            quote = src_value[start++];
        }
        size_t end = start;
        std::string u;
        if (quote != 0) {
            while (end < src_value.size() && src_value[end] != quote) {
                ++end;
            }
            u = trimWhitespace(src_value.substr(start, end - start));
            size_t close = src_value.find(')', end);
            pos = (close == std::string::npos) ? src_value.size() : (close + 1);
        } else {
            size_t close = src_value.find(')', start);
            if (close == std::string::npos) break;
            u = trimWhitespace(src_value.substr(start, close - start));
            pos = close + 1;
        }
        if (!u.empty() && !hasFollowingWoff2FormatHint(src_value, pos)) {
            urls.push_back(std::move(u));
        }
    }
    return urls;
}

struct RegisteredMemoryFont {
    std::string virtual_path;
    std::string canonical_family;
    int weight = 400;
    bool italic = false;
};

struct FontFileProps {
    int weight = 400;
    bool is_italic = false;
};

constexpr size_t kMaxResolveCacheEntries = 2048;
constexpr size_t kMaxFontFilePropsEntries = 1024;

std::atomic<uint64_t> g_font_registry_generation{1u};
std::atomic<uint64_t> g_memory_font_slot_version{0u};

dong::Mutex& getMemoryFontRegistryMutex() {
    static dong::Mutex s_mtx;
    return s_mtx;
}

std::unordered_map<std::string, std::vector<RegisteredMemoryFont>>& getMemoryFontRegistry() {
    static std::unordered_map<std::string, std::vector<RegisteredMemoryFont>> s_reg;
    return s_reg;
}

std::unordered_set<std::string>& getRequestedRemoteFonts() {
    static std::unordered_set<std::string> s_requested;
    return s_requested;
}

dong::Mutex& getFontFilePropsMutex() {
    static dong::Mutex s_props_mutex;
    return s_props_mutex;
}

std::unordered_map<std::string, FontFileProps>& getFontFilePropsCache() {
    static std::unordered_map<std::string, FontFileProps> s_props_cache;
    return s_props_cache;
}

bool hasExactRegisteredMemoryFontLocked(const std::string& canonical_family,
                                        int weight,
                                        bool italic) {
    auto& reg = getMemoryFontRegistry();
    auto it = reg.find(canonical_family);
    if (it == reg.end()) {
        return false;
    }
    for (const auto& e : it->second) {
        if (e.weight == weight && e.italic == italic) {
            return true;
        }
    }
    return false;
}

std::string findRegisteredMemoryFont(const std::string& canonical_family,
                                     int requested_weight,
                                     bool want_italic) {
    dong::LockGuard<dong::Mutex> lock(getMemoryFontRegistryMutex());
    auto& reg = getMemoryFontRegistry();
    auto it = reg.find(canonical_family);
    if (it == reg.end() || it->second.empty()) {
        return {};
    }
    const auto& list = it->second;
    const RegisteredMemoryFont* best = &list[0];
    int best_style_penalty = (best->italic == want_italic) ? 0 : 1;
    int best_dist = std::abs(best->weight - requested_weight);
    for (size_t i = 1; i < list.size(); ++i) {
        const auto& cand = list[i];
        const int sp = (cand.italic == want_italic) ? 0 : 1;
        const int dist = std::abs(cand.weight - requested_weight);
        if (sp < best_style_penalty || (sp == best_style_penalty && dist < best_dist)) {
            best = &cand;
            best_style_penalty = sp;
            best_dist = dist;
        }
    }
    return best->virtual_path;
}

} // namespace

std::vector<std::string> splitFontFamilies(const std::string& css_value) {
    std::vector<std::string> result;
    if (css_value.empty()) {
        return result;
    }

    size_t start = 0;
    while (start < css_value.size()) {
        size_t comma = css_value.find(',', start);
        std::string token = css_value.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
        token = trimWhitespace(token);
        if (!token.empty()) {
            result.push_back(token);
        }
        if (comma == std::string::npos) {
            break;
        }
        start = comma + 1;
    }
    return result;
}

std::string canonicalFontFamily(const std::string& name) {
    // Remove leading/trailing whitespace and quotes
    std::string trimmed = trimWhitespace(name);
    if (trimmed.size() >= 2 && (trimmed.front() == '"' || trimmed.front() == '\'') && trimmed.back() == trimmed.front()) {
        if (trimmed.size() > 2) {
            trimmed = trimmed.substr(1, trimmed.size() - 2);
        } else {
            trimmed.clear();
        }
    }

    std::string lower = toLowerAscii(trimmed);

    // Normalize CSS generic family
    if (lower == "sans" || lower == "sans-serif") {
        return "sans-serif";
    }
    if (lower == "serif") {
        return "serif";
    }
    if (lower == "monospace") {
        return "monospace";
    }

    // Map system UI font families to unified key
    if (lower == "-apple-system" || lower == "blinkmacsystemfont" || lower == "system-ui") {
        return "-apple-system";
    }

    return lower;
}

bool isHostVirtualFontPath(std::string_view path) {
    return path.size() >= 7 && path.substr(0, 7) == "host://";
}

std::string makeHostVirtualFontPath(const std::string& family, int weight, bool italic) {
    std::string fam = family.empty() ? "sans-serif" : family;
    // Sanitize ':' inside family name so parsing stays unambiguous.
    std::replace(fam.begin(), fam.end(), ':', ' ');
    return "host://" + fam + ":" + std::to_string(weight) + ":" + (italic ? "1" : "0");
}

bool parseHostVirtualFontPath(std::string_view path,
                              std::string& out_family,
                              int& out_weight,
                              bool& out_italic) {
    if (!isHostVirtualFontPath(path)) {
        return false;
    }
    std::string_view rest = path.substr(7);
    const size_t last_colon = rest.rfind(':');
    if (last_colon == std::string_view::npos || last_colon == 0) {
        out_family = std::string(rest);
        out_weight = 400;
        out_italic = false;
        return true;
    }
    const size_t prev_colon = rest.rfind(':', last_colon - 1);
    if (prev_colon == std::string_view::npos) {
        out_family = std::string(rest.substr(0, last_colon));
        out_weight = dong::parse::parseIntOr(rest.substr(last_colon + 1), 400);
        out_italic = false;
        return true;
    }
    out_family = std::string(rest.substr(0, prev_colon));
    out_weight = dong::parse::parseIntOr(rest.substr(prev_colon + 1, last_colon - prev_colon - 1), 400);
    out_italic = (dong::parse::parseIntOr(rest.substr(last_colon + 1), 0) != 0);
    return true;
}

namespace {

bool wantsItalicOrOblique(const std::string& font_style) {
    std::string style = trimWhitespace(font_style);
    style = toLowerAscii(style);
    if (style.empty() || style == "normal") {
        return false;
    }
    return style == "italic" || style == "oblique";
}

void appendCandidatesForFamilyWeightStyle(const std::string& canonical_family,
                                         int numeric_weight,
                                         bool italic_or_oblique,
                                         std::vector<std::string>& out) {
    if (italic_or_oblique) {
        if (canonical_family == "arial") {
            if (numeric_weight >= 600) {
                out.push_back("C:/Windows/Fonts/arialbi.ttf");
                out.push_back("/System/Library/Fonts/Supplemental/Arial Bold Italic.ttf");
                out.push_back("C:/Windows/Fonts/ariali.ttf");
                out.push_back("/System/Library/Fonts/Supplemental/Arial Italic.ttf");
            } else {
                out.push_back("C:/Windows/Fonts/ariali.ttf");
                out.push_back("/System/Library/Fonts/Supplemental/Arial Italic.ttf");
                out.push_back("C:/Windows/Fonts/arialbi.ttf");
                out.push_back("/System/Library/Fonts/Supplemental/Arial Bold Italic.ttf");
            }
            out.push_back(numeric_weight >= 600
                              ? "/usr/share/fonts/truetype/dejavu/DejaVuSans-BoldOblique.ttf"
                              : "/usr/share/fonts/truetype/dejavu/DejaVuSans-Oblique.ttf");
        } else if (canonical_family == "segoe ui") {
            if (numeric_weight >= 600) {
                out.push_back("C:/Windows/Fonts/segoeuiz.ttf");
                out.push_back("C:/Windows/Fonts/segoeuii.ttf");
                out.push_back("C:/Windows/Fonts/arialbi.ttf");
            } else {
                out.push_back("C:/Windows/Fonts/segoeuii.ttf");
                out.push_back("C:/Windows/Fonts/segoeuiz.ttf");
                out.push_back("C:/Windows/Fonts/ariali.ttf");
            }
        } else if (canonical_family == "inter") {
            if (numeric_weight >= 600) {
                out.push_back("C:/Windows/Fonts/Inter-BoldItalic.ttf");
                out.push_back("/Library/Fonts/Inter-BoldItalic.ttf");
                out.push_back("/usr/share/fonts/truetype/inter/Inter-BoldItalic.ttf");
                out.push_back("C:/Windows/Fonts/Inter-SemiBoldItalic.ttf");
            }
            out.push_back("C:/Windows/Fonts/Inter-Italic.ttf");
            out.push_back("/Library/Fonts/Inter-Italic.ttf");
            out.push_back("/usr/share/fonts/truetype/inter/Inter-Italic.ttf");
        } else if (canonical_family == "helvetica") {
            if (numeric_weight >= 600) {
                out.push_back("/System/Library/Fonts/Supplemental/Arial Bold Italic.ttf");
                out.push_back("C:/Windows/Fonts/arialbi.ttf");
            } else {
                out.push_back("/System/Library/Fonts/Supplemental/Arial Italic.ttf");
                out.push_back("C:/Windows/Fonts/ariali.ttf");
            }
        } else if (canonical_family == "sans-serif" || canonical_family == "-apple-system"
                   || canonical_family == "system-ui" || canonical_family == "blinkmacsystemfont") {
            if (numeric_weight >= 600) {
                out.push_back("C:/Windows/Fonts/Inter-BoldItalic.ttf");
                out.push_back("/Library/Fonts/Inter-BoldItalic.ttf");
                out.push_back("/usr/share/fonts/truetype/inter/Inter-BoldItalic.ttf");
                out.push_back("C:/Windows/Fonts/segoeuiz.ttf");
                out.push_back("C:/Windows/Fonts/arialbi.ttf");
                out.push_back("/System/Library/Fonts/Supplemental/Arial Bold Italic.ttf");
                out.push_back("/usr/share/fonts/truetype/dejavu/DejaVuSans-BoldOblique.ttf");
            } else {
                out.push_back("C:/Windows/Fonts/Inter-Italic.ttf");
                out.push_back("/Library/Fonts/Inter-Italic.ttf");
                out.push_back("/usr/share/fonts/truetype/inter/Inter-Italic.ttf");
                out.push_back("C:/Windows/Fonts/segoeuii.ttf");
                out.push_back("C:/Windows/Fonts/ariali.ttf");
                out.push_back("/System/Library/Fonts/Supplemental/Arial Italic.ttf");
                out.push_back("/usr/share/fonts/truetype/dejavu/DejaVuSans-Oblique.ttf");
            }
        } else if (canonical_family == "serif" || canonical_family == "times"
                   || canonical_family == "times new roman") {
            if (numeric_weight >= 600) {
                out.push_back("C:/Windows/Fonts/timesbi.ttf");
                out.push_back("/System/Library/Fonts/Supplemental/Times New Roman Bold Italic.ttf");
                out.push_back("/usr/share/fonts/truetype/dejavu/DejaVuSerif-BoldItalic.ttf");
                out.push_back("C:/Windows/Fonts/timesi.ttf");
            } else {
                out.push_back("C:/Windows/Fonts/timesi.ttf");
                out.push_back("/System/Library/Fonts/Supplemental/Times New Roman Italic.ttf");
                out.push_back("/usr/share/fonts/truetype/dejavu/DejaVuSerif-Italic.ttf");
            }
        } else if (canonical_family == "consolas") {
            if (numeric_weight >= 600) {
                out.push_back("C:/Windows/Fonts/consolaz.ttf");
                out.push_back("C:/Windows/Fonts/consolai.ttf");
            } else {
                out.push_back("C:/Windows/Fonts/consolai.ttf");
                out.push_back("C:/Windows/Fonts/consolaz.ttf");
            }
        } else if (canonical_family == "monospace" || canonical_family == "courier"
                   || canonical_family == "courier new") {
            if (numeric_weight >= 600) {
                out.push_back("C:/Windows/Fonts/consolaz.ttf");
                out.push_back("C:/Windows/Fonts/courbi.ttf");
                out.push_back("/System/Library/Fonts/Supplemental/Courier New Bold Italic.ttf");
                out.push_back("/usr/share/fonts/truetype/dejavu/DejaVuSansMono-BoldOblique.ttf");
            } else {
                out.push_back("C:/Windows/Fonts/consolai.ttf");
                out.push_back("C:/Windows/Fonts/couri.ttf");
                out.push_back("/System/Library/Fonts/Supplemental/Courier New Italic.ttf");
                out.push_back("/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Oblique.ttf");
            }
        }
    }

    // Weight-specific regular/bold candidates (primary for non-italic, fallback for italic)
    appendWeightedCandidatesForFamily(canonical_family, numeric_weight, out);

    // Generic candidates for this family as fallback
    auto it = kFontCandidates.find(canonical_family);
    if (it != kFontCandidates.end()) {
        out.insert(out.end(), it->second.begin(), it->second.end());
    }
}

struct ResolveCacheKey {
    std::string family;
    int numeric_weight = 400;
    bool italic = false;
    bool has_host_provider = false;

    bool operator==(const ResolveCacheKey& o) const {
        return numeric_weight == o.numeric_weight &&
               italic == o.italic &&
               has_host_provider == o.has_host_provider &&
               family == o.family;
    }
};

struct ResolveCacheKeyHash {
    std::size_t operator()(const ResolveCacheKey& k) const {
        std::size_t h = std::hash<std::string>{}(k.family);
        h ^= std::hash<int>{}(k.numeric_weight) + 0x9e3779b9 + (h << 6) + (h >> 2);
        h ^= std::hash<bool>{}(k.italic) + 0x9e3779b9 + (h << 6) + (h >> 2);
        h ^= std::hash<bool>{}(k.has_host_provider) + 0x9e3779b9 + (h << 6) + (h >> 2);
        return h;
    }
};

dong::Mutex& getResolveCacheMutex() {
    static dong::Mutex s_mtx;
    return s_mtx;
}

std::unordered_map<ResolveCacheKey, std::string, ResolveCacheKeyHash>& getResolveCache() {
    static std::unordered_map<ResolveCacheKey, std::string, ResolveCacheKeyHash> s_cache;
    return s_cache;
}

} // namespace

uint64_t getFontRegistryGeneration() noexcept {
    return g_font_registry_generation.load(std::memory_order_acquire);
}

uint64_t bumpFontRegistryGeneration() noexcept {
    return g_font_registry_generation.fetch_add(1u, std::memory_order_acq_rel) + 1u;
}

int normalizeCssFontWeight(const std::string& css_weight) {
    return normalizeFontWeight(css_weight);
}

bool isCssFontStyleItalic(const std::string& css_style) {
    return wantsItalicOrOblique(css_style);
}

void invalidateFontResolverCache() {
    {
        dong::LockGuard<dong::Mutex> lock(getResolveCacheMutex());
        getResolveCache().clear();
    }
    {
        dong::LockGuard<dong::Mutex> lock(getFontFilePropsMutex());
        getFontFilePropsCache().clear();
    }
}

void resetPendingRemoteFontRequests() {
    dong::LockGuard<dong::Mutex> lock(getMemoryFontRegistryMutex());
    getRequestedRemoteFonts().clear();
}

extern "C" void dong_internal_on_host_text_provider_changed(void) {
    invalidateFontResolverCache();
    resetPendingRemoteFontRequests();
    TextShaper::clearAllCaches();
    (void)bumpFontRegistryGeneration();
}

bool registerMemoryFont(const std::string& family,
                        int weight,
                        bool italic,
                        const uint8_t* data,
                        size_t len) {
    if (family.empty() || !data || len == 0) {
        return false;
    }

    // Split comma-separated CSS family lists (e.g. "'Brand', sans-serif") so every listed
    // family resolves to the registered Tier-1 memory font without key mismatch.
    std::vector<std::string> canonical_families;
    for (const auto& raw_fam : splitFontFamilies(family)) {
        const std::string canon = canonicalFontFamily(raw_fam);
        if (!canon.empty() &&
            std::find(canonical_families.begin(), canonical_families.end(), canon) == canonical_families.end()) {
            canonical_families.push_back(canon);
        }
    }
    if (canonical_families.empty()) {
        return false;
    }

    const int clamped_weight = weight <= 0 ? 400 : std::clamp(weight, 100, 900);

    // Idempotency fast path: if every target family already maps (weight, italic) to
    // byte-identical content, skip reallocating or churning atlas/layout generations.
    {
        dong::LockGuard<dong::Mutex> lock(getMemoryFontRegistryMutex());
        auto& reg = getMemoryFontRegistry();
        bool all_identical = true;
        for (const auto& canon : canonical_families) {
            auto it = reg.find(canon);
            if (it == reg.end()) {
                all_identical = false;
                break;
            }
            bool matched = false;
            for (const auto& e : it->second) {
                if (e.weight == clamped_weight && e.italic == italic &&
                    hasIdenticalMemoryFontBytes(e.virtual_path, data, len)) {
                    matched = true;
                    break;
                }
            }
            if (!matched) {
                all_identical = false;
                break;
            }
        }
        if (all_identical) {
            return true;
        }
    }

    // Append monotonic version suffix `@<ver>` so GlyphAtlas, SlugFontCache, DrawListEmitter,
    // and WebGL2 atlas keys never collide when replacing an existing slot with new bytes.
    const uint64_t ver = g_memory_font_slot_version.fetch_add(1u, std::memory_order_acq_rel) + 1u;
    const std::string virtual_path =
        "mem://" + canonical_families[0] + ":" + std::to_string(clamped_weight) + ":" +
        (italic ? "1" : "0") + "@" + std::to_string(ver);

    if (!registerMemoryFontBytes(virtual_path, data, len)) {
        return false;
    }

    std::vector<std::string> retired_paths;
    {
        dong::LockGuard<dong::Mutex> lock(getMemoryFontRegistryMutex());
        auto& reg = getMemoryFontRegistry();
        for (const auto& canon : canonical_families) {
            auto& list = reg[canon];
            bool replaced = false;
            for (auto& entry : list) {
                if (entry.weight == clamped_weight && entry.italic == italic) {
                    if (entry.virtual_path != virtual_path) {
                        retired_paths.push_back(entry.virtual_path);
                    }
                    entry.virtual_path = virtual_path;
                    replaced = true;
                    break;
                }
            }
            if (!replaced) {
                list.push_back(RegisteredMemoryFont{virtual_path, canon, clamped_weight, italic});
            }
        }

        // Only unregister an old virtual_path from g_memory_font_store if no remaining
        // family entry still references it. Live FT_Faces keep their own shared_ptr refs.
        if (!retired_paths.empty()) {
            std::unordered_set<std::string> still_referenced;
            for (const auto& [_, entries] : reg) {
                for (const auto& e : entries) {
                    still_referenced.insert(e.virtual_path);
                }
            }
            retired_paths.erase(
                std::remove_if(retired_paths.begin(), retired_paths.end(),
                               [&](const std::string& p) { return still_referenced.count(p) > 0; }),
                retired_paths.end());
        }
    }

    for (const auto& old_path : retired_paths) {
        unregisterMemoryFontBytes(old_path);
    }

    invalidateFontResolverCache();
    TextShaper::clearAllCaches();
    (void)bumpFontRegistryGeneration();

    DONG_LOG_INFO("[FontResolver] Registered memory font '%s' (weight=%d, italic=%d, %zu bytes) -> '%s'",
                  canonical_families[0].c_str(), clamped_weight, italic ? 1 : 0, len, virtual_path.c_str());
    return true;
}

void registerCssFontFaceRule(const std::string& family,
                             const std::string& src,
                             const std::string& weight,
                             const std::string& style,
                             const std::string& resource_root) {
    if (family.empty() || src.empty()) {
        return;
    }
    const std::string canonical = canonicalFontFamily(family);
    if (canonical.empty()) {
        return;
    }
    const int numeric_weight = normalizeFontWeight(weight);
    const bool italic = wantsItalicOrOblique(style);

    // If this exact (family, weight, italic) slot is already loaded in memory, skip remote fetch.
    {
        dong::LockGuard<dong::Mutex> lock(getMemoryFontRegistryMutex());
        if (hasExactRegisteredMemoryFontLocked(canonical, numeric_weight, italic)) {
            return;
        }
    }

    const std::vector<std::string> urls = extractCssFontFaceUrls(src);

    for (const auto& raw_url : urls) {
        if (raw_url.empty()) continue;

        // Skip WOFF2 candidates — FreeType/Dong loads TTF/OTF/TTC, not brotli-compressed WOFF2.
        if (isUnsupportedWoff2Candidate(raw_url)) {
            continue;
        }

        // 1. Inline base64 data URI: data:font/ttf;base64,...
        if (raw_url.size() >= 5 &&
            std::tolower(static_cast<unsigned char>(raw_url[0])) == 'd' &&
            std::tolower(static_cast<unsigned char>(raw_url[1])) == 'a' &&
            std::tolower(static_cast<unsigned char>(raw_url[2])) == 't' &&
            std::tolower(static_cast<unsigned char>(raw_url[3])) == 'a' &&
            raw_url[4] == ':') {
            const size_t comma = raw_url.find(',');
            if (comma != std::string::npos) {
                std::string_view header(raw_url.data() + 5, comma - 5);
                if (header.find(";base64") != std::string_view::npos) {
                    std::vector<uint8_t> bytes;
                    if (decodeBase64All(std::string_view(raw_url).substr(comma + 1), bytes) &&
                        registerMemoryFont(family, numeric_weight, italic, bytes.data(), bytes.size())) {
                        return;
                    }
                }
            }
            continue;
        }

        const bool is_remote =
            dong::path::detail::startsWithIgnoreCase(raw_url, "http://") ||
            dong::path::detail::startsWithIgnoreCase(raw_url, "https://");

        // Strip ?query and #hash before VFS lookup so paths like `icons.ttf?v=2#iefix` resolve cleanly.
        const std::string local_clean = is_remote ? std::string{} : stripUrlQueryAndFragment(raw_url);
        const std::string resolved = is_remote
            ? raw_url
            : dong::path::joinAndNormalize(resource_root, dong::path::stripFileUrlPrefix(local_clean));

        // 2. Try local / DongFileSystem (virtual FS or .dpkg on Wasm, disk on native)
        if (!is_remote) {
            std::vector<uint8_t> bytes;
            if (dong::path::readAllViaPlatformFS(resolved, bytes) && !bytes.empty()) {
                if (registerMemoryFont(family, numeric_weight, italic, bytes.data(), bytes.size())) {
                    return;
                }
            }
        }

        // 3. Notify host text provider to fetch/cache remotely (e.g. CDN -> IndexedDB -> dong_font_register_memory)
        if (DongHostTextProvider* provider = DONG_HOST_TEXT()) {
            const std::string dedup_key =
                canonical + ":" + std::to_string(numeric_weight) + ":" + (italic ? "1" : "0") + "|" + resolved;
            bool should_notify = false;
            {
                dong::LockGuard<dong::Mutex> lock(getMemoryFontRegistryMutex());
                should_notify = getRequestedRemoteFonts().insert(dedup_key).second;
            }
            if (should_notify) {
                dong_host_text_request_font(provider, family.c_str(), numeric_weight, italic ? 1 : 0, resolved.c_str());
            }
            // Stop after queueing the first valid non-WOFF2 remote candidate in this src: list.
            return;
        }
    }
}

std::vector<std::string> getRegisteredMemoryFontPaths() {
    std::vector<std::string> out;
    dong::LockGuard<dong::Mutex> lock(getMemoryFontRegistryMutex());
    for (const auto& [fam, entries] : getMemoryFontRegistry()) {
        (void)fam;
        for (const auto& e : entries) {
            out.push_back(e.virtual_path);
        }
    }
    return out;
}

std::string resolveFontPath(const std::string& requested_family,
                            const std::string& font_weight,
                            const std::string& font_style) {
    const int numeric_weight = normalizeFontWeight(font_weight);
    const bool italic_or_oblique = wantsItalicOrOblique(font_style);
    const bool has_host_provider = (DONG_HOST_TEXT() != nullptr);
    const ResolveCacheKey cache_key{requested_family, numeric_weight, italic_or_oblique, has_host_provider};

    {
        dong::LockGuard<dong::Mutex> lock(getResolveCacheMutex());
        auto& cache = getResolveCache();
        auto it = cache.find(cache_key);
        if (it != cache.end()) {
            return it->second;
        }
    }

    ensureFontFinderInitialized();

    auto families = splitFontFamilies(requested_family);
    if (families.empty()) {
        families.push_back("sans-serif");
    }

    DONG_LOG_DEBUG("[FontResolver] Resolving font: family='%s', weight=%d, italic=%d, host_provider=%d",
                   requested_family.c_str(), numeric_weight, italic_or_oblique ? 1 : 0, has_host_provider ? 1 : 0);

    std::string resolved;

    // Tier 1: Registered in-memory / @font-face fonts (highest priority across all platforms).
    for (const auto& family : families) {
        const std::string canonical = canonicalFontFamily(family);
        std::string mem_path = findRegisteredMemoryFont(canonical, numeric_weight, italic_or_oblique);
        if (!mem_path.empty()) {
            resolved = std::move(mem_path);
            break;
        }
    }

    // Tier 2a (Web/Minigame 0-KB system fonts): when a DongHostTextProvider is explicitly injected
    // and no Tier-1 custom @font-face matched, route to host system font stack ("host://...").
    if (resolved.empty() && has_host_provider) {
        const std::string primary_fam = requested_family.empty() ? "sans-serif" : requested_family;
        resolved = makeHostVirtualFontPath(primary_fam, numeric_weight, italic_or_oblique);
    }

    // Tier 2b (Native OS fonts on disk): resolve each family in CSS fallback order.
#if !defined(__wasm__)
    if (resolved.empty()) {
        for (const auto& family : families) {
            std::string canonical = canonicalFontFamily(family);

            if (!italic_or_oblique) {
                std::vector<FontMatch> system_matches = findSystemFonts(canonical, numeric_weight);
                if (!system_matches.empty()) {
                    const std::string& path = system_matches[0].path;
                    if (!path.empty() && fontFileExists(path)) {
                        resolved = path;
                        break;
                    }
                }
            }

            std::vector<std::string> candidate_paths;
            candidate_paths.reserve(12);
            appendCandidatesForFamilyWeightStyle(canonical, numeric_weight, italic_or_oblique, candidate_paths);

            auto exact = kFontCandidates.find(toLowerAscii(family));
            if (exact != kFontCandidates.end()) {
                candidate_paths.insert(candidate_paths.end(), exact->second.begin(), exact->second.end());
            }

            if (!candidate_paths.empty()) {
                std::string found = findExistingFont(candidate_paths, numeric_weight, italic_or_oblique);
                if (!found.empty()) {
                    resolved = std::move(found);
                    break;
                }
            }
        }
    }

    if (resolved.empty()) {
        std::vector<std::string> fallback_paths;
        fallback_paths.reserve(12);
        appendCandidatesForFamilyWeightStyle("sans-serif", numeric_weight, italic_or_oblique, fallback_paths);
        resolved = findExistingFont(fallback_paths, numeric_weight, italic_or_oblique);
    }
#endif

    // Tier 3: Built-in compact embedded ASCII/Latin fallback TTF (always available, zero disk I/O).
    if (resolved.empty()) {
        resolved = kEmbeddedFallbackFontPath;
    }

    DONG_LOG_INFO("[FontResolver] Resolved family='%s' weight=%d italic=%d -> '%s'",
                  requested_family.c_str(), numeric_weight, italic_or_oblique ? 1 : 0, resolved.c_str());

    {
        dong::LockGuard<dong::Mutex> lock(getResolveCacheMutex());
        auto& cache = getResolveCache();
        if (cache.size() >= kMaxResolveCacheEntries) {
            cache.clear();
        }
        cache[cache_key] = resolved;
    }
    return resolved;
}

std::string resolveFontPath(const std::string& requested_family,
                            const std::string& font_weight) {
    return resolveFontPath(requested_family, font_weight, "normal");
}

std::string resolveFontPath(const std::string& requested_family) {
    return resolveFontPath(requested_family, "normal", "normal");
}

const std::vector<std::string>& getCJKFallbackFonts() {
    static const std::vector<std::string> cached_result = []() {
        std::vector<std::string> result;
#if !defined(__wasm__)
        result.reserve(kCJKFallbackFonts.size());
        for (const auto& path : kCJKFallbackFonts) {
            if (fontFileExists(path)) {
                result.push_back(path);
            }
        }
#endif
        return result;
    }();
    return cached_result;
}

const std::vector<std::string>& getEmojiFallbackFonts() {
    static const std::vector<std::string> existing_emoji_fonts = []() {
        std::vector<std::string> result;
#if !defined(__wasm__)
        for (const auto& font_path : kEmojiFallbackFonts) {
            if (fontFileExists(font_path)) {
                result.push_back(font_path);
            }
        }
#endif
        return result;
    }();
    return existing_emoji_fonts;
}

namespace {

// Extract the actual weight (100-900) and italic flag from a font file using the shared FreeType library.
FontFileProps getFontFileProps(const std::string& font_path) {
    {
        dong::LockGuard<dong::Mutex> lock(getFontFilePropsMutex());
        auto& cache = getFontFilePropsCache();
        auto it = cache.find(font_path);
        if (it != cache.end()) {
            return it->second;
        }
    }

    FontFileProps props{};
    FT_Library library = getSharedFreeTypeLibrary();
    if (!library) {
        return props;
    }

    FT_Face face = nullptr;
    if (openFreeTypeFace(library, font_path, &face) != 0 || !face) {
        return props;
    }

    {
        dong::LockGuard<dong::Mutex> ft_lock(getSharedFreeTypeMutex());

        int weight = 400;
        bool has_os2_weight = false;
        bool is_italic = (face->style_flags & FT_STYLE_FLAG_ITALIC) != 0;

        FT_ULong os2_length = 0;
        if (FT_Load_Sfnt_Table(face, FT_MAKE_TAG('O', 'S', '/', '2'), 0, nullptr, &os2_length) == 0 && os2_length >= 6) {
            std::vector<uint8_t> os2_table(os2_length);
            if (FT_Load_Sfnt_Table(face, FT_MAKE_TAG('O', 'S', '/', '2'), 0, os2_table.data(), &os2_length) == 0) {
                uint16_t weightClass = static_cast<uint16_t>(os2_table[4]) << 8 | os2_table[5];
                if (weightClass >= 100 && weightClass <= 900) {
                    weight = weightClass;
                    has_os2_weight = true;
                }
                if (os2_length >= 64) {
                    uint16_t fsSelection = static_cast<uint16_t>(os2_table[62]) << 8 | os2_table[63];
                    if ((fsSelection & 0x0001u) != 0 || (fsSelection & 0x0200u) != 0) {
                        is_italic = true;
                    }
                }
            }
        }

        std::string style_name = face->style_name ? face->style_name : "";
        std::transform(style_name.begin(), style_name.end(), style_name.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (!is_italic && (style_name.find("italic") != std::string::npos || style_name.find("oblique") != std::string::npos)) {
            is_italic = true;
        }

        if (!has_os2_weight) {
            if (face->style_flags & FT_STYLE_FLAG_BOLD) {
                weight = 700;
            }
            if (style_name.find("thin") != std::string::npos) {
                weight = 100;
            } else if (style_name.find("extralight") != std::string::npos || style_name.find("extra light") != std::string::npos) {
                weight = 200;
            } else if (style_name.find("light") != std::string::npos) {
                weight = 300;
            } else if (style_name.find("medium") != std::string::npos) {
                weight = 500;
            } else if (style_name.find("semibold") != std::string::npos || style_name.find("semi bold") != std::string::npos) {
                weight = 600;
            } else if (style_name.find("bold") != std::string::npos) {
                weight = 700;
            } else if (style_name.find("extrabold") != std::string::npos || style_name.find("extra bold") != std::string::npos) {
                weight = 800;
            } else if (style_name.find("black") != std::string::npos || style_name.find("heavy") != std::string::npos) {
                weight = 900;
            }
        }

        FT_Done_Face(face);

        if (weight < 100) weight = 100;
        if (weight > 900) weight = 900;
        props.weight = weight;
        props.is_italic = is_italic;
    }

    {
        dong::LockGuard<dong::Mutex> lock(getFontFilePropsMutex());
        auto& cache = getFontFilePropsCache();
        if (cache.size() >= kMaxFontFilePropsEntries) {
            cache.clear();
        }
        cache[font_path] = props;
    }
    return props;
}

// Find the font with matching style (italic/normal) and closest weight to requested_weight.
std::string findClosestWeightFont(const std::vector<std::string>& candidates, int requested_weight, bool want_italic) {
    if (candidates.empty()) {
        return {};
    }

    struct WeightedCandidate {
        std::string path;
        int actual_weight;
        int distance;
        bool is_italic;
    };

    std::vector<WeightedCandidate> weighted_candidates;
    weighted_candidates.reserve(candidates.size());

    for (const auto& path : candidates) {
        if (fontFileExists(path)) {
            FontFileProps props = getFontFileProps(path);
            int distance = std::abs(props.weight - requested_weight);
            weighted_candidates.push_back({path, props.weight, distance, props.is_italic});
        }
    }

    if (weighted_candidates.empty()) {
        return candidates[0];
    }

    std::stable_sort(weighted_candidates.begin(), weighted_candidates.end(),
                     [requested_weight, want_italic](const WeightedCandidate& a, const WeightedCandidate& b) {
                         const bool a_style_match = (a.is_italic == want_italic);
                         const bool b_style_match = (b.is_italic == want_italic);
                         if (a_style_match != b_style_match) {
                             return a_style_match;
                         }
                         if (a.distance != b.distance) {
                             return a.distance < b.distance;
                         }
                         if ((a.actual_weight >= requested_weight) && (b.actual_weight < requested_weight)) {
                             return true;
                         }
                         if ((b.actual_weight >= requested_weight) && (a.actual_weight < requested_weight)) {
                             return false;
                         }
                         return a.actual_weight > b.actual_weight;
                     });

    return weighted_candidates[0].path;
}

// Check if font supports specified Unicode codepoint using the shared FreeType library.
bool fontSupportsCodepoint(const std::string& font_path, uint32_t codepoint) {
    if (isHostVirtualFontPath(font_path)) {
        DongHostTextProvider* provider = DONG_HOST_TEXT();
        std::string fam;
        int w = 400;
        bool it = false;
        parseHostVirtualFontPath(font_path, fam, w, it);
        return provider && dong_host_text_can_handle(provider, codepoint, fam.c_str()) != 0;
    }
    ScopedFTFace scoped = acquireDesignUnitsFace(font_path);
    if (!scoped) {
        return false;
    }
    dong::LockGuard<dong::Mutex> ft_lock(getSharedFreeTypeMutex());
    return FT_Get_Char_Index(scoped.get(), codepoint) != 0;
}

} // namespace

std::string findFontForCodepoint(uint32_t codepoint,
                                 const std::string& primary_font) {
    if (!primary_font.empty() && fontSupportsCodepoint(primary_font, codepoint)) {
        return primary_font;
    }

    for (const auto& mem_path : getRegisteredMemoryFontPaths()) {
        if (fontSupportsCodepoint(mem_path, codepoint)) {
            return mem_path;
        }
    }

    for (const auto& fallback : getCJKFallbackFonts()) {
        if (fontSupportsCodepoint(fallback, codepoint)) {
            return fallback;
        }
    }

    if (DongHostTextProvider* provider = DONG_HOST_TEXT()) {
        if (dong_host_text_can_handle(provider, codepoint, "sans-serif") != 0) {
            return makeHostVirtualFontPath("sans-serif", 400, false);
        }
    }

    if (fontSupportsCodepoint(kEmbeddedFallbackFontPath, codepoint)) {
        return kEmbeddedFallbackFontPath;
    }

    return {};
}

} // namespace dong::render
