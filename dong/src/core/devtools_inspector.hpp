#pragma once

#include "dong.h"
#include "../dom/dom/dom_node.hpp"

#include <cstdint>
#include <memory>
#include <string>

namespace dong {
class DongContext;
}

namespace dong::dom {
class Manager;
}

namespace dong::layout {
class Engine;
}

namespace dong::render {
struct GPUCommandList;
}

namespace dong::script {
class ScriptEngine;
class ScriptHostBridge;
}

namespace dong::devtools {

// Per-frame timing and counter snapshot captured by EngineView::Impl::tick().
struct FrameTimingSnapshot {
    float frame_ms = 0.0f;
    float layout_ms = 0.0f;
    float paint_ms = 0.0f;
    float script_ms = 0.0f;
    uint32_t layout_dirty_nodes = 0;
    uint32_t gc_alloc_frame_delta = 0;
    uint64_t fuel_used_frame = 0;
};

// Count total live nodes in a DOM subtree (including root).
uint32_t countDomNodes(const dom::DOMNodePtr& root);

// Count nodes currently marked layout-dirty in a DOM subtree.
uint32_t countLayoutDirtyNodes(const dom::DOMNodePtr& root);

// Populate dong_devtools_frame_stats_t from platform-agnostic Core subsystems.
void collectFrameStats(
    const FrameTimingSnapshot& timing,
    const dom::Manager* dom_manager,
    const render::GPUCommandList* cmd_list,
    const std::shared_ptr<DongContext>& shared_context,
    const script::ScriptEngine* script_engine,
    dong_devtools_frame_stats_t& out_stats);

// Serialize a DOM node's metadata, box model, computed styles, inline styles,
// attributes, and direct children into deterministic UTF-8 JSON.
bool serializeNodeInspectJson(
    const dom::DOMNodePtr& node,
    dom::Manager* dom_manager,
    layout::Engine* layout_engine,
    script::ScriptHostBridge* script_bridge,
    float viewport_width,
    float viewport_height,
    std::string& out_json);

} // namespace dong::devtools
