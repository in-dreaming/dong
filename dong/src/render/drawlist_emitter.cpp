/**
 * @file drawlist_emitter.cpp
 * @brief Translates internal compact GPUCommandList into the public dong_draw_cmd_t array.
 *
 * UberQuadBatch commands are expanded into individual draw commands (RECT,
 * ROUNDED_RECT, SHADOW) based on the material ID stored in each instance's
 * params[0]. DrawNineSliceQuad commands are expanded into 3x3 DONG_DRAW_CMD_IMAGE
 * sub-quads (or a full quad when border widths are zero), and ApplyMaskConicGradient
 * is emitted as DONG_DRAW_CMD_CONIC_GRADIENT. All storage is owned per DrawListEmitter
 * (per EngineView).
 */

#include "drawlist_emitter.hpp"
#include "gpu_ir.hpp"
#include "dong_platform.h"
#include "dong_file_system.h"
#include "dong_image_decoder.h"
#include "../world/decal.hpp"
#include "../world/world_overlay.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <string_view>
#include <utility>

namespace dong::render {

namespace {

uint16_t readBE16(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

uint32_t readBE32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

uint16_t readLE16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
}

uint32_t readLE24(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16);
}

uint32_t readLE32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

bool probeImageDimensionsFromBytes(const uint8_t* data, size_t len,
                                   uint32_t& out_w, uint32_t& out_h) {
    out_w = 0;
    out_h = 0;
    if (!data || len < 10) return false;

    // PNG: 8-byte signature + IHDR chunk (4 len + 4 "IHDR" + 4 width + 4 height)
    static constexpr uint8_t kPngSig[8] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    if (len >= 24 && std::memcmp(data, kPngSig, 8) == 0 &&
        std::memcmp(data + 12, "IHDR", 4) == 0) {
        const uint32_t w = readBE32(data + 16);
        const uint32_t h = readBE32(data + 20);
        if (w > 0 && h > 0) {
            out_w = w;
            out_h = h;
            return true;
        }
        return false;
    }

    // GIF: "GIF87a" or "GIF89a" + LE16 width + LE16 height
    if (len >= 10 &&
        (std::memcmp(data, "GIF87a", 6) == 0 || std::memcmp(data, "GIF89a", 6) == 0)) {
        const uint32_t w = readLE16(data + 6);
        const uint32_t h = readLE16(data + 8);
        if (w > 0 && h > 0) {
            out_w = w;
            out_h = h;
            return true;
        }
        return false;
    }

    // BMP: "BM" + DIB header
    if (len >= 22 && data[0] == 'B' && data[1] == 'M') {
        const uint32_t dib_size = readLE32(data + 14);
        if (dib_size >= 40 && len >= 26) {
            const int32_t raw_w = static_cast<int32_t>(readLE32(data + 18));
            const int32_t raw_h = static_cast<int32_t>(readLE32(data + 22));
            const int64_t aw = raw_w < 0 ? -static_cast<int64_t>(raw_w) : static_cast<int64_t>(raw_w);
            const int64_t ah = raw_h < 0 ? -static_cast<int64_t>(raw_h) : static_cast<int64_t>(raw_h);
            if (aw > 0 && ah > 0) {
                out_w = static_cast<uint32_t>(aw);
                out_h = static_cast<uint32_t>(ah);
                return true;
            }
        } else if (dib_size == 12 && len >= 22) {
            const uint32_t w = readLE16(data + 18);
            const uint32_t h = readLE16(data + 20);
            if (w > 0 && h > 0) {
                out_w = w;
                out_h = h;
                return true;
            }
        }
        return false;
    }

    // WebP: "RIFF" <size> "WEBP" <VP8 /VP8L/VP8X>
    if (len >= 25 && std::memcmp(data, "RIFF", 4) == 0 && std::memcmp(data + 8, "WEBP", 4) == 0) {
        if (len >= 30 && std::memcmp(data + 12, "VP8 ", 4) == 0 &&
            data[23] == 0x9D && data[24] == 0x01 && data[25] == 0x2A) {
            out_w = static_cast<uint32_t>(readLE16(data + 26) & 0x3FFFu);
            out_h = static_cast<uint32_t>(readLE16(data + 28) & 0x3FFFu);
            return out_w > 0 && out_h > 0;
        }
        if (len >= 25 && std::memcmp(data + 12, "VP8L", 4) == 0 && data[20] == 0x2F) {
            const uint32_t bits = readLE32(data + 21);
            out_w = (bits & 0x3FFFu) + 1u;
            out_h = ((bits >> 14) & 0x3FFFu) + 1u;
            return out_w > 0 && out_h > 0;
        }
        if (len >= 30 && std::memcmp(data + 12, "VP8X", 4) == 0) {
            out_w = readLE24(data + 24) + 1u;
            out_h = readLE24(data + 27) + 1u;
            return out_w > 0 && out_h > 0;
        }
    }

    // JPEG: SOI (0xFF 0xD8) followed by marker segments until SOF*
    if (len >= 4 && data[0] == 0xFF && data[1] == 0xD8) {
        size_t pos = 2;
        while (pos + 1 < len) {
            if (data[pos] != 0xFF) {
                ++pos;
                continue;
            }
            while (pos < len && data[pos] == 0xFF) {
                ++pos;
            }
            if (pos >= len) break;
            const uint8_t marker = data[pos++];
            if (marker == 0x00 || marker == 0x01 || (marker >= 0xD0 && marker <= 0xD8)) {
                continue;
            }
            if (marker == 0xD9 || marker == 0xDA) {
                break;
            }
            if (pos + 2 > len) break;
            const uint16_t seg_len = readBE16(data + pos);
            if (seg_len < 2 || pos + seg_len > len) break;

            const bool is_sof =
                (marker >= 0xC0 && marker <= 0xC3) ||
                (marker >= 0xC5 && marker <= 0xC7) ||
                (marker >= 0xC9 && marker <= 0xCB) ||
                (marker >= 0xCD && marker <= 0xCF);
            if (is_sof && seg_len >= 7 && pos + 7 <= len) {
                const uint32_t h = readBE16(data + pos + 3);
                const uint32_t w = readBE16(data + pos + 5);
                if (w > 0 && h > 0) {
                    out_w = w;
                    out_h = h;
                    return true;
                }
                return false;
            }
            pos += seg_len;
        }
    }

    return false;
}

int base64CharValue(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+' || c == '-') return 62;
    if (c == '/' || c == '_') return 63;
    return -1;
}

bool decodeBase64Prefix(std::string_view input, size_t max_bytes, std::vector<uint8_t>& out) {
    out.clear();
    out.reserve(std::min(max_bytes, (input.size() * 3) / 4 + 4));

    uint32_t accum = 0;
    int bits = 0;
    for (unsigned char ch : input) {
        if (std::isspace(ch)) continue;
        if (ch == '=') break;
        const int val = base64CharValue(ch);
        if (val < 0) return false;
        accum = (accum << 6) | static_cast<uint32_t>(val);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<uint8_t>((accum >> bits) & 0xFFu));
            if (out.size() >= max_bytes) {
                break;
            }
        }
    }
    return !out.empty();
}

bool probeImageDimensionsFromSource(const std::string& image_src,
                                    uint32_t& out_w,
                                    uint32_t& out_h) {
    out_w = 0;
    out_h = 0;
    if (image_src.empty()) return false;

    static constexpr size_t kMaxHeaderProbeBytes = 65536u;

    // 1. Inline data: URI (e.g. data:image/png;base64,...)
    if (image_src.rfind("data:", 0) == 0) {
        const size_t comma = image_src.find(',');
        if (comma == std::string::npos) return false;
        std::string_view header(image_src.data() + 5, comma - 5);
        std::string_view payload(image_src.data() + comma + 1, image_src.size() - comma - 1);
        if (header.find(";base64") != std::string_view::npos) {
            std::vector<uint8_t> bytes;
            if (!decodeBase64Prefix(payload, kMaxHeaderProbeBytes, bytes)) {
                return false;
            }
            return probeImageDimensionsFromBytes(bytes.data(), bytes.size(), out_w, out_h);
        }
        return false;
    }

    // Skip remote / virtual streams that are not local files.
    if (image_src.rfind("http://", 0) == 0 ||
        image_src.rfind("https://", 0) == 0 ||
        image_src.rfind("video://", 0) == 0 ||
        image_src.rfind("external://", 0) == 0) {
        return false;
    }

    // 2. Local file path or file:// URI
    std::string path = image_src;
    if (path.rfind("file://", 0) == 0) {
        path = path.substr(7);
        if (path.size() >= 3 && path[0] == '/' &&
            std::isalpha(static_cast<unsigned char>(path[1])) && path[2] == ':') {
            path.erase(path.begin());
        }
    }

    std::vector<uint8_t> header_buf;
    {
        std::ifstream f(path, std::ios::binary);
        if (f.is_open()) {
            header_buf.resize(kMaxHeaderProbeBytes);
            f.read(reinterpret_cast<char*>(header_buf.data()),
                   static_cast<std::streamsize>(header_buf.size()));
            const std::streamsize got = f.gcount();
            if (got > 0) {
                header_buf.resize(static_cast<size_t>(got));
                if (probeImageDimensionsFromBytes(header_buf.data(), header_buf.size(), out_w, out_h)) {
                    return true;
                }
            } else {
                header_buf.clear();
            }
        }
    }

    // 3. Fallback via injected DongFileSystem (e.g. .dpkg virtual assets) + optional DongImageDecoder
    DongPlatform* platform = dong_platform_get();
    DongFileSystem* fs = platform ? dong_platform_get_file_system(platform) : nullptr;
    if (fs) {
        DongFileData file_data{};
        if (dong_fs_read_all(fs, path.c_str(), &file_data) == DONG_FS_OK &&
            file_data.data && file_data.size > 0) {
            bool ok = probeImageDimensionsFromBytes(
                static_cast<const uint8_t*>(file_data.data), file_data.size, out_w, out_h);
            if (!ok) {
                if (DongImageDecoder* decoder = dong_platform_get_image_decoder(platform)) {
                    DongDecodedImage decoded{};
                    if (dong_image_decode(decoder, file_data.data, file_data.size, &decoded) == DONG_IMAGE_OK) {
                        out_w = decoded.width;
                        out_h = decoded.height;
                        ok = (out_w > 0 && out_h > 0);
                        dong_image_free(decoder, &decoded);
                    }
                }
            }
            dong_fs_free_data(fs, &file_data);
            return ok;
        }
        dong_fs_free_data(fs, &file_data);
    }

    return false;
}

float toNormalizedSliceInset(float slice_val, uint32_t tex_dim) {
    if (slice_val <= 0.0f) return 0.0f;
    if (slice_val > 1.0f && tex_dim > 0) {
        return std::clamp(slice_val / static_cast<float>(tex_dim), 0.0f, 1.0f);
    }
    return std::clamp(slice_val, 0.0f, 1.0f);
}

} // namespace

void DrawListEmitter::clear() {
    commands_.clear();
    glyph_storage_.clear();
    gradient_stop_storage_.clear();
    decal_texture_paths_.clear();
}

void DrawListEmitter::resetTextures() {
    image_ids_.clear();
    texture_records_.clear();
    font_ids_.clear();
    font_paths_.clear();
}

uint16_t DrawListEmitter::getOrRegisterFontId(const std::string& font_path) {
    if (font_path.empty()) {
        return 0u;
    }
    auto it = font_ids_.find(font_path);
    if (it != font_ids_.end()) {
        return it->second;
    }
    if (font_paths_.size() >= 65534u) {
        return 0u;
    }
    font_paths_.push_back(font_path);
    const uint16_t id = static_cast<uint16_t>(font_paths_.size());
    font_ids_.emplace(font_path, id);
    return id;
}

const char* DrawListEmitter::getFontPath(uint32_t font_id) const {
    if (font_id == 0u || font_id > font_paths_.size()) {
        return nullptr;
    }
    return font_paths_[font_id - 1u].c_str();
}

uint32_t DrawListEmitter::getOrRegisterImageId(const std::string& image_src) {
    if (image_src.empty()) {
        return 0;
    }
    auto it = image_ids_.find(image_src);
    if (it != image_ids_.end()) {
        return it->second;
    }
    uint32_t w = 0;
    uint32_t h = 0;
    (void)probeImageDimensionsFromSource(image_src, w, h);
    texture_records_.push_back(TextureRecord{image_src, w, h, nullptr});
    const uint32_t id = static_cast<uint32_t>(texture_records_.size());
    image_ids_.emplace(image_src, id);
    return id;
}

void DrawListEmitter::setTextureMetadata(const std::string& image_src,
                                         uint32_t width,
                                         uint32_t height,
                                         void* native_handle) {
    if (image_src.empty()) return;
    const uint32_t id = getOrRegisterImageId(image_src);
    if (id == 0 || id > texture_records_.size()) return;
    TextureRecord& rec = texture_records_[id - 1];
    if (width > 0) rec.width = width;
    if (height > 0) rec.height = height;
    if (native_handle != nullptr) rec.native_handle = native_handle;
}

bool DrawListEmitter::getTextureInfo(uint32_t image_id, dong_drawlist_texture_info_t* out_info) const {
    if (!out_info || image_id == 0 || image_id > texture_records_.size()) {
        return false;
    }
    const TextureRecord& rec = texture_records_[image_id - 1];
    std::memset(out_info, 0, sizeof(*out_info));
    out_info->image_id = image_id;
    out_info->width = rec.width;
    out_info->height = rec.height;
    out_info->source_path = rec.source_path.c_str();
    out_info->native_handle = rec.native_handle;
    return true;
}

void DrawListEmitter::emit(const GPUCommandList& gpu_cmds,
                           const world::DecalManager* decals,
                           const world::WorldOverlayManager* overlays) {
    clear();

    const size_t estimate =
        gpu_cmds.commands.size() +
        gpu_cmds.uber_instance_pool.size() +
        (decals ? decals->count() : 0) +
        (overlays ? overlays->count() : 0);
    commands_.reserve(estimate);

    // Track (command_index, storage_offset) so backing vectors can grow freely
    // without invalidating data pointers before final fixup.
    std::vector<std::pair<size_t, size_t>> glyph_fixups;
    std::vector<std::pair<size_t, size_t>> stop_fixups;
    std::vector<std::pair<size_t, size_t>> decal_path_fixups;

    auto emitGradientCmd = [&](dong_draw_cmd_type_t cmd_type, const GradientPayload& p) {
        const GradientColorStop* src_stops = gpu_cmds.gradientStops(p);
        dong_draw_cmd_t out{};
        std::memset(&out, 0, sizeof(out));
        out.type = cmd_type;
        out.rect = {p.rect.x, p.rect.y, p.rect.width, p.rect.height};
        out.radius = p.radius;
        out.gradient_angle = p.angle_deg;
        out.stop_count = src_stops ? p.stop_count : 0u;
        const size_t cmd_idx = commands_.size();
        if (src_stops && p.stop_count > 0) {
            const size_t stop_offset = gradient_stop_storage_.size();
            gradient_stop_storage_.reserve(stop_offset + p.stop_count);
            for (uint32_t i = 0; i < p.stop_count; ++i) {
                dong_draw_gradient_stop_t s{};
                s.position = src_stops[i].position;
                s.color = {src_stops[i].color.r,
                           src_stops[i].color.g,
                           src_stops[i].color.b,
                           src_stops[i].color.a};
                gradient_stop_storage_.push_back(s);
            }
            stop_fixups.emplace_back(cmd_idx, stop_offset);
        }
        commands_.push_back(out);
    };

    for (const auto& cmd : gpu_cmds.commands) {
        dong_draw_cmd_t out{};
        std::memset(&out, 0, sizeof(out));

        switch (cmd.type) {
            case GPUCommandType::DrawInstancedQuads: {
                if (cmd.payload_offset == FrameArena::kInvalidOffset) break;
                const auto& p = gpu_cmds.payload<QuadPayload>(cmd);
                out.type = DONG_DRAW_CMD_RECT;
                out.rect = {p.rect.x, p.rect.y, p.rect.width, p.rect.height};
                out.color = {p.color.r, p.color.g, p.color.b, p.color.a};
                commands_.push_back(out);
                break;
            }

            case GPUCommandType::DrawRoundedRectQuad: {
                if (cmd.payload_offset == FrameArena::kInvalidOffset) break;
                const auto& p = gpu_cmds.payload<QuadPayload>(cmd);
                out.type = DONG_DRAW_CMD_ROUNDED_RECT;
                out.rect = {p.rect.x, p.rect.y, p.rect.width, p.rect.height};
                out.color = {p.color.r, p.color.g, p.color.b, p.color.a};
                out.radius = p.radius;
                out.stroke_width = p.stroke_width;
                commands_.push_back(out);
                break;
            }

            case GPUCommandType::DrawImageQuad: {
                if (cmd.payload_offset == FrameArena::kInvalidOffset) break;
                const auto& p = gpu_cmds.payload<ImagePayload>(cmd);
                out.type = DONG_DRAW_CMD_IMAGE;
                out.rect = {p.rect.x, p.rect.y, p.rect.width, p.rect.height};
                out.color = {p.color.r, p.color.g, p.color.b, p.color.a};
                out.opacity = p.opacity;
                out.image_id = getOrRegisterImageId(gpu_cmds.getImageSrc(p.image_id));
                out.uv[0] = 0.0f;
                out.uv[1] = 0.0f;
                out.uv[2] = 1.0f;
                out.uv[3] = 1.0f;
                commands_.push_back(out);
                break;
            }

            case GPUCommandType::DrawNineSliceQuad: {
                if (cmd.payload_offset == FrameArena::kInvalidOffset) break;
                const auto& p = gpu_cmds.payload<NineSlicePayload>(cmd);
                const uint32_t img_id = getOrRegisterImageId(gpu_cmds.getImageSrc(p.image_id));
                uint32_t tex_w = 0;
                uint32_t tex_h = 0;
                if (img_id > 0 && img_id <= texture_records_.size()) {
                    tex_w = texture_records_[img_id - 1].width;
                    tex_h = texture_records_[img_id - 1].height;
                }

                const float w = std::max(0.0f, p.rect.width);
                const float h = std::max(0.0f, p.rect.height);
                if (w <= 0.0f || h <= 0.0f) break;

                float wl = std::max(0.0f, p.width_left);
                float wr = std::max(0.0f, p.width_right);
                float wt = std::max(0.0f, p.width_top);
                float wb = std::max(0.0f, p.width_bottom);

                if (wl + wr > w && (wl + wr) > 0.0f) {
                    const float s = w / (wl + wr);
                    wl *= s;
                    wr *= s;
                }
                if (wt + wb > h && (wt + wb) > 0.0f) {
                    const float s = h / (wt + wb);
                    wt *= s;
                    wb *= s;
                }

                const bool has_slices = (wl > 0.0f || wr > 0.0f || wt > 0.0f || wb > 0.0f);
                if (!has_slices) {
                    out.type = DONG_DRAW_CMD_IMAGE;
                    out.rect = {p.rect.x, p.rect.y, w, h};
                    out.color = {p.color.r, p.color.g, p.color.b, p.color.a};
                    out.opacity = p.opacity;
                    out.image_id = img_id;
                    out.uv[0] = 0.0f;
                    out.uv[1] = 0.0f;
                    out.uv[2] = 1.0f;
                    out.uv[3] = 1.0f;
                    commands_.push_back(out);
                    break;
                }

                float sl = toNormalizedSliceInset(p.slice_left, tex_w);
                float sr = toNormalizedSliceInset(p.slice_right, tex_w);
                float st = toNormalizedSliceInset(p.slice_top, tex_h);
                float sb = toNormalizedSliceInset(p.slice_bottom, tex_h);
                if (sl + sr > 1.0f) {
                    const float s = 1.0f / (sl + sr);
                    sl *= s;
                    sr *= s;
                }
                if (st + sb > 1.0f) {
                    const float s = 1.0f / (st + sb);
                    st *= s;
                    sb *= s;
                }

                const float xs[4] = {p.rect.x, p.rect.x + wl, p.rect.x + w - wr, p.rect.x + w};
                const float ys[4] = {p.rect.y, p.rect.y + wt, p.rect.y + h - wb, p.rect.y + h};
                const float us[4] = {0.0f, sl, 1.0f - sr, 1.0f};
                const float vs[4] = {0.0f, st, 1.0f - sb, 1.0f};

                for (int row = 0; row < 3; ++row) {
                    const float cell_h = ys[row + 1] - ys[row];
                    if (cell_h <= 0.0f) continue;
                    for (int col = 0; col < 3; ++col) {
                        const float cell_w = xs[col + 1] - xs[col];
                        if (cell_w <= 0.0f) continue;
                        dong_draw_cmd_t cell{};
                        std::memset(&cell, 0, sizeof(cell));
                        cell.type = DONG_DRAW_CMD_IMAGE;
                        cell.rect = {xs[col], ys[row], cell_w, cell_h};
                        cell.color = {p.color.r, p.color.g, p.color.b, p.color.a};
                        cell.opacity = p.opacity;
                        cell.image_id = img_id;
                        cell.uv[0] = us[col];
                        cell.uv[1] = vs[row];
                        cell.uv[2] = us[col + 1];
                        cell.uv[3] = vs[row + 1];
                        commands_.push_back(cell);
                    }
                }
                break;
            }

            case GPUCommandType::DrawShadowQuad: {
                if (cmd.payload_offset == FrameArena::kInvalidOffset) break;
                const auto& p = gpu_cmds.payload<QuadPayload>(cmd);
                out.type = DONG_DRAW_CMD_SHADOW;
                out.rect = {p.rect.x, p.rect.y, p.rect.width, p.rect.height};
                out.color = {p.color.r, p.color.g, p.color.b, p.color.a};
                out.radius = p.radius;
                out.blur = p.blur;
                commands_.push_back(out);
                break;
            }

            case GPUCommandType::DrawText: {
                if (cmd.payload_offset == FrameArena::kInvalidOffset) break;
                const auto& p = gpu_cmds.payload<TextPayload>(cmd);
                const GlyphInstance* src_glyphs = gpu_cmds.glyphs(p);
                out.type = DONG_DRAW_CMD_TEXT;
                out.rect = {p.rect.x, p.rect.y, p.rect.width, p.rect.height};
                out.color = {p.color.r, p.color.g, p.color.b, p.color.a};
                out.text_font_size = p.font_size;
                out.text_baseline_x = p.baseline_x;
                out.text_baseline_y = p.baseline_y;
                out.glyph_count = src_glyphs ? p.glyph_count : 0u;
                const size_t cmd_idx = commands_.size();
                if (src_glyphs && p.glyph_count > 0) {
                    const size_t glyph_offset = glyph_storage_.size();
                    glyph_storage_.reserve(glyph_offset + p.glyph_count);
                    for (uint32_t i = 0; i < p.glyph_count; ++i) {
                        const auto& src = src_glyphs[i];
                        dong_draw_glyph_t g{};
                        g.glyph_id = src.glyph_id;
                        g.pen_x_units = src.pen_x_units;
                        g.pen_y_units = src.pen_y_units;
                        g.font_path_index = getOrRegisterFontId(
                            gpu_cmds.resolveGlyphFont(p, src.font_path_index));
                        g._pad = 0;
                        g.units_per_em = src.units_per_em;
                        glyph_storage_.push_back(g);
                    }
                    glyph_fixups.emplace_back(cmd_idx, glyph_offset);
                }
                commands_.push_back(out);
                break;
            }

            case GPUCommandType::DrawGradientQuad: {
                if (cmd.payload_offset == FrameArena::kInvalidOffset) break;
                emitGradientCmd(DONG_DRAW_CMD_GRADIENT, gpu_cmds.payload<GradientPayload>(cmd));
                break;
            }

            case GPUCommandType::DrawConicGradientQuad:
            case GPUCommandType::ApplyMaskConicGradient: {
                if (cmd.payload_offset == FrameArena::kInvalidOffset) break;
                emitGradientCmd(DONG_DRAW_CMD_CONIC_GRADIENT, gpu_cmds.payload<GradientPayload>(cmd));
                break;
            }

            case GPUCommandType::DrawHostView: {
                if (cmd.payload_offset == FrameArena::kInvalidOffset) break;
                const auto& p = gpu_cmds.payload<HostViewPayload>(cmd);
                out.type = DONG_DRAW_CMD_HOST_VIEW;
                out.rect = {p.rect.x, p.rect.y, p.rect.width, p.rect.height};
                out.host_view_id = p.host_view_id;
                out.opacity = p.opacity;
                commands_.push_back(out);
                break;
            }

            case GPUCommandType::BeginIsolatedLayer: {
                if (cmd.payload_offset == FrameArena::kInvalidOffset) break;
                const auto& p = gpu_cmds.payload<LayerPayload>(cmd);
                out.type = DONG_DRAW_CMD_LAYER_PUSH;
                out.rect = {p.bounds.x, p.bounds.y, p.bounds.width, p.bounds.height};
                out.opacity = p.opacity;
                commands_.push_back(out);
                break;
            }

            case GPUCommandType::EndIsolatedLayer:
                out.type = DONG_DRAW_CMD_LAYER_POP;
                commands_.push_back(out);
                break;

            case GPUCommandType::PushClipRect: {
                if (cmd.payload_offset == FrameArena::kInvalidOffset) break;
                const auto& p = gpu_cmds.payload<ClipPayload>(cmd);
                out.type = DONG_DRAW_CMD_CLIP_PUSH;
                out.rect = {p.rect.x, p.rect.y, p.rect.width, p.rect.height};
                out.radius = p.radius;
                commands_.push_back(out);
                break;
            }

            case GPUCommandType::PopClip:
                out.type = DONG_DRAW_CMD_CLIP_POP;
                commands_.push_back(out);
                break;

            case GPUCommandType::UberQuadBatch: {
                const uint32_t offset = cmd.uberOffset();
                const uint32_t count = cmd.uberCount();
                for (uint32_t i = 0; i < count; ++i) {
                    const uint32_t idx = offset + i;
                    if (idx >= gpu_cmds.uber_instance_pool.size()) break;

                    const UberQuadInstance& inst = gpu_cmds.uber_instance_pool[idx];

                    dong_draw_cmd_t uber_out{};
                    std::memset(&uber_out, 0, sizeof(uber_out));

                    uber_out.rect = {inst.rect[0], inst.rect[1], inst.rect[2], inst.rect[3]};
                    uber_out.color = {inst.color[0], inst.color[1], inst.color[2], inst.color[3]};

                    const float material = inst.params[0];
                    const float radius = inst.params[1];
                    const float stroke = inst.params[2];
                    const float blur_val = inst.params[3];

                    if (material == UberQuadMaterial::kSolid) {
                        uber_out.type = DONG_DRAW_CMD_RECT;
                    } else if (material == UberQuadMaterial::kRounded) {
                        uber_out.type = DONG_DRAW_CMD_ROUNDED_RECT;
                        uber_out.radius = radius;
                        uber_out.stroke_width = stroke;
                    } else if (material == UberQuadMaterial::kShadow) {
                        uber_out.type = DONG_DRAW_CMD_SHADOW;
                        uber_out.radius = radius;
                        uber_out.blur = blur_val;
                    } else {
                        uber_out.type = DONG_DRAW_CMD_RECT;
                    }

                    commands_.push_back(uber_out);
                }
                break;
            }

            // Skip internal frame/pass management commands
            case GPUCommandType::BeginFrame:
            case GPUCommandType::EndFrame:
            case GPUCommandType::BeginPass:
            case GPUCommandType::EndPass:
            default:
                continue;
        }
    }

    if (decals) {
        for (const auto& d : decals->getDecals()) {
            if (!d.visible) continue;
            dong_draw_cmd_t out{};
            std::memset(&out, 0, sizeof(out));
            out.type = DONG_DRAW_CMD_DECAL;
            out.color = {d.color_r, d.color_g, d.color_b, d.color_a};
            out.decal.position[0] = d.world_x;
            out.decal.position[1] = d.world_y;
            out.decal.position[2] = d.world_z;
            out.decal.direction[0] = d.dir_x;
            out.decal.direction[1] = d.dir_y;
            out.decal.direction[2] = d.dir_z;
            out.decal.size[0] = d.width;
            out.decal.size[1] = d.height;
            out.decal.depth = d.depth;
            out.decal.normal_threshold = d.normal_threshold;
            out.decal.rotation = d.rotation;
            const size_t cmd_idx = commands_.size();
            if (!d.texture_path.empty()) {
                const size_t path_idx = decal_texture_paths_.size();
                decal_texture_paths_.push_back(d.texture_path);
                decal_path_fixups.emplace_back(cmd_idx, path_idx);
            }
            commands_.push_back(out);
        }
    }

    if (overlays) {
        for (const auto& ov : overlays->getOverlays()) {
            if (!ov.visible) continue;
            dong_draw_cmd_t out{};
            std::memset(&out, 0, sizeof(out));
            out.type = DONG_DRAW_CMD_WORLD_OVERLAY;
            out.rect = {0.0f, 0.0f,
                        static_cast<float>(ov.render_width),
                        static_cast<float>(ov.render_height)};
            out.host_view_id = ov.id;
            commands_.push_back(out);
        }
    }

    // Final pointer fixup after all storage vectors have finished growing.
    for (const auto& [cmd_idx, offset] : glyph_fixups) {
        commands_[cmd_idx].glyph_data = glyph_storage_.data() + offset;
    }
    for (const auto& [cmd_idx, offset] : stop_fixups) {
        commands_[cmd_idx].stop_data = gradient_stop_storage_.data() + offset;
    }
    for (const auto& [cmd_idx, path_idx] : decal_path_fixups) {
        commands_[cmd_idx].decal.texture_path = decal_texture_paths_[path_idx].c_str();
    }
}

const dong_draw_cmd_t* DrawListEmitter::getCommands(uint32_t* out_count) const {
    if (out_count) {
        *out_count = static_cast<uint32_t>(commands_.size());
    }
    return commands_.empty() ? nullptr : commands_.data();
}

} // namespace dong::render
