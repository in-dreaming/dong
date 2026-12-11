#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

#include "../render/display_list.hpp"

namespace dong::render {
class SceneGraph;
}

namespace dong::script {

class ScriptEngine;

// Unpack 0xRRGGBBAA uint32 color into normalized linear-range [0,1] render::Color.
inline render::Color unpackRgbaColor(uint32_t rgba) {
    return render::Color{
        static_cast<float>((rgba >> 24) & 0xFFu) / 255.0f,
        static_cast<float>((rgba >> 16) & 0xFFu) / 255.0f,
        static_cast<float>((rgba >> 8) & 0xFFu) / 255.0f,
        static_cast<float>(rgba & 0xFFu) / 255.0f,
    };
}

// Engine-agnostic C++ host service for Dong's SceneGraph.
class ScriptHostScene {
public:
    explicit ScriptHostScene(render::SceneGraph* graph = nullptr);
    ~ScriptHostScene();

    render::SceneGraph& graph() const;

    // Fast structured creation (kind: DongSceneKind, parent_id: 0 = root).
    uint32_t addNode(uint32_t kind, uint32_t parent_id, std::string_view name);

    // VM batch creation with client-allocated scene ID (maps client_id -> real SceneGraph node ID).
    uint32_t addNodeWithId(uint32_t client_id, uint32_t kind, uint32_t parent_id, std::string_view name);

    void removeNode(uint32_t id);
    int32_t findNode(std::string_view name) const;

    // Zero-allocation fast numeric mutators (used by TsfgCmdDecoder).
    void setTransform(uint32_t id, float x, float y, float w, float h, float rot, float opacity);
    void setColor(uint32_t id, uint32_t rgba);
    void setTextColor(uint32_t id, uint32_t rgba);
    void setBorderColor(uint32_t id, uint32_t rgba);
    void setVisible(uint32_t id, bool visible);
    void setText(uint32_t id, std::string_view text);

    // Generic property setter (float/bool/color/string).
    void setProperty(uint32_t id, const std::string& prop, const std::string& value);

    // Register a tsfg listener_id on a scene node; fires ScriptEngine::dispatchEvent.
    void addEventListener(uint32_t id,
                          const std::string& type,
                          uint32_t listener_id,
                          ScriptEngine* engine,
                          uint32_t view_id,
                          uint32_t module_id = 0);

    // Revoke all scene listeners owned by this view and remove owned nodes from the scene graph.
    void reset();

    void clear();
    uint32_t count() const;

private:
    uint32_t resolveSceneId(uint32_t id) const;

    render::SceneGraph* graph_ = nullptr;
    mutable std::unique_ptr<render::SceneGraph> owned_graph_;
    std::shared_ptr<bool> listener_token_ = std::make_shared<bool>(true);
    std::unordered_map<uint32_t, uint32_t> client_to_real_id_;
    std::unordered_set<uint32_t> owned_nodes_;
};

} // namespace dong::script
