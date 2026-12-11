#include "input_controller.hpp"
#include "hit_tester.hpp"
#include "log.h"

#include "dong_platform.h"
#include "dong_clipboard.h"

#include "../dom/details_element.hpp"
#include "../dom/dialog_element.hpp"
#include "../dom/contenteditable.hpp"
#include "../dom/editing_commands.hpp"
#include "../dom/text_hit_testing.hpp"
#include "../input/spatial_nav.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

namespace dong {

using dom::DOMNodePtr;

void EngineView::Impl::resetCaretBlink() {
    caret_blink_time_ = 0.0;
    caret_visible_ = true;
}

void EngineView::Impl::tickUpdateCaretBlink(double current_time) {
    double delta_time = (prev_tick_time_ > 0.0) ? (current_time - prev_tick_time_) : 0.016;
    prev_tick_time_ = current_time;
    last_delta_time_sec_ = (delta_time >= 0.0) ? delta_time : 0.016;

    bool needs_blink = false;
    if (selection && selection->getRangeCount() > 0 && selection->isCollapsed()) {
        needs_blink = true;
    }
    if (focus_manager) {
        auto fe = focus_manager->getFocusedElement();
        if (fe && dom::isInputElement(fe)) {
            auto* state = dom::getInputState(fe);
            if (state && !state->hasSelection()) {
                needs_blink = true;
            }
        }
    }

    if (needs_blink) {
        caret_blink_time_ += delta_time;
        if (caret_blink_time_ >= CARET_BLINK_INTERVAL) {
            caret_blink_time_ -= CARET_BLINK_INTERVAL;
            caret_visible_ = !caret_visible_;
            invalidate(InvalidationKind::Paint, nullptr, "caret_blink");
        }
    } else {
        caret_visible_ = true;
        caret_blink_time_ = 0.0;
    }
}

void EngineView::Impl::applyDocumentAutofocus() {
    if (!focus_manager || !dom_manager) return;
    auto root_af = dom_manager->getRoot();
    if (!root_af) return;

    DOMNodePtr autofocus_target;
    std::function<void(const DOMNodePtr&)> find_autofocus =
        [&](const DOMNodePtr& n) {
            if (!n || autofocus_target) return;
            if (n->hasAttribute("autofocus")) {
                autofocus_target = n;
                return;
            }
            for (const auto& c : n->getChildren()) {
                find_autofocus(c);
            }
        };
    find_autofocus(root_af);
    if (autofocus_target) {
        focus_manager->setFocus(autofocus_target);
        invalidate(InvalidationKind::Paint, autofocus_target, "autofocus");
    }
}

const char* EngineView::Impl::getCursorAt(int32_t x, int32_t y) {
    if (!dom_manager || !layout_engine) {
        cached_cursor = "auto";
        return cached_cursor.c_str();
    }

    auto element = hitTestElementAt(dom_manager.get(), layout_engine.get(), x, y);
    if (!element) {
        cached_cursor = "auto";
        return cached_cursor.c_str();
    }

    auto current = element;
    while (current) {
        const auto& cs = current->getComputedStyle();
        if (cs.cursor != dom::CSSCursor::Auto) {
            cached_cursor = dom::toString(cs.cursor);
            return cached_cursor.c_str();
        }
        if (cs.user_select == dom::CSSUserSelect::None) {
            cached_cursor = "default";
            return cached_cursor.c_str();
        }
        current = current->getParent();
    }

    cached_cursor = "auto";
    return cached_cursor.c_str();
}

float EngineView::Impl::measureTextWidthHit(const std::string& text,
                                            const dom::ComputedStyle& style,
                                            float font_size) {
    if (text.empty()) return 0.0f;
    render::TextShapeRequest req;
    req.text = text;
    req.font_family = style.font_family;
    req.font_size = font_size;
    req.font_weight = dom::toString(style.font_weight);
    req.font_style = dom::toString(style.font_style);
    render::ShapedText shaped;
    if (text_shaper_hit_.shape(req, shaped) && shaped.units_per_em > 0) {
        return shaped.width_units * (font_size / static_cast<float>(shaped.units_per_em));
    }
    return text.size() * font_size * 0.6f;
}

float EngineView::Impl::getInputLineHeight(const dom::ComputedStyle& style, float font_size) {
    render::TextShapeRequest mreq{"X", style.font_family, dom::toString(style.font_weight),
                                  dom::toString(style.font_style), font_size};
    render::ShapedText mshaped;
    if (text_shaper_hit_.shape(mreq, mshaped) && mshaped.scale_to_pixels > 0.0f) {
        float scale = mshaped.scale_to_pixels;
        float lh_units = mshaped.line_height_units;
        if (style.line_height > 0.0f) {
            if (style.line_height_is_unitless)
                lh_units = (style.line_height * font_size) / std::max(scale, 1e-3f);
            else
                lh_units = style.line_height / std::max(scale, 1e-3f);
        }
        if (lh_units <= 0.0f) lh_units = font_size / std::max(scale, 1e-3f);
        return lh_units * scale;
    }
    return font_size * 1.2f;
}

size_t EngineView::Impl::binarySearchCharInLine(const std::string& line, float click_x,
                                                const dom::ComputedStyle& style, float font_size) {
    if (line.empty() || click_x <= 0.0f) return 0;

    // Count UTF-8 chars in line
    size_t char_count = 0;
    for (size_t i = 0; i < line.size(); ) {
        unsigned char c = static_cast<unsigned char>(line[i]);
        if ((c & 0x80) == 0) i += 1;
        else if ((c & 0xE0) == 0xC0) i += 2;
        else if ((c & 0xF0) == 0xE0) i += 3;
        else i += 4;
        char_count++;
    }

    auto byteOffInLine = [&](size_t ci) -> size_t {
        size_t bo = 0, cc = 0;
        while (bo < line.size() && cc < ci) {
            unsigned char c = static_cast<unsigned char>(line[bo]);
            if ((c & 0x80) == 0) bo += 1;
            else if ((c & 0xE0) == 0xC0) bo += 2;
            else if ((c & 0xF0) == 0xE0) bo += 3;
            else bo += 4;
            cc++;
        }
        return bo;
    };

    size_t lo = 0, hi = char_count;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        std::string prefix = line.substr(0, byteOffInLine(mid));
        float mid_width = measureTextWidthHit(prefix, style, font_size);
        if (mid_width < click_x)
            lo = mid + 1;
        else
            hi = mid;
    }

    // Snap to nearest boundary
    if (lo > 0) {
        float w_lo = measureTextWidthHit(line.substr(0, byteOffInLine(lo)), style, font_size);
        float w_prev = measureTextWidthHit(line.substr(0, byteOffInLine(lo - 1)), style, font_size);
        if (click_x < (w_prev + w_lo) * 0.5f)
            return lo - 1;
    }
    return lo;
}

size_t EngineView::Impl::hitTestInputCharOffset(const DOMNodePtr& node,
                                                int32_t mouse_x, int32_t mouse_y) {
    if (!node || !layout_engine) return 0;

    auto* state = dom::getInputState(node);
    if (!state) return 0;

    const std::string& value = state->getValue();
    if (value.empty()) return 0;

    auto* layout_node = layout_engine->getLayout(node);
    if (!layout_node) return 0;

    const auto& style = node->getComputedStyle();
    float bl = style.border_left_width >= 0.0f ? style.border_left_width : 0.0f;
    float bt = style.border_top_width >= 0.0f ? style.border_top_width : 0.0f;
    float pad_l = style.padding_left.isPixel() ? style.padding_left.value : 0.0f;
    float pad_t = style.padding_top.isPixel() ? style.padding_top.value : 0.0f;
    float text_origin_x = layout_node->layout.position[0] + bl + pad_l;
    float text_origin_y = layout_node->layout.position[1] + bt + pad_t;
    float font_size = style.font_size > 0.0f ? style.font_size : 16.0f;

    bool is_textarea = (node->getTagName() == "textarea");

    if (is_textarea && value.find('\n') != std::string::npos) {
        float line_height = getInputLineHeight(style, font_size);
        float click_y = static_cast<float>(mouse_y) - text_origin_y;
        float click_x = static_cast<float>(mouse_x) - text_origin_x;

        std::vector<std::string> lines;
        size_t start = 0;
        while (start <= value.size()) {
            size_t pos = value.find('\n', start);
            if (pos == std::string::npos) {
                lines.push_back(value.substr(start));
                break;
            }
            lines.push_back(value.substr(start, pos - start));
            start = pos + 1;
        }

        int line_idx = static_cast<int>(click_y / line_height);
        if (line_idx < 0) line_idx = 0;
        if (line_idx >= static_cast<int>(lines.size())) line_idx = static_cast<int>(lines.size()) - 1;

        size_t chars_before = 0;
        for (int i = 0; i < line_idx; i++) {
            for (size_t j = 0; j < lines[i].size(); ) {
                unsigned char c = static_cast<unsigned char>(lines[i][j]);
                if ((c & 0x80) == 0) j += 1;
                else if ((c & 0xE0) == 0xC0) j += 2;
                else if ((c & 0xF0) == 0xE0) j += 3;
                else j += 4;
                chars_before++;
            }
            chars_before++; // for the '\n'
        }

        size_t col = binarySearchCharInLine(lines[line_idx], click_x, style, font_size);
        return chars_before + col;
    }

    float click_x = static_cast<float>(mouse_x) - text_origin_x;
    return binarySearchCharInLine(value, click_x, style, font_size);
}

DOMNodePtr EngineView::Impl::hitElementAt(int32_t x, int32_t y) {
    if (!dom_manager || !layout_engine) return nullptr;
    auto hit = hitTestElementAt(dom_manager.get(), layout_engine.get(), x, y);
    while (hit && hit->getType() != dom::DOMNode::NodeType::ELEMENT) {
        hit = hit->getParent();
    }
    return hit;
}

void EngineView::Impl::setHoverChain(const DOMNodePtr& node, bool v) {
    for (auto n = node; n; n = n->getParent()) {
        n->setHovered(v);
    }
}

void EngineView::Impl::setActiveChain(const DOMNodePtr& node, bool v) {
    for (auto n = node; n; n = n->getParent()) {
        n->setActive(v);
    }
}

void EngineView::Impl::hideNativeTooltip() {
    if (!native_tooltip_node) return;
    native_tooltip_node->setInlineStyleProperty("display", "none");
    native_tooltip_target.reset();
    invalidate(InvalidationKind::Layout, nullptr, "dom_mutation");
}

DOMNodePtr EngineView::Impl::ensureNativeTooltipNode() {
    if (native_tooltip_node) return native_tooltip_node;
    auto tooltip = std::make_shared<dom::DOMNode>(dom::DOMNode::NodeType::ELEMENT, "div");
    tooltip->setAttribute("data-dong-native-tooltip", "1");
    tooltip->setInlineStyleProperty("position", "fixed");
    tooltip->setInlineStyleProperty("left", "0px");
    tooltip->setInlineStyleProperty("top", "0px");
    tooltip->setInlineStyleProperty("max-width", "320px");
    tooltip->setInlineStyleProperty("padding", "6px 8px");
    tooltip->setInlineStyleProperty("border-radius", "4px");
    tooltip->setInlineStyleProperty("background", "rgba(30,30,30,0.92)");
    tooltip->setInlineStyleProperty("color", "#ffffff");
    tooltip->setInlineStyleProperty("font-size", "12px");
    tooltip->setInlineStyleProperty("line-height", "1.3");
    tooltip->setInlineStyleProperty("white-space", "pre-wrap");
    tooltip->setInlineStyleProperty("pointer-events", "none");
    tooltip->setInlineStyleProperty("z-index", "2147483647");
    tooltip->setInlineStyleProperty("display", "none");
    auto bodies = dom_manager ? dom_manager->getElementsByTagName("body") : std::vector<DOMNodePtr>{};
    auto parent = !bodies.empty() ? bodies[0] : (dom_manager ? dom_manager->getRoot() : nullptr);
    if (parent) {
        parent->appendChild(tooltip);
        native_tooltip_node = tooltip;
    }
    return native_tooltip_node;
}

void EngineView::Impl::updateNativeTooltip(const DOMNodePtr& hit, int32_t x, int32_t y) {
    if (!hit) {
        hideNativeTooltip();
        return;
    }
    if (native_tooltip_node && hit.get() == native_tooltip_node.get()) {
        return;
    }
    const std::string title = hit->getAttribute("title");
    if (title.empty()) {
        hideNativeTooltip();
        return;
    }

    auto tooltip = ensureNativeTooltipNode();
    if (!tooltip) return;
    if (!native_tooltip_target || native_tooltip_target.get() != hit.get() || tooltip->getTextContent() != title) {
        tooltip->setTextContent(title);
        native_tooltip_target = hit;
    }

    const float px = std::clamp(static_cast<float>(x + 12), 0.0f, std::max(0.0f, static_cast<float>(width - 160)));
    const float py = std::clamp(static_cast<float>(y + 18), 0.0f, std::max(0.0f, static_cast<float>(height - 40)));
    tooltip->setInlineStyleProperty("left", toPx(px));
    tooltip->setInlineStyleProperty("top", toPx(py));
    tooltip->setInlineStyleProperty("display", "block");
    invalidate(InvalidationKind::Layout, nullptr, "dom_mutation");
}

bool EngineView::Impl::updateTextareaResizeDrag(int32_t x, int32_t y) {
    if (!textarea_resize.active || !textarea_resize.node) return false;
    const float dx = static_cast<float>(x - textarea_resize.start_mouse_x);
    const float dy = static_cast<float>(y - textarea_resize.start_mouse_y);
    float nw = textarea_resize.start_width;
    float nh = textarea_resize.start_height;
    if (textarea_resize.mode == dom::CSSResize::Both || textarea_resize.mode == dom::CSSResize::Horizontal) nw = std::max(40.0f, nw + dx);
    if (textarea_resize.mode == dom::CSSResize::Both || textarea_resize.mode == dom::CSSResize::Vertical) nh = std::max(30.0f, nh + dy);
    if (textarea_resize.mode == dom::CSSResize::Both || textarea_resize.mode == dom::CSSResize::Horizontal) textarea_resize.node->setInlineStyleProperty("width", toPx(nw));
    if (textarea_resize.mode == dom::CSSResize::Both || textarea_resize.mode == dom::CSSResize::Vertical) textarea_resize.node->setInlineStyleProperty("height", toPx(nh));
    invalidate(InvalidationKind::Layout, nullptr, "dom_mutation");
    return true;
}

bool EngineView::Impl::beginTextareaResize(int32_t button) {
    if (button != 1 || !layout_engine) return false;
    auto hit = hitElementAt(last_mouse_x, last_mouse_y);
    if (!hit || hit->getTagName() != "textarea" || hit->hasAttribute("disabled")) return false;
    const auto mode = hit->getComputedStyle().resize;
    if (mode != dom::CSSResize::Both && mode != dom::CSSResize::Horizontal && mode != dom::CSSResize::Vertical) return false;

    float hx = 0, hy = 0, hw = 0, hh = 0;
    if (!computeTextareaResizeHandleRect(layout_engine.get(), hit, hx, hy, hw, hh)) return false;
    if (!isPointInside(static_cast<float>(last_mouse_x), static_cast<float>(last_mouse_y), hx, hy, hw, hh)) return false;

    const auto* layout = layout_engine->getLayout(hit);
    if (!layout) return false;

    textarea_resize.active = true;
    textarea_resize.node = hit;
    textarea_resize.start_mouse_x = last_mouse_x;
    textarea_resize.start_mouse_y = last_mouse_y;
    textarea_resize.start_width = layout->width;
    textarea_resize.start_height = layout->height;
    textarea_resize.mode = mode;
    setActiveElement(hit);
    hideNativeTooltip();
    return true;
}

bool EngineView::Impl::endTextareaResize(int32_t button, bool pressed) {
    if (!textarea_resize.active || button != 1 || pressed) return false;
    textarea_resize.active = false;
    textarea_resize.node.reset();
    textarea_resize.mode = dom::CSSResize::None;
    clearActiveElement();
    invalidate(InvalidationKind::Paint, nullptr, "input_text");
    return true;
}

void EngineView::Impl::updateHoverState(int32_t x, int32_t y) {
    if (scene_mode_active_) return;
    auto hit = hitElementAt(x, y);
    if (hit != hovered_element) {
        setHoverChain(hovered_element, false);
        hovered_element = hit;
        setHoverChain(hovered_element, true);
        invalidate(InvalidationKind::Style, hit, "hover");
    }
    updateNativeTooltip(hovered_element, x, y);
}

void EngineView::Impl::setActiveElement(const DOMNodePtr& hit) {
    if (active_element && active_element != hit) {
        setActiveChain(active_element, false);
    }
    active_element = hit;
    if (active_element) {
        setActiveChain(active_element, true);
    }
    invalidate(InvalidationKind::Style, nullptr, "className");
}

void EngineView::Impl::clearActiveElement() {
    if (!active_element) return;
    setActiveChain(active_element, false);
    active_element.reset();
    invalidate(InvalidationKind::Style, nullptr, "className");
}

void EngineView::Impl::dispatchMouseEvent(const char* type, int32_t x, int32_t y, int32_t button) {
    if (!script_engine || !script_bridge || !event_dispatcher) return;

    // Scene graph gets first chance at events
    if (!scene_graph_.empty()) {
        std::string t = type ? type : "";
        if (scene_graph_.dispatchEvent(t, static_cast<float>(x), static_cast<float>(y))) {
            return;
        }
    }

    auto target = hitTestElementAt(dom_manager.get(), layout_engine.get(), x, y);
    if (!target) return;

    // P1-9: Block events on disabled elements and their descendants.
    {
        auto check = target;
        while (check) {
            if (check->hasAttribute("disabled")) {
                const std::string& t = check->getTagName();
                if (t == "input" || t == "button" || t == "select" || t == "textarea" || t == "fieldset") {
                    return;
                }
            }
            check = check->getParent();
        }
    }

    // Pointer capture (mouse-only): route events to captured element if present.
    if (auto* doc_ctx = dom_manager ? dom_manager->getDocumentContext() : nullptr) {
        if (auto captured = doc_ctx->getPointerCapture()) {
            target = captured;
        }
    }

    dom::EventType ev_type;
    std::string type_str = type ? std::string(type) : std::string();
    if (type_str == "click") {
        ev_type = dom::EventType::CLICK;
    } else if (type_str == "mousedown") {
        ev_type = dom::EventType::MOUSE_DOWN;
    } else if (type_str == "mouseup") {
        ev_type = dom::EventType::MOUSE_UP;
    } else if (type_str == "mousemove") {
        ev_type = dom::EventType::MOUSE_MOVE;
    } else if (type_str == "contextmenu") {
        ev_type = dom::EventType::CONTEXT_MENU;
    } else {
        return;
    }

    dom::Event event = event_dispatcher->createMouseEvent(ev_type, x, y, button);
    event.target = target;
    event.current_target = target;
    event.is_trusted = true;

    if (layout_engine) {
        auto layout_node = layout_engine->getLayout(target);
        if (layout_node) {
            event.offset_x = static_cast<int32_t>(x - layout_node->x);
            event.offset_y = static_cast<int32_t>(y - layout_node->y);
        } else {
            event.offset_x = x;
            event.offset_y = y;
        }
    } else {
        event.offset_x = x;
        event.offset_y = y;
    }

    event_dispatcher->dispatch(event);
}

void EngineView::Impl::dispatchDragStartEvent(const DOMNodePtr& source, int32_t x, int32_t y) {
    if (!script_engine || !script_bridge || !event_dispatcher || !source) return;

    dom::Event event = event_dispatcher->createEvent(dom::EventType::DRAG_START);
    event.target = source;
    event.current_target = source;
    event.mouse_x = x;
    event.mouse_y = y;
    event.is_trusted = true;

    if (drag_manager) {
        event.data_transfer = drag_manager->getDragData();
    }

    if (layout_engine) {
        auto layout_node = layout_engine->getLayout(source);
        if (layout_node) {
            event.offset_x = static_cast<int32_t>(x - layout_node->x);
            event.offset_y = static_cast<int32_t>(y - layout_node->y);
        } else {
            event.offset_x = x;
            event.offset_y = y;
        }
    } else {
        event.offset_x = x;
        event.offset_y = y;
    }

    event_dispatcher->dispatch(event);
}

void EngineView::Impl::dispatchDragEvent(const DOMNodePtr& source, int32_t x, int32_t y) {
    if (!script_engine || !script_bridge || !event_dispatcher || !source) return;

    dom::Event event = event_dispatcher->createEvent(dom::EventType::DRAG);
    event.target = source;
    event.current_target = source;
    event.mouse_x = x;
    event.mouse_y = y;
    event.is_trusted = true;

    if (drag_manager) {
        event.data_transfer = drag_manager->getDragData();
    }

    if (layout_engine) {
        auto layout_node = layout_engine->getLayout(source);
        if (layout_node) {
            event.offset_x = static_cast<int32_t>(x - layout_node->x);
            event.offset_y = static_cast<int32_t>(y - layout_node->y);
        } else {
            event.offset_x = x;
            event.offset_y = y;
        }
    } else {
        event.offset_x = x;
        event.offset_y = y;
    }

    event_dispatcher->dispatch(event);
}

void EngineView::Impl::dispatchDragEndEvent(const DOMNodePtr& source, int32_t x, int32_t y) {
    if (!script_engine || !script_bridge || !event_dispatcher || !source) return;

    dom::Event event = event_dispatcher->createEvent(dom::EventType::DRAG_END);
    event.target = source;
    event.current_target = source;
    event.mouse_x = x;
    event.mouse_y = y;
    event.is_trusted = true;

    if (drag_manager) {
        event.data_transfer = drag_manager->getDragData();
    }

    if (layout_engine) {
        auto layout_node = layout_engine->getLayout(source);
        if (layout_node) {
            event.offset_x = static_cast<int32_t>(x - layout_node->x);
            event.offset_y = static_cast<int32_t>(y - layout_node->y);
        } else {
            event.offset_x = x;
            event.offset_y = y;
        }
    } else {
        event.offset_x = x;
        event.offset_y = y;
    }

    event_dispatcher->dispatch(event);
}

void EngineView::Impl::dispatchDropEvent(const DOMNodePtr& target, int32_t x, int32_t y) {
    if (!script_engine || !script_bridge || !event_dispatcher || !target) return;

    dom::Event event = event_dispatcher->createEvent(dom::EventType::DROP);
    event.target = target;
    event.current_target = target;
    event.mouse_x = x;
    event.mouse_y = y;
    event.is_trusted = true;

    if (drag_manager) {
        event.data_transfer = drag_manager->getDragData();
    }

    if (layout_engine) {
        auto layout_node = layout_engine->getLayout(target);
        if (layout_node) {
            event.offset_x = static_cast<int32_t>(x - layout_node->x);
            event.offset_y = static_cast<int32_t>(y - layout_node->y);
        } else {
            event.offset_x = x;
            event.offset_y = y;
        }
    } else {
        event.offset_x = x;
        event.offset_y = y;
    }

    event_dispatcher->dispatch(event);
}

void EngineView::Impl::dispatchKeyEvent(const char* type, uint32_t key_code) {
    if (!event_dispatcher || !dom_manager || !type || !type[0]) return;

    DOMNodePtr target;
    if (focus_manager) {
        target = focus_manager->getFocusedElement();
    }
    if (!target) {
        auto bodies = dom_manager->getElementsByTagName("body");
        target = !bodies.empty() ? bodies[0] : dom_manager->getRoot();
    }
    if (!target) return;

    dom::EventType ev_type;
    const std::string type_str(type);
    if (type_str == "keydown") {
        ev_type = dom::EventType::KEY_DOWN;
    } else if (type_str == "keyup") {
        ev_type = dom::EventType::KEY_UP;
    } else if (type_str == "keypress") {
        ev_type = dom::EventType::KEY_PRESS;
    } else {
        return;
    }

    bool is_repeat = (pressed_keys.count(key_code) > 0) && (type_str == "keydown");

    dom::Event event = event_dispatcher->createKeyEvent(ev_type, key_code);
    event.target = target;
    event.current_target = target;
    event.is_trusted = true;
    event.repeat = is_repeat;
    event.alt_key = mod_alt;
    event.ctrl_key = mod_ctrl;
    event.shift_key = mod_shift;
    event.meta_key = mod_meta;
    event_dispatcher->dispatch(event);
}

void EngineView::Impl::updateModifierState(uint32_t key_code, bool pressed) {
    if (pressed) {
        pressed_keys.insert(key_code);
    } else {
        pressed_keys.erase(key_code);
    }

    switch (key_code) {
    case DONG_KEY_LEFT_CTRL:
    case DONG_KEY_RIGHT_CTRL:
        mod_ctrl = pressed;
        break;
    case DONG_KEY_LEFT_SHIFT:
    case DONG_KEY_RIGHT_SHIFT:
        mod_shift = pressed;
        break;
    case DONG_KEY_LEFT_ALT:
    case DONG_KEY_RIGHT_ALT:
        mod_alt = pressed;
        break;
    case DONG_KEY_LEFT_META:
    case DONG_KEY_RIGHT_META:
        mod_meta = pressed;
        break;
    default:
        break;
    }
}

void EngineView::Impl::dispatchClipboardEventIfNeeded(uint32_t key_code) {
    if (!event_dispatcher || !dom_manager) return;
    if (!mod_ctrl) return;

    std::string event_type;
    if (key_code == 'c' || key_code == 'C') {
        event_type = "copy";
    } else if (key_code == 'x' || key_code == 'X') {
        event_type = "cut";
    } else if (key_code == 'v' || key_code == 'V') {
        event_type = "paste";
    } else {
        return;
    }

    DOMNodePtr target;
    if (focus_manager) {
        target = focus_manager->getFocusedElement();
    }
    if (!target) {
        auto bodies = dom_manager->getElementsByTagName("body");
        target = !bodies.empty() ? bodies[0] : dom_manager->getRoot();
    }
    if (!target) return;

    std::string clipboard_data;
    if ((event_type == "copy" || event_type == "cut") && dom::isEditableElement(target)) {
        auto* state = dom::getInputState(target);
        if (state) {
            clipboard_data = state->getSelectedText();
        }
    }

    dom::EventType ev_type;
    if (event_type == "copy") {
        ev_type = dom::EventType::COPY;
    } else if (event_type == "cut") {
        ev_type = dom::EventType::CUT;
    } else {
        ev_type = dom::EventType::PASTE;
    }

    dom::Event ev = event_dispatcher->createEvent(ev_type);
    ev.target = target;
    ev.current_target = target;
    ev.is_trusted = true;
    ev.alt_key = mod_alt;
    ev.ctrl_key = mod_ctrl;
    ev.shift_key = mod_shift;
    ev.meta_key = mod_meta;
    event_dispatcher->dispatch(ev);

    if (script_bridge && script_engine) {
        ensureScriptBridgeInitialized();
        uint64_t nid = ensureNodeIdForScript(target);
        if (nid) {
            script_bridge->dispatchClipboardEvent(nid, event_type.c_str(),
                clipboard_data.empty() ? nullptr : clipboard_data.c_str());
        }
    }

    // Contenteditable clipboard operations
    if (target && target->isContentEditable() && !dom::isInputElement(target)) {
        if (event_type == "copy" || event_type == "cut") {
            if (selection && !selection->isCollapsed()) {
                std::string selected_text = selection->toString();
                DongClipboard* cb = dong_platform_get_clipboard(dong_platform_get());
                if (cb && !selected_text.empty()) {
                    dong_clipboard_set_text(cb, selected_text.c_str());
                }
                if (event_type == "cut") {
                    auto* range = selection->getRangeAt(0);
                    if (range) {
                        range->deleteContents();
                        selection->collapse(range->getStartContainer(), range->getStartOffset());
                    }
                    target->markLayoutDirty();
                    resetCaretBlink();
                    invalidate(InvalidationKind::Paint, nullptr, "input_text");
                }
            }
        } else if (event_type == "paste") {
            DongClipboard* cb = dong_platform_get_clipboard(dong_platform_get());
            if (cb) {
                char* text = dong_clipboard_get_text(cb);
                if (text) {
                    auto editable_root = dom::ContentEditableState::findEditableRoot(target);
                    if (editable_root && selection) {
                        dom::ContentEditableState::insertText(editable_root, *selection, text);
                        target->markLayoutDirty();
                        resetCaretBlink();
                        invalidate(InvalidationKind::Paint, nullptr, "input_text");
                    }
                    std::free(text);
                }
            }
        }
    }

    // Input/textarea clipboard operations
    if (target && dom::isInputElement(target)) {
        auto* state = dom::getInputState(target);
        if (state) {
            if (event_type == "copy" || event_type == "cut") {
                if (state->hasSelection()) {
                    std::string selected = state->getSelectedText();
                    DongClipboard* cb = dong_platform_get_clipboard(dong_platform_get());
                    if (cb && !selected.empty()) {
                        dong_clipboard_set_text(cb, selected.c_str());
                    }
                    if (event_type == "cut" && !target->hasAttribute("readonly")) {
                        state->deleteSelection();
                        target->setAttribute("value", state->getValue());
                        if (target->getTagName() == "textarea") {
                            target->setTextContent(state->getValue());
                            target->markLayoutDirty();
                        }
                        resetCaretBlink();
                        invalidate(InvalidationKind::Paint, nullptr, "input_text");
                    }
                }
            } else if (event_type == "paste" && !target->hasAttribute("readonly")) {
                DongClipboard* cb = dong_platform_get_clipboard(dong_platform_get());
                if (cb) {
                    char* text = dong_clipboard_get_text(cb);
                    if (text) {
                        if (text[0]) {
                            state->insertText(text, target);
                            target->setAttribute("value", state->getValue());
                            if (target->getTagName() == "textarea") {
                                target->setTextContent(state->getValue());
                                target->markLayoutDirty();
                            }
                            resetCaretBlink();
                            invalidate(InvalidationKind::Paint, nullptr, "input_text");

                            if (script_bridge && script_engine) {
                                ensureScriptBridgeInitialized();
                                uint64_t nid = script_bridge->getNodeIdFor(target);
                                if (nid) {
                                    script_bridge->dispatchInputEvent(nid, "insertFromPaste", text);
                                }
                            }
                        }
                        std::free(text);
                    }
                }
            }
        }
    }
}

uint64_t EngineView::Impl::ensureNodeIdForScript(const DOMNodePtr& node) {
    if (!node || !script_engine || !script_bridge) return 0;
    ensureScriptBridgeInitialized();
    return script_bridge->getNodeIdFor(node);
}

void EngineView::Impl::dispatchSimpleEventForNode(const DOMNodePtr& node, const char* type) {
    if (!type || !type[0] || !node || !script_engine || !script_bridge) return;
    uint64_t node_id = ensureNodeIdForScript(node);
    if (!node_id) return;
    script_bridge->dispatchSimpleEvent(node_id, type);
}

void EngineView::Impl::sendMouseMove(int32_t x, int32_t y) {
    last_mouse_x = x;
    last_mouse_y = y;

    if (devtools_overlay.isVisible() &&
        devtools_overlay.handleMouseMove(static_cast<float>(x), static_cast<float>(y))) {
        invalidate(InvalidationKind::Paint, nullptr, "devtools_hover");
        return;
    }

    if (updateTextareaResizeDrag(x, y)) {
        dispatchMouseEvent("mousemove", x, y, 0);
        return;
    }

    updateHoverState(x, y);
    updateOpenSelectHover(x, y);

    if (drag_manager) {
        if (drag_manager->hasPotentialDrag()) {
            drag_manager->updateDrag(x, y);
            if (drag_manager->isDragging()) {
                auto source = drag_manager->getDragSource();
                if (source) {
                    dispatchDragStartEvent(source, x, y);
                }
            }
        } else if (drag_manager->isDragging()) {
            drag_manager->updateDrag(x, y);
            auto source = drag_manager->getDragSource();
            if (source) {
                dispatchDragEvent(source, x, y);
            }
        }
    }

    dispatchMouseEvent("mousemove", x, y, 0);

    // Contenteditable drag-to-select
    if (ce_drag_active_ && ce_drag_editable_root_ && selection && layout_engine) {
        auto hit = dom::TextHitTester::hitTestAt(ce_drag_editable_root_, layout_engine.get(), x, y, &text_shaper_hit_);
        if (hit.found) {
            selection->extend(hit.text_node, hit.char_offset);
            invalidate(InvalidationKind::Paint, nullptr, "input_text");
        }
    }

    // Input/textarea drag-to-select
    if (input_drag_active_ && input_drag_node_ && layout_engine) {
        auto* state = dom::getInputState(input_drag_node_);
        if (state) {
            size_t current_idx = hitTestInputCharOffset(input_drag_node_, x, y);
            if (current_idx != input_drag_anchor_) {
                state->setSelection(input_drag_anchor_, current_idx);
            } else {
                state->setCursorPosition(current_idx);
            }
            invalidate(InvalidationKind::Paint, nullptr, "input_text");
        }
    }
}

void EngineView::Impl::updateOpenSelectHover(int32_t x, int32_t y) {
    if (!open_select_element) return;

    auto* state = dom::getSelectState(open_select_element);
    if (!state || !state->isOpen()) return;

    float sx = 0, sy = 0, sw = 0, sh = 0;
    float dx = 0, dy = 0, dw = 0, dh = 0;
    if (!computeSelectGeometry(layout_engine.get(), open_select_element, sx, sy, sw, sh, dx, dy, dw, dh)) {
        return;
    }

    const float fx = static_cast<float>(x);
    const float fy = static_cast<float>(y);
    const bool in_dropdown = (dh > 0.0f) && isPointInside(fx, fy, dx, dy, dw, dh);

    int new_hover = -1;
    if (in_dropdown) {
        const float rel_y = fy - dy;
        const float y_in_content = rel_y + std::max(0.0f, state->getScrollOffset());
        if (auto hit_idx = state->hitTestContentY(y_in_content)) {
            if (state->isOptionSelectable(*hit_idx)) {
                new_hover = static_cast<int>(*hit_idx);
            }
        }
    }

    if (new_hover != state->getHoverIndex()) {
        state->setHoverIndex(new_hover);
        invalidate(InvalidationKind::Paint, nullptr, "select_state");
    }
}

bool EngineView::Impl::handleOpenSelectMouseDown(int32_t x, int32_t y, int32_t button) {
    if (button != 1) return false;
    if (!open_select_element) return false;

    auto* state = dom::getSelectState(open_select_element);
    if (!state || !state->isOpen()) {
        open_select_element.reset();
        return false;
    }

    float sx = 0, sy = 0, sw = 0, sh = 0;
    float dx = 0, dy = 0, dw = 0, dh = 0;
    if (!computeSelectGeometry(layout_engine.get(), open_select_element, sx, sy, sw, sh, dx, dy, dw, dh)) {
        return false;
    }

    const float fx = static_cast<float>(x);
    const float fy = static_cast<float>(y);
    const bool in_select = isPointInside(fx, fy, sx, sy, sw, sh);
    const bool in_dropdown = (dh > 0.0f) && isPointInside(fx, fy, dx, dy, dw, dh);

    if (in_dropdown) {
        const float rel_y = fy - dy;
        const float y_in_content = rel_y + std::max(0.0f, state->getScrollOffset());
        if (auto hit_idx = state->hitTestContentY(y_in_content)) {
            const size_t option_index = *hit_idx;
            if (!state->isOptionSelectable(option_index)) {
                return true;
            }

            const size_t prev_index = state->getSelectedIndex();
            state->selectOption(option_index);
            state->applySelectionToDOM(open_select_element);
            state->close();

            if (state->getSelectedIndex() != prev_index) {
                dispatchSimpleEventForNode(open_select_element, "change");
            }

            open_select_element.reset();
            invalidate(InvalidationKind::Paint, nullptr, "select_state");
            return true;
        }
    }

    if (in_select) {
        state->close();
        open_select_element.reset();
        invalidate(InvalidationKind::Paint, nullptr, "select_state");
        return true;
    }

    state->close();
    open_select_element.reset();
    invalidate(InvalidationKind::Paint, nullptr, "select_state");
    return false;
}

void EngineView::Impl::sendMouseButton(int32_t button, bool pressed) {
    if (devtools_overlay.isVisible() &&
        devtools_overlay.handleMouseButton(static_cast<float>(last_mouse_x),
                                           static_cast<float>(last_mouse_y),
                                           pressed, button)) {
        invalidate(InvalidationKind::Paint, nullptr, "devtools_click");
        return;
    }

    if (endTextareaResize(button, pressed)) {
        return;
    }

    if (pressed && beginTextareaResize(button)) {
        return;
    }

    updateHoverState(last_mouse_x, last_mouse_y);

    if (!pressed && drag_manager && drag_manager->isDragging()) {
        auto source = drag_manager->getDragSource();
        drop_target = hitElementAt(last_mouse_x, last_mouse_y);

        if (source) {
            if (drop_target && drop_target != source) {
                dispatchDropEvent(drop_target, last_mouse_x, last_mouse_y);
            }
            dispatchDragEndEvent(source, last_mouse_x, last_mouse_y);
        }

        drag_manager->endDrag(last_mouse_x, last_mouse_y);
        drop_target.reset();
        invalidate(InvalidationKind::Paint, nullptr, "input_text");
    } else if (!pressed && drag_manager && drag_manager->hasPotentialDrag()) {
        drag_manager->endDrag(last_mouse_x, last_mouse_y);
    }

    if (pressed) {
        hideNativeTooltip();
        if (handleOpenSelectMouseDown(last_mouse_x, last_mouse_y, button)) {
            return;
        }

        auto hit = hitElementAt(last_mouse_x, last_mouse_y);

        if (drag_manager && button == 1 && hit && hit->hasAttribute("draggable") &&
            hit->getAttribute("draggable") == "true") {
            drag_manager->beginDrag(hit, last_mouse_x, last_mouse_y);
        }

        auto select_hit = normalizeSelectHit(hit);
        if (select_hit && button == 1 && !select_hit->hasAttribute("disabled")) {
            auto* state = dom::getSelectState(select_hit);
            if (state) {
                state->syncFromDOM(select_hit);

                if (open_select_element && open_select_element.get() != select_hit.get()) {
                    auto* open_state = dom::getSelectState(open_select_element);
                    if (open_state && open_state->isOpen()) {
                        open_state->close();
                    }
                    open_select_element.reset();
                }

                if (state->isOpen()) {
                    state->close();
                    open_select_element.reset();
                } else {
                    state->open();
                    open_select_element = select_hit;
                }

                setActiveElement(select_hit);
                invalidate(InvalidationKind::Paint, nullptr, "select_state");
                return;
            }
        }

        setActiveElement(hit);
        dispatchMouseEvent("mousedown", last_mouse_x, last_mouse_y, button);

        if (hit) {
            DONG_LOG_DEBUG("[CE-Mouse] mousedown: hit=%s ce=%d sel_ranges=%u sel_collapsed=%d",
                          hit->getTagName().c_str(), (int)hit->isContentEditable(),
                          selection ? selection->getRangeCount() : 0,
                          selection ? (int)selection->isCollapsed() : -1);
        }

        if (focus_manager && layout_engine && selection && hit) {
            DOMNodePtr editable_root;

            auto focused = focus_manager->getFocusedElement();
            if (focused && focused->isContentEditable() && !dom::isInputElement(focused)) {
                editable_root = dom::ContentEditableState::findEditableRoot(focused);
                if (editable_root && !(hit == editable_root || editable_root->contains(hit))) {
                    editable_root.reset();
                }
            }

            if (!editable_root && hit->isContentEditable() && !dom::isInputElement(hit)) {
                editable_root = dom::ContentEditableState::findEditableRoot(hit);
            }

            if (editable_root) {
                auto text_hit = dom::TextHitTester::hitTestAt(editable_root, layout_engine.get(), last_mouse_x, last_mouse_y, &text_shaper_hit_);
                if (text_hit.found) {
                    const std::string& txt = text_hit.text_node->getRawTextContent();
                    std::string before = txt.substr(0, std::min(static_cast<uint32_t>(txt.size()), text_hit.char_offset));
                    std::string after = text_hit.char_offset < txt.size() ? txt.substr(text_hit.char_offset) : "";
                    DONG_LOG_WARN("[CE-Mouse]   collapse off=%u text_size=%zu before=\"%s\" | after=\"%s\"",
                                   text_hit.char_offset, txt.size(), before.c_str(), after.c_str());
                    selection->collapse(text_hit.text_node, text_hit.char_offset);
                    if (auto* r = selection->getRangeAt(0)) {
                        auto c = r->getStartContainer();
                        DONG_LOG_WARN("[CE-Mouse]   collapsed(range) off=%u type=%s text=\"%s\"",
                                      r->getStartOffset(),
                                      c ? (c->getType() == dom::DOMNode::NodeType::TEXT ? "text" : "elem") : "null",
                                      (c && c->getType() == dom::DOMNode::NodeType::TEXT) ? c->getRawTextContent().c_str() : "");
                    }
                } else {
                    DOMNodePtr last_text;
                    std::function<void(const DOMNodePtr&)> find_last_text;
                    find_last_text = [&](const DOMNodePtr& n) {
                        if (!n) return;
                        if (n->getType() == dom::DOMNode::NodeType::TEXT) {
                            last_text = n;
                            return;
                        }
                        for (const auto& c : n->getChildren()) {
                            find_last_text(c);
                        }
                    };
                    find_last_text(editable_root);
                    if (last_text) {
                        const auto end_off = static_cast<uint32_t>(last_text->getRawTextContent().size());
                        DONG_LOG_WARN("[CE-Mouse]   fallback collapse to last text end off=%u", end_off);
                        selection->collapse(last_text, end_off);
                    } else {
                        auto new_text = std::make_shared<dom::DOMNode>(dom::DOMNode::NodeType::TEXT);
                        new_text->setTextContent("");
                        editable_root->appendChild(new_text);
                        editable_root->markLayoutDirty();
                        DONG_LOG_WARN("[CE-Mouse]   fallback create empty text node and collapse");
                        selection->collapse(new_text, 0);
                    }
                }
                ce_drag_active_ = true;
                ce_drag_editable_root_ = editable_root;
                resetCaretBlink();
                invalidate(InvalidationKind::Paint, nullptr, "input_text");
            }
        }

        if (focus_manager && layout_engine && hit && dom::isInputElement(hit) && button == 1) {
            auto* state = dom::getInputState(hit);
            if (state && !hit->hasAttribute("readonly") && !hit->hasAttribute("disabled")) {
                size_t char_idx = hitTestInputCharOffset(hit, last_mouse_x, last_mouse_y);
                state->setCursorPosition(char_idx);
                hit->setAttribute("value", state->getValue());
                input_drag_active_ = true;
                input_drag_node_ = hit;
                input_drag_anchor_ = char_idx;
                resetCaretBlink();
                invalidate(InvalidationKind::Paint, nullptr, "input_text");
            }
        }

        if (button == 2) {
            dispatchMouseEvent("contextmenu", last_mouse_x, last_mouse_y, button);
        }

        return;
    }

    dispatchMouseEvent("mouseup", last_mouse_x, last_mouse_y, button);

    ce_drag_active_ = false;
    ce_drag_editable_root_.reset();
    input_drag_active_ = false;
    input_drag_node_.reset();

    if (focus_manager && dom_manager && layout_engine) {
        auto clicked = hitTestElementAt(dom_manager.get(), layout_engine.get(), last_mouse_x, last_mouse_y);
        if (clicked) {
            focus_manager->focusOnClick(clicked);

            auto focused = focus_manager->getFocusedElement();
            if (focused && focused->isContentEditable() && !dom::isInputElement(focused)) {
                auto editable_root = dom::ContentEditableState::findEditableRoot(focused);
                if (editable_root && selection) {
                    double now = last_wall_time_sec;
                    if (now - last_click_time_ < DOUBLE_CLICK_TIME &&
                        std::abs(last_mouse_x - last_click_x_) < DOUBLE_CLICK_DIST &&
                        std::abs(last_mouse_y - last_click_y_) < DOUBLE_CLICK_DIST) {
                        click_count_++;
                    } else {
                        click_count_ = 1;
                    }
                    last_click_time_ = now;
                    last_click_x_ = last_mouse_x;
                    last_click_y_ = last_mouse_y;

                    if (click_count_ == 2) {
                        dom::ContentEditableState::selectWordAtCaret(editable_root, *selection);
                        resetCaretBlink();
                        invalidate(InvalidationKind::Paint, nullptr, "input_text");
                    } else if (click_count_ >= 3) {
                        selection->selectAllChildren(editable_root);
                        resetCaretBlink();
                        invalidate(InvalidationKind::Paint, nullptr, "input_text");
                    }
                }
            }
        }
    }

    clearActiveElement();
    dispatchMouseEvent("click", last_mouse_x, last_mouse_y, button);

    // Handle <label> for attribute - clicking label focuses associated element
    if (dom_manager && layout_engine && focus_manager) {
        auto clicked = hitTestElementAt(dom_manager.get(), layout_engine.get(), last_mouse_x, last_mouse_y);
        if (clicked && clicked->getTagName() == "label" && clicked->hasAttribute("for")) {
            std::string target_id = clicked->getAttribute("for");
            if (!target_id.empty()) {
                auto target_element = dom_manager->getElementById(target_id);
                if (target_element) {
                    std::string tag = target_element->getTagName();
                    if (tag == "input" || tag == "textarea" || tag == "select" || tag == "button") {
                        focus_manager->setFocus(target_element);
                        invalidate(InvalidationKind::Paint, nullptr, "focus");
                    }
                }
            }
        }
    }

    // Checkbox/radio, <summary>, and <a href="#..."> click handling
    if (dom_manager && layout_engine) {
        auto clicked = hitTestElementAt(dom_manager.get(), layout_engine.get(), last_mouse_x, last_mouse_y);
        if (clicked && clicked->getTagName() == "input" && !clicked->hasAttribute("disabled")) {
            std::string type = clicked->getAttribute("type");
            if (type == "checkbox") {
                if (clicked->hasAttribute("checked")) {
                    clicked->removeAttribute("checked");
                } else {
                    clicked->setAttribute("checked", "");
                }
                invalidate(InvalidationKind::Paint, nullptr, "checkbox_toggle");
                dispatchSimpleEventForNode(clicked, "change");
            } else if (type == "radio") {
                if (!clicked->hasAttribute("checked")) {
                    std::string name = clicked->getAttribute("name");
                    if (!name.empty()) {
                        auto inputs = dom_manager->getElementsByTagName("input");
                        for (auto& inp : inputs) {
                            if (inp.get() != clicked.get() &&
                                inp->getAttribute("type") == "radio" &&
                                inp->getAttribute("name") == name) {
                                inp->removeAttribute("checked");
                            }
                        }
                    }
                    clicked->setAttribute("checked", "");
                    invalidate(InvalidationKind::Paint, nullptr, "checkbox_toggle");
                    dispatchSimpleEventForNode(clicked, "change");
                }
            }
        }

        if (clicked && dom::isSummaryElement(clicked) && button == 1) {
            auto parent = clicked->getParent();
            DOMNodePtr details_element;
            while (parent) {
                if (dom::isDetailsElement(parent)) {
                    details_element = parent;
                    break;
                }
                parent = parent->getParent();
            }

            if (details_element) {
                auto* state = dom::getDetailsState(details_element);
                if (state) {
                    state->toggle();
                    state->applyOpenStateToDOM(details_element);
                    dispatchSimpleEventForNode(details_element, "toggle");
                    invalidate(InvalidationKind::Layout, nullptr, "dom_mutation");
                    return;
                }
            }
        }

        if (clicked && clicked->getTagName() == "a" && clicked->hasAttribute("href") && button == 1) {
            std::string href = clicked->getAttribute("href");
            if (!href.empty() && href[0] == '#') {
                std::string target_id = href.substr(1);
                if (!target_id.empty()) {
                    auto target_element = dom_manager->getElementById(target_id);
                    if (target_element) {
                        target_element->scrollIntoView(true);
                        setCurrentFragment(target_id);
                        invalidate(InvalidationKind::Style, nullptr, "setAttribute");
                    }
                }
            }
        }
    }
}

void EngineView::Impl::sendMouseWheel(float delta_x, float delta_y) {
    smooth_scroll_scan_needed_ = true;
    constexpr float kScrollSpeed = 20.0f;
    float scroll_dx = delta_x * kScrollSpeed;
    float scroll_dy = delta_y * kScrollSpeed;

    if (devtools_overlay.isVisible() &&
        devtools_overlay.handleMouseWheel(static_cast<float>(last_mouse_x),
                                          static_cast<float>(last_mouse_y),
                                          scroll_dy)) {
        invalidate(InvalidationKind::Paint, nullptr, "devtools_scroll");
        return;
    }

    if (open_select_element) {
        auto* state = dom::getSelectState(open_select_element);
        if (state && state->isOpen()) {
            float sx = 0, sy = 0, sw = 0, sh = 0;
            float dx = 0, dy = 0, dw = 0, dh = 0;
            if (computeSelectGeometry(layout_engine.get(), open_select_element, sx, sy, sw, sh, dx, dy, dw, dh)) {
                const float fx = static_cast<float>(last_mouse_x);
                const float fy = static_cast<float>(last_mouse_y);
                const bool in_dropdown = (dh > 0.0f) && isPointInside(fx, fy, dx, dy, dw, dh);
                if (in_dropdown) {
                    const float prev = state->getScrollOffset();
                    state->scrollBy(scroll_dy, dh);
                    if (state->getScrollOffset() != prev) {
                        updateOpenSelectHover(last_mouse_x, last_mouse_y);
                        invalidate(InvalidationKind::Paint, open_select_element, "scroll");
                    }
                    return;
                }
            }
        }
    }

    auto scroll_container = findScrollContainerAt(dom_manager.get(), layout_engine.get(), last_mouse_x, last_mouse_y);
    if (!scroll_container) {
        return;
    }

    auto result = scroll_container->scrollBy(scroll_dx, scroll_dy);

    const auto& style = scroll_container->getComputedStyle();
    bool allow_chain_x = (style.overscroll_behavior_x == dom::CSSOverscrollBehavior::Auto);
    bool allow_chain_y = (style.overscroll_behavior_y == dom::CSSOverscrollBehavior::Auto);

    bool should_chain_x = !result.consumed_x && allow_chain_x && (scroll_dx != 0.0f);
    bool should_chain_y = !result.consumed_y && allow_chain_y && (scroll_dy != 0.0f);

    if (should_chain_x || should_chain_y) {
        auto parent = scroll_container->getParent();
        while (parent) {
            if (parent->isScrollContainer()) {
                float remaining_dx = should_chain_x ? scroll_dx : 0.0f;
                float remaining_dy = should_chain_y ? scroll_dy : 0.0f;
                parent->scrollBy(remaining_dx, remaining_dy);
                scroll_container = parent;
                break;
            }
            parent = parent->getParent();
        }
    }

    invalidate(InvalidationKind::Paint, scroll_container, "scroll");

    if (script_bridge && script_engine) {
        ensureScriptBridgeInitialized();
        uint64_t nid = script_bridge->getNodeIdFor(scroll_container);
        if (nid) {
            script_bridge->dispatchSimpleEvent(nid, "scroll");
        }
    }
}

void EngineView::Impl::sendKey(uint32_t key_code, bool pressed) {
    updateModifierState(key_code, pressed);

    // P1-3: F12 toggles DevTools overlay
    if (pressed && key_code == DONG_KEY_F12) {
        devtools_overlay.toggle();
        if (devtools_overlay.isVisible() && dom_manager) {
            devtools_overlay.setRoot(dom_manager->getRoot());
            devtools_overlay.setViewport(static_cast<float>(width), static_cast<float>(height));
        }
        invalidate(InvalidationKind::Paint, nullptr, "devtools_toggle");
        return;
    }

    if (pressed) {
        dispatchClipboardEventIfNeeded(key_code);

        // Escape closes topmost modal dialog
        if (key_code == DONG_KEY_ESCAPE && !top_layer.empty()) {
            auto dialog = top_layer.back();
            auto* state = dom::getDialogState(dialog);
            if (state && state->isOpen() && state->isModal()) {
                bool should_close = true;
                if (event_dispatcher) {
                    dom::Event cancel_evt = event_dispatcher->createEvent(dom::EventType::CANCEL);
                    cancel_evt.target = dialog;
                    cancel_evt.current_target = dialog;
                    cancel_evt.is_trusted = true;
                    event_dispatcher->dispatch(cancel_evt);
                    should_close = !cancel_evt.prevented;
                }
                const bool was_still_open = state->isOpen();
                if (should_close || !was_still_open) {
                    if (should_close && was_still_open) {
                        state->close("");
                        dialog->removeAttribute("open");
                        dialog->markStyleDirty();
                        dialog->markLayoutDirty();
                    }
                    auto it = std::find(top_layer.begin(), top_layer.end(), dialog);
                    if (it != top_layer.end()) {
                        top_layer.erase(it);
                    }
                    dialog_scan_needed_ = true;
                    DOMNodePtr next_modal = top_layer.empty() ? nullptr : top_layer.back();
                    if (focus_manager) {
                        focus_manager->setModalDialogRoot(next_modal);
                    }
                    if (auto* doc_ctx = dom_manager ? dom_manager->getDocumentContext() : nullptr) {
                        doc_ctx->setModalDialogRoot(next_modal);
                    }

                    if (should_close && was_still_open && event_dispatcher) {
                        dom::Event close_evt = event_dispatcher->createEvent(dom::EventType::CLOSE);
                        close_evt.target = dialog;
                        close_evt.current_target = dialog;
                        close_evt.is_trusted = true;
                        event_dispatcher->dispatch(close_evt);
                    }
                }
                invalidate(InvalidationKind::Layout, nullptr, "dialog");
                return;
            }
        }

        if (key_code == DONG_KEY_TAB && focus_manager && dom_manager) {
            focus_manager->moveFocus(dom_manager->getRoot(), mod_shift);
            invalidate(InvalidationKind::Style, focus_manager->getFocusedElement(), "tab_focus");
            return;
        }

        // Handle select element keyboard navigation
        if (focus_manager && dom_manager) {
            auto focused = focus_manager->getFocusedElement();
            if (focused && focused->getTagName() == "select" && !focused->hasAttribute("disabled")) {
                auto* state = dom::getSelectState(focused);
                if (state) {
                    state->syncFromDOM(focused);

                    auto nextEnabled = [&](size_t start, int dir) {
                        if (state->getOptionCount() == 0) return start;
                        size_t idx = start;
                        for (size_t step = 0; step < state->getOptionCount(); ++step) {
                            int ni = static_cast<int>(idx) + dir;
                            if (ni < 0 || ni >= static_cast<int>(state->getOptionCount())) break;
                            idx = static_cast<size_t>(ni);
                            if (state->isOptionSelectable(idx)) return idx;
                        }
                        return start;
                    };

                    auto ensureVisible = [&](size_t idx) {
                        float sx = 0, sy = 0, sw = 0, sh = 0;
                        float dx = 0, dy = 0, dw = 0, dh = 0;
                        if (!computeSelectGeometry(layout_engine.get(), focused, sx, sy, sw, sh, dx, dy, dw, dh)) return;
                        if (dh <= 0.0f) return;

                        const auto& opts = state->getOptions();
                        if (idx >= opts.size()) return;
                        float top = 0.0f;
                        for (size_t i = 0; i < idx; ++i) {
                            top += dom::SelectElementState::getItemHeight(opts[i].type);
                        }
                        const float bottom = top + dom::SelectElementState::getItemHeight(opts[idx].type);
                        const float scroll = std::max(0.0f, state->getScrollOffset());

                        if (top < scroll) {
                            state->scrollBy(top - scroll, dh);
                        } else if (bottom > scroll + dh) {
                            state->scrollBy(bottom - (scroll + dh), dh);
                        }
                    };

                    bool handled = false;

                    if (key_code == DONG_KEY_UP || key_code == DONG_KEY_DOWN) {
                        const int dir = (key_code == DONG_KEY_DOWN) ? 1 : -1;

                        if (state->isOpen()) {
                            const int h = state->getHoverIndex();
                            const size_t base = (h >= 0) ? static_cast<size_t>(h) : state->getSelectedIndex();
                            const size_t next = nextEnabled(base, dir);
                            state->setHoverIndex(static_cast<int>(next));
                            ensureVisible(next);
                            invalidate(InvalidationKind::Paint, nullptr, "select_state");
                            handled = true;
                        } else {
                            const size_t prev = state->getSelectedIndex();
                            const size_t next = nextEnabled(prev, dir);
                            if (next != prev) {
                                state->selectOption(next);
                                state->applySelectionToDOM(focused);
                                invalidate(InvalidationKind::Paint, nullptr, "select_state");
                                dispatchSimpleEventForNode(focused, "change");
                            }
                            handled = true;
                        }
                    } else if (key_code == DONG_KEY_ENTER || key_code == DONG_KEY_KP_ENTER) {
                        if (state->isOpen()) {
                            const int h = state->getHoverIndex();
                            if (h >= 0) {
                                const size_t prev = state->getSelectedIndex();
                                state->selectOption(static_cast<size_t>(h));
                                state->applySelectionToDOM(focused);
                                if (state->getSelectedIndex() != prev) {
                                    dispatchSimpleEventForNode(focused, "change");
                                }
                            }

                            state->close();
                            if (open_select_element.get() == focused.get()) {
                                open_select_element.reset();
                            }
                            invalidate(InvalidationKind::Paint, nullptr, "select_state");
                            handled = true;
                        } else {
                            state->open();
                            open_select_element = focused;
                            invalidate(InvalidationKind::Paint, nullptr, "select_state");
                            handled = true;
                        }
                    } else if (key_code == DONG_KEY_ESCAPE) {
                        if (state->isOpen()) {
                            state->close();
                            if (open_select_element.get() == focused.get()) {
                                open_select_element.reset();
                            }
                            invalidate(InvalidationKind::Paint, nullptr, "select_state");
                            handled = true;
                        }
                    }

                    if (handled) {
                        dispatchKeyEvent("keydown", key_code);
                        return;
                    }
                }
            }
        }

        // Handle Enter key in form inputs
        if ((key_code == DONG_KEY_ENTER || key_code == DONG_KEY_KP_ENTER) && focus_manager && dom_manager) {
            auto focused = focus_manager->getFocusedElement();
            if (focused && focused->getTagName() == "input") {
                auto current = focused->getParent();
                while (current) {
                    if (current->getTagName() == "form") {
                        if (script_bridge && script_engine) {
                            ensureScriptBridgeInitialized();
                            uint64_t form_id = script_bridge->getNodeIdFor(current);
                            if (form_id) {
                                script_bridge->dispatchSimpleEvent(form_id, "submit");
                            }
                        }
                        dispatchKeyEvent("keydown", key_code);
                        return;
                    }
                    current = current->getParent();
                }
            }
        }

        // Handle editable input/textarea keyboard
        if (focus_manager) {
            auto focused = focus_manager->getFocusedElement();
            if (focused && dom::isEditableElement(focused) && !focused->hasAttribute("readonly")) {
                auto* state = dom::getInputState(focused);
                if (state) {
                    bool handled = false;
                    const char* input_type = nullptr;

                    if (key_code == DONG_KEY_BACKSPACE) {
                        input_type = "deleteContentBackward";
                        if (dispatchBeforeInputForNode(focused, input_type, nullptr)) {
                            dispatchKeyEvent("keydown", key_code);
                            return;
                        }
                        state->deleteBackward();
                        handled = true;
                    } else if (key_code == DONG_KEY_DELETE) {
                        input_type = "deleteContentForward";
                        if (dispatchBeforeInputForNode(focused, input_type, nullptr)) {
                            dispatchKeyEvent("keydown", key_code);
                            return;
                        }
                        state->deleteForward();
                        handled = true;
                    } else if ((key_code == DONG_KEY_ENTER || key_code == DONG_KEY_KP_ENTER) && focused->getTagName() == "textarea") {
                        input_type = "insertLineBreak";
                        if (dispatchBeforeInputForNode(focused, input_type, "\n")) {
                            dispatchKeyEvent("keydown", key_code);
                            return;
                        }
                        state->insertText("\n", focused);
                        handled = true;
                    } else if (key_code == DONG_KEY_LEFT || key_code == DONG_KEY_RIGHT) {
                        if (mod_shift) {
                            size_t cursor = state->getCursorPosition();
                            size_t new_pos = (key_code == DONG_KEY_RIGHT)
                                ? std::min(cursor + 1, state->charCount())
                                : (cursor > 0 ? cursor - 1 : 0);
                            if (state->hasSelection()) {
                                size_t sel_start = state->getSelectionStart();
                                size_t sel_end = state->getSelectionEnd();
                                if (cursor == sel_end) {
                                    state->setSelection(sel_start, new_pos);
                                } else {
                                    state->setSelection(new_pos, sel_end);
                                }
                            } else {
                                state->setSelection(cursor, new_pos);
                            }
                            handled = true;
                        } else {
                            if (state->hasSelection()) {
                                size_t pos = (key_code == DONG_KEY_LEFT) ? state->getSelectionStart() : state->getSelectionEnd();
                                state->setCursorPosition(pos);
                            } else {
                                state->moveCursor(key_code == DONG_KEY_RIGHT ? 1 : -1);
                            }
                            handled = true;
                        }
                    } else if (key_code == DONG_KEY_HOME) {
                        state->setCursorPosition(0);
                        handled = true;
                    } else if (key_code == DONG_KEY_END) {
                        state->setCursorPosition(state->charCount());
                        handled = true;
                    } else if ((key_code == DONG_KEY_UP || key_code == DONG_KEY_DOWN) && focused->getTagName() == "textarea") {
                        const std::string& val = state->getValue();
                        size_t cursor = state->getCursorPosition();
                        std::vector<std::string> lines;
                        {
                            std::string::size_type start = 0;
                            for (;;) {
                                auto pos = val.find('\n', start);
                                if (pos == std::string::npos) {
                                    lines.push_back(val.substr(start));
                                    break;
                                }
                                lines.push_back(val.substr(start, pos - start));
                                start = pos + 1;
                            }
                        }
                        int cur_line = 0;
                        size_t chars_before = 0;
                        for (size_t li = 0; li < lines.size(); li++) {
                            size_t line_chars = 0;
                            for (size_t bi = 0; bi < lines[li].size(); ) {
                                unsigned char c = static_cast<unsigned char>(lines[li][bi]);
                                if (c < 0x80) bi += 1;
                                else if (c < 0xE0) bi += 2;
                                else if (c < 0xF0) bi += 3;
                                else bi += 4;
                                line_chars++;
                            }
                            if (cursor <= chars_before + line_chars) {
                                cur_line = static_cast<int>(li);
                                break;
                            }
                            chars_before += line_chars + 1;
                            cur_line = static_cast<int>(li);
                        }
                        size_t cur_col = cursor - chars_before;

                        int target_line = (key_code == DONG_KEY_UP) ? cur_line - 1 : cur_line + 1;
                        if (target_line >= 0 && target_line < static_cast<int>(lines.size())) {
                            size_t target_line_chars = 0;
                            for (size_t bi = 0; bi < lines[target_line].size(); ) {
                                unsigned char c = static_cast<unsigned char>(lines[target_line][bi]);
                                if (c < 0x80) bi += 1;
                                else if (c < 0xE0) bi += 2;
                                else if (c < 0xF0) bi += 3;
                                else bi += 4;
                                target_line_chars++;
                            }
                            size_t target_col = std::min(cur_col, target_line_chars);
                            size_t global_idx = 0;
                            for (int li = 0; li < target_line; li++) {
                                size_t lc = 0;
                                for (size_t bi = 0; bi < lines[li].size(); ) {
                                    unsigned char c = static_cast<unsigned char>(lines[li][bi]);
                                    if (c < 0x80) bi += 1;
                                    else if (c < 0xE0) bi += 2;
                                    else if (c < 0xF0) bi += 3;
                                    else bi += 4;
                                    lc++;
                                }
                                global_idx += lc + 1;
                            }
                            global_idx += target_col;
                            state->setCursorPosition(global_idx);
                            handled = true;
                        }
                    } else if (mod_ctrl && (key_code == 'a' || key_code == 'A')) {
                        state->selectAll();
                        handled = true;
                    }

                    if (handled) {
                        focused->setAttribute("value", state->getValue());
                        if (focused->getTagName() == "textarea") {
                            focused->setTextContent(state->getValue());
                            focused->markLayoutDirty();
                        }
                        resetCaretBlink();
                        invalidate(InvalidationKind::Paint, nullptr, "input_text");

                        if (input_type && script_bridge && script_engine) {
                            ensureScriptBridgeInitialized();
                            uint64_t nid = script_bridge->getNodeIdFor(focused);
                            if (nid) {
                                script_bridge->dispatchInputEvent(nid, input_type, nullptr);
                            }
                        }
                        dispatchKeyEvent("keydown", key_code);
                        return;
                    }
                }
            }
        }

        // Handle contenteditable keyboard
        if (focus_manager && dom_manager) {
            auto focused = focus_manager->getFocusedElement();
            if (focused && focused->isContentEditable() && !dom::isInputElement(focused)) {
                auto editable_root = dom::ContentEditableState::findEditableRoot(focused);
                if (editable_root && selection) {
                    if (selection->getRangeCount() == 0) {
                        DOMNodePtr last_text;
                        std::function<void(const DOMNodePtr&)> find_last_text;
                        find_last_text = [&](const DOMNodePtr& n) {
                            if (!n) return;
                            if (n->getType() == dom::DOMNode::NodeType::TEXT) {
                                last_text = n;
                                return;
                            }
                            for (const auto& c : n->getChildren()) {
                                find_last_text(c);
                            }
                        };
                        find_last_text(editable_root);
                        if (!last_text) {
                            last_text = std::make_shared<dom::DOMNode>(dom::DOMNode::NodeType::TEXT);
                            last_text->setTextContent("");
                            editable_root->appendChild(last_text);
                            editable_root->markLayoutDirty();
                        }
                        selection->collapse(last_text, static_cast<uint32_t>(last_text->getRawTextContent().size()));
                    }

                    bool ce_handled = false;
                    if (key_code == DONG_KEY_BACKSPACE) {
                        ce_handled = dom::ContentEditableState::deleteBackward(editable_root, *selection);
                    } else if (key_code == DONG_KEY_DELETE) {
                        ce_handled = dom::ContentEditableState::deleteForward(editable_root, *selection);
                    } else if (key_code == DONG_KEY_ENTER || key_code == DONG_KEY_KP_ENTER) {
                        if (auto* r = selection->getRangeAt(0)) {
                            auto c = r->getStartContainer();
                            DONG_LOG_WARN("[CE-Key] Enter pre-insert: collapsed=%d off=%u type=%s text=\"%s\"",
                                          (int)selection->isCollapsed(),
                                          r->getStartOffset(),
                                          c ? (c->getType() == dom::DOMNode::NodeType::TEXT ? "text" : "elem") : "null",
                                          (c && c->getType() == dom::DOMNode::NodeType::TEXT) ? c->getRawTextContent().c_str() : "");
                        }
                        ce_handled = dom::ContentEditableState::insertParagraph(editable_root, *selection);
                    } else if (key_code == DONG_KEY_LEFT || key_code == DONG_KEY_RIGHT) {
                        int dir = (key_code == DONG_KEY_RIGHT) ? 1 : -1;
                        if (mod_shift) {
                            ce_handled = dom::ContentEditableState::extendSelection(editable_root, *selection, dir);
                        } else {
                            ce_handled = dom::ContentEditableState::moveCaret(editable_root, *selection, dir);
                        }
                    } else if (key_code == DONG_KEY_UP || key_code == DONG_KEY_DOWN) {
                        int dir = (key_code == DONG_KEY_DOWN) ? 1 : -1;
                        ce_handled = dom::ContentEditableState::moveCaretVertical(editable_root, *selection, dir);
                    } else if (key_code == DONG_KEY_HOME || key_code == DONG_KEY_END) {
                        ce_handled = dom::ContentEditableState::moveCaretToLineEdge(editable_root, *selection, key_code == DONG_KEY_END);
                    } else if (mod_ctrl && (key_code == 'a' || key_code == 'A')) {
                        selection->selectAllChildren(editable_root);
                        ce_handled = true;
                    }
                    if (ce_handled) {
                        resetCaretBlink();
                        invalidate(InvalidationKind::Paint, nullptr, "input_text");
                        dispatchKeyEvent("keydown", key_code);
                        return;
                    }
                }
            }
        }

        dispatchKeyEvent("keydown", key_code);
    } else {
        dispatchKeyEvent("keyup", key_code);
    }
}

void EngineView::Impl::sendText(const char* text) {
    if (!text || !text[0]) return;

    DOMNodePtr focused;
    if (focus_manager) {
        focused = focus_manager->getFocusedElement();
    }

    if (focused && dom::isEditableElement(focused)) {
        if (focused->hasAttribute("readonly")) {
            return;
        }

        auto* state = dom::getInputState(focused);
        if (state) {
            if (state->isComposing()) {
                finishComposition(focused, state);
            }

            if (dispatchBeforeInputForNode(focused, "insertText", text)) {
                return;
            }

            state->insertText(text, focused);
            focused->setAttribute("value", state->getValue());
            if (focused->getTagName() == "textarea") {
                focused->setTextContent(state->getValue());
                focused->markLayoutDirty();
            }
            resetCaretBlink();
            invalidate(InvalidationKind::Paint, nullptr, "input_text");

            if (script_bridge && script_engine) {
                ensureScriptBridgeInitialized();
                uint64_t nid = script_bridge->getNodeIdFor(focused);
                if (nid) {
                    script_bridge->dispatchInputEvent(nid, "insertText", text);
                }
            }
        }
    }

    if (focused && focused->isContentEditable() && !dom::isInputElement(focused)) {
        auto editable_root = dom::ContentEditableState::findEditableRoot(focused);
        if (editable_root && selection) {
            dom::ContentEditableState::insertText(editable_root, *selection, text);
            resetCaretBlink();
            invalidate(InvalidationKind::Paint, nullptr, "input_text");
        }
    }
}

void EngineView::Impl::sendTextEditing(const char* text, int32_t /*cursor*/, int32_t /*selection_length*/) {
    DOMNodePtr focused;
    if (focus_manager) {
        focused = focus_manager->getFocusedElement();
    }
    if (!focused || !dom::isEditableElement(focused)) return;
    if (focused->hasAttribute("readonly")) return;

    auto* state = dom::getInputState(focused);
    if (!state) return;

    bool is_empty = (!text || !text[0]);

    if (is_empty && state->isComposing()) {
        finishComposition(focused, state);
    } else if (!is_empty && !state->isComposing()) {
        beginComposition(focused, state, text);
    } else if (!is_empty && state->isComposing()) {
        continueComposition(focused, state, text);
    }
}

bool EngineView::Impl::focusNav(int dir) {
    if (!focus_manager || !dom_manager || !layout_engine) {
        return false;
    }

    if (dir == 4 /* DONG_NAV_NEXT */) {
        focus_manager->moveFocus(dom_manager->getRoot(), false);
        invalidate(InvalidationKind::Paint, nullptr, "focus");
        return true;
    }
    if (dir == 5 /* DONG_NAV_PREV */) {
        focus_manager->moveFocus(dom_manager->getRoot(), true);
        invalidate(InvalidationKind::Paint, nullptr, "focus");
        return true;
    }

    input::NavDirection nav_dir;
    switch (dir) {
        case 0: nav_dir = input::NavDirection::Up; break;
        case 1: nav_dir = input::NavDirection::Down; break;
        case 2: nav_dir = input::NavDirection::Left; break;
        case 3: nav_dir = input::NavDirection::Right; break;
        default: return false;
    }

    auto current = focus_manager->getFocusedElement();

    std::vector<DOMNodePtr> candidates;
    collectFocusableCandidates(dom_manager->getRoot(), candidates);

    if (candidates.empty()) {
        return false;
    }

    if (!current) {
        focus_manager->setKeyboardFocus(true);
        focus_manager->setFocus(candidates.front());
        invalidate(InvalidationKind::Paint, nullptr, "focus");
        return true;
    }

    auto target = input::findSpatialNavTarget(current, nav_dir, candidates, layout_engine.get());
    if (!target) {
        return false;
    }

    focus_manager->setKeyboardFocus(true);
    focus_manager->setFocus(target);
    invalidate(InvalidationKind::Paint, nullptr, "focus");
    return true;
}

bool EngineView::Impl::sendGamepadButton(int32_t gamepad_id, int button, bool pressed) {
    if (!pressed) {
        return true;
    }

    bool prevented = dispatchGamepadButtonEvent(gamepad_id, button, pressed);
    if (prevented) {
        return true;
    }

    switch (button) {
        case 0: return focusNav(0);
        case 1: return focusNav(1);
        case 2: return focusNav(2);
        case 3: return focusNav(3);
        case 4: return clickFocusedElement();
        case 5: return handleGamepadCancel();
        default: break;
    }
    return true;
}

void EngineView::Impl::collectFocusableCandidates(const DOMNodePtr& node,
                                                  std::vector<DOMNodePtr>& out) {
    if (!node) return;
    if (node->hasAttribute("inert")) return;

    if (dom::FocusManager::isFocusable(node)) {
        const auto* layout = layout_engine->getLayout(node);
        if (layout && layout->width > 0 && layout->height > 0) {
            out.push_back(node);
        }
    }

    for (const auto& child : node->getChildren()) {
        collectFocusableCandidates(child, out);
    }
}

bool EngineView::Impl::dispatchGamepadButtonEvent(int32_t gamepad_id, int button, bool pressed) {
    if (!script_bridge || !script_engine) return false;
    ensureScriptBridgeInitialized();

    DOMNodePtr target;
    if (focus_manager) {
        target = focus_manager->getFocusedElement();
    }
    if (!target && dom_manager) {
        target = dom_manager->getRoot();
    }
    if (!target) return false;

    uint64_t node_id = ensureNodeIdForScript(target);
    if (!node_id) return false;

    const char* button_name = "unknown";
    switch (button) {
        case 0: button_name = "dpad_up"; break;
        case 1: button_name = "dpad_down"; break;
        case 2: button_name = "dpad_left"; break;
        case 3: button_name = "dpad_right"; break;
        case 4: button_name = "a"; break;
        case 5: button_name = "b"; break;
        case 6: button_name = "x"; break;
        case 7: button_name = "y"; break;
        case 8: button_name = "lb"; break;
        case 9: button_name = "rb"; break;
        case 10: button_name = "start"; break;
        case 11: button_name = "back"; break;
    }

    return script_bridge->dispatchGamepadButtonEvent(node_id, gamepad_id, button, pressed, button_name);
}

bool EngineView::Impl::clickFocusedElement() {
    if (!focus_manager) return false;
    auto focused = focus_manager->getFocusedElement();
    if (!focused) return false;

    if (layout_engine) {
        const auto* layout = layout_engine->getLayout(focused);
        if (layout) {
            int32_t cx = static_cast<int32_t>(layout->x + layout->width * 0.5f);
            int32_t cy = static_cast<int32_t>(layout->y + layout->height * 0.5f);
            sendMouseMove(cx, cy);
            sendMouseButton(1, true);
            sendMouseButton(1, false);
            return true;
        }
    }
    return false;
}

bool EngineView::Impl::handleGamepadCancel() {
    if (script_bridge && script_engine) {
        ensureScriptBridgeInitialized();
        DOMNodePtr target;
        if (focus_manager) {
            target = focus_manager->getFocusedElement();
        }
        if (!target && dom_manager) {
            target = dom_manager->getRoot();
        }
        if (target) {
            uint64_t node_id = ensureNodeIdForScript(target);
            if (node_id && script_bridge->dispatchGamepadCancelEvent(node_id)) {
                return true;
            }
        }
    }

    if (!top_layer.empty()) {
        auto dialog = top_layer.back();
        auto* state = dom::getDialogState(dialog);
        if (state && state->isOpen()) {
            state->close("");
            dialog->removeAttribute("open");
            dialog->markStyleDirty();
            dialog->markLayoutDirty();
            auto it = std::find(top_layer.begin(), top_layer.end(), dialog);
            if (it != top_layer.end()) {
                top_layer.erase(it);
            }
            dialog_scan_needed_ = true;
            DOMNodePtr next_modal = top_layer.empty() ? nullptr : top_layer.back();
            if (focus_manager) {
                focus_manager->setModalDialogRoot(next_modal);
            }
            if (auto* doc_ctx = dom_manager ? dom_manager->getDocumentContext() : nullptr) {
                doc_ctx->setModalDialogRoot(next_modal);
            }
            invalidate(InvalidationKind::Layout, nullptr, "dialog");
            return true;
        }
    }
    return false;
}

void EngineView::Impl::dispatchCompositionEvent(const DOMNodePtr& node,
                                                const char* type, const char* data) {
    if (!script_bridge || !script_engine) return;
    ensureScriptBridgeInitialized();
    uint64_t nid = ensureNodeIdForScript(node);
    if (!nid) return;
    script_bridge->dispatchCompositionEvent(nid, type, data);
}

void EngineView::Impl::dispatchInputEventForNode(const DOMNodePtr& node,
                                                 const char* input_type, const char* data) {
    if (!script_bridge || !script_engine) return;
    ensureScriptBridgeInitialized();
    uint64_t nid = ensureNodeIdForScript(node);
    if (!nid) return;
    script_bridge->dispatchInputEvent(nid, input_type, data);
}

bool EngineView::Impl::dispatchBeforeInputForNode(const DOMNodePtr& node,
                                                  const char* input_type,
                                                  const char* data) {
    if (!script_bridge || !script_engine) return false;
    ensureScriptBridgeInitialized();
    uint64_t nid = ensureNodeIdForScript(node);
    if (!nid) return false;
    if (!script_bridge->hasEventListeners(nid, "beforeinput")) return false;
    return script_bridge->dispatchBeforeInputEvent(nid, input_type, data);
}

void EngineView::Impl::beginComposition(const DOMNodePtr& focused,
                                        dom::InputElementState* state,
                                        const char* text) {
    state->startComposition(text);
    focused->setAttribute("value", state->getValue());
    invalidate(InvalidationKind::Paint, nullptr, "input_text");

    dispatchCompositionEvent(focused, "compositionstart", "");
    dispatchCompositionEvent(focused, "compositionupdate", text);
    dispatchInputEventForNode(focused, "insertCompositionText", text);
}

void EngineView::Impl::continueComposition(const DOMNodePtr& focused,
                                           dom::InputElementState* state,
                                           const char* text) {
    state->updateComposition(text);
    focused->setAttribute("value", state->getValue());
    invalidate(InvalidationKind::Paint, nullptr, "input_text");

    dispatchCompositionEvent(focused, "compositionupdate", text);
    dispatchInputEventForNode(focused, "insertCompositionText", text);
}

void EngineView::Impl::finishComposition(const DOMNodePtr& focused,
                                         dom::InputElementState* state) {
    std::string final_data = state->getCompositionText();
    state->endComposition();
    focused->setAttribute("value", state->getValue());
    invalidate(InvalidationKind::Paint, nullptr, "input_text");

    dispatchCompositionEvent(focused, "compositionend", final_data.c_str());
}

} // namespace dong
