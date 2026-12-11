#include "event_system.hpp"
#include <algorithm>

namespace dong::dom {

EventDispatcher::EventDispatcher() = default;

EventDispatcher::~EventDispatcher() = default;

uint64_t EventDispatcher::addEventListener(DOMNodePtr target, EventType type, const EventListener& listener) {
    if (!target) return 0;

    uint64_t id = next_listener_id++;
    uintptr_t key = reinterpret_cast<uintptr_t>(target.get());
    auto& target_listeners = listeners[key];
    target_listeners[static_cast<int>(type)].push_back({id, listener});
    
    return id;
}

uint64_t EventDispatcher::addEventListener(DOMNodePtr target, const std::string& type_name, const EventListener& listener) {
    auto it = event_type_map.find(type_name);
    if (it != event_type_map.end()) {
        return addEventListener(target, it->second, listener);
    }
    return 0;
}

void EventDispatcher::removeEventListener(DOMNodePtr target, EventType type, uint64_t listener_id) {
    if (!target) return;

    uintptr_t key = reinterpret_cast<uintptr_t>(target.get());
    auto target_it = listeners.find(key);
    if (target_it == listeners.end()) return;

    auto& type_listeners = target_it->second;
    auto it = type_listeners.find(static_cast<int>(type));
    if (it == type_listeners.end()) return;

    auto& entries = it->second;
    entries.erase(
        std::remove_if(entries.begin(), entries.end(),
            [listener_id](const ListenerEntry& entry) { return entry.id == listener_id; }),
        entries.end()
    );
    if (entries.empty()) {
        type_listeners.erase(it);
    }
    if (type_listeners.empty()) {
        listeners.erase(target_it);
    }
}

void EventDispatcher::removeEventListener(DOMNodePtr target, const std::string& type_name, uint64_t listener_id) {
    auto it = event_type_map.find(type_name);
    if (it != event_type_map.end()) {
        removeEventListener(target, it->second, listener_id);
    }
}

void EventDispatcher::removeAllListenersForNode(const DOMNode* node) {
    if (!node) return;
    listeners.erase(reinterpret_cast<uintptr_t>(node));
}

const char* EventDispatcher::eventTypeToString(EventType type) {
    switch (type) {
        case EventType::CLICK: return "click";
        case EventType::DOUBLE_CLICK: return "dblclick";

        case EventType::MOUSE_MOVE: return "mousemove";
        case EventType::MOUSE_DOWN: return "mousedown";
        case EventType::MOUSE_UP: return "mouseup";
        case EventType::MOUSE_ENTER: return "mouseenter";
        case EventType::MOUSE_LEAVE: return "mouseleave";
        case EventType::CONTEXT_MENU: return "contextmenu";

        case EventType::POINTER_DOWN: return "pointerdown";
        case EventType::POINTER_UP: return "pointerup";
        case EventType::POINTER_MOVE: return "pointermove";
        case EventType::POINTER_ENTER: return "pointerenter";
        case EventType::POINTER_LEAVE: return "pointerleave";
        case EventType::POINTER_OVER: return "pointerover";
        case EventType::POINTER_OUT: return "pointerout";
        case EventType::POINTER_CANCEL: return "pointercancel";

        case EventType::KEY_DOWN: return "keydown";
        case EventType::KEY_UP: return "keyup";
        case EventType::KEY_PRESS: return "keypress";

        case EventType::FOCUS: return "focus";
        case EventType::BLUR: return "blur";

        case EventType::CHANGE: return "change";
        case EventType::BEFORE_INPUT: return "beforeinput";
        case EventType::INPUT: return "input";
        case EventType::SUBMIT: return "submit";

        case EventType::COPY: return "copy";
        case EventType::CUT: return "cut";
        case EventType::PASTE: return "paste";

        case EventType::SCROLL: return "scroll";
        case EventType::RESIZE: return "resize";
        case EventType::WHEEL: return "wheel";
        case EventType::DOM_CONTENT_LOADED: return "DOMContentLoaded";

        case EventType::TOGGLE: return "toggle";
        case EventType::CLOSE: return "close";
        case EventType::CANCEL: return "cancel";

        case EventType::DRAG_START: return "dragstart";
        case EventType::DRAG: return "drag";
        case EventType::DRAG_ENTER: return "dragenter";
        case EventType::DRAG_LEAVE: return "dragleave";
        case EventType::DRAG_OVER: return "dragover";
        case EventType::DROP: return "drop";
        case EventType::DRAG_END: return "dragend";

        case EventType::ANIMATION_START: return "animationstart";
        case EventType::ANIMATION_END: return "animationend";
        case EventType::ANIMATION_ITERATION: return "animationiteration";
        case EventType::TRANSITION_END: return "transitionend";

        case EventType::CUSTOM:
        default:
            return "custom";
    }
}

EventType EventDispatcher::stringToEventType(std::string_view type_name) {
    static const std::unordered_map<std::string_view, EventType> kTypeMap = {
        {"click", EventType::CLICK},
        {"dblclick", EventType::DOUBLE_CLICK},

        {"mousemove", EventType::MOUSE_MOVE},
        {"mousedown", EventType::MOUSE_DOWN},
        {"mouseup", EventType::MOUSE_UP},
        {"mouseenter", EventType::MOUSE_ENTER},
        {"mouseleave", EventType::MOUSE_LEAVE},
        {"contextmenu", EventType::CONTEXT_MENU},

        {"pointerdown", EventType::POINTER_DOWN},
        {"pointerup", EventType::POINTER_UP},
        {"pointermove", EventType::POINTER_MOVE},
        {"pointerenter", EventType::POINTER_ENTER},
        {"pointerleave", EventType::POINTER_LEAVE},
        {"pointerover", EventType::POINTER_OVER},
        {"pointerout", EventType::POINTER_OUT},
        {"pointercancel", EventType::POINTER_CANCEL},

        {"keydown", EventType::KEY_DOWN},
        {"keyup", EventType::KEY_UP},
        {"keypress", EventType::KEY_PRESS},

        {"focus", EventType::FOCUS},
        {"blur", EventType::BLUR},
        {"change", EventType::CHANGE},
        {"beforeinput", EventType::BEFORE_INPUT},
        {"input", EventType::INPUT},
        {"submit", EventType::SUBMIT},

        {"copy", EventType::COPY},
        {"cut", EventType::CUT},
        {"paste", EventType::PASTE},

        {"scroll", EventType::SCROLL},
        {"resize", EventType::RESIZE},
        {"wheel", EventType::WHEEL},
        {"DOMContentLoaded", EventType::DOM_CONTENT_LOADED},

        {"toggle", EventType::TOGGLE},
        {"close", EventType::CLOSE},
        {"cancel", EventType::CANCEL},

        {"dragstart", EventType::DRAG_START},
        {"drag", EventType::DRAG},
        {"dragenter", EventType::DRAG_ENTER},
        {"dragleave", EventType::DRAG_LEAVE},
        {"dragover", EventType::DRAG_OVER},
        {"drop", EventType::DROP},
        {"dragend", EventType::DRAG_END},

        {"animationstart", EventType::ANIMATION_START},
        {"animationend", EventType::ANIMATION_END},
        {"animationiteration", EventType::ANIMATION_ITERATION},
        {"transitionend", EventType::TRANSITION_END},
    };
    auto it = kTypeMap.find(type_name);
    return it != kTypeMap.end() ? it->second : EventType::CUSTOM;
}

bool EventDispatcher::eventTypeBubbles(EventType type) {
    switch (type) {
        // Non-bubbling events per W3C DOM / UI Events / Pointer Events / HTML specs
        case EventType::FOCUS:
        case EventType::BLUR:
        case EventType::MOUSE_ENTER:
        case EventType::MOUSE_LEAVE:
        case EventType::POINTER_ENTER:
        case EventType::POINTER_LEAVE:
        case EventType::SCROLL:
        case EventType::RESIZE:
        case EventType::TOGGLE:
        case EventType::CLOSE:
        case EventType::CANCEL:
            return false;
        default:
            return true;
    }
}

void EventDispatcher::dispatch(Event& event) {
    if (!event.target) return;

    // Inert elements do not receive user-interaction events
    if (event.target->isInert()) {
        // Allow lifecycle & animation/transition events through
        switch (event.type) {
            case EventType::SCROLL:
            case EventType::RESIZE:
            case EventType::DOM_CONTENT_LOADED:
            case EventType::ANIMATION_START:
            case EventType::ANIMATION_END:
            case EventType::ANIMATION_ITERATION:
            case EventType::TRANSITION_END:
                break;
            default:
                return;
        }
    }

    const bool should_bubble =
        event.bubbles && (event.type == EventType::CUSTOM || eventTypeBubbles(event.type));
    const int type_key = static_cast<int>(event.type);

    // Helper: check if listener_id is still registered (handles mid-dispatch removals cleanly)
    auto isListenerActive = [&](uintptr_t node_key, uint64_t id) -> bool {
        auto nit = listeners.find(node_key);
        if (nit == listeners.end()) return false;
        auto tit = nit->second.find(type_key);
        if (tit == nit->second.end()) return false;
        for (const auto& e : tit->second) {
            if (e.id == id) return true;
        }
        return false;
    };

    // Dispatch at target, and bubble up ancestors only if the event bubbles
    DOMNodePtr current = event.target;

    while (current && !event.stopped && !event.stopped_immediate) {
        event.current_target = current;

        uintptr_t key = reinterpret_cast<uintptr_t>(current.get());
        std::vector<ListenerEntry> snapshot;
        if (auto it = listeners.find(key); it != listeners.end()) {
            if (auto type_it = it->second.find(type_key); type_it != it->second.end()) {
                // Snapshot listener vector so add/remove inside callbacks never invalidates iterators
                snapshot = type_it->second;
            }
        }

        for (const auto& entry : snapshot) {
            if (event.stopped_immediate) {
                break;
            }
            if (!isListenerActive(key, entry.id)) {
                continue;
            }
            entry.callback(event);
        }

        if (!should_bubble || event.stopped || event.stopped_immediate) {
            break;
        }

        current = current->getParent();
    }
}

void EventDispatcher::dispatch(const Event& orig_event) {
    Event copy = orig_event;
    dispatch(copy);
}

Event EventDispatcher::createEvent(EventType type) {
    Event event;
    event.type = type;
    event.bubbles = eventTypeBubbles(type);
    event.type_name = eventTypeToString(type);
    return event;
}

Event EventDispatcher::createMouseEvent(EventType type, int32_t x, int32_t y, int32_t button) {
    Event event = createEvent(type);
    event.mouse_x = x;
    event.mouse_y = y;
    event.mouse_button = button;
    return event;
}

Event EventDispatcher::createKeyEvent(EventType type, uint32_t key_code) {
    Event event = createEvent(type);
    event.key_code = key_code;
    return event;
}

Event EventDispatcher::createPointerEvent(EventType type, int32_t x, int32_t y, 
                                          int32_t pointer_id, PointerType pointer_type,
                                          int32_t button, float pressure) {
    Event event = createEvent(type);
    event.mouse_x = x;
    event.mouse_y = y;
    event.mouse_button = button;
    event.pointer_id = pointer_id;
    event.pointer_type = pointer_type;
    event.pressure = pressure;
    event.is_primary = (pointer_id == 0);
    return event;
}

} // namespace dong::dom
