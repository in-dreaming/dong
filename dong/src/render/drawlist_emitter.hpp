#pragma once

#include "../../include/dong_drawlist.h"

#include <cstdint>
#include <deque>
#include <string>
#include <unordered_map>
#include <vector>

namespace dong::world {
class DecalManager;
class WorldOverlayManager;
}

namespace dong::render {

struct GPUCommandList;

/// Per-EngineView emitter that translates internal GPUCommandList into a flat
/// public C ABI dong_draw_cmd_t array. All backing storage (commands, glyphs,
/// gradient stops, decal texture strings, image IDs) is owned by this instance
/// so multi-view engines never overwrite each other's draw lists.
class DrawListEmitter {
public:
    DrawListEmitter() = default;
    ~DrawListEmitter() = default;

    /// Translate `gpu_cmds` (and optional world decals/overlays) into the owned
    /// dong_draw_cmd_t buffer. Returned pointers remain valid until the next
    /// call to emit(), clear(), or destruction of this emitter.
    void emit(const GPUCommandList& gpu_cmds,
              const world::DecalManager* decals = nullptr,
              const world::WorldOverlayManager* overlays = nullptr);

    void clear();

    /// Clear registered texture metadata (called when reloading HTML document).
    void resetTextures();

    const dong_draw_cmd_t* getCommands(uint32_t* out_count) const;

    /// Resolve a stable non-zero image_id for `image_src` (0 if empty).
    uint32_t getOrRegisterImageId(const std::string& image_src);

    /// Optional hook to record known dimensions / native texture handle for an image source.
    void setTextureMetadata(const std::string& image_src,
                            uint32_t width,
                            uint32_t height,
                            void* native_handle = nullptr);

    /// Update known decoded dimensions for an already-registered non-zero `image_id`.
    bool setTextureDimensionsById(uint32_t image_id, uint32_t width, uint32_t height);

    /// Query texture metadata associated with a registered non-zero `image_id`.
    bool getTextureInfo(uint32_t image_id, dong_drawlist_texture_info_t* out_info) const;

    /// Resolve a stable 1-based font ID for `font_path` (0 if empty).
    uint16_t getOrRegisterFontId(const std::string& font_path);

    /// Query the resolved font path for a 1-based `font_id` (nullptr if 0 or unknown).
    const char* getFontPath(uint32_t font_id) const;

private:
    struct TextureRecord {
        std::string source_path;
        uint32_t width = 0;
        uint32_t height = 0;
        void* native_handle = nullptr;
    };

    std::vector<dong_draw_cmd_t> commands_;
    std::vector<dong_draw_glyph_t> glyph_storage_;
    std::vector<dong_draw_gradient_stop_t> gradient_stop_storage_;
    std::vector<std::string> decal_texture_paths_;
    std::unordered_map<std::string, uint32_t> image_ids_;
    std::deque<TextureRecord> texture_records_;
    std::unordered_map<std::string, uint16_t> font_ids_;
    std::deque<std::string> font_paths_;
};

} // namespace dong::render
