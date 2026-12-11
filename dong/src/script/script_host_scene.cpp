#include "script_host_scene.hpp"

#include <cstdlib>
#include <string>

#include "../render/painter/painter_style_utils.hpp"
#include "../render/scene_graph.hpp"
#include "script_engine.hpp"
#include "script_host_bridge.hpp"
#include "tsfg_cmd_protocol.h"

namespace dong::script {
namespace {

render::Color parseSceneColor(const std::string& s,
                              render::Color fallback = {0.0f, 0.0f, 0.0f, 0.0f}) {
    if (s.empty()) {
        return fallback;
    }
    return render::painter_detail::makeColorFromCss(s);
}

} // namespace

ScriptHostScene::ScriptHostScene(render::SceneGraph* graph)
    : graph_(graph) {}

ScriptHostScene::~ScriptHostScene() {
    reset();
}

render::SceneGraph& ScriptHostScene::graph() const {
    if (graph_) {
        return *graph_;
    }
    if (!owned_graph_) {
        owned_graph_ = std::make_unique<render::SceneGraph>();
    }
    return *owned_graph_;
}

uint32_t ScriptHostScene::resolveSceneId(uint32_t id) const {
    auto it = client_to_real_id_.find(id);
    return (it != client_to_real_id_.end()) ? it->second : id;
}

uint32_t ScriptHostScene::addNode(uint32_t kind, uint32_t parent_id, std::string_view name) {
    render::SceneNode node;
    node.name.assign(name.data(), name.size());
    const uint32_t resolved_parent = (parent_id == 0) ? 0u : resolveSceneId(parent_id);
    node.parent = (resolved_parent == 0) ? UINT32_MAX : resolved_parent;

    switch (kind) {
        case DONG_SCENE_KIND_TEXT:
            node.background_color = {0.0f, 0.0f, 0.0f, 0.0f};
            node.text_color = {1.0f, 1.0f, 1.0f, 1.0f};
            break;
        case DONG_SCENE_KIND_IMAGE:
            node.background_color = {0.0f, 0.0f, 0.0f, 0.0f};
            break;
        case DONG_SCENE_KIND_BOX:
        default:
            break;
    }

    const uint32_t real_id = graph().addNode(std::move(node));
    if (real_id != 0) {
        owned_nodes_.insert(real_id);
    }
    return real_id;
}

uint32_t ScriptHostScene::addNodeWithId(uint32_t client_id,
                                        uint32_t kind,
                                        uint32_t parent_id,
                                        std::string_view name) {
    if (client_id != 0) {
        auto existing = client_to_real_id_.find(client_id);
        if (existing != client_to_real_id_.end()) {
            const uint32_t old_real = existing->second;
            client_to_real_id_.erase(existing);
            owned_nodes_.erase(old_real);
            graph().removeNode(old_real);
        }
    }
    const uint32_t real_id = addNode(kind, parent_id, name);
    if (client_id != 0 && real_id != 0) {
        client_to_real_id_[client_id] = real_id;
    }
    return real_id;
}

void ScriptHostScene::removeNode(uint32_t id) {
    const uint32_t real_id = resolveSceneId(id);
    client_to_real_id_.erase(id);
    for (auto it = client_to_real_id_.begin(); it != client_to_real_id_.end(); ) {
        if (it->second == real_id) {
            it = client_to_real_id_.erase(it);
        } else {
            ++it;
        }
    }
    owned_nodes_.erase(real_id);
    graph().removeNode(real_id);
}

int32_t ScriptHostScene::findNode(std::string_view name) const {
    auto* node = graph().findByName(std::string(name));
    return node ? static_cast<int32_t>(node->id) : -1;
}

void ScriptHostScene::setTransform(uint32_t id,
                                   float x,
                                   float y,
                                   float w,
                                   float h,
                                   float /*rot*/,
                                   float opacity) {
    // Note: render::SceneNode (src/render/scene_graph.hpp) does not currently store
    // a rotation field; `rot` is preserved in the wire protocol for future support.
    const uint32_t real_id = resolveSceneId(id);
    auto& sg = graph();
    auto* node = sg.getNode(real_id);
    if (!node) {
        return;
    }
    node->x = x;
    node->y = y;
    node->width = w;
    node->height = h;
    // Use pre-constructed static property key so SceneGraph marks node + graph dirty with zero alloc.
    static const std::string kPropOpacity = "opacity";
    sg.setFloat(real_id, kPropOpacity, opacity);
}

void ScriptHostScene::setColor(uint32_t id, uint32_t rgba) {
    static const std::string kPropBackground = "background";
    graph().setColor(resolveSceneId(id), kPropBackground, unpackRgbaColor(rgba));
}

void ScriptHostScene::setTextColor(uint32_t id, uint32_t rgba) {
    static const std::string kPropColor = "color";
    graph().setColor(resolveSceneId(id), kPropColor, unpackRgbaColor(rgba));
}

void ScriptHostScene::setBorderColor(uint32_t id, uint32_t rgba) {
    static const std::string kPropBorderColor = "borderColor";
    graph().setColor(resolveSceneId(id), kPropBorderColor, unpackRgbaColor(rgba));
}

void ScriptHostScene::setVisible(uint32_t id, bool visible) {
    static const std::string kPropVisible = "visible";
    graph().setBool(resolveSceneId(id), kPropVisible, visible);
}

void ScriptHostScene::setText(uint32_t id, std::string_view text) {
    static const std::string kPropText = "text";
    graph().setString(resolveSceneId(id), kPropText, std::string(text));
}

void ScriptHostScene::setProperty(uint32_t id, const std::string& prop, const std::string& value) {
    const uint32_t real_id = resolveSceneId(id);
    auto& sg = graph();
    if (prop == "visible") {
        sg.setBool(real_id, prop, value == "true" || value == "1");
        return;
    }

    char* end = nullptr;
    const double d = std::strtod(value.c_str(), &end);
    if (end && end != value.c_str() && *end == '\0') {
        sg.setFloat(real_id, prop, static_cast<float>(d));
        return;
    }

    if (prop == "background" || prop == "borderColor" || prop == "color" ||
        prop == "borderTopColor" || prop == "borderRightColor" ||
        prop == "borderBottomColor" || prop == "borderLeftColor") {
        sg.setColor(real_id, prop, parseSceneColor(value));
        return;
    }

    sg.setString(real_id, prop, value);
}

void ScriptHostScene::addEventListener(uint32_t id,
                                       const std::string& type,
                                       uint32_t listener_id,
                                       ScriptEngine* engine,
                                       uint32_t view_id,
                                       uint32_t module_id) {
    if (!engine || listener_id == 0) {
        return;
    }
    const uint32_t real_id = resolveSceneId(id);
    std::weak_ptr<bool> scene_tok = listener_token_;
    std::weak_ptr<bool> engine_tok = engine->lifetimeToken();
    graph().addEventListener(
        real_id, type,
        [engine, view_id, module_id, listener_id, type, scene_tok, engine_tok](uint32_t node_id, float x, float y) {
            auto st = scene_tok.lock();
            auto et = engine_tok.lock();
            if (!st || !*st || !et || !*et) {
                return;
            }
            DongUiEventInfo info;
            info.target_node_id = static_cast<uint64_t>(node_id);
            info.current_target_node_id = static_cast<uint64_t>(node_id);
            info.type = type;
            info.x = static_cast<int32_t>(x);
            info.y = static_cast<int32_t>(y);
            info.modifiers = DONG_EV_MOD_TRUSTED;
            engine->dispatchEvent(view_id, listener_id, info, module_id);
        });
}

void ScriptHostScene::reset() {
    if (listener_token_) {
        *listener_token_ = false;
    }
    listener_token_ = std::make_shared<bool>(true);
    if (!owned_nodes_.empty()) {
        auto& sg = graph();
        std::vector<uint32_t> to_remove(owned_nodes_.begin(), owned_nodes_.end());
        owned_nodes_.clear();
        for (uint32_t real_id : to_remove) {
            sg.removeNode(real_id);
        }
    }
    client_to_real_id_.clear();
}

void ScriptHostScene::clear() {
    if (listener_token_) {
        *listener_token_ = false;
    }
    listener_token_ = std::make_shared<bool>(true);
    owned_nodes_.clear();
    client_to_real_id_.clear();
    graph().clear();
}

uint32_t ScriptHostScene::count() const {
    return static_cast<uint32_t>(graph().nodeCount());
}

} // namespace dong::script
