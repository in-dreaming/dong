#include "dong_render_context_v2.hpp"
#include "../render/stb_image_impl.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#if !defined(__wasm__)
#include <fstream>
#endif
#include <functional>
#include <new>

namespace dong::core {

namespace {

using render::v2::shared_paint::eqCI;
using render::v2::shared_paint::extractImageUrlPath;
using render::v2::shared_paint::mapFontWeight;
using render::v2::shared_paint::trimAscii;

bool hasUriScheme(std::string_view p) noexcept {
    const size_t pos = p.find("://");
    if (pos == std::string_view::npos || pos == 0u) return false;
    for (size_t i = 0; i < pos; ++i) {
        const char c = p[i];
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.';
        if (!ok) return false;
    }
    return true;
}

bool isAbsoluteResourcePath(std::string_view p) noexcept {
    if (p.empty()) return false;
    if (hasUriScheme(p)) return true;
    if (p.front() == '/' || p.front() == '\\') return true;
    if (p.size() >= 2u && p[1] == ':') return true;
    return false;
}

std::string resolveResourcePath(std::string_view raw_path, std::string_view resource_root) {
    if (raw_path.empty()) return {};
    if (hasUriScheme(raw_path)) {
        return std::string(raw_path);
    }
    if (!isAbsoluteResourcePath(raw_path) && !resource_root.empty()) {
        if (hasUriScheme(resource_root)) {
            std::string joined(resource_root);
            if (joined.back() != '/') joined.push_back('/');
            joined.append(raw_path);
            return joined;
        }
        return (std::filesystem::path(resource_root) / std::filesystem::path(raw_path))
            .lexically_normal()
            .string();
    }
    return std::filesystem::path(raw_path).lexically_normal().string();
}

// Strict DongFileSystem VFS reader: NEVER bypasses a registered DongFileSystem via std::ifstream / fopen.
DongFileSystemResult readBinaryViaVfs(const std::string& resolved_path,
                                      std::vector<uint8_t>& out_bytes) {
    out_bytes.clear();
    if (resolved_path.empty()) return DONG_FS_ERR_INVALID_ARG;

    DongFileSystem* fs = DONG_FS();
    if (!fs || !fs->vtable || !fs->vtable->read_all) {
        return DONG_FS_ERR_UNSUPPORTED;
    }

    DongFileData fdata{};
    const DongFileSystemResult res = dong_fs_read_all(fs, resolved_path.c_str(), &fdata);
    if (res != DONG_FS_OK) {
        dong_fs_free_data(fs, &fdata);
        return res;
    }
    if (fdata.size == 0u || fdata.size > 64u * 1024u * 1024u || !fdata.data) {
        dong_fs_free_data(fs, &fdata);
        return DONG_FS_ERR_IO;
    }
    out_bytes.resize(fdata.size);
    std::memcpy(out_bytes.data(), fdata.data, fdata.size);
    dong_fs_free_data(fs, &fdata);
    return DONG_FS_OK;
}

// Applies CSS object-fit (fill, contain, cover, none, scale-down) AND object-position (% and px)
// to any replaced media box (<img>, <video poster>, <video>), cropping UVs cleanly when media overflows.
void applyObjectFitAndPosition(float bx, float by, float bw, float bh,
                               float nat_w, float nat_h,
                               uint8_t object_fit,
                               float obj_pos_x, bool obj_pos_x_pct,
                               float obj_pos_y, bool obj_pos_y_pct,
                               const render::v2::UvRectV2& base_uv,
                               render::v2::UvRectV2& out_uv,
                               bool& out_has_custom_rect,
                               render::v2::RectF& out_custom_rect) noexcept {
    out_uv = base_uv;
    out_has_custom_rect = false;
    out_custom_rect = {bx, by, bw, bh};
    if (bw <= 0.0f || bh <= 0.0f || nat_w <= 0.0f || nat_h <= 0.0f) return;

    float dw = bw;
    float dh = bh;
    switch (object_fit) {
        case DONG_OBJECT_FIT_CONTAIN: {
            const float s = std::min(bw / nat_w, bh / nat_h);
            dw = nat_w * s;
            dh = nat_h * s;
            break;
        }
        case DONG_OBJECT_FIT_SCALE_DOWN: {
            const float s = std::min(1.0f, std::min(bw / nat_w, bh / nat_h));
            dw = nat_w * s;
            dh = nat_h * s;
            break;
        }
        case DONG_OBJECT_FIT_COVER: {
            const float s = std::max(bw / nat_w, bh / nat_h);
            dw = nat_w * s;
            dh = nat_h * s;
            break;
        }
        case DONG_OBJECT_FIT_NONE:
            dw = nat_w;
            dh = nat_h;
            break;
        case DONG_OBJECT_FIT_FILL:
        default:
            dw = bw;
            dh = bh;
            break;
    }
    if (dw <= 1e-4f || dh <= 1e-4f) return;

    const float dx = obj_pos_x_pct ? ((bw - dw) * (obj_pos_x * 0.01f)) : obj_pos_x;
    const float dy = obj_pos_y_pct ? ((bh - dh) * (obj_pos_y * 0.01f)) : obj_pos_y;

    const float mx0 = bx + dx;
    const float my0 = by + dy;
    const float mx1 = mx0 + dw;
    const float my1 = my0 + dh;

    // Fast path: fills exact box with zero offset.
    if (std::fabs(mx0 - bx) <= 1e-3f && std::fabs(my0 - by) <= 1e-3f &&
        std::fabs(dw - bw) <= 1e-3f && std::fabs(dh - bh) <= 1e-3f) {
        return;
    }

    const float ix0 = std::max(bx, mx0);
    const float iy0 = std::max(by, my0);
    const float ix1 = std::min(bx + bw, mx1);
    const float iy1 = std::min(by + bh, my1);
    if (ix1 <= ix0 || iy1 <= iy0) {
        out_has_custom_rect = true;
        out_custom_rect = {bx, by, 0.0f, 0.0f};
        return;
    }

    const float tx0 = std::clamp((ix0 - mx0) / dw, 0.0f, 1.0f);
    const float ty0 = std::clamp((iy0 - my0) / dh, 0.0f, 1.0f);
    const float tx1 = std::clamp((ix1 - mx0) / dw, 0.0f, 1.0f);
    const float ty1 = std::clamp((iy1 - my0) / dh, 0.0f, 1.0f);

    const float u_span = base_uv.u1 - base_uv.u0;
    const float v_span = base_uv.v1 - base_uv.v0;
    out_uv.u0 = base_uv.u0 + u_span * tx0;
    out_uv.v0 = base_uv.v0 + v_span * ty0;
    out_uv.u1 = base_uv.u0 + u_span * tx1;
    out_uv.v1 = base_uv.v0 + v_span * ty1;

    if (std::fabs(ix0 - bx) > 1e-3f || std::fabs(iy0 - by) > 1e-3f ||
        std::fabs((ix1 - ix0) - bw) > 1e-3f || std::fabs((iy1 - iy0) - bh) > 1e-3f) {
        out_has_custom_rect = true;
        out_custom_rect = {ix0, iy0, ix1 - ix0, iy1 - iy0};
    }
}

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
    put32(22, static_cast<uint32_t>(-static_cast<int32_t>(h)));
    put16(26, 1u);
    put16(28, 32u);
    put32(34, pixel_bytes);

    std::vector<uint8_t> row_bgra(row_bytes);
#if !defined(__wasm__)
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;
    ofs.write(reinterpret_cast<const char*>(hdr), sizeof(hdr));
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
#else
    std::FILE* fp = std::fopen(path, "wb");
    if (!fp) return false;
    bool ok = (std::fwrite(hdr, 1u, sizeof(hdr), fp) == sizeof(hdr));
    for (uint32_t y = 0; y < h && ok; ++y) {
        const uint8_t* src = straight_rgba + static_cast<size_t>(y) * row_bytes;
        for (uint32_t x = 0; x < w; ++x) {
            row_bgra[x * 4 + 0] = src[x * 4 + 2];
            row_bgra[x * 4 + 1] = src[x * 4 + 1];
            row_bgra[x * 4 + 2] = src[x * 4 + 0];
            row_bgra[x * 4 + 3] = src[x * 4 + 3];
        }
        ok = (std::fwrite(row_bgra.data(), 1u, row_bytes, fp) == row_bytes);
    }
    if (std::fclose(fp) != 0) ok = false;
    return ok;
#endif
}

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

    const size_t max_blk = 65535u;
    const size_t num_blks = (raw_total + max_blk - 1u) / max_blk;
    std::vector<uint8_t> zlib;
    zlib.reserve(2u + raw_total + num_blks * 5u + 4u);
    zlib.push_back(0x78u);
    zlib.push_back(0x01u);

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

    std::vector<uint8_t> file_bytes;
    file_bytes.reserve(64u + zlib.size());
    static constexpr uint8_t kSig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    file_bytes.insert(file_bytes.end(), kSig, kSig + 8);

    auto writeBe32 = [&](uint32_t v) {
        const uint8_t b[4] = {
            static_cast<uint8_t>((v >> 24u) & 0xFFu),
            static_cast<uint8_t>((v >> 16u) & 0xFFu),
            static_cast<uint8_t>((v >> 8u) & 0xFFu),
            static_cast<uint8_t>(v & 0xFFu),
        };
        file_bytes.insert(file_bytes.end(), b, b + 4);
    };

    auto writeChunk = [&](const char tag[4], const uint8_t* payload, size_t len) {
        writeBe32(static_cast<uint32_t>(len));
        file_bytes.insert(file_bytes.end(), reinterpret_cast<const uint8_t*>(tag), reinterpret_cast<const uint8_t*>(tag) + 4);
        if (len > 0 && payload) {
            file_bytes.insert(file_bytes.end(), payload, payload + len);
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
    ihdr[8] = 8u;
    ihdr[9] = 6u;

    writeChunk("IHDR", ihdr, sizeof(ihdr));
    writeChunk("IDAT", zlib.data(), zlib.size());
    writeChunk("IEND", nullptr, 0);

#if !defined(__wasm__)
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;
    ofs.write(reinterpret_cast<const char*>(file_bytes.data()), static_cast<std::streamsize>(file_bytes.size()));
    return ofs.good();
#else
    std::FILE* fp = std::fopen(path, "wb");
    if (!fp) return false;
    bool ok = (std::fwrite(file_bytes.data(), 1u, file_bytes.size(), fp) == file_bytes.size());
    if (std::fclose(fp) != 0) ok = false;
    return ok;
#endif
}

} // namespace

size_t DongRenderContextV2Impl::FontKeyHash::operator()(const FontKey& k) const noexcept {
    size_t h = std::hash<std::string>{}(k.family);
    h ^= static_cast<size_t>(k.weight) * 2654435761u + (k.italic ? 0x9E3779B9u : 0u);
    return h;
}

DongRenderContextV2Impl::DongRenderContextV2Impl()
    : font_resolver_(slug_text_.registry()),
      image_atlas_(std::make_unique<render::ImageAtlasV2>()) {}

DongRenderContextV2Impl::~DongRenderContextV2Impl() {
    shutdown();
}

void DongRenderContextV2Impl::reconfigureImageAtlas(const render::ImageAtlasConfig& cfg) {
    if (ops_.destroy_texture && image_atlas_tex_ != gpu_backend::v2::kInvalidGpuHandleV2) {
        ops_.destroy_texture(ops_.user_data, image_atlas_tex_);
        image_atlas_tex_ = gpu_backend::v2::kInvalidGpuHandleV2;
        res_id_to_gpu_tex_.erase(kImageAtlasResourceId);
        driver_.setImageAtlasTexture(gpu_backend::v2::kInvalidGpuHandleV2);
    }
    if (ops_.destroy_texture) {
        for (auto& [_, ste] : standalone_by_img_) {
            if (ste.gpu_handle != gpu_backend::v2::kInvalidGpuHandleV2) {
                ops_.destroy_texture(ops_.user_data, ste.gpu_handle);
            }
            res_id_to_gpu_tex_.erase(ste.resource_id);
        }
    }
    standalone_by_img_.clear();
    standalone_total_bytes_ = 0u;
    pending_standalone_uploads_.clear();
    missing_image_cache_.clear();
    image_atlas_uploaded_epoch_ = 0u;
    image_atlas_w_ = std::max<uint32_t>(cfg.width, 16u);
    image_atlas_h_ = std::max<uint32_t>(cfg.height, 16u);
    render::ImageAtlasConfig sanitized = cfg;
    sanitized.width = image_atlas_w_;
    sanitized.height = image_atlas_h_;
    image_atlas_ = std::make_unique<render::ImageAtlasV2>(sanitized);
}

void DongRenderContextV2Impl::setStandaloneTextureLimits(size_t max_entries, size_t max_bytes) noexcept {
    max_standalone_textures_ = max_entries;
    max_standalone_bytes_ = max_bytes;
    evictStandaloneTexturesLru();
}

void DongRenderContextV2Impl::syncFileSystemEpoch() {
    DongFileSystem* cur_fs = DONG_FS();
    if (cur_fs != last_observed_fs_) {
        last_observed_fs_ = cur_fs;
        missing_image_cache_.clear();
        loaded_font_faces_.clear();
        if (image_atlas_) {
            if (ops_.destroy_texture) {
                for (auto& [_, ste] : standalone_by_img_) {
                    if (ste.gpu_handle != gpu_backend::v2::kInvalidGpuHandleV2) {
                        ops_.destroy_texture(ops_.user_data, ste.gpu_handle);
                    }
                    res_id_to_gpu_tex_.erase(ste.resource_id);
                }
            }
            standalone_by_img_.clear();
            standalone_total_bytes_ = 0u;
            pending_standalone_uploads_.clear();
            image_atlas_->release();
            image_atlas_uploaded_epoch_ = 0u;
        }
        for (auto& [_, vs] : view_states_) {
            vs.synced_font_faces_epoch = UINT64_MAX;
        }
    }
}

void DongRenderContextV2Impl::initFonts() {
    font_resolver_.ensureSystemFontsScanned();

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
    const render::ResolvedFont sym =
        font_resolver_.findFallbackForCodepoint(0x2192u, "sans-serif", 400, false);
    if (sym.valid()) {
        const render::FontHandle fh = slug_text_.registerFontFile(sym.path, sym.face_index);
        if (fh != render::kInvalidFontHandle && fh != default_font_handle_) {
            slug_text_.addFallbackFont(fh);
        }
    }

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

render::FontHandle DongRenderContextV2Impl::resolveFontByFamily(std::string_view fam,
                                                                uint16_t weight,
                                                                bool italic) {
    if (fam.empty()) fam = "sans-serif";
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
                slug_text_.addFallbackFont(loaded);
                size_t pos = 0;
                while (pos < fam.size()) {
                    const size_t comma = fam.find(',', pos);
                    std::string_view tok = (comma == std::string_view::npos)
                                               ? fam.substr(pos)
                                               : fam.substr(pos, comma - pos);
                    pos = (comma == std::string_view::npos) ? fam.size() : comma + 1;
                    tok = trimAscii(tok);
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
    return resolveFontByFamily(fam, weight, italic);
}

bool DongRenderContextV2Impl::initAuto(const DongRenderCtxConfigV2* config) {
    if (initialized_) return true;
    const DongGpuBackendKindV2 pref = config ? config->backend : DONG_GPU_BACKEND_AUTO;
    const bool enable_surface = config ? (config->enable_surface != DONG_FALSE) : false;
    const bool prefer_sw = config ? (config->prefer_software_device != DONG_FALSE) : false;

#if defined(__APPLE__) && !defined(__wasm__)
    if (pref == DONG_GPU_BACKEND_AUTO || pref == DONG_GPU_BACKEND_METAL) {
        if (initMetal(prefer_sw, true)) {
            return true;
        }
        if (pref == DONG_GPU_BACKEND_METAL) {
            return false;
        }
    }
#endif

#if defined(DONG_ENABLE_VULKAN)
    if (pref == DONG_GPU_BACKEND_AUTO || pref == DONG_GPU_BACKEND_VULKAN) {
        DongRenderCtxVulkanConfigV2 vk_cfg{};
        vk_cfg.prefer_software_device = prefer_sw ? DONG_TRUE : DONG_FALSE;
        vk_cfg.enable_surface = enable_surface ? DONG_TRUE : DONG_FALSE;
        if (initVulkan(&vk_cfg)) {
            return true;
        }
    }
#else
    (void)pref;
    (void)enable_surface;
    (void)prefer_sw;
#endif
    return false;
}

bool DongRenderContextV2Impl::initMetal(bool prefer_low_power, bool vsync) {
#if defined(__APPLE__) && !defined(__wasm__)
    if (initialized_) return true;
    mtl_ops_ = std::make_unique<gpu_backend::v2::MetalOpsV2>();
    gpu_backend::v2::MetalOpsV2Config mcfg{};
    mcfg.prefer_low_power_device = prefer_low_power;
    mcfg.vsync = vsync;
    if (!mtl_ops_->init(mcfg)) {
        mtl_ops_.reset();
        return false;
    }
    ops_ = mtl_ops_->ops();
    surface_ops_ = mtl_ops_->surfaceOps();
    has_surface_ops_ = true;
    backend_kind_ = DONG_GPU_BACKEND_METAL;

    gpu_backend::v2::GpuDriverV2Config drv_cfg{};
    drv_cfg.shader_target = gpu_backend::embedded_shaders::ShaderTarget::Msl;
    drv_cfg.color_format = gpu_backend::v2::DongGpuTextureFormatV2::RGBA8_UNORM;
    if (!driver_.init(ops_, drv_cfg)) {
        mtl_ops_->shutdown();
        mtl_ops_.reset();
        has_surface_ops_ = false;
        return false;
    }
    driver_.setTextureResolver(&DongRenderContextV2Impl::resolveTextureCb, this);
    driver_.setVideoPlanesResolver(&DongRenderContextV2Impl::resolveVideoPlanesCb, this);
    last_observed_fs_ = DONG_FS();
    initFonts();
    initialized_ = true;
    return true;
#else
    (void)prefer_low_power;
    (void)vsync;
    return false;
#endif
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
    surface_ops_ = vk_ops_->surfaceOps();
    has_surface_ops_ = true;
    backend_kind_ = DONG_GPU_BACKEND_VULKAN;

    gpu_backend::v2::GpuDriverV2Config drv_cfg{};
    drv_cfg.shader_target = gpu_backend::embedded_shaders::ShaderTarget::Spirv;
    drv_cfg.color_format = gpu_backend::v2::DongGpuTextureFormatV2::RGBA8_UNORM;
    if (!driver_.init(ops_, drv_cfg)) {
        vk_ops_->shutdown();
        vk_ops_.reset();
        has_surface_ops_ = false;
        return false;
    }
    driver_.setTextureResolver(&DongRenderContextV2Impl::resolveTextureCb, this);
    driver_.setVideoPlanesResolver(&DongRenderContextV2Impl::resolveVideoPlanesCb, this);

    last_observed_fs_ = DONG_FS();
    initFonts();
    initialized_ = true;
    return true;
#else
    (void)config;
    return false;
#endif
}

bool DongRenderContextV2Impl::initWithOps(const DongGpuOpsV2* gpu_ops,
                                          DongShaderTargetV2 shader_target,
                                          const DongGpuSurfaceOpsV2* surface_ops,
                                          const char* device_name) {
    if (initialized_) return true;
    if (!gpu_ops) return false;

    ops_ = *gpu_ops;
    if (surface_ops) {
        surface_ops_ = *surface_ops;
        has_surface_ops_ = true;
    } else {
        surface_ops_ = {};
        has_surface_ops_ = false;
    }
    custom_device_name_ = device_name ? device_name : "custom_gpu_ops_v2";
    if (shader_target == DONG_SHADER_TARGET_V2_WGSL) {
        backend_kind_ = DONG_GPU_BACKEND_WEBGPU;
    } else if (shader_target == DONG_SHADER_TARGET_V2_MSL) {
        backend_kind_ = DONG_GPU_BACKEND_METAL;
    } else {
        backend_kind_ = DONG_GPU_BACKEND_CUSTOM;
    }

    gpu_backend::v2::GpuDriverV2Config drv_cfg{};
    drv_cfg.shader_target = gpu_backend::v2::toEmbeddedShaderTarget(shader_target);
    drv_cfg.color_format = gpu_backend::v2::DongGpuTextureFormatV2::RGBA8_UNORM;
    if (!driver_.init(ops_, drv_cfg)) {
        ops_ = {};
        surface_ops_ = {};
        has_surface_ops_ = false;
        return false;
    }
    driver_.setTextureResolver(&DongRenderContextV2Impl::resolveTextureCb, this);
    driver_.setVideoPlanesResolver(&DongRenderContextV2Impl::resolveVideoPlanesCb, this);

    last_observed_fs_ = DONG_FS();
    initFonts();
    initialized_ = true;
    return true;
}

void DongRenderContextV2Impl::shutdown() {
    if (!initialized_) return;

    for (auto& [vptr, vstate] : view_states_) {
        (void)vptr;
        for (auto& [slot, vge] : vstate.video_gpu_by_slot) {
            (void)slot;
            destroyVideoGpuEntry(vge);
        }
        vstate.video_gpu_by_slot.clear();
    }
    video_id_to_planes_.clear();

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
        for (const auto& [rt, info] : targets_) {
            (void)info;
            if (rt != DONG_INVALID_RENDER_TARGET_V2) {
                ops_.destroy_texture(ops_.user_data, rt);
            }
        }
    }
    standalone_by_img_.clear();
    standalone_total_bytes_ = 0u;
    res_id_to_gpu_tex_.clear();
    missing_image_cache_.clear();
    loaded_font_faces_.clear();
    targets_.clear();

    driver_.shutdown();
    emoji_atlas_.release();
    if (image_atlas_) image_atlas_->release();
    font_handle_cache_.clear();
    default_font_handle_ = render::kInvalidFontHandle;

#if defined(DONG_ENABLE_VULKAN)
    if (vk_ops_) {
        vk_ops_->shutdown();
        vk_ops_.reset();
    }
#endif
#if defined(__APPLE__) && !defined(__wasm__)
    if (mtl_ops_) {
        mtl_ops_->shutdown();
        mtl_ops_.reset();
    }
#endif
    ops_ = {};
    surface_ops_ = {};
    has_surface_ops_ = false;
    backend_kind_ = DONG_GPU_BACKEND_AUTO;
    custom_device_name_.clear();
    initialized_ = false;
}

const char* DongRenderContextV2Impl::deviceName() const noexcept {
#if defined(DONG_ENABLE_VULKAN)
    if (vk_ops_ && vk_ops_->isInitialized()) {
        return vk_ops_->deviceName();
    }
#endif
#if defined(__APPLE__) && !defined(__wasm__)
    if (mtl_ops_ && mtl_ops_->isInitialized()) {
        return mtl_ops_->deviceName();
    }
#endif
    return custom_device_name_.c_str();
}

void* DongRenderContextV2Impl::vulkanOpsRaw() noexcept {
#if defined(DONG_ENABLE_VULKAN)
    return vk_ops_.get();
#else
    return nullptr;
#endif
}

void* DongRenderContextV2Impl::metalOpsRaw() noexcept {
#if defined(__APPLE__) && !defined(__wasm__)
    return mtl_ops_.get();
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
    if (!initialized_ || width == 0 || height == 0 || !ops_.create_texture) {
        return DONG_INVALID_RENDER_TARGET_V2;
    }
    gpu_backend::v2::DongGpuTextureDescV2 desc{};
    desc.width = width;
    desc.height = height;
    desc.format = gpu_backend::v2::DongGpuTextureFormatV2::RGBA8_UNORM;
    desc.render_target = DONG_TRUE;
    desc.enable_mipmaps = enable_mipmaps ? DONG_TRUE : DONG_FALSE;
    desc.debug_name = "dong_render_ctx_v2_target";
    const gpu_backend::v2::DongGpuHandleV2 h = ops_.create_texture(ops_.user_data, &desc);
    if (h == gpu_backend::v2::kInvalidGpuHandleV2) {
        return DONG_INVALID_RENDER_TARGET_V2;
    }
    targets_[h] = TargetEntry{width, height};
    return h;
}

void DongRenderContextV2Impl::destroyTarget(DongRenderTargetV2 target) {
    if (!initialized_ || target == DONG_INVALID_RENDER_TARGET_V2) return;
    targets_.erase(target);
    if (ops_.destroy_texture) {
        ops_.destroy_texture(ops_.user_data, target);
    }
}

void DongRenderContextV2Impl::evictStandaloneTexturesLru() {
    while ((max_standalone_textures_ > 0u && standalone_by_img_.size() > max_standalone_textures_) ||
           (max_standalone_bytes_ > 0u && standalone_total_bytes_ > max_standalone_bytes_)) {
        auto victim_it = standalone_by_img_.end();
        uint64_t oldest_frame = UINT64_MAX;
        size_t largest_bytes = 0u;
        for (auto it = standalone_by_img_.begin(); it != standalone_by_img_.end(); ++it) {
            if (it->second.last_used_frame >= frame_counter_) {
                continue; // Never evict an image pinned in the active frame!
            }
            if (it->second.last_used_frame < oldest_frame ||
                (it->second.last_used_frame == oldest_frame && it->second.byte_size > largest_bytes)) {
                oldest_frame = it->second.last_used_frame;
                largest_bytes = it->second.byte_size;
                victim_it = it;
            }
        }
        if (victim_it == standalone_by_img_.end()) {
            break;
        }
        const uint32_t res_id = victim_it->second.resource_id;
        if (victim_it->second.gpu_handle != gpu_backend::v2::kInvalidGpuHandleV2 && ops_.destroy_texture) {
            ops_.destroy_texture(ops_.user_data, victim_it->second.gpu_handle);
        }
        res_id_to_gpu_tex_.erase(res_id);
        pending_standalone_uploads_.erase(
            std::remove_if(pending_standalone_uploads_.begin(), pending_standalone_uploads_.end(),
                           [res_id](const PendingStandaloneUpload& p) { return p.resource_id == res_id; }),
            pending_standalone_uploads_.end());
        if (image_atlas_ && victim_it->second.atlas_handle.valid()) {
            (void)image_atlas_->evict(victim_it->second.atlas_handle);
        }
        if (standalone_total_bytes_ >= victim_it->second.byte_size) {
            standalone_total_bytes_ -= victim_it->second.byte_size;
        } else {
            standalone_total_bytes_ = 0u;
        }
        standalone_by_img_.erase(victim_it);
    }
}

bool DongRenderContextV2Impl::loadOrLookupImage(DongView* view,
                                                std::string_view raw_url,
                                                render::ImageInfo& out_info,
                                                uint32_t& out_resource_id) {
    out_info = {};
    out_resource_id = 0u;
    if (!image_atlas_) return false;
    syncFileSystemEpoch();

    const std::string_view path_sv = extractImageUrlPath(raw_url);
    if (path_sv.empty()) return false;
    if (path_sv.size() >= 7 &&
        (eqCI(path_sv.substr(0, 7), "http://") ||
         (path_sv.size() >= 8 && eqCI(path_sv.substr(0, 8), "https://")))) {
        return false;
    }

    const std::string cache_key = resolveResourcePath(
        path_sv, view ? view->impl.resourceRoot() : std::string_view{});
    if (cache_key.empty()) return false;

    if (missing_image_cache_.find(cache_key) != missing_image_cache_.end()) {
        return false;
    }

    // Fast path: already cached in ImageAtlasV2.
    if (image_atlas_->findByKey(cache_key, out_info) && out_info.valid) {
        if (out_info.storage == render::ImageStorageKind::Atlas) {
            image_atlas_->pinEntry(out_info.handle);
            out_resource_id = kImageAtlasResourceId;
            return true;
        }
        if (out_info.storage == render::ImageStorageKind::Standalone) {
            const uint64_t hkey = (static_cast<uint64_t>(out_info.handle.gen) << 32u) | out_info.handle.id;
            if (auto sit = standalone_by_img_.find(hkey); sit != standalone_by_img_.end()) {
                image_atlas_->pinEntry(out_info.handle);
                sit->second.last_used_frame = frame_counter_;
                out_resource_id = sit->second.resource_id;
                return true;
            }
            // Standalone GPU handle was evicted: drop stale atlas slot and re-decode below.
            (void)image_atlas_->evict(out_info.handle);
            out_info = {};
        }
    }

    // Strictly read through DongFileSystem VFS (zero std::ifstream / fopen bypass!).
    std::vector<uint8_t> encoded;
    const DongFileSystemResult fs_res = readBinaryViaVfs(cache_key, encoded);
    if (fs_res != DONG_FS_OK) {
        if (fs_res == DONG_FS_ERR_NOT_FOUND || fs_res == DONG_FS_ERR_INVALID_ARG) {
            missing_image_cache_[cache_key] = 1u;
        }
        return false;
    }

    std::vector<uint8_t> standalone_rgba;
    if (!image_atlas_->getOrInsertEncoded(cache_key, encoded.data(), encoded.size(),
                                          out_info, &standalone_rgba) ||
        !out_info.valid) {
        // Distinguish permanent corrupt file vs transient atlas-full pressure (all shelves pinned in active frame).
        // Note: stbiInfoFromMemory reports negative height for top-down BMPs, so fall back to stbiLoadFromMemory.
        int iw = 0, ih = 0, ic = 0;
        bool valid_image = render::stbiInfoFromMemory(encoded.data(), encoded.size(), &iw, &ih, &ic) &&
                           iw > 0 && ih > 0 && iw <= 8192 && ih <= 8192;
        if (!valid_image) {
            if (uint8_t* probe = render::stbiLoadFromMemory(encoded.data(), encoded.size(), &iw, &ih, &ic, 4)) {
                render::stbiImageFree(probe);
                valid_image = (iw > 0 && ih > 0 && iw <= 8192 && ih <= 8192);
            }
        }
        if (!valid_image) {
            missing_image_cache_[cache_key] = 1u;
        }
        return false;
    }
    image_atlas_->pinEntry(out_info.handle);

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
            ste.atlas_handle = out_info.handle;
            ste.width = out_info.width;
            ste.height = out_info.height;
            ste.resource_id = res_id;
            ste.byte_size = static_cast<size_t>(out_info.width) * static_cast<size_t>(out_info.height) * 4u;
            ste.last_used_frame = frame_counter_;
            standalone_by_img_.emplace(hkey, ste);
            standalone_total_bytes_ += ste.byte_size;
            if (!standalone_rgba.empty()) {
                pending_standalone_uploads_.push_back(PendingStandaloneUpload{
                    res_id, out_info.width, out_info.height, std::move(standalone_rgba)});
            }
            evictStandaloneTexturesLru();
            out_resource_id = res_id;
        } else {
            sit->second.last_used_frame = frame_counter_;
            out_resource_id = sit->second.resource_id;
        }
        return true;
    }
    return false;
}

void DongRenderContextV2Impl::flushPendingAtlasAndImageUploads() {
    if (!ops_.begin_copy_pass || !ops_.upload_texture_subrect || !ops_.end_copy_pass) return;

    const bool need_standalone = !pending_standalone_uploads_.empty();

    const bool emoji_alloc = emoji_atlas_.isAllocated();
    const uint64_t emoji_gen = emoji_alloc ? emoji_atlas_.dirtyGeneration() : 0u;
    const render::EmojiDirtyRange emoji_dirty = emoji_alloc ? emoji_atlas_.getDirtyRange() : render::EmojiDirtyRange{};
    const uint64_t emoji_epoch = emoji_alloc ? emoji_atlas_.getEpoch() : 0u;
    const bool need_emoji_create = emoji_alloc && (emoji_atlas_tex_ == gpu_backend::v2::kInvalidGpuHandleV2);
    const bool need_emoji_full = emoji_alloc && (need_emoji_create || emoji_epoch != emoji_atlas_uploaded_epoch_);
    const bool need_emoji = emoji_alloc && (need_emoji_full || !emoji_dirty.empty());

    const bool img_alloc = image_atlas_ && image_atlas_->isAllocated();
    const uint64_t img_gen = img_alloc ? image_atlas_->dirtyGeneration() : 0u;
    const render::ImageDirtyRange img_dirty = img_alloc ? image_atlas_->getDirtyRange() : render::ImageDirtyRange{};
    const uint64_t img_epoch = img_alloc ? image_atlas_->getEpoch() : 0u;
    const bool need_img_create = img_alloc && (image_atlas_tex_ == gpu_backend::v2::kInvalidGpuHandleV2);
    const bool need_img_full = img_alloc && (need_img_create || img_epoch != image_atlas_uploaded_epoch_);
    const bool need_img = img_alloc && (need_img_full || !img_dirty.empty());

    if (!need_standalone && !need_emoji && !need_img) return;

    if (need_emoji_create && ops_.create_texture) {
        gpu_backend::v2::DongGpuTextureDescV2 desc{};
        desc.width = kEmojiAtlasWidth;
        desc.height = kEmojiAtlasHeight;
        desc.format = gpu_backend::v2::DongGpuTextureFormatV2::RGBA8_UNORM;
        desc.render_target = DONG_FALSE;
        desc.enable_mipmaps = DONG_FALSE;
        desc.debug_name = "dong_v2_emoji_atlas";
        emoji_atlas_tex_ = ops_.create_texture(ops_.user_data, &desc);
        if (emoji_atlas_tex_ != gpu_backend::v2::kInvalidGpuHandleV2) {
            res_id_to_gpu_tex_[kEmojiAtlasResourceId] = emoji_atlas_tex_;
        }
    }
    if (need_img_create && ops_.create_texture) {
        gpu_backend::v2::DongGpuTextureDescV2 desc{};
        desc.width = image_atlas_w_;
        desc.height = image_atlas_h_;
        desc.format = gpu_backend::v2::DongGpuTextureFormatV2::RGBA8_UNORM;
        desc.render_target = DONG_FALSE;
        desc.enable_mipmaps = DONG_FALSE;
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
            desc.render_target = DONG_FALSE;
            desc.enable_mipmaps = DONG_FALSE;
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

    // Record into the active frame's CopyPass WITHOUT an intermediate submit_and_signal,
    // so atlas uploads, video plane uploads, and UI render passes batch into 1 single submission!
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

    if (need_img && image_atlas_ && image_atlas_tex_ != gpu_backend::v2::kInvalidGpuHandleV2) {
        const uint32_t y0 = need_img_full ? 0u : img_dirty.y_begin;
        const uint32_t y1 = need_img_full ? image_atlas_h_ : img_dirty.y_end;
        if (y1 > y0 && image_atlas_->copyRows(y0, y1, upload_row_scratch_)) {
            ops_.upload_texture_subrect(ops_.user_data, image_atlas_tex_, 0u, y0,
                                        image_atlas_w_, y1 - y0,
                                        upload_row_scratch_.data(), image_atlas_w_ * 4u);
            image_atlas_uploaded_epoch_ = img_epoch;
            image_atlas_->clearDirtyRangeIfGeneration(img_gen);
        }
    }

    ops_.end_copy_pass(ops_.user_data);
}

void DongRenderContextV2Impl::destroyVideoGpuEntry(VideoGpuEntry& entry) {
    if (entry.video_id != 0u) {
        video_id_to_planes_.erase(entry.video_id);
        entry.video_id = 0u;
    }
    if (entry.is_external_import) {
        if (entry.planes[0] != gpu_backend::v2::kInvalidGpuHandleV2) {
            if (ops_.release_external_texture) {
                ops_.release_external_texture(ops_.user_data, entry.planes[0]);
            } else if (ops_.destroy_texture) {
                ops_.destroy_texture(ops_.user_data, entry.planes[0]);
            }
            entry.planes[0] = gpu_backend::v2::kInvalidGpuHandleV2;
        }
        entry.planes[1] = gpu_backend::v2::kInvalidGpuHandleV2;
        entry.planes[2] = gpu_backend::v2::kInvalidGpuHandleV2;
    } else if (ops_.destroy_texture) {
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
    entry.imported_native_handle = 0u;
    entry.is_external_import = false;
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
        if (!snap || snap->width == 0u || snap->height == 0u) continue;

        const DongNodeHandle vh = view->impl.arena().handleBySlot(slot);
        const uint32_t vh_gen = vh.generation;
        auto& entry = vstate.video_gpu_by_slot[slot];
        if (entry.node_generation != 0u && entry.node_generation != vh_gen) {
            destroyVideoGpuEntry(entry);
        }
        entry.node_generation = vh_gen;
        const bool same_ext_handle =
            (snap->format != DONG_VIDEO_FORMAT_EXTERNAL_TEXTURE) ||
            (entry.is_external_import && entry.imported_native_handle == snap->external_texture);
        if (entry.uploaded_serial == snap->serial && entry.video_id != 0u && same_ext_handle) continue;

        // Zero-copy external GPU texture path (DONG_VIDEO_FORMAT_EXTERNAL_TEXTURE).
        if (snap->format == DONG_VIDEO_FORMAT_EXTERNAL_TEXTURE) {
            DongGpuHandleV2 imported = gpu_backend::v2::kInvalidGpuHandleV2;
            if (snap->external_texture != 0u && ops_.import_external_texture) {
                DongGpuExternalTextureDescV2 ext{};
                ext.struct_size = sizeof(DongGpuExternalTextureDescV2);
                ext.width = snap->width;
                ext.height = snap->height;
                ext.plane_index = 0u;
                ext.format = DongGpuTextureFormatV2::RGBA8_UNORM;
                ext.premultiplied_alpha =
                    (snap->flags & DONG_VIDEO_FRAME_FLAG_PREMULTIPLIED) ? DONG_TRUE : DONG_FALSE;
                ext.flip_y =
                    (snap->flags & DONG_VIDEO_FRAME_FLAG_FLIP_Y) ? DONG_TRUE : DONG_FALSE;
                ext.native_handle = snap->external_texture;

                // Try OPAQUE_HOST handle first; on Metal/WebGPU also support native MTLTexture/IOSurface/WGPUTexture.
                // Never cast an untyped uint64_t integer to VkImage* without explicit native_view metadata.
                ext.kind = DONG_GPU_EXT_TEX_OPAQUE_HOST;
                imported = ops_.import_external_texture(ops_.user_data, &ext);
                if (imported == gpu_backend::v2::kInvalidGpuHandleV2 && backend_kind_ == DONG_GPU_BACKEND_METAL) {
                    ext.kind = DONG_GPU_EXT_TEX_IOSURFACE;
                    imported = ops_.import_external_texture(ops_.user_data, &ext);
                    if (imported == gpu_backend::v2::kInvalidGpuHandleV2) {
                        ext.kind = DONG_GPU_EXT_TEX_METAL_TEX;
                        imported = ops_.import_external_texture(ops_.user_data, &ext);
                    }
                } else if (imported == gpu_backend::v2::kInvalidGpuHandleV2 && backend_kind_ == DONG_GPU_BACKEND_WEBGPU) {
                    ext.kind = DONG_GPU_EXT_TEX_WGPU_TEX;
                    imported = ops_.import_external_texture(ops_.user_data, &ext);
                }
            }

            if (imported != gpu_backend::v2::kInvalidGpuHandleV2) {
                const uint32_t keep_vid = (entry.video_id != 0u) ? entry.video_id : next_video_id_++;
                destroyVideoGpuEntry(entry);
                entry.video_id = keep_vid;
                entry.width = snap->width;
                entry.height = snap->height;
                entry.format = DONG_VIDEO_FORMAT_EXTERNAL_TEXTURE;
                entry.planes[0] = imported;
                entry.uploaded_serial = snap->serial;
                entry.imported_native_handle = snap->external_texture;
                entry.is_external_import = true;

                VideoPlanesRecord rec{};
                rec.planes[0] = imported;
                video_id_to_planes_[entry.video_id] = rec;
                continue;
            }

            // Fallback when external import is unsupported by active backend:
            // use CPU fallback plane if supplied, otherwise degrade cleanly to poster/placeholder.
            if (snap->plane_count == 0u || snap->planes[0].data.empty()) {
                destroyVideoGpuEntry(entry);
                continue;
            }
        } else if (snap->plane_count == 0u) {
            continue;
        }

        const DongVideoPlaneFormat eff_fmt =
            (snap->format == DONG_VIDEO_FORMAT_EXTERNAL_TEXTURE) ? DONG_VIDEO_FORMAT_RGBA8 : snap->format;
        const bool need_recreate =
            (entry.video_id == 0u || entry.is_external_import ||
             entry.width != snap->width || entry.height != snap->height || entry.format != eff_fmt);
        if (need_recreate) {
            destroyVideoGpuEntry(entry);
            entry.video_id = next_video_id_++;
            entry.width = snap->width;
            entry.height = snap->height;
            entry.format = eff_fmt;

            auto createPlaneTex = [&](uint32_t pw, uint32_t ph,
                                      gpu_backend::v2::DongGpuTextureFormatV2 fmt,
                                      const char* dbg) -> gpu_backend::v2::DongGpuHandleV2 {
                gpu_backend::v2::DongGpuTextureDescV2 d{};
                d.width = std::max(1u, pw);
                d.height = std::max(1u, ph);
                d.format = fmt;
                d.render_target = DONG_FALSE;
                d.enable_mipmaps = DONG_FALSE;
                d.debug_name = dbg;
                return ops_.create_texture(ops_.user_data, &d);
            };

            const uint32_t cw = std::max(1u, (snap->width + 1u) / 2u);
            const uint32_t ch = std::max(1u, (snap->height + 1u) / 2u);
            if (eff_fmt == DONG_VIDEO_FORMAT_NV12 || eff_fmt == DONG_VIDEO_FORMAT_NV21) {
                entry.planes[0] = createPlaneTex(snap->width, snap->height,
                                                 gpu_backend::v2::DongGpuTextureFormatV2::R8_UNORM, "dong_v2_vid_y");
                entry.planes[1] = createPlaneTex(cw, ch,
                                                 gpu_backend::v2::DongGpuTextureFormatV2::RG8_UNORM, "dong_v2_vid_uv");
            } else if (eff_fmt == DONG_VIDEO_FORMAT_I420) {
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

    // Record into active frame CopyPass WITHOUT calling submit_and_signal (1 submit per frame!).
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
}

// ============================================================================
// SharedPaintFrontendV2 Backend Adapter Callbacks
// ============================================================================

render::FontHandle DongRenderContextV2Impl::backendResolveFontCb(void* ud,
                                                                 const dom::ComputedStyleCore& style,
                                                                 const dom::AtomTable& atoms) {
    auto* pctx = static_cast<PaintFrameCtx*>(ud);
    return (pctx && pctx->self) ? pctx->self->resolveFontHandle(style, atoms) : render::kInvalidFontHandle;
}

render::FontHandle DongRenderContextV2Impl::backendResolveFontByFamilyCb(void* ud,
                                                                         std::string_view family,
                                                                         uint16_t weight,
                                                                         bool italic) {
    auto* pctx = static_cast<PaintFrameCtx*>(ud);
    return (pctx && pctx->self) ? pctx->self->resolveFontByFamily(family, weight, italic) : render::kInvalidFontHandle;
}

render::FontHandle DongRenderContextV2Impl::backendDefaultFontCb(void* ud) {
    auto* pctx = static_cast<PaintFrameCtx*>(ud);
    return (pctx && pctx->self) ? pctx->self->default_font_handle_ : render::kInvalidFontHandle;
}

bool DongRenderContextV2Impl::backendEmitParagraphRunCb(void* ud,
                                                        const render::ParagraphLayout& layout,
                                                        const render::PositionedGlyphRun& run,
                                                        float origin_x,
                                                        float origin_y,
                                                        uint32_t& out_font_atlas_id,
                                                        std::vector<DongSlugGlyphInstanceV2>& out_instances,
                                                        bool collect_emojis,
                                                        bool /*is_shadow*/) {
    auto* pctx = static_cast<PaintFrameCtx*>(ud);
    if (!pctx || !pctx->self || run.glyph_count == 0u) return false;

    const size_t start = run.glyph_offset;
    const size_t end = std::min<size_t>(start + run.glyph_count, layout.positioned_glyphs.size());
    if (start >= end) return false;

    render::ParagraphLayout sub{};
    sub.positioned_glyphs.assign(layout.positioned_glyphs.begin() + static_cast<std::ptrdiff_t>(start),
                                 layout.positioned_glyphs.begin() + static_cast<std::ptrdiff_t>(end));
    render::PositionedGlyphRun sub_run = run;
    sub_run.glyph_offset = 0u;
    sub_run.glyph_count = static_cast<uint32_t>(sub.positioned_glyphs.size());
    sub.positioned_runs.push_back(sub_run);

    const size_t before = out_instances.size();
    (void)pctx->self->slug_text_.emitGlyphInstances(
        sub,
        origin_x,
        origin_y,
        DONG_NO_CLIP_INDEX,
        out_instances,
        collect_emojis ? &pctx->node_emojis : nullptr,
        false);
    out_font_atlas_id = 1u;
    return out_instances.size() > before;
}

bool DongRenderContextV2Impl::backendResolveImageCb(void* ud,
                                                    std::string_view url,
                                                    uint32_t& out_image_id,
                                                    render::v2::UvRectV2& out_uv,
                                                    uint32_t& out_w,
                                                    uint32_t& out_h,
                                                    bool& out_premul) {
    auto* pctx = static_cast<PaintFrameCtx*>(ud);
    if (!pctx || !pctx->self) return false;
    render::ImageInfo info{};
    uint32_t res_id = 0u;
    if (!pctx->self->loadOrLookupImage(pctx->view, url, info, res_id) || res_id == 0u) {
        return false;
    }
    out_image_id = res_id;
    out_uv = {info.u0, info.v0, info.u1, info.v1};
    out_w = info.width;
    out_h = info.height;
    out_premul = info.premul;
    return true;
}

void DongRenderContextV2Impl::backendOnImageDrawnCb(void* ud) {
    auto* pctx = static_cast<PaintFrameCtx*>(ud);
    if (pctx) ++pctx->image_draws;
}

render::v2::SharedPaintBackend DongRenderContextV2Impl::makePaintBackend(PaintFrameCtx* pctx) noexcept {
    render::v2::SharedPaintBackend b{};
    b.user_data = pctx;
    b.resolve_font = &DongRenderContextV2Impl::backendResolveFontCb;
    b.resolve_font_by_family = &DongRenderContextV2Impl::backendResolveFontByFamilyCb;
    b.default_font = &DongRenderContextV2Impl::backendDefaultFontCb;
    b.shaper = &render::slug::SlugTextSystemV2::textShaperCallback;
    b.shaper_user_data = &slug_text_;
    b.emit_paragraph_run = &DongRenderContextV2Impl::backendEmitParagraphRunCb;
    b.resolve_image = &DongRenderContextV2Impl::backendResolveImageCb;
    b.on_image_drawn = &DongRenderContextV2Impl::backendOnImageDrawnCb;
    return b;
}

void DongRenderContextV2Impl::flushCollectedEmojis(PaintFrameCtx& pctx,
                                                   render::v2::DrawListEmitterV2& emitter) {
    if (pctx.node_emojis.empty()) return;
    for (const auto& ed : pctx.node_emojis) {
        auto face = slug_text_.resolveFace(ed.font_handle);
        if (!face) continue;
        const render::EmojiAtlasKey key{
            static_cast<uint32_t>(ed.font_handle), ed.glyph_id, static_cast<uint16_t>(ed.ppem)};
        render::EmojiAtlasEntry entry{};
        if (!emoji_atlas_.find(key, entry)) {
            if (ed.is_colr_paint) {
                if (!emoji_atlas_.getOrInsertColrV1(
                        key, face->hbFont(), ed.glyph_id, ed.ppem, ed.color_rgba8, 0u, entry)) {
                    continue;
                }
            } else {
                render::OwnedHbBlob png =
                    render::FontFaceRegistry::getColorGlyphPng(*face, ed.glyph_id, ed.ppem);
                if (png.empty()) continue;
                if (!emoji_atlas_.getOrInsertPng(key, png.data(), png.size(), entry)) {
                    continue;
                }
            }
        }
        emoji_atlas_.pinEntry(key);
        emitter.emitImage({ed.x, ed.y, ed.width, ed.height},
                          kEmojiAtlasResourceId,
                          {entry.u0, entry.v0, entry.u1, entry.v1},
                          ed.color_rgba8,
                          {},
                          true);
        ++pctx.emoji_draws;
    }
    pctx.node_emojis.clear();
}

void DongRenderContextV2Impl::measureTrampoline(void* user_data,
                                                DongView* view,
                                                DongNodeHandle node,
                                                float known_w,
                                                float known_h,
                                                float avail_w,
                                                float avail_h,
                                                uint32_t w_kind,
                                                uint32_t h_kind,
                                                float* out_width,
                                                float* out_height) {
    auto* self = static_cast<DongRenderContextV2Impl*>(user_data);
    if (!self || !view) {
        if (out_width) *out_width = 0.0f;
        if (out_height) *out_height = 0.0f;
        return;
    }
    auto& vstate = self->view_states_[view];
    PaintFrameCtx pctx{};
    pctx.self = self;
    pctx.view = view;
    pctx.view_state = &vstate;
    const auto backend = self->makePaintBackend(&pctx);
    render::v2::SharedPaintFrontendV2::measureNode(
        backend, vstate.text_state, view, node,
        known_w, known_h, avail_w, avail_h, w_kind, h_kind,
        out_width, out_height);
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
    return render::v2::SharedPaintFrontendV2::lookupBaseline(vit->second.text_state, node, measured_h);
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
    const auto backend = pctx->self->makePaintBackend(pctx);
    if (!render::v2::SharedPaintFrontendV2::resolveImageMeta(
            backend, pctx->view->impl, node, style, out_image)) {
        return false;
    }

    // Apply CSS object-position (% and px) + object-fit (including none/scale-down/cover/contain)
    // for replaced <img> and <video poster> elements.
    if (!out_image.is_nine_slice && !style.hasDefaultRare()) {
        const auto& arena = pctx->view->impl.arena();
        const dom::ElementData* elem = arena.getElement(node);
        std::string_view src_url;
        bool is_replaced_media = false;
        if (elem) {
            if (elem->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Img)) {
                if (arena.getAttr(node, static_cast<DongAtomId>(dom::BuiltinAtom::Src), &src_url) == DONG_RESULT_OK &&
                    !src_url.empty()) {
                    is_replaced_media = true;
                }
            } else if (elem->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Video)) {
                if (const DongAtomId pa = arena.atoms().find("poster");
                    pa != DONG_ATOM_INVALID &&
                    arena.getAttr(node, pa, &src_url) == DONG_RESULT_OK && !src_url.empty()) {
                    is_replaced_media = true;
                }
            }
        }
        if (is_replaced_media) {
            const auto& rare = style.rare();
            const bool non_center_pos =
                !rare.object_pos_x_pct || !rare.object_pos_y_pct ||
                std::fabs(rare.object_pos_x - 50.0f) > 1e-3f ||
                std::fabs(rare.object_pos_y - 50.0f) > 1e-3f ||
                rare.object_fit == DONG_OBJECT_FIT_NONE ||
                rare.object_fit == DONG_OBJECT_FIT_SCALE_DOWN;
            if (non_center_pos) {
                const auto* ab = pctx->view->impl.absBoxFor(node);
                render::ImageInfo info{};
                uint32_t unused_res = 0u;
                if (ab && ab->w > 0.0f && ab->h > 0.0f &&
                    pctx->self->loadOrLookupImage(pctx->view, src_url, info, unused_res) &&
                    info.width > 0u && info.height > 0u) {
                    const render::v2::UvRectV2 base_uv{info.u0, info.v0, info.u1, info.v1};
                    applyObjectFitAndPosition(
                        ab->x, ab->y, ab->w, ab->h,
                        static_cast<float>(info.width), static_cast<float>(info.height),
                        rare.object_fit,
                        rare.object_pos_x, rare.object_pos_x_pct != 0u,
                        rare.object_pos_y, rare.object_pos_y_pct != 0u,
                        base_uv,
                        out_image.uv, out_image.has_custom_rect, out_image.custom_rect);
                }
            }
        }
    }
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
        return true;
    }

    out_video.has_frame = true;
    out_video.frame.video_id = it->second.video_id;
    out_video.frame.format = (snap->format == DONG_VIDEO_FORMAT_EXTERNAL_TEXTURE)
                                 ? static_cast<uint32_t>(DONG_VIDEO_FORMAT_RGBA8)
                                 : static_cast<uint32_t>(snap->format);
    out_video.frame.color_space = static_cast<uint32_t>(snap->color_space);
    out_video.frame.color_range = static_cast<uint32_t>(snap->color_range);
    out_video.frame.flags =
        ((snap->flags & DONG_VIDEO_FRAME_FLAG_FLIP_Y) ? DONG_VIDEO_YUV_FLAG_FLIP_Y : 0u) |
        ((snap->flags & DONG_VIDEO_FRAME_FLAG_PREMULTIPLIED) ? DONG_VIDEO_YUV_FLAG_PREMULTIPLIED : 0u);
    out_video.frame.uv = {0.0f, 0.0f, 1.0f, 1.0f};
    out_video.tint_premul_rgba8 = 0xFFFFFFFFu;

    const float bw = box.border_box.w;
    const float bh = box.border_box.h;
    if (bw > 0.0f && bh > 0.0f) {
        const uint8_t fit = style.hasDefaultRare() ? DONG_OBJECT_FIT_CONTAIN : style.rare().object_fit;
        const float pos_x = style.hasDefaultRare() ? 50.0f : style.rare().object_pos_x;
        const float pos_y = style.hasDefaultRare() ? 50.0f : style.rare().object_pos_y;
        const bool pos_x_pct = style.hasDefaultRare() ? true : (style.rare().object_pos_x_pct != 0u);
        const bool pos_y_pct = style.hasDefaultRare() ? true : (style.rare().object_pos_y_pct != 0u);
        const render::v2::UvRectV2 full_uv{0.0f, 0.0f, 1.0f, 1.0f};
        applyObjectFitAndPosition(
            box.border_box.x, box.border_box.y, bw, bh,
            static_cast<float>(snap->width), static_cast<float>(snap->height),
            fit, pos_x, pos_x_pct, pos_y, pos_y_pct,
            full_uv,
            out_video.frame.uv, out_video.has_custom_rect, out_video.custom_rect);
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
    pctx->node_emojis.clear();
    const auto backend = pctx->self->makePaintBackend(pctx);
    render::v2::SharedPaintFrontendV2::emitTopLayerSelectPopup(backend, pctx->view->impl, emitter);
    pctx->self->flushCollectedEmojis(*pctx, emitter);
}

bool DongRenderContextV2Impl::textHashLookupCb(void* ctx,
                                               DongNodeHandle node,
                                               uint64_t& out_hash,
                                               float& out_avail_w) {
    auto* pctx = static_cast<PaintFrameCtx*>(ctx);
    if (!pctx || !pctx->view_state) return false;
    pctx->node_emojis.clear();
    auto& ts = pctx->view_state->text_state;
    auto hit = ts.text_hash_by_slot.find(node.index);
    auto ait = ts.text_avail_by_slot.find(node.index);
    if (hit == ts.text_hash_by_slot.end() || ait == ts.text_avail_by_slot.end()) {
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
    if (!pctx || !pctx->self || !pctx->view || run.glyph_count == 0) return false;
    const auto backend = pctx->self->makePaintBackend(pctx);
    return render::v2::SharedPaintFrontendV2::emitTextRunWithShadows(
        backend, pctx->view->impl, layout, run, origin_x, origin_y, out_font_atlas_id, out_instances);
}

void DongRenderContextV2Impl::emitTextExtrasCb(void* ctx,
                                               DongNodeHandle text_node,
                                               const render::ParagraphLayout& layout,
                                               float origin_x,
                                               float origin_y,
                                               render::v2::DrawListEmitterV2& emitter) {
    auto* pctx = static_cast<PaintFrameCtx*>(ctx);
    if (!pctx || !pctx->self || !pctx->view) return;
    render::v2::SharedPaintFrontendV2::emitTextDecorations(
        pctx->view->impl, text_node, layout, origin_x, origin_y, emitter);
    pctx->self->flushCollectedEmojis(*pctx, emitter);
}

void DongRenderContextV2Impl::emitElementExtrasCb(void* ctx,
                                                  DongNodeHandle elem_node,
                                                  const dom::ElementData& elem,
                                                  const dom::ComputedStyleCore& style,
                                                  const render::v2::LayoutBoxV2& box,
                                                  render::v2::RectF shifted_bounds,
                                                  render::v2::DrawListEmitterV2& emitter) {
    auto* pctx = static_cast<PaintFrameCtx*>(ctx);
    if (!pctx || !pctx->self || !pctx->view || !pctx->view_state) return;
    pctx->node_emojis.clear();
    const auto backend = pctx->self->makePaintBackend(pctx);
    render::v2::SharedPaintFrontendV2::emitElementExtras(
        backend, pctx->view_state->text_state, pctx->view->impl,
        elem_node, elem, style, box, shifted_bounds, emitter);
    pctx->self->flushCollectedEmojis(*pctx, emitter);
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
    syncFileSystemEpoch();
    const uint64_t epoch = view->impl.fontFacesEpoch();
    if (vstate.synced_font_faces_epoch == epoch) return;
    vstate.synced_font_faces_epoch = epoch;

    const auto& faces = view->impl.fontFaces();
    if (faces.empty()) return;

    const std::string_view res_root = view->impl.resourceRoot();
    bool added_any = false;
    for (const dom::FontFaceRuleV2& ff : faces) {
        if (ff.family.empty() || ff.src_url.empty()) continue;
        const std::string_view cleaned_url = extractImageUrlPath(ff.src_url);
        const std::string full_path = resolveResourcePath(cleaned_url, res_root);
        if (full_path.empty()) continue;

        const std::string cache_key =
            ff.family + "|" + std::to_string(ff.weight) + "|" + (ff.italic ? "1|" : "0|") + full_path;
        if (loaded_font_faces_.find(cache_key) != loaded_font_faces_.end()) continue;

        // Strictly read @font-face font bytes through DongFileSystem VFS (zero std::ifstream bypass!).
        std::vector<uint8_t> bytes;
        const DongFileSystemResult fs_res = readBinaryViaVfs(full_path, bytes);
        if (fs_res != DONG_FS_OK || bytes.empty()) {
            if (fs_res == DONG_FS_ERR_NOT_FOUND || fs_res == DONG_FS_ERR_INVALID_ARG) {
                loaded_font_faces_[cache_key] = 0u;
            }
            continue;
        }
        const size_t n = font_resolver_.addCustomFontMemory(
            ff.family, bytes.data(), bytes.size(), ff.weight, ff.italic);
        loaded_font_faces_[cache_key] = (n > 0) ? 1u : 0u;
        if (n > 0) added_any = true;
    }
    if (added_any) {
        font_handle_cache_.clear();
        vstate.text_state.clearAll();
        view->impl.markLayoutDirty();
    }
}

void DongRenderContextV2Impl::tagEllipticalClipsInGpuStream() {
    // Fast scan: check if any PushClipRoundedRect item carries kItemFlagEllipticalRadii.
    bool any_ellip = false;
    for (const auto& item : display_list_.items) {
        if (item.kind == render::v2::DisplayItemKindV2::PushClipRoundedRect &&
            (item.flags & render::v2::kItemFlagEllipticalRadii) != 0u) {
            any_ellip = true;
            break;
        }
    }
    if (!any_ellip) return;

    auto resolveScroll = [&](uint16_t slot, float& out_dx, float& out_dy) noexcept {
        out_dx = 0.0f;
        out_dy = 0.0f;
        const size_t n = display_list_.scroll_slots.size();
        uint16_t cur = slot;
        for (uint32_t d = 0u; d < 64u && cur != render::v2::kIdentityScrollSlot && cur < n; ++d) {
            out_dx += display_list_.scroll_slots[cur].offset_x;
            out_dy += display_list_.scroll_slots[cur].offset_y;
            const uint16_t next = display_list_.scroll_slots[cur].parent_slot;
            if (next == cur) break;
            cur = next;
        }
    };

    struct EllipClip {
        float rect[4];
        float radii[4];
    };
    std::vector<EllipClip> ellip_clips;
    for (const auto& item : display_list_.items) {
        if (item.kind == render::v2::DisplayItemKindV2::PushClipRoundedRect &&
            (item.flags & render::v2::kItemFlagEllipticalRadii) != 0u) {
            float dx = 0.0f, dy = 0.0f;
            resolveScroll(item.scroll_slot, dx, dy);
            const render::v2::CornerRadiiV2 r =
                (item.data.clip.radii_index < display_list_.radii.size())
                    ? display_list_.radii[item.data.clip.radii_index]
                    : render::v2::CornerRadiiV2{};
            EllipClip ec{};
            ec.rect[0] = item.bounds.x + dx;
            ec.rect[1] = item.bounds.y + dy;
            ec.rect[2] = ec.rect[0] + item.bounds.w;
            ec.rect[3] = ec.rect[1] + item.bounds.h;
            ec.radii[0] = r.tl;
            ec.radii[1] = r.tr;
            ec.radii[2] = r.br;
            ec.radii[3] = r.bl;
            ellip_clips.push_back(ec);
        }
    }

    auto matchesAnyEllip = [&](const float cr[4], const float cra[4]) noexcept -> bool {
        if (cr[2] <= cr[0] || cr[3] <= cr[1]) return false;
        for (const auto& ec : ellip_clips) {
            if (std::fabs(ec.rect[0] - cr[0]) <= 1e-2f &&
                std::fabs(ec.rect[1] - cr[1]) <= 1e-2f &&
                std::fabs(ec.rect[2] - cr[2]) <= 1e-2f &&
                std::fabs(ec.rect[3] - cr[3]) <= 1e-2f &&
                std::fabs(ec.radii[0] - cra[0]) <= 1e-2f &&
                std::fabs(ec.radii[1] - cra[1]) <= 1e-2f &&
                std::fabs(ec.radii[2] - cra[2]) <= 1e-2f &&
                std::fabs(ec.radii[3] - cra[3]) <= 1e-2f) {
                return true;
            }
        }
        return false;
    };

    for (auto& inst : gpu_stream_.uber_instances) {
        if (matchesAnyEllip(inst.clip_rect, inst.clip_radii)) {
            inst.flags |= DONG_UBER_FLAG_ELLIPTICAL_CLIP;
        }
    }
    for (auto& vinst : gpu_stream_.video_instances) {
        if (matchesAnyEllip(vinst.clip_rect, vinst.clip_radii)) {
            vinst.flags |= DONG_VIDEO_YUV_FLAG_ELLIPTICAL_CLIP;
        }
    }
    for (auto& bf : gpu_stream_.backdrop_filters) {
        if (matchesAnyEllip(bf.clip_rect, bf.clip_radii)) {
            bf.flags |= DONG_FILTER_FLAG_ELLIPTICAL_CLIP;
        }
    }
}

DongResult DongRenderContextV2Impl::renderView(DongView* view,
                                               DongRenderTargetV2 target,
                                               const float clear_rgba[4],
                                               bool clear,
                                               DongRenderFrameStatsV2* out_stats) {
    if (!initialized_ || !view) return DONG_RESULT_ERR_INVALID_ARG;
    if (target == DONG_INVALID_RENDER_TARGET_V2) return DONG_RESULT_ERR_INVALID_HANDLE;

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

    const uint64_t frame_id = ++frame_counter_;
    emoji_atlas_.beginFrame(frame_id);
    if (image_atlas_) image_atlas_->beginFrame(frame_id);
    slug_text_.slugCache().beginFrame(frame_id);

    // Ensure <style> sheets (including @font-face rules) are compiled before syncing custom VFS fonts!
    if (view->impl.isStylesDirty()) {
        (void)view->impl.recomputeStyles();
    }
    syncViewFontFaces(view, vstate);

    PaintFrameCtx pctx{};
    pctx.self = this;
    pctx.view = view;
    pctx.view_state = &vstate;
    const render::v2::SharedPaintBackend paint_backend = makePaintBackend(&pctx);

    if (view->impl.isStylesDirty() || view->impl.isLayoutDirty()) {
        vstate.text_state.clearLayoutKeys();
        const DongResult lr = view->impl.computeLayout();
        if (lr != DONG_RESULT_OK) return lr;

        render::v2::SharedPaintFrontendV2::reconcileTextWidths(
            paint_backend, vstate.text_state, view);
    }

    uploadViewVideoFrames(view, vstate);

    display_list_.reset();
    render::v2::DrawListEmitterV2 emitter(display_list_);

    render::v2::SharedPaintFrontendV2::emitCanvasBackground(
        view->impl, target_w, target_h, emitter, false);

    render::v2::PainterV2Input pin{};
    pin.arena = &view->impl.arena();
    pin.styles = view->impl.stylesData();
    pin.style_count = view->impl.stylesCount();
    pin.root = view->impl.rootHandle();
    pin.text_cache = &vstate.text_state.text_cache;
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

    pctx.node_emojis.clear();
    render::v2::SharedPaintFrontendV2::emitSceneGraph(paint_backend, view->impl, emitter);
    flushCollectedEmojis(pctx, emitter);

    render::v2::SharedPaintFrontendV2::emitDirectDrawQuads(view->impl, emitter, nullptr);

    pctx.node_emojis.clear();
    render::v2::SharedPaintFrontendV2::emitDirectDrawTexts(paint_backend, view->impl, emitter);
    flushCollectedEmojis(pctx, emitter);

    flushPendingAtlasAndImageUploads();

    batch_compiler_.compile(display_list_, gpu_stream_);
    tagEllipticalClipsInGpuStream();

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
        out_stats->shaping_passes = vstate.text_state.text_cache.stats().shaping_passes;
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
    if (!ops_.readback_texture_rgba8) return DONG_RESULT_ERR_NOT_IMPLEMENTED;

    uint32_t w = 0u, h = 0u;
    if (!ops_.readback_texture_rgba8(ops_.user_data, target, nullptr, 0u, &w, &h) || w == 0u || h == 0u) {
        return DONG_RESULT_ERR_INTERNAL;
    }
    *out_width = w;
    *out_height = h;
    const size_t required = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
    if (!out_rgba || capacity_bytes < required) {
        return DONG_RESULT_ERR_BUFFER_TOO_SMALL;
    }
    if (!ops_.readback_texture_rgba8(ops_.user_data, target, out_rgba, capacity_bytes, &w, &h)) {
        return DONG_RESULT_ERR_INTERNAL;
    }
    return DONG_RESULT_OK;
}

DongResult DongRenderContextV2Impl::saveBmp(DongRenderTargetV2 target, const char* path) {
    if (!initialized_ || !path || !path[0]) return DONG_RESULT_ERR_INVALID_ARG;
    if (target == DONG_INVALID_RENDER_TARGET_V2) return DONG_RESULT_ERR_INVALID_HANDLE;
    if (!ops_.readback_texture_rgba8) return DONG_RESULT_ERR_NOT_IMPLEMENTED;

    uint32_t w = 0u, h = 0u;
    if (!ops_.readback_texture_rgba8(ops_.user_data, target, nullptr, 0u, &w, &h) || w == 0u || h == 0u) {
        return DONG_RESULT_ERR_INTERNAL;
    }
    const size_t bytes = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
    readback_scratch_.resize(bytes);
    if (!ops_.readback_texture_rgba8(ops_.user_data, target, readback_scratch_.data(), bytes, &w, &h)) {
        return DONG_RESULT_ERR_INTERNAL;
    }
    unpremultiplyRgba8(readback_scratch_);
    return writeBmp32TopDown(path, w, h, readback_scratch_.data())
               ? DONG_RESULT_OK
               : DONG_RESULT_ERR_INTERNAL;
}

DongResult DongRenderContextV2Impl::savePng(DongRenderTargetV2 target, const char* path) {
    if (!initialized_ || !path || !path[0]) return DONG_RESULT_ERR_INVALID_ARG;
    if (target == DONG_INVALID_RENDER_TARGET_V2) return DONG_RESULT_ERR_INVALID_HANDLE;
    if (!ops_.readback_texture_rgba8) return DONG_RESULT_ERR_NOT_IMPLEMENTED;

    uint32_t w = 0u, h = 0u;
    if (!ops_.readback_texture_rgba8(ops_.user_data, target, nullptr, 0u, &w, &h) || w == 0u || h == 0u) {
        return DONG_RESULT_ERR_INTERNAL;
    }
    const size_t bytes = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
    readback_scratch_.resize(bytes);
    if (!ops_.readback_texture_rgba8(ops_.user_data, target, readback_scratch_.data(), bytes, &w, &h)) {
        return DONG_RESULT_ERR_INTERNAL;
    }
    unpremultiplyRgba8(readback_scratch_);
    return writePngRgba8(path, w, h, readback_scratch_.data())
               ? DONG_RESULT_OK
               : DONG_RESULT_ERR_INTERNAL;
}

} // namespace dong::core

// ============================================================================
// Public C11 ABI exports (dong_render_v2.h)
// ============================================================================

extern "C" {

DONG_API DongRenderContextV2* dong_render_ctx_v2_create(
    const DongRenderCtxConfigV2* config) {
    auto* ctx = new (std::nothrow) DongRenderContextV2();
    if (!ctx) return nullptr;
    if (!ctx->impl.initAuto(config)) {
        delete ctx;
        return nullptr;
    }
    return ctx;
}

DONG_API DongRenderContextV2* dong_render_ctx_v2_create_with_ops(
    const DongGpuOpsV2* gpu_ops,
    DongShaderTargetV2 shader_target,
    const DongGpuSurfaceOpsV2* surface_ops,
    const char* device_name) {
    auto* ctx = new (std::nothrow) DongRenderContextV2();
    if (!ctx) return nullptr;
    if (!ctx->impl.initWithOps(gpu_ops, shader_target, surface_ops, device_name)) {
        delete ctx;
        return nullptr;
    }
    return ctx;
}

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

DONG_API DongGpuBackendKindV2 dong_render_ctx_v2_backend_kind(const DongRenderContextV2* ctx) {
    if (!ctx) return DONG_GPU_BACKEND_AUTO;
    return ctx->impl.backendKind();
}

DONG_API const char* dong_render_ctx_v2_device_name(const DongRenderContextV2* ctx) {
    if (!ctx) return "";
    return ctx->impl.deviceName();
}

DONG_API const DongGpuOpsV2* dong_render_ctx_v2_get_gpu_ops(const DongRenderContextV2* ctx) {
    if (!ctx) return nullptr;
    return ctx->impl.gpuOps();
}

DONG_API const DongGpuSurfaceOpsV2* dong_render_ctx_v2_get_surface_ops(const DongRenderContextV2* ctx) {
    if (!ctx) return nullptr;
    return ctx->impl.surfaceOps();
}

DONG_API void* dong_render_ctx_v2_get_vulkan_ops(DongRenderContextV2* ctx) {
    if (!ctx) return nullptr;
    return ctx->impl.vulkanOpsRaw();
}

DONG_API void* dong_render_ctx_v2_get_metal_ops(DongRenderContextV2* ctx) {
    if (!ctx) return nullptr;
    return ctx->impl.metalOpsRaw();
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
