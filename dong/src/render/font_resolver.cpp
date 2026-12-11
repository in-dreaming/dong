#include "font_resolver.hpp"
#include "font_finder.hpp"
#include "font_metrics.hpp"
#include "../core/log.h"
#include "../../third_party/freetype/include/freetype/freetype.h"
#include "../../third_party/freetype/include/freetype/tttables.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace dong::render {

namespace {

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
    try {
        value = std::stoi(lower);
    } catch (...) {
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

    namespace fs = std::filesystem;

    // Collect existing font files preserving candidate priority and deduplicating paths
    std::vector<std::string> existing_fonts;
    std::unordered_set<std::string> seen;
    for (const auto& path : candidates) {
        if (path.empty() || !seen.insert(path).second) {
            continue;
        }
        std::error_code ec;
        if (fs::exists(path, ec) && !ec) {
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
    if (!trimmed.empty() && (trimmed.front() == '"' || trimmed.front() == '\'') && trimmed.back() == trimmed.front()) {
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

    // Common specific family names kept in lowercase, e.g. "arial", "helvetica", "times new roman", "segoe ui"
    return lower;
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

    bool operator==(const ResolveCacheKey& o) const {
        return numeric_weight == o.numeric_weight && italic == o.italic && family == o.family;
    }
};

struct ResolveCacheKeyHash {
    std::size_t operator()(const ResolveCacheKey& k) const {
        std::size_t h = std::hash<std::string>{}(k.family);
        h ^= std::hash<int>{}(k.numeric_weight) + 0x9e3779b9 + (h << 6) + (h >> 2);
        h ^= std::hash<bool>{}(k.italic) + 0x9e3779b9 + (h << 6) + (h >> 2);
        return h;
    }
};

std::mutex& getResolveCacheMutex() {
    static std::mutex s_mtx;
    return s_mtx;
}

std::unordered_map<ResolveCacheKey, std::string, ResolveCacheKeyHash>& getResolveCache() {
    static std::unordered_map<ResolveCacheKey, std::string, ResolveCacheKeyHash> s_cache;
    return s_cache;
}

} // namespace

std::string resolveFontPath(const std::string& requested_family,
                            const std::string& font_weight,
                            const std::string& font_style) {
    const int numeric_weight = normalizeFontWeight(font_weight);
    const bool italic_or_oblique = wantsItalicOrOblique(font_style);
    const ResolveCacheKey cache_key{requested_family, numeric_weight, italic_or_oblique};

    {
        std::lock_guard<std::mutex> lock(getResolveCacheMutex());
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

    DONG_LOG_DEBUG("[FontResolver] Resolving font: family='%s', weight=%d, italic=%d",
                   requested_family.c_str(), numeric_weight, italic_or_oblique ? 1 : 0);

    std::string resolved;

    // Resolve each family in CSS fallback order so an explicit earlier family (e.g. Arial)
    // is never overridden by a later generic family (e.g. sans-serif / Inter).
    for (const auto& family : families) {
        std::string canonical = canonicalFontFamily(family);

        // 1. System font lookup API (when non-italic; system lookup does not currently filter italic)
        if (!italic_or_oblique) {
            std::vector<FontMatch> system_matches = findSystemFonts(canonical, numeric_weight);
            if (!system_matches.empty()) {
                const std::string& path = system_matches[0].path;
                namespace fs = std::filesystem;
                std::error_code ec;
                if (!path.empty() && fs::exists(path, ec) && !ec) {
                    resolved = path;
                    break;
                }
            }
        }

        // 2. Hardcoded candidate paths for this specific family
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

    // 3. Final fallback to sans-serif if no requested family matched on disk
    if (resolved.empty()) {
        std::vector<std::string> fallback_paths;
        fallback_paths.reserve(12);
        appendCandidatesForFamilyWeightStyle("sans-serif", numeric_weight, italic_or_oblique, fallback_paths);
        resolved = findExistingFont(fallback_paths, numeric_weight, italic_or_oblique);
    }

    if (resolved.empty()) {
        DONG_LOG_ERROR("[FontResolver] Failed to find any font for '%s', weight=%d, italic=%d",
                       requested_family.c_str(), numeric_weight, italic_or_oblique ? 1 : 0);
    } else {
        DONG_LOG_INFO("[FontResolver] Resolved family='%s' weight=%d italic=%d -> '%s'",
                      requested_family.c_str(), numeric_weight, italic_or_oblique ? 1 : 0, resolved.c_str());
    }

    {
        std::lock_guard<std::mutex> lock(getResolveCacheMutex());
        getResolveCache()[cache_key] = resolved;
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
        result.reserve(kCJKFallbackFonts.size());
        namespace fs = std::filesystem;
        for (const auto& path : kCJKFallbackFonts) {
            std::error_code ec;
            if (fs::exists(path, ec) && !ec) {
                result.push_back(path);
            }
        }
        return result;
    }();
    return cached_result;
}

const std::vector<std::string>& getEmojiFallbackFonts() {
    static const std::vector<std::string> existing_emoji_fonts = []() {
        std::vector<std::string> result;
        namespace fs = std::filesystem;
        for (const auto& font_path : kEmojiFallbackFonts) {
            std::error_code ec;
            if (fs::exists(font_path, ec) && !ec) {
                result.push_back(font_path);
            }
        }
        return result;
    }();
    return existing_emoji_fonts;
}

namespace {

struct FontFileProps {
    int weight = 400;
    bool is_italic = false;
};

// Extract the actual weight (100-900) and italic flag from a font file using the shared FreeType library.
FontFileProps getFontFileProps(const std::string& font_path) {
    static std::mutex s_props_mutex;
    static std::unordered_map<std::string, FontFileProps> s_props_cache;

    {
        std::lock_guard<std::mutex> lock(s_props_mutex);
        auto it = s_props_cache.find(font_path);
        if (it != s_props_cache.end()) {
            return it->second;
        }
    }

    FontFileProps props{};
    FT_Library library = getSharedFreeTypeLibrary();
    if (!library) {
        return props;
    }

    {
        std::lock_guard<std::mutex> ft_lock(getSharedFreeTypeMutex());
        FT_Face face = nullptr;
        if (FT_New_Face(library, font_path.c_str(), 0, &face) != 0 || !face) {
            return props;
        }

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
        std::lock_guard<std::mutex> lock(s_props_mutex);
        s_props_cache[font_path] = props;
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
        namespace fs = std::filesystem;
        std::error_code ec;
        if (fs::exists(path, ec) && !ec) {
            FontFileProps props = getFontFileProps(path);
            int distance = std::abs(props.weight - requested_weight);
            weighted_candidates.push_back({path, props.weight, distance, props.is_italic});
        }
    }

    if (weighted_candidates.empty()) {
        return candidates[0];
    }

    // Use stable_sort so earlier preferred candidates win ties cleanly.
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

    DONG_LOG_DEBUG("[FontResolver] Requested weight %d italic=%d -> selected '%s' (weight=%d italic=%d dist=%d)",
                   requested_weight,
                   want_italic ? 1 : 0,
                   weighted_candidates[0].path.c_str(),
                   weighted_candidates[0].actual_weight,
                   weighted_candidates[0].is_italic ? 1 : 0,
                   weighted_candidates[0].distance);

    return weighted_candidates[0].path;
}

// Check if font supports specified Unicode codepoint using the shared FreeType library.
bool fontSupportsCodepoint(const ::std::string& font_path, uint32_t codepoint) {
    FT_Face face = getOrCreateDesignUnitsFace(font_path);
    if (!face) {
        return false;
    }
    std::lock_guard<std::mutex> ft_lock(getSharedFreeTypeMutex());
    return FT_Get_Char_Index(face, codepoint) != 0;
}

} // namespace

::std::string findFontForCodepoint(uint32_t codepoint, 
                                  const ::std::string& primary_font) {
    // First check primary font
    if (!primary_font.empty() && fontSupportsCodepoint(primary_font, codepoint)) {
        return primary_font;
    }
    
    // Try CJK fallback fonts
    for (const auto& fallback : kCJKFallbackFonts) {
        namespace fs = ::std::filesystem;
        ::std::error_code ec;
        if (fs::exists(fallback, ec) && !ec) {
            if (fontSupportsCodepoint(fallback, codepoint)) {
                return fallback;
            }
        }
    }
    
    // No font found supporting this character
    return {};
}

} // namespace dong::render
