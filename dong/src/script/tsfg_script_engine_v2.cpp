#include "tsfg_script_engine_v2.hpp"

#include "../core/log.h"
#include "../render/font_face_registry.hpp"
#include "../render/font_resolver_v2.hpp"
#include "../render/text_layout_core_v2.hpp"
#include "dong_platform.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

namespace dong::script {

namespace {

std::atomic<size_t> g_default_heap_bytes{16u * 1024u * 1024u};
std::atomic<size_t> g_default_arena_bytes{1024u * 1024u};

void tsfgLogBridge(TsfgEngineHandle /*eng*/,
                   int32_t level,
                   const uint8_t* msg_utf8,
                   uint32_t byte_len,
                   void* /*user_data*/) {
    if (!msg_utf8 || byte_len == 0u) return;
    std::string msg(reinterpret_cast<const char*>(msg_utf8), byte_len);
    if (level >= 3) {
        DONG_LOG_ERROR("[tsfg] %s", msg.c_str());
    } else if (level == 2) {
        DONG_LOG_WARN("[tsfg] %s", msg.c_str());
    } else {
        DONG_LOG_INFO("[tsfg] %s", msg.c_str());
    }
}

bool envFlagTrue(const char* name) noexcept {
    const char* v = std::getenv(name);
    if (!v || !v[0]) return false;
    return !(v[0] == '0' && v[1] == '\0');
}

// Minimal reader strictly for the zero-GC ScratchByteWriter DirectDraw stream (CMD_OVERLAY_*).
struct ScratchReader {
    const uint8_t* ptr = nullptr;
    size_t len = 0;
    size_t pos = 0;

    bool has(size_t n) const noexcept { return n <= (len - pos); }

    bool readU8(uint8_t& out) noexcept {
        if (!has(1u)) return false;
        out = ptr[pos++];
        return true;
    }

    bool readU16(uint16_t& out) noexcept {
        if (!has(2u)) return false;
        out = static_cast<uint16_t>(ptr[pos]) |
              (static_cast<uint16_t>(ptr[pos + 1u]) << 8u);
        pos += 2u;
        return true;
    }

    bool readU32(uint32_t& out) noexcept {
        if (!has(4u)) return false;
        out = static_cast<uint32_t>(ptr[pos]) |
              (static_cast<uint32_t>(ptr[pos + 1u]) << 8u) |
              (static_cast<uint32_t>(ptr[pos + 2u]) << 16u) |
              (static_cast<uint32_t>(ptr[pos + 3u]) << 24u);
        pos += 4u;
        return true;
    }

    bool readF32(float& out) noexcept {
        uint32_t bits = 0;
        if (!readU32(bits)) return false;
        std::memcpy(&out, &bits, sizeof(float));
        return true;
    }

    bool readStr(size_t n, std::string_view& out) noexcept {
        if (!has(n)) return false;
        out = std::string_view(reinterpret_cast<const char*>(ptr + pos), n);
        pos += n;
        return true;
    }
};

std::string_view uiEventKindToName(DongUiEventKind kind) noexcept {
    switch (kind) {
        /* Mouse / click */
        case DONG_EVT_CLICK:                 return "click";
        case DONG_EVT_DOUBLE_CLICK:          return "dblclick";
        case DONG_EVT_MOUSE_MOVE:            return "mousemove";
        case DONG_EVT_MOUSE_DOWN:            return "mousedown";
        case DONG_EVT_MOUSE_UP:              return "mouseup";
        case DONG_EVT_MOUSE_ENTER:           return "mouseenter";
        case DONG_EVT_MOUSE_LEAVE:           return "mouseleave";
        case DONG_EVT_WHEEL:                 return "wheel";

        /* Unified pointer */
        case DONG_EVT_POINTER_DOWN:          return "pointerdown";
        case DONG_EVT_POINTER_UP:            return "pointerup";
        case DONG_EVT_POINTER_MOVE:          return "pointermove";
        case DONG_EVT_POINTER_ENTER:         return "pointerenter";
        case DONG_EVT_POINTER_LEAVE:         return "pointerleave";
        case DONG_EVT_POINTER_OVER:          return "pointerover";
        case DONG_EVT_POINTER_OUT:           return "pointerout";
        case DONG_EVT_POINTER_CANCEL:        return "pointercancel";

        /* Keyboard / text input */
        case DONG_EVT_KEY_DOWN:              return "keydown";
        case DONG_EVT_KEY_UP:                return "keyup";
        case DONG_EVT_KEY_PRESS:             return "keypress";
        case DONG_EVT_TEXT_INPUT:            return "textinput";

        /* Focus / form */
        case DONG_EVT_FOCUS:                 return "focus";
        case DONG_EVT_BLUR:                  return "blur";
        case DONG_EVT_CHANGE:                return "change";
        case DONG_EVT_INPUT:                 return "input";
        case DONG_EVT_BEFORE_INPUT:          return "beforeinput";
        case DONG_EVT_SUBMIT:                return "submit";

        /* Clipboard */
        case DONG_EVT_COPY:                  return "copy";
        case DONG_EVT_CUT:                   return "cut";
        case DONG_EVT_PASTE:                 return "paste";

        /* Layout / lifecycle / dialog */
        case DONG_EVT_SCROLL:                return "scroll";
        case DONG_EVT_RESIZE:                return "resize";
        case DONG_EVT_DOM_CONTENT_LOADED:    return "DOMContentLoaded";
        case DONG_EVT_TOGGLE:                return "toggle";
        case DONG_EVT_CLOSE:                 return "close";
        case DONG_EVT_CANCEL:                return "cancel";

        /* Drag & drop */
        case DONG_EVT_DRAG_START:            return "dragstart";
        case DONG_EVT_DRAG:                  return "drag";
        case DONG_EVT_DRAG_ENTER:            return "dragenter";
        case DONG_EVT_DRAG_LEAVE:            return "dragleave";
        case DONG_EVT_DRAG_OVER:             return "dragover";
        case DONG_EVT_DROP:                  return "drop";
        case DONG_EVT_DRAG_END:              return "dragend";

        /* Gamepad */
        case DONG_EVT_GAMEPAD_BUTTON:        return "gamepadbutton";

        /* Media (all 11) */
        case DONG_EVT_MEDIA_LOADED_METADATA: return "loadedmetadata";
        case DONG_EVT_MEDIA_LOADED_DATA:     return "loadeddata";
        case DONG_EVT_MEDIA_CAN_PLAY:        return "canplay";
        case DONG_EVT_MEDIA_PLAY:            return "play";
        case DONG_EVT_MEDIA_PLAYING:         return "playing";
        case DONG_EVT_MEDIA_PAUSE:           return "pause";
        case DONG_EVT_MEDIA_TIME_UPDATE:     return "timeupdate";
        case DONG_EVT_MEDIA_SEEKING:         return "seeking";
        case DONG_EVT_MEDIA_SEEKED:          return "seeked";
        case DONG_EVT_MEDIA_ENDED:           return "ended";
        case DONG_EVT_MEDIA_ERROR:           return "error";

        /* CSS Animation / Transition (all 5) */
        case DONG_EVT_ANIMATION_START:       return "animationstart";
        case DONG_EVT_ANIMATION_ITERATION:   return "animationiteration";
        case DONG_EVT_ANIMATION_END:         return "animationend";
        case DONG_EVT_TRANSITION_RUN:        return "transitionrun";
        case DONG_EVT_TRANSITION_END:        return "transitionend";

        case DONG_EVT_CUSTOM:                return "custom";
        default:                             return {};
    }
}

DongUiEventKind nameToUiEventKind(std::string_view name) noexcept {
    /* Mouse / click */
    if (name == "click") return DONG_EVT_CLICK;
    if (name == "dblclick") return DONG_EVT_DOUBLE_CLICK;
    if (name == "mousemove") return DONG_EVT_MOUSE_MOVE;
    if (name == "mousedown") return DONG_EVT_MOUSE_DOWN;
    if (name == "mouseup") return DONG_EVT_MOUSE_UP;
    if (name == "mouseenter") return DONG_EVT_MOUSE_ENTER;
    if (name == "mouseleave") return DONG_EVT_MOUSE_LEAVE;
    if (name == "wheel") return DONG_EVT_WHEEL;

    /* Unified pointer (+ mouseover/mouseout DOM aliases) */
    if (name == "pointerdown") return DONG_EVT_POINTER_DOWN;
    if (name == "pointerup") return DONG_EVT_POINTER_UP;
    if (name == "pointermove") return DONG_EVT_POINTER_MOVE;
    if (name == "pointerenter") return DONG_EVT_POINTER_ENTER;
    if (name == "pointerleave") return DONG_EVT_POINTER_LEAVE;
    if (name == "pointerover" || name == "mouseover") return DONG_EVT_POINTER_OVER;
    if (name == "pointerout" || name == "mouseout") return DONG_EVT_POINTER_OUT;
    if (name == "pointercancel") return DONG_EVT_POINTER_CANCEL;

    /* Keyboard / text input */
    if (name == "keydown") return DONG_EVT_KEY_DOWN;
    if (name == "keyup") return DONG_EVT_KEY_UP;
    if (name == "keypress") return DONG_EVT_KEY_PRESS;
    if (name == "textinput") return DONG_EVT_TEXT_INPUT;

    /* Focus / form */
    if (name == "focus") return DONG_EVT_FOCUS;
    if (name == "blur") return DONG_EVT_BLUR;
    if (name == "change") return DONG_EVT_CHANGE;
    if (name == "input") return DONG_EVT_INPUT;
    if (name == "beforeinput") return DONG_EVT_BEFORE_INPUT;
    if (name == "submit") return DONG_EVT_SUBMIT;

    /* Clipboard */
    if (name == "copy") return DONG_EVT_COPY;
    if (name == "cut") return DONG_EVT_CUT;
    if (name == "paste") return DONG_EVT_PASTE;

    /* Layout / lifecycle / dialog */
    if (name == "scroll") return DONG_EVT_SCROLL;
    if (name == "resize") return DONG_EVT_RESIZE;
    if (name == "DOMContentLoaded") return DONG_EVT_DOM_CONTENT_LOADED;
    if (name == "toggle") return DONG_EVT_TOGGLE;
    if (name == "close") return DONG_EVT_CLOSE;
    if (name == "cancel") return DONG_EVT_CANCEL;

    /* Drag & drop */
    if (name == "dragstart") return DONG_EVT_DRAG_START;
    if (name == "drag") return DONG_EVT_DRAG;
    if (name == "dragenter") return DONG_EVT_DRAG_ENTER;
    if (name == "dragleave") return DONG_EVT_DRAG_LEAVE;
    if (name == "dragover") return DONG_EVT_DRAG_OVER;
    if (name == "drop") return DONG_EVT_DROP;
    if (name == "dragend") return DONG_EVT_DRAG_END;

    /* Gamepad */
    if (name == "gamepadbutton") return DONG_EVT_GAMEPAD_BUTTON;

    /* Media */
    if (name == "loadedmetadata") return DONG_EVT_MEDIA_LOADED_METADATA;
    if (name == "loadeddata") return DONG_EVT_MEDIA_LOADED_DATA;
    if (name == "canplay") return DONG_EVT_MEDIA_CAN_PLAY;
    if (name == "play") return DONG_EVT_MEDIA_PLAY;
    if (name == "playing") return DONG_EVT_MEDIA_PLAYING;
    if (name == "pause") return DONG_EVT_MEDIA_PAUSE;
    if (name == "timeupdate") return DONG_EVT_MEDIA_TIME_UPDATE;
    if (name == "seeking") return DONG_EVT_MEDIA_SEEKING;
    if (name == "seeked") return DONG_EVT_MEDIA_SEEKED;
    if (name == "ended") return DONG_EVT_MEDIA_ENDED;
    if (name == "error") return DONG_EVT_MEDIA_ERROR;

    /* Animation / transition */
    if (name == "animationstart") return DONG_EVT_ANIMATION_START;
    if (name == "animationiteration") return DONG_EVT_ANIMATION_ITERATION;
    if (name == "animationend") return DONG_EVT_ANIMATION_END;
    if (name == "transitionrun") return DONG_EVT_TRANSITION_RUN;
    if (name == "transitionend") return DONG_EVT_TRANSITION_END;

    if (name == "custom") return DONG_EVT_CUSTOM;
    return DONG_EVT_NONE;
}

std::string keyCodeToKeyName(uint32_t kc, bool shift, bool caps) {
    if (kc >= DONG_KEY_A && kc <= DONG_KEY_Z) {
        const bool upper = shift ^ caps;
        return std::string(1, static_cast<char>((upper ? 'A' : 'a') + (kc - DONG_KEY_A)));
    }
    if (kc >= DONG_KEY_1 && kc <= DONG_KEY_9) {
        static constexpr char kShiftDigits[] = "!@#$%^&*(";
        if (shift) return std::string(1, kShiftDigits[kc - DONG_KEY_1]);
        return std::string(1, static_cast<char>('1' + (kc - DONG_KEY_1)));
    }
    switch (kc) {
        case DONG_KEY_0:           return shift ? ")" : "0";
        case DONG_KEY_ENTER:       return "Enter";
        case DONG_KEY_ESCAPE:      return "Escape";
        case DONG_KEY_BACKSPACE:   return "Backspace";
        case DONG_KEY_TAB:         return "Tab";
        case DONG_KEY_SPACE:       return " ";
        case DONG_KEY_MINUS:       return shift ? "_" : "-";
        case DONG_KEY_EQUAL:       return shift ? "+" : "=";
        case DONG_KEY_LBRACKET:    return shift ? "{" : "[";
        case DONG_KEY_RBRACKET:    return shift ? "}" : "]";
        case DONG_KEY_BACKSLASH:   return shift ? "|" : "\\";
        case DONG_KEY_SEMICOLON:   return shift ? ":" : ";";
        case DONG_KEY_APOSTROPHE:  return shift ? "\"" : "'";
        case DONG_KEY_GRAVE:       return shift ? "~" : "`";
        case DONG_KEY_COMMA:       return shift ? "<" : ",";
        case DONG_KEY_PERIOD:      return shift ? ">" : ".";
        case DONG_KEY_SLASH:       return shift ? "?" : "/";
        case DONG_KEY_CAPS_LOCK:   return "CapsLock";
        case DONG_KEY_F1:          return "F1";
        case DONG_KEY_F2:          return "F2";
        case DONG_KEY_F3:          return "F3";
        case DONG_KEY_F4:          return "F4";
        case DONG_KEY_F5:          return "F5";
        case DONG_KEY_F6:          return "F6";
        case DONG_KEY_F7:          return "F7";
        case DONG_KEY_F8:          return "F8";
        case DONG_KEY_F9:          return "F9";
        case DONG_KEY_F10:         return "F10";
        case DONG_KEY_F11:         return "F11";
        case DONG_KEY_F12:         return "F12";
        case DONG_KEY_INSERT:      return "Insert";
        case DONG_KEY_HOME:        return "Home";
        case DONG_KEY_PAGE_UP:     return "PageUp";
        case DONG_KEY_DELETE:      return "Delete";
        case DONG_KEY_END:         return "End";
        case DONG_KEY_PAGE_DOWN:   return "PageDown";
        case DONG_KEY_RIGHT:       return "ArrowRight";
        case DONG_KEY_LEFT:        return "ArrowLeft";
        case DONG_KEY_DOWN:        return "ArrowDown";
        case DONG_KEY_UP:          return "ArrowUp";
        case DONG_KEY_LEFT_CTRL:
        case DONG_KEY_RIGHT_CTRL:  return "Control";
        case DONG_KEY_LEFT_SHIFT:
        case DONG_KEY_RIGHT_SHIFT: return "Shift";
        case DONG_KEY_LEFT_ALT:
        case DONG_KEY_RIGHT_ALT:   return "Alt";
        case DONG_KEY_LEFT_META:
        case DONG_KEY_RIGHT_META:  return "Meta";
        default:                   return {};
    }
}

std::string keyCodeToCodeName(uint32_t kc) {
    if (kc >= DONG_KEY_A && kc <= DONG_KEY_Z) {
        std::string out = "Key";
        out.push_back(static_cast<char>('A' + (kc - DONG_KEY_A)));
        return out;
    }
    if (kc >= DONG_KEY_1 && kc <= DONG_KEY_9) {
        std::string out = "Digit";
        out.push_back(static_cast<char>('1' + (kc - DONG_KEY_1)));
        return out;
    }
    switch (kc) {
        case DONG_KEY_0:           return "Digit0";
        case DONG_KEY_ENTER:       return "Enter";
        case DONG_KEY_ESCAPE:      return "Escape";
        case DONG_KEY_BACKSPACE:   return "Backspace";
        case DONG_KEY_TAB:         return "Tab";
        case DONG_KEY_SPACE:       return "Space";
        case DONG_KEY_MINUS:       return "Minus";
        case DONG_KEY_EQUAL:       return "Equal";
        case DONG_KEY_LBRACKET:    return "BracketLeft";
        case DONG_KEY_RBRACKET:    return "BracketRight";
        case DONG_KEY_BACKSLASH:   return "Backslash";
        case DONG_KEY_SEMICOLON:   return "Semicolon";
        case DONG_KEY_APOSTROPHE:  return "Quote";
        case DONG_KEY_GRAVE:       return "Backquote";
        case DONG_KEY_COMMA:       return "Comma";
        case DONG_KEY_PERIOD:      return "Period";
        case DONG_KEY_SLASH:       return "Slash";
        case DONG_KEY_CAPS_LOCK:   return "CapsLock";
        case DONG_KEY_F1:          return "F1";
        case DONG_KEY_F2:          return "F2";
        case DONG_KEY_F3:          return "F3";
        case DONG_KEY_F4:          return "F4";
        case DONG_KEY_F5:          return "F5";
        case DONG_KEY_F6:          return "F6";
        case DONG_KEY_F7:          return "F7";
        case DONG_KEY_F8:          return "F8";
        case DONG_KEY_F9:          return "F9";
        case DONG_KEY_F10:         return "F10";
        case DONG_KEY_F11:         return "F11";
        case DONG_KEY_F12:         return "F12";
        case DONG_KEY_INSERT:      return "Insert";
        case DONG_KEY_HOME:        return "Home";
        case DONG_KEY_PAGE_UP:     return "PageUp";
        case DONG_KEY_DELETE:      return "Delete";
        case DONG_KEY_END:         return "End";
        case DONG_KEY_PAGE_DOWN:   return "PageDown";
        case DONG_KEY_RIGHT:       return "ArrowRight";
        case DONG_KEY_LEFT:        return "ArrowLeft";
        case DONG_KEY_DOWN:        return "ArrowDown";
        case DONG_KEY_UP:          return "ArrowUp";
        case DONG_KEY_LEFT_CTRL:   return "ControlLeft";
        case DONG_KEY_LEFT_SHIFT:  return "ShiftLeft";
        case DONG_KEY_LEFT_ALT:    return "AltLeft";
        case DONG_KEY_LEFT_META:   return "MetaLeft";
        case DONG_KEY_RIGHT_CTRL:  return "ControlRight";
        case DONG_KEY_RIGHT_SHIFT: return "ShiftRight";
        case DONG_KEY_RIGHT_ALT:   return "AltRight";
        case DONG_KEY_RIGHT_META:  return "MetaRight";
        default:                   return {};
    }
}

std::string encodeUtf8Codepoint(uint32_t cp) {
    std::string out;
    if (cp == 0u || cp > 0x10FFFFu) return out;
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6u)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12u)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18u)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12u) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
    return out;
}

uint32_t decodeUtf8At(std::string_view s, size_t& pos) noexcept {
    if (pos >= s.size()) return 0u;
    const uint8_t b0 = static_cast<uint8_t>(s[pos]);
    if (b0 < 0x80u) {
        ++pos;
        return b0;
    }
    if ((b0 & 0xE0u) == 0xC0u && pos + 1u < s.size()) {
        const uint32_t cp = ((static_cast<uint32_t>(b0 & 0x1Fu)) << 6u) |
                            static_cast<uint32_t>(static_cast<uint8_t>(s[pos + 1u]) & 0x3Fu);
        pos += 2u;
        return cp;
    }
    if ((b0 & 0xF0u) == 0xE0u && pos + 2u < s.size()) {
        const uint32_t cp = ((static_cast<uint32_t>(b0 & 0x0Fu)) << 12u) |
                            ((static_cast<uint32_t>(static_cast<uint8_t>(s[pos + 1u]) & 0x3Fu)) << 6u) |
                            static_cast<uint32_t>(static_cast<uint8_t>(s[pos + 2u]) & 0x3Fu);
        pos += 3u;
        return cp;
    }
    if ((b0 & 0xF8u) == 0xF0u && pos + 3u < s.size()) {
        const uint32_t cp = ((static_cast<uint32_t>(b0 & 0x07u)) << 18u) |
                            ((static_cast<uint32_t>(static_cast<uint8_t>(s[pos + 1u]) & 0x3Fu)) << 12u) |
                            ((static_cast<uint32_t>(static_cast<uint8_t>(s[pos + 2u]) & 0x3Fu)) << 6u) |
                            static_cast<uint32_t>(static_cast<uint8_t>(s[pos + 3u]) & 0x3Fu);
        pos += 4u;
        return cp;
    }
    ++pos;
    return 0xFFFDu;
}

uint32_t premultiplyPackedRgba8(uint32_t rgba) noexcept {
    const uint32_t r = (rgba >> 24u) & 0xFFu;
    const uint32_t g = (rgba >> 16u) & 0xFFu;
    const uint32_t b = (rgba >> 8u) & 0xFFu;
    const uint32_t a = rgba & 0xFFu;
    const uint32_t pr = (r * a + 127u) / 255u;
    const uint32_t pg = (g * a + 127u) / 255u;
    const uint32_t pb = (b * a + 127u) / 255u;
    return (pr << 24u) | (pg << 16u) | (pb << 8u) | a;
}

bool endsWithIgnoreCase(std::string_view s, std::string_view suffix) noexcept {
    if (s.size() < suffix.size()) return false;
    const size_t off = s.size() - suffix.size();
    for (size_t i = 0; i < suffix.size(); ++i) {
        char a = s[off + i];
        char b = suffix[i];
        if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

std::string stripPathBase(std::string_view p) {
    const size_t slash = p.find_last_of("/\\");
    const std::string_view name = (slash == std::string_view::npos) ? p : p.substr(slash + 1u);
    const size_t dot = name.find_last_of('.');
    return std::string((dot == std::string_view::npos) ? name : name.substr(0u, dot));
}

bool eqCI(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        char ca = a[i];
        char cb = b[i];
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
        if (ca != cb) return false;
    }
    return true;
}

std::string camelToKebab(std::string_view key) {
    std::string out;
    out.reserve(key.size() + 4u);
    for (char c : key) {
        if (c >= 'A' && c <= 'Z') {
            if (!out.empty()) out.push_back('-');
            out.push_back(static_cast<char>(c - 'A' + 'a'));
        } else {
            out.push_back(c);
        }
    }
    return out;
}

std::string formatFloatPx(float v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.3gpx", static_cast<double>(v));
    return buf;
}

std::string formatFloatUnit(float v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.3g", static_cast<double>(v));
    return buf;
}

std::string formatColorCss(dom::StyleColor c) {
    char buf[64];
    if (c.a() == 255u) {
        std::snprintf(buf, sizeof(buf), "rgb(%u, %u, %u)", c.r(), c.g(), c.b());
    } else {
        std::snprintf(buf, sizeof(buf), "rgba(%u, %u, %u, %.3g)",
                      c.r(), c.g(), c.b(), static_cast<double>(c.a()) / 255.0);
    }
    return buf;
}

std::string formatCompactLen(dom::CompactLength l) {
    char buf[32];
    switch (l.unit()) {
        case dom::LengthUnit::Auto:       return "auto";
        case dom::LengthUnit::None:       return "none";
        case dom::LengthUnit::Px:         std::snprintf(buf, sizeof(buf), "%.3gpx", static_cast<double>(l.value())); return buf;
        case dom::LengthUnit::Percent:    std::snprintf(buf, sizeof(buf), "%.3g%%", static_cast<double>(l.value())); return buf;
        case dom::LengthUnit::Em:         std::snprintf(buf, sizeof(buf), "%.3gem", static_cast<double>(l.value())); return buf;
        case dom::LengthUnit::Rem:        std::snprintf(buf, sizeof(buf), "%.3grem", static_cast<double>(l.value())); return buf;
        case dom::LengthUnit::Vw:         std::snprintf(buf, sizeof(buf), "%.3gvw", static_cast<double>(l.value())); return buf;
        case dom::LengthUnit::Vh:         std::snprintf(buf, sizeof(buf), "%.3gvh", static_cast<double>(l.value())); return buf;
        case dom::LengthUnit::Vmin:       std::snprintf(buf, sizeof(buf), "%.3gvmin", static_cast<double>(l.value())); return buf;
        case dom::LengthUnit::Vmax:       std::snprintf(buf, sizeof(buf), "%.3gvmax", static_cast<double>(l.value())); return buf;
        case dom::LengthUnit::Unitless:   std::snprintf(buf, sizeof(buf), "%.3g", static_cast<double>(l.value())); return buf;
        case dom::LengthUnit::Fr:         std::snprintf(buf, sizeof(buf), "%.3gfr", static_cast<double>(l.value())); return buf;
        case dom::LengthUnit::MinContent: return "min-content";
        case dom::LengthUnit::MaxContent: return "max-content";
        case dom::LengthUnit::FitContent: return "fit-content";
        default:                          return "auto";
    }
}

const char* borderStyleName(uint8_t s) noexcept {
    switch (s) {
        case DONG_BORDER_STYLE_NONE:   return "none";
        case DONG_BORDER_STYLE_HIDDEN: return "hidden";
        case DONG_BORDER_STYLE_SOLID:  return "solid";
        case DONG_BORDER_STYLE_DASHED: return "dashed";
        case DONG_BORDER_STYLE_DOTTED: return "dotted";
        case DONG_BORDER_STYLE_DOUBLE: return "double";
        case DONG_BORDER_STYLE_GROOVE: return "groove";
        case DONG_BORDER_STYLE_RIDGE:  return "ridge";
        case DONG_BORDER_STYLE_INSET:  return "inset";
        case DONG_BORDER_STYLE_OUTSET: return "outset";
        default:                       return "none";
    }
}

const char* overflowName(uint8_t o) noexcept {
    switch (o) {
        case DONG_OVERFLOW_HIDDEN: return "hidden";
        case DONG_OVERFLOW_SCROLL: return "scroll";
        case DONG_OVERFLOW_AUTO:   return "auto";
        case DONG_OVERFLOW_CLIP:   return "clip";
        default:                   return "visible";
    }
}

const char* displayName(uint8_t d) noexcept {
    switch (d) {
        case DONG_DISPLAY_INLINE:             return "inline";
        case DONG_DISPLAY_INLINE_BLOCK:       return "inline-block";
        case DONG_DISPLAY_FLEX:               return "flex";
        case DONG_DISPLAY_INLINE_FLEX:        return "inline-flex";
        case DONG_DISPLAY_NONE:               return "none";
        case DONG_DISPLAY_FLOW_ROOT:          return "flow-root";
        case DONG_DISPLAY_CONTENTS:           return "contents";
        case DONG_DISPLAY_TABLE:              return "table";
        case DONG_DISPLAY_INLINE_TABLE:       return "inline-table";
        case DONG_DISPLAY_TABLE_CAPTION:      return "table-caption";
        case DONG_DISPLAY_TABLE_ROW:          return "table-row";
        case DONG_DISPLAY_TABLE_CELL:         return "table-cell";
        case DONG_DISPLAY_TABLE_ROW_GROUP:    return "table-row-group";
        case DONG_DISPLAY_TABLE_HEADER_GROUP: return "table-header-group";
        case DONG_DISPLAY_TABLE_FOOTER_GROUP: return "table-footer-group";
        case DONG_DISPLAY_TABLE_COLUMN_GROUP: return "table-column-group";
        case DONG_DISPLAY_TABLE_COLUMN:       return "table-column";
        case DONG_DISPLAY_LIST_ITEM:          return "list-item";
        case DONG_DISPLAY_GRID:               return "grid";
        case DONG_DISPLAY_INLINE_GRID:        return "inline-grid";
        default:                              return "block";
    }
}

const char* cursorName(uint8_t c) noexcept {
    switch (c) {
        case DONG_CURSOR_DEFAULT:     return "default";
        case DONG_CURSOR_POINTER:     return "pointer";
        case DONG_CURSOR_TEXT:        return "text";
        case DONG_CURSOR_MOVE:        return "move";
        case DONG_CURSOR_NOT_ALLOWED: return "not-allowed";
        case DONG_CURSOR_CROSSHAIR:   return "crosshair";
        case DONG_CURSOR_WAIT:        return "wait";
        case DONG_CURSOR_HELP:        return "help";
        case DONG_CURSOR_E_RESIZE:    return "e-resize";
        case DONG_CURSOR_W_RESIZE:    return "w-resize";
        case DONG_CURSOR_N_RESIZE:    return "n-resize";
        case DONG_CURSOR_S_RESIZE:    return "s-resize";
        case DONG_CURSOR_GRAB:        return "grab";
        case DONG_CURSOR_GRABBING:    return "grabbing";
        default:                      return "auto";
    }
}

const char* fontWeightName(uint8_t w) noexcept {
    switch (w) {
        case DONG_FONT_WEIGHT_100:     return "100";
        case DONG_FONT_WEIGHT_200:     return "200";
        case DONG_FONT_WEIGHT_300:
        case DONG_FONT_WEIGHT_LIGHTER: return "300";
        case DONG_FONT_WEIGHT_500:     return "500";
        case DONG_FONT_WEIGHT_600:     return "600";
        case DONG_FONT_WEIGHT_700:
        case DONG_FONT_WEIGHT_BOLD:
        case DONG_FONT_WEIGHT_BOLDER:  return "700";
        case DONG_FONT_WEIGHT_800:     return "800";
        case DONG_FONT_WEIGHT_900:     return "900";
        default:                       return "400";
    }
}

const char* blendModeName(uint8_t b) noexcept {
    switch (b) {
        case DONG_BLEND_MULTIPLY:    return "multiply";
        case DONG_BLEND_SCREEN:      return "screen";
        case DONG_BLEND_OVERLAY:     return "overlay";
        case DONG_BLEND_DARKEN:      return "darken";
        case DONG_BLEND_LIGHTEN:     return "lighten";
        case DONG_BLEND_COLOR_DODGE: return "color-dodge";
        case DONG_BLEND_COLOR_BURN:  return "color-burn";
        case DONG_BLEND_HARD_LIGHT:  return "hard-light";
        case DONG_BLEND_SOFT_LIGHT:  return "soft-light";
        case DONG_BLEND_DIFFERENCE:  return "difference";
        case DONG_BLEND_EXCLUSION:   return "exclusion";
        default:                     return "normal";
    }
}

std::string formatComputedStyleValue(DongView* v,
                                     DongNodeHandle h,
                                     const dom::ComputedStyleCore& st,
                                     std::string_view raw_key) {
    const std::string key = camelToKebab(raw_key);
    const auto& rare = st.rare();
    const auto& atoms = v->impl.atoms();

    auto borderColorForSide = [&](int side) -> dom::StyleColor {
        if ((rare.has_border_side_color & (1u << side)) != 0u) {
            return rare.border_side_color[side];
        }
        return st.border_color;
    };

    if (key == "display") return displayName(st.display);
    if (key == "position") {
        switch (st.position) {
            case DONG_POSITION_RELATIVE: return "relative";
            case DONG_POSITION_ABSOLUTE: return "absolute";
            case DONG_POSITION_FIXED:    return "fixed";
            case DONG_POSITION_STICKY:   return "sticky";
            default:                     return "static";
        }
    }
    if (key == "box-sizing") return st.box_sizing == DONG_BOX_SIZING_BORDER_BOX ? "border-box" : "content-box";
    if (key == "visibility") {
        if (st.visibility == DONG_VISIBILITY_HIDDEN) return "hidden";
        if (st.visibility == DONG_VISIBILITY_COLLAPSE) return "collapse";
        return "visible";
    }
    if (key == "pointer-events") return st.pointer_events == DONG_POINTER_EVENTS_NONE ? "none" : "auto";
    if (key == "cursor") return cursorName(st.cursor);
    if (key == "user-select") {
        switch (st.user_select) {
            case DONG_USER_SELECT_NONE: return "none";
            case DONG_USER_SELECT_TEXT: return "text";
            case DONG_USER_SELECT_ALL:  return "all";
            default:                    return "auto";
        }
    }
    if (key == "direction") return st.direction == DONG_DIRECTION_RTL ? "rtl" : "ltr";
    if (key == "overflow") return overflowName(st.overflow_x);
    if (key == "overflow-x") return overflowName(st.overflow_x);
    if (key == "overflow-y") return overflowName(st.overflow_y);
    if (key == "opacity") return formatFloatUnit(static_cast<float>(st.opacity) / 255.0f);
    if (key == "z-index") {
        return st.z_index == dom::ComputedStyleCore::kZIndexAuto ? "auto" : std::to_string(st.z_index);
    }

    if (key == "color") return formatColorCss(st.color);
    if (key == "background-color") return formatColorCss(st.background_color);
    if (key == "border-color") return formatColorCss(borderColorForSide(0));
    if (key == "border-top-color") return formatColorCss(borderColorForSide(0));
    if (key == "border-right-color") return formatColorCss(borderColorForSide(1));
    if (key == "border-bottom-color") return formatColorCss(borderColorForSide(2));
    if (key == "border-left-color") return formatColorCss(borderColorForSide(3));

    auto formatRadius = [&](int corner) -> std::string {
        if (st.isBorderRadiusPercent(corner)) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.3g%%", static_cast<double>(st.borderRadiusPercent(corner)));
            return buf;
        }
        return formatFloatPx(st.borderRadiusPx(corner));
    };
    if (key == "border-radius" || key == "border-top-left-radius") return formatRadius(0);
    if (key == "border-top-right-radius") return formatRadius(1);
    if (key == "border-bottom-right-radius") return formatRadius(2);
    if (key == "border-bottom-left-radius") return formatRadius(3);

    if (key == "border-width" || key == "border-top-width") return formatFloatPx(st.borderWidthPx(0));
    if (key == "border-right-width") return formatFloatPx(st.borderWidthPx(1));
    if (key == "border-bottom-width") return formatFloatPx(st.borderWidthPx(2));
    if (key == "border-left-width") return formatFloatPx(st.borderWidthPx(3));
    if (key == "border-style" || key == "border-top-style") return borderStyleName(st.borderStyle(0));
    if (key == "border-right-style") return borderStyleName(st.borderStyle(1));
    if (key == "border-bottom-style") return borderStyleName(st.borderStyle(2));
    if (key == "border-left-style") return borderStyleName(st.borderStyle(3));

    if (key == "width" || key == "height") {
        if (v->impl.isLayoutDirty()) (void)v->impl.computeLayout();
        if (const auto* box = v->impl.absBoxFor(h)) {
            return formatFloatPx(key == "width" ? box->w : box->h);
        }
        return formatCompactLen(key == "width" ? st.width : st.height);
    }
    if (key == "min-width") return formatCompactLen(rare.min_width);
    if (key == "max-width") return formatCompactLen(rare.max_width);
    if (key == "min-height") return formatCompactLen(rare.min_height);
    if (key == "max-height") return formatCompactLen(rare.max_height);

    if (key == "margin-top") return formatCompactLen(st.margin[0]);
    if (key == "margin-right") return formatCompactLen(st.margin[1]);
    if (key == "margin-bottom") return formatCompactLen(st.margin[2]);
    if (key == "margin-left") return formatCompactLen(st.margin[3]);
    if (key == "padding-top") return formatCompactLen(st.padding[0]);
    if (key == "padding-right") return formatCompactLen(st.padding[1]);
    if (key == "padding-bottom") return formatCompactLen(st.padding[2]);
    if (key == "padding-left") return formatCompactLen(st.padding[3]);
    if (key == "top") return formatCompactLen(rare.inset[0]);
    if (key == "right") return formatCompactLen(rare.inset[1]);
    if (key == "bottom") return formatCompactLen(rare.inset[2]);
    if (key == "left") return formatCompactLen(rare.inset[3]);

    if (key == "flex-direction") {
        switch (st.flex_direction) {
            case DONG_FLEX_DIR_ROW_REVERSE:    return "row-reverse";
            case DONG_FLEX_DIR_COLUMN:         return "column";
            case DONG_FLEX_DIR_COLUMN_REVERSE: return "column-reverse";
            default:                           return "row";
        }
    }
    if (key == "flex-wrap") {
        switch (st.flex_wrap) {
            case DONG_FLEX_WRAP_WRAP:         return "wrap";
            case DONG_FLEX_WRAP_WRAP_REVERSE: return "wrap-reverse";
            default:                          return "nowrap";
        }
    }
    if (key == "justify-content") {
        switch (st.justify_content) {
            case DONG_JUSTIFY_FLEX_END:      return "flex-end";
            case DONG_JUSTIFY_CENTER:        return "center";
            case DONG_JUSTIFY_SPACE_BETWEEN: return "space-between";
            case DONG_JUSTIFY_SPACE_AROUND:  return "space-around";
            case DONG_JUSTIFY_SPACE_EVENLY:  return "space-evenly";
            case DONG_JUSTIFY_START:         return "start";
            case DONG_JUSTIFY_END:           return "end";
            default:                         return "flex-start";
        }
    }
    if (key == "align-items") {
        switch (st.align_items) {
            case DONG_ALIGN_ITEMS_NORMAL:     return "normal";
            case DONG_ALIGN_ITEMS_FLEX_START: return "flex-start";
            case DONG_ALIGN_ITEMS_FLEX_END:   return "flex-end";
            case DONG_ALIGN_ITEMS_CENTER:     return "center";
            case DONG_ALIGN_ITEMS_BASELINE:   return "baseline";
            case DONG_ALIGN_ITEMS_START:      return "start";
            case DONG_ALIGN_ITEMS_END:        return "end";
            default:                          return "stretch";
        }
    }
    if (key == "align-content") {
        switch (st.align_content) {
            case DONG_ALIGN_CONTENT_NORMAL:        return "normal";
            case DONG_ALIGN_CONTENT_FLEX_START:    return "flex-start";
            case DONG_ALIGN_CONTENT_FLEX_END:      return "flex-end";
            case DONG_ALIGN_CONTENT_CENTER:        return "center";
            case DONG_ALIGN_CONTENT_SPACE_BETWEEN: return "space-between";
            case DONG_ALIGN_CONTENT_SPACE_AROUND:  return "space-around";
            case DONG_ALIGN_CONTENT_START:         return "start";
            case DONG_ALIGN_CONTENT_END:           return "end";
            default:                               return "stretch";
        }
    }
    if (key == "align-self") {
        switch (st.align_self) {
            case DONG_ALIGN_SELF_STRETCH:    return "stretch";
            case DONG_ALIGN_SELF_FLEX_START: return "flex-start";
            case DONG_ALIGN_SELF_FLEX_END:   return "flex-end";
            case DONG_ALIGN_SELF_CENTER:     return "center";
            case DONG_ALIGN_SELF_BASELINE:   return "baseline";
            case DONG_ALIGN_SELF_START:      return "start";
            case DONG_ALIGN_SELF_END:        return "end";
            default:                         return "auto";
        }
    }
    if (key == "flex-grow") return formatFloatUnit(st.flex_grow);
    if (key == "flex-shrink") return formatFloatUnit(st.flex_shrink);
    if (key == "flex-basis") return formatCompactLen(st.flex_basis);
    if (key == "row-gap" || key == "gap") return formatCompactLen(st.row_gap);
    if (key == "column-gap") return formatCompactLen(st.column_gap);
    if (key == "order") return std::to_string(rare.order);
    if (key == "aspect-ratio") return rare.aspect_ratio > 0.0f ? formatFloatUnit(rare.aspect_ratio) : "auto";

    if (key == "font-family") {
        if (st.font_family_atom != DONG_ATOM_INVALID) {
            return std::string(atoms.resolve(st.font_family_atom));
        }
        return "sans-serif";
    }
    if (key == "font-size") return formatFloatPx(st.font_size);
    if (key == "font-weight") return fontWeightName(st.font_weight);
    if (key == "font-style") {
        if (st.font_style == DONG_FONT_STYLE_ITALIC) return "italic";
        if (st.font_style == DONG_FONT_STYLE_OBLIQUE) return "oblique";
        return "normal";
    }
    if (key == "line-height") {
        if ((st.flags & dom::kStyleFlagHasLineHeight) == 0u) return "normal";
        return formatCompactLen(st.line_height);
    }
    if (key == "text-align") {
        switch (st.text_align) {
            case DONG_TEXT_ALIGN_RIGHT:   return "right";
            case DONG_TEXT_ALIGN_CENTER:  return "center";
            case DONG_TEXT_ALIGN_JUSTIFY: return "justify";
            case DONG_TEXT_ALIGN_START:   return "start";
            case DONG_TEXT_ALIGN_END:     return "end";
            default:                      return "left";
        }
    }
    if (key == "white-space") {
        switch (st.white_space) {
            case DONG_WHITE_SPACE_NOWRAP:       return "nowrap";
            case DONG_WHITE_SPACE_PRE:          return "pre";
            case DONG_WHITE_SPACE_PRE_WRAP:     return "pre-wrap";
            case DONG_WHITE_SPACE_PRE_LINE:     return "pre-line";
            case DONG_WHITE_SPACE_BREAK_SPACES: return "break-spaces";
            default:                            return "normal";
        }
    }
    if (key == "text-decoration" || key == "text-decoration-line") {
        if (st.text_decoration == DONG_TEXT_DECO_NONE) return "none";
        std::string out;
        if (st.text_decoration & DONG_TEXT_DECO_UNDERLINE) out += "underline";
        if (st.text_decoration & DONG_TEXT_DECO_OVERLINE) {
            if (!out.empty()) out.push_back(' ');
            out += "overline";
        }
        if (st.text_decoration & DONG_TEXT_DECO_LINE_THROUGH) {
            if (!out.empty()) out.push_back(' ');
            out += "line-through";
        }
        return out;
    }
    if (key == "text-overflow") return st.text_overflow == DONG_TEXT_OVERFLOW_ELLIPSIS ? "ellipsis" : "clip";
    if (key == "word-break") {
        switch (st.word_break) {
            case DONG_WORD_BREAK_BREAK_ALL:  return "break-all";
            case DONG_WORD_BREAK_KEEP_ALL:   return "keep-all";
            case DONG_WORD_BREAK_BREAK_WORD: return "break-word";
            default:                         return "normal";
        }
    }
    if (key == "letter-spacing") return rare.letter_spacing == 0.0f ? "normal" : formatFloatPx(rare.letter_spacing);
    if (key == "word-spacing") return rare.word_spacing == 0.0f ? "normal" : formatFloatPx(rare.word_spacing);
    if (key == "text-indent") return formatFloatPx(rare.text_indent);
    if (key == "text-transform") {
        switch (rare.text_transform) {
            case DONG_TEXT_TRANSFORM_UPPERCASE:  return "uppercase";
            case DONG_TEXT_TRANSFORM_LOWERCASE:  return "lowercase";
            case DONG_TEXT_TRANSFORM_CAPITALIZE: return "capitalize";
            default:                             return "none";
        }
    }
    if (key == "overflow-wrap" || key == "word-wrap") {
        switch (rare.overflow_wrap) {
            case DONG_OVERFLOW_WRAP_BREAK_WORD: return "break-word";
            case DONG_OVERFLOW_WRAP_ANYWHERE:   return "anywhere";
            default:                            return "normal";
        }
    }
    if (key == "vertical-align") {
        switch (rare.vertical_align) {
            case DONG_VERTICAL_ALIGN_TOP:         return "top";
            case DONG_VERTICAL_ALIGN_BOTTOM:      return "bottom";
            case DONG_VERTICAL_ALIGN_MIDDLE:      return "middle";
            case DONG_VERTICAL_ALIGN_SUB:         return "sub";
            case DONG_VERTICAL_ALIGN_SUPER:       return "super";
            case DONG_VERTICAL_ALIGN_TEXT_TOP:    return "text-top";
            case DONG_VERTICAL_ALIGN_TEXT_BOTTOM: return "text-bottom";
            default:                              return "baseline";
        }
    }

    if (key == "outline-width") return formatFloatPx(rare.outline_width);
    if (key == "outline-offset") return formatFloatPx(rare.outline_offset);
    if (key == "outline-color") return formatColorCss(rare.outline_color);
    if (key == "outline-style") return borderStyleName(rare.outline_style);
    if (key == "mix-blend-mode") return blendModeName(rare.mix_blend_mode);
    if (key == "list-style-type") {
        switch (rare.list_style_type) {
            case DONG_LIST_STYLE_DISC:        return "disc";
            case DONG_LIST_STYLE_CIRCLE:      return "circle";
            case DONG_LIST_STYLE_SQUARE:      return "square";
            case DONG_LIST_STYLE_DECIMAL:     return "decimal";
            case DONG_LIST_STYLE_LOWER_ALPHA: return "lower-alpha";
            case DONG_LIST_STYLE_UPPER_ALPHA: return "upper-alpha";
            case DONG_LIST_STYLE_LOWER_ROMAN: return "lower-roman";
            case DONG_LIST_STYLE_UPPER_ROMAN: return "upper-roman";
            default:                          return "none";
        }
    }
    if (key == "list-style-position") {
        return rare.list_style_position == DONG_LIST_STYLE_INSIDE ? "inside" : "outside";
    }
    if (key == "transform") {
        if (rare.transform_tx == 0.0f && rare.transform_ty == 0.0f &&
            rare.transform_sx == 1.0f && rare.transform_sy == 1.0f &&
            rare.transform_rotate == 0.0f && rare.transform_skew_x == 0.0f &&
            rare.transform_skew_y == 0.0f) {
            return "none";
        }
        char buf[160];
        std::snprintf(buf, sizeof(buf),
                      "translate(%.3g%s, %.3g%s) rotate(%.3gdeg) scale(%.3g, %.3g)",
                      static_cast<double>(rare.transform_tx), rare.transform_tx_pct ? "%" : "px",
                      static_cast<double>(rare.transform_ty), rare.transform_ty_pct ? "%" : "px",
                      static_cast<double>(rare.transform_rotate),
                      static_cast<double>(rare.transform_sx),
                      static_cast<double>(rare.transform_sy));
        return buf;
    }
    if (key == "transform-origin") {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.3g%s %.3g%s",
                      static_cast<double>(rare.transform_origin_x), rare.transform_origin_x_pct ? "%" : "px",
                      static_cast<double>(rare.transform_origin_y), rare.transform_origin_y_pct ? "%" : "px");
        return buf;
    }
    return {};
}

std::string formatInlineDeclValue(const dom::CSSDeclaration& d, std::string_view arena) {
    switch (d.value_kind) {
        case dom::DeclValueKind::RawString:
            if (d.raw_offset + d.v.raw_len <= arena.size()) {
                return std::string(arena.substr(d.raw_offset, d.v.raw_len));
            }
            return {};
        case dom::DeclValueKind::Length: {
            dom::CompactLength l{};
            l.bits = d.v.compact_len;
            return formatCompactLen(l);
        }
        case dom::DeclValueKind::ColorRgba8:
            return formatColorCss(dom::StyleColor{d.v.rgba8});
        case dom::DeclValueKind::Float:
            return formatFloatUnit(d.v.f32);
        case dom::DeclValueKind::Int:
            return std::to_string(d.v.i32);
        case dom::DeclValueKind::GlobalKeyword:
            if (d.v.enum_val == 0u) return "initial";
            if (d.v.enum_val == 1u) return "inherit";
            if (d.v.enum_val == 3u) return "revert";
            return "unset";
        default:
            return {};
    }
}

} // namespace

// ============================================================================
// Lazy Headless HarfBuzz Text Measurement State (zero Vulkan dependency)
// ============================================================================

struct TsfgScriptEngineV2::TextMeasureState {
    render::FontFaceRegistry registry;
    render::FontResolverV2 resolver;
    bool initialized = false;
    std::vector<std::shared_ptr<const render::FontFaceEntry>> faces; // 1-based FontHandle
    std::unordered_map<std::string, render::FontHandle> key_to_handle;
    std::unordered_map<std::string, uint8_t> loaded_font_faces;
    std::unordered_map<const DongView*, uint64_t> view_ff_epochs;
    render::FontHandle default_font = render::kInvalidFontHandle;
    render::FontHandle cjk_fallback = render::kInvalidFontHandle;
    render::FontHandle emoji_fallback = render::kInvalidFontHandle;
    render::FontHandle sym_fallback = render::kInvalidFontHandle;

    TextMeasureState() : resolver(registry) {}

    render::FontHandle registerFace(const std::string& path, uint32_t face_index) {
        if (path.empty()) return render::kInvalidFontHandle;
        std::string key = path;
        key.push_back('#');
        key.append(std::to_string(face_index));
        if (auto it = key_to_handle.find(key); it != key_to_handle.end()) {
            return it->second;
        }
        auto entry = registry.getOrLoadFace(path, face_index);
        if (!entry) return render::kInvalidFontHandle;
        faces.push_back(std::move(entry));
        const render::FontHandle fh = static_cast<render::FontHandle>(faces.size());
        key_to_handle.emplace(std::move(key), fh);
        return fh;
    }

    const render::FontFaceEntry* resolveFace(render::FontHandle fh) const noexcept {
        if (fh == render::kInvalidFontHandle || fh > faces.size()) return nullptr;
        return faces[static_cast<size_t>(fh - 1u)].get();
    }

    render::FontHandle pickFaceForCodepoint(uint32_t cp, render::FontHandle primary) {
        auto covers = [&](render::FontHandle fh) -> bool {
            const auto* entry = resolveFace(fh);
            if (!entry) return false;
            uint32_t gid = 0u;
            return render::FontFaceRegistry::getNominalGlyph(*entry, cp, gid) && gid != 0u;
        };
        if (covers(primary)) return primary;
        if (covers(default_font)) return default_font;
        if (covers(cjk_fallback)) return cjk_fallback;
        if (covers(sym_fallback)) return sym_fallback;
        if (covers(emoji_fallback)) return emoji_fallback;
        const bool prefer_emoji = (cp >= 0x1F000u && cp <= 0x1FAFFu);
        const render::ResolvedFont rf =
            resolver.findFallbackForCodepoint(cp, prefer_emoji ? "emoji" : "sans-serif", 400, false);
        if (rf.valid()) {
            const render::FontHandle loaded = registerFace(rf.path, rf.face_index);
            if (loaded != render::kInvalidFontHandle && covers(loaded)) return loaded;
        }
        return primary != render::kInvalidFontHandle ? primary : default_font;
    }

    static bool shapeCallback(void* user_data,
                              std::string_view utf8_slice,
                              const render::FontRequestParams& params,
                              std::vector<render::ShapedGlyphV2>& out_glyphs) {
        out_glyphs.clear();
        if (!user_data || utf8_slice.empty()) return true;
        auto* self = static_cast<TextMeasureState*>(user_data);

        render::FontVariationParams vars{};
        vars.weight = static_cast<float>(params.font_weight > 0u ? params.font_weight : 400u);
        vars.width_pct = params.width_pct > 0.0f ? params.width_pct : 100.0f;
        vars.italic = params.italic;
        vars.font_size = params.font_size > 0.0f ? params.font_size : 16.0f;

        std::vector<render::RegistryShapedGlyph> shaped;
        size_t pos = 0u;
        while (pos < utf8_slice.size()) {
            const size_t run_start = pos;
            const uint32_t first_cp = decodeUtf8At(utf8_slice, pos);
            const render::FontHandle run_fh = self->pickFaceForCodepoint(first_cp, params.font_handle);
            while (pos < utf8_slice.size()) {
                const size_t peek = pos;
                const uint32_t cp = decodeUtf8At(utf8_slice, pos);
                if (cp == 0x20u || cp == '\t' || cp == '\n' || cp == '\r') continue;
                if (self->pickFaceForCodepoint(cp, params.font_handle) != run_fh) {
                    pos = peek;
                    break;
                }
            }
            const render::FontFaceEntry* entry = self->resolveFace(run_fh);
            if (!entry) continue;
            const std::string_view run_sv = utf8_slice.substr(run_start, pos - run_start);
            shaped.clear();
            const int8_t dir_ov = params.is_rtl ? -1 : 0;
            if (!render::FontFaceRegistry::shapeUtf8(*entry, run_sv, shaped, nullptr, nullptr, &vars, dir_ov)) {
                continue;
            }
            const auto& m = entry->metrics();
            for (const auto& g : shaped) {
                render::ShapedGlyphV2 sg{};
                sg.glyph_id = g.glyph_id;
                sg.cluster = static_cast<uint32_t>(run_start) + g.cluster;
                sg.x_advance = static_cast<float>(g.x_advance);
                sg.x_offset = static_cast<float>(g.x_offset);
                sg.y_offset = static_cast<float>(g.y_offset);
                sg.font_handle = run_fh;
                sg.units_per_em = m.units_per_em;
                sg.ascender = m.ascender;
                sg.descender = m.descender;
                sg.line_gap = m.line_gap;
                out_glyphs.push_back(sg);
            }
        }
        return true;
    }
};

void TsfgScriptEngineV2::setDefaultHeapQuota(size_t heap_bytes, size_t arena_bytes) noexcept {
    if (heap_bytes > 0u) g_default_heap_bytes.store(heap_bytes, std::memory_order_relaxed);
    if (arena_bytes > 0u) g_default_arena_bytes.store(arena_bytes, std::memory_order_relaxed);
}

bool TsfgScriptEngineV2::initRawEngine() {
    active_redirect_owner_ = nullptr;
    if (engine_) {
        tsfg_engine_destroy(engine_);
        engine_ = nullptr;
    }
    const size_t heap_bytes = g_default_heap_bytes.load(std::memory_order_relaxed);
    const size_t arena_bytes = g_default_arena_bytes.load(std::memory_order_relaxed);
    if (has_allocator_) {
        TsfgAllocatorDesc desc{};
        desc.struct_size = static_cast<uint32_t>(sizeof(TsfgAllocatorDesc));
        desc.user_data = allocator_.user_data;
        desc.alloc = allocator_.alloc;
        desc.realloc = allocator_.realloc;
        desc.free = allocator_.free;
        engine_ = tsfg_engine_create_with_allocator(heap_bytes, arena_bytes, 1u, &desc);
    } else {
        engine_ = tsfg_engine_create(heap_bytes, arena_bytes, 1u);
    }
    if (!engine_) {
        last_error_ = "tsfg_engine_create failed";
        DONG_LOG_ERROR("[tsfg] tsfg_engine_create failed");
        return false;
    }
    tsfg_engine_set_user_data(engine_, this);
    tsfg_engine_set_call_budget(engine_, 500000u, 64u);
    tsfg_engine_set_log_callback(engine_, &tsfgLogBridge, nullptr);
    if (envFlagTrue("DONG_PROFILER")) {
        tsfg_engine_enable_profiling(engine_, 1u);
    }
    if (!gen::DongHostBindings<TsfgScriptEngineV2>::registerAll(engine_)) {
        last_error_ = "failed to register @dong/ui host functions";
        DONG_LOG_ERROR("[tsfg] DongHostBindings::registerAll failed");
    }
    if (has_tpak_pubkey_) {
        (void)tsfg_engine_set_tpak_public_key(engine_, tpak_pubkey_);
    }
    if (has_tpak_base_hash_) {
        (void)tsfg_engine_set_tpak_base_hash(engine_, tpak_base_hash_);
    }
    return true;
}

TsfgScriptEngineV2::TsfgScriptEngineV2(DongScriptEngineV2* public_handle,
                                       DongView* primary_view,
                                       std::string primary_view_name)
    : public_handle_(public_handle) {
    if (!initRawEngine()) {
        return;
    }
    if (primary_view) {
        const std::string name = primary_view_name.empty() ? "main" : primary_view_name;
        uint32_t vid = 0u;
        (void)attachView(primary_view, name, &vid);
    }
}

TsfgScriptEngineV2::~TsfgScriptEngineV2() {
    for (auto& ve : views_) {
        if (ve.view) {
            (void)dong_event_set_callback(ve.view, nullptr, nullptr);
        }
    }
    views_.clear();
    active_redirect_owner_ = nullptr;
    modules_.clear();
    if (engine_) {
        tsfg_engine_destroy(engine_);
        engine_ = nullptr;
    }
}

uint64_t TsfgScriptEngineV2::currentModuleId() const noexcept {
    if (!call_module_stack_.empty()) return call_module_stack_.back();
    if (!modules_.empty() && modules_.back()) return modules_.back()->moduleId();
    return 0u;
}

TsfgModuleSlot* TsfgScriptEngineV2::findModuleById(uint64_t module_id) noexcept {
    if (module_id == 0u) return nullptr;
    for (auto& mod : modules_) {
        if (mod && mod->isLoaded() && mod->moduleId() == module_id) {
            return mod.get();
        }
    }
    return nullptr;
}

void TsfgScriptEngineV2::ensureModuleRedirectBound(TsfgModuleSlot& slot) {
    if (!engine_ || slot.tier() == TsfgModuleTier::AotStatic) return;
    if (!slot.hasRedirectTableData()) return;
    if (active_redirect_owner_ == &slot && slot.hasBoundRedirectTable()) return;
    if (active_redirect_owner_ && active_redirect_owner_ != &slot) {
        active_redirect_owner_->clearRedirectOwnership();
        active_redirect_owner_ = nullptr;
    }
    if (slot.activateRedirectTable(/*force=*/true)) {
        active_redirect_owner_ = &slot;
    }
}

bool TsfgScriptEngineV2::callLifecycleExport(TsfgModuleSlot& slot,
                                             const char* export_name,
                                             const TsfgVal* args,
                                             uint32_t argc,
                                             TsfgVal* out_val,
                                             bool is_top_level) {
    if (!engine_ || !slot.isLoaded() || !export_name || !export_name[0]) return false;
    ensureModuleRedirectBound(slot);
    ScopedActiveModule scope(call_module_stack_, slot.moduleId());
    return slot.callExport(export_name, args, argc, out_val, /*log_missing=*/false, is_top_level);
}

DongScriptTierV2 TsfgScriptEngineV2::getLoadedTier(uint32_t module_index) const noexcept {
    if (module_index >= modules_.size() || !modules_[module_index]) {
        return DONG_SCRIPT_TIER_NONE;
    }
    return modules_[module_index]->publicTier();
}

void TsfgScriptEngineV2::clearLastDiagnostics() noexcept {
    last_trap_code_ = TSFG_TRAP_NONE;
    has_last_trap_info_ = false;
    last_trap_info_ = {};
    last_error_.clear();
}

DongResult TsfgScriptEngineV2::attachView(DongView* view,
                                          std::string_view view_name,
                                          uint32_t* out_view_id) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    for (auto& ve : views_) {
        if (ve.view == view) {
            if (!view_name.empty()) ve.name.assign(view_name.data(), view_name.size());
            if (out_view_id) *out_view_id = ve.id;
            return DONG_RESULT_OK;
        }
    }
    ViewEntry entry{};
    entry.id = next_view_id_++;
    entry.name = view_name.empty() ? ("view" + std::to_string(entry.id)) : std::string(view_name);
    entry.view = view;
    views_.push_back(std::move(entry));
    (void)dong_event_set_callback(view, &TsfgScriptEngineV2::onDongViewUiEvent, this);
    if (out_view_id) *out_view_id = views_.back().id;
    return DONG_RESULT_OK;
}

DongResult TsfgScriptEngineV2::detachView(DongView* view) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    if (text_measure_) {
        text_measure_->view_ff_epochs.erase(view);
    }
    for (size_t i = 0; i < views_.size(); ++i) {
        if (views_[i].view == view) {
            const uint32_t vid = views_[i].id;
            (void)dong_event_set_callback(view, nullptr, nullptr);
            for (const auto& l : listeners_) {
                if (l.view_id == vid && l.core_listener_id != 0u) {
                    const DongNodeHandle h = (l.node_id != 0u)
                                                 ? unpackNodeHandle(l.node_id)
                                                 : view->impl.documentHandle();
                    (void)view->impl.removeEventListener(h, l.core_listener_id);
                }
            }
            views_.erase(views_.begin() + static_cast<std::ptrdiff_t>(i));
            listeners_.erase(
                std::remove_if(listeners_.begin(), listeners_.end(),
                               [vid](const ListenerEntry& e) { return e.view_id == vid; }),
                listeners_.end());
            timers_.erase(
                std::remove_if(timers_.begin(), timers_.end(),
                               [vid](const TimerEntry& t) { return t.view_id == vid; }),
                timers_.end());
            rafs_.erase(
                std::remove_if(rafs_.begin(), rafs_.end(),
                               [vid](const RafEntry& r) { return r.view_id == vid; }),
                rafs_.end());
            for (auto fit = active_fetches_.begin(); fit != active_fetches_.end(); ) {
                if (fit->second.view_id == vid) {
                    fit = active_fetches_.erase(fit);
                } else {
                    ++fit;
                }
            }
            return DONG_RESULT_OK;
        }
    }
    return DONG_RESULT_ERR_NOT_FOUND;
}

uint32_t TsfgScriptEngineV2::findViewId(const DongView* view) const noexcept {
    for (const auto& ve : views_) {
        if (ve.view == view) return ve.id;
    }
    return 0u;
}

TsfgScriptEngineV2::ViewEntry* TsfgScriptEngineV2::resolveView(uint32_t view_id) noexcept {
    if (views_.empty()) return nullptr;
    if (view_id == 0u) return &views_[0];
    for (auto& ve : views_) {
        if (ve.id == view_id) return &ve;
    }
    return nullptr;
}

const TsfgScriptEngineV2::ViewEntry* TsfgScriptEngineV2::resolveView(uint32_t view_id) const noexcept {
    if (views_.empty()) return nullptr;
    if (view_id == 0u) return &views_[0];
    for (const auto& ve : views_) {
        if (ve.id == view_id) return &ve;
    }
    return nullptr;
}

DongView* TsfgScriptEngineV2::resolveDongView(uint32_t view_id) noexcept {
    ViewEntry* ve = resolveView(view_id);
    return ve ? ve->view : nullptr;
}

DongResult TsfgScriptEngineV2::setAllocator(const DongTsfgAllocatorV2* allocator) {
    if (!modules_.empty()) {
        last_error_ = "cannot change tsfg allocator after modules are loaded";
        return DONG_RESULT_ERR_READ_ONLY;
    }
    if (allocator != nullptr) {
        if (!allocator->alloc || !allocator->free) {
            return DONG_RESULT_ERR_INVALID_ARG;
        }
        allocator_ = *allocator;
        has_allocator_ = true;
    } else {
        allocator_ = {};
        has_allocator_ = false;
    }
    return initRawEngine() ? DONG_RESULT_OK : DONG_RESULT_ERR_INTERNAL;
}

void TsfgScriptEngineV2::setHostEventCallback(DongHostEventCallbackV2 cb, void* user_data) noexcept {
    host_event_cb_ = cb;
    host_event_ud_ = user_data;
}

void TsfgScriptEngineV2::setFetchCallback(DongFetchCallbackV2 cb, void* user_data) noexcept {
    fetch_cb_ = cb;
    fetch_ud_ = user_data;
}

DongResult TsfgScriptEngineV2::completeFetch(uint32_t req_id,
                                             int32_t status,
                                             const uint8_t* body_ptr,
                                             size_t body_len,
                                             std::string_view err_utf8) {
    PendingFetchResult res{};
    res.req_id = req_id;
    res.status = status;
    if (body_ptr && body_len > 0u) {
        res.body.assign(reinterpret_cast<const char*>(body_ptr), body_len);
    }
    res.err.assign(err_utf8.data(), err_utf8.size());
    completed_fetches_.push_back(std::move(res));
    return DONG_RESULT_OK;
}

void TsfgScriptEngineV2::recordModuleDiagnostics(const TsfgModuleSlot& slot, bool allow_clear) {
    if (slot.lastTrapCode() != TSFG_TRAP_NONE) {
        last_trap_code_ = slot.lastTrapCode();
        has_last_trap_info_ = slot.hasLastTrapInfo();
        last_trap_info_ = slot.lastTrapInfo();
        last_error_ = slot.lastError();
    } else if (!slot.lastError().empty()) {
        if (last_trap_code_ == TSFG_TRAP_NONE || allow_clear) {
            last_trap_code_ = TSFG_TRAP_NONE;
            has_last_trap_info_ = false;
            last_trap_info_ = {};
            last_error_ = slot.lastError();
        }
    } else if (allow_clear) {
        clearLastDiagnostics();
    }
}

void TsfgScriptEngineV2::initializeLoadedModule(TsfgModuleSlot& slot) {
    const uint32_t def_vid = views_.empty() ? 1u : views_[0].id;
    ensureModuleRedirectBound(slot);
    ScopedActiveModule scope(call_module_stack_, slot.moduleId());

    if (slot.hasExport("__dong_init")) {
        alignas(8) TsfgVal init_args[1] = {tsfg_val_u32(def_vid)};
        (void)slot.callExport("__dong_init", init_args, 1u, nullptr, false, true);
        recordModuleDiagnostics(slot, /*allow_clear=*/false);
    }
    if (slot.hasExport("main")) {
        const bool prev_in_call = in_script_call_;
        in_script_call_ = true;
        (void)slot.callExport("main", nullptr, 0u, nullptr, false, !prev_in_call);
        in_script_call_ = prev_in_call;
        recordModuleDiagnostics(slot, /*allow_clear=*/false);
    }
    if (slot.hasExport("__dong_flush_cmds") && last_trap_code_ == TSFG_TRAP_NONE) {
        (void)slot.callExport("__dong_flush_cmds", nullptr, 0u, nullptr, false, false);
        recordModuleDiagnostics(slot, /*allow_clear=*/false);
    }
}

void TsfgScriptEngineV2::flushAllModuleCmds() {
    if (!engine_) return;
    // Preserve sticky trap diagnostics — do not invoke follow-up flushes while a trap is latched.
    if (last_trap_code_ != TSFG_TRAP_NONE || tsfg_rt_get_trap(engine_) != TSFG_TRAP_NONE) {
        return;
    }
    for (auto& mod : modules_) {
        if (!mod || !mod->isLoaded()) continue;
        if (mod->hasExport("__dong_flush_cmds")) {
            (void)callLifecycleExport(*mod, "__dong_flush_cmds", nullptr, 0u, nullptr, false);
            recordModuleDiagnostics(*mod, /*allow_clear=*/false);
            if (last_trap_code_ != TSFG_TRAP_NONE) break;
        }
    }
}

std::string TsfgScriptEngineV2::resolveScriptPath(const DongView* view, std::string_view rel) const {
    if (rel.empty()) return {};
    if (rel.front() == '/' || rel.front() == '\\' ||
        (rel.size() >= 2u && rel[1] == ':') ||
        rel.find("://") != std::string_view::npos) {
        return std::string(rel);
    }
    if (view) {
        const std::string_view root = view->impl.resourceRoot();
        if (!root.empty()) {
            std::string out(root);
            if (out.back() != '/' && out.back() != '\\') out.push_back('/');
            out.append(rel.data(), rel.size());
            return out;
        }
    }
    return std::string(rel);
}

void TsfgScriptEngineV2::collectScriptTagsRecursive(
    DongView* view,
    DongNodeHandle node,
    std::vector<std::pair<std::string, std::string>>& out_scripts) {
    if (!view) return;
    auto& arena = view->impl.arena();
    if (!arena.isAlive(node)) return;
    if (arena.nodeKind(node) == DONG_NODE_ELEMENT) {
        const dom::ElementData* e = arena.getElement(node);
        if (e && e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Script)) {
            const DongAtomId type_atom = arena.atoms().intern("type");
            const DongAtomId aot_atom = arena.atoms().intern("data-aot");
            std::string_view type_v, src_v, aot_v;
            (void)arena.getAttr(node, type_atom, &type_v);
            (void)arena.getAttr(node, static_cast<DongAtomId>(dom::BuiltinAtom::Src), &src_v);
            (void)arena.getAttr(node, aot_atom, &aot_v);
            const bool is_tsfg = eqCI(type_v, "application/tsfg") ||
                                 eqCI(type_v, "text/tsfg") ||
                                 endsWithIgnoreCase(src_v, ".tbc") ||
                                 !aot_v.empty();
            if (is_tsfg && (!src_v.empty() || !aot_v.empty())) {
                out_scripts.emplace_back(std::string(src_v), std::string(aot_v));
            }
        }
    }
    DongNodeHandle c = arena.firstChild(node);
    while (c.generation != 0u) {
        collectScriptTagsRecursive(view, c, out_scripts);
        c = arena.nextSibling(c);
    }
}

DongResult TsfgScriptEngineV2::loadScriptsFromView(DongView* view) {
    if (!engine_ || !view) return DONG_RESULT_ERR_INVALID_ARG;
    if (findViewId(view) == 0u) {
        uint32_t vid = 0u;
        (void)attachView(view, "main", &vid);
    }
    std::vector<std::pair<std::string, std::string>> scripts;
    collectScriptTagsRecursive(view, view->impl.documentHandle(), scripts);
    if (scripts.empty()) return DONG_RESULT_OK;

    const bool prefer_aot = envFlagTrue("DONG_TSFG_PREFER_AOT");
    DongResult overall = DONG_RESULT_OK;
    for (const auto& [src, aot] : scripts) {
        bool loaded = false;
        if (prefer_aot && !aot.empty()) {
            const std::string aot_path = resolveScriptPath(view, aot);
            if (loadModule(aot_path) == DONG_RESULT_OK) {
                loaded = true;
            }
        }
        if (!loaded && !src.empty()) {
            const std::string src_path = resolveScriptPath(view, src);
            if (loadModule(src_path) == DONG_RESULT_OK) {
                loaded = true;
            }
        }
        if (!loaded && !prefer_aot && !aot.empty()) {
            const std::string aot_path = resolveScriptPath(view, aot);
            if (loadModule(aot_path) == DONG_RESULT_OK) {
                loaded = true;
            }
        }
        if (!loaded) {
            overall = DONG_RESULT_ERR_NOT_FOUND;
        }
    }
    return overall;
}

DongResult TsfgScriptEngineV2::loadModule(const std::string& module_path) {
    if (!engine_ || module_path.empty()) return DONG_RESULT_ERR_INVALID_ARG;
    const std::string mod_name = stripPathBase(module_path);

    if (endsWithIgnoreCase(module_path, ".dll") ||
        endsWithIgnoreCase(module_path, ".so") ||
        endsWithIgnoreCase(module_path, ".dylib")) {
        auto slot = std::make_unique<TsfgModuleSlot>();
        const uint64_t mod_id = next_module_id_++;
        slot->setModuleId(mod_id);
        const bool bind_now = (active_redirect_owner_ == nullptr);
        {
            ScopedActiveModule scope(call_module_stack_, mod_id);
            if (!slot->loadAotLibrary(engine_, mod_name, module_path, bind_now)) {
                recordModuleDiagnostics(*slot, /*allow_clear=*/false);
                return DONG_RESULT_ERR_INTERNAL;
            }
        }
        if (bind_now && slot->hasBoundRedirectTable()) {
            active_redirect_owner_ = slot.get();
        }
        TsfgModuleSlot* raw = slot.get();
        modules_.push_back(std::move(slot));
        initializeLoadedModule(*raw);
        return DONG_RESULT_OK;
    }

    std::vector<uint8_t> bytes;
    if (!readBinaryFile(module_path, bytes) || bytes.empty()) {
        last_error_ = "failed to read tsfg module: " + module_path;
        DONG_LOG_ERROR("[tsfg] %s", last_error_.c_str());
        return DONG_RESULT_ERR_NOT_FOUND;
    }
    return loadBytecode(mod_name, bytes.data(), bytes.size());
}

DongResult TsfgScriptEngineV2::loadBytecode(const std::string& module_name,
                                            const uint8_t* ptr,
                                            size_t len) {
    if (!engine_ || !ptr || len == 0u) return DONG_RESULT_ERR_INVALID_ARG;
    const std::string name = module_name.empty() ? "module" : module_name;
    auto slot = std::make_unique<TsfgModuleSlot>();
    const uint64_t mod_id = next_module_id_++;
    slot->setModuleId(mod_id);
    const bool bind_now = (active_redirect_owner_ == nullptr);
    {
        ScopedActiveModule scope(call_module_stack_, mod_id);
        if (!slot->loadBytecode(engine_, name, ptr, len, /*auto_init=*/true, bind_now)) {
            recordModuleDiagnostics(*slot, /*allow_clear=*/false);
            return DONG_RESULT_ERR_INTERNAL;
        }
    }
    if (bind_now && slot->hasBoundRedirectTable()) {
        active_redirect_owner_ = slot.get();
    }
    TsfgModuleSlot* raw = slot.get();
    modules_.push_back(std::move(slot));
    initializeLoadedModule(*raw);
    return DONG_RESULT_OK;
}

DongResult TsfgScriptEngineV2::loadStaticModule(const std::string& module_slug) {
    if (!engine_ || module_slug.empty()) return DONG_RESULT_ERR_INVALID_ARG;
    size_t count = 0u;
    const DongStaticTsfgModuleEntry* entries = dong_tsfg_get_static_modules(&count);
    if (!entries || count == 0u) {
        last_error_ = "no static tsfg modules linked";
        return DONG_RESULT_ERR_NOT_FOUND;
    }
    for (size_t i = 0; i < count; ++i) {
        if ((entries[i].slug && module_slug == entries[i].slug) ||
            (entries[i].module_name && module_slug == entries[i].module_name)) {
            auto slot = std::make_unique<TsfgModuleSlot>();
            const uint64_t mod_id = next_module_id_++;
            slot->setModuleId(mod_id);
            {
                ScopedActiveModule scope(call_module_stack_, mod_id);
                if (!slot->loadStaticModule(engine_, entries[i])) {
                    recordModuleDiagnostics(*slot, /*allow_clear=*/false);
                    return DONG_RESULT_ERR_INTERNAL;
                }
            }
            TsfgModuleSlot* raw = slot.get();
            modules_.push_back(std::move(slot));
            initializeLoadedModule(*raw);
            return DONG_RESULT_OK;
        }
    }
    last_error_ = "static tsfg module not found: " + module_slug;
    return DONG_RESULT_ERR_NOT_FOUND;
}

DongResult TsfgScriptEngineV2::hotReloadBytecode(const std::string& module_name,
                                                 const uint8_t* ptr,
                                                 size_t len) {
    if (!engine_ || !ptr || len == 0u) return DONG_RESULT_ERR_INVALID_ARG;
    PendingHotReload req{};
    req.module_name = module_name.empty() ? "module" : module_name;
    req.bytes.assign(ptr, ptr + len);
    for (auto& existing : pending_hot_reloads_) {
        if (existing.module_name == req.module_name) {
            existing.bytes = std::move(req.bytes);
            return DONG_RESULT_OK;
        }
    }
    pending_hot_reloads_.push_back(std::move(req));
    return DONG_RESULT_OK;
}

DongResult TsfgScriptEngineV2::commitPendingHotReload(DongTsfgHotReloadStatsV2* out_stats) {
    DongTsfgHotReloadStatsV2 stats{};
    if (!engine_) return DONG_RESULT_ERR_INTERNAL;

    if (tsfg_engine_has_pending_hot_reload(engine_) != 0) {
        TsfgHotReloadCommitStats rt_stats{};
        rt_stats.struct_size = static_cast<uint32_t>(sizeof(TsfgHotReloadCommitStats));
        if (tsfg_engine_commit_pending_hot_reload(engine_, &rt_stats) == TSFG_HOT_RELOAD_OK &&
            rt_stats.committed != 0u) {
            stats.batch_id = rt_stats.batch_id;
            stats.functions_committed += rt_stats.functions_committed;
            stats.committed_modules += rt_stats.modules_committed;
            hot_reload_epoch_ = rt_stats.epoch_after;
        }
    }

    auto pending = std::move(pending_hot_reloads_);
    pending_hot_reloads_.clear();

    struct RemovedCoreListener {
        uint32_t view_id = 0u;
        uint64_t node_id = 0u;
        uint64_t core_listener_id = 0u;
    };
    auto purgeModuleResources = [&](uint64_t purge_mod_id) {
        if (purge_mod_id == 0u) return;
        std::vector<RemovedCoreListener> candidate_core;
        for (const auto& e : listeners_) {
            if (e.module_id == purge_mod_id && e.core_listener_id != 0u) {
                candidate_core.push_back(RemovedCoreListener{e.view_id, e.node_id, e.core_listener_id});
            }
        }
        listeners_.erase(
            std::remove_if(listeners_.begin(), listeners_.end(),
                           [purge_mod_id](const ListenerEntry& e) { return e.module_id == purge_mod_id; }),
            listeners_.end());
        for (const auto& cand : candidate_core) {
            bool still_used = false;
            for (const auto& rem : listeners_) {
                if (rem.view_id == cand.view_id && rem.core_listener_id == cand.core_listener_id) {
                    still_used = true;
                    break;
                }
            }
            if (!still_used) {
                if (ViewEntry* ve = resolveView(cand.view_id); ve && ve->view) {
                    const DongNodeHandle h = (cand.node_id != 0u)
                                                 ? unpackNodeHandle(cand.node_id)
                                                 : ve->view->impl.documentHandle();
                    (void)ve->view->impl.removeEventListener(h, cand.core_listener_id);
                }
            }
        }
        timers_.erase(
            std::remove_if(timers_.begin(), timers_.end(),
                           [purge_mod_id](const TimerEntry& t) { return t.module_id == purge_mod_id; }),
            timers_.end());
        rafs_.erase(
            std::remove_if(rafs_.begin(), rafs_.end(),
                           [purge_mod_id](const RafEntry& r) { return r.module_id == purge_mod_id; }),
            rafs_.end());
        for (auto fit = active_fetches_.begin(); fit != active_fetches_.end(); ) {
            if (fit->second.module_id == purge_mod_id) {
                fit = active_fetches_.erase(fit);
            } else {
                ++fit;
            }
        }
    };

    for (auto& req : pending) {
        size_t replace_idx = modules_.size();
        for (size_t i = 0; i < modules_.size(); ++i) {
            if (modules_[i] && modules_[i]->name() == req.module_name) {
                replace_idx = i;
                break;
            }
        }
        const uint64_t old_mod_id = (replace_idx < modules_.size())
                                        ? modules_[replace_idx]->moduleId()
                                        : 0u;
        auto next_slot = std::make_unique<TsfgModuleSlot>();
        const uint64_t new_mod_id = next_module_id_++;
        next_slot->setModuleId(new_mod_id);
        {
            ScopedActiveModule scope(call_module_stack_, new_mod_id);
            if (!next_slot->loadBytecode(engine_, req.module_name, req.bytes.data(), req.bytes.size(),
                                         /*auto_init=*/true, /*bind_redirect_table=*/false)) {
                recordModuleDiagnostics(*next_slot, /*allow_clear=*/false);
                purgeModuleResources(new_mod_id);
                stats.failed_modules++;
                continue;
            }
        }
        if (replace_idx < modules_.size()) {
            purgeModuleResources(old_mod_id);
            TsfgModuleSlot* old_slot = modules_[replace_idx].get();
            const bool was_owner = (active_redirect_owner_ == old_slot);
            if (was_owner) {
                old_slot->clearRedirectOwnership();
                active_redirect_owner_ = nullptr;
            }
            modules_[replace_idx] = std::move(next_slot);
            if (was_owner || active_redirect_owner_ == nullptr) {
                ensureModuleRedirectBound(*modules_[replace_idx]);
            }
        } else {
            modules_.push_back(std::move(next_slot));
            ensureModuleRedirectBound(*modules_.back());
        }
        auto& active = (replace_idx < modules_.size()) ? *modules_[replace_idx] : *modules_.back();
        initializeLoadedModule(active);
        stats.committed_modules++;
        hot_reload_epoch_++;
    }

    stats.pending_remaining = static_cast<uint32_t>(pending_hot_reloads_.size());
    stats.reload_epoch = hot_reload_epoch_;
    if (out_stats) *out_stats = stats;
    return (stats.failed_modules == 0u) ? DONG_RESULT_OK : DONG_RESULT_ERR_INTERNAL;
}

DongResult TsfgScriptEngineV2::discardPendingHotReload() {
    pending_hot_reloads_.clear();
    if (engine_) {
        (void)tsfg_engine_discard_pending_hot_reload(engine_);
    }
    return DONG_RESULT_OK;
}

DongResult TsfgScriptEngineV2::callExport(const char* export_name,
                                          const DongScriptArgV2* args,
                                          uint32_t argc,
                                          int64_t* out_i64_result) {
    if (!engine_ || !export_name || !export_name[0]) return DONG_RESULT_ERR_INVALID_ARG;
    if (argc > 0u && !args) return DONG_RESULT_ERR_INVALID_ARG;
    TsfgModuleSlot* target = nullptr;
    for (auto it = modules_.rbegin(); it != modules_.rend(); ++it) {
        if (*it && (*it)->isLoaded() && (*it)->hasExport(export_name)) {
            target = it->get();
            break;
        }
    }
    if (!target) {
        last_error_ = std::string("export not found: ") + export_name;
        return DONG_RESULT_ERR_NOT_FOUND;
    }

    const bool prev_in_call = in_script_call_;
    if (!prev_in_call) {
        clearLastDiagnostics();
        tsfg_rt_clear_trap_if_idle(engine_);
    }

    std::vector<TsfgVal> vargs(argc);
    ::tsfg::ScopedShadowFrame sf(engine_, vargs.empty() ? nullptr : vargs.data(), argc);
    for (uint32_t i = 0; i < argc; ++i) {
        const auto& a = args[i];
        switch (a.type) {
            case DONG_SCRIPT_ARG_I32: vargs[i] = tsfg_val_i32(a.value.i32); break;
            case DONG_SCRIPT_ARG_I64: vargs[i] = tsfg_val_i64(a.value.i64); break;
            case DONG_SCRIPT_ARG_U32: vargs[i] = tsfg_val_u32(a.value.u32); break;
            case DONG_SCRIPT_ARG_U64: vargs[i] = tsfg_val_u64(a.value.u64); break;
            case DONG_SCRIPT_ARG_F32: vargs[i] = tsfg_val_f32(a.value.f32); break;
            case DONG_SCRIPT_ARG_F64: vargs[i] = tsfg_val_f64(a.value.f64); break;
            case DONG_SCRIPT_ARG_BOOL: vargs[i] = tsfg_val_bool(a.value.boolean != 0); break;
            case DONG_SCRIPT_ARG_STRING: {
                const char* s = a.value.str ? a.value.str : "";
                void* sobj = tsfg_rt_alloc_string_utf8(
                    engine_, reinterpret_cast<const uint8_t*>(s), static_cast<uint32_t>(std::strlen(s)));
                vargs[i] = tsfg_val_string(sobj);
                break;
            }
            default:
                vargs[i] = tsfg_val_undef();
                break;
        }
    }

    TsfgVal ret = tsfg_val_undef();
    in_script_call_ = true;
    ensureModuleRedirectBound(*target);
    bool ok = false;
    {
        ScopedActiveModule scope(call_module_stack_, target->moduleId());
        ok = target->callExport(export_name, vargs.empty() ? nullptr : vargs.data(), argc,
                                &ret, true, !prev_in_call);
    }
    recordModuleDiagnostics(*target, /*allow_clear=*/!prev_in_call);
    if (ok) {
        flushAllModuleCmds();
        if (out_i64_result) {
            switch (ret.tag) {
                case TSFG_TAG_I32: *out_i64_result = tsfg_val_as_i32(ret); break;
                case TSFG_TAG_U32: *out_i64_result = static_cast<int64_t>(tsfg_val_as_u32(ret)); break;
                case TSFG_TAG_I64: *out_i64_result = tsfg_val_as_i64(ret); break;
                case TSFG_TAG_U64: *out_i64_result = static_cast<int64_t>(tsfg_val_as_u64(ret)); break;
                case TSFG_TAG_BOOL: *out_i64_result = tsfg_val_as_bool(ret) ? 1 : 0; break;
                case TSFG_TAG_F32: *out_i64_result = static_cast<int64_t>(tsfg_val_as_f32(ret)); break;
                case TSFG_TAG_F64: *out_i64_result = static_cast<int64_t>(tsfg_val_as_f64(ret)); break;
                default: *out_i64_result = 0; break;
            }
        }
    }
    in_script_call_ = prev_in_call;
    return ok ? DONG_RESULT_OK : DONG_RESULT_ERR_INTERNAL;
}

DongResult TsfgScriptEngineV2::tick(float dt_ms) {
    return tickView(nullptr, dt_ms);
}

DongResult TsfgScriptEngineV2::tickView(DongView* view, float dt_ms) {
    if (!engine_) return DONG_RESULT_ERR_INTERNAL;
    if (dt_ms < 0.0f) dt_ms = 0.0f;
    clock_ms_ += static_cast<double>(dt_ms);
    const uint32_t filter_vid = view ? findViewId(view) : 0u;
    if (view && filter_vid == 0u) return DONG_RESULT_ERR_NOT_FOUND;

    const bool prev_in_call = in_script_call_;
    in_script_call_ = true;

    // 1. Drain completed async fetches strictly to their owning module slot
    if (!completed_fetches_.empty()) {
        auto fetches = std::move(completed_fetches_);
        completed_fetches_.clear();
        for (const auto& f : fetches) {
            auto it = active_fetches_.find(f.req_id);
            if (it == active_fetches_.end()) continue;
            const ActiveFetchEntry entry = it->second;
            active_fetches_.erase(it);
            TsfgModuleSlot* mod = findModuleById(entry.module_id);
            if (!mod || !mod->hasExport("__dong_on_fetch")) continue;

            const bool ok = (f.status >= 200 && f.status < 300) && f.err.empty();
            alignas(8) TsfgVal fargs[5] = {};
            tsfg_rt_clear_trap_if_idle(engine_);
            ::tsfg::ScopedShadowFrame sf(engine_, fargs, 5u);
            fargs[0] = tsfg_val_u32(entry.local_req_id);
            fargs[1] = tsfg_val_i32(f.status);
            fargs[2] = tsfg_val_bool(ok);
            void* body_obj = tsfg_rt_alloc_string_utf8(
                engine_, reinterpret_cast<const uint8_t*>(f.body.data()), static_cast<uint32_t>(f.body.size()));
            void* err_obj = tsfg_rt_alloc_string_utf8(
                engine_, reinterpret_cast<const uint8_t*>(f.err.data()), static_cast<uint32_t>(f.err.size()));
            if (!body_obj || !err_obj || tsfg_rt_get_trap(engine_) != TSFG_TRAP_NONE) continue;
            fargs[3] = tsfg_val_string(body_obj);
            fargs[4] = tsfg_val_string(err_obj);
            (void)callLifecycleExport(*mod, "__dong_on_fetch", fargs, 5u, nullptr, !prev_in_call);
            recordModuleDiagnostics(*mod, /*allow_clear=*/false);
        }
    }

    // 2. Drain due timers strictly to their owning module slot
    if (!timers_.empty()) {
        struct FiredTimer {
            uint64_t module_id = 0u;
            uint32_t view_id = 0u;
            uint32_t timer_id = 0u;
        };
        std::vector<FiredTimer> fired;
        for (auto& t : timers_) {
            if (t.canceled) continue;
            if (filter_vid != 0u && t.view_id != filter_vid) continue;
            if (clock_ms_ >= t.fire_at_ms) {
                fired.push_back(FiredTimer{t.module_id, t.view_id, t.timer_id});
                if (t.repeat && t.interval_ms > 0.0) {
                    t.fire_at_ms = clock_ms_ + t.interval_ms;
                } else {
                    t.canceled = true;
                }
            }
        }
        timers_.erase(
            std::remove_if(timers_.begin(), timers_.end(),
                           [](const TimerEntry& t) { return t.canceled; }),
            timers_.end());
        for (const auto& ft : fired) {
            TsfgModuleSlot* mod = findModuleById(ft.module_id);
            if (!mod || !mod->hasExport("__dong_on_timer")) continue;
            alignas(8) TsfgVal targs[2] = {
                tsfg_val_i32(static_cast<int32_t>(ft.view_id)),
                tsfg_val_i32(static_cast<int32_t>(ft.timer_id)),
            };
            (void)callLifecycleExport(*mod, "__dong_on_timer", targs, 2u, nullptr, !prev_in_call);
            recordModuleDiagnostics(*mod, /*allow_clear=*/false);
        }
    }

    // 3. Drain requestAnimationFrame queue strictly to each entry's owning module slot
    if (!rafs_.empty()) {
        std::vector<RafEntry> due_rafs;
        std::vector<RafEntry> kept_rafs;
        for (const auto& r : rafs_) {
            if (r.canceled) continue;
            if (filter_vid == 0u || r.view_id == filter_vid) {
                due_rafs.push_back(r);
            } else {
                kept_rafs.push_back(r);
            }
        }
        rafs_ = std::move(kept_rafs);
        for (const auto& r : due_rafs) {
            TsfgModuleSlot* mod = findModuleById(r.module_id);
            if (!mod || !mod->hasExport("__dong_on_raf")) continue;
            alignas(8) TsfgVal rargs[2] = {
                tsfg_val_i32(static_cast<int32_t>(r.raf_id)),
                tsfg_val_f64(clock_ms_),
            };
            (void)callLifecycleExport(*mod, "__dong_on_raf", rargs, 2u, nullptr, !prev_in_call);
            recordModuleDiagnostics(*mod, /*allow_clear=*/false);
        }
    }

    // 4. Invoke per-view __dong_on_frame via callExport (supports .tpak redirection)
    for (const auto& ve : views_) {
        if (filter_vid != 0u && ve.id != filter_vid) continue;
        for (auto& mod : modules_) {
            if (!mod || !mod->isLoaded() || !mod->hasExport("__dong_on_frame")) continue;
            alignas(8) TsfgVal fargs[2] = {
                tsfg_val_i32(static_cast<int32_t>(ve.id)),
                tsfg_val_f32(dt_ms),
            };
            (void)callLifecycleExport(*mod, "__dong_on_frame", fargs, 2u, nullptr, !prev_in_call);
            recordModuleDiagnostics(*mod, /*allow_clear=*/false);
        }
    }

    in_script_call_ = prev_in_call;

    // 5. Flush batched commands (never clearing any sticky trap) & commit quiescent hot-reloads
    flushAllModuleCmds();
    if (!pending_hot_reloads_.empty() || tsfg_engine_has_pending_hot_reload(engine_) != 0) {
        (void)commitPendingHotReload(nullptr);
    }
    return DONG_RESULT_OK;
}

// ============================================================================
// Signed .tpak live-patching
// ============================================================================

DongResult TsfgScriptEngineV2::setTpakPublicKey(const uint8_t pubkey32[32]) {
    if (!engine_) return DONG_RESULT_ERR_INTERNAL;
    if (!pubkey32) {
        has_tpak_pubkey_ = false;
        std::memset(tpak_pubkey_, 0, sizeof(tpak_pubkey_));
        return tsfg_engine_set_tpak_public_key(engine_, nullptr) == TSFG_TPAK_OK
                   ? DONG_RESULT_OK
                   : DONG_RESULT_ERR_INTERNAL;
    }
    std::memcpy(tpak_pubkey_, pubkey32, 32u);
    has_tpak_pubkey_ = true;
    return tsfg_engine_set_tpak_public_key(engine_, tpak_pubkey_) == TSFG_TPAK_OK
               ? DONG_RESULT_OK
               : DONG_RESULT_ERR_INTERNAL;
}

DongResult TsfgScriptEngineV2::setTpakBaseHash(const uint8_t base_hash32[32]) {
    if (!engine_) return DONG_RESULT_ERR_INTERNAL;
    if (!base_hash32) {
        has_tpak_base_hash_ = false;
        std::memset(tpak_base_hash_, 0, sizeof(tpak_base_hash_));
        return tsfg_engine_set_tpak_base_hash(engine_, nullptr) == TSFG_TPAK_OK
                   ? DONG_RESULT_OK
                   : DONG_RESULT_ERR_INTERNAL;
    }
    std::memcpy(tpak_base_hash_, base_hash32, 32u);
    has_tpak_base_hash_ = true;
    return tsfg_engine_set_tpak_base_hash(engine_, tpak_base_hash_) == TSFG_TPAK_OK
               ? DONG_RESULT_OK
               : DONG_RESULT_ERR_INTERNAL;
}

DongResult TsfgScriptEngineV2::mountTpak(const uint8_t* tpak_ptr,
                                         size_t tpak_len,
                                         uint64_t* out_epoch) {
    if (!engine_ || !tpak_ptr || tpak_len == 0u) return DONG_RESULT_ERR_INVALID_ARG;
    TsfgTpakStatus st{};
    st.struct_size = static_cast<uint32_t>(sizeof(TsfgTpakStatus));
    const int32_t rc = tsfg_engine_mount_tpak(engine_, tpak_ptr, tpak_len, &st);
    if (rc != TSFG_TPAK_OK) {
        last_error_ = "tsfg_engine_mount_tpak failed (rc=" + std::to_string(rc) + ")";
        return DONG_RESULT_ERR_INTERNAL;
    }
    tpak_mounted_ = (st.has_active_tpak != 0u);
    tpak_epoch_ = st.active_epoch;
    tpak_patched_count_ = st.active_redirect_slots;
    tpak_vm_fallback_count_ = st.active_entry_count;
    if (out_epoch) *out_epoch = tpak_epoch_;
    return DONG_RESULT_OK;
}

DongResult TsfgScriptEngineV2::mountTpakFile(const char* tpak_path, uint64_t* out_epoch) {
    if (!tpak_path || !tpak_path[0]) return DONG_RESULT_ERR_INVALID_ARG;
    const DongView* primary = views_.empty() ? nullptr : views_[0].view;
    const std::string resolved = resolveScriptPath(primary, tpak_path);
    std::vector<uint8_t> bytes;
    if (!readBinaryFile(resolved, bytes) || bytes.empty()) {
        if (resolved == tpak_path || !readBinaryFile(tpak_path, bytes) || bytes.empty()) {
            last_error_ = std::string("failed to read tpak file: ") + tpak_path;
            return DONG_RESULT_ERR_NOT_FOUND;
        }
    }
    return mountTpak(bytes.data(), bytes.size(), out_epoch);
}

DongResult TsfgScriptEngineV2::rollbackTpak(uint64_t* out_epoch) {
    if (!engine_) return DONG_RESULT_ERR_INTERNAL;
    TsfgTpakStatus st{};
    st.struct_size = static_cast<uint32_t>(sizeof(TsfgTpakStatus));
    const int32_t rc = tsfg_engine_rollback_tpak(engine_, &st);
    if (rc != TSFG_TPAK_OK) {
        last_error_ = "tsfg_engine_rollback_tpak failed (rc=" + std::to_string(rc) + ")";
        return DONG_RESULT_ERR_INTERNAL;
    }
    tpak_mounted_ = (st.has_active_tpak != 0u);
    tpak_epoch_ = st.active_epoch;
    tpak_patched_count_ = st.active_redirect_slots;
    tpak_vm_fallback_count_ = st.active_entry_count;
    if (out_epoch) *out_epoch = tpak_epoch_;
    return DONG_RESULT_OK;
}

DongResult TsfgScriptEngineV2::getTpakStatus(DongTsfgTpakStatusV2* out_status) const {
    if (!out_status) return DONG_RESULT_ERR_INVALID_ARG;
    *out_status = {};
    if (engine_) {
        TsfgTpakStatus st{};
        st.struct_size = static_cast<uint32_t>(sizeof(TsfgTpakStatus));
        if (tsfg_engine_get_tpak_status(engine_, &st) == TSFG_TPAK_OK) {
            out_status->mounted = st.has_active_tpak ? 1u : 0u;
            out_status->has_pubkey = st.has_public_key ? 1u : 0u;
            out_status->has_base_hash = has_tpak_base_hash_ ? 1u : 0u;
            out_status->current_epoch = st.active_epoch;
            out_status->patched_fn_count = st.active_redirect_slots;
            out_status->vm_fallback_fn_count = st.active_entry_count;
            out_status->active_module_count = static_cast<uint32_t>(modules_.size());
            out_status->rollback_count = st.rollback_count;
            out_status->consecutive_traps = st.crash_sentinel_traps;
            return DONG_RESULT_OK;
        }
    }
    out_status->mounted = tpak_mounted_ ? 1u : 0u;
    out_status->has_pubkey = has_tpak_pubkey_ ? 1u : 0u;
    out_status->has_base_hash = has_tpak_base_hash_ ? 1u : 0u;
    out_status->current_epoch = tpak_epoch_;
    out_status->patched_fn_count = tpak_patched_count_;
    out_status->vm_fallback_fn_count = tpak_vm_fallback_count_;
    out_status->active_module_count = static_cast<uint32_t>(modules_.size());
    return DONG_RESULT_OK;
}

uint64_t TsfgScriptEngineV2::getGcAllocCount() const noexcept {
    if (!engine_) return 0u;
    TsfgEngineStats st{};
    if (tsfg_engine_get_stats(engine_, &st)) {
        return st.gc_alloc_count;
    }
    return 0u;
}

bool TsfgScriptEngineV2::getLastTrapInfo(DongTsfgTrapInfoV2* out_info) const noexcept {
    if (!out_info || !has_last_trap_info_) return false;
    *out_info = last_trap_info_;
    return true;
}

DongResult TsfgScriptEngineV2::exportProfileJson(char* out_buf,
                                                 size_t out_cap,
                                                 size_t* out_len) const {
    if (!engine_) return DONG_RESULT_ERR_INTERNAL;
    char* json_ptr = nullptr;
    size_t json_len = 0u;
    if (tsfg_engine_export_profile_json(engine_, &json_ptr, &json_len) != 0 || !json_ptr) {
        if (out_len) *out_len = 0u;
        return DONG_RESULT_ERR_INTERNAL;
    }
    if (out_len) *out_len = json_len;
    if (out_buf && out_cap > 0u) {
        const size_t n = std::min(json_len, out_cap - 1u);
        if (n > 0u) std::memcpy(out_buf, json_ptr, n);
        out_buf[n] = '\0';
    }
    tsfg_engine_free_buffer(engine_, json_ptr, json_len);
    return (out_buf && out_cap <= json_len) ? DONG_RESULT_ERR_BUFFER_TOO_SMALL : DONG_RESULT_OK;
}

// ============================================================================
// UI Event Dispatch from DongViewV2 -> @dong/ui (per-module isolated + phase filtered)
// ============================================================================

uint8_t TsfgScriptEngineV2::onDongViewUiEvent(void* user_data,
                                              DongView* view,
                                              const DongUiEvent* event) {
    auto* self = static_cast<TsfgScriptEngineV2*>(user_data);
    if (!self || !view || !event) return DONG_EVT_ACTION_NONE;
    const uint32_t vid = self->findViewId(view);
    if (vid != 0u) {
        return self->dispatchViewUiEvent(vid, *event);
    }
    return DONG_EVT_ACTION_NONE;
}

uint8_t TsfgScriptEngineV2::dispatchViewUiEvent(uint32_t view_id, const DongUiEvent& ev) {
    if (!engine_ || modules_.empty() || listeners_.empty()) return DONG_EVT_ACTION_NONE;
    const std::string_view ev_name = uiEventKindToName(ev.kind);
    if (ev_name.empty()) return DONG_EVT_ACTION_NONE;

    const ViewEntry* ve = resolveView(view_id);
    const uint64_t doc_id = (ve && ve->view) ? packNodeHandle(ve->view->impl.documentHandle()) : 0u;
    const uint64_t target_id = packNodeHandle(ev.target);
    const uint64_t current_id = packNodeHandle(ev.current_target);
    const uint64_t related_id = packNodeHandle(ev.related_target);

    auto phaseMatches = [&](uint8_t mask) -> bool {
        if (ev.phase == DONG_EVT_PHASE_CAPTURING) return (mask & DONG_EVT_MASK_CAPTURE) != 0u;
        if (ev.phase == DONG_EVT_PHASE_BUBBLING) return (mask & DONG_EVT_MASK_BUBBLE) != 0u;
        if (ev.phase == DONG_EVT_PHASE_AT_TARGET) {
            return (mask & (DONG_EVT_MASK_TARGET | DONG_EVT_MASK_CAPTURE | DONG_EVT_MASK_BUBBLE)) != 0u;
        }
        return true;
    };

    struct MatchedListener {
        uint64_t module_id = 0u;
        uint32_t listener_id = 0u;
    };
    std::vector<MatchedListener> matched;
    for (const auto& l : listeners_) {
        if (l.view_id != view_id) continue;
        if (l.event_type != ev_name) continue;
        if (!phaseMatches(l.phase_mask)) continue;
        const bool node_match =
            (l.node_id == current_id) ||
            (l.node_id == 0u && (current_id == doc_id || current_id == 0u));
        if (node_match) {
            matched.push_back(MatchedListener{l.module_id, l.listener_id});
        }
    }
    if (matched.empty()) return DONG_EVT_ACTION_NONE;

    uint32_t mods = 0u;
    if (ev.modifiers & DONG_MOD_SHIFT) mods |= gen::DONG_EV_MOD_SHIFT;
    if (ev.modifiers & DONG_MOD_CTRL) mods |= gen::DONG_EV_MOD_CTRL;
    if (ev.modifiers & DONG_MOD_ALT) mods |= gen::DONG_EV_MOD_ALT;
    if (ev.modifiers & DONG_MOD_META) mods |= gen::DONG_EV_MOD_META;
    if (ev.flags & DONG_EVT_FLAG_REPEAT) mods |= gen::DONG_EV_MOD_REPEAT;
    if (ev.flags & DONG_EVT_FLAG_TRUSTED) mods |= gen::DONG_EV_MOD_TRUSTED;

    const bool shift = (ev.modifiers & DONG_MOD_SHIFT) != 0u;
    const bool caps = (ev.modifiers & DONG_MOD_CAPS) != 0u;
    const std::string key_str = keyCodeToKeyName(ev.key_code, shift, caps);
    const std::string code_str = keyCodeToCodeName(ev.key_code);
    std::string input_type_str;
    std::string data_str;
    if (ev.kind == DONG_EVT_TEXT_INPUT) {
        input_type_str = "insertText";
        if (ev.codepoint_or_id != 0u) {
            data_str = encodeUtf8Codepoint(ev.codepoint_or_id);
        }
    } else if (ev.kind == DONG_EVT_BEFORE_INPUT) {
        if (ev.codepoint_or_id != 0u) {
            input_type_str = "insertText";
            data_str = encodeUtf8Codepoint(ev.codepoint_or_id);
        }
    }

    uint8_t agg_actions = DONG_EVT_ACTION_NONE;
    const bool prev_in_call = in_script_call_;
    in_script_call_ = true;
    for (const auto& ml : matched) {
        TsfgModuleSlot* mod = findModuleById(ml.module_id);
        if (!mod) continue;

        if (mod->hasExport("__dong_set_event_info")) {
            alignas(8) TsfgVal sargs[17] = {};
            if (!prev_in_call) {
                tsfg_rt_clear_trap_if_idle(engine_);
            }
            ::tsfg::ScopedShadowFrame sf(engine_, sargs, 17u);
            sargs[0] = tsfg_val_u64(target_id);
            sargs[1] = tsfg_val_u64(current_id);
            sargs[2] = tsfg_val_u64(related_id);
            void* ev_obj = tsfg_rt_alloc_string_utf8(
                engine_, reinterpret_cast<const uint8_t*>(ev_name.data()), static_cast<uint32_t>(ev_name.size()));
            void* key_obj = tsfg_rt_alloc_string_utf8(
                engine_, reinterpret_cast<const uint8_t*>(key_str.data()), static_cast<uint32_t>(key_str.size()));
            void* code_obj = tsfg_rt_alloc_string_utf8(
                engine_, reinterpret_cast<const uint8_t*>(code_str.data()), static_cast<uint32_t>(code_str.size()));
            void* it_obj = tsfg_rt_alloc_string_utf8(
                engine_, reinterpret_cast<const uint8_t*>(input_type_str.data()), static_cast<uint32_t>(input_type_str.size()));
            void* data_obj = tsfg_rt_alloc_string_utf8(
                engine_, reinterpret_cast<const uint8_t*>(data_str.data()), static_cast<uint32_t>(data_str.size()));
            if (ev_obj && key_obj && code_obj && it_obj && data_obj &&
                tsfg_rt_get_trap(engine_) == TSFG_TRAP_NONE) {
                sargs[3] = tsfg_val_string(ev_obj);
                sargs[4] = tsfg_val_i32(static_cast<int32_t>(ev.x));
                sargs[5] = tsfg_val_i32(static_cast<int32_t>(ev.y));
                sargs[6] = tsfg_val_i32(static_cast<int32_t>(ev.offset_x));
                sargs[7] = tsfg_val_i32(static_cast<int32_t>(ev.offset_y));
                sargs[8] = tsfg_val_i32(static_cast<int32_t>(ev.button));
                sargs[9] = tsfg_val_f32(ev.delta_x);
                sargs[10] = tsfg_val_f32(ev.delta_y);
                sargs[11] = tsfg_val_u32(ev.key_code);
                sargs[12] = tsfg_val_string(key_obj);
                sargs[13] = tsfg_val_string(code_obj);
                sargs[14] = tsfg_val_u32(mods);
                sargs[15] = tsfg_val_string(it_obj);
                sargs[16] = tsfg_val_string(data_obj);
                (void)callLifecycleExport(*mod, "__dong_set_event_info", sargs, 17u, nullptr, !prev_in_call);
                recordModuleDiagnostics(*mod, /*allow_clear=*/false);
            }
        }
        if (mod->hasExport("__dong_on_event")) {
            alignas(8) TsfgVal eargs[2] = {
                tsfg_val_i32(static_cast<int32_t>(view_id)),
                tsfg_val_i32(static_cast<int32_t>(ml.listener_id)),
            };
            TsfgVal ret = tsfg_val_undef();
            const bool ok = callLifecycleExport(*mod, "__dong_on_event", eargs, 2u, &ret, !prev_in_call);
            recordModuleDiagnostics(*mod, /*allow_clear=*/false);
            if (ok) {
                const int32_t mask = tsfg_val_as_i32(ret);
                if (mask > 0) {
                    if (mask & 1) agg_actions |= DONG_EVT_ACTION_PREVENT_DEFAULT;
                    if (mask & 2) agg_actions |= DONG_EVT_ACTION_STOP_PROPAGATION;
                    if (mask & 4) {
                        agg_actions |= DONG_EVT_ACTION_STOP_IMMEDIATE | DONG_EVT_ACTION_STOP_PROPAGATION;
                        break;
                    }
                }
            }
        }
    }
    in_script_call_ = prev_in_call;
    flushAllModuleCmds();
    return agg_actions;
}

// ============================================================================
// CRTP Host Callbacks (`dong_host_*`, 35 exact bindings)
// ============================================================================

uint32_t TsfgScriptEngineV2::dong_host_get_view(std::string_view name) {
    if (name.empty()) return views_.empty() ? 0u : views_[0].id;
    for (const auto& ve : views_) {
        if (ve.name == name) return ve.id;
    }
    return 0u;
}

uint32_t TsfgScriptEngineV2::dong_host_intern_atom(uint32_t view_id, std::string_view text) {
    DongView* v = resolveDongView(view_id);
    if (!v) return DONG_ATOM_INVALID;
    DongAtomId atom = DONG_ATOM_INVALID;
    if (dong_atom_intern(v, DongStringView{text.empty() ? nullptr : text.data(), text.size()}, &atom) != DONG_RESULT_OK) {
        return DONG_ATOM_INVALID;
    }
    return atom;
}

uint64_t TsfgScriptEngineV2::dong_host_get_by_id(uint32_t view_id, std::string_view id) {
    DongView* v = resolveDongView(view_id);
    if (!v || id.empty()) return 0u;
    return packNodeHandle(v->impl.arena().queryId(id));
}

uint64_t TsfgScriptEngineV2::dong_host_query_selector(uint32_t view_id,
                                                      uint64_t root_id,
                                                      std::string_view sel) {
    DongView* v = resolveDongView(view_id);
    if (!v || sel.empty()) return 0u;
    return packNodeHandle(v->impl.querySelector(unpackNodeHandle(root_id), sel));
}

uint32_t TsfgScriptEngineV2::dong_host_query_selector_all(uint32_t view_id,
                                                          uint64_t root_id,
                                                          std::string_view sel,
                                                          void* out_array_obj) {
    DongView* v = resolveDongView(view_id);
    if (!v || sel.empty()) return 0u;
    std::vector<DongNodeHandle> matches;
    v->impl.querySelectorAll(unpackNodeHandle(root_id), sel, matches);
    uint32_t pushed = 0u;
    for (const auto& h : matches) {
        const uint64_t packed = packNodeHandle(h);
        if (packed != 0u) {
            if (out_array_obj && engine_) {
                tsfg_rt_array_push(engine_, out_array_obj, tsfg_val_u64(packed));
            }
            ++pushed;
        }
    }
    return pushed;
}

uint64_t TsfgScriptEngineV2::dong_host_create_element(uint32_t view_id, std::string_view tag) {
    DongView* v = resolveDongView(view_id);
    if (!v || tag.empty()) return 0u;
    std::string lower(tag);
    for (char& ch : lower) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return packNodeHandle(v->impl.arena().createElement(lower));
}

uint64_t TsfgScriptEngineV2::dong_host_create_text(uint32_t view_id, std::string_view text) {
    DongView* v = resolveDongView(view_id);
    if (!v) return 0u;
    return packNodeHandle(v->impl.arena().createText(text));
}

uint64_t TsfgScriptEngineV2::dong_host_clone_node(uint32_t view_id, uint64_t node_id, bool deep) {
    DongView* v = resolveDongView(view_id);
    if (!v) return 0u;
    DongNodeHandle copy = DONG_NODE_HANDLE_INVALID;
    if (v->impl.cloneNode(unpackNodeHandle(node_id), deep, &copy) != DONG_RESULT_OK) {
        return 0u;
    }
    return packNodeHandle(copy);
}

uint64_t TsfgScriptEngineV2::dong_host_get_parent(uint32_t view_id, uint64_t node_id) {
    DongView* v = resolveDongView(view_id);
    if (!v) return 0u;
    DongNodeHandle out = DONG_NODE_HANDLE_INVALID;
    if (dong_dom_get_parent(v, unpackNodeHandle(node_id), &out) != DONG_RESULT_OK) return 0u;
    return packNodeHandle(out);
}

uint64_t TsfgScriptEngineV2::dong_host_get_first_child(uint32_t view_id, uint64_t node_id) {
    DongView* v = resolveDongView(view_id);
    if (!v) return 0u;
    DongNodeHandle out = DONG_NODE_HANDLE_INVALID;
    if (dong_dom_get_first_child(v, unpackNodeHandle(node_id), &out) != DONG_RESULT_OK) return 0u;
    return packNodeHandle(out);
}

uint64_t TsfgScriptEngineV2::dong_host_get_next_sibling(uint32_t view_id, uint64_t node_id) {
    DongView* v = resolveDongView(view_id);
    if (!v) return 0u;
    DongNodeHandle out = DONG_NODE_HANDLE_INVALID;
    if (dong_dom_get_next_sibling(v, unpackNodeHandle(node_id), &out) != DONG_RESULT_OK) return 0u;
    return packNodeHandle(out);
}

std::string TsfgScriptEngineV2::dong_host_get_str_prop(uint32_t view_id,
                                                       uint64_t node_id,
                                                       uint32_t prop_kind,
                                                       std::string_view key) {
    DongView* v = resolveDongView(view_id);
    if (!v) return {};
    const DongNodeHandle h = unpackNodeHandle(node_id);
    auto& arena = v->impl.arena();
    if (!arena.isAlive(h)) return {};

    switch (prop_kind) {
        case gen::DONG_STR_PROP_TEXT_CONTENT:
            return v->impl.collectTextContent(h);
        case gen::DONG_STR_PROP_VALUE: {
            std::string_view val;
            if (arena.getAttr(h, static_cast<DongAtomId>(dom::BuiltinAtom::Value), &val) == DONG_RESULT_OK) {
                return std::string(val);
            }
            return v->impl.collectTextContent(h);
        }
        case gen::DONG_STR_PROP_ATTR: {
            if (key.empty()) return {};
            const DongAtomId a = arena.atoms().intern(key);
            std::string_view val;
            if (arena.getAttr(h, a, &val) == DONG_RESULT_OK) return std::string(val);
            return {};
        }
        case gen::DONG_STR_PROP_TAG_NAME: {
            if (const dom::ElementData* e = arena.getElement(h)) {
                return std::string(arena.atoms().resolve(e->tag));
            }
            return {};
        }
        case gen::DONG_STR_PROP_ID: {
            if (const dom::ElementData* e = arena.getElement(h)) {
                return std::string(arena.atoms().resolve(e->id_atom));
            }
            return {};
        }
        case gen::DONG_STR_PROP_CLASS_NAME: {
            std::string out;
            const auto cls = arena.classes(h);
            for (size_t i = 0; i < cls.size(); ++i) {
                if (i > 0u) out.push_back(' ');
                out.append(arena.atoms().resolve(cls[i]));
            }
            return out;
        }
        case gen::DONG_STR_PROP_STYLE: {
            if (!key.empty()) {
                const std::string kebab = camelToKebab(key);
                const DongPropertyId pid = dom::parsePropertyId(kebab);
                if (const dom::ElementData* elem = arena.getElement(h)) {
                    const auto& store = v->impl.inlineStyles();
                    const dom::InlineDeclRange ir = store.range(elem->inline_style_offset);
                    for (uint32_t i = ir.count; i > 0u; --i) {
                        const dom::CSSDeclaration& d = store.decls[ir.offset + i - 1u];
                        if (d.prop_id == pid && pid != DONG_PROP_NONE) {
                            return formatInlineDeclValue(d, store.string_arena);
                        }
                    }
                }
            }
            if (v->impl.isStylesDirty()) (void)v->impl.recomputeStyles();
            const dom::ComputedStyleCore* st = v->impl.styleFor(h);
            return st ? formatComputedStyleValue(v, h, *st, key) : std::string{};
        }
        case gen::DONG_STR_PROP_COMPUTED_STYLE: {
            if (v->impl.isStylesDirty()) (void)v->impl.recomputeStyles();
            const dom::ComputedStyleCore* st = v->impl.styleFor(h);
            if (!st) return {};
            return formatComputedStyleValue(v, h, *st, key);
        }
        case gen::DONG_STR_PROP_DIALOG_RETURN_VALUE: {
            const DongAtomId a = arena.atoms().intern("data-return-value");
            std::string_view val;
            if (arena.getAttr(h, a, &val) == DONG_RESULT_OK) return std::string(val);
            return {};
        }
        default:
            return {};
    }
}

bool TsfgScriptEngineV2::dong_host_get_bool_prop(uint32_t view_id,
                                                 uint64_t node_id,
                                                 uint32_t prop_kind,
                                                 std::string_view key) {
    DongView* v = resolveDongView(view_id);
    if (!v) return false;
    const DongNodeHandle h = unpackNodeHandle(node_id);
    auto& arena = v->impl.arena();
    if (!arena.isAlive(h)) return false;

    switch (prop_kind) {
        case gen::DONG_BOOL_PROP_CHECKED:
            return arena.hasStateFlag(h, dom::kElemStateChecked);
        case gen::DONG_BOOL_PROP_DISABLED:
            return arena.hasStateFlag(h, dom::kElemStateDisabled);
        case gen::DONG_BOOL_PROP_CLASS_CONTAINS:
            if (key.empty()) return false;
            return arena.hasClass(h, arena.atoms().intern(key));
        case gen::DONG_BOOL_PROP_MATCHES:
            return v->impl.matchesSelectorCss(h, key);
        case gen::DONG_BOOL_PROP_DIALOG_OPEN:
            return arena.hasStateFlag(h, dom::kElemStateOpen);
        case gen::DONG_BOOL_PROP_HAS_ATTR: {
            if (key.empty()) return false;
            std::string_view dummy;
            return arena.getAttr(h, arena.atoms().intern(key), &dummy) == DONG_RESULT_OK;
        }
        default:
            return false;
    }
}

double TsfgScriptEngineV2::dong_host_get_metric(uint32_t view_id,
                                                uint64_t node_id,
                                                uint32_t metric_id) {
    DongView* v = resolveDongView(view_id);
    if (!v) return 0.0;
    if (v->impl.isStylesDirty() || v->impl.isLayoutDirty()) {
        (void)v->impl.computeLayout();
    }
    const DongNodeHandle h = unpackNodeHandle(node_id);
    const auto* box = v->impl.absBoxFor(h);
    if (!box) return 0.0;

    switch (metric_id) {
        case gen::DONG_METRIC_OFFSET_WIDTH:
        case gen::DONG_METRIC_RECT_W:        return static_cast<double>(box->w);
        case gen::DONG_METRIC_OFFSET_HEIGHT:
        case gen::DONG_METRIC_RECT_H:        return static_cast<double>(box->h);
        case gen::DONG_METRIC_OFFSET_LEFT:
        case gen::DONG_METRIC_RECT_X:        return static_cast<double>(box->x);
        case gen::DONG_METRIC_OFFSET_TOP:
        case gen::DONG_METRIC_RECT_Y:        return static_cast<double>(box->y);
        case gen::DONG_METRIC_CLIENT_WIDTH:  return static_cast<double>(std::max(0.0f, box->w - box->border[1] - box->border[3]));
        case gen::DONG_METRIC_CLIENT_HEIGHT: return static_cast<double>(std::max(0.0f, box->h - box->border[0] - box->border[2]));
        case gen::DONG_METRIC_SCROLL_WIDTH:  return static_cast<double>(std::max(box->w, box->content_w));
        case gen::DONG_METRIC_SCROLL_HEIGHT: return static_cast<double>(std::max(box->h, box->content_h));
        case gen::DONG_METRIC_SCROLL_TOP:    return static_cast<double>(box->scroll_y);
        case gen::DONG_METRIC_SCROLL_LEFT:   return static_cast<double>(box->scroll_x);
        default: return 0.0;
    }
}

void TsfgScriptEngineV2::ensureTextMeasureInitialized() {
    if (!text_measure_) {
        text_measure_ = std::make_unique<TextMeasureState>();
    }
    if (text_measure_->initialized) return;
    text_measure_->initialized = true;

    text_measure_->resolver.ensureSystemFontsScanned();
    const render::ResolvedFont sans = text_measure_->resolver.resolve("sans-serif", 400, false);
    if (sans.valid()) {
        text_measure_->default_font = text_measure_->registerFace(sans.path, sans.face_index);
    }
    if (text_measure_->default_font == render::kInvalidFontHandle) {
        const auto indexed = text_measure_->resolver.getIndexedFonts();
        for (const auto& rec : indexed) {
            if (!rec.is_color_emoji) {
                text_measure_->default_font = text_measure_->registerFace(rec.path, rec.face_index);
                if (text_measure_->default_font != render::kInvalidFontHandle) break;
            }
        }
    }
    if (text_measure_->default_font == render::kInvalidFontHandle) {
        if (text_measure_->resolver.registerEmbeddedFallback()) {
            const render::ResolvedFont fb = text_measure_->resolver.resolve("sans-serif", 400, false, false);
            if (fb.valid()) {
                text_measure_->default_font = text_measure_->registerFace(fb.path, fb.face_index);
            }
        }
    }
    const render::ResolvedFont cjk =
        text_measure_->resolver.findFallbackForCodepoint(0x4E2Du, "sans-serif", 400, false);
    if (cjk.valid()) {
        text_measure_->cjk_fallback = text_measure_->registerFace(cjk.path, cjk.face_index);
    }
    const render::ResolvedFont emoji =
        text_measure_->resolver.findFallbackForCodepoint(0x1F600u, "emoji", 400, false);
    if (emoji.valid()) {
        text_measure_->emoji_fallback = text_measure_->registerFace(emoji.path, emoji.face_index);
    }
    const render::ResolvedFont sym =
        text_measure_->resolver.findFallbackForCodepoint(0x2192u, "sans-serif", 400, false);
    if (sym.valid()) {
        text_measure_->sym_fallback = text_measure_->registerFace(sym.path, sym.face_index);
    }
}

void TsfgScriptEngineV2::syncViewFontFacesForMeasure(DongView* view) {
    if (!view || !text_measure_) return;
    const uint64_t epoch = view->impl.fontFacesEpoch();
    auto it = text_measure_->view_ff_epochs.find(view);
    if (it != text_measure_->view_ff_epochs.end() && it->second == epoch) return;
    text_measure_->view_ff_epochs[view] = epoch;

    const auto& ffs = view->impl.fontFaces();
    for (const auto& ff : ffs) {
        if (ff.family.empty() || ff.src_url.empty()) continue;
        const std::string resolved_path = resolveScriptPath(view, ff.src_url);
        const std::string key = ff.family + "|" + std::to_string(ff.weight) + "|" +
                                (ff.italic ? "1|" : "0|") + resolved_path;
        if (text_measure_->loaded_font_faces.find(key) != text_measure_->loaded_font_faces.end()) continue;
        std::vector<uint8_t> bytes;
        if (!readBinaryFile(resolved_path, bytes) || bytes.empty()) {
            text_measure_->loaded_font_faces[key] = 0u;
            continue;
        }
        const size_t n = text_measure_->resolver.addCustomFontMemory(
            ff.family, bytes.data(), bytes.size(), ff.weight, ff.italic);
        text_measure_->loaded_font_faces[key] = n > 0u ? 1u : 0u;
    }
}

TsfgVec2f TsfgScriptEngineV2::dong_host_measure_text(uint32_t view_id,
                                                     std::string_view text,
                                                     float font_size,
                                                     float max_width) {
    const float fs = font_size > 0.0f ? font_size : 16.0f;
    if (text.empty()) {
        return TsfgVec2f{0.0f, 0.0f};
    }

    ensureTextMeasureInitialized();
    DongView* v = resolveDongView(view_id);
    if (v) syncViewFontFacesForMeasure(v);

    render::FontHandle fh = text_measure_->default_font;
    if (v) {
        const DongNodeHandle root = v->impl.rootHandle();
        if (v->impl.arena().isAlive(root)) {
            if (const auto* st = v->impl.styleFor(root); st && st->font_family_atom != DONG_ATOM_INVALID) {
                const std::string_view fam = v->impl.atoms().resolve(st->font_family_atom);
                if (!fam.empty()) {
                    const render::ResolvedFont rf = text_measure_->resolver.resolve(fam, 400, false);
                    if (rf.valid()) {
                        const render::FontHandle cand = text_measure_->registerFace(rf.path, rf.face_index);
                        if (cand != render::kInvalidFontHandle) fh = cand;
                    }
                }
            }
        }
    }

    if (fh == render::kInvalidFontHandle) {
        return TsfgVec2f{0.0f, fs * 1.25f};
    }

    render::InlineSpanInput span{};
    span.style_run_id = 1u;
    span.utf8_text = text;
    span.font_handle = fh;
    span.font_size = fs;
    span.font_weight = 400;

    render::ParagraphStyle pstyle{};
    pstyle.base_font_size_px = fs;
    pstyle.fallback_font_handle = text_measure_->default_font;
    pstyle.white_space = (max_width > 0.0f) ? render::WhiteSpaceMode::Normal : render::WhiteSpaceMode::Pre;

    render::PreparedParagraph prepared;
    if (!render::prepareParagraph(pstyle, &span, 1u, &TextMeasureState::shapeCallback,
                                  text_measure_.get(), prepared)) {
        return TsfgVec2f{0.0f, fs * 1.25f};
    }

    render::ParagraphLayout layout;
    const float avail_w = (max_width > 0.0f) ? max_width : 1e9f;
    render::layoutParagraph(prepared, avail_w, layout);
    const float out_w = (max_width > 0.0f) ? layout.content_width : std::max(layout.content_width, layout.max_content_width);
    const float out_h = layout.content_height > 0.0f ? layout.content_height : fs * 1.2f;
    return TsfgVec2f{out_w, out_h};
}

uint32_t TsfgScriptEngineV2::dong_host_apply_mutations(uint32_t view_id,
                                                       gen::ByteSlice mut_bytes,
                                                       uint32_t mut_count,
                                                       gen::ByteSlice str_bytes,
                                                       uint32_t str_len,
                                                       gen::ByteSlice atom_bytes,
                                                       uint32_t atom_count) {
    DongView* v = resolveDongView(view_id);
    if (!v || mut_count == 0u || !mut_bytes.data) return 0u;

    const size_t need_mut_bytes = static_cast<size_t>(mut_count) * sizeof(DongDomMutation);
    if (mut_bytes.len < need_mut_bytes) {
        DONG_LOG_WARN("[tsfg] apply_mutations short mut buffer (%u < %zu)", mut_bytes.len, need_mut_bytes);
        return 0u;
    }

    const uint32_t eff_str_len = std::min<uint32_t>(str_len, str_bytes.len);
    if (eff_str_len > 0u && !str_bytes.data) return 0u;

    const size_t need_atom_bytes = static_cast<size_t>(atom_count) * sizeof(DongAtomId);
    if (atom_count > 0u && (!atom_bytes.data || atom_bytes.len < need_atom_bytes)) {
        DONG_LOG_WARN("[tsfg] apply_mutations short atom buffer (%u < %zu)", atom_bytes.len, need_atom_bytes);
        return 0u;
    }

    std::vector<DongDomMutation> aligned_muts;
    const DongDomMutation* mut_ptr = nullptr;
    if ((reinterpret_cast<uintptr_t>(mut_bytes.data) % alignof(DongDomMutation)) == 0u) {
        mut_ptr = reinterpret_cast<const DongDomMutation*>(mut_bytes.data);
    } else {
        aligned_muts.resize(mut_count);
        std::memcpy(aligned_muts.data(), mut_bytes.data, need_mut_bytes);
        mut_ptr = aligned_muts.data();
    }

    std::vector<DongAtomId> aligned_atoms;
    const DongAtomId* atom_ptr = nullptr;
    if (atom_count > 0u) {
        if ((reinterpret_cast<uintptr_t>(atom_bytes.data) % alignof(DongAtomId)) == 0u) {
            atom_ptr = reinterpret_cast<const DongAtomId*>(atom_bytes.data);
        } else {
            aligned_atoms.resize(atom_count);
            std::memcpy(aligned_atoms.data(), atom_bytes.data, need_atom_bytes);
            atom_ptr = aligned_atoms.data();
        }
    }

    DongDomMutationBatch batch{};
    batch.mutations = DongReadSpan_DomMutation{mut_ptr, mut_count};
    batch.string_data = DongReadSpan_u8{eff_str_len > 0u ? str_bytes.data : nullptr, eff_str_len};
    batch.atom_data = DongReadSpan_AtomId{atom_ptr, atom_count};
    batch.out_handles = DongSpan_NodeHandle{nullptr, 0u};

    uint32_t failed_idx = 0u;
    const DongResult rc = dong_dom_apply_mutations(v, &batch, &failed_idx);
    if (rc != DONG_RESULT_OK) {
        DONG_LOG_WARN("[tsfg] dong_dom_apply_mutations failed rc=%d at index %u/%u",
                      static_cast<int>(rc), failed_idx, mut_count);
        return failed_idx;
    }
    return mut_count;
}

uint32_t TsfgScriptEngineV2::dong_host_scene_add(uint32_t view_id,
                                                 uint32_t /*kind*/,
                                                 uint32_t parent_id,
                                                 std::string_view name) {
    ViewEntry* ve = resolveView(view_id);
    if (!ve || !ve->view) return 0u;
    DongSceneNodeHandle parent_h = DONG_SCENE_NODE_HANDLE_INVALID;
    if (parent_id != 0u) {
        auto it = ve->scene_id_to_handle.find(parent_id);
        if (it != ve->scene_id_to_handle.end()) parent_h = it->second;
    }
    DongSceneNodeHandle created = DONG_SCENE_NODE_HANDLE_INVALID;
    if (dong_scene_create_node(ve->view, parent_h, &created) != DONG_RESULT_OK) return 0u;
    if (!name.empty()) {
        (void)dong_scene_set_text(ve->view, created, DONG_SCENE_PROP_NAME,
                                  DongStringView{name.data(), name.size()});
    }
    const uint32_t sid = ve->next_scene_id++;
    ve->scene_id_to_handle[sid] = created;
    ve->handle_to_scene_id[packSceneHandle(created)] = sid;
    return sid;
}

void TsfgScriptEngineV2::dong_host_scene_remove(uint32_t view_id, uint32_t scene_id) {
    ViewEntry* ve = resolveView(view_id);
    if (!ve || !ve->view) return;
    auto it = ve->scene_id_to_handle.find(scene_id);
    if (it == ve->scene_id_to_handle.end()) return;
    const uint64_t packed = packSceneHandle(it->second);
    (void)dong_scene_destroy_node(ve->view, it->second);
    ve->scene_id_to_handle.erase(it);
    ve->handle_to_scene_id.erase(packed);
    ve->scene_rotations.erase(scene_id);
    ve->view->impl.markDirty();
}

void TsfgScriptEngineV2::dong_host_scene_clear(uint32_t view_id) {
    ViewEntry* ve = resolveView(view_id);
    if (!ve || !ve->view) return;
    (void)dong_scene_clear(ve->view);
    ve->scene_id_to_handle.clear();
    ve->handle_to_scene_id.clear();
    ve->scene_rotations.clear();
    ve->view->impl.markDirty();
}

uint32_t TsfgScriptEngineV2::dong_host_scene_find(uint32_t view_id, std::string_view name) {
    ViewEntry* ve = resolveView(view_id);
    if (!ve || !ve->view || name.empty()) return 0u;
    DongSceneNodeHandle found = DONG_SCENE_NODE_HANDLE_INVALID;
    if (dong_scene_find_by_name(ve->view, DongStringView{name.data(), name.size()}, &found) != DONG_RESULT_OK) {
        return 0u;
    }
    auto it = ve->handle_to_scene_id.find(packSceneHandle(found));
    return (it != ve->handle_to_scene_id.end()) ? it->second : 0u;
}

void TsfgScriptEngineV2::dong_host_scene_set_f32(uint32_t view_id,
                                                 uint32_t scene_id,
                                                 uint32_t prop_id,
                                                 float value) {
    ViewEntry* ve = resolveView(view_id);
    if (!ve || !ve->view) return;
    auto it = ve->scene_id_to_handle.find(scene_id);
    if (it == ve->scene_id_to_handle.end()) return;
    const DongResult rc = dong_scene_set_f32(ve->view, it->second, static_cast<DongScenePropId>(prop_id), value);
    if (prop_id == DONG_SCENE_PROP_ROTATION && rc == DONG_RESULT_ERR_INVALID_PROPERTY) {
        // Track rotation locally until SceneNodeV2::rotation lands in dong_runtime_v2.hpp.
        ve->scene_rotations[scene_id] = value;
    }
    ve->view->impl.markDirty();
}

void TsfgScriptEngineV2::dong_host_scene_set_color(uint32_t view_id,
                                                   uint32_t scene_id,
                                                   uint32_t prop_id,
                                                   uint32_t rgba) {
    ViewEntry* ve = resolveView(view_id);
    if (!ve || !ve->view) return;
    auto it = ve->scene_id_to_handle.find(scene_id);
    if (it == ve->scene_id_to_handle.end()) return;
    (void)dong_scene_set_color(ve->view, it->second, static_cast<DongScenePropId>(prop_id), rgba);
}

void TsfgScriptEngineV2::dong_host_scene_set_text(uint32_t view_id,
                                                  uint32_t scene_id,
                                                  uint32_t prop_id,
                                                  std::string_view text) {
    ViewEntry* ve = resolveView(view_id);
    if (!ve || !ve->view) return;
    auto it = ve->scene_id_to_handle.find(scene_id);
    if (it == ve->scene_id_to_handle.end()) return;
    (void)dong_scene_set_text(ve->view, it->second, static_cast<DongScenePropId>(prop_id),
                              DongStringView{text.empty() ? nullptr : text.data(), text.size()});
}

void TsfgScriptEngineV2::dong_host_scene_set_bool(uint32_t view_id,
                                                  uint32_t scene_id,
                                                  uint32_t prop_id,
                                                  bool value) {
    ViewEntry* ve = resolveView(view_id);
    if (!ve || !ve->view) return;
    auto it = ve->scene_id_to_handle.find(scene_id);
    if (it == ve->scene_id_to_handle.end()) return;
    (void)dong_scene_set_bool(ve->view, it->second, static_cast<DongScenePropId>(prop_id),
                              value ? DONG_TRUE : DONG_FALSE);
}

void TsfgScriptEngineV2::dong_host_direct_draw_clear(uint32_t view_id) {
    DongView* v = resolveDongView(view_id);
    if (v) (void)dong_direct_draw_clear(v);
}

uint32_t TsfgScriptEngineV2::dong_host_direct_draw_quads_layered(uint32_t view_id,
                                                                 int32_t layer_z,
                                                                 uint32_t clip_id,
                                                                 gen::ByteSlice quad_bytes,
                                                                 uint32_t quad_count) {
    DongView* v = resolveDongView(view_id);
    if (!v || quad_count == 0u || !quad_bytes.data) return 0u;
    const size_t need = static_cast<size_t>(quad_count) * sizeof(DongQuadInstance);
    if (quad_bytes.len < need) return 0u;

    if ((reinterpret_cast<uintptr_t>(quad_bytes.data) % alignof(DongQuadInstance)) == 0u) {
        const auto* ptr = reinterpret_cast<const DongQuadInstance*>(quad_bytes.data);
        return dong_direct_draw_quads_layered(v, layer_z, clip_id, DongReadSpan_QuadInstance{ptr, quad_count}) == DONG_RESULT_OK
                   ? quad_count
                   : 0u;
    }
    DongQuadInstance stack_buf[32];
    uint32_t sent = 0u;
    while (sent < quad_count) {
        const uint32_t chunk = std::min<uint32_t>(32u, quad_count - sent);
        std::memcpy(stack_buf, quad_bytes.data + static_cast<size_t>(sent) * sizeof(DongQuadInstance),
                    static_cast<size_t>(chunk) * sizeof(DongQuadInstance));
        if (dong_direct_draw_quads_layered(v, layer_z, clip_id, DongReadSpan_QuadInstance{stack_buf, chunk}) != DONG_RESULT_OK) {
            break;
        }
        sent += chunk;
    }
    return sent;
}

uint32_t TsfgScriptEngineV2::dong_host_flush_scratch(uint32_t view_id,
                                                     gen::ByteSlice slice,
                                                     uint32_t byte_len) {
    const size_t n = std::min<size_t>(slice.len, byte_len);
    if (!slice.data || n == 0u) return 0u;
    return flushDirectDrawScratch(view_id, slice.data, n);
}

uint32_t TsfgScriptEngineV2::flushDirectDrawScratch(uint32_t default_view_id,
                                                    const uint8_t* data,
                                                    size_t len) {
    DongView* v = resolveDongView(default_view_id);
    if (!v) return 0u;

    ScratchReader r{data, len, 0u};
    DongQuadInstance batch[64];
    uint32_t batch_count = 0u;
    uint32_t applied = 0u;

    auto flushBatch = [&]() {
        if (batch_count > 0u) {
            (void)dong_direct_draw_quads_layered(v, 0, 0u, DongReadSpan_QuadInstance{batch, batch_count});
            batch_count = 0u;
        }
    };

    while (r.pos < r.len) {
        uint8_t op = 0u;
        if (!r.readU8(op)) break;
        switch (op) {
            case gen::CMD_OVERLAY_CLEAR:
                batch_count = 0u;
                (void)dong_direct_draw_clear(v);
                ++applied;
                break;
            case gen::CMD_OVERLAY_RECT: {
                float x = 0, y = 0, w = 0, h = 0, rad = 0;
                uint32_t rgba = 0;
                if (!r.readF32(x) || !r.readF32(y) || !r.readF32(w) ||
                    !r.readF32(h) || !r.readF32(rad) || !r.readU32(rgba)) {
                    flushBatch();
                    return applied;
                }
                if (batch_count == 64u) flushBatch();
                DongQuadInstance& q = batch[batch_count++];
                q = {};
                q.rect[0] = x; q.rect[1] = y; q.rect[2] = w; q.rect[3] = h;
                q.color = premultiplyPackedRgba8(rgba);
                q.material = (rad > 0.0f) ? static_cast<uint16_t>(DONG_QUAD_MAT_ROUNDED)
                                          : static_cast<uint16_t>(DONG_QUAD_MAT_SOLID);
                q.params[0] = rad;
                ++applied;
                break;
            }
            case gen::CMD_OVERLAY_CIRCLE: {
                float cx = 0, cy = 0, rad = 0;
                uint32_t rgba = 0;
                if (!r.readF32(cx) || !r.readF32(cy) || !r.readF32(rad) || !r.readU32(rgba)) {
                    flushBatch();
                    return applied;
                }
                if (rad > 0.0f) {
                    if (batch_count == 64u) flushBatch();
                    DongQuadInstance& q = batch[batch_count++];
                    q = {};
                    q.rect[0] = cx - rad; q.rect[1] = cy - rad;
                    q.rect[2] = rad * 2.0f; q.rect[3] = rad * 2.0f;
                    q.color = premultiplyPackedRgba8(rgba);
                    q.material = static_cast<uint16_t>(DONG_QUAD_MAT_ROUNDED);
                    q.params[0] = rad;
                }
                ++applied;
                break;
            }
            case gen::CMD_OVERLAY_TEXT: {
                float x = 0, y = 0, sz = 16.0f;
                uint32_t rgba = 0;
                uint16_t tlen = 0;
                std::string_view text;
                if (!r.readF32(x) || !r.readF32(y) || !r.readF32(sz) ||
                    !r.readU32(rgba) || !r.readU16(tlen) || !r.readStr(tlen, text)) {
                    flushBatch();
                    return applied;
                }
                flushBatch();
                v->impl.directDrawText(x, y, sz, rgba, text);
                ++applied;
                break;
            }
            default:
                DONG_LOG_WARN("[tsfg] Unknown DirectDraw scratch opcode 0x%02X at offset %zu", op, r.pos - 1u);
                flushBatch();
                return applied;
        }
    }
    flushBatch();
    return applied;
}

void TsfgScriptEngineV2::dong_host_fetch_start(uint32_t view_id,
                                               uint32_t req_id,
                                               std::string_view url) {
    const ViewEntry* ve = resolveView(view_id);
    const uint32_t vid = ve ? ve->id : view_id;
    const uint32_t host_req_id = next_host_fetch_id_++;
    active_fetches_[host_req_id] = ActiveFetchEntry{currentModuleId(), req_id, vid};

    if (fetch_cb_) {
        std::string url_str(url);
        fetch_cb_(public_handle_, vid, host_req_id, url_str.c_str(), fetch_ud_);
        return;
    }
    DongView* v = ve ? ve->view : nullptr;
    const std::string path = resolveScriptPath(v, url);
    std::vector<uint8_t> bytes;
    if (readBinaryFile(path, bytes)) {
        (void)completeFetch(host_req_id, 200, bytes.data(), bytes.size(), {});
    } else {
        (void)completeFetch(host_req_id, 404, nullptr, 0u, "file not found");
    }
}

void TsfgScriptEngineV2::dong_host_listen(uint32_t view_id,
                                          uint64_t node_id,
                                          std::string_view event_type,
                                          uint32_t listener_id,
                                          uint32_t phase_mask) {
    ViewEntry* ve = resolveView(view_id);
    if (!ve || !ve->view || event_type.empty()) return;

    const uint8_t eff_mask = (phase_mask != 0u)
                                 ? static_cast<uint8_t>(phase_mask & DONG_EVT_MASK_ALL)
                                 : static_cast<uint8_t>(DONG_EVT_MASK_TARGET | DONG_EVT_MASK_BUBBLE);

    uint64_t existing_core_lid = 0u;
    uint8_t existing_union_mask = 0u;
    for (const auto& e : listeners_) {
        if (e.view_id == ve->id && e.node_id == node_id && e.event_type == event_type) {
            existing_union_mask |= e.phase_mask;
            if (e.core_listener_id != 0u) existing_core_lid = e.core_listener_id;
        }
    }

    uint64_t core_lid = existing_core_lid;
    const DongUiEventKind kind = nameToUiEventKind(event_type);
    if (kind != DONG_EVT_NONE) {
        const DongNodeHandle h = (node_id != 0u) ? unpackNodeHandle(node_id)
                                                 : ve->view->impl.documentHandle();
        if (ve->view->impl.arena().isAlive(h)) {
            if (core_lid == 0u) {
                (void)ve->view->impl.addEventListener(h, kind, eff_mask, &core_lid);
            } else if ((existing_union_mask & eff_mask) != eff_mask) {
                const uint8_t new_union = static_cast<uint8_t>(existing_union_mask | eff_mask);
                uint64_t replacement_lid = 0u;
                if (ve->view->impl.addEventListener(h, kind, new_union, &replacement_lid) == DONG_RESULT_OK) {
                    (void)ve->view->impl.removeEventListener(h, core_lid);
                    core_lid = replacement_lid;
                    for (auto& e : listeners_) {
                        if (e.view_id == ve->id && e.node_id == node_id && e.event_type == event_type) {
                            e.core_listener_id = core_lid;
                        }
                    }
                }
            }
        }
    }

    ListenerEntry le{};
    le.module_id = currentModuleId();
    le.view_id = ve->id;
    le.node_id = node_id;
    le.event_type.assign(event_type.data(), event_type.size());
    le.listener_id = listener_id;
    le.core_listener_id = core_lid;
    le.phase_mask = eff_mask;
    listeners_.push_back(std::move(le));
}

void TsfgScriptEngineV2::dong_host_unlisten(uint32_t view_id,
                                            uint64_t node_id,
                                            std::string_view event_type,
                                            uint32_t listener_id) {
    ViewEntry* ve = resolveView(view_id);
    const uint32_t vid = ve ? ve->id : view_id;
    const uint64_t mod_id = currentModuleId();
    uint64_t removed_core_lid = 0u;
    std::string removed_ev_type;
    listeners_.erase(
        std::remove_if(listeners_.begin(), listeners_.end(),
                       [&](const ListenerEntry& e) {
                           const bool match =
                               e.module_id == mod_id &&
                               e.view_id == vid && e.node_id == node_id &&
                               e.listener_id == listener_id &&
                               (event_type.empty() || e.event_type == event_type);
                           if (match && e.core_listener_id != 0u) {
                               removed_core_lid = e.core_listener_id;
                               removed_ev_type = e.event_type;
                           }
                           return match;
                       }),
        listeners_.end());
    if (removed_core_lid != 0u && ve && ve->view) {
        bool still_used = false;
        for (const auto& e : listeners_) {
            if (e.view_id == vid && e.node_id == node_id && e.event_type == removed_ev_type) {
                still_used = true;
                break;
            }
        }
        if (!still_used) {
            const DongNodeHandle h = (node_id != 0u) ? unpackNodeHandle(node_id)
                                                     : ve->view->impl.documentHandle();
            (void)ve->view->impl.removeEventListener(h, removed_core_lid);
        }
    }
}

void TsfgScriptEngineV2::dong_host_timer_set(uint32_t view_id,
                                             uint32_t timer_id,
                                             double delay_ms,
                                             bool repeat) {
    ViewEntry* ve = resolveView(view_id);
    TimerEntry te{};
    te.module_id = currentModuleId();
    te.view_id = ve ? ve->id : view_id;
    te.timer_id = timer_id;
    te.interval_ms = std::max(0.0, delay_ms);
    te.fire_at_ms = clock_ms_ + te.interval_ms;
    te.repeat = repeat;
    timers_.push_back(te);
}

void TsfgScriptEngineV2::dong_host_timer_clear(uint32_t view_id, uint32_t timer_id) {
    const uint64_t mod_id = currentModuleId();
    const ViewEntry* ve = view_id != 0u ? resolveView(view_id) : nullptr;
    const uint32_t vid = ve ? ve->id : view_id;
    for (auto& t : timers_) {
        if (t.module_id == mod_id && t.timer_id == timer_id && (vid == 0u || t.view_id == vid)) {
            t.canceled = true;
        }
    }
}

void TsfgScriptEngineV2::dong_host_raf_request(uint32_t view_id, uint32_t raf_id) {
    ViewEntry* ve = resolveView(view_id);
    rafs_.push_back(RafEntry{currentModuleId(), ve ? ve->id : view_id, raf_id, false});
}

void TsfgScriptEngineV2::dong_host_raf_cancel(uint32_t view_id, uint32_t raf_id) {
    const uint64_t mod_id = currentModuleId();
    const ViewEntry* ve = view_id != 0u ? resolveView(view_id) : nullptr;
    const uint32_t vid = ve ? ve->id : view_id;
    for (auto& r : rafs_) {
        if (r.module_id == mod_id && r.raf_id == raf_id && (vid == 0u || r.view_id == vid)) {
            r.canceled = true;
        }
    }
}

void TsfgScriptEngineV2::dong_host_emit_event(uint32_t /*view_id*/,
                                              std::string_view event_name,
                                              std::string_view payload) {
    if (!host_event_cb_) return;
    std::string ev_str(event_name);
    std::string pay_str(payload);
    host_event_cb_(ev_str.c_str(), pay_str.c_str(), host_event_ud_);
}

} // namespace dong::script

// ============================================================================
// Public C11 API (`include/dong_script_v2.h`)
// ============================================================================

extern "C" {

DONG_API void dong_script_v2_set_default_heap_quota(size_t heap_bytes, size_t arena_bytes) {
    dong::script::TsfgScriptEngineV2::setDefaultHeapQuota(heap_bytes, arena_bytes);
}

DONG_API DongScriptEngineV2* dong_script_v2_create(DongView* primary_view,
                                                   const char* primary_view_name) {
    auto* eng = new (std::nothrow) DongScriptEngineV2(
        primary_view, primary_view_name ? std::string(primary_view_name) : std::string("main"));
    if (!eng || !eng->impl.isValid()) {
        delete eng;
        return nullptr;
    }
    return eng;
}

DONG_API void dong_script_v2_destroy(DongScriptEngineV2* engine) {
    delete engine;
}

DONG_API DongResult dong_script_v2_attach_view(DongScriptEngineV2* engine,
                                               DongView* view,
                                               const char* view_name,
                                               uint32_t* out_view_id) {
    if (!engine || !view) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.attachView(view, view_name ? std::string_view(view_name) : std::string_view{}, out_view_id);
}

DONG_API DongResult dong_script_v2_detach_view(DongScriptEngineV2* engine,
                                               DongView* view) {
    if (!engine || !view) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.detachView(view);
}

DONG_API DongResult dong_script_v2_set_allocator(DongScriptEngineV2* engine,
                                                 const DongTsfgAllocatorV2* allocator) {
    if (!engine) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.setAllocator(allocator);
}

DONG_API DongResult dong_script_v2_set_host_event_callback(DongScriptEngineV2* engine,
                                                           DongHostEventCallbackV2 cb,
                                                           void* user_data) {
    if (!engine) return DONG_RESULT_ERR_INVALID_ARG;
    engine->impl.setHostEventCallback(cb, user_data);
    return DONG_RESULT_OK;
}

DONG_API DongResult dong_script_v2_set_fetch_callback(DongScriptEngineV2* engine,
                                                      DongFetchCallbackV2 cb,
                                                      void* user_data) {
    if (!engine) return DONG_RESULT_ERR_INVALID_ARG;
    engine->impl.setFetchCallback(cb, user_data);
    return DONG_RESULT_OK;
}

DONG_API DongResult dong_script_v2_complete_fetch(DongScriptEngineV2* engine,
                                                  uint32_t req_id,
                                                  int32_t status,
                                                  const uint8_t* body_ptr,
                                                  size_t body_len,
                                                  const char* err_utf8) {
    if (!engine) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.completeFetch(
        req_id, status, body_ptr, body_len,
        err_utf8 ? std::string_view(err_utf8) : std::string_view{});
}

DONG_API DongResult dong_script_v2_load_scripts_from_view(DongScriptEngineV2* engine,
                                                          DongView* view) {
    if (!engine || !view) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.loadScriptsFromView(view);
}

DONG_API DongResult dong_script_v2_load_module(DongScriptEngineV2* engine,
                                               const char* module_path) {
    if (!engine || !module_path || !module_path[0]) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.loadModule(module_path);
}

DONG_API DongResult dong_script_v2_load_bytecode(DongScriptEngineV2* engine,
                                                 const char* module_name,
                                                 const uint8_t* ptr,
                                                 size_t len) {
    if (!engine || !ptr || len == 0u) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.loadBytecode(module_name ? module_name : "module", ptr, len);
}

DONG_API DongResult dong_script_v2_register_static_modules(const DongStaticTsfgModuleEntry* entries,
                                                             size_t count) {
    dong_tsfg_set_static_modules(entries, count);
    return DONG_RESULT_OK;
}

DONG_API DongResult dong_script_v2_load_static_module(DongScriptEngineV2* engine,
                                                      const char* module_slug) {
    if (!engine || !module_slug || !module_slug[0]) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.loadStaticModule(module_slug);
}

DONG_API uint32_t dong_script_v2_get_module_count(const DongScriptEngineV2* engine) {
    return engine ? engine->impl.getModuleCount() : 0u;
}

DONG_API DongScriptTierV2 dong_script_v2_get_loaded_tier(const DongScriptEngineV2* engine,
                                                         uint32_t module_index) {
    return engine ? engine->impl.getLoadedTier(module_index) : DONG_SCRIPT_TIER_NONE;
}

DONG_API DongResult dong_script_v2_hot_reload_bytecode(DongScriptEngineV2* engine,
                                                       const char* module_name,
                                                       const uint8_t* ptr,
                                                       size_t len) {
    if (!engine || !ptr || len == 0u) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.hotReloadBytecode(module_name ? module_name : "module", ptr, len);
}

DONG_API DongResult dong_script_v2_call(DongScriptEngineV2* engine,
                                        const char* export_name,
                                        const DongScriptArgV2* args,
                                        uint32_t argc,
                                        int64_t* out_i64_result) {
    if (!engine || !export_name) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.callExport(export_name, args, argc, out_i64_result);
}

DONG_API DongResult dong_script_v2_tick(DongScriptEngineV2* engine, float dt_ms) {
    if (!engine) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.tick(dt_ms);
}

DONG_API DongResult dong_script_v2_tick_view(DongScriptEngineV2* engine, DongView* view, float dt_ms) {
    if (!engine) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.tickView(view, dt_ms);
}

DONG_API DongResult dong_script_v2_set_tpak_public_key(DongScriptEngineV2* engine,
                                                       const uint8_t pubkey32[32]) {
    if (!engine) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.setTpakPublicKey(pubkey32);
}

DONG_API DongResult dong_script_v2_set_tpak_base_hash(DongScriptEngineV2* engine,
                                                      const uint8_t base_hash32[32]) {
    if (!engine) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.setTpakBaseHash(base_hash32);
}

DONG_API DongResult dong_script_v2_mount_tpak(DongScriptEngineV2* engine,
                                              const uint8_t* tpak_ptr,
                                              size_t tpak_len,
                                              uint64_t* out_epoch) {
    if (!engine) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.mountTpak(tpak_ptr, tpak_len, out_epoch);
}

DONG_API DongResult dong_script_v2_mount_tpak_file(DongScriptEngineV2* engine,
                                                   const char* tpak_path,
                                                   uint64_t* out_epoch) {
    if (!engine) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.mountTpakFile(tpak_path, out_epoch);
}

DONG_API DongResult dong_script_v2_rollback_tpak(DongScriptEngineV2* engine,
                                                 uint64_t* out_epoch) {
    if (!engine) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.rollbackTpak(out_epoch);
}

DONG_API DongResult dong_script_v2_get_tpak_status(const DongScriptEngineV2* engine,
                                                   DongTsfgTpakStatusV2* out_status) {
    if (!engine) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.getTpakStatus(out_status);
}

DONG_API DongBool dong_script_v2_has_pending_hot_reload(const DongScriptEngineV2* engine) {
    if (!engine) return DONG_FALSE;
    return engine->impl.hasPendingHotReload() ? DONG_TRUE : DONG_FALSE;
}

DONG_API DongResult dong_script_v2_commit_pending_hot_reload(DongScriptEngineV2* engine,
                                                             DongTsfgHotReloadStatsV2* out_stats) {
    if (!engine) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.commitPendingHotReload(out_stats);
}

DONG_API DongResult dong_script_v2_discard_pending_hot_reload(DongScriptEngineV2* engine) {
    if (!engine) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.discardPendingHotReload();
}

DONG_API uint64_t dong_script_v2_get_gc_alloc_count(const DongScriptEngineV2* engine) {
    return engine ? engine->impl.getGcAllocCount() : 0u;
}

DONG_API int32_t dong_script_v2_get_last_trap(const DongScriptEngineV2* engine) {
    return engine ? engine->impl.getLastTrap() : TSFG_TRAP_NONE;
}

DONG_API DongBool dong_script_v2_get_last_trap_info(const DongScriptEngineV2* engine,
                                                    DongTsfgTrapInfoV2* out_info) {
    if (!engine || !out_info) return DONG_FALSE;
    return engine->impl.getLastTrapInfo(out_info) ? DONG_TRUE : DONG_FALSE;
}

DONG_API DongResult dong_script_v2_get_last_error(const DongScriptEngineV2* engine,
                                                  char* out_buf,
                                                  size_t out_cap,
                                                  size_t* out_len) {
    if (!engine) return DONG_RESULT_ERR_INVALID_ARG;
    const std::string& err = engine->impl.getLastError();
    if (out_len) *out_len = err.size();
    if (out_buf && out_cap > 0u) {
        const size_t n = std::min(err.size(), out_cap - 1u);
        if (n > 0u) std::memcpy(out_buf, err.data(), n);
        out_buf[n] = '\0';
    }
    return (out_buf && out_cap <= err.size()) ? DONG_RESULT_ERR_BUFFER_TOO_SMALL : DONG_RESULT_OK;
}

DONG_API void dong_script_v2_clear_last_error(DongScriptEngineV2* engine) {
    if (engine) engine->impl.clearLastDiagnostics();
}

DONG_API DongResult dong_script_v2_export_profile_json(const DongScriptEngineV2* engine,
                                                       char* out_buf,
                                                       size_t out_cap,
                                                       size_t* out_len) {
    if (!engine) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.exportProfileJson(out_buf, out_cap, out_len);
}

} // extern "C"
