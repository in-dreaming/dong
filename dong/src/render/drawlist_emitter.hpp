#pragma once

#include "../../include/dong_drawlist.h"

#include <cstdint>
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

    const dong_draw_cmd_t* getCommands(uint32_t* out_count) const;

    /// Resolve a stable non-zero image_id for `image_src` (0 if empty).
    uint32_t getOrRegisterImageId(const std::string& image_src);

private:
    std::vector<dong_draw_cmd_t> commands_;
    std::vector<dong_draw_glyph_t> glyph_storage_;
    std::vector<dong_draw_gradient_stop_t> gradient_stop_storage_;
    std::vector<std::string> decal_texture_paths_;
    std::unordered_map<std::string, uint32_t> image_ids_;
    uint32_t next_image_id_ = 1;
};

} // namespace dong::render
