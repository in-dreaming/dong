#include "devtools_inspector.hpp"

#include "dong_context.hpp"
#include "hit_tester.hpp"

#include "../dom/css/computed_style.hpp"
#include "../dom/css/css_enums.hpp"
#include "../dom/dom_manager.hpp"
#include "../layout/layout_engine.hpp"
#include "../render/glyph_atlas.hpp"
#include "../render/gpu_ir.hpp"
#include "../script/script_engine.hpp"
#include "../script/script_host_bridge.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string_view>
#include <vector>

namespace dong::devtools {

namespace {

constexpr uint32_t kMaxAtlasPagesPerTier = 4u;
constexpr size_t kMaxInspectChildren = 64u;
constexpr size_t kMaxTextPreviewBytes = 120u;

void appendJsonEscaped(std::string& out, std::string_view sv) {
    out.push_back('"');
    for (unsigned char c : sv) {
        switch (c) {
            case '"':  out.append("\\\""); break;
            case '\\': out.append("\\\\"); break;
            case '\b': out.append("\\b"); break;
            case '\f': out.append("\\f"); break;
            case '\n': out.append("\\n"); break;
            case '\r': out.append("\\r"); break;
            case '\t': out.append("\\t"); break;
            default:
                if (c < 0x20u) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(c));
                    out.append(buf);
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
}

void appendJsonNumber(std::string& out, float value) {
    if (!std::isfinite(value)) {
        out.push_back('0');
        return;
    }
    const float rounded = std::round(value);
    if (std::fabs(value - rounded) < 0.005f && std::fabs(rounded) < 1e7f) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(rounded));
        out.append(buf);
        return;
    }
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%.2f", static_cast<double>(value));
    out.append(buf);
}

void appendJsonU64(std::string& out, uint64_t value) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%llu", static_cast<unsigned long long>(value));
    out.append(buf);
}

void appendJsonKey(std::string& out, std::string_view key, bool& first) {
    if (!first) {
        out.push_back(',');
    }
    first = false;
    appendJsonEscaped(out, key);
    out.push_back(':');
}

void appendJsonStringProp(std::string& out, std::string_view key, std::string_view val, bool& first) {
    appendJsonKey(out, key, first);
    appendJsonEscaped(out, val);
}

void appendJsonFloatProp(std::string& out, std::string_view key, float val, bool& first) {
    appendJsonKey(out, key, first);
    appendJsonNumber(out, val);
}

void appendJsonU64Prop(std::string& out, std::string_view key, uint64_t val, bool& first) {
    appendJsonKey(out, key, first);
    appendJsonU64(out, val);
}

float resolveBoxEdgePx(const dom::CSSValue& val,
                       float parent_size,
                       float font_size,
                       float vw,
                       float vh) {
    if (val.isUnset() || val.isAuto()) {
        return 0.0f;
    }
    const float px = val.resolvePixels(parent_size, font_size, vw, vh);
    return std::isfinite(px) ? px : 0.0f;
}

std::string formatPxValue(float px) {
    if (!std::isfinite(px)) {
        return "0px";
    }
    std::string out;
    appendJsonNumber(out, px);
    out.append("px");
    return out;
}

std::string formatCssValue(const dom::CSSValue& val) {
    switch (val.unit) {
        case dom::CSSValue::Unit::UNSET:
        case dom::CSSValue::Unit::AUTO:
            return "auto";
        case dom::CSSValue::Unit::INHERIT:
            return "inherit";
        case dom::CSSValue::Unit::CONTENT:
            return "content";
        case dom::CSSValue::Unit::PERCENT: {
            std::string out;
            appendJsonNumber(out, val.value);
            out.push_back('%');
            return out;
        }
        case dom::CSSValue::Unit::EM: {
            std::string out;
            appendJsonNumber(out, val.value);
            out.append("em");
            return out;
        }
        case dom::CSSValue::Unit::REM: {
            std::string out;
            appendJsonNumber(out, val.value);
            out.append("rem");
            return out;
        }
        case dom::CSSValue::Unit::VW: {
            std::string out;
            appendJsonNumber(out, val.value);
            out.append("vw");
            return out;
        }
        case dom::CSSValue::Unit::VH: {
            std::string out;
            appendJsonNumber(out, val.value);
            out.append("vh");
            return out;
        }
        case dom::CSSValue::Unit::PIXEL:
        default:
            return formatPxValue(val.value);
    }
}

bool isGpuDrawCommand(render::GPUCommandType type) {
    switch (type) {
        case render::GPUCommandType::DrawInstancedQuads:
        case render::GPUCommandType::DrawImageQuad:
        case render::GPUCommandType::DrawNineSliceQuad:
        case render::GPUCommandType::DrawRoundedRectQuad:
        case render::GPUCommandType::DrawShadowQuad:
        case render::GPUCommandType::DrawText:
        case render::GPUCommandType::DrawGradientQuad:
        case render::GPUCommandType::DrawConicGradientQuad:
        case render::GPUCommandType::ApplyMaskConicGradient:
        case render::GPUCommandType::DrawHostView:
        case render::GPUCommandType::UberQuadBatch:
            return true;
        default:
            return false;
    }
}

std::string buildTextPreview(const dom::DOMNodePtr& node) {
    if (!node) return {};
    std::string raw = (node->getType() == dom::DOMNode::NodeType::TEXT)
        ? node->getRawTextContent()
        : node->getTextContent();
    std::string out;
    out.reserve(std::min(raw.size(), kMaxTextPreviewBytes));
    bool prev_space = true;
    for (unsigned char c : raw) {
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            if (!prev_space && out.size() < kMaxTextPreviewBytes) {
                out.push_back(' ');
                prev_space = true;
            }
            continue;
        }
        if (out.size() >= kMaxTextPreviewBytes) {
            break;
        }
        out.push_back(static_cast<char>(c));
        prev_space = false;
    }
    while (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    return out;
}

void appendEdgeObject(std::string& out, float top, float right, float bottom, float left) {
    out.push_back('{');
    bool f = true;
    appendJsonFloatProp(out, "top", top, f);
    appendJsonFloatProp(out, "right", right, f);
    appendJsonFloatProp(out, "bottom", bottom, f);
    appendJsonFloatProp(out, "left", left, f);
    out.push_back('}');
}

} // namespace

uint32_t countDomNodes(const dom::DOMNodePtr& root) {
    if (!root) return 0u;
    uint32_t count = 0u;
    std::vector<const dom::DOMNode*> stack;
    stack.reserve(64);
    stack.push_back(root.get());
    while (!stack.empty()) {
        const dom::DOMNode* cur = stack.back();
        stack.pop_back();
        ++count;
        for (const auto& ch : cur->getChildren()) {
            if (ch) {
                stack.push_back(ch.get());
            }
        }
    }
    return count;
}

uint32_t countLayoutDirtyNodes(const dom::DOMNodePtr& root) {
    if (!root) return 0u;
    uint32_t count = 0u;
    std::vector<const dom::DOMNode*> stack;
    stack.reserve(64);
    stack.push_back(root.get());
    while (!stack.empty()) {
        const dom::DOMNode* cur = stack.back();
        stack.pop_back();
        if (cur->isLayoutDirty()) {
            ++count;
        }
        for (const auto& ch : cur->getChildren()) {
            if (ch) {
                stack.push_back(ch.get());
            }
        }
    }
    return count;
}

void collectFrameStats(
    const FrameTimingSnapshot& timing,
    const dom::Manager* dom_manager,
    const render::GPUCommandList* cmd_list,
    const std::shared_ptr<DongContext>& shared_context,
    const script::ScriptEngine* script_engine,
    dong_devtools_frame_stats_t& out_stats) {

    out_stats = {};
    out_stats.frame_ms = timing.frame_ms;
    out_stats.layout_ms = timing.layout_ms;
    out_stats.paint_ms = timing.paint_ms;
    out_stats.script_ms = timing.script_ms;

    if (dom_manager) {
        const auto root = dom_manager->getRoot();
        out_stats.dom_node_count = countDomNodes(root);
        const uint32_t live_dirty = countLayoutDirtyNodes(root);
        out_stats.layout_dirty_nodes = (live_dirty > 0u) ? live_dirty : timing.layout_dirty_nodes;
    } else {
        out_stats.layout_dirty_nodes = timing.layout_dirty_nodes;
    }

    if (cmd_list) {
        uint32_t draw_calls = 0u;
        for (const auto& cmd : cmd_list->commands) {
            if (isGpuDrawCommand(cmd.type)) {
                ++draw_calls;
            }
        }
        out_stats.gpu_draw_calls = draw_calls;
        out_stats.gpu_uber_instances = static_cast<uint32_t>(cmd_list->uber_instance_pool.size());
    }

    if (shared_context && shared_context->isGlyphAtlasInitialized()) {
        static constexpr std::array<uint32_t, 4> kTierPx = {128u, 192u, 256u, 384u};
        std::array<const render::GlyphAtlas*, 4> seen{};
        size_t seen_count = 0u;
        uint32_t total_pages = 0u;

        for (uint32_t px : kTierPx) {
            auto* tier = shared_context->getGlyphAtlasTier(px);
            if (!tier || !tier->atlas) continue;
            const render::GlyphAtlas* atlas_ptr = tier->atlas.get();
            bool dup = false;
            for (size_t i = 0; i < seen_count; ++i) {
                if (seen[i] == atlas_ptr) {
                    dup = true;
                    break;
                }
            }
            if (!dup && seen_count < seen.size()) {
                seen[seen_count++] = atlas_ptr;
                total_pages += atlas_ptr->getPageCount();
            }
        }
        out_stats.atlas_pages = total_pages;
        if (seen_count > 0u) {
            const float denom = static_cast<float>(seen_count * kMaxAtlasPagesPerTier);
            out_stats.atlas_occupancy = std::clamp(static_cast<float>(total_pages) / denom, 0.0f, 1.0f);
        }
    }

    if (script_engine) {
        out_stats.tsfg_gc_alloc_total = script_engine->gcAllocCount();
        out_stats.tsfg_gc_alloc_frame_delta = timing.gc_alloc_frame_delta;
        out_stats.tsfg_fuel_used_frame = timing.fuel_used_frame;
        out_stats.tsfg_last_trap_code = script_engine->lastTrapCode();
    }
}

bool serializeNodeInspectJson(
    const dom::DOMNodePtr& node,
    dom::Manager* /*dom_manager*/,
    layout::Engine* layout_engine,
    script::ScriptHostBridge* script_bridge,
    float viewport_width,
    float viewport_height,
    std::string& out_json) {

    out_json.clear();
    if (!node) {
        return false;
    }

    const uint64_t nid = script_bridge ? script_bridge->getNodeIdFor(node) : 0u;
    const auto parent = node->getParent();
    const uint64_t parent_id = (script_bridge && parent) ? script_bridge->getNodeIdFor(parent) : 0u;

    const layout::LayoutNode* ln = layout_engine ? layout_engine->getLayout(node) : nullptr;
    const float x = ln ? ln->layout.position[0] : 0.0f;
    const float y = ln ? ln->layout.position[1] : 0.0f;
    const float w = ln ? ln->layout.dimensions[0] : 0.0f;
    const float h = ln ? ln->layout.dimensions[1] : 0.0f;

    float parent_w = viewport_width;
    float parent_h = viewport_height;
    if (parent && layout_engine) {
        if (const auto* pln = layout_engine->getLayout(parent)) {
            parent_w = pln->layout.dimensions[0];
            parent_h = pln->layout.dimensions[1];
        }
    }

    const auto& cs = node->getComputedStyle();
    const float font_size = cs.font_size > 0.0f ? cs.font_size : 16.0f;

    const float pad_t = resolveBoxEdgePx(cs.padding_top, parent_w, font_size, viewport_width, viewport_height);
    const float pad_r = resolveBoxEdgePx(cs.padding_right, parent_w, font_size, viewport_width, viewport_height);
    const float pad_b = resolveBoxEdgePx(cs.padding_bottom, parent_w, font_size, viewport_width, viewport_height);
    const float pad_l = resolveBoxEdgePx(cs.padding_left, parent_w, font_size, viewport_width, viewport_height);

    const float mar_t = resolveBoxEdgePx(cs.margin_top, parent_w, font_size, viewport_width, viewport_height);
    const float mar_r = resolveBoxEdgePx(cs.margin_right, parent_w, font_size, viewport_width, viewport_height);
    const float mar_b = resolveBoxEdgePx(cs.margin_bottom, parent_w, font_size, viewport_width, viewport_height);
    const float mar_l = resolveBoxEdgePx(cs.margin_left, parent_w, font_size, viewport_width, viewport_height);

    const float bor_t = effectiveBorderWidth(cs, cs.border_top_width, cs.border_top_style);
    const float bor_r = effectiveBorderWidth(cs, cs.border_right_width, cs.border_right_style);
    const float bor_b = effectiveBorderWidth(cs, cs.border_bottom_width, cs.border_bottom_style);
    const float bor_l = effectiveBorderWidth(cs, cs.border_left_width, cs.border_left_style);

    const float content_x = x + bor_l + pad_l;
    const float content_y = y + bor_t + pad_t;
    const float content_w = std::max(0.0f, w - bor_l - bor_r - pad_l - pad_r);
    const float content_h = std::max(0.0f, h - bor_t - bor_b - pad_t - pad_b);

    out_json.reserve(1024);
    out_json.push_back('{');
    bool first = true;

    appendJsonU64Prop(out_json, "nodeId", nid, first);
    appendJsonU64Prop(out_json, "parentId", parent_id, first);
    appendJsonStringProp(out_json, "tag", node->getTagName(), first);
    appendJsonU64Prop(out_json, "nodeType", static_cast<uint64_t>(node->getType()), first);
    appendJsonStringProp(out_json, "id", node->getId(), first);
    appendJsonStringProp(out_json, "className", node->getClassName(), first);
    appendJsonStringProp(out_json, "textPreview", buildTextPreview(node), first);

    // attributes (sorted by key for deterministic output)
    {
        appendJsonKey(out_json, "attributes", first);
        out_json.push_back('{');
        std::vector<std::pair<std::string, std::string>> attrs(
            node->getAttributes().begin(), node->getAttributes().end());
        std::sort(attrs.begin(), attrs.end(),
                  [](const auto& a, const auto& b) { return a.first < b.first; });
        bool af = true;
        for (const auto& kv : attrs) {
            appendJsonStringProp(out_json, kv.first, kv.second, af);
        }
        out_json.push_back('}');
    }

    // box model
    {
        appendJsonKey(out_json, "box", first);
        out_json.push_back('{');
        bool bf = true;
        appendJsonFloatProp(out_json, "x", x, bf);
        appendJsonFloatProp(out_json, "y", y, bf);
        appendJsonFloatProp(out_json, "width", w, bf);
        appendJsonFloatProp(out_json, "height", h, bf);

        appendJsonKey(out_json, "content", bf);
        out_json.push_back('{');
        bool cf = true;
        appendJsonFloatProp(out_json, "x", content_x, cf);
        appendJsonFloatProp(out_json, "y", content_y, cf);
        appendJsonFloatProp(out_json, "width", content_w, cf);
        appendJsonFloatProp(out_json, "height", content_h, cf);
        out_json.push_back('}');

        appendJsonKey(out_json, "padding", bf);
        appendEdgeObject(out_json, pad_t, pad_r, pad_b, pad_l);

        appendJsonKey(out_json, "border", bf);
        appendEdgeObject(out_json, bor_t, bor_r, bor_b, bor_l);

        appendJsonKey(out_json, "margin", bf);
        appendEdgeObject(out_json, mar_t, mar_r, mar_b, mar_l);

        out_json.push_back('}');
    }

    // computedStyle
    {
        appendJsonKey(out_json, "computedStyle", first);
        out_json.push_back('{');
        bool sf = true;
        appendJsonStringProp(out_json, "display", dom::toString(cs.display), sf);
        appendJsonStringProp(out_json, "position", dom::toString(cs.position), sf);
        appendJsonStringProp(out_json, "box-sizing", dom::toString(cs.box_sizing), sf);
        appendJsonStringProp(out_json, "color", cs.color, sf);
        appendJsonStringProp(out_json, "background-color", cs.background_color, sf);
        appendJsonStringProp(out_json, "font-size", formatPxValue(font_size), sf);
        appendJsonStringProp(out_json, "font-family", cs.font_family, sf);
        appendJsonStringProp(out_json, "font-weight", dom::toString(cs.font_weight), sf);
        {
            std::string op_str;
            appendJsonNumber(op_str, cs.opacity);
            appendJsonStringProp(out_json, "opacity", op_str, sf);
        }
        appendJsonStringProp(out_json, "visibility", dom::toString(cs.visibility), sf);
        appendJsonStringProp(out_json, "overflow", dom::toString(cs.overflow), sf);
        appendJsonStringProp(out_json, "z-index",
                             cs.z_index.has_value() ? std::to_string(*cs.z_index) : std::string("auto"),
                             sf);
        appendJsonStringProp(out_json, "border-radius", formatPxValue(cs.border_radius), sf);
        appendJsonStringProp(out_json, "flex-direction", dom::toString(cs.flex_direction), sf);
        appendJsonStringProp(out_json, "justify-content", dom::toString(cs.justify_content), sf);
        appendJsonStringProp(out_json, "align-items", dom::toString(cs.align_items), sf);
        appendJsonStringProp(out_json, "width", formatCssValue(cs.width), sf);
        appendJsonStringProp(out_json, "height", formatCssValue(cs.height), sf);
        out_json.push_back('}');
    }

    // inlineStyle (sorted by key for deterministic output)
    {
        appendJsonKey(out_json, "inlineStyle", first);
        out_json.push_back('{');
        std::vector<std::pair<std::string, std::string>> inlines(
            node->getInlineStyles().begin(), node->getInlineStyles().end());
        std::sort(inlines.begin(), inlines.end(),
                  [](const auto& a, const auto& b) { return a.first < b.first; });
        bool inf = true;
        for (const auto& kv : inlines) {
            appendJsonStringProp(out_json, kv.first, kv.second, inf);
        }
        out_json.push_back('}');
    }

    // children summary
    const auto& children = node->getChildren();
    uint32_t elem_child_count = 0u;
    for (const auto& ch : children) {
        if (ch && ch->getType() == dom::DOMNode::NodeType::ELEMENT) {
            ++elem_child_count;
        }
    }
    appendJsonU64Prop(out_json, "childCount", elem_child_count, first);

    appendJsonKey(out_json, "children", first);
    out_json.push_back('[');
    size_t emitted = 0u;
    for (const auto& ch : children) {
        if (!ch || ch->getType() != dom::DOMNode::NodeType::ELEMENT) {
            continue;
        }
        if (emitted >= kMaxInspectChildren) {
            break;
        }
        if (emitted > 0u) {
            out_json.push_back(',');
        }
        ++emitted;

        const uint64_t cid = script_bridge ? script_bridge->getNodeIdFor(ch) : 0u;
        uint32_t grand_count = 0u;
        for (const auto& gch : ch->getChildren()) {
            if (gch && gch->getType() == dom::DOMNode::NodeType::ELEMENT) {
                ++grand_count;
            }
        }
        out_json.push_back('{');
        bool chf = true;
        appendJsonU64Prop(out_json, "nodeId", cid, chf);
        appendJsonStringProp(out_json, "tag", ch->getTagName(), chf);
        appendJsonStringProp(out_json, "id", ch->getId(), chf);
        appendJsonStringProp(out_json, "className", ch->getClassName(), chf);
        appendJsonU64Prop(out_json, "childCount", grand_count, chf);
        out_json.push_back('}');
    }
    out_json.push_back(']');

    out_json.push_back('}');
    return true;
}

} // namespace dong::devtools
