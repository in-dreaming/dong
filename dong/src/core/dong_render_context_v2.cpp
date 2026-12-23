#include "dong_render_context_v2.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <new>

namespace dong::core {

namespace {

inline bool isSpace(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

inline char asciiLower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

inline std::string_view trimView(std::string_view sv) noexcept {
    while (!sv.empty() && isSpace(sv.front())) sv.remove_prefix(1);
    while (!sv.empty() && isSpace(sv.back())) sv.remove_suffix(1);
    return sv;
}

inline bool eqCI(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (asciiLower(a[i]) != asciiLower(b[i])) return false;
    }
    return true;
}

inline uint16_t mapFontWeight(uint8_t w) noexcept {
    switch (w) {
        case DONG_FONT_WEIGHT_100: return 100;
        case DONG_FONT_WEIGHT_200: return 200;
        case DONG_FONT_WEIGHT_300:
        case DONG_FONT_WEIGHT_LIGHTER: return 300;
        case DONG_FONT_WEIGHT_400:
        case DONG_FONT_WEIGHT_NORMAL: return 400;
        case DONG_FONT_WEIGHT_500: return 500;
        case DONG_FONT_WEIGHT_600: return 600;
        case DONG_FONT_WEIGHT_700:
        case DONG_FONT_WEIGHT_BOLD:
        case DONG_FONT_WEIGHT_BOLDER: return 700;
        case DONG_FONT_WEIGHT_800: return 800;
        case DONG_FONT_WEIGHT_900: return 900;
        default: return 400;
    }
}

inline render::WhiteSpaceMode mapWhiteSpace(uint8_t ws) noexcept {
    switch (ws) {
        case DONG_WHITE_SPACE_NOWRAP: return render::WhiteSpaceMode::Nowrap;
        case DONG_WHITE_SPACE_PRE: return render::WhiteSpaceMode::Pre;
        case DONG_WHITE_SPACE_PRE_WRAP: return render::WhiteSpaceMode::PreWrap;
        case DONG_WHITE_SPACE_PRE_LINE: return render::WhiteSpaceMode::PreLine;
        case DONG_WHITE_SPACE_BREAK_SPACES: return render::WhiteSpaceMode::BreakSpaces;
        default: return render::WhiteSpaceMode::Normal;
    }
}

inline render::WordBreakMode mapWordBreak(uint8_t wb) noexcept {
    switch (wb) {
        case DONG_WORD_BREAK_BREAK_ALL: return render::WordBreakMode::BreakAll;
        case DONG_WORD_BREAK_KEEP_ALL: return render::WordBreakMode::KeepAll;
        default: return render::WordBreakMode::Normal;
    }
}

inline render::TextAlignMode mapTextAlign(uint8_t ta) noexcept {
    switch (ta) {
        case DONG_TEXT_ALIGN_CENTER: return render::TextAlignMode::Center;
        case DONG_TEXT_ALIGN_RIGHT:
        case DONG_TEXT_ALIGN_END: return render::TextAlignMode::Right;
        case DONG_TEXT_ALIGN_JUSTIFY: return render::TextAlignMode::Justify;
        default: return render::TextAlignMode::Left;
    }
}

inline render::TextOverflowMode mapTextOverflow(uint8_t to) noexcept {
    return (to == DONG_TEXT_OVERFLOW_ELLIPSIS) ? render::TextOverflowMode::Ellipsis
                                               : render::TextOverflowMode::Clip;
}

inline render::TextTransformMode mapTextTransform(uint8_t tt) noexcept {
    switch (tt) {
        case DONG_TEXT_TRANSFORM_UPPERCASE:  return render::TextTransformMode::Uppercase;
        case DONG_TEXT_TRANSFORM_LOWERCASE:  return render::TextTransformMode::Lowercase;
        case DONG_TEXT_TRANSFORM_CAPITALIZE: return render::TextTransformMode::Capitalize;
        default:                             return render::TextTransformMode::None;
    }
}

inline render::OverflowWrapMode mapOverflowWrap(uint8_t ow) noexcept {
    switch (ow) {
        case DONG_OVERFLOW_WRAP_BREAK_WORD: return render::OverflowWrapMode::BreakWord;
        case DONG_OVERFLOW_WRAP_ANYWHERE:   return render::OverflowWrapMode::Anywhere;
        default:                            return render::OverflowWrapMode::Normal;
    }
}

inline render::VerticalAlignMode mapVerticalAlign(uint8_t va) noexcept {
    switch (va) {
        case DONG_VERTICAL_ALIGN_TOP:
        case DONG_VERTICAL_ALIGN_TEXT_TOP:    return render::VerticalAlignMode::Top;
        case DONG_VERTICAL_ALIGN_MIDDLE:      return render::VerticalAlignMode::Middle;
        case DONG_VERTICAL_ALIGN_BOTTOM:
        case DONG_VERTICAL_ALIGN_TEXT_BOTTOM: return render::VerticalAlignMode::Bottom;
        case DONG_VERTICAL_ALIGN_SUB:         return render::VerticalAlignMode::Sub;
        case DONG_VERTICAL_ALIGN_SUPER:       return render::VerticalAlignMode::Super;
        default:                              return render::VerticalAlignMode::Baseline;
    }
}

bool parseBgSizeTokens(std::string_view sz, float box_w, float box_h,
                       float nat_w, float nat_h, float& out_w, float& out_h) noexcept {
    sz = trimView(sz);
    if (sz.empty() || eqCI(sz, "auto")) {
        out_w = nat_w;
        out_h = nat_h;
        return true;
    }
    if (eqCI(sz, "cover") || eqCI(sz, "contain")) return false;
    auto parseOne = [](std::string_view tok, float basis, bool& is_auto, float& out_px) -> bool {
        tok = trimView(tok);
        if (tok.empty() || eqCI(tok, "auto")) {
            is_auto = true;
            out_px = 0.0f;
            return true;
        }
        is_auto = false;
        dom::CompactLength cl{};
        if (!dom::parseCompactLength(tok, &cl)) return false;
        if (cl.isPercent()) {
            out_px = std::max(1.0f, cl.value() * 0.01f * basis);
            return true;
        }
        if (cl.isPx() || cl.unit() == dom::LengthUnit::Unitless) {
            out_px = std::max(1.0f, cl.value());
            return true;
        }
        return false;
    };
    size_t sp = 0;
    while (sp < sz.size() && !isSpace(sz[sp])) ++sp;
    const std::string_view t0 = sz.substr(0, sp);
    const std::string_view t1 = (sp < sz.size()) ? trimView(sz.substr(sp)) : std::string_view("auto");
    bool a0 = false, a1 = false;
    float w = 0.0f, h = 0.0f;
    if (!parseOne(t0, box_w, a0, w) || !parseOne(t1, box_h, a1, h)) return false;
    const float aspect = (nat_w > 0.0f && nat_h > 0.0f) ? (nat_w / nat_h) : 1.0f;
    if (a0 && a1) {
        out_w = nat_w;
        out_h = nat_h;
    } else if (!a0 && a1) {
        out_w = w;
        out_h = std::max(1.0f, w / aspect);
    } else if (a0 && !a1) {
        out_h = h;
        out_w = std::max(1.0f, h * aspect);
    } else {
        out_w = w;
        out_h = h;
    }
    return true;
}

std::string formatListMarkerText(uint8_t list_style_type, int idx) {
    if (idx < 1) idx = 1;
    switch (list_style_type) {
        case DONG_LIST_STYLE_DECIMAL:
            return std::to_string(idx) + ".";
        case DONG_LIST_STYLE_LOWER_ALPHA:
        case DONG_LIST_STYLE_UPPER_ALPHA: {
            const char base = (list_style_type == DONG_LIST_STYLE_UPPER_ALPHA) ? 'A' : 'a';
            std::string s;
            int n = idx;
            while (n > 0) {
                --n;
                s.push_back(static_cast<char>(base + (n % 26)));
                n /= 26;
            }
            std::reverse(s.begin(), s.end());
            s.push_back('.');
            return s;
        }
        case DONG_LIST_STYLE_LOWER_ROMAN:
        case DONG_LIST_STYLE_UPPER_ROMAN: {
            static constexpr int kVals[] = {1000, 900, 500, 400, 100, 90, 50, 40, 10, 9, 5, 4, 1};
            static constexpr const char* kUp[] = {"M","CM","D","CD","C","XC","L","XL","X","IX","V","IV","I"};
            static constexpr const char* kLo[] = {"m","cm","d","cd","c","xc","l","xl","x","ix","v","iv","i"};
            const auto* tbl = (list_style_type == DONG_LIST_STYLE_UPPER_ROMAN) ? kUp : kLo;
            std::string s;
            int n = std::min(idx, 3999);
            for (int i = 0; i < 13 && n > 0; ++i) {
                while (n >= kVals[i]) { s.append(tbl[i]); n -= kVals[i]; }
            }
            s.push_back('.');
            return s;
        }
        default:
            return {};
    }
}

inline uint32_t premultiplyStyleColor(dom::StyleColor c) noexcept {
    const uint32_t r = c.r();
    const uint32_t g = c.g();
    const uint32_t b = c.b();
    const uint32_t a = c.a();
    const uint32_t pr = (r * a + 127u) / 255u;
    const uint32_t pg = (g * a + 127u) / 255u;
    const uint32_t pb = (b * a + 127u) / 255u;
    return (pr << 24u) | (pg << 16u) | (pb << 8u) | a;
}

inline void unpackPremulRgba8(uint32_t rgba8, float out[4]) noexcept {
    out[0] = static_cast<float>((rgba8 >> 24u) & 0xFFu) / 255.0f;
    out[1] = static_cast<float>((rgba8 >> 16u) & 0xFFu) / 255.0f;
    out[2] = static_cast<float>((rgba8 >> 8u) & 0xFFu) / 255.0f;
    out[3] = static_cast<float>(rgba8 & 0xFFu) / 255.0f;
}

// Strip optional `url(...)` wrapper, quotes, `file://`, and `?query`/`#hash`.
std::string_view extractImageUrlPath(std::string_view raw) noexcept {
    raw = trimView(raw);
    if (raw.size() >= 5 && eqCI(raw.substr(0, 4), "url(") && raw.back() == ')') {
        raw = trimView(raw.substr(4, raw.size() - 5));
    }
    if (raw.size() >= 2 &&
        ((raw.front() == '"' && raw.back() == '"') ||
         (raw.front() == '\'' && raw.back() == '\''))) {
        raw = raw.substr(1, raw.size() - 2);
    }
    raw = trimView(raw);
    if (raw.size() >= 7 && eqCI(raw.substr(0, 7), "file://")) {
        raw.remove_prefix(7);
    }
    if (const size_t q = raw.find_first_of("?#"); q != std::string_view::npos) {
        raw = raw.substr(0, q);
    }
    return raw;
}

bool readLocalBinaryFile(const std::filesystem::path& p, std::vector<uint8_t>& out) {
    out.clear();
    std::ifstream ifs(p, std::ios::binary | std::ios::ate);
    if (!ifs) return false;
    const auto sz = ifs.tellg();
    if (sz <= 0 || sz > 64 * 1024 * 1024) return false;
    out.resize(static_cast<size_t>(sz));
    ifs.seekg(0, std::ios::beg);
    return static_cast<bool>(ifs.read(reinterpret_cast<char*>(out.data()), sz));
}

#if defined(DONG_ENABLE_VULKAN)

// Un-premultiply RGBA8 in-place so saved BMP/PNG files contain standard straight-alpha colors.
void unpremultiplyRgba8(std::vector<uint8_t>& rgba) noexcept {
    for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
        const uint32_t a = rgba[i + 3];
        if (a == 0u) {
            rgba[i + 0] = rgba[i + 1] = rgba[i + 2] = 0u;
        } else if (a < 255u) {
            const uint32_t half = a / 2u;
            rgba[i + 0] = static_cast<uint8_t>(std::min<uint32_t>(255u, (rgba[i + 0] * 255u + half) / a));
            rgba[i + 1] = static_cast<uint8_t>(std::min<uint32_t>(255u, (rgba[i + 1] * 255u + half) / a));
            rgba[i + 2] = static_cast<uint8_t>(std::min<uint32_t>(255u, (rgba[i + 2] * 255u + half) / a));
        }
    }
}

bool writeBmp32TopDown(const char* path, uint32_t w, uint32_t h, const uint8_t* straight_rgba) {
    if (!path || !straight_rgba || w == 0 || h == 0) return false;
    const uint32_t row_bytes = w * 4u;
    const uint64_t pixel_bytes_64 = static_cast<uint64_t>(row_bytes) * h;
    if (pixel_bytes_64 > 0x7FFFFFFFu) return false;
    const uint32_t pixel_bytes = static_cast<uint32_t>(pixel_bytes_64);
    const uint32_t file_size = 54u + pixel_bytes;

    uint8_t hdr[54]{};
    hdr[0] = 'B';
    hdr[1] = 'M';
    auto put16 = [&](size_t off, uint16_t v) {
        hdr[off + 0] = static_cast<uint8_t>(v & 0xFFu);
        hdr[off + 1] = static_cast<uint8_t>((v >> 8u) & 0xFFu);
    };
    auto put32 = [&](size_t off, uint32_t v) {
        hdr[off + 0] = static_cast<uint8_t>(v & 0xFFu);
        hdr[off + 1] = static_cast<uint8_t>((v >> 8u) & 0xFFu);
        hdr[off + 2] = static_cast<uint8_t>((v >> 16u) & 0xFFu);
        hdr[off + 3] = static_cast<uint8_t>((v >> 24u) & 0xFFu);
    };
    put32(2, file_size);
    put32(10, 54u);
    put32(14, 40u);
    put32(18, w);
    put32(22, static_cast<uint32_t>(-static_cast<int32_t>(h))); // Top-down BMP
    put16(26, 1u);
    put16(28, 32u);
    put32(34, pixel_bytes);

    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;
    ofs.write(reinterpret_cast<const char*>(hdr), sizeof(hdr));

    std::vector<uint8_t> row_bgra(row_bytes);
    for (uint32_t y = 0; y < h; ++y) {
        const uint8_t* src = straight_rgba + static_cast<size_t>(y) * row_bytes;
        for (uint32_t x = 0; x < w; ++x) {
            row_bgra[x * 4 + 0] = src[x * 4 + 2];
            row_bgra[x * 4 + 1] = src[x * 4 + 1];
            row_bgra[x * 4 + 2] = src[x * 4 + 0];
            row_bgra[x * 4 + 3] = src[x * 4 + 3];
        }
        ofs.write(reinterpret_cast<const char*>(row_bgra.data()), static_cast<std::streamsize>(row_bytes));
    }
    return ofs.good();
}

// Minimal, zero-dependency RFC-2083 + RFC-1950/1951 RGBA8 PNG writer (stored DEFLATE blocks).
uint32_t crc32Update(uint32_t crc, const uint8_t* data, size_t len) noexcept {
    static uint32_t table[256];
    static bool initialized = false;
    if (!initialized) {
        for (uint32_t i = 0; i < 256u; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1u) ? (0xEDB88320u ^ (c >> 1u)) : (c >> 1u);
            }
            table[i] = c;
        }
        initialized = true;
    }
    uint32_t c = crc;
    for (size_t i = 0; i < len; ++i) {
        c = table[(c ^ data[i]) & 0xFFu] ^ (c >> 8u);
    }
    return c;
}

bool writePngRgba8(const char* path, uint32_t w, uint32_t h, const uint8_t* straight_rgba) {
    if (!path || !straight_rgba || w == 0 || h == 0) return false;
    const size_t row_bytes = static_cast<size_t>(w) * 4u;
    const size_t raw_row = 1u + row_bytes;
    const size_t raw_total = raw_row * static_cast<size_t>(h);

    // Build filtered scanlines (filter type 0 = None) + compute Adler-32.
    std::vector<uint8_t> raw(raw_total);
    uint32_t s1 = 1u;
    uint32_t s2 = 0u;
    constexpr uint32_t kAdlerMod = 65521u;
    for (uint32_t y = 0; y < h; ++y) {
        uint8_t* dst = raw.data() + static_cast<size_t>(y) * raw_row;
        dst[0] = 0u;
        std::memcpy(dst + 1, straight_rgba + static_cast<size_t>(y) * row_bytes, row_bytes);
        for (size_t i = 0; i < raw_row; ++i) {
            s1 += dst[i];
            if (s1 >= kAdlerMod) s1 -= kAdlerMod;
            s2 += s1;
            if (s2 >= kAdlerMod) s2 -= kAdlerMod;
        }
    }
    const uint32_t adler32 = (s2 << 16u) | s1;

    // Wrap raw scanlines in RFC-1950 zlib stream with RFC-1951 stored blocks (max 65535 B/block).
    const size_t max_blk = 65535u;
    const size_t num_blks = (raw_total + max_blk - 1u) / max_blk;
    std::vector<uint8_t> zlib;
    zlib.reserve(2u + raw_total + num_blks * 5u + 4u);
    zlib.push_back(0x78u); // CMF: deflate, 32K window
    zlib.push_back(0x01u); // FLG: no dict, check bits ((0x78*256+0x01) % 31 == 0)

    size_t offset = 0;
    while (offset < raw_total) {
        const size_t chunk = std::min(max_blk, raw_total - offset);
        const bool is_last = (offset + chunk == raw_total);
        const uint16_t len16 = static_cast<uint16_t>(chunk);
        const uint16_t nlen16 = static_cast<uint16_t>(~len16);
        zlib.push_back(is_last ? 0x01u : 0x00u);
        zlib.push_back(static_cast<uint8_t>(len16 & 0xFFu));
        zlib.push_back(static_cast<uint8_t>((len16 >> 8u) & 0xFFu));
        zlib.push_back(static_cast<uint8_t>(nlen16 & 0xFFu));
        zlib.push_back(static_cast<uint8_t>((nlen16 >> 8u) & 0xFFu));
        zlib.insert(zlib.end(), raw.data() + offset, raw.data() + offset + chunk);
        offset += chunk;
    }
    zlib.push_back(static_cast<uint8_t>((adler32 >> 24u) & 0xFFu));
    zlib.push_back(static_cast<uint8_t>((adler32 >> 16u) & 0xFFu));
    zlib.push_back(static_cast<uint8_t>((adler32 >> 8u) & 0xFFu));
    zlib.push_back(static_cast<uint8_t>(adler32 & 0xFFu));

    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;

    static constexpr uint8_t kSig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    ofs.write(reinterpret_cast<const char*>(kSig), 8);

    auto writeBe32 = [&](uint32_t v) {
        const uint8_t b[4] = {
            static_cast<uint8_t>((v >> 24u) & 0xFFu),
            static_cast<uint8_t>((v >> 16u) & 0xFFu),
            static_cast<uint8_t>((v >> 8u) & 0xFFu),
            static_cast<uint8_t>(v & 0xFFu),
        };
        ofs.write(reinterpret_cast<const char*>(b), 4);
    };

    auto writeChunk = [&](const char tag[4], const uint8_t* payload, size_t len) {
        writeBe32(static_cast<uint32_t>(len));
        ofs.write(tag, 4);
        if (len > 0 && payload) {
            ofs.write(reinterpret_cast<const char*>(payload), static_cast<std::streamsize>(len));
        }
        uint32_t crc = 0xFFFFFFFFu;
        crc = crc32Update(crc, reinterpret_cast<const uint8_t*>(tag), 4);
        if (len > 0 && payload) crc = crc32Update(crc, payload, len);
        crc ^= 0xFFFFFFFFu;
        writeBe32(crc);
    };

    uint8_t ihdr[13]{};
    ihdr[0] = static_cast<uint8_t>((w >> 24u) & 0xFFu);
    ihdr[1] = static_cast<uint8_t>((w >> 16u) & 0xFFu);
    ihdr[2] = static_cast<uint8_t>((w >> 8u) & 0xFFu);
    ihdr[3] = static_cast<uint8_t>(w & 0xFFu);
    ihdr[4] = static_cast<uint8_t>((h >> 24u) & 0xFFu);
    ihdr[5] = static_cast<uint8_t>((h >> 16u) & 0xFFu);
    ihdr[6] = static_cast<uint8_t>((h >> 8u) & 0xFFu);
    ihdr[7] = static_cast<uint8_t>(h & 0xFFu);
    ihdr[8] = 8u; // bit depth
    ihdr[9] = 6u; // color type: RGBA
    ihdr[10] = 0u;
    ihdr[11] = 0u;
    ihdr[12] = 0u;

    writeChunk("IHDR", ihdr, sizeof(ihdr));
    writeChunk("IDAT", zlib.data(), zlib.size());
    writeChunk("IEND", nullptr, 0);
    return ofs.good();
}

#endif // DONG_ENABLE_VULKAN

} // namespace

size_t DongRenderContextV2Impl::FontKeyHash::operator()(const FontKey& k) const noexcept {
    size_t h = std::hash<std::string>{}(k.family);
    h ^= static_cast<size_t>(k.weight) * 2654435761u + (k.italic ? 0x9E3779B9u : 0u);
    return h;
}

DongRenderContextV2Impl::DongRenderContextV2Impl()
    : font_resolver_(slug_text_.registry()) {}

DongRenderContextV2Impl::~DongRenderContextV2Impl() {
    shutdown();
}

void DongRenderContextV2Impl::initFonts() {
    font_resolver_.ensureSystemFontsScanned();

    // Primary default sans-serif face
    const render::ResolvedFont sans = font_resolver_.resolve("sans-serif", 400, false);
    if (sans.valid()) {
        default_font_handle_ = slug_text_.registerFontFile(sans.path, sans.face_index);
    }
    if (default_font_handle_ == render::kInvalidFontHandle) {
        const auto indexed = font_resolver_.getIndexedFonts();
        for (const auto& rec : indexed) {
            if (!rec.is_color_emoji) {
                default_font_handle_ = slug_text_.registerFontFile(rec.path, rec.face_index);
                if (default_font_handle_ != render::kInvalidFontHandle) break;
            }
        }
    }

    // Register CJK and color emoji system fallback faces once for all views.
    const render::ResolvedFont cjk =
        font_resolver_.findFallbackForCodepoint(0x4E2Du, "sans-serif", 400, false);
    if (cjk.valid()) {
        const render::FontHandle fh = slug_text_.registerFontFile(cjk.path, cjk.face_index);
        if (fh != render::kInvalidFontHandle && fh != default_font_handle_) {
            slug_text_.addFallbackFont(fh);
        }
    }
    const render::ResolvedFont emoji =
        font_resolver_.findFallbackForCodepoint(0x1F600u, "emoji", 400, false);
    if (emoji.valid()) {
        const render::FontHandle fh = slug_text_.registerFontFile(emoji.path, emoji.face_index);
        if (fh != render::kInvalidFontHandle && fh != default_font_handle_) {
            slug_text_.addFallbackFont(fh);
        }
    }
    // Also register a second generic sans-serif/symbol fallback if available.
    const render::ResolvedFont sym =
        font_resolver_.findFallbackForCodepoint(0x2192u, "sans-serif", 400, false);
    if (sym.valid()) {
        const render::FontHandle fh = slug_text_.registerFontFile(sym.path, sym.face_index);
        if (fh != render::kInvalidFontHandle && fh != default_font_handle_) {
            slug_text_.addFallbackFont(fh);
        }
    }

    // Wire on-demand missing-codepoint fallback so any Unicode script (SC/TC/JP/KR/Arabic/Cyrillic/Symbols/Emoji)
    // dynamically resolves and registers a covering face instead of rendering .notdef tofu squares.
    slug_text_.setMissingCodepointResolver(
        [](void* ud, uint32_t cp, render::FontHandle /*primary*/, bool prefer_color) -> render::FontHandle {
            auto* self = static_cast<DongRenderContextV2Impl*>(ud);
            if (!self) return render::kInvalidFontHandle;
            const char* pref = prefer_color ? "emoji" : "sans-serif";
            const render::ResolvedFont rf = self->font_resolver_.findFallbackForCodepoint(cp, pref, 400, false);
            if (!rf.valid()) return render::kInvalidFontHandle;
            const render::FontHandle fh = self->slug_text_.registerFontFile(rf.path, rf.face_index);
            if (fh != render::kInvalidFontHandle) {
                self->slug_text_.addFallbackFont(fh);
            }
            return fh;
        },
        this);
}

render::FontHandle DongRenderContextV2Impl::resolveFontHandle(const dom::ComputedStyleCore& style,
                                                              const dom::AtomTable& atoms) {
    const uint16_t weight = mapFontWeight(style.font_weight);
    const bool italic = (style.font_style == DONG_FONT_STYLE_ITALIC ||
                         style.font_style == DONG_FONT_STYLE_OBLIQUE);
    std::string_view fam = "sans-serif";
    if (style.font_family_atom != DONG_ATOM_INVALID) {
        const std::string_view resolved_fam = atoms.resolve(style.font_family_atom);
        if (!resolved_fam.empty()) fam = resolved_fam;
    }

    FontKey key{std::string(fam), weight, italic};
    if (auto it = font_handle_cache_.find(key); it != font_handle_cache_.end()) {
        return it->second;
    }

    auto isColorOnlyEmoji = [&](render::FontHandle h) -> bool {
        const auto face = slug_text_.resolveFace(h);
        return face && (face->metrics().has_color_png || face->metrics().has_color_layers);
    };

    render::FontHandle fh = default_font_handle_;
    const render::ResolvedFont rf = font_resolver_.resolve(fam, weight, italic);
    if (rf.valid()) {
        const render::FontHandle loaded = slug_text_.registerFontFile(rf.path, rf.face_index);
        if (loaded != render::kInvalidFontHandle) {
            if (!isColorOnlyEmoji(loaded)) {
                fh = loaded;
            } else {
                // Keep the explicit emoji font in the fallback chain, but pick the first
                // non-emoji family from the CSS font-family list as the primary text face
                // so ASCII digits/spaces (keycap base chars in NotoColorEmoji) stay crisp.
                slug_text_.addFallbackFont(loaded);
                size_t pos = 0;
                while (pos < fam.size()) {
                    const size_t comma = fam.find(',', pos);
                    std::string_view tok = (comma == std::string_view::npos)
                                               ? fam.substr(pos)
                                               : fam.substr(pos, comma - pos);
                    pos = (comma == std::string_view::npos) ? fam.size() : comma + 1;
                    while (!tok.empty() && (tok.front() == ' ' || tok.front() == '\t')) tok.remove_prefix(1);
                    while (!tok.empty() && (tok.back() == ' ' || tok.back() == '\t')) tok.remove_suffix(1);
                    if (tok.empty()) continue;
                    const render::ResolvedFont cand = font_resolver_.resolve(tok, weight, italic);
                    if (!cand.valid()) continue;
                    const render::FontHandle ch = slug_text_.registerFontFile(cand.path, cand.face_index);
                    if (ch != render::kInvalidFontHandle && !isColorOnlyEmoji(ch)) {
                        fh = ch;
                        break;
                    }
                }
            }
        }
    }
    font_handle_cache_.emplace(std::move(key), fh);
    return fh;
}

bool DongRenderContextV2Impl::initVulkan(const DongRenderCtxVulkanConfigV2* config) {
#if defined(DONG_ENABLE_VULKAN)
    if (initialized_) return true;

    vk_ops_ = std::make_unique<gpu_backend::v2::VulkanOpsV2>();
    gpu_backend::v2::VulkanOpsV2Config vk_cfg{};
    vk_cfg.prefer_software_device = config ? (config->prefer_software_device != 0) : false;
    vk_cfg.enable_surface_extensions = config ? (config->enable_surface != 0) : false;
    vk_cfg.max_descriptor_sets_per_pool = 512u;

    if (!vk_ops_->init(vk_cfg)) {
        vk_ops_.reset();
        return false;
    }

    ops_ = vk_ops_->ops();
    gpu_backend::v2::GpuDriverV2Config drv_cfg{};
    drv_cfg.shader_target = gpu_backend::embedded_shaders::ShaderTarget::Spirv;
    drv_cfg.color_format = gpu_backend::v2::DongGpuTextureFormatV2::RGBA8_UNORM;
    if (!driver_.init(ops_, drv_cfg)) {
        vk_ops_->shutdown();
        vk_ops_.reset();
        return false;
    }
    driver_.setTextureResolver(&DongRenderContextV2Impl::resolveTextureCb, this);
    driver_.setVideoPlanesResolver(&DongRenderContextV2Impl::resolveVideoPlanesCb, this);

    initFonts();
    initialized_ = true;
    return true;
#else
    (void)config;
    return false;
#endif
}

void DongRenderContextV2Impl::shutdown() {
    if (!initialized_) return;

    // Destroy per-view GPU video plane textures before clearing view_states_.
    for (auto& [vptr, vstate] : view_states_) {
        (void)vptr;
        for (auto& [slot, vge] : vstate.video_gpu_by_slot) {
            (void)slot;
            destroyVideoGpuEntry(vge);
        }
        vstate.video_gpu_by_slot.clear();
    }
    video_id_to_planes_.clear();

    // Never dereference DongView* keys on teardown (views may already be destroyed).
    view_states_.clear();
    pending_standalone_uploads_.clear();

    if (ops_.destroy_texture) {
        if (emoji_atlas_tex_ != gpu_backend::v2::kInvalidGpuHandleV2) {
            ops_.destroy_texture(ops_.user_data, emoji_atlas_tex_);
            emoji_atlas_tex_ = gpu_backend::v2::kInvalidGpuHandleV2;
        }
        if (image_atlas_tex_ != gpu_backend::v2::kInvalidGpuHandleV2) {
            ops_.destroy_texture(ops_.user_data, image_atlas_tex_);
            image_atlas_tex_ = gpu_backend::v2::kInvalidGpuHandleV2;
        }
        for (auto& [k, entry] : standalone_by_img_) {
            (void)k;
            if (entry.gpu_handle != gpu_backend::v2::kInvalidGpuHandleV2) {
                ops_.destroy_texture(ops_.user_data, entry.gpu_handle);
            }
        }
    }
    standalone_by_img_.clear();
    res_id_to_gpu_tex_.clear();
    missing_image_cache_.clear();

#if defined(DONG_ENABLE_VULKAN)
    if (vk_ops_) {
        for (const auto& [rt, info] : targets_) {
            (void)info;
            if (rt != DONG_INVALID_RENDER_TARGET_V2) {
                vk_ops_->destroyOffscreenTarget(rt);
            }
        }
    }
#endif
    targets_.clear();

    driver_.shutdown();
    emoji_atlas_.release();
    image_atlas_.release();
    font_handle_cache_.clear();
    default_font_handle_ = render::kInvalidFontHandle;

#if defined(DONG_ENABLE_VULKAN)
    if (vk_ops_) {
        vk_ops_->shutdown();
        vk_ops_.reset();
    }
#endif
    ops_ = {};
    initialized_ = false;
}

const char* DongRenderContextV2Impl::deviceName() const noexcept {
#if defined(DONG_ENABLE_VULKAN)
    if (vk_ops_ && vk_ops_->isInitialized()) {
        return vk_ops_->deviceName();
    }
#endif
    return "";
}

void* DongRenderContextV2Impl::vulkanOpsRaw() noexcept {
#if defined(DONG_ENABLE_VULKAN)
    return vk_ops_.get();
#else
    return nullptr;
#endif
}

DongResult DongRenderContextV2Impl::attachView(DongView* view) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    view_states_.try_emplace(view);
    view->impl.setMeasureCallback(&DongRenderContextV2Impl::measureTrampoline, this);
    view->impl.setBaselineCallback(&DongRenderContextV2Impl::baselineTrampoline, this);
    view->impl.markLayoutDirty();
    return DONG_RESULT_OK;
}

DongResult DongRenderContextV2Impl::detachView(DongView* view) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    view->impl.setMeasureCallback(nullptr, nullptr);
    view->impl.setBaselineCallback(nullptr, nullptr);
    if (auto it = view_states_.find(view); it != view_states_.end()) {
        for (auto& [slot, vge] : it->second.video_gpu_by_slot) {
            (void)slot;
            destroyVideoGpuEntry(vge);
        }
        view_states_.erase(it);
    }
    return DONG_RESULT_OK;
}

DongRenderTargetV2 DongRenderContextV2Impl::createTarget(uint32_t width, uint32_t height, bool enable_mipmaps) {
    if (!initialized_ || width == 0 || height == 0) {
        return DONG_INVALID_RENDER_TARGET_V2;
    }
#if defined(DONG_ENABLE_VULKAN)
    if (!vk_ops_) return DONG_INVALID_RENDER_TARGET_V2;
    const gpu_backend::v2::DongGpuHandleV2 h =
        vk_ops_->createOffscreenTarget(width, height, gpu_backend::v2::DongGpuTextureFormatV2::RGBA8_UNORM, enable_mipmaps);
    if (h == gpu_backend::v2::kInvalidGpuHandleV2) {
        return DONG_INVALID_RENDER_TARGET_V2;
    }
    targets_[h] = TargetEntry{width, height};
    return h;
#else
    return DONG_INVALID_RENDER_TARGET_V2;
#endif
}

void DongRenderContextV2Impl::destroyTarget(DongRenderTargetV2 target) {
    if (!initialized_ || target == DONG_INVALID_RENDER_TARGET_V2) return;
    targets_.erase(target);
#if defined(DONG_ENABLE_VULKAN)
    if (vk_ops_) {
        vk_ops_->destroyOffscreenTarget(target);
    }
#endif
}

bool DongRenderContextV2Impl::loadOrLookupImage(DongView* view,
                                                std::string_view raw_url,
                                                render::ImageInfo& out_info,
                                                uint32_t& out_resource_id) {
    out_info = {};
    out_resource_id = 0u;
    const std::string_view path_sv = extractImageUrlPath(raw_url);
    if (path_sv.empty()) return false;
    if (path_sv.size() >= 7 &&
        (eqCI(path_sv.substr(0, 7), "http://") || eqCI(path_sv.substr(0, 8), "https://"))) {
        return false;
    }

    std::filesystem::path resolved(path_sv);
    if (resolved.is_relative() && view && !view->impl.resourceRoot().empty()) {
        resolved = (std::filesystem::path(view->impl.resourceRoot()) / resolved).lexically_normal();
    } else {
        resolved = resolved.lexically_normal();
    }
    const std::string cache_key = resolved.string();

    if (missing_image_cache_.find(cache_key) != missing_image_cache_.end()) {
        return false;
    }

    // Fast path: already cached in ImageAtlasV2.
    if (image_atlas_.findByKey(cache_key, out_info) && out_info.valid) {
        image_atlas_.pinEntry(out_info.handle);
        if (out_info.storage == render::ImageStorageKind::Atlas) {
            out_resource_id = kImageAtlasResourceId;
            return true;
        }
        if (out_info.storage == render::ImageStorageKind::Standalone) {
            const uint64_t hkey = (static_cast<uint64_t>(out_info.handle.gen) << 32u) | out_info.handle.id;
            if (auto sit = standalone_by_img_.find(hkey); sit != standalone_by_img_.end()) {
                out_resource_id = sit->second.resource_id;
                return true;
            }
        }
    }

    // Read file from disk & decode once via ImageAtlasV2.
    std::vector<uint8_t> encoded;
    if (!readLocalBinaryFile(resolved, encoded)) {
        missing_image_cache_[cache_key] = 1u;
        return false;
    }

    std::vector<uint8_t> standalone_rgba;
    if (!image_atlas_.getOrInsertEncoded(cache_key, encoded.data(), encoded.size(),
                                         out_info, &standalone_rgba) ||
        !out_info.valid) {
        missing_image_cache_[cache_key] = 1u;
        return false;
    }
    image_atlas_.pinEntry(out_info.handle);

    if (out_info.storage == render::ImageStorageKind::Atlas) {
        out_resource_id = kImageAtlasResourceId;
        return true;
    }
    if (out_info.storage == render::ImageStorageKind::Standalone) {
        const uint64_t hkey = (static_cast<uint64_t>(out_info.handle.gen) << 32u) | out_info.handle.id;
        auto sit = standalone_by_img_.find(hkey);
        if (sit == standalone_by_img_.end()) {
            const uint32_t res_id = next_standalone_res_id_++;
            StandaloneTexEntry ste{};
            ste.width = out_info.width;
            ste.height = out_info.height;
            ste.resource_id = res_id;
            standalone_by_img_.emplace(hkey, ste);
            if (!standalone_rgba.empty()) {
                pending_standalone_uploads_.push_back(PendingStandaloneUpload{
                    res_id, out_info.width, out_info.height, std::move(standalone_rgba)});
            }
            out_resource_id = res_id;
        } else {
            out_resource_id = sit->second.resource_id;
        }
        return true;
    }
    return false;
}

void DongRenderContextV2Impl::flushPendingAtlasAndImageUploads() {
    if (!ops_.begin_copy_pass || !ops_.upload_texture_subrect || !ops_.end_copy_pass) return;

    const bool need_standalone = !pending_standalone_uploads_.empty();

    // Capture atomic dirty-range tokens for race-free upload clearing.
    const bool emoji_alloc = emoji_atlas_.isAllocated();
    const uint64_t emoji_gen = emoji_alloc ? emoji_atlas_.dirtyGeneration() : 0u;
    const render::EmojiDirtyRange emoji_dirty = emoji_alloc ? emoji_atlas_.getDirtyRange() : render::EmojiDirtyRange{};
    const uint64_t emoji_epoch = emoji_alloc ? emoji_atlas_.getEpoch() : 0u;
    const bool need_emoji_create = emoji_alloc && (emoji_atlas_tex_ == gpu_backend::v2::kInvalidGpuHandleV2);
    const bool need_emoji_full = emoji_alloc && (need_emoji_create || emoji_epoch != emoji_atlas_uploaded_epoch_);
    const bool need_emoji = emoji_alloc && (need_emoji_full || !emoji_dirty.empty());

    const bool img_alloc = image_atlas_.isAllocated();
    const uint64_t img_gen = img_alloc ? image_atlas_.dirtyGeneration() : 0u;
    const render::ImageDirtyRange img_dirty = img_alloc ? image_atlas_.getDirtyRange() : render::ImageDirtyRange{};
    const uint64_t img_epoch = img_alloc ? image_atlas_.getEpoch() : 0u;
    const bool need_img_create = img_alloc && (image_atlas_tex_ == gpu_backend::v2::kInvalidGpuHandleV2);
    const bool need_img_full = img_alloc && (need_img_create || img_epoch != image_atlas_uploaded_epoch_);
    const bool need_img = img_alloc && (need_img_full || !img_dirty.empty());

    if (!need_standalone && !need_emoji && !need_img) return;

    // Create any newly needed GPU textures BEFORE opening the copy pass.
    if (need_emoji_create && ops_.create_texture) {
        gpu_backend::v2::DongGpuTextureDescV2 desc{};
        desc.width = kEmojiAtlasWidth;
        desc.height = kEmojiAtlasHeight;
        desc.format = gpu_backend::v2::DongGpuTextureFormatV2::RGBA8_UNORM;
        desc.render_target = false;
        desc.debug_name = "dong_v2_emoji_atlas";
        emoji_atlas_tex_ = ops_.create_texture(ops_.user_data, &desc);
        if (emoji_atlas_tex_ != gpu_backend::v2::kInvalidGpuHandleV2) {
            res_id_to_gpu_tex_[kEmojiAtlasResourceId] = emoji_atlas_tex_;
        }
    }
    if (need_img_create && ops_.create_texture) {
        gpu_backend::v2::DongGpuTextureDescV2 desc{};
        desc.width = kImageAtlasWidth;
        desc.height = kImageAtlasHeight;
        desc.format = gpu_backend::v2::DongGpuTextureFormatV2::RGBA8_UNORM;
        desc.render_target = false;
        desc.debug_name = "dong_v2_image_atlas";
        image_atlas_tex_ = ops_.create_texture(ops_.user_data, &desc);
        if (image_atlas_tex_ != gpu_backend::v2::kInvalidGpuHandleV2) {
            res_id_to_gpu_tex_[kImageAtlasResourceId] = image_atlas_tex_;
            driver_.setImageAtlasTexture(image_atlas_tex_);
        }
    }
    for (const auto& pu : pending_standalone_uploads_) {
        if (res_id_to_gpu_tex_.find(pu.resource_id) == res_id_to_gpu_tex_.end() && ops_.create_texture) {
            gpu_backend::v2::DongGpuTextureDescV2 desc{};
            desc.width = pu.width;
            desc.height = pu.height;
            desc.format = gpu_backend::v2::DongGpuTextureFormatV2::RGBA8_UNORM;
            desc.render_target = false;
            desc.debug_name = "dong_v2_standalone_img";
            const gpu_backend::v2::DongGpuHandleV2 th = ops_.create_texture(ops_.user_data, &desc);
            if (th != gpu_backend::v2::kInvalidGpuHandleV2) {
                res_id_to_gpu_tex_[pu.resource_id] = th;
                for (auto& [hk, ste] : standalone_by_img_) {
                    (void)hk;
                    if (ste.resource_id == pu.resource_id) {
                        ste.gpu_handle = th;
                        break;
                    }
                }
            }
        }
    }

    ops_.begin_copy_pass(ops_.user_data);

    for (const auto& pu : pending_standalone_uploads_) {
        auto it = res_id_to_gpu_tex_.find(pu.resource_id);
        if (it != res_id_to_gpu_tex_.end() && it->second != gpu_backend::v2::kInvalidGpuHandleV2 &&
            !pu.premul_rgba.empty()) {
            ops_.upload_texture_subrect(ops_.user_data, it->second, 0u, 0u,
                                        pu.width, pu.height,
                                        pu.premul_rgba.data(), pu.width * 4u);
        }
    }
    pending_standalone_uploads_.clear();

    if (need_emoji && emoji_atlas_tex_ != gpu_backend::v2::kInvalidGpuHandleV2) {
        const uint32_t y0 = need_emoji_full ? 0u : emoji_dirty.y_begin;
        const uint32_t y1 = need_emoji_full ? kEmojiAtlasHeight : emoji_dirty.y_end;
        if (y1 > y0 && emoji_atlas_.copyRows(y0, y1, upload_row_scratch_)) {
            ops_.upload_texture_subrect(ops_.user_data, emoji_atlas_tex_, 0u, y0,
                                        kEmojiAtlasWidth, y1 - y0,
                                        upload_row_scratch_.data(), kEmojiAtlasWidth * 4u);
            emoji_atlas_uploaded_epoch_ = emoji_epoch;
            emoji_atlas_.clearDirtyRangeIfGeneration(emoji_gen);
        }
    }

    if (need_img && image_atlas_tex_ != gpu_backend::v2::kInvalidGpuHandleV2) {
        const uint32_t y0 = need_img_full ? 0u : img_dirty.y_begin;
        const uint32_t y1 = need_img_full ? kImageAtlasHeight : img_dirty.y_end;
        if (y1 > y0 && image_atlas_.copyRows(y0, y1, upload_row_scratch_)) {
            ops_.upload_texture_subrect(ops_.user_data, image_atlas_tex_, 0u, y0,
                                        kImageAtlasWidth, y1 - y0,
                                        upload_row_scratch_.data(), kImageAtlasWidth * 4u);
            image_atlas_uploaded_epoch_ = img_epoch;
            image_atlas_.clearDirtyRangeIfGeneration(img_gen);
        }
    }

    ops_.end_copy_pass(ops_.user_data);
    if (ops_.submit_and_signal) {
        (void)ops_.submit_and_signal(ops_.user_data);
    }
}

void DongRenderContextV2Impl::destroyVideoGpuEntry(VideoGpuEntry& entry) {
    if (entry.video_id != 0u) {
        video_id_to_planes_.erase(entry.video_id);
        entry.video_id = 0u;
    }
    if (ops_.destroy_texture) {
        for (int i = 0; i < 3; ++i) {
            if (entry.planes[i] != gpu_backend::v2::kInvalidGpuHandleV2) {
                ops_.destroy_texture(ops_.user_data, entry.planes[i]);
                entry.planes[i] = gpu_backend::v2::kInvalidGpuHandleV2;
            }
        }
    }
    entry.width = 0u;
    entry.height = 0u;
    entry.uploaded_serial = 0u;
}

void DongRenderContextV2Impl::uploadViewVideoFrames(DongView* view, ViewRenderState& vstate) {
    if (!view || !ops_.create_texture || !ops_.begin_copy_pass ||
        !ops_.upload_texture_subrect || !ops_.end_copy_pass) {
        return;
    }
    view->impl.syncVideoDomIfNeeded();
    const auto& vctrl = view->impl.videoController();
    std::vector<uint32_t> active_slots;
    vctrl.activeStreamSlots(active_slots);

    // Reap GPU video textures for streams no longer in the DOM.
    for (auto it = vstate.video_gpu_by_slot.begin(); it != vstate.video_gpu_by_slot.end(); ) {
        if (std::find(active_slots.begin(), active_slots.end(), it->first) == active_slots.end()) {
            destroyVideoGpuEntry(it->second);
            it = vstate.video_gpu_by_slot.erase(it);
        } else {
            ++it;
        }
    }
    if (active_slots.empty()) return;

    struct PendingVideoUpload {
        VideoGpuEntry* entry = nullptr;
        const media::VideoFrameSnapshot* snap = nullptr;
    };
    std::vector<PendingVideoUpload> pending;

    for (uint32_t slot : active_slots) {
        const media::VideoFrameSnapshot* snap = vctrl.latestFrame(slot);
        if (!snap || snap->width == 0u || snap->height == 0u || snap->plane_count == 0u) continue;

        auto& entry = vstate.video_gpu_by_slot[slot];
        if (entry.uploaded_serial == snap->serial && entry.video_id != 0u) continue;

        const bool need_recreate =
            (entry.video_id == 0u || entry.width != snap->width ||
             entry.height != snap->height || entry.format != snap->format);
        if (need_recreate) {
            destroyVideoGpuEntry(entry);
            entry.video_id = next_video_id_++;
            entry.width = snap->width;
            entry.height = snap->height;
            entry.format = snap->format;

            auto createPlaneTex = [&](uint32_t pw, uint32_t ph,
                                      gpu_backend::v2::DongGpuTextureFormatV2 fmt,
                                      const char* dbg) -> gpu_backend::v2::DongGpuHandleV2 {
                gpu_backend::v2::DongGpuTextureDescV2 d{};
                d.width = std::max(1u, pw);
                d.height = std::max(1u, ph);
                d.format = fmt;
                d.render_target = false;
                d.debug_name = dbg;
                return ops_.create_texture(ops_.user_data, &d);
            };

            const uint32_t cw = std::max(1u, (snap->width + 1u) / 2u);
            const uint32_t ch = std::max(1u, (snap->height + 1u) / 2u);
            if (snap->format == DONG_VIDEO_FORMAT_NV12 || snap->format == DONG_VIDEO_FORMAT_NV21) {
                entry.planes[0] = createPlaneTex(snap->width, snap->height,
                                                 gpu_backend::v2::DongGpuTextureFormatV2::R8_UNORM, "dong_v2_vid_y");
                entry.planes[1] = createPlaneTex(cw, ch,
                                                 gpu_backend::v2::DongGpuTextureFormatV2::RG8_UNORM, "dong_v2_vid_uv");
            } else if (snap->format == DONG_VIDEO_FORMAT_I420) {
                entry.planes[0] = createPlaneTex(snap->width, snap->height,
                                                 gpu_backend::v2::DongGpuTextureFormatV2::R8_UNORM, "dong_v2_vid_y");
                entry.planes[1] = createPlaneTex(cw, ch,
                                                 gpu_backend::v2::DongGpuTextureFormatV2::R8_UNORM, "dong_v2_vid_u");
                entry.planes[2] = createPlaneTex(cw, ch,
                                                 gpu_backend::v2::DongGpuTextureFormatV2::R8_UNORM, "dong_v2_vid_v");
            } else {
                entry.planes[0] = createPlaneTex(snap->width, snap->height,
                                                 gpu_backend::v2::DongGpuTextureFormatV2::RGBA8_UNORM, "dong_v2_vid_rgba");
            }
            VideoPlanesRecord rec{};
            rec.planes[0] = entry.planes[0];
            rec.planes[1] = entry.planes[1];
            rec.planes[2] = entry.planes[2];
            video_id_to_planes_[entry.video_id] = rec;
        }
        pending.push_back(PendingVideoUpload{&entry, snap});
    }

    if (pending.empty()) return;

    ops_.begin_copy_pass(ops_.user_data);
    for (const auto& pu : pending) {
        const auto& snap = *pu.snap;
        const uint32_t pcount = std::min<uint32_t>(snap.plane_count, 3u);
        for (uint32_t i = 0; i < pcount; ++i) {
            const gpu_backend::v2::DongGpuHandleV2 tex = pu.entry->planes[i];
            const auto& pl = snap.planes[i];
            if (tex == gpu_backend::v2::kInvalidGpuHandleV2 || pl.data.empty() ||
                pl.width == 0u || pl.height == 0u) {
                continue;
            }
            ops_.upload_texture_subrect(ops_.user_data, tex, 0u, 0u,
                                        pl.width, pl.height,
                                        pl.data.data(), pl.stride);
        }
        pu.entry->uploaded_serial = snap.serial;
    }
    ops_.end_copy_pass(ops_.user_data);
    if (ops_.submit_and_signal) {
        (void)ops_.submit_and_signal(ops_.user_data);
    }
}

void DongRenderContextV2Impl::emitCanvasBackground(const DongViewV2& view_impl,
                                                   uint32_t vp_w,
                                                   uint32_t vp_h,
                                                   render::v2::DrawListEmitterV2& emitter) {
    // CSS Backgrounds & Borders Level 3 §2.11.2:
    // Propagate non-transparent <html> or <body> background to fill the full viewport canvas.
    const DongNodeHandle root = view_impl.rootHandle();
    const dom::DOMArena& arena = view_impl.arena();
    if (!arena.isAlive(root)) return;

    auto findStyledCanvasSource = [&](DongNodeHandle n) -> const dom::ComputedStyleCore* {
        const dom::ComputedStyleCore* st = view_impl.styleFor(n);
        if (!st) return nullptr;
        const bool has_solid = !st->background_color.isTransparent();
        const bool has_grad = !st->hasDefaultRare() && !st->rare().gradient_stops.empty();
        return (has_solid || has_grad) ? st : nullptr;
    };

    const dom::ComputedStyleCore* canvas_st = findStyledCanvasSource(root);
    if (!canvas_st) {
        for (DongNodeHandle c = arena.firstChild(root);
             arena.isAlive(c);
             c = arena.nextSibling(c)) {
            const dom::ElementData* e = arena.getElement(c);
            if (e && e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Body)) {
                const dom::ComputedStyleCore* body_st = findStyledCanvasSource(c);
                // Preserve rounded-card <body> billboards (e.g. 3D zone plaques with border-radius > 0):
                // skip unrounded full-viewport propagation so PainterV2 paints the rounded body over transparent clear.
                if (body_st) {
                    const bool has_radius =
                        body_st->border_radius_16[0] > 0u ||
                        body_st->border_radius_16[1] > 0u ||
                        body_st->border_radius_16[2] > 0u ||
                        body_st->border_radius_16[3] > 0u;
                    if (!has_radius) {
                        canvas_st = body_st;
                    }
                }
                break;
            }
        }
    }
    if (!canvas_st) return;

    const render::v2::RectF vp_rect{0.0f, 0.0f, static_cast<float>(vp_w), static_cast<float>(vp_h)};
    if (!canvas_st->background_color.isTransparent()) {
        emitter.emitRect(vp_rect, premultiplyStyleColor(canvas_st->background_color));
    }
    if (!canvas_st->hasDefaultRare() && !canvas_st->rare().gradient_stops.empty()) {
        const auto& rare = canvas_st->rare();
        constexpr float kPi = 3.14159265358979323846f;
        auto emitLayer = [&](dom::GradientKind kind, uint8_t repeating, float angle_deg,
                             float cx, float cy, float rx, float ry,
                             const std::vector<dom::GradientStopRecord>& raw_stops) {
            if (raw_stops.empty()) return;
            std::vector<DongGradientStopV2> stops;
            stops.reserve(raw_stops.size());
            for (const auto& s : raw_stops) {
                DongGradientStopV2 ds{};
                unpackPremulRgba8(premultiplyStyleColor(s.color), ds.color);
                ds.pos = s.position;
                stops.push_back(ds);
            }
            const uint8_t flags = repeating ? render::v2::kItemFlagRepeating : 0u;
            switch (kind) {
                case dom::GradientKind::Radial:
                    emitter.emitRadialGradient(vp_rect, {}, cx, cy, rx, ry,
                                               stops.data(), static_cast<uint32_t>(stops.size()), flags);
                    break;
                case dom::GradientKind::Conic:
                    emitter.emitConicGradient(vp_rect, {}, angle_deg * (kPi / 180.0f), cx, cy,
                                              stops.data(), static_cast<uint32_t>(stops.size()), flags);
                    break;
                case dom::GradientKind::Linear:
                case dom::GradientKind::None:
                default:
                    emitter.emitLinearGradient(vp_rect, {}, angle_deg * (kPi / 180.0f),
                                               stops.data(), static_cast<uint32_t>(stops.size()), flags);
                    break;
            }
        };
        for (size_t gi = rare.extra_bg_gradients.size(); gi > 0u; --gi) {
            const auto& eg = rare.extra_bg_gradients[gi - 1u];
            emitLayer(eg.kind, eg.repeating, eg.angle_deg, eg.cx, eg.cy, eg.rx, eg.ry, eg.stops);
        }
        emitLayer(rare.gradient_kind, rare.gradient_repeating, rare.gradient_angle_deg,
                  rare.gradient_cx, rare.gradient_cy, rare.gradient_rx, rare.gradient_ry,
                  rare.gradient_stops);
    }
}

void DongRenderContextV2Impl::emitSceneNodes(const DongViewV2& view_impl,
                                             render::v2::DrawListEmitterV2& emitter) {
    const auto& nodes = view_impl.sceneNodes();
    if (nodes.size() <= 1u) return;

    auto premulWithOpacity = [](uint32_t rgba, float opacity) noexcept -> uint32_t {
        const uint32_t r = (rgba >> 24u) & 0xFFu;
        const uint32_t g = (rgba >> 16u) & 0xFFu;
        const uint32_t b = (rgba >> 8u) & 0xFFu;
        const uint32_t a = static_cast<uint32_t>(
            std::clamp(static_cast<float>(rgba & 0xFFu) * std::clamp(opacity, 0.0f, 1.0f), 0.0f, 255.0f));
        const uint32_t pr = (r * a + 127u) / 255u;
        const uint32_t pg = (g * a + 127u) / 255u;
        const uint32_t pb = (b * a + 127u) / 255u;
        return (pr << 24u) | (pg << 16u) | (pb << 8u) | a;
    };

    std::function<void(uint32_t, float, float, float)> walk =
        [&](uint32_t slot, float px, float py, float pop) {
            if (slot == 0u || slot >= nodes.size()) return;
            const auto& n = nodes[slot];
            if (!n.alive || !n.visible || n.opacity <= 0.0f) return;
            const float ax = px + n.x;
            const float ay = py + n.y;
            const float op = pop * std::clamp(n.opacity, 0.0f, 1.0f);
            if (n.width > 0.0f && n.height > 0.0f) {
                const render::v2::RectF rect{ax, ay, n.width, n.height};
                if ((n.background_color & 0xFFu) > 0u) {
                    const uint32_t col = premulWithOpacity(n.background_color, op);
                    if (n.border_radius > 0.0f) {
                        emitter.emitRoundedRect(rect, col,
                                                {n.border_radius, n.border_radius, n.border_radius, n.border_radius},
                                                0.0f);
                    } else {
                        emitter.emitRect(rect, col);
                    }
                }
                if (n.border_width > 0.0f && (n.border_color & 0xFFu) > 0u) {
                    const uint32_t bcol = premulWithOpacity(n.border_color, op);
                    emitter.emitRoundedRect(rect, bcol,
                                            {n.border_radius, n.border_radius, n.border_radius, n.border_radius},
                                            n.border_width);
                }
            }
            if (!n.text.empty() && default_font_handle_ != render::kInvalidFontHandle) {
                const float fsz = n.font_size > 0.0f ? n.font_size : 16.0f;
                const uint32_t tcol = premulWithOpacity(n.text_color, op);
                render::InlineSpanInput span{};
                span.style_run_id = 0u;
                span.utf8_text = n.text;
                span.font_handle = default_font_handle_;
                span.color_rgba8 = tcol;
                span.font_size = fsz;
                render::ParagraphStyle ps{};
                ps.base_font_size_px = fsz;
                ps.fallback_font_handle = default_font_handle_;
                ps.ellipsis_color_rgba8 = tcol;
                const render::InlineSpanInput spans[1] = {span};
                render::PreparedParagraph prep{};
                if (render::prepareParagraph(
                        ps, spans, 1u,
                        &render::slug::SlugTextSystemV2::textShaperCallback, &slug_text_, prep)) {
                    render::ParagraphLayout layout{};
                    render::layoutParagraph(prep, n.width > 0.0f ? n.width : 10000.0f, layout);
                    std::vector<DongSlugGlyphInstanceV2> glyphs;
                    std::vector<render::slug::ColorEmojiDrawV2> emojis;
                    (void)slug_text_.emitGlyphInstances(layout, ax, ay, DONG_NO_CLIP_INDEX, glyphs, &emojis, false);
                    if (!glyphs.empty()) {
                        const render::v2::RectF tb{ax, ay, std::max(1.0f, layout.content_width),
                                                   std::max(1.0f, layout.content_height)};
                        emitter.emitGlyphRun(tb, 1u, glyphs.data(), static_cast<uint32_t>(glyphs.size()));
                    }
                }
            }
            for (uint32_t child_slot : n.children) {
                walk(child_slot, ax, ay, op);
            }
        };

    for (uint32_t i = 1u; i < nodes.size(); ++i) {
        if (nodes[i].alive && nodes[i].parent_slot == 0u) {
            walk(i, 0.0f, 0.0f, 1.0f);
        }
    }
}

void DongRenderContextV2Impl::emitDirectDrawTexts(const DongViewV2& view_impl,
                                                  render::v2::DrawListEmitterV2& emitter) {
    const auto& texts = view_impl.directDrawTexts();
    if (texts.empty() || default_font_handle_ == render::kInvalidFontHandle) return;
    std::vector<DongSlugGlyphInstanceV2> glyphs;
    std::vector<render::slug::ColorEmojiDrawV2> emojis;
    for (const auto& item : texts) {
        if (item.text.empty()) continue;
        render::InlineSpanInput span{};
        span.style_run_id = 0u;
        span.utf8_text = item.text;
        span.font_handle = default_font_handle_;
        span.color_rgba8 = item.color_rgba8;
        span.font_size = item.font_size;
        render::ParagraphStyle ps{};
        ps.base_font_size_px = item.font_size;
        ps.fallback_font_handle = default_font_handle_;
        ps.ellipsis_color_rgba8 = item.color_rgba8;
        const render::InlineSpanInput spans[1] = {span};
        render::PreparedParagraph prep{};
        if (!render::prepareParagraph(
                ps, spans, 1u,
                &render::slug::SlugTextSystemV2::textShaperCallback, &slug_text_, prep)) {
            continue;
        }
        render::ParagraphLayout layout{};
        render::layoutParagraph(prep, 10000.0f, layout);
        glyphs.clear();
        emojis.clear();
        (void)slug_text_.emitGlyphInstances(layout, item.x, item.y, DONG_NO_CLIP_INDEX, glyphs, &emojis, false);
        if (!glyphs.empty()) {
            const render::v2::RectF tb{item.x, item.y, std::max(1.0f, layout.content_width),
                                       std::max(1.0f, layout.content_height)};
            emitter.emitGlyphRun(tb, 1u, glyphs.data(), static_cast<uint32_t>(glyphs.size()));
        }
    }
}

void DongRenderContextV2Impl::emitDirectDrawQuads(const DongViewV2& view_impl,
                                                  render::v2::DrawListEmitterV2& emitter) {
    const auto& quads = view_impl.directDrawQuadBuffer();
    if (quads.empty()) return;
    for (const DongQuadInstance& q : quads) {
        const render::v2::RectF rect{q.rect[0], q.rect[1], q.rect[2], q.rect[3]};
        if (rect.w <= 0.0f || rect.h <= 0.0f) continue;
        switch (q.material) {
            case DONG_QUAD_MAT_SOLID:
                emitter.emitRect(rect, q.color);
                break;
            case DONG_QUAD_MAT_ROUNDED:
                emitter.emitRoundedRect(rect, q.color,
                                        {q.params[0], q.params[0], q.params[0], q.params[0]},
                                        q.params[1]);
                break;
            case DONG_QUAD_MAT_ROUNDED4:
                emitter.emitRoundedRect(rect, q.color,
                                        {q.params[0], q.params[1], q.params[2], q.params[3]},
                                        0.0f);
                break;
            case DONG_QUAD_MAT_SHADOW:
                emitter.emitShadow(rect, q.color,
                                   {q.params[0], q.params[0], q.params[0], q.params[0]},
                                   q.params[2], q.params[3], 0.0f, 0.0f,
                                   (q.flags & DONG_QUAD_FLAG_INSET) != 0);
                break;
            case DONG_QUAD_MAT_TEXTURED:
                if (q.texture_id != 0u) {
                    emitter.emitImage(rect, q.texture_id,
                                      {q.uv[0], q.uv[1], q.uv[2], q.uv[3]},
                                      q.color,
                                      {q.params[0], q.params[0], q.params[0], q.params[0]},
                                      true);
                }
                break;
            default:
                emitter.emitRect(rect, q.color);
                break;
        }
    }
}

void DongRenderContextV2Impl::measureTrampoline(void* user_data,
                                                DongView* view,
                                                DongNodeHandle node,
                                                float known_w,
                                                float known_h,
                                                float avail_w,
                                                float /*avail_h*/,
                                                uint32_t w_kind,
                                                uint32_t /*h_kind*/,
                                                float* out_width,
                                                float* out_height) {
    if (!out_width || !out_height) return;
    *out_width = 0.0f;
    *out_height = 0.0f;
    auto* self = static_cast<DongRenderContextV2Impl*>(user_data);
    if (!self || !view) return;

    const auto& arena = view->impl.arena();
    if (!arena.isAlive(node)) return;

    const DongNodeKind kind = arena.nodeKind(node);

    // 1) Replaced <img> element natural dimension measurement.
    if (kind == DONG_NODE_ELEMENT) {
        const dom::ElementData* e = arena.getElement(node);
        if (e && e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Img)) {
            std::string_view src_v;
            float nat_w = 0.0f;
            float nat_h = 0.0f;
            if (arena.getAttr(node, static_cast<DongAtomId>(dom::BuiltinAtom::Src), &src_v) == DONG_RESULT_OK &&
                !src_v.empty()) {
                render::ImageInfo info{};
                uint32_t res_id = 0u;
                if (self->loadOrLookupImage(view, src_v, info, res_id)) {
                    nat_w = static_cast<float>(info.width);
                    nat_h = static_cast<float>(info.height);
                }
            }
            const bool has_kw = !std::isnan(known_w);
            const bool has_kh = !std::isnan(known_h);
            if (has_kw && has_kh) {
                *out_width = known_w;
                *out_height = known_h;
            } else if (has_kw && nat_w > 0.0f && nat_h > 0.0f) {
                *out_width = known_w;
                *out_height = known_w * (nat_h / nat_w);
            } else if (has_kh && nat_w > 0.0f && nat_h > 0.0f) {
                *out_width = known_h * (nat_w / nat_h);
                *out_height = known_h;
            } else {
                *out_width = nat_w;
                *out_height = nat_h;
            }
        }
        return;
    }

    // 2) Text leaf shaping & IFC line wrapping (cached in ViewRenderState::text_cache).
    if (kind != DONG_NODE_TEXT) return;
    std::string_view text;
    if (arena.getText(node, &text) != DONG_RESULT_OK || text.empty()) return;

    auto& vstate = self->view_states_[view];

    const DongNodeHandle parent = arena.parent(node);
    const dom::ComputedStyleCore* pstyle =
        arena.isAlive(parent) ? view->impl.styleFor(parent) : nullptr;
    const dom::ComputedStyleCore default_st{};
    const dom::ComputedStyleCore& st = pstyle ? *pstyle : default_st;

    const float font_size = (st.font_size > 0.0f) ? st.font_size : 16.0f;
    const render::FontHandle fh = self->resolveFontHandle(st, arena.atoms());
    if (fh == render::kInvalidFontHandle) return;

    DongColorRgba8 text_rgba8 = st.color.rgba8;
    if (st.color.isTransparent() && !st.hasDefaultRare() &&
        st.rare().background_clip == dom::StyleRareData::kBgClipText &&
        !st.rare().gradient_stops.empty()) {
        const auto& stops = st.rare().gradient_stops;
        const dom::StyleColor c0 = stops.front().color;
        const dom::StyleColor c1 = stops.back().color;
        text_rgba8 = DONG_RGBA8(
            static_cast<uint8_t>((static_cast<uint32_t>(c0.r()) + c1.r()) / 2u),
            static_cast<uint8_t>((static_cast<uint32_t>(c0.g()) + c1.g()) / 2u),
            static_cast<uint8_t>((static_cast<uint32_t>(c0.b()) + c1.b()) / 2u),
            static_cast<uint8_t>(std::max<uint8_t>(c0.a(), c1.a())));
    }

    render::InlineSpanInput span{};
    span.style_run_id = node.index;
    span.utf8_text = text;
    span.font_handle = fh;
    span.color_rgba8 = text_rgba8;
    span.font_size = font_size;
    span.font_weight = mapFontWeight(st.font_weight);
    span.italic = (st.font_style == DONG_FONT_STYLE_ITALIC || st.font_style == DONG_FONT_STYLE_OBLIQUE);

    render::ParagraphStyle pcfg{};
    pcfg.white_space = mapWhiteSpace(st.white_space);
    pcfg.word_break = mapWordBreak(st.word_break);
    pcfg.text_align = mapTextAlign(st.text_align);
    pcfg.text_overflow = mapTextOverflow(st.text_overflow);
    pcfg.base_font_size_px = font_size;
    pcfg.fallback_font_handle = self->default_font_handle_;
    pcfg.ellipsis_color_rgba8 = text_rgba8;
    if (!st.hasDefaultRare()) {
        const auto& sr = st.rare();
        span.letter_spacing_px = sr.letter_spacing;
        span.word_spacing_px = sr.word_spacing;
        span.text_transform = mapTextTransform(sr.text_transform);
        span.vertical_align = mapVerticalAlign(sr.vertical_align);
        pcfg.overflow_wrap = mapOverflowWrap(sr.overflow_wrap);
        pcfg.text_indent_px = sr.text_indent;
    }

    if (st.flags & dom::kStyleFlagHasLineHeight) {
        if (st.line_height.isPx()) {
            pcfg.line_height = std::max(1.0f, st.line_height.value());
            pcfg.line_height_is_px = true;
        } else if (st.line_height.unit() == dom::LengthUnit::Unitless) {
            pcfg.line_height = std::max(0.5f, st.line_height.value());
            pcfg.line_height_is_px = false;
        } else if (st.line_height.isPercent()) {
            pcfg.line_height = std::max(0.5f, st.line_height.value() * 0.01f);
            pcfg.line_height_is_px = false;
        } else if (st.line_height.unit() == dom::LengthUnit::Em) {
            pcfg.line_height = std::max(0.5f, st.line_height.value());
            pcfg.line_height_is_px = false;
        } else if (st.line_height.unit() == dom::LengthUnit::Rem) {
            pcfg.line_height = std::max(1.0f, st.line_height.value() * view->impl.rootFontSize());
            pcfg.line_height_is_px = true;
        }
    }

    const render::InlineSpanInput spans[1] = {span};
    const uint64_t content_hash = render::hashParagraphInput(pcfg, spans, 1);
    const render::IntrinsicWidths iw = vstate.text_cache.measureIntrinsic(
        content_hash, pcfg, spans, 1,
        &render::slug::SlugTextSystemV2::textShaperCallback,
        &self->slug_text_);

    float target_w = iw.max_content_width;
    if (!std::isnan(known_w)) {
        target_w = std::max(0.0f, known_w);
    } else if (w_kind == DONG_TAFFY_AVAILABLE_DEFINITE) {
        target_w = std::min(iw.max_content_width, std::max(0.0f, avail_w));
    } else if (w_kind == DONG_TAFFY_AVAILABLE_MIN_CONTENT) {
        target_w = iw.min_content_width;
    }

    const render::ParagraphLayout* lay = vstate.text_cache.getOrLayout(
        content_hash, target_w, pcfg, spans, 1,
        &render::slug::SlugTextSystemV2::textShaperCallback,
        &self->slug_text_);
    if (!lay) return;

    vstate.text_hash_by_slot[node.index] = content_hash;
    if (!std::isnan(known_w) || w_kind != DONG_TAFFY_AVAILABLE_MIN_CONTENT ||
        vstate.text_avail_by_slot.find(node.index) == vstate.text_avail_by_slot.end()) {
        vstate.text_avail_by_slot[node.index] = target_w;
    }
    vstate.text_baseline_by_slot[node.index] =
        lay->lines.empty() ? lay->content_height : lay->lines[0].baseline_y;

    // Use the widest laid-out line width rather than lay->content_width (which includes
    // text-align: center/right x offsets and would otherwise inflate shrink-to-fit boxes).
    float widest_line = 0.0f;
    for (const auto& ln : lay->lines) {
        widest_line = std::max(widest_line, ln.width);
    }
    *out_width = std::ceil(widest_line);
    *out_height = std::ceil(lay->content_height);
}

float DongRenderContextV2Impl::baselineTrampoline(void* user_data,
                                                  DongView* view,
                                                  DongNodeHandle node,
                                                  float /*measured_w*/,
                                                  float measured_h) {
    auto* self = static_cast<DongRenderContextV2Impl*>(user_data);
    if (!self || !view) return -1.0f;
    auto vit = self->view_states_.find(view);
    if (vit == self->view_states_.end()) return -1.0f;
    if (auto bit = vit->second.text_baseline_by_slot.find(node.index);
        bit != vit->second.text_baseline_by_slot.end()) {
        return bit->second;
    }
    return measured_h;
}

bool DongRenderContextV2Impl::layoutLookupCb(void* ctx,
                                             DongNodeHandle node,
                                             render::v2::LayoutBoxV2& out_box) {
    const auto* pctx = static_cast<const PaintFrameCtx*>(ctx);
    if (!pctx || !pctx->view) return false;
    const DongViewV2::AbsBox* ab = pctx->view->impl.absBoxFor(node);
    if (!ab) return false;
    out_box.border_box = {ab->x, ab->y, ab->w, ab->h};
    for (int i = 0; i < 4; ++i) {
        out_box.padding[i] = ab->padding[i];
        out_box.border[i] = ab->border[i];
    }
    out_box.scroll_x = ab->scroll_x;
    out_box.scroll_y = ab->scroll_y;
    out_box.content_w = ab->content_w;
    out_box.content_h = ab->content_h;
    return true;
}

bool DongRenderContextV2Impl::resolveImageCb(void* ctx,
                                             DongNodeHandle node,
                                             const dom::ComputedStyleCore& style,
                                             render::v2::ImageMetaV2& out_image) {
    auto* pctx = static_cast<PaintFrameCtx*>(ctx);
    if (!pctx || !pctx->self || !pctx->view) return false;
    const auto& arena = pctx->view->impl.arena();
    const dom::ElementData* elem = arena.getElement(node);
    if (!elem) return false;

    std::string_view url_raw;
    bool is_img_elem = false;
    if (elem->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Img)) {
        if (arena.getAttr(node, static_cast<DongAtomId>(dom::BuiltinAtom::Src), &url_raw) == DONG_RESULT_OK &&
            !url_raw.empty()) {
            is_img_elem = true;
        }
    } else if (elem->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Video)) {
        if (const DongAtomId poster_atom = arena.atoms().find("poster");
            poster_atom != DONG_ATOM_INVALID &&
            arena.getAttr(node, poster_atom, &url_raw) == DONG_RESULT_OK && !url_raw.empty()) {
            is_img_elem = true;
        }
    }
    if (!is_img_elem && !style.hasDefaultRare() &&
        style.rare().background_image != DONG_ATOM_INVALID) {
        url_raw = arena.atoms().resolve(style.rare().background_image);
    }
    if (url_raw.empty()) return false;

    render::ImageInfo info{};
    uint32_t res_id = 0u;
    if (!pctx->self->loadOrLookupImage(pctx->view, url_raw, info, res_id) || res_id == 0u) {
        return false;
    }

    out_image.image_id = res_id;
    out_image.uv = {info.u0, info.v0, info.u1, info.v1};
    out_image.texture_premul = info.premul;
    out_image.is_nine_slice = false;
    out_image.tint_premul_rgba8 = 0xFFFFFFFFu;
    out_image.has_custom_rect = false;

    // Apply object-fit (for <img>) or background-size / background-repeat / background-position.
    const DongViewV2::AbsBox* ab = pctx->view->impl.absBoxFor(node);
    if (ab && ab->w > 0.0f && ab->h > 0.0f && info.width > 0u && info.height > 0u) {
        enum class FitMode { Fill, Cover, Contain };
        FitMode mode = FitMode::Fill;
        bool handled_bg_tile = false;
        if (is_img_elem && !style.hasDefaultRare()) {
            if (style.rare().object_fit == DONG_OBJECT_FIT_COVER) mode = FitMode::Cover;
            else if (style.rare().object_fit == DONG_OBJECT_FIT_CONTAIN ||
                     style.rare().object_fit == DONG_OBJECT_FIT_SCALE_DOWN) {
                mode = FitMode::Contain;
            }
        } else if (!is_img_elem) {
            const auto& rare = style.rare();
            const std::string_view sz = (!style.hasDefaultRare() && rare.background_size != DONG_ATOM_INVALID)
                                            ? arena.atoms().resolve(rare.background_size)
                                            : std::string_view{};
            if (eqCI(trimView(sz), "cover")) {
                mode = FitMode::Cover;
            } else if (eqCI(trimView(sz), "contain")) {
                mode = FitMode::Contain;
            } else {
                float tw = static_cast<float>(info.width);
                float th = static_cast<float>(info.height);
                if (!sz.empty()) {
                    (void)parseBgSizeTokens(sz, ab->w, ab->h, tw, th, tw, th);
                }
                const uint8_t rep = style.hasDefaultRare() ? DONG_BG_REPEAT_REPEAT : rare.background_repeat;
                const bool rx = (rep == DONG_BG_REPEAT_REPEAT || rep == DONG_BG_REPEAT_REPEAT_X ||
                                 rep == DONG_BG_REPEAT_SPACE || rep == DONG_BG_REPEAT_ROUND);
                const bool ry = (rep == DONG_BG_REPEAT_REPEAT || rep == DONG_BG_REPEAT_REPEAT_Y ||
                                 rep == DONG_BG_REPEAT_SPACE || rep == DONG_BG_REPEAT_ROUND);
                const float pos_x_pct = style.hasDefaultRare() ? 0.0f : rare.background_pos_x;
                const float pos_y_pct = style.hasDefaultRare() ? 0.0f : rare.background_pos_y;
                const float ox = ab->x + (ab->w - tw) * (pos_x_pct * 0.01f);
                const float oy = ab->y + (ab->h - th) * (pos_y_pct * 0.01f);
                if (rx || ry) {
                    out_image.repeat_x = rx;
                    out_image.repeat_y = ry;
                    out_image.tile_w = std::max(1.0f, tw);
                    out_image.tile_h = std::max(1.0f, th);
                    out_image.tile_origin_x = ox;
                    out_image.tile_origin_y = oy;
                } else {
                    out_image.has_custom_rect = true;
                    out_image.custom_rect = {ox, oy, std::max(1.0f, tw), std::max(1.0f, th)};
                }
                handled_bg_tile = true;
            }
        }

        if (!handled_bg_tile) {
            const float box_aspect = ab->w / ab->h;
            const float img_aspect = static_cast<float>(info.width) / static_cast<float>(info.height);
            if (mode == FitMode::Cover && std::fabs(box_aspect - img_aspect) > 1e-3f) {
                const float u_span = info.u1 - info.u0;
                const float v_span = info.v1 - info.v0;
                if (img_aspect > box_aspect) {
                    const float keep = box_aspect / img_aspect;
                    const float trim = (1.0f - keep) * 0.5f;
                    out_image.uv.u0 = info.u0 + u_span * trim;
                    out_image.uv.u1 = info.u1 - u_span * trim;
                } else {
                    const float keep = img_aspect / box_aspect;
                    const float trim = (1.0f - keep) * 0.5f;
                    out_image.uv.v0 = info.v0 + v_span * trim;
                    out_image.uv.v1 = info.v1 - v_span * trim;
                }
            } else if (mode == FitMode::Contain && std::fabs(box_aspect - img_aspect) > 1e-3f) {
                float dw = ab->w;
                float dh = ab->h;
                if (img_aspect > box_aspect) {
                    dh = ab->w / img_aspect;
                } else {
                    dw = ab->h * img_aspect;
                }
                out_image.has_custom_rect = true;
                out_image.custom_rect = {
                    ab->x + (ab->w - dw) * 0.5f,
                    ab->y + (ab->h - dh) * 0.5f,
                    dw,
                    dh,
                };
            }
        }
    }

    ++pctx->image_draws;
    return true;
}

bool DongRenderContextV2Impl::resolveVideoCb(void* ctx,
                                             DongNodeHandle node,
                                             const dom::ComputedStyleCore& style,
                                             const render::v2::LayoutBoxV2& box,
                                             render::v2::VideoMetaV2& out_video) {
    auto* pctx = static_cast<PaintFrameCtx*>(ctx);
    if (!pctx || !pctx->view || !pctx->view_state) return false;

    out_video = {};
    media::VideoPlaybackInfo info{};
    const bool has_info = pctx->view->impl.videoController().getPlaybackInfo(node.index, info);
    if (has_info) {
        out_video.has_controls = info.has_controls;
        out_video.paused = info.paused;
        out_video.progress_01 = (info.duration > 1e-4)
                                    ? static_cast<float>(std::clamp(info.current_time / info.duration, 0.0, 1.0))
                                    : 0.0f;
    } else {
        const auto& arena = pctx->view->impl.arena();
        std::string_view cv;
        out_video.has_controls =
            (arena.getAttr(node, static_cast<DongAtomId>(dom::BuiltinAtom::Controls), &cv) == DONG_RESULT_OK);
    }

    auto it = pctx->view_state->video_gpu_by_slot.find(node.index);
    const media::VideoFrameSnapshot* snap = pctx->view->impl.videoController().latestFrame(node.index);
    if (it == pctx->view_state->video_gpu_by_slot.end() || it->second.video_id == 0u ||
        it->second.uploaded_serial == 0u || !snap || snap->width == 0u || snap->height == 0u) {
        return true; // Caller will fall back to poster/placeholder + controls
    }

    out_video.has_frame = true;
    out_video.frame.video_id = it->second.video_id;
    out_video.frame.format = static_cast<uint32_t>(snap->format);
    out_video.frame.color_space = static_cast<uint32_t>(snap->color_space);
    out_video.frame.color_range = static_cast<uint32_t>(snap->color_range);
    out_video.frame.flags = (snap->flags & DONG_VIDEO_FRAME_FLAG_FLIP_Y) ? DONG_VIDEO_YUV_FLAG_FLIP_Y : 0u;
    out_video.frame.uv = {0.0f, 0.0f, 1.0f, 1.0f};
    out_video.tint_premul_rgba8 = 0xFFFFFFFFu;

    // Apply object-fit (cover/contain/scale-down/fill) on decoded video frame.
    const float bw = box.border_box.w;
    const float bh = box.border_box.h;
    if (bw > 0.0f && bh > 0.0f) {
        const uint8_t fit = style.hasDefaultRare() ? DONG_OBJECT_FIT_CONTAIN : style.rare().object_fit;
        const float box_aspect = bw / bh;
        const float vid_aspect = static_cast<float>(snap->width) / static_cast<float>(snap->height);
        if (fit == DONG_OBJECT_FIT_COVER && std::fabs(box_aspect - vid_aspect) > 1e-3f) {
            if (vid_aspect > box_aspect) {
                const float trim = (1.0f - box_aspect / vid_aspect) * 0.5f;
                out_video.frame.uv.u0 = trim;
                out_video.frame.uv.u1 = 1.0f - trim;
            } else {
                const float trim = (1.0f - vid_aspect / box_aspect) * 0.5f;
                out_video.frame.uv.v0 = trim;
                out_video.frame.uv.v1 = 1.0f - trim;
            }
        } else if ((fit == DONG_OBJECT_FIT_CONTAIN || fit == DONG_OBJECT_FIT_SCALE_DOWN) &&
                   std::fabs(box_aspect - vid_aspect) > 1e-3f) {
            const float dw = (vid_aspect > box_aspect) ? bw : (bh * vid_aspect);
            const float dh = (vid_aspect > box_aspect) ? (bw / vid_aspect) : bh;
            out_video.has_custom_rect = true;
            out_video.custom_rect = {
                box.border_box.x + (bw - dw) * 0.5f,
                box.border_box.y + (bh - dh) * 0.5f,
                dw,
                dh,
            };
        }
    }
    return true;
}

bool DongRenderContextV2Impl::resolveVideoPlanesCb(void* user_data,
                                                   uint32_t video_id,
                                                   gpu_backend::v2::DongGpuHandleV2 out_planes[3]) {
    auto* self = static_cast<DongRenderContextV2Impl*>(user_data);
    if (!self || !out_planes || video_id == 0u) return false;
    auto it = self->video_id_to_planes_.find(video_id);
    if (it == self->video_id_to_planes_.end()) return false;
    out_planes[0] = it->second.planes[0];
    out_planes[1] = it->second.planes[1];
    out_planes[2] = it->second.planes[2];
    return true;
}

void DongRenderContextV2Impl::emitTopLayerCb(void* ctx, render::v2::DrawListEmitterV2& emitter) {
    auto* pctx = static_cast<PaintFrameCtx*>(ctx);
    if (!pctx || !pctx->self || !pctx->view) return;
    const DongViewV2& vimpl = pctx->view->impl;
    const DongNodeHandle open_sel = vimpl.openSelect();
    if (!vimpl.arena().isAlive(open_sel)) return;

    DongViewV2::SelectPopupRect pr{};
    if (!vimpl.selectPopupRect(open_sel, pr)) return;
    std::vector<DongViewV2::SelectOptionItem> opts;
    vimpl.collectSelectOptions(open_sel, opts);
    if (opts.empty()) return;

    const int32_t hi_idx = vimpl.selectHighlightIndex();
    const int32_t sel_idx = vimpl.selectSelectedIndex(open_sel);
    const render::v2::RectF card{pr.x, pr.y, pr.w, pr.h};
    const render::v2::CornerRadiiV2 rad{6.0f, 6.0f, 6.0f, 6.0f};

    // Drop shadow + crisp white dropdown panel + subtle border.
    emitter.emitShadow(card, premultiplyStyleColor(dom::StyleColor::fromRgba(0, 0, 0, 72)),
                       rad, 12.0f, 0.0f, 0.0f, 4.0f, false);
    emitter.emitRoundedRect(card, premultiplyStyleColor(dom::StyleColor::white()), rad, 0.0f);
    emitter.emitRoundedRect(card, premultiplyStyleColor(dom::StyleColor::fromRgba(0xB8, 0xC2, 0xCC, 0xFF)),
                            rad, 1.0f);

    const dom::ComputedStyleCore* sst = vimpl.styleFor(open_sel);
    const float fsz = (sst && sst->font_size > 0.0f) ? sst->font_size : 14.0f;
    const render::FontHandle fh = sst
        ? pctx->self->resolveFontHandle(*sst, vimpl.arena().atoms())
        : pctx->self->default_font_handle_;

    emitter.pushClipRoundedRect(card, rad);
    const size_t max_vis = std::min<size_t>(opts.size(), 10u);
    for (size_t i = 0; i < max_vis; ++i) {
        const float iy = pr.y + 4.0f + static_cast<float>(i) * pr.item_h;
        const bool is_hi = (static_cast<int32_t>(i) == hi_idx);
        const bool is_sel = (static_cast<int32_t>(i) == sel_idx);
        const render::v2::RectF row_r{pr.x + 3.0f, iy, std::max(1.0f, pr.w - 6.0f), pr.item_h};
        if (is_hi) {
            emitter.emitRoundedRect(row_r,
                                    premultiplyStyleColor(dom::StyleColor::fromRgba(0x21, 0x96, 0xF3, 0xFF)),
                                    {4.0f, 4.0f, 4.0f, 4.0f}, 0.0f);
        } else if (is_sel) {
            emitter.emitRoundedRect(row_r,
                                    premultiplyStyleColor(dom::StyleColor::fromRgba(0xE3, 0xF2, 0xFD, 0xFF)),
                                    {4.0f, 4.0f, 4.0f, 4.0f}, 0.0f);
        }

        if (!opts[i].label.empty() && fh != render::kInvalidFontHandle) {
            const dom::StyleColor tcol = opts[i].disabled
                ? dom::StyleColor::fromRgba(0x9E, 0x9E, 0x9E, 0xFF)
                : (is_hi ? dom::StyleColor::white() : dom::StyleColor::fromRgba(0x18, 0x1C, 0x24, 0xFF));
            render::InlineSpanInput span{};
            span.utf8_text = opts[i].label;
            span.font_handle = fh;
            span.color_rgba8 = tcol.rgba8;
            span.font_size = fsz;
            render::ParagraphStyle ps{};
            ps.base_font_size_px = fsz;
            ps.fallback_font_handle = pctx->self->default_font_handle_;
            ps.white_space = render::WhiteSpaceMode::Nowrap;
            ps.ellipsis_color_rgba8 = tcol.rgba8;
            render::PreparedParagraph prep{};
            if (render::prepareParagraph(ps, &span, 1u,
                                         &render::slug::SlugTextSystemV2::textShaperCallback,
                                         &pctx->self->slug_text_, prep)) {
                render::ParagraphLayout lay{};
                render::layoutParagraph(prep, std::max(1.0f, pr.w - 20.0f), lay);
                const float tx = pr.x + 10.0f;
                const float ty = iy + std::max(0.0f, (pr.item_h - lay.content_height) * 0.5f);
                std::vector<DongSlugGlyphInstanceV2> glyphs;
                (void)pctx->self->slug_text_.emitGlyphInstances(
                    lay, tx, ty, DONG_NO_CLIP_INDEX, glyphs, nullptr, false);
                if (!glyphs.empty()) {
                    emitter.emitGlyphRun({tx, ty, std::max(1.0f, lay.content_width),
                                          std::max(1.0f, lay.content_height)},
                                         1u, glyphs.data(), static_cast<uint32_t>(glyphs.size()));
                }
            }
        }
    }
    emitter.popClip();
}

bool DongRenderContextV2Impl::textHashLookupCb(void* ctx,
                                               DongNodeHandle node,
                                               uint64_t& out_hash,
                                               float& out_avail_w) {
    auto* pctx = static_cast<PaintFrameCtx*>(ctx);
    if (!pctx || !pctx->view_state) return false;
    pctx->node_emojis.clear();
    auto hit = pctx->view_state->text_hash_by_slot.find(node.index);
    auto ait = pctx->view_state->text_avail_by_slot.find(node.index);
    if (hit == pctx->view_state->text_hash_by_slot.end() ||
        ait == pctx->view_state->text_avail_by_slot.end()) {
        return false;
    }
    out_hash = hit->second;
    out_avail_w = ait->second;
    return true;
}

bool DongRenderContextV2Impl::resolveGlyphsCb(void* ctx,
                                              const render::ParagraphLayout& layout,
                                              const render::PositionedGlyphRun& run,
                                              float origin_x,
                                              float origin_y,
                                              uint32_t& out_font_atlas_id,
                                              std::vector<DongSlugGlyphInstanceV2>& out_instances) {
    auto* pctx = static_cast<PaintFrameCtx*>(ctx);
    if (!pctx || !pctx->self || run.glyph_count == 0) return false;

    // Emit ONLY this single run (avoiding duplication when a paragraph has multiple font runs).
    render::ParagraphLayout sub{};
    const size_t start = run.glyph_offset;
    const size_t end = std::min<size_t>(start + run.glyph_count, layout.positioned_glyphs.size());
    if (start >= end) return false;
    sub.positioned_glyphs.assign(layout.positioned_glyphs.begin() + static_cast<std::ptrdiff_t>(start),
                                 layout.positioned_glyphs.begin() + static_cast<std::ptrdiff_t>(end));
    render::PositionedGlyphRun sub_run = run;
    sub_run.glyph_offset = 0;
    sub_run.glyph_count = static_cast<uint32_t>(sub.positioned_glyphs.size());
    sub.positioned_runs.push_back(sub_run);

    // Emit multi-layer blurred parent text-shadows behind foreground glyphs (same Slug batch).
    if (pctx->view && run.style_run_id != 0u) {
        const auto& arena = pctx->view->impl.arena();
        const DongNodeHandle text_h = arena.handleBySlot(run.style_run_id);
        const DongNodeHandle parent_h = arena.isAlive(text_h) ? arena.parent(text_h) : DONG_NODE_HANDLE_INVALID;
        const dom::ComputedStyleCore* pst =
            arena.isAlive(parent_h) ? pctx->view->impl.styleFor(parent_h) : nullptr;
        if (pst && !pst->hasDefaultRare() && !pst->rare().text_shadows.empty()) {
            const auto& shadows = pst->rare().text_shadows;
            for (size_t si = shadows.size(); si > 0u; --si) {
                const auto& ts = shadows[si - 1u];
                if (ts.color.isTransparent()) continue;
                if (ts.offset_x == 0.0f && ts.offset_y == 0.0f && ts.blur <= 0.0f) continue;

                render::ParagraphLayout shadow_sub = sub;
                if (ts.blur <= 0.5f) {
                    shadow_sub.positioned_runs[0].color_rgba8 = ts.color.rgba8;
                    (void)pctx->self->slug_text_.emitGlyphInstances(
                        shadow_sub,
                        origin_x + ts.offset_x,
                        origin_y + ts.offset_y,
                        DONG_NO_CLIP_INDEX,
                        out_instances,
                        nullptr,
                        false);
                } else {
                    const float sigma = std::clamp(ts.blur * 0.42f, 0.75f, 18.0f);
                    auto scaleAlpha = [&](float weight) noexcept -> uint32_t {
                        const uint8_t a = static_cast<uint8_t>(std::clamp(
                            std::lround(static_cast<float>(ts.color.a()) * weight), 1l, 255l));
                        return DONG_RGBA8(ts.color.r(), ts.color.g(), ts.color.b(), a);
                    };
                    static constexpr float kTwoPi = 6.28318530717958647692f;
                    // Outer halo ring (8 taps)
                    const uint32_t outer_c = scaleAlpha(0.11f);
                    const float r_out = sigma * 1.15f;
                    shadow_sub.positioned_runs[0].color_rgba8 = outer_c;
                    for (int k = 0; k < 8; ++k) {
                        const float ang = static_cast<float>(k) * (kTwoPi / 8.0f);
                        (void)pctx->self->slug_text_.emitGlyphInstances(
                            shadow_sub,
                            origin_x + ts.offset_x + std::cos(ang) * r_out,
                            origin_y + ts.offset_y + std::sin(ang) * r_out,
                            DONG_NO_CLIP_INDEX, out_instances, nullptr, false);
                    }
                    // Inner halo ring (8 taps)
                    const uint32_t inner_c = scaleAlpha(0.16f);
                    const float r_in = sigma * 0.52f;
                    shadow_sub.positioned_runs[0].color_rgba8 = inner_c;
                    for (int k = 0; k < 8; ++k) {
                        const float ang = (static_cast<float>(k) + 0.5f) * (kTwoPi / 8.0f);
                        (void)pctx->self->slug_text_.emitGlyphInstances(
                            shadow_sub,
                            origin_x + ts.offset_x + std::cos(ang) * r_in,
                            origin_y + ts.offset_y + std::sin(ang) * r_in,
                            DONG_NO_CLIP_INDEX, out_instances, nullptr, false);
                    }
                    // Core tap
                    shadow_sub.positioned_runs[0].color_rgba8 = scaleAlpha(0.24f);
                    (void)pctx->self->slug_text_.emitGlyphInstances(
                        shadow_sub,
                        origin_x + ts.offset_x,
                        origin_y + ts.offset_y,
                        DONG_NO_CLIP_INDEX, out_instances, nullptr, false);
                }
            }
        }
    }

    (void)pctx->self->slug_text_.emitGlyphInstances(
        sub,
        origin_x,
        origin_y,
        DONG_NO_CLIP_INDEX,
        out_instances,
        &pctx->node_emojis,
        false);
    out_font_atlas_id = 1u;
    return !out_instances.empty();
}

void DongRenderContextV2Impl::emitTextExtrasCb(void* ctx,
                                               DongNodeHandle text_node,
                                               const render::ParagraphLayout& layout,
                                               float origin_x,
                                               float origin_y,
                                               render::v2::DrawListEmitterV2& emitter) {
    auto* pctx = static_cast<PaintFrameCtx*>(ctx);
    if (!pctx || !pctx->self) return;

    // 1. CSS text-decoration strokes (underline / line-through / overline).
    if (pctx->view && pctx->view->impl.arena().isAlive(text_node)) {
        const DongNodeHandle parent_h = pctx->view->impl.arena().parent(text_node);
        const dom::ComputedStyleCore* pst =
            pctx->view->impl.arena().isAlive(parent_h) ? pctx->view->impl.styleFor(parent_h) : nullptr;
        if (pst && pst->text_decoration != DONG_TEXT_DECO_NONE && !pst->color.isTransparent()) {
            const float fsz = pst->font_size > 0.0f ? pst->font_size : 16.0f;
            const float thick = std::max(1.0f, std::round(fsz * 0.075f));
            const uint32_t col = premultiplyStyleColor(pst->color);
            for (const auto& ln : layout.lines) {
                if (ln.width <= 0.5f) continue;
                const float lx = origin_x + ln.x;
                const float base_y = origin_y + ln.baseline_y;
                if (pst->text_decoration & DONG_TEXT_DECO_UNDERLINE) {
                    emitter.emitRect({lx, base_y + std::max(1.5f, fsz * 0.12f), ln.width, thick}, col);
                }
                if (pst->text_decoration & DONG_TEXT_DECO_LINE_THROUGH) {
                    emitter.emitRect({lx, base_y - fsz * 0.30f, ln.width, thick}, col);
                }
                if (pst->text_decoration & DONG_TEXT_DECO_OVERLINE) {
                    emitter.emitRect({lx, origin_y + ln.y + 1.0f, ln.width, thick}, col);
                }
            }
        }
    }

    // 2. Color emoji bitmap atlas quads.
    if (pctx->node_emojis.empty()) return;

    for (const auto& ed : pctx->node_emojis) {
        auto face = pctx->self->slug_text_.resolveFace(ed.font_handle);
        if (!face) continue;
        const render::EmojiAtlasKey key{
            static_cast<uint32_t>(ed.font_handle), ed.glyph_id, static_cast<uint16_t>(ed.ppem)};
        render::EmojiAtlasEntry entry{};
        if (!pctx->self->emoji_atlas_.find(key, entry)) {
            if (ed.is_colr_paint) {
                if (!pctx->self->emoji_atlas_.getOrInsertColrV1(
                        key, face->hbFont(), ed.glyph_id, ed.ppem, ed.color_rgba8, 0u, entry)) {
                    continue;
                }
            } else {
                render::OwnedHbBlob png =
                    render::FontFaceRegistry::getColorGlyphPng(*face, ed.glyph_id, ed.ppem);
                if (png.empty()) continue;
                if (!pctx->self->emoji_atlas_.getOrInsertPng(key, png.data(), png.size(), entry)) {
                    continue;
                }
            }
        }
        pctx->self->emoji_atlas_.pinEntry(key);
        emitter.emitImage({ed.x, ed.y, ed.width, ed.height},
                          kEmojiAtlasResourceId,
                          {entry.u0, entry.v0, entry.u1, entry.v1},
                          ed.color_rgba8,
                          {},
                          true);
        ++pctx->emoji_draws;
    }
    pctx->node_emojis.clear();
}

void DongRenderContextV2Impl::emitElementExtrasCb(void* ctx,
                                                  DongNodeHandle elem_node,
                                                  const dom::ElementData& elem,
                                                  const dom::ComputedStyleCore& style,
                                                  const render::v2::LayoutBoxV2& box,
                                                  render::v2::RectF shifted_bounds,
                                                  render::v2::DrawListEmitterV2& emitter) {
    auto* pctx = static_cast<PaintFrameCtx*>(ctx);
    if (!pctx || !pctx->self || !pctx->view) return;

    using B = dom::BuiltinAtom;
    const auto& arena = pctx->view->impl.arena();

    // 1. List item markers (<li> / display: list-item).
    if (style.display == DONG_DISPLAY_LIST_ITEM && !style.hasDefaultRare() &&
        style.rare().list_style_type != DONG_LIST_STYLE_NONE && !style.color.isTransparent()) {
        const uint8_t lst = style.rare().list_style_type;
        const bool inside = (style.rare().list_style_position == DONG_LIST_STYLE_INSIDE);
        const float fsz = style.font_size > 0.0f ? style.font_size : 16.0f;
        const uint32_t mcol = premultiplyStyleColor(style.color);
        const float top_y = shifted_bounds.y + box.border[0] + box.padding[0];
        const float cy = top_y + fsz * 0.58f;
        const float anchor_x = inside
            ? (shifted_bounds.x + box.border[3] + box.padding[3] + 6.0f)
            : (shifted_bounds.x - std::max(12.0f, fsz * 0.75f));

        if (lst == DONG_LIST_STYLE_DISC || lst == DONG_LIST_STYLE_CIRCLE) {
            const float r = std::max(2.2f, fsz * 0.16f);
            emitter.emitRoundedRect({anchor_x - r, cy - r, r * 2.0f, r * 2.0f},
                                    mcol, {r, r, r, r},
                                    lst == DONG_LIST_STYLE_CIRCLE ? 1.2f : 0.0f);
        } else if (lst == DONG_LIST_STYLE_SQUARE) {
            const float sz = std::max(4.4f, fsz * 0.30f);
            emitter.emitRect({anchor_x - sz * 0.5f, cy - sz * 0.5f, sz, sz}, mcol);
        } else {
            int item_idx = 1;
            const DongNodeHandle parent_h = arena.parent(elem_node);
            if (arena.isAlive(parent_h)) {
                std::string_view start_v;
                if (const DongAtomId start_a = arena.atoms().find("start");
                    start_a != DONG_ATOM_INVALID &&
                    arena.getAttr(parent_h, start_a, &start_v) == DONG_RESULT_OK) {
                    int parsed = std::atoi(std::string(start_v).c_str());
                    if (parsed != 0) item_idx = parsed;
                }
                for (DongNodeHandle s = arena.firstChild(parent_h);
                     arena.isAlive(s) && s.index != elem_node.index;
                     s = arena.nextSibling(s)) {
                    const dom::ElementData* se = arena.getElement(s);
                    const dom::ComputedStyleCore* ss = se ? pctx->view->impl.styleFor(s) : nullptr;
                    if (ss && ss->display == DONG_DISPLAY_LIST_ITEM) ++item_idx;
                }
            }
            const std::string marker = formatListMarkerText(lst, item_idx);
            const render::FontHandle fh = pctx->self->resolveFontHandle(style, arena.atoms());
            if (!marker.empty() && fh != render::kInvalidFontHandle) {
                render::InlineSpanInput span{};
                span.utf8_text = marker;
                span.font_handle = fh;
                span.color_rgba8 = style.color.rgba8;
                span.font_size = fsz;
                render::ParagraphStyle ps{};
                ps.base_font_size_px = fsz;
                ps.fallback_font_handle = pctx->self->default_font_handle_;
                ps.white_space = render::WhiteSpaceMode::Nowrap;
                render::PreparedParagraph prep{};
                if (render::prepareParagraph(ps, &span, 1u,
                                             &render::slug::SlugTextSystemV2::textShaperCallback,
                                             &pctx->self->slug_text_, prep)) {
                    render::ParagraphLayout lay{};
                    render::layoutParagraph(prep, 200.0f, lay);
                    const float mx = inside
                        ? (shifted_bounds.x + box.border[3] + box.padding[3])
                        : (shifted_bounds.x - lay.content_width - 6.0f);
                    std::vector<DongSlugGlyphInstanceV2> glyphs;
                    (void)pctx->self->slug_text_.emitGlyphInstances(
                        lay, mx, top_y, DONG_NO_CLIP_INDEX, glyphs, nullptr, false);
                    if (!glyphs.empty()) {
                        emitter.emitGlyphRun({mx, top_y, std::max(1.0f, lay.content_width),
                                              std::max(1.0f, lay.content_height)},
                                             1u, glyphs.data(), static_cast<uint32_t>(glyphs.size()));
                    }
                }
            }
        }
    }

    // 1b. <summary> disclosure indicator (▸ when closed, ▾ when parent <details> is open).
    if (elem.tag == static_cast<DongAtomId>(B::Summary) && !style.color.isTransparent()) {
        bool det_open = false;
        const DongNodeHandle parent_h = arena.parent(elem_node);
        if (const dom::ElementData* pe = arena.getElement(parent_h);
            pe && pe->tag == static_cast<DongAtomId>(B::Details)) {
            det_open = (pe->state_flags & dom::kElemStateOpen) != 0u;
        }
        const uint32_t tri_col = premultiplyStyleColor(style.color);
        const float style_pad_l = style.padding[3].isPx() ? style.padding[3].value() : 0.0f;
        const float gx = shifted_bounds.x + box.border[3] + style_pad_l + 3.0f;
        const float gy = shifted_bounds.y + box.border[0] + box.padding[0] +
                         std::max(0.0f, (style.font_size > 0.0f ? style.font_size : 16.0f) * 0.55f - 4.0f);
        if (det_open) {
            // Downward triangle ▾
            emitter.emitRect({gx, gy + 1.0f, 9.0f, 1.8f}, tri_col);
            emitter.emitRect({gx + 1.5f, gy + 2.8f, 6.0f, 1.8f}, tri_col);
            emitter.emitRect({gx + 3.0f, gy + 4.6f, 3.0f, 1.8f}, tri_col);
            emitter.emitRect({gx + 4.0f, gy + 6.4f, 1.0f, 1.2f}, tri_col);
        } else {
            // Rightward triangle ▸
            emitter.emitRect({gx + 1.0f, gy, 1.8f, 9.0f}, tri_col);
            emitter.emitRect({gx + 2.8f, gy + 1.5f, 1.8f, 6.0f}, tri_col);
            emitter.emitRect({gx + 4.6f, gy + 3.0f, 1.8f, 3.0f}, tri_col);
            emitter.emitRect({gx + 6.4f, gy + 4.0f, 1.2f, 1.0f}, tri_col);
        }
    }

    const bool is_input = (elem.tag == static_cast<DongAtomId>(B::Input));
    const bool is_ta = (elem.tag == static_cast<DongAtomId>(B::Textarea));
    const bool is_select = (elem.tag == static_cast<DongAtomId>(B::Select));
    if (!is_input && !is_ta && !is_select) return;

    if (is_input) {
        std::string_view itype;
        (void)arena.getAttr(elem_node, static_cast<DongAtomId>(B::Type), &itype);
        itype = trimView(itype);
        if (eqCI(itype, "checkbox") || eqCI(itype, "radio")) {
            if ((elem.state_flags & dom::kElemStateChecked) != 0u) {
                const float inset = std::max(3.0f, std::min(shifted_bounds.w, shifted_bounds.h) * 0.22f);
                const render::v2::RectF inner{
                    shifted_bounds.x + inset, shifted_bounds.y + inset,
                    std::max(1.0f, shifted_bounds.w - inset * 2.0f),
                    std::max(1.0f, shifted_bounds.h - inset * 2.0f),
                };
                const float r = eqCI(itype, "radio") ? (inner.w * 0.5f) : 2.0f;
                const uint32_t fill = premultiplyStyleColor(
                    style.color.isTransparent() ? dom::StyleColor::fromRgba(0x1E, 0x88, 0xE5, 0xFF) : style.color);
                emitter.emitRoundedRect(inner, fill, {r, r, r, r});
            }
            return;
        }
        if (eqCI(itype, "hidden")) return;
    }

    const float pad_l = box.border[3] + box.padding[3];
    const float pad_t = box.border[0] + box.padding[0];
    const float pad_r = box.border[1] + box.padding[1];
    const float pad_b = box.border[2] + box.padding[2];
    const render::v2::RectF content_rect{
        shifted_bounds.x + pad_l,
        shifted_bounds.y + pad_t,
        std::max(1.0f, shifted_bounds.w - pad_l - pad_r),
        std::max(1.0f, shifted_bounds.h - pad_t - pad_b),
    };

    std::string display_text;
    bool is_placeholder = false;

    if (is_select) {
        // Show selected <option> label (or first <option> child).
        const DongAtomId opt_tag = static_cast<DongAtomId>(B::Option);
        const DongAtomId sel_attr = arena.atoms().find("selected");
        DongNodeHandle chosen = DONG_NODE_HANDLE_INVALID;
        for (DongNodeHandle c = arena.firstChild(elem_node); arena.isAlive(c); c = arena.nextSibling(c)) {
            const dom::ElementData* ce = arena.getElement(c);
            if (!ce || ce->tag != opt_tag) continue;
            if (!arena.isAlive(chosen)) chosen = c;
            std::string_view sv;
            if (sel_attr != DONG_ATOM_INVALID && arena.getAttr(c, sel_attr, &sv) == DONG_RESULT_OK) {
                chosen = c;
                break;
            }
        }
        if (arena.isAlive(chosen)) {
            display_text = pctx->view->impl.collectTextContent(chosen);
        }
    } else {
        std::string_view val_v;
        if (arena.getAttr(elem_node, static_cast<DongAtomId>(B::Value), &val_v) == DONG_RESULT_OK &&
            !val_v.empty()) {
            display_text.assign(val_v);
        } else if (is_ta) {
            display_text = pctx->view->impl.collectTextContent(elem_node);
        }
        if (display_text.empty()) {
            std::string_view ph_v;
            if (const DongAtomId ph_atom = arena.atoms().find("placeholder");
                ph_atom != DONG_ATOM_INVALID &&
                arena.getAttr(elem_node, ph_atom, &ph_v) == DONG_RESULT_OK && !ph_v.empty()) {
                display_text.assign(ph_v);
                is_placeholder = true;
            }
        } else if (is_input) {
            std::string_view itype;
            (void)arena.getAttr(elem_node, static_cast<DongAtomId>(B::Type), &itype);
            if (eqCI(trimView(itype), "password")) {
                size_t cps = 0;
                for (size_t i = 0; i < display_text.size(); ++i) {
                    if ((static_cast<uint8_t>(display_text[i]) & 0xC0u) != 0x80u) ++cps;
                }
                display_text.clear();
                display_text.reserve(cps * 3u);
                for (size_t i = 0; i < cps; ++i) display_text.append("\xE2\x80\xA2");
            }
        }
    }

    const bool show_caret =
        (is_input || is_ta) &&
        (elem.state_flags & dom::kElemStateFocus) != 0u &&
        (elem.state_flags & (dom::kElemStateDisabled | dom::kElemStateReadonly)) == 0u;
    if (display_text.empty() && !show_caret && !is_select) return;

    const render::FontHandle fh = pctx->self->resolveFontHandle(style, arena.atoms());
    if (fh == render::kInvalidFontHandle) return;
    const float fsz = style.font_size > 0.0f ? style.font_size : 14.0f;
    dom::StyleColor text_col = style.color;
    if (is_placeholder) {
        const uint8_t a = static_cast<uint8_t>(std::max<int>(90, static_cast<int>(text_col.a()) / 2));
        text_col = dom::StyleColor::fromRgba(text_col.r(), text_col.g(), text_col.b(), a);
    }
    const uint32_t premul_col = premultiplyStyleColor(text_col);

    emitter.pushClipRect(content_rect);
    float caret_x = content_rect.x;
    float caret_y = content_rect.y + std::max(0.0f, (content_rect.h - fsz * 1.15f) * 0.5f);
    float caret_h = std::min(content_rect.h, fsz * 1.15f);

    if (!display_text.empty()) {
        render::InlineSpanInput span{};
        span.style_run_id = 0u;
        span.utf8_text = display_text;
        span.font_handle = fh;
        span.color_rgba8 = text_col.rgba8;
        span.font_size = fsz;

        render::ParagraphStyle ps{};
        ps.base_font_size_px = fsz;
        ps.fallback_font_handle = pctx->self->default_font_handle_;
        ps.white_space = is_ta ? render::WhiteSpaceMode::PreWrap : render::WhiteSpaceMode::Nowrap;
        ps.text_align = mapTextAlign(style.text_align);
        ps.ellipsis_color_rgba8 = text_col.rgba8;

        render::PreparedParagraph prep{};
        if (render::prepareParagraph(
                ps, &span, 1u,
                &render::slug::SlugTextSystemV2::textShaperCallback,
                &pctx->self->slug_text_, prep)) {
            render::ParagraphLayout lay{};
            const float wrap_w = is_ta ? content_rect.w : 100000.0f;
            render::layoutParagraph(prep, wrap_w, lay);

            const float tx = content_rect.x;
            const float ty = is_ta
                                 ? content_rect.y
                                 : (content_rect.y + std::max(0.0f, (content_rect.h - lay.content_height) * 0.5f));

            // Helper to measure single-line prefix advance up to a UTF-8 byte index for caret/selection.
            auto measurePrefixX = [&](size_t byte_idx) -> float {
                if (byte_idx == 0u || is_placeholder) return tx;
                const size_t clamped = std::min(byte_idx, display_text.size());
                if (clamped >= display_text.size()) return tx + lay.content_width;
                render::InlineSpanInput pspan = span;
                pspan.utf8_text = std::string_view(display_text.data(), clamped);
                render::PreparedParagraph pprep{};
                if (!render::prepareParagraph(ps, &pspan, 1u,
                                              &render::slug::SlugTextSystemV2::textShaperCallback,
                                              &pctx->self->slug_text_, pprep)) {
                    return tx + lay.content_width;
                }
                render::ParagraphLayout play{};
                render::layoutParagraph(pprep, wrap_w, play);
                return tx + play.content_width;
            };

            // Paint blue selection highlight behind text when focused <input>/<textarea> has active selection.
            size_t sel_caret = display_text.size();
            size_t sel_anchor = display_text.size();
            const bool has_focus_sel =
                show_caret && !is_placeholder &&
                pctx->view->impl.focusedTextSelection(elem_node, sel_caret, sel_anchor);
            if (has_focus_sel && sel_caret != sel_anchor) {
                const size_t lo = std::min(sel_caret, sel_anchor);
                const size_t hi = std::max(sel_caret, sel_anchor);
                const float sx0 = measurePrefixX(lo);
                const float sx1 = measurePrefixX(hi);
                if (sx1 > sx0 + 0.5f) {
                    const float sh = std::min(content_rect.h, std::max(fsz, lay.content_height));
                    emitter.emitRect({sx0, ty, sx1 - sx0, sh},
                                     premultiplyStyleColor(dom::StyleColor::fromRgba(0x33, 0x90, 0xFF, 0x5C)));
                }
            }

            std::vector<DongSlugGlyphInstanceV2> glyphs;
            std::vector<render::slug::ColorEmojiDrawV2> emojis;
            (void)pctx->self->slug_text_.emitGlyphInstances(lay, tx, ty, DONG_NO_CLIP_INDEX, glyphs, &emojis, false);
            if (!glyphs.empty()) {
                const render::v2::RectF gb{tx, ty, std::max(1.0f, lay.content_width),
                                           std::max(1.0f, lay.content_height)};
                emitter.emitGlyphRun(gb, 1u, glyphs.data(), static_cast<uint32_t>(glyphs.size()));
            }
            if (!is_placeholder) {
                if (is_ta && !lay.lines.empty()) {
                    const auto& last = lay.lines.back();
                    caret_x = tx + last.x + last.width + 1.0f;
                    caret_y = ty + last.y;
                    caret_h = std::max(fsz, last.height);
                } else {
                    caret_x = (has_focus_sel ? measurePrefixX(sel_caret) : (tx + lay.content_width)) + 1.0f;
                    caret_y = ty;
                    caret_h = std::min(content_rect.h, std::max(fsz, lay.content_height));
                }
            }
        }
    }

    if (show_caret) {
        const float cx = std::min(caret_x, content_rect.x + std::max(0.0f, content_rect.w - 2.0f));
        emitter.emitRect({cx, caret_y, 1.5f, std::max(8.0f, caret_h)},
                         premultiplyStyleColor(style.color));
    }
    if (is_select) {
        const float ax = shifted_bounds.x + shifted_bounds.w - std::max(14.0f, pad_r + 6.0f);
        const float ay = shifted_bounds.y + shifted_bounds.h * 0.5f - 2.0f;
        emitter.emitRect({ax, ay, 8.0f, 1.5f}, premul_col);
        emitter.emitRect({ax + 1.5f, ay + 2.0f, 5.0f, 1.5f}, premul_col);
        emitter.emitRect({ax + 3.0f, ay + 4.0f, 2.0f, 1.5f}, premul_col);
    }
    emitter.popClip();
}

gpu_backend::v2::DongGpuHandleV2 DongRenderContextV2Impl::resolveTextureCb(void* user_data,
                                                                           uint32_t resource_id) {
    auto* self = static_cast<DongRenderContextV2Impl*>(user_data);
    if (!self || resource_id == 0u) return gpu_backend::v2::kInvalidGpuHandleV2;
    if (auto it = self->res_id_to_gpu_tex_.find(resource_id); it != self->res_id_to_gpu_tex_.end()) {
        return it->second;
    }
    return gpu_backend::v2::kInvalidGpuHandleV2;
}

void DongRenderContextV2Impl::syncViewFontFaces(DongView* view, ViewRenderState& vstate) {
    if (!view) return;
    const uint64_t epoch = view->impl.fontFacesEpoch();
    if (vstate.synced_font_faces_epoch == epoch) return;
    vstate.synced_font_faces_epoch = epoch;

    const auto& faces = view->impl.fontFaces();
    if (faces.empty()) return;

    const std::string_view res_root = view->impl.resourceRoot();
    bool added_any = false;
    for (const dom::FontFaceRuleV2& ff : faces) {
        if (ff.family.empty() || ff.src_url.empty()) continue;
        std::string full_path = ff.src_url;
        const bool is_abs = (!full_path.empty() && full_path.front() == '/') ||
                            (full_path.size() >= 2 && full_path[1] == ':');
        if (!is_abs && !res_root.empty()) {
            std::string joined(res_root);
            if (joined.back() != '/' && joined.back() != '\\') joined.push_back('/');
            joined.append(full_path);
            full_path = std::move(joined);
        }
        const std::string cache_key =
            ff.family + "|" + std::to_string(ff.weight) + "|" + (ff.italic ? "1|" : "0|") + full_path;
        if (loaded_font_faces_.find(cache_key) != loaded_font_faces_.end()) continue;

        std::ifstream ifs(full_path, std::ios::binary | std::ios::ate);
        if (!ifs.is_open()) {
            loaded_font_faces_[cache_key] = 0u;
            continue;
        }
        const std::streamsize sz = ifs.tellg();
        if (sz <= 0 || sz > 64 * 1024 * 1024) {
            loaded_font_faces_[cache_key] = 0u;
            continue;
        }
        std::vector<uint8_t> bytes(static_cast<size_t>(sz));
        ifs.seekg(0, std::ios::beg);
        if (!ifs.read(reinterpret_cast<char*>(bytes.data()), sz)) {
            loaded_font_faces_[cache_key] = 0u;
            continue;
        }
        const size_t n = font_resolver_.addCustomFontMemory(
            ff.family, bytes.data(), bytes.size(), ff.weight, ff.italic);
        loaded_font_faces_[cache_key] = (n > 0) ? 1u : 0u;
        if (n > 0) added_any = true;
    }
    if (added_any) {
        font_handle_cache_.clear();
        vstate.text_cache.clear();
        view->impl.markLayoutDirty();
    }
}

DongResult DongRenderContextV2Impl::renderView(DongView* view,
                                               DongRenderTargetV2 target,
                                               const float clear_rgba[4],
                                               bool clear,
                                               DongRenderFrameStatsV2* out_stats) {
    if (!initialized_ || !view) return DONG_RESULT_ERR_INVALID_ARG;
    if (target == DONG_INVALID_RENDER_TARGET_V2) return DONG_RESULT_ERR_INVALID_HANDLE;

    // Auto-attach view if caller did not explicitly call dong_render_ctx_v2_attach_view.
    if (view_states_.find(view) == view_states_.end()) {
        attachView(view);
    }
    ViewRenderState& vstate = view_states_[view];

    uint32_t target_w = view->impl.viewportWidth();
    uint32_t target_h = view->impl.viewportHeight();
    if (auto it = targets_.find(target); it != targets_.end()) {
        target_w = it->second.width;
        target_h = it->second.height;
    }

    // Begin frame pinning on atlases BEFORE layout/paint so active-frame images/emojis
    // are never evicted mid-frame.
    const uint64_t frame_id = ++frame_counter_;
    emoji_atlas_.beginFrame(frame_id);
    image_atlas_.beginFrame(frame_id);
    slug_text_.slugCache().beginFrame(frame_id);

    // Register any @font-face rules declared by this view's stylesheets before text shaping.
    syncViewFontFaces(view, vstate);

    // Ensure styles & layout are up to date (populates ParagraphLayoutCache during measure).
    if (view->impl.isStylesDirty() || view->impl.isLayoutDirty()) {
        vstate.text_hash_by_slot.clear();
        vstate.text_avail_by_slot.clear();
        const DongResult lr = view->impl.computeLayout();
        if (lr != DONG_RESULT_OK) return lr;

        // Reconcile any text node whose last measure probe differed from Taffy's final box width
        // (e.g. a MIN_CONTENT probe during flexbox sizing). Reuses the already-shaped
        // PreparedParagraph with 0 additional HarfBuzz shaping passes.
        std::vector<uint32_t> measured_slots;
        measured_slots.reserve(vstate.text_hash_by_slot.size());
        for (const auto& [slot, h] : vstate.text_hash_by_slot) {
            (void)h;
            measured_slots.push_back(slot);
        }
        const float nan_f = std::numeric_limits<float>::quiet_NaN();
        for (uint32_t slot : measured_slots) {
            const DongNodeHandle h = view->impl.arena().handleBySlot(slot);
            const DongViewV2::AbsBox* ab = view->impl.absBoxFor(h);
            if (!ab || ab->w <= 0.0f) continue;
            auto ait = vstate.text_avail_by_slot.find(slot);
            if (ait != vstate.text_avail_by_slot.end() && std::fabs(ait->second - ab->w) > 0.5f) {
                float dw = 0.0f, dh = 0.0f;
                measureTrampoline(this, view, h, ab->w, nan_f, ab->w, nan_f,
                                  DONG_TAFFY_AVAILABLE_DEFINITE, DONG_TAFFY_AVAILABLE_MAX_CONTENT,
                                  &dw, &dh);
            }
        }
    }

    // Upload any new decoded <video> frames to GPU planes before painting.
    uploadViewVideoFrames(view, vstate);

    // Paint DOM tree into DisplayListV2 (0 shaping calls; read-only ParagraphLayoutCache lookup).
    display_list_.reset();
    render::v2::DrawListEmitterV2 emitter(display_list_);

    emitCanvasBackground(view->impl, target_w, target_h, emitter);

    PaintFrameCtx pctx{};
    pctx.self = this;
    pctx.view = view;
    pctx.view_state = &vstate;

    render::v2::PainterV2Input pin{};
    pin.arena = &view->impl.arena();
    pin.styles = view->impl.stylesData();
    pin.style_count = view->impl.stylesCount();
    pin.root = view->impl.rootHandle();
    pin.text_cache = &vstate.text_cache;
    pin.viewport = {0.0f, 0.0f, static_cast<float>(target_w), static_cast<float>(target_h)};
    pin.draw_overlay_scrollbars = true;
    pin.use_stacking_order = true;
    pin.top_layer_dialog = view->impl.modalDialog();
    pin.top_layer_backdrop_rgba8 = view->impl.modalBackdropRgba8();
    if (const DongViewV2::AbsBox* rb = view->impl.absBoxFor(pin.root)) {
        const dom::ComputedStyleCore* rst = view->impl.styleFor(pin.root);
        const bool root_explicit_scroll =
            rst && (rst->overflow_x == DONG_OVERFLOW_SCROLL || rst->overflow_x == DONG_OVERFLOW_AUTO ||
                    rst->overflow_y == DONG_OVERFLOW_SCROLL || rst->overflow_y == DONG_OVERFLOW_AUTO);
        if (!root_explicit_scroll) {
            pin.root_scroll_x = rb->scroll_x;
            pin.root_scroll_y = rb->scroll_y;
        }
    }
    pin.layout_lookup = &DongRenderContextV2Impl::layoutLookupCb;
    pin.layout_ctx = &pctx;
    pin.resolve_image = &DongRenderContextV2Impl::resolveImageCb;
    pin.image_ctx = &pctx;
    pin.resolve_video = &DongRenderContextV2Impl::resolveVideoCb;
    pin.video_ctx = &pctx;
    pin.text_hash_lookup = &DongRenderContextV2Impl::textHashLookupCb;
    pin.text_hash_ctx = &pctx;
    pin.resolve_glyphs = &DongRenderContextV2Impl::resolveGlyphsCb;
    pin.glyph_ctx = &pctx;
    pin.emit_text_extras = &DongRenderContextV2Impl::emitTextExtrasCb;
    pin.text_extras_ctx = &pctx;
    pin.emit_element_extras = &DongRenderContextV2Impl::emitElementExtrasCb;
    pin.element_extras_ctx = &pctx;
    pin.emit_top_layer = &DongRenderContextV2Impl::emitTopLayerCb;
    pin.top_layer_ctx = &pctx;

    render::v2::PainterV2Output pout{};
    if (view->impl.arena().isAlive(pin.root)) {
        painter_.paint(pin, display_list_, &pout);
    }

    // Emit SceneGraph nodes and DirectDraw quads/text attached to the view.
    emitSceneNodes(view->impl, emitter);
    emitDirectDrawQuads(view->impl, emitter);
    emitDirectDrawTexts(view->impl, emitter);

    // Upload any dirty EmojiAtlas / ImageAtlas rows & new standalone textures to GPU.
    flushPendingAtlasAndImageUploads();

    // Compile DisplayListV2 -> GPUCommandStreamV2 and execute via GpuDriverV2.
    batch_compiler_.compile(display_list_, gpu_stream_);

    static constexpr float kDefaultClear[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    const float* eff_clear = clear_rgba ? clear_rgba : kDefaultClear;

    if (!driver_.renderFrameOffscreen(gpu_stream_,
                                      &slug_text_.slugCache(),
                                      target,
                                      target_w,
                                      target_h,
                                      eff_clear,
                                      clear)) {
        return DONG_RESULT_ERR_INTERNAL;
    }

    view->impl.clearDirty();

    if (out_stats) {
        const auto& ds = driver_.lastFrameStats();
        out_stats->render_passes = ds.render_passes;
        out_stats->uber_draws = ds.uber_draws;
        out_stats->slug_draws = ds.slug_draws;
        out_stats->layer_composites = ds.layer_composites;
        out_stats->slug_bytes_uploaded = ds.slug_bytes_uploaded;
        out_stats->shaping_passes = vstate.text_cache.stats().shaping_passes;
        out_stats->emoji_draws = pctx.emoji_draws;
        out_stats->image_draws = pctx.image_draws;
    }
    return DONG_RESULT_OK;
}

DongResult DongRenderContextV2Impl::readbackRgba(DongRenderTargetV2 target,
                                                 uint8_t* out_rgba,
                                                 size_t capacity_bytes,
                                                 uint32_t* out_width,
                                                 uint32_t* out_height) {
    if (!initialized_ || !out_width || !out_height) return DONG_RESULT_ERR_INVALID_ARG;
    if (target == DONG_INVALID_RENDER_TARGET_V2) return DONG_RESULT_ERR_INVALID_HANDLE;

#if defined(DONG_ENABLE_VULKAN)
    if (!vk_ops_) return DONG_RESULT_ERR_NOT_IMPLEMENTED;
    uint32_t w = 0, h = 0;
    if (!vk_ops_->readbackTextureRGBA8(target, readback_scratch_, w, h) || w == 0 || h == 0) {
        return DONG_RESULT_ERR_INTERNAL;
    }
    *out_width = w;
    *out_height = h;
    const size_t required = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
    if (!out_rgba || capacity_bytes < required) {
        return DONG_RESULT_ERR_BUFFER_TOO_SMALL;
    }
    std::memcpy(out_rgba, readback_scratch_.data(), required);
    return DONG_RESULT_OK;
#else
    (void)out_rgba;
    (void)capacity_bytes;
    return DONG_RESULT_ERR_NOT_IMPLEMENTED;
#endif
}

DongResult DongRenderContextV2Impl::saveBmp(DongRenderTargetV2 target, const char* path) {
    if (!initialized_ || !path || !path[0]) return DONG_RESULT_ERR_INVALID_ARG;
    if (target == DONG_INVALID_RENDER_TARGET_V2) return DONG_RESULT_ERR_INVALID_HANDLE;

#if defined(DONG_ENABLE_VULKAN)
    if (!vk_ops_) return DONG_RESULT_ERR_NOT_IMPLEMENTED;
    uint32_t w = 0, h = 0;
    if (!vk_ops_->readbackTextureRGBA8(target, readback_scratch_, w, h) || w == 0 || h == 0) {
        return DONG_RESULT_ERR_INTERNAL;
    }
    unpremultiplyRgba8(readback_scratch_);
    return writeBmp32TopDown(path, w, h, readback_scratch_.data())
               ? DONG_RESULT_OK
               : DONG_RESULT_ERR_INTERNAL;
#else
    return DONG_RESULT_ERR_NOT_IMPLEMENTED;
#endif
}

DongResult DongRenderContextV2Impl::savePng(DongRenderTargetV2 target, const char* path) {
    if (!initialized_ || !path || !path[0]) return DONG_RESULT_ERR_INVALID_ARG;
    if (target == DONG_INVALID_RENDER_TARGET_V2) return DONG_RESULT_ERR_INVALID_HANDLE;

#if defined(DONG_ENABLE_VULKAN)
    if (!vk_ops_) return DONG_RESULT_ERR_NOT_IMPLEMENTED;
    uint32_t w = 0, h = 0;
    if (!vk_ops_->readbackTextureRGBA8(target, readback_scratch_, w, h) || w == 0 || h == 0) {
        return DONG_RESULT_ERR_INTERNAL;
    }
    unpremultiplyRgba8(readback_scratch_);
    return writePngRgba8(path, w, h, readback_scratch_.data())
               ? DONG_RESULT_OK
               : DONG_RESULT_ERR_INTERNAL;
#else
    return DONG_RESULT_ERR_NOT_IMPLEMENTED;
#endif
}

} // namespace dong::core

// ============================================================================
// Public C11 ABI exports (dong_render_v2.h)
// ============================================================================

extern "C" {

DONG_API DongRenderContextV2* dong_render_ctx_v2_create_vulkan(
    const DongRenderCtxVulkanConfigV2* config) {
    auto* ctx = new (std::nothrow) DongRenderContextV2();
    if (!ctx) return nullptr;
    if (!ctx->impl.initVulkan(config)) {
        delete ctx;
        return nullptr;
    }
    return ctx;
}

DONG_API void dong_render_ctx_v2_destroy(DongRenderContextV2* ctx) {
    delete ctx;
}

DONG_API const char* dong_render_ctx_v2_device_name(const DongRenderContextV2* ctx) {
    if (!ctx) return "";
    return ctx->impl.deviceName();
}

DONG_API void* dong_render_ctx_v2_get_vulkan_ops(DongRenderContextV2* ctx) {
    if (!ctx) return nullptr;
    return ctx->impl.vulkanOpsRaw();
}

DONG_API DongResult dong_render_ctx_v2_attach_view(DongRenderContextV2* ctx, DongView* view) {
    if (!ctx || !view) return DONG_RESULT_ERR_INVALID_ARG;
    return ctx->impl.attachView(view);
}

DONG_API DongResult dong_render_ctx_v2_detach_view(DongRenderContextV2* ctx, DongView* view) {
    if (!ctx || !view) return DONG_RESULT_ERR_INVALID_ARG;
    return ctx->impl.detachView(view);
}

DONG_API DongRenderTargetV2 dong_render_ctx_v2_create_target(DongRenderContextV2* ctx,
                                                             uint32_t width,
                                                             uint32_t height) {
    if (!ctx) return DONG_INVALID_RENDER_TARGET_V2;
    return ctx->impl.createTarget(width, height, false);
}

DONG_API DongRenderTargetV2 dong_render_ctx_v2_create_target_mipmapped(DongRenderContextV2* ctx,
                                                                       uint32_t width,
                                                                       uint32_t height) {
    if (!ctx) return DONG_INVALID_RENDER_TARGET_V2;
    return ctx->impl.createTarget(width, height, true);
}

DONG_API void dong_render_ctx_v2_destroy_target(DongRenderContextV2* ctx,
                                                DongRenderTargetV2 target) {
    if (!ctx) return;
    ctx->impl.destroyTarget(target);
}

DONG_API DongResult dong_render_ctx_v2_render_view(DongRenderContextV2* ctx,
                                                   DongView* view,
                                                   DongRenderTargetV2 target,
                                                   const float clear_rgba[4],
                                                   DongBool clear,
                                                   DongRenderFrameStatsV2* out_stats) {
    if (!ctx || !view) return DONG_RESULT_ERR_INVALID_ARG;
    return ctx->impl.renderView(view, target, clear_rgba, clear != 0, out_stats);
}

DONG_API DongResult dong_render_ctx_v2_readback_rgba(DongRenderContextV2* ctx,
                                                     DongRenderTargetV2 target,
                                                     uint8_t* out_rgba,
                                                     size_t capacity_bytes,
                                                     uint32_t* out_width,
                                                     uint32_t* out_height) {
    if (!ctx) return DONG_RESULT_ERR_INVALID_ARG;
    return ctx->impl.readbackRgba(target, out_rgba, capacity_bytes, out_width, out_height);
}

DONG_API DongResult dong_render_ctx_v2_save_bmp(DongRenderContextV2* ctx,
                                                DongRenderTargetV2 target,
                                                const char* path) {
    if (!ctx) return DONG_RESULT_ERR_INVALID_ARG;
    return ctx->impl.saveBmp(target, path);
}

DONG_API DongResult dong_render_ctx_v2_save_png(DongRenderContextV2* ctx,
                                                DongRenderTargetV2 target,
                                                const char* path) {
    if (!ctx) return DONG_RESULT_ERR_INVALID_ARG;
    return ctx->impl.savePng(target, path);
}

} // extern "C"
