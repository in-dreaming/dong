#include "font_resolver_v2.hpp"
#include "embedded_fallback_font.hpp"

#include <hb.h>
#include <hb-ot.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <mutex>
#include <system_error>

namespace dong::render {

namespace {

constexpr size_t kMaxMemoEntries = 4096;

uint16_t readBeU16(const uint8_t* p) noexcept {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) |
                                 static_cast<uint16_t>(p[1]));
}

int16_t readBeS16(const uint8_t* p) noexcept {
    return static_cast<int16_t>(readBeU16(p));
}

uint32_t readBeU32(const uint8_t* p) noexcept {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

char asciiLower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

std::string toLowerAscii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) out.push_back(asciiLower(c));
    return out;
}

std::string_view trimWhitespace(std::string_view sv) noexcept {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' ||
                           sv.front() == '\r' || sv.front() == '\n')) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' ||
                           sv.back() == '\r' || sv.back() == '\n')) {
        sv.remove_suffix(1);
    }
    return sv;
}

bool containsAsciiCI(std::string_view haystack, std::string_view needle) noexcept {
    if (needle.empty() || needle.size() > haystack.size()) return false;
    for (size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
        bool match = true;
        for (size_t j = 0; j < needle.size(); ++j) {
            if (asciiLower(haystack[i + j]) != asciiLower(needle[j])) {
                match = false;
                break;
            }
        }
        if (match) return true;
    }
    return false;
}

bool isSupportedFontExtension(const std::filesystem::path& p) {
    const std::string ext = toLowerAscii(p.extension().string());
    return ext == ".ttf" || ext == ".otf" || ext == ".ttc" || ext == ".otc";
}

float widthClassToPercent(uint16_t width_class) noexcept {
    switch (width_class) {
        case 1: return 50.0f;
        case 2: return 62.5f;
        case 3: return 75.0f;
        case 4: return 87.5f;
        case 5: return 100.0f;
        case 6: return 112.5f;
        case 7: return 125.0f;
        case 8: return 150.0f;
        case 9: return 200.0f;
        default: return 100.0f;
    }
}

void appendUtf8(std::string& out, uint32_t cp) {
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0x10FFFFu) {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

std::string decodeNameBytes(const uint8_t* bytes, size_t len, bool is_utf16be) {
    std::string out;
    if (!is_utf16be) {
        out.reserve(len);
        for (size_t i = 0; i < len; ++i) {
            const uint8_t b = bytes[i];
            if (b != 0 && b < 0x80u) {
                out.push_back(static_cast<char>(b));
            } else if (b >= 0x80u) {
                // Keep non-ASCII MacRoman bytes mapped safely as replacement char.
                appendUtf8(out, 0xFFFDu);
            }
        }
        return out;
    }

    out.reserve(len / 2);
    size_t i = 0;
    while (i + 1 < len) {
        const uint16_t u1 = readBeU16(bytes + i);
        i += 2;
        if (u1 >= 0xD800u && u1 <= 0xDBFFu && i + 1 < len) {
            const uint16_t u2 = readBeU16(bytes + i);
            if (u2 >= 0xDC00u && u2 <= 0xDFFFu) {
                i += 2;
                const uint32_t cp = 0x10000u +
                    ((static_cast<uint32_t>(u1 - 0xD800u) << 10) |
                     static_cast<uint32_t>(u2 - 0xDC00u));
                appendUtf8(out, cp);
                continue;
            }
        }
        if (u1 != 0) appendUtf8(out, u1);
    }
    return out;
}

struct ParsedNames {
    std::string family;              // nameID 1
    std::string subfamily;           // nameID 2
    std::string full_name;           // nameID 4
    std::string typographic_family;  // nameID 16
    std::string typographic_sub;     // nameID 17
};

// Minimal bounds-checked OpenType `name` table parser (~45 lines of logic)
// so HarfBuzz-lean can keep HB_NO_NAME enabled.
ParsedNames parseNameTable(hb_face_t* face) {
    ParsedNames result;
    OwnedHbBlob blob(hb_face_reference_table(face, HB_TAG('n', 'a', 'm', 'e')));
    const uint8_t* data = blob.data();
    const size_t size = blob.size();
    if (!data || size < 6) return result;

    const uint16_t count = readBeU16(data + 2);
    const uint16_t string_offset = readBeU16(data + 4);
    if (string_offset > size) return result;

    const size_t max_records = (size - 6) / 12;
    const size_t record_count = std::min<size_t>(count, max_records);

    int best_score[5] = {0, 0, 0, 0, 0};  // Slots for nameIDs {1, 2, 4, 16, 17}

    auto slotForId = [](uint16_t name_id) noexcept -> int {
        switch (name_id) {
            case 1: return 0;
            case 2: return 1;
            case 4: return 2;
            case 16: return 3;
            case 17: return 4;
            default: return -1;
        }
    };

    for (size_t i = 0; i < record_count; ++i) {
        const uint8_t* rec = data + 6 + i * 12;
        const uint16_t platform_id = readBeU16(rec + 0);
        const uint16_t encoding_id = readBeU16(rec + 2);
        const uint16_t language_id = readBeU16(rec + 4);
        const uint16_t name_id = readBeU16(rec + 6);
        const uint16_t length = readBeU16(rec + 8);
        const uint16_t offset = readBeU16(rec + 10);

        const int slot = slotForId(name_id);
        if (slot < 0) continue;

        int score = 0;
        bool is_utf16be = false;
        if (platform_id == 3 && (encoding_id == 1 || encoding_id == 10)) {
            is_utf16be = true;
            score = (language_id == 0x0409u) ? 4 : 3;
        } else if (platform_id == 0) {
            is_utf16be = true;
            score = 2;
        } else if (platform_id == 1 && encoding_id == 0) {
            is_utf16be = false;
            score = (language_id == 0u) ? 1 : 0;
        }

        if (score <= best_score[slot]) continue;

        const size_t start = static_cast<size_t>(string_offset) + offset;
        if (start > size || length > size - start) continue;

        std::string decoded = decodeNameBytes(data + start, length, is_utf16be);
        if (decoded.empty()) continue;

        best_score[slot] = score;
        switch (slot) {
            case 0: result.family = std::move(decoded); break;
            case 1: result.subfamily = std::move(decoded); break;
            case 2: result.full_name = std::move(decoded); break;
            case 3: result.typographic_family = std::move(decoded); break;
            case 4: result.typographic_sub = std::move(decoded); break;
            default: break;
        }
    }

    return result;
}

uint16_t clampWeight(uint16_t w) noexcept {
    if (w < 100u) return 100u;
    if (w > 900u) return 900u;
    return w;
}

// CSS Fonts Level 4 numeric weight distance rank (lower = better match).
int cssWeightMatchRank(uint16_t target, uint16_t candidate) noexcept {
    target = clampWeight(target);
    candidate = clampWeight(candidate);
    if (candidate == target) return 0;

    if (target >= 400u && target <= 500u) {
        if (candidate > target && candidate <= 500u) return static_cast<int>(candidate - target);
        if (candidate < target) return 1000 + static_cast<int>(target - candidate);
        return 2000 + static_cast<int>(candidate - 500u);
    }
    if (target < 400u) {
        if (candidate < target) return static_cast<int>(target - candidate);
        return 1000 + static_cast<int>(candidate - target);
    }
    // target > 500
    if (candidate > target) return static_cast<int>(candidate - target);
    return 1000 + static_cast<int>(target - candidate);
}

struct MatchScore {
    int custom_rank = 1;       // 0 = custom font, 1 = system font
    int slant_rank = 1;        // 0 = exact italic match, 1 = mismatch
    int weight_rank = 99999;   // CSS Fonts 4 distance
    int width_diff = 99999;    // Prefer normal width (100%) on ties

    bool betterThan(const MatchScore& o) const noexcept {
        if (custom_rank != o.custom_rank) return custom_rank < o.custom_rank;
        if (slant_rank != o.slant_rank) return slant_rank < o.slant_rank;
        if (weight_rank != o.weight_rank) return weight_rank < o.weight_rank;
        return width_diff < o.width_diff;
    }
};

MatchScore scoreRecord(const FontRecord& rec, uint16_t target_weight, bool target_italic) noexcept {
    MatchScore s;
    s.custom_rank = rec.is_custom ? 0 : 1;
    s.slant_rank = (rec.is_italic == target_italic) ? 0 : 1;
    s.weight_rank = cssWeightMatchRank(target_weight, rec.weight);
    s.width_diff = static_cast<int>(std::fabs(rec.width - 100.0f));
    return s;
}

std::string_view canonicalGeneric(std::string_view lower_name) noexcept {
    if (lower_name == "sans" || lower_name == "sans-serif" ||
        lower_name == "system-ui" || lower_name == "-apple-system" ||
        lower_name == "blinkmacsystemfont" || lower_name == "ui-sans-serif") {
        return "sans-serif";
    }
    if (lower_name == "serif" || lower_name == "ui-serif") {
        return "serif";
    }
    if (lower_name == "mono" || lower_name == "monospace" || lower_name == "ui-monospace") {
        return "monospace";
    }
    if (lower_name == "emoji" || lower_name == "color emoji") {
        return "emoji";
    }
    if (lower_name == "cursive" || lower_name == "fantasy") {
        return "sans-serif";
    }
    return {};
}

// Coarse Unicode script/block bucket used as a hint key inside memo_cache_.
// Every fallback hit is still verified with hb_font_get_nominal_glyph() so partial
// font coverage never returns a wrong font.
uint32_t classifyScriptBucket(uint32_t cp) noexcept {
    if (cp < 0x0080u) return 1u;                                        // Basic Latin
    if (cp < 0x0250u) return 2u;                                        // Latin Extended
    if (cp >= 0x0370u && cp <= 0x03FFu) return 3u;                      // Greek
    if (cp >= 0x0400u && cp <= 0x052Fu) return 4u;                      // Cyrillic
    if (cp >= 0x0590u && cp <= 0x05FFu) return 5u;                      // Hebrew
    if (cp >= 0x0600u && cp <= 0x06FFu) return 6u;                      // Arabic
    if (cp >= 0x0900u && cp <= 0x0DFFu) return 7u;                      // Indic
    if (cp >= 0x0E00u && cp <= 0x0E7Fu) return 8u;                      // Thai
    if (cp >= 0x2000u && cp <= 0x23FFu) return 9u;                      // Punct/Math/Symbols
    if (cp >= 0x2600u && cp <= 0x27BFu) return 10u;                     // Misc Symbols/Dingbats
    if (cp >= 0x3000u && cp <= 0x30FFu) return 11u;                     // CJK Punct/Kana
    if (cp >= 0x3400u && cp <= 0x9FFFu) return 12u;                     // CJK Unified
    if (cp >= 0xAC00u && cp <= 0xD7AFu) return 13u;                     // Hangul
    if (cp >= 0xF900u && cp <= 0xFAFFu) return 14u;                     // CJK Compatibility
    if (cp >= 0xFF00u && cp <= 0xFFEFu) return 15u;                     // Fullwidth
    if (cp >= 0x1F000u && cp <= 0x1FAFFu) return 16u;                   // Emoji
    return 17u + ((cp >> 8) & 0xFFu);                                   // Plane/block fallback
}

bool isEmojiLikely(uint32_t cp) noexcept {
    return (cp >= 0x1F000u && cp <= 0x1FAFFu) ||
           (cp >= 0x2600u && cp <= 0x27BFu);
}

bool isCjkLikely(uint32_t cp) noexcept {
    return (cp >= 0x2E80u && cp <= 0x9FFFu) ||
           (cp >= 0xAC00u && cp <= 0xD7AFu) ||
           (cp >= 0xF900u && cp <= 0xFAFFu) ||
           (cp >= 0xFF00u && cp <= 0xFFEFu) ||
           (cp >= 0x20000u && cp <= 0x2FA1Fu);
}

void markCmapPageRange(FontRecord& rec, uint32_t start_cp, uint32_t end_cp) noexcept {
    if (start_cp > end_cp) return;
    if (start_cp > 0x10FFFFu) return;
    if (end_cp > 0x10FFFFu) end_cp = 0x10FFFFu;
    const uint32_t p0 = start_cp >> 8;
    const uint32_t p1 = end_cp >> 8;
    for (uint32_t p = p0; p <= p1 && p < 4352u; ++p) {
        rec.cmap_pages[p >> 6] |= (1ULL << (p & 63u));
    }
}

void parseCmapFormat4Pages(const uint8_t* sub, size_t len, FontRecord& rec) noexcept {
    if (len < 16) return;
    const uint16_t seg_count_x2 = readBeU16(sub + 6);
    if ((seg_count_x2 & 1u) != 0u || seg_count_x2 == 0u) return;
    const size_t seg_count = seg_count_x2 / 2u;
    const size_t end_off = 14u;
    const size_t start_off = end_off + seg_count * 2u + 2u;
    const size_t delta_off = start_off + seg_count * 2u;
    const size_t range_off = delta_off + seg_count * 2u;
    if (range_off + seg_count * 2u > len) return;

    for (size_t i = 0; i < seg_count; ++i) {
        const uint16_t end_c = readBeU16(sub + end_off + i * 2u);
        const uint16_t start_c = readBeU16(sub + start_off + i * 2u);
        if (start_c == 0xFFFFu && end_c == 0xFFFFu) break;
        if (start_c > end_c) continue;
        const int16_t id_delta = readBeS16(sub + delta_off + i * 2u);
        const uint16_t id_range = readBeU16(sub + range_off + i * 2u);
        if (id_range == 0u) {
            markCmapPageRange(rec, start_c, end_c);
        } else {
            const size_t rpos = range_off + i * 2u + id_range;
            for (uint32_t cp = start_c; cp <= end_c; ++cp) {
                const size_t entry_off = rpos + static_cast<size_t>(cp - start_c) * 2u;
                if (entry_off + 2u > len) break;
                const uint16_t raw_gid = readBeU16(sub + entry_off);
                if (raw_gid != 0u && static_cast<uint16_t>(raw_gid + id_delta) != 0u) {
                    markCmapPageRange(rec, cp, cp);
                }
            }
        }
    }
    rec.has_cmap_pages = true;
}

void parseCmapFormat6Pages(const uint8_t* sub, size_t len, FontRecord& rec) noexcept {
    if (len < 10) return;
    const uint16_t first_code = readBeU16(sub + 6);
    const uint16_t entry_count = readBeU16(sub + 8);
    if (10u + static_cast<size_t>(entry_count) * 2u > len) return;
    for (uint16_t i = 0; i < entry_count; ++i) {
        if (readBeU16(sub + 10u + i * 2u) != 0u) {
            const uint32_t cp = static_cast<uint32_t>(first_code) + i;
            markCmapPageRange(rec, cp, cp);
        }
    }
    rec.has_cmap_pages = true;
}

void parseCmapFormat12Or13Pages(const uint8_t* sub, size_t len, FontRecord& rec) noexcept {
    if (len < 16) return;
    const uint32_t num_groups = readBeU32(sub + 12);
    const size_t max_groups = (len - 16u) / 12u;
    const size_t count = std::min<size_t>(num_groups, max_groups);
    for (size_t i = 0; i < count; ++i) {
        const uint8_t* g = sub + 16u + i * 12u;
        const uint32_t start_c = readBeU32(g + 0);
        const uint32_t end_c = readBeU32(g + 4);
        const uint32_t start_gid = readBeU32(g + 8);
        if (start_gid == 0u && start_c == end_c) continue;
        markCmapPageRange(rec, start_c, end_c);
    }
    rec.has_cmap_pages = true;
}

void populateCmapPages(hb_face_t* face, FontRecord& rec) noexcept {
    rec.has_cmap_pages = false;
    rec.cmap_pages.fill(0ULL);
    OwnedHbBlob blob(hb_face_reference_table(face, HB_TAG('c', 'm', 'a', 'p')));
    const uint8_t* data = blob.data();
    const size_t size = blob.size();
    if (!data || size < 4u) return;
    const uint16_t num_tables = readBeU16(data + 2);
    const size_t max_tables = (size - 4u) / 8u;
    const size_t count = std::min<size_t>(num_tables, max_tables);
    for (size_t i = 0; i < count; ++i) {
        const uint8_t* er = data + 4u + i * 8u;
        const uint16_t platform_id = readBeU16(er + 0);
        const uint16_t encoding_id = readBeU16(er + 2);
        const uint32_t sub_off = readBeU32(er + 4);
        const bool is_unicode = (platform_id == 0u) ||
                                (platform_id == 3u && (encoding_id == 1u || encoding_id == 10u));
        if (!is_unicode || sub_off >= size || size - sub_off < 4u) continue;
        const uint8_t* sub = data + sub_off;
        const size_t rem = size - sub_off;
        const uint16_t format = readBeU16(sub + 0);
        if (format == 4u) {
            parseCmapFormat4Pages(sub, rem, rec);
        } else if (format == 6u) {
            parseCmapFormat6Pages(sub, rem, rec);
        } else if (format == 12u || format == 13u) {
            parseCmapFormat12Or13Pages(sub, rem, rec);
        }
    }
}

void pushUniqueDir(std::vector<std::string>& dirs, std::string path) {
    if (path.empty()) return;
    for (const auto& existing : dirs) {
        if (existing == path) return;
    }
    dirs.push_back(std::move(path));
}

} // namespace

// =============================================================================
// MemoKeyHash
// =============================================================================

size_t FontResolverV2::MemoKeyHash::operator()(const MemoKey& k) const noexcept {
    size_t h = std::hash<std::string>{}(k.family_list);
    h ^= std::hash<uint16_t>{}(k.weight) + 0x9e3779b9u + (h << 6) + (h >> 2);
    h ^= std::hash<bool>{}(k.italic) + 0x9e3779b9u + (h << 6) + (h >> 2);
    h ^= std::hash<uint32_t>{}(k.script_bucket) + 0x9e3779b9u + (h << 6) + (h >> 2);
    return h;
}

// =============================================================================
// Construction & Static Helpers
// =============================================================================

FontResolverV2::FontResolverV2(FontFaceRegistry& registry)
    : registry_(registry) {}

std::vector<std::string> FontResolverV2::defaultSystemFontDirs() {
    std::vector<std::string> dirs;
#if defined(_WIN32)
    if (const char* windir = std::getenv("WINDIR"); windir && windir[0] != '\0') {
        pushUniqueDir(dirs, std::string(windir) + "\\Fonts");
    } else {
        pushUniqueDir(dirs, "C:\\Windows\\Fonts");
    }
    if (const char* local_app = std::getenv("LOCALAPPDATA"); local_app && local_app[0] != '\0') {
        pushUniqueDir(dirs, std::string(local_app) + "\\Microsoft\\Windows\\Fonts");
    }
#elif defined(__ANDROID__)
    pushUniqueDir(dirs, "/system/fonts");
    pushUniqueDir(dirs, "/product/fonts");
#elif defined(__APPLE__)
    pushUniqueDir(dirs, "/System/Library/Fonts");
    pushUniqueDir(dirs, "/System/Library/Fonts/Supplemental");
    pushUniqueDir(dirs, "/Library/Fonts");
    if (const char* home = std::getenv("HOME"); home && home[0] != '\0') {
        pushUniqueDir(dirs, std::string(home) + "/Library/Fonts");
    }
#else
    pushUniqueDir(dirs, "/usr/share/fonts");
    pushUniqueDir(dirs, "/usr/local/share/fonts");
    if (const char* home = std::getenv("HOME"); home && home[0] != '\0') {
        pushUniqueDir(dirs, std::string(home) + "/.local/share/fonts");
        pushUniqueDir(dirs, std::string(home) + "/.fonts");
    }
#endif
    return dirs;
}

std::vector<std::string> FontResolverV2::parseFamilyList(std::string_view css_font_family_list) {
    std::vector<std::string> out;
    size_t i = 0;
    const size_t n = css_font_family_list.size();

    while (i < n) {
        while (i < n && (css_font_family_list[i] == ' ' || css_font_family_list[i] == '\t' ||
                         css_font_family_list[i] == ',')) {
            ++i;
        }
        if (i >= n) break;

        if (css_font_family_list[i] == '\'' || css_font_family_list[i] == '"') {
            const char quote = css_font_family_list[i++];
            const size_t start = i;
            while (i < n && css_font_family_list[i] != quote) {
                ++i;
            }
            std::string_view name = trimWhitespace(css_font_family_list.substr(start, i - start));
            if (!name.empty()) out.emplace_back(name);
            if (i < n) ++i;  // skip closing quote
            while (i < n && css_font_family_list[i] != ',') ++i;
        } else {
            const size_t start = i;
            while (i < n && css_font_family_list[i] != ',') ++i;
            std::string_view name = trimWhitespace(css_font_family_list.substr(start, i - start));
            if (!name.empty()) out.emplace_back(name);
        }
    }

    return out;
}

namespace {

std::vector<FontRecord> parseFontBlobMetadata(hb_blob_t* blob,
                                              const std::string& path_str,
                                              bool is_custom) {
    std::vector<FontRecord> out;
    if (!blob) return out;
    const unsigned int face_count = hb_face_count(blob);
    if (face_count == 0) return out;

    out.reserve(face_count);
    for (unsigned int fi = 0; fi < face_count; ++fi) {
        hb_face_t* face = hb_face_create(blob, fi);
        if (!face || face == hb_face_get_empty()) {
            if (face) hb_face_destroy(face);
            continue;
        }

        FontRecord rec;
        rec.path = path_str;
        rec.face_index = fi;
        rec.is_custom = is_custom;

        ParsedNames names = parseNameTable(face);
        rec.family = !names.family.empty() ? std::move(names.family) : names.typographic_family;
        rec.typographic_family = std::move(names.typographic_family);
        rec.subfamily = !names.typographic_sub.empty()
                            ? std::move(names.typographic_sub)
                            : std::move(names.subfamily);
        rec.full_name = std::move(names.full_name);

        if (rec.family.empty()) {
            const size_t slash = path_str.find_last_of("/\\");
            std::string_view fname = (slash == std::string::npos)
                ? std::string_view(path_str)
                : std::string_view(path_str).substr(slash + 1u);
            const size_t dot = fname.find_last_of('.');
            if (dot != std::string_view::npos && dot > 0u) fname = fname.substr(0u, dot);
            rec.family.assign(fname);
        }

        bool has_os2 = false;
        OwnedHbBlob os2_blob(hb_face_reference_table(face, HB_TAG('O', 'S', '/', '2')));
        if (os2_blob.size() >= 64) {
            has_os2 = true;
            const uint8_t* p = os2_blob.data();
            const uint16_t w = readBeU16(p + 4);
            if (w >= 100u && w <= 900u) rec.weight = w;
            rec.width = widthClassToPercent(readBeU16(p + 6));
            if (p[32] == 2u && p[35] == 9u) {
                rec.is_monospace = true;
            }
            const uint16_t fs_selection = readBeU16(p + 62);
            rec.is_italic = (fs_selection & (1u << 0)) != 0 || (fs_selection & (1u << 9)) != 0;
            rec.is_bold = (fs_selection & (1u << 5)) != 0;
        }

        if (!has_os2) {
            OwnedHbBlob head_blob(hb_face_reference_table(face, HB_TAG('h', 'e', 'a', 'd')));
            if (head_blob.size() >= 46) {
                const uint16_t mac_style = readBeU16(head_blob.data() + 44);
                rec.is_bold = (mac_style & (1u << 0)) != 0;
                rec.is_italic = (mac_style & (1u << 1)) != 0;
                if (rec.is_bold) rec.weight = 700;
            }
        }

        OwnedHbBlob post_blob(hb_face_reference_table(face, HB_TAG('p', 'o', 's', 't')));
        if (post_blob.size() >= 16) {
            if (readBeU32(post_blob.data() + 12) != 0u) {
                rec.is_monospace = true;
            }
            const int16_t angle_hi = readBeS16(post_blob.data() + 4);
            if (angle_hi != 0) rec.is_italic = true;
        }

        if (!rec.is_italic &&
            (containsAsciiCI(rec.subfamily, "italic") ||
             containsAsciiCI(rec.subfamily, "oblique"))) {
            rec.is_italic = true;
        }
        if (containsAsciiCI(rec.family, "mono") ||
            containsAsciiCI(rec.family, "courier") ||
            containsAsciiCI(rec.family, "consolas")) {
            rec.is_monospace = true;
        }
        rec.is_serif = containsAsciiCI(rec.family, "serif") &&
                       !containsAsciiCI(rec.family, "sans");

        rec.is_color_emoji = (hb_ot_color_has_png(face) != 0) ||
                             (hb_ot_color_has_layers(face) != 0) ||
                             (hb_ot_color_has_paint(face) != 0);

        populateCmapPages(face, rec);

        hb_face_destroy(face);
        out.push_back(std::move(rec));
    }

    return out;
}

} // namespace

std::vector<FontRecord> FontResolverV2::parseFontFileMetadata(std::string_view file_path,
                                                              bool is_custom) {
    if (file_path.empty()) return {};
#if defined(__wasm__)
    (void)is_custom;
    return {};
#else
    std::string path_str(file_path);
    OwnedHbBlob file_blob(hb_blob_create_from_file_or_fail(path_str.c_str()));
    if (!file_blob || file_blob.empty()) return {};
    hb_blob_make_immutable(file_blob.raw());
    return parseFontBlobMetadata(file_blob.raw(), path_str, is_custom);
#endif
}

size_t FontResolverV2::addCustomFontMemory(std::string_view family_override,
                                           const uint8_t* bytes,
                                           size_t size,
                                           uint16_t weight_override,
                                           bool italic_override) {
    if (!bytes || size == 0u) return 0u;
    const uint64_t seq = memory_font_seq_.fetch_add(1u, std::memory_order_relaxed) + 1u;
    std::string key = "mem://";
    if (!family_override.empty()) {
        key.append(family_override);
    } else {
        key.append("font");
    }
    key.push_back('#');
    key.append(std::to_string(seq));

    const uint32_t face_count = registry_.registerMemoryBlob(key, bytes, size);
    if (face_count == 0u) return 0u;

    hb_blob_t* temp_blob = hb_blob_create(
        reinterpret_cast<const char*>(bytes),
        static_cast<unsigned int>(size),
        HB_MEMORY_MODE_READONLY,
        nullptr,
        nullptr);
    if (!temp_blob) return 0u;
    hb_blob_make_immutable(temp_blob);
    std::vector<FontRecord> parsed = parseFontBlobMetadata(temp_blob, key, true);
    hb_blob_destroy(temp_blob);
    if (parsed.empty()) return 0u;

    const std::string alias_override = toLowerAscii(trimWhitespace(family_override));
    dong::UniqueLock<dong::SharedMutex> write_lock(mutex_);
    indexed_files_.insert(key);
    const size_t added = parsed.size();
    for (auto& rec : parsed) {
        if (weight_override >= 100u && weight_override <= 900u) {
            rec.weight = weight_override;
            rec.is_bold = (weight_override >= 600u);
        }
        if (italic_override) {
            rec.is_italic = true;
        }
        if (rec.family.empty() && !family_override.empty()) {
            rec.family = std::string(trimWhitespace(family_override));
        }
        const size_t idx = records_.size();
        registerRecordLocked(std::move(rec));
        if (!alias_override.empty()) {
            auto& vec = family_map_[alias_override];
            if (vec.empty() || vec.back() != idx) {
                vec.push_back(idx);
            }
        }
    }
    memo_cache_.clear();
    return added;
}

// =============================================================================
// Indexing
// =============================================================================

void FontResolverV2::registerRecordLocked(FontRecord rec) {
    const size_t idx = records_.size();
    auto addAlias = [&](std::string_view name) {
        if (name.empty()) return;
        std::string key = toLowerAscii(name);
        auto& vec = family_map_[key];
        if (vec.empty() || vec.back() != idx) {
            vec.push_back(idx);
        }
    };

    addAlias(rec.family);
    addAlias(rec.typographic_family);
    addAlias(rec.full_name);

    records_.push_back(std::move(rec));
}

size_t FontResolverV2::indexFileLocked(const std::string& path, bool is_custom) {
    if (path.empty()) return 0;
    if (indexed_files_.find(path) != indexed_files_.end()) {
        // If re-registered as custom, upgrade existing records rather than duplicating.
        if (is_custom) {
            for (auto& rec : records_) {
                if (rec.path == path) rec.is_custom = true;
            }
            memo_cache_.clear();
        }
        return 0;
    }

    std::vector<FontRecord> parsed = parseFontFileMetadata(path, is_custom);
    if (parsed.empty()) return 0;

    indexed_files_.insert(path);
    const size_t added = parsed.size();
    for (auto& rec : parsed) {
        registerRecordLocked(std::move(rec));
    }
    memo_cache_.clear();
    return added;
}

size_t FontResolverV2::scanDirectoryLocked(const std::string& dir_path, bool is_custom) {
#if defined(__wasm__)
    (void)dir_path;
    (void)is_custom;
    return 0u;
#else
    std::error_code ec;
    const std::filesystem::path root(dir_path);
    if (!std::filesystem::exists(root, ec) || ec) return 0;
    if (!std::filesystem::is_directory(root, ec) || ec) return 0;

    std::vector<std::string> font_files;
    const auto opts = std::filesystem::directory_options::skip_permission_denied;
    std::filesystem::recursive_directory_iterator it(root, opts, ec);
    const std::filesystem::recursive_directory_iterator end;
    while (!ec && it != end) {
        std::error_code entry_ec;
        if (it->is_regular_file(entry_ec) && !entry_ec && isSupportedFontExtension(it->path())) {
            font_files.push_back(it->path().string());
        }
        it.increment(ec);
    }

    // Deterministic order across filesystems.
    std::sort(font_files.begin(), font_files.end());

    size_t added = 0;
    for (const auto& f : font_files) {
        added += indexFileLocked(f, is_custom);
    }
    return added;
#endif
}

void FontResolverV2::ensureSystemScannedLocked() {
    if (system_scanned_) return;
    system_scanned_ = true;

#if !defined(__wasm__)
    // Process-wide cached system font index so creating multiple Dong views / contexts
    // does not repeatedly re-scan C:\Windows\Fonts or /usr/share/fonts.
    struct ProcessSystemFontCache {
        std::mutex mtx;
        bool populated = false;
        std::vector<FontRecord> records;
        std::vector<std::string> files;
        double scan_ms = 0.0;
    };
    static ProcessSystemFontCache g_sys_cache;

    {
        std::lock_guard<std::mutex> lock(g_sys_cache.mtx);
        if (!g_sys_cache.populated) {
            const auto t0 = std::chrono::steady_clock::now();
            std::vector<std::string> font_files;
            for (const auto& dir : defaultSystemFontDirs()) {
                std::error_code ec;
                const std::filesystem::path root(dir);
                if (!std::filesystem::exists(root, ec) || ec) continue;
                if (!std::filesystem::is_directory(root, ec) || ec) continue;
                const auto opts = std::filesystem::directory_options::skip_permission_denied;
                std::filesystem::recursive_directory_iterator it(root, opts, ec);
                const std::filesystem::recursive_directory_iterator end;
                while (!ec && it != end) {
                    std::error_code entry_ec;
                    if (it->is_regular_file(entry_ec) && !entry_ec && isSupportedFontExtension(it->path())) {
                        font_files.push_back(it->path().string());
                    }
                    it.increment(ec);
                }
            }
            std::sort(font_files.begin(), font_files.end());
            font_files.erase(std::unique(font_files.begin(), font_files.end()), font_files.end());

            for (const auto& f : font_files) {
                std::vector<FontRecord> parsed = parseFontFileMetadata(f, false);
                if (!parsed.empty()) {
                    g_sys_cache.files.push_back(f);
                    for (auto& rec : parsed) {
                        g_sys_cache.records.push_back(std::move(rec));
                    }
                }
            }
            const auto t1 = std::chrono::steady_clock::now();
            g_sys_cache.scan_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
            g_sys_cache.populated = true;
        }

        const auto t0 = std::chrono::steady_clock::now();
        for (const auto& f : g_sys_cache.files) {
            indexed_files_.insert(f);
        }
        for (const auto& rec : g_sys_cache.records) {
            registerRecordLocked(rec);
        }
        memo_cache_.clear();
        const auto t1 = std::chrono::steady_clock::now();
        last_scan_ms_ = std::chrono::duration<double, std::milli>(t1 - t0).count();
    }
#endif
}

size_t FontResolverV2::ensureSystemFontsScanned() {
    {
        dong::SharedLock<dong::SharedMutex> read_lock(mutex_);
        if (system_scanned_) return records_.size();
    }
    dong::UniqueLock<dong::SharedMutex> write_lock(mutex_);
    ensureSystemScannedLocked();
    return records_.size();
}

size_t FontResolverV2::scanDirectory(std::string_view dir_path, bool is_custom) {
    if (dir_path.empty()) return 0;
    dong::UniqueLock<dong::SharedMutex> write_lock(mutex_);
    const auto t0 = std::chrono::steady_clock::now();
    const size_t added = scanDirectoryLocked(std::string(dir_path), is_custom);
    const auto t1 = std::chrono::steady_clock::now();
    last_scan_ms_ += std::chrono::duration<double, std::milli>(t1 - t0).count();
    return added;
}

size_t FontResolverV2::addCustomFontPath(std::string_view file_path) {
    if (file_path.empty()) return 0;
    dong::UniqueLock<dong::SharedMutex> write_lock(mutex_);
    return indexFileLocked(std::string(file_path), true);
}

bool FontResolverV2::ensureEmbeddedFallbackLocked() {
    if (embedded_fallback_registered_) {
        return true;
    }
    const uint8_t* data = getEmbeddedFallbackFontData();
    const size_t size = getEmbeddedFallbackFontSize();
    if (!data || size == 0u) return false;

    const std::string key(kEmbeddedFallbackFontPath);
    if (registry_.registerMemoryBlob(key, data, size) == 0u) {
        return false;
    }
    hb_blob_t* temp_blob = hb_blob_create(
        reinterpret_cast<const char*>(data),
        static_cast<unsigned int>(size),
        HB_MEMORY_MODE_READONLY,
        nullptr,
        nullptr);
    if (!temp_blob) return false;
    hb_blob_make_immutable(temp_blob);
    std::vector<FontRecord> parsed = parseFontBlobMetadata(temp_blob, key, false);
    hb_blob_destroy(temp_blob);
    if (parsed.empty()) return false;

    embedded_fallback_registered_ = true;
    indexed_files_.insert(key);
    for (auto& rec : parsed) {
        registerRecordLocked(std::move(rec));
    }
    memo_cache_.clear();
    return true;
}

bool FontResolverV2::registerEmbeddedFallback() {
    dong::UniqueLock<dong::SharedMutex> write_lock(mutex_);
    return ensureEmbeddedFallbackLocked();
}

size_t FontResolverV2::addCustomFontDirectory(std::string_view dir_path) {
    return scanDirectory(dir_path, true);
}

void FontResolverV2::clearMemoCache() {
    dong::UniqueLock<dong::SharedMutex> write_lock(mutex_);
    memo_cache_.clear();
}

// =============================================================================
// Matching & Resolution
// =============================================================================

bool FontResolverV2::matchNamedFamilyLocked(std::string_view lower_name,
                                            uint16_t weight,
                                            bool italic,
                                            size_t& out_idx) const {
    auto it = family_map_.find(std::string(lower_name));
    if (it == family_map_.end() || it->second.empty()) return false;

    bool found = false;
    MatchScore best_score;
    for (size_t idx : it->second) {
        const MatchScore s = scoreRecord(records_[idx], weight, italic);
        if (!found || s.betterThan(best_score)) {
            found = true;
            best_score = s;
            out_idx = idx;
        }
    }
    return found;
}

bool FontResolverV2::matchGenericFamilyLocked(std::string_view generic,
                                              uint16_t weight,
                                              bool italic,
                                              size_t& out_idx) const {
    if (records_.empty()) return false;

    auto matchByPreferredList = [&](const char* const* names, size_t n) -> bool {
        for (size_t i = 0; i < n; ++i) {
            if (matchNamedFamilyLocked(names[i], weight, italic, out_idx)) {
                return true;
            }
        }
        return false;
    };

    if (generic == "sans-serif") {
        static constexpr const char* kSans[] = {
            "inter", "liberation sans", "dejavu sans", "noto sans",
            "freesans", "arial", "helvetica", "segoe ui"
        };
        if (matchByPreferredList(kSans, std::size(kSans))) return true;
    } else if (generic == "serif") {
        static constexpr const char* kSerif[] = {
            "liberation serif", "dejavu serif", "freeserif",
            "noto serif", "times new roman", "georgia"
        };
        if (matchByPreferredList(kSerif, std::size(kSerif))) return true;
    } else if (generic == "monospace") {
        static constexpr const char* kMono[] = {
            "liberation mono", "dejavu sans mono", "freemono",
            "jetbrains mono", "consolas", "menlo", "courier new"
        };
        if (matchByPreferredList(kMono, std::size(kMono))) return true;
    } else if (generic == "emoji") {
        static constexpr const char* kEmoji[] = {
            "noto color emoji", "apple color emoji", "segoe ui emoji", "twemoji"
        };
        if (matchByPreferredList(kEmoji, std::size(kEmoji))) return true;
    }

    // Attribute-based fallback across all indexed records.
    bool found = false;
    MatchScore best_score;
    for (size_t i = 0; i < records_.size(); ++i) {
        const auto& r = records_[i];
        bool ok = false;
        if (generic == "emoji") {
            ok = r.is_color_emoji;
        } else if (generic == "monospace") {
            ok = r.is_monospace && !r.is_color_emoji;
        } else if (generic == "serif") {
            ok = r.is_serif && !r.is_color_emoji;
        } else {
            ok = !r.is_monospace && !r.is_serif && !r.is_color_emoji;
        }
        if (!ok) continue;
        const MatchScore s = scoreRecord(r, weight, italic);
        if (!found || s.betterThan(best_score)) {
            found = true;
            best_score = s;
            out_idx = i;
        }
    }

    // Final non-empty fallback for sans-serif if everything else was filtered out.
    if (!found && generic != "emoji") {
        for (size_t i = 0; i < records_.size(); ++i) {
            if (records_[i].is_color_emoji) continue;
            const MatchScore s = scoreRecord(records_[i], weight, italic);
            if (!found || s.betterThan(best_score)) {
                found = true;
                best_score = s;
                out_idx = i;
            }
        }
    }
    return found;
}

bool FontResolverV2::resolveFromIndexLocked(const std::vector<std::string>& families,
                                            uint16_t weight,
                                            bool italic,
                                            ResolvedFont& out) const {
    for (const auto& fam : families) {
        const std::string lower = toLowerAscii(fam);
        size_t idx = 0;
        if (matchNamedFamilyLocked(lower, weight, italic, idx)) {
            out = ResolvedFont{records_[idx].path, records_[idx].face_index};
            return true;
        }
        const std::string_view generic = canonicalGeneric(lower);
        if (!generic.empty() && matchGenericFamilyLocked(generic, weight, italic, idx)) {
            out = ResolvedFont{records_[idx].path, records_[idx].face_index};
            return true;
        }
    }

    size_t idx = 0;
    if (matchGenericFamilyLocked("sans-serif", weight, italic, idx)) {
        out = ResolvedFont{records_[idx].path, records_[idx].face_index};
        return true;
    }
    return false;
}

ResolvedFont FontResolverV2::resolve(std::string_view css_font_family_list,
                                     uint16_t weight,
                                     bool italic,
                                     bool auto_scan_system) {
    weight = clampWeight(weight);
    const std::string family_key(css_font_family_list);
    const MemoKey memo_key{family_key, weight, italic, 0u};

    // Fast path: shared lock memo lookup.
    {
        dong::SharedLock<dong::SharedMutex> read_lock(mutex_);
        if (auto it = memo_cache_.find(memo_key); it != memo_cache_.end()) {
            memo_hits_.fetch_add(1u, std::memory_order_relaxed);
            return it->second;
        }
    }

    // Slow path: exclusive lock.
    dong::UniqueLock<dong::SharedMutex> write_lock(mutex_);
    if (auto it = memo_cache_.find(memo_key); it != memo_cache_.end()) {
        memo_hits_.fetch_add(1u, std::memory_order_relaxed);
        return it->second;
    }
    memo_misses_.fetch_add(1u, std::memory_order_relaxed);

    if (auto_scan_system) {
        ensureSystemScannedLocked();
    }

    const std::vector<std::string> families = parseFamilyList(css_font_family_list);
    ResolvedFont resolved;
    if (!resolveFromIndexLocked(families, weight, italic, resolved)) {
        if (ensureEmbeddedFallbackLocked()) {
            resolveFromIndexLocked(families, weight, italic, resolved);
        }
    }

    if (memo_cache_.size() >= kMaxMemoEntries) {
        memo_cache_.clear();
    }
    memo_cache_.emplace(memo_key, resolved);
    return resolved;
}

bool FontResolverV2::faceCoversCodepoint(const FontRecord& rec, uint32_t codepoint) const {
    if (auto cached = registry_.findFace(rec.path, rec.face_index)) {
        uint32_t gid = 0;
        return FontFaceRegistry::getNominalGlyph(*cached, codepoint, gid) && gid != 0;
    }
#if defined(__wasm__)
    auto entry = registry_.getOrLoadFace(rec.path, rec.face_index);
    if (!entry) return false;
    uint32_t gid = 0;
    return FontFaceRegistry::getNominalGlyph(*entry, codepoint, gid) && gid != 0;
#else
    if (rec.path.rfind("mem://", 0) == 0) {
        auto entry = registry_.getOrLoadFace(rec.path, rec.face_index);
        if (!entry) return false;
        uint32_t gid = 0;
        return FontFaceRegistry::getNominalGlyph(*entry, codepoint, gid) && gid != 0;
    }
    // Lightweight transient cmap probe so non-matching fallback candidates never bloat face_cache_.
    hb_blob_t* blob = hb_blob_create_from_file_or_fail(rec.path.c_str());
    if (!blob) return false;
    hb_face_t* face = hb_face_create(blob, rec.face_index);
    hb_blob_destroy(blob);
    if (!face || face == hb_face_get_empty()) {
        if (face) hb_face_destroy(face);
        return false;
    }
    hb_font_t* font = hb_font_create(face);
    hb_codepoint_t gid = 0;
    const bool ok = font && hb_font_get_nominal_glyph(font, codepoint, &gid) && gid != 0;
    if (font) hb_font_destroy(font);
    hb_face_destroy(face);
    return ok;
#endif
}

ResolvedFont FontResolverV2::findFallbackForCodepoint(uint32_t codepoint,
                                                      std::string_view preferred_family_list,
                                                      uint16_t weight,
                                                      bool italic,
                                                      bool auto_scan_system) {
    weight = clampWeight(weight);
    const uint32_t bucket = classifyScriptBucket(codepoint);
    const MemoKey bucket_key{std::string(preferred_family_list), weight, italic, bucket};

    // 1. Copy memoized script-bucket hint under shared lock, then probe cmap outside lock.
    ResolvedFont hint;
    {
        dong::SharedLock<dong::SharedMutex> read_lock(mutex_);
        if (auto it = memo_cache_.find(bucket_key); it != memo_cache_.end() && it->second.valid()) {
            hint = it->second;
        }
    }
    if (hint.valid()) {
        auto entry = registry_.getOrLoadFace(hint.path, hint.face_index);
        uint32_t gid = 0;
        if (entry && FontFaceRegistry::getNominalGlyph(*entry, codepoint, gid) && gid != 0) {
            memo_hits_.fetch_add(1u, std::memory_order_relaxed);
            return hint;
        }
    }

    // 2. Snapshot candidate order under lock, then probe cmap outside write lock.
    std::vector<FontRecord> candidates;
    {
        dong::UniqueLock<dong::SharedMutex> write_lock(mutex_);
        memo_misses_.fetch_add(1u, std::memory_order_relaxed);
        if (auto_scan_system) {
            ensureSystemScannedLocked();
        }

        const std::vector<std::string> families = parseFamilyList(preferred_family_list);
        std::vector<uint8_t> seen(records_.size(), 0);

        auto pushIdx = [&](size_t idx) {
            if (idx < records_.size() && !seen[idx]) {
                seen[idx] = 1;
                candidates.push_back(records_[idx]);
            }
        };

        // Preferred chain in declared order (each sorted by CSS Fonts 4 score).
        for (const auto& fam : families) {
            const std::string lower = toLowerAscii(fam);
            auto it = family_map_.find(lower);
            if (it != family_map_.end()) {
                std::vector<size_t> idxs = it->second;
                std::sort(idxs.begin(), idxs.end(), [&](size_t a, size_t b) {
                    return scoreRecord(records_[a], weight, italic)
                        .betterThan(scoreRecord(records_[b], weight, italic));
                });
                for (size_t idx : idxs) pushIdx(idx);
            } else {
                const std::string_view generic = canonicalGeneric(lower);
                size_t idx = 0;
                if (!generic.empty() && matchGenericFamilyLocked(generic, weight, italic, idx)) {
                    pushIdx(idx);
                }
            }
        }

        // Script-aware priority pass (emoji/CJK fonts ahead of random Latin fonts).
        std::vector<size_t> remaining;
        remaining.reserve(records_.size());
        for (size_t i = 0; i < records_.size(); ++i) {
            if (!seen[i]) remaining.push_back(i);
        }

        const bool want_emoji = isEmojiLikely(codepoint);
        const bool want_cjk = isCjkLikely(codepoint);
        std::sort(remaining.begin(), remaining.end(), [&](size_t a, size_t b) {
            const auto& ra = records_[a];
            const auto& rb = records_[b];
            auto scriptRank = [&](const FontRecord& r) noexcept -> int {
                if (want_emoji) return r.is_color_emoji ? 0 : 1;
                if (want_cjk) {
                    auto matchName = [&](std::string_view needle) noexcept -> bool {
                        return containsAsciiCI(r.family, needle) ||
                               containsAsciiCI(r.typographic_family, needle) ||
                               containsAsciiCI(r.full_name, needle);
                    };
                    if (matchName("microsoft yahei") ||
                        matchName("pingfang sc") ||
                        matchName("noto sans cjk sc") ||
                        matchName("source han sans sc")) {
                        return 0;
                    }
                    if (matchName("dengxian") ||
                        matchName("simhei") ||
                        matchName("simsun") ||
                        matchName("heiti sc") ||
                        matchName("hiragino sans") ||
                        matchName("noto sans cjk") ||
                        matchName("source han") ||
                        matchName("wenquanyi") ||
                        matchName("cjk") ||
                        matchName("meiryo") ||
                        matchName("yu gothic") ||
                        matchName("ipa")) {
                        return 1;
                    }
                    return r.is_color_emoji ? 3 : 2;
                }
                return r.is_color_emoji ? 2 : 0;
            };
            const int sa = scriptRank(ra);
            const int sb = scriptRank(rb);
            if (sa != sb) return sa < sb;
            return scoreRecord(ra, weight, italic).betterThan(scoreRecord(rb, weight, italic));
        });
        for (size_t idx : remaining) pushIdx(idx);
    }

    ResolvedFont found;
    for (const auto& rec : candidates) {
        if (!rec.hasCmapPage(codepoint)) {
            cmap_skipped_.fetch_add(1u, std::memory_order_relaxed);
            continue;
        }
        cmap_probed_.fetch_add(1u, std::memory_order_relaxed);
        if (faceCoversCodepoint(rec, codepoint)) {
            found = ResolvedFont{rec.path, rec.face_index};
            break;
        }
    }

    if (!found.valid()) {
        // Automatic in-memory fallback when no system/custom font covers this codepoint.
        FontRecord fb_rec;
        bool try_fb = false;
        {
            dong::UniqueLock<dong::SharedMutex> write_lock(mutex_);
            if (ensureEmbeddedFallbackLocked()) {
                const std::string key(kEmbeddedFallbackFontPath);
                for (const auto& r : records_) {
                    if (r.path == key) {
                        fb_rec = r;
                        try_fb = true;
                        break;
                    }
                }
            }
        }
        if (try_fb && fb_rec.hasCmapPage(codepoint) && faceCoversCodepoint(fb_rec, codepoint)) {
            found = ResolvedFont{fb_rec.path, fb_rec.face_index};
        }
    }

    if (found.valid()) {
        dong::UniqueLock<dong::SharedMutex> write_lock(mutex_);
        if (memo_cache_.size() >= kMaxMemoEntries) {
            memo_cache_.clear();
        }
        memo_cache_[bucket_key] = found;
    }

    return found;
}

std::vector<FontRecord> FontResolverV2::getIndexedFonts() const {
    dong::SharedLock<dong::SharedMutex> read_lock(mutex_);
    return records_;
}

FontResolverStats FontResolverV2::getStats() const {
    dong::SharedLock<dong::SharedMutex> read_lock(mutex_);
    FontResolverStats st;
    st.indexed_faces = records_.size();
    st.indexed_files = indexed_files_.size();
    st.memo_entries = memo_cache_.size();
    st.memo_hits = memo_hits_.load(std::memory_order_relaxed);
    st.memo_misses = memo_misses_.load(std::memory_order_relaxed);
    st.cmap_skipped = cmap_skipped_.load(std::memory_order_relaxed);
    st.cmap_probed = cmap_probed_.load(std::memory_order_relaxed);
    st.last_scan_ms = last_scan_ms_;
    for (const auto& r : records_) {
        if (r.is_custom) ++st.custom_faces;
    }
    return st;
}

} // namespace dong::render
