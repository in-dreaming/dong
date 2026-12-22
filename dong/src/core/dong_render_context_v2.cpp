#include "dong_render_context_v2.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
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
        return face && face->metrics().has_color_png;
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
    view->impl.markLayoutDirty();
    return DONG_RESULT_OK;
}

DongResult DongRenderContextV2Impl::detachView(DongView* view) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    view->impl.setMeasureCallback(nullptr, nullptr);
    view_states_.erase(view);
    return DONG_RESULT_OK;
}

DongRenderTargetV2 DongRenderContextV2Impl::createTarget(uint32_t width, uint32_t height) {
    if (!initialized_ || width == 0 || height == 0) {
        return DONG_INVALID_RENDER_TARGET_V2;
    }
#if defined(DONG_ENABLE_VULKAN)
    if (!vk_ops_) return DONG_INVALID_RENDER_TARGET_V2;
    const gpu_backend::v2::DongGpuHandleV2 h =
        vk_ops_->createOffscreenTarget(width, height, gpu_backend::v2::DongGpuTextureFormatV2::RGBA8_UNORM);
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
                canvas_st = findStyledCanvasSource(c);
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
        std::vector<DongGradientStopV2> stops;
        stops.reserve(rare.gradient_stops.size());
        for (const auto& s : rare.gradient_stops) {
            DongGradientStopV2 ds{};
            unpackPremulRgba8(premultiplyStyleColor(s.color), ds.color);
            ds.pos = s.position;
            stops.push_back(ds);
        }
        const uint8_t flags = rare.gradient_repeating ? render::v2::kItemFlagRepeating : 0u;
        constexpr float kPi = 3.14159265358979323846f;
        switch (rare.gradient_kind) {
            case dom::GradientKind::Radial:
                emitter.emitRadialGradient(vp_rect, {}, rare.gradient_cx, rare.gradient_cy,
                                           rare.gradient_rx, rare.gradient_ry,
                                           stops.data(), static_cast<uint32_t>(stops.size()), flags);
                break;
            case dom::GradientKind::Conic:
                emitter.emitConicGradient(vp_rect, {}, rare.gradient_angle_deg * (kPi / 180.0f),
                                          rare.gradient_cx, rare.gradient_cy,
                                          stops.data(), static_cast<uint32_t>(stops.size()), flags);
                break;
            case dom::GradientKind::Linear:
            case dom::GradientKind::None:
            default:
                emitter.emitLinearGradient(vp_rect, {}, rare.gradient_angle_deg * (kPi / 180.0f),
                                           stops.data(), static_cast<uint32_t>(stops.size()), flags);
                break;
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

    // Use the widest laid-out line width rather than lay->content_width (which includes
    // text-align: center/right x offsets and would otherwise inflate shrink-to-fit boxes).
    float widest_line = 0.0f;
    for (const auto& ln : lay->lines) {
        widest_line = std::max(widest_line, ln.width);
    }
    *out_width = std::ceil(widest_line);
    *out_height = std::ceil(lay->content_height);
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

    // Apply object-fit (for <img>) or background-size (cover / contain) aspect fitting.
    const DongViewV2::AbsBox* ab = pctx->view->impl.absBoxFor(node);
    if (ab && ab->w > 0.0f && ab->h > 0.0f && info.width > 0u && info.height > 0u) {
        enum class FitMode { Fill, Cover, Contain };
        FitMode mode = FitMode::Fill;
        if (is_img_elem && !style.hasDefaultRare()) {
            if (style.rare().object_fit == DONG_OBJECT_FIT_COVER) mode = FitMode::Cover;
            else if (style.rare().object_fit == DONG_OBJECT_FIT_CONTAIN ||
                     style.rare().object_fit == DONG_OBJECT_FIT_SCALE_DOWN) {
                mode = FitMode::Contain;
            }
        } else if (!is_img_elem && !style.hasDefaultRare() &&
                   style.rare().background_size != DONG_ATOM_INVALID) {
            const std::string_view sz = arena.atoms().resolve(style.rare().background_size);
            if (eqCI(sz, "cover")) mode = FitMode::Cover;
            else if (eqCI(sz, "contain")) mode = FitMode::Contain;
        }

        const float box_aspect = ab->w / ab->h;
        const float img_aspect = static_cast<float>(info.width) / static_cast<float>(info.height);
        if (mode == FitMode::Cover && std::fabs(box_aspect - img_aspect) > 1e-3f) {
            const float u_span = info.u1 - info.u0;
            const float v_span = info.v1 - info.v0;
            if (img_aspect > box_aspect) {
                // Crop horizontally
                const float keep = box_aspect / img_aspect;
                const float trim = (1.0f - keep) * 0.5f;
                out_image.uv.u0 = info.u0 + u_span * trim;
                out_image.uv.u1 = info.u1 - u_span * trim;
            } else {
                // Crop vertically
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

    ++pctx->image_draws;
    return true;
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

    // Emit optional parent text-shadow behind foreground glyphs (zero extra draw calls).
    if (pctx->view && run.style_run_id != 0u) {
        const auto& arena = pctx->view->impl.arena();
        const DongNodeHandle text_h = arena.handleBySlot(run.style_run_id);
        const DongNodeHandle parent_h = arena.isAlive(text_h) ? arena.parent(text_h) : DONG_NODE_HANDLE_INVALID;
        const dom::ComputedStyleCore* pst =
            arena.isAlive(parent_h) ? pctx->view->impl.styleFor(parent_h) : nullptr;
        if (pst && !pst->hasDefaultRare()) {
            const auto& ts = pst->rare().text_shadow;
            if (!ts.color.isTransparent() &&
                (ts.offset_x != 0.0f || ts.offset_y != 0.0f || ts.blur > 0.0f)) {
                render::ParagraphLayout shadow_sub = sub;
                shadow_sub.positioned_runs[0].color_rgba8 = ts.color.rgba8;
                (void)pctx->self->slug_text_.emitGlyphInstances(
                    shadow_sub,
                    origin_x + ts.offset_x,
                    origin_y + ts.offset_y,
                    DONG_NO_CLIP_INDEX,
                    out_instances,
                    nullptr,
                    false);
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
                                               DongNodeHandle /*text_node*/,
                                               const render::ParagraphLayout& /*layout*/,
                                               float /*origin_x*/,
                                               float /*origin_y*/,
                                               render::v2::DrawListEmitterV2& emitter) {
    auto* pctx = static_cast<PaintFrameCtx*>(ctx);
    if (!pctx || !pctx->self || pctx->node_emojis.empty()) return;

    for (const auto& ed : pctx->node_emojis) {
        auto face = pctx->self->slug_text_.resolveFace(ed.font_handle);
        if (!face) continue;
        const render::EmojiAtlasKey key{
            static_cast<uint32_t>(ed.font_handle), ed.glyph_id, static_cast<uint16_t>(ed.ppem)};
        render::EmojiAtlasEntry entry{};
        if (!pctx->self->emoji_atlas_.find(key, entry)) {
            render::OwnedHbBlob png =
                render::FontFaceRegistry::getColorGlyphPng(*face, ed.glyph_id, ed.ppem);
            if (png.empty()) continue;
            if (!pctx->self->emoji_atlas_.getOrInsertPng(key, png.data(), png.size(), entry)) {
                continue;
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

gpu_backend::v2::DongGpuHandleV2 DongRenderContextV2Impl::resolveTextureCb(void* user_data,
                                                                           uint32_t resource_id) {
    auto* self = static_cast<DongRenderContextV2Impl*>(user_data);
    if (!self || resource_id == 0u) return gpu_backend::v2::kInvalidGpuHandleV2;
    if (auto it = self->res_id_to_gpu_tex_.find(resource_id); it != self->res_id_to_gpu_tex_.end()) {
        return it->second;
    }
    return gpu_backend::v2::kInvalidGpuHandleV2;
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
    pin.layout_lookup = &DongRenderContextV2Impl::layoutLookupCb;
    pin.layout_ctx = &pctx;
    pin.resolve_image = &DongRenderContextV2Impl::resolveImageCb;
    pin.image_ctx = &pctx;
    pin.text_hash_lookup = &DongRenderContextV2Impl::textHashLookupCb;
    pin.text_hash_ctx = &pctx;
    pin.resolve_glyphs = &DongRenderContextV2Impl::resolveGlyphsCb;
    pin.glyph_ctx = &pctx;
    pin.emit_text_extras = &DongRenderContextV2Impl::emitTextExtrasCb;
    pin.text_extras_ctx = &pctx;

    render::v2::PainterV2Output pout{};
    if (view->impl.arena().isAlive(pin.root)) {
        painter_.paint(pin, display_list_, &pout);
    }

    // Also emit any DirectDraw quads attached to the view.
    emitDirectDrawQuads(view->impl, emitter);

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
    return ctx->impl.createTarget(width, height);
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
