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
        // Allow lifecycle events (scroll, resize, DOMContentLoaded) through
        switch (event.type) {
            case EventType::SCROLL:
            case EventType::RESIZE:
            case EventType::DOM_CONTENT_LOADED:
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
    
    // Map type to name
    switch (type) {
        case EventType::CLICK: event.type_name = "click"; break;
        case EventType::DOUBLE_CLICK: event.type_name = "dblclick"; break;

        case EventType::MOUSE_MOVE: event.type_name = "mousemove"; break;
        case EventType::MOUSE_DOWN: event.type_name = "mousedown"; break;
        case EventType::MOUSE_UP: event.type_name = "mouseup"; break;
        case EventType::MOUSE_ENTER: event.type_name = "mouseenter"; break;
        case EventType::MOUSE_LEAVE: event.type_name = "mouseleave"; break;

        case EventType::POINTER_DOWN: event.type_name = "pointerdown"; break;
        case EventType::POINTER_UP: event.type_name = "pointerup"; break;
        case EventType::POINTER_MOVE: event.type_name = "pointermove"; break;
        case EventType::POINTER_ENTER: event.type_name = "pointerenter"; break;
        case EventType::POINTER_LEAVE: event.type_name = "pointerleave"; break;
        case EventType::POINTER_OVER: event.type_name = "pointerover"; break;
        case EventType::POINTER_OUT: event.type_name = "pointerout"; break;
        case EventType::POINTER_CANCEL: event.type_name = "pointercancel"; break;

        case EventType::KEY_DOWN: event.type_name = "keydown"; break;
        case EventType::KEY_UP: event.type_name = "keyup"; break;
        case EventType::KEY_PRESS: event.type_name = "keypress"; break;

        case EventType::FOCUS: event.type_name = "focus"; break;
        case EventType::BLUR: event.type_name = "blur"; break;

        case EventType::CHANGE: event.type_name = "change"; break;
        case EventType::BEFORE_INPUT: event.type_name = "beforeinput"; break;
        case EventType::INPUT: event.type_name = "input"; break;
        case EventType::SUBMIT: event.type_name = "submit"; break;

        case EventType::COPY: event.type_name = "copy"; break;
        case EventType::CUT: event.type_name = "cut"; break;
        case EventType::PASTE: event.type_name = "paste"; break;

        case EventType::SCROLL: event.type_name = "scroll"; break;
        case EventType::RESIZE: event.type_name = "resize"; break;
        case EventType::WHEEL: event.type_name = "wheel"; break;
        case EventType::DOM_CONTENT_LOADED: event.type_name = "DOMContentLoaded"; break;

        case EventType::TOGGLE: event.type_name = "toggle"; break;
        case EventType::CLOSE: event.type_name = "close"; break;
        case EventType::CANCEL: event.type_name = "cancel"; break;
        case EventType::DRAG_START: event.type_name = "dragstart"; break;
        case EventType::DRAG: event.type_name = "drag"; break;
        case EventType::DRAG_ENTER: event.type_name = "dragenter"; break;
        case EventType::DRAG_LEAVE: event.type_name = "dragleave"; break;
        case EventType::DRAG_OVER: event.type_name = "dragover"; break;
        case EventType::DROP: event.type_name = "drop"; break;
        case EventType::DRAG_END: event.type_name = "dragend"; break;

        case EventType::CUSTOM: event.type_name = "custom"; break;
    }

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
