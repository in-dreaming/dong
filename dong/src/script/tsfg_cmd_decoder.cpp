#include "tsfg_cmd_decoder.hpp"

#include <algorithm>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "../core/log.h"
#include "script_engine.hpp"
#include "script_host_bridge.hpp"
#include "tsfg_cmd_protocol.h"

namespace dong::script {
namespace {

struct ByteCursor {
    const uint8_t* data = nullptr;
    size_t offset = 0;
    size_t len = 0;

    size_t remaining() const { return len - offset; }

    bool readU8(uint8_t& out) {
        if (remaining() < 1) return false;
        out = data[offset++];
        return true;
    }

    bool readU16(uint16_t& out) {
        if (remaining() < 2) return false;
        const uint8_t* p = data + offset;
        out = static_cast<uint16_t>(p[0]) |
              (static_cast<uint16_t>(p[1]) << 8);
        offset += 2;
        return true;
    }

    bool readU32(uint32_t& out) {
        if (remaining() < 4) return false;
        const uint8_t* p = data + offset;
        out = static_cast<uint32_t>(p[0]) |
              (static_cast<uint32_t>(p[1]) << 8) |
              (static_cast<uint32_t>(p[2]) << 16) |
              (static_cast<uint32_t>(p[3]) << 24);
        offset += 4;
        return true;
    }

    bool readU64(uint64_t& out) {
        if (remaining() < 8) return false;
        const uint8_t* p = data + offset;
        out = static_cast<uint64_t>(p[0]) |
              (static_cast<uint64_t>(p[1]) << 8) |
              (static_cast<uint64_t>(p[2]) << 16) |
              (static_cast<uint64_t>(p[3]) << 24) |
              (static_cast<uint64_t>(p[4]) << 32) |
              (static_cast<uint64_t>(p[5]) << 40) |
              (static_cast<uint64_t>(p[6]) << 48) |
              (static_cast<uint64_t>(p[7]) << 56);
        offset += 8;
        return true;
    }

    bool readF32(float& out) {
        uint32_t bits = 0;
        if (!readU32(bits)) return false;
        std::memcpy(&out, &bits, sizeof(float));
        return true;
    }

    bool readF64(double& out) {
        uint64_t bits = 0;
        if (!readU64(bits)) return false;
        std::memcpy(&out, &bits, sizeof(double));
        return true;
    }

    bool readBytes(size_t n, std::string_view& out) {
        if (n > remaining()) return false;
        out = std::string_view(reinterpret_cast<const char*>(data + offset), n);
        offset += n;
        return true;
    }
};

struct ScopedBatchStyles {
    std::vector<ScriptHostBridge*> bridges;

    void touch(ScriptHostBridge* br) {
        if (!br) return;
        if (std::find(bridges.begin(), bridges.end(), br) == bridges.end()) {
            br->beginStyleBatch();
            bridges.push_back(br);
        }
    }

    ~ScopedBatchStyles() {
        for (ScriptHostBridge* br : bridges) {
            br->endStyleBatch();
        }
    }
};

} // namespace

uint32_t executeTsfgCommandBuffer(ScriptHostBridge* bridge,
                                  const uint8_t* data,
                                  size_t len) {
    if (!bridge || !data || len == 0) {
        return 0;
    }

    ScopedBatchStyles batch_guard;
    batch_guard.touch(bridge);

    ScriptHostBridge* active_bridge = bridge;
    ScriptEngine* engine = bridge->getEngine();
    ByteCursor cur{data, 0, len};
    uint32_t executed = 0;

    while (cur.remaining() > 0) {
        if (engine && engine->rawEngine() && tsfg_rt_get_trap(engine->rawEngine()) != TSFG_TRAP_NONE) {
            return executed;
        }
        const size_t cmd_start = cur.offset;
        uint8_t opcode = 0;
        if (!cur.readU8(opcode)) {
            break;
        }

        switch (opcode) {
            case CMD_DOM_SET_TEXT: {
                uint64_t node_id = 0;
                uint32_t str_len = 0;
                std::string_view text;
                if (!cur.readU64(node_id) || !cur.readU32(str_len) ||
                    !cur.readBytes(str_len, text)) {
                    DONG_LOG_WARN("[TsfgCmdDecoder] Truncated CMD_DOM_SET_TEXT at offset=%zu", cmd_start);
                    return executed;
                }
                active_bridge->setNodeTextContent(node_id, text);
                ++executed;
                break;
            }

            case CMD_DOM_SET_VALUE: {
                uint64_t node_id = 0;
                uint32_t str_len = 0;
                std::string_view value;
                if (!cur.readU64(node_id) || !cur.readU32(str_len) ||
                    !cur.readBytes(str_len, value)) {
                    DONG_LOG_WARN("[TsfgCmdDecoder] Truncated CMD_DOM_SET_VALUE at offset=%zu", cmd_start);
                    return executed;
                }
                active_bridge->setNodeValue(node_id, value);
                ++executed;
                break;
            }

            case CMD_DOM_SET_STYLE: {
                uint64_t node_id = 0;
                uint16_t prop_len = 0;
                uint16_t val_len = 0;
                std::string_view prop;
                std::string_view val;
                if (!cur.readU64(node_id) || !cur.readU16(prop_len) || !cur.readU16(val_len) ||
                    !cur.readBytes(prop_len, prop) || !cur.readBytes(val_len, val)) {
                    DONG_LOG_WARN("[TsfgCmdDecoder] Truncated CMD_DOM_SET_STYLE at offset=%zu", cmd_start);
                    return executed;
                }
                active_bridge->styleSet(node_id, prop, val);
                ++executed;
                break;
            }

            case CMD_DOM_SET_ATTR: {
                uint64_t node_id = 0;
                uint16_t name_len = 0;
                uint16_t val_len = 0;
                std::string_view name;
                std::string_view val;
                if (!cur.readU64(node_id) || !cur.readU16(name_len) || !cur.readU16(val_len) ||
                    !cur.readBytes(name_len, name) || !cur.readBytes(val_len, val)) {
                    DONG_LOG_WARN("[TsfgCmdDecoder] Truncated CMD_DOM_SET_ATTR at offset=%zu", cmd_start);
                    return executed;
                }
                active_bridge->setNodeAttribute(node_id, name, val);
                ++executed;
                break;
            }

            case CMD_DOM_REMOVE_ATTR: {
                uint64_t node_id = 0;
                uint16_t name_len = 0;
                std::string_view name;
                if (!cur.readU64(node_id) || !cur.readU16(name_len) ||
                    !cur.readBytes(name_len, name)) {
                    DONG_LOG_WARN("[TsfgCmdDecoder] Truncated CMD_DOM_REMOVE_ATTR at offset=%zu", cmd_start);
                    return executed;
                }
                active_bridge->removeNodeAttribute(node_id, name);
                ++executed;
                break;
            }

            case CMD_DOM_CLASS_OP: {
                uint64_t node_id = 0;
                uint8_t op = 0;
                uint16_t cls_len = 0;
                std::string_view cls;
                if (!cur.readU64(node_id) || !cur.readU8(op) || !cur.readU16(cls_len) ||
                    !cur.readBytes(cls_len, cls)) {
                    DONG_LOG_WARN("[TsfgCmdDecoder] Truncated CMD_DOM_CLASS_OP at offset=%zu", cmd_start);
                    return executed;
                }
                if (op == DONG_CLASS_OP_ADD) {
                    active_bridge->classAdd(node_id, cls);
                } else if (op == DONG_CLASS_OP_REMOVE) {
                    active_bridge->classRemove(node_id, cls);
                } else if (op == DONG_CLASS_OP_TOGGLE) {
                    active_bridge->classToggle(node_id, cls);
                }
                ++executed;
                break;
            }

            case CMD_DOM_SET_BOOL: {
                uint64_t node_id = 0;
                uint8_t prop = 0;
                uint8_t val = 0;
                if (!cur.readU64(node_id) || !cur.readU8(prop) || !cur.readU8(val)) {
                    DONG_LOG_WARN("[TsfgCmdDecoder] Truncated CMD_DOM_SET_BOOL at offset=%zu", cmd_start);
                    return executed;
                }
                if (prop == DONG_BOOL_SET_CHECKED) {
                    active_bridge->setNodeChecked(node_id, val != 0);
                } else if (prop == DONG_BOOL_SET_DISABLED) {
                    active_bridge->setNodeDisabled(node_id, val != 0);
                }
                ++executed;
                break;
            }

            case CMD_DOM_APPEND: {
                uint64_t parent_id = 0;
                uint64_t child_id = 0;
                if (!cur.readU64(parent_id) || !cur.readU64(child_id)) {
                    DONG_LOG_WARN("[TsfgCmdDecoder] Truncated CMD_DOM_APPEND at offset=%zu", cmd_start);
                    return executed;
                }
                active_bridge->appendChild(parent_id, child_id);
                ++executed;
                break;
            }

            case CMD_DOM_INSERT_BEFORE: {
                uint64_t parent_id = 0;
                uint64_t new_id = 0;
                uint64_t ref_id = 0;
                if (!cur.readU64(parent_id) || !cur.readU64(new_id) || !cur.readU64(ref_id)) {
                    DONG_LOG_WARN("[TsfgCmdDecoder] Truncated CMD_DOM_INSERT_BEFORE at offset=%zu", cmd_start);
                    return executed;
                }
                active_bridge->insertBefore(parent_id, new_id, ref_id);
                ++executed;
                break;
            }

            case CMD_DOM_REMOVE: {
                uint64_t node_id = 0;
                if (!cur.readU64(node_id)) {
                    DONG_LOG_WARN("[TsfgCmdDecoder] Truncated CMD_DOM_REMOVE at offset=%zu", cmd_start);
                    return executed;
                }
                active_bridge->removeNode(node_id);
                ++executed;
                break;
            }

            case CMD_DOM_SCROLL: {
                uint64_t node_id = 0;
                float scroll_top = 0.0f;
                float scroll_left = 0.0f;
                if (!cur.readU64(node_id) || !cur.readF32(scroll_top) || !cur.readF32(scroll_left)) {
                    DONG_LOG_WARN("[TsfgCmdDecoder] Truncated CMD_DOM_SCROLL at offset=%zu", cmd_start);
                    return executed;
                }
                active_bridge->setScrollTop(node_id, static_cast<double>(scroll_top));
                active_bridge->setScrollLeft(node_id, static_cast<double>(scroll_left));
                ++executed;
                break;
            }

            case CMD_DOM_SET_INNER_HTML: {
                uint64_t node_id = 0;
                uint32_t html_len = 0;
                std::string_view html;
                if (!cur.readU64(node_id) || !cur.readU32(html_len) ||
                    !cur.readBytes(html_len, html)) {
                    DONG_LOG_WARN("[TsfgCmdDecoder] Truncated CMD_DOM_SET_INNER_HTML at offset=%zu", cmd_start);
                    return executed;
                }
                active_bridge->setNodeInnerHTML(node_id, html);
                ++executed;
                break;
            }

            case CMD_DOM_ACTION: {
                uint64_t node_id = 0;
                uint8_t action = 0;
                if (!cur.readU64(node_id) || !cur.readU8(action)) {
                    DONG_LOG_WARN("[TsfgCmdDecoder] Truncated CMD_DOM_ACTION at offset=%zu", cmd_start);
                    return executed;
                }
                switch (action) {
                    case DONG_DOM_ACTION_FOCUS: active_bridge->focusNode(node_id); break;
                    case DONG_DOM_ACTION_BLUR: active_bridge->blurNode(node_id); break;
                    case DONG_DOM_ACTION_CLICK: active_bridge->clickNode(node_id); break;
                    case DONG_DOM_ACTION_DIALOG_SHOW: active_bridge->dialogShow(node_id); break;
                    case DONG_DOM_ACTION_DIALOG_SHOW_MODAL: active_bridge->dialogShowModal(node_id); break;
                    case DONG_DOM_ACTION_DIALOG_CLOSE: active_bridge->dialogClose(node_id); break;
                    default: break;
                }
                ++executed;
                break;
            }

            case CMD_DOM_CREATE_ELEMENT: {
                uint64_t client_node_id = 0;
                uint16_t tag_len = 0;
                std::string_view tag;
                if (!cur.readU64(client_node_id) || !cur.readU16(tag_len) ||
                    !cur.readBytes(tag_len, tag)) {
                    DONG_LOG_WARN("[TsfgCmdDecoder] Truncated CMD_DOM_CREATE_ELEMENT at offset=%zu", cmd_start);
                    return executed;
                }
                active_bridge->createElementWithId(client_node_id, tag);
                ++executed;
                break;
            }

            case CMD_DOM_CREATE_TEXT: {
                uint64_t client_node_id = 0;
                uint32_t text_len = 0;
                std::string_view text;
                if (!cur.readU64(client_node_id) || !cur.readU32(text_len) ||
                    !cur.readBytes(text_len, text)) {
                    DONG_LOG_WARN("[TsfgCmdDecoder] Truncated CMD_DOM_CREATE_TEXT at offset=%zu", cmd_start);
                    return executed;
                }
                active_bridge->createTextNodeWithId(client_node_id, text);
                ++executed;
                break;
            }

            case CMD_SCENE_SET_TRANSFORM: {
                uint32_t scene_id = 0;
                float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f, rot = 0.0f, opacity = 1.0f;
                if (!cur.readU32(scene_id) || !cur.readF32(x) || !cur.readF32(y) ||
                    !cur.readF32(w) || !cur.readF32(h) || !cur.readF32(rot) ||
                    !cur.readF32(opacity)) {
                    DONG_LOG_WARN("[TsfgCmdDecoder] Truncated CMD_SCENE_SET_TRANSFORM at offset=%zu", cmd_start);
                    return executed;
                }
                active_bridge->scene().setTransform(scene_id, x, y, w, h, rot, opacity);
                ++executed;
                break;
            }

            case CMD_SCENE_SET_COLOR: {
                uint32_t scene_id = 0;
                uint32_t rgba = 0;
                if (!cur.readU32(scene_id) || !cur.readU32(rgba)) {
                    DONG_LOG_WARN("[TsfgCmdDecoder] Truncated CMD_SCENE_SET_COLOR at offset=%zu", cmd_start);
                    return executed;
                }
                active_bridge->scene().setColor(scene_id, rgba);
                ++executed;
                break;
            }

            case CMD_SCENE_REMOVE: {
                uint32_t scene_id = 0;
                if (!cur.readU32(scene_id)) {
                    DONG_LOG_WARN("[TsfgCmdDecoder] Truncated CMD_SCENE_REMOVE at offset=%zu", cmd_start);
                    return executed;
                }
                active_bridge->scene().removeNode(scene_id);
                ++executed;
                break;
            }

            case CMD_SCENE_CLEAR: {
                active_bridge->scene().clear();
                ++executed;
                break;
            }

            case CMD_SCENE_SET_VISIBLE: {
                uint32_t scene_id = 0;
                uint8_t visible = 0;
                if (!cur.readU32(scene_id) || !cur.readU8(visible)) {
                    DONG_LOG_WARN("[TsfgCmdDecoder] Truncated CMD_SCENE_SET_VISIBLE at offset=%zu", cmd_start);
                    return executed;
                }
                active_bridge->scene().setVisible(scene_id, visible != 0);
                ++executed;
                break;
            }

            case CMD_SCENE_ADD: {
                uint32_t client_scene_id = 0;
                uint8_t kind = 0;
                uint32_t parent_id = 0;
                uint16_t name_len = 0;
                std::string_view name;
                if (!cur.readU32(client_scene_id) || !cur.readU8(kind) ||
                    !cur.readU32(parent_id) || !cur.readU16(name_len) ||
                    !cur.readBytes(name_len, name)) {
                    DONG_LOG_WARN("[TsfgCmdDecoder] Truncated CMD_SCENE_ADD at offset=%zu", cmd_start);
                    return executed;
                }
                active_bridge->scene().addNodeWithId(
                    client_scene_id, static_cast<uint32_t>(kind), parent_id, name);
                ++executed;
                break;
            }

            case CMD_OVERLAY_CLEAR: {
                active_bridge->overlay().clearOverlay();
                ++executed;
                break;
            }

            case CMD_OVERLAY_RECT: {
                float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f, radius = 0.0f;
                uint32_t rgba = 0;
                if (!cur.readF32(x) || !cur.readF32(y) || !cur.readF32(w) ||
                    !cur.readF32(h) || !cur.readF32(radius) || !cur.readU32(rgba)) {
                    DONG_LOG_WARN("[TsfgCmdDecoder] Truncated CMD_OVERLAY_RECT at offset=%zu", cmd_start);
                    return executed;
                }
                active_bridge->overlay().drawRectFast(x, y, w, h, radius, rgba);
                ++executed;
                break;
            }

            case CMD_OVERLAY_CIRCLE: {
                float cx = 0.0f, cy = 0.0f, r = 0.0f;
                uint32_t rgba = 0;
                if (!cur.readF32(cx) || !cur.readF32(cy) || !cur.readF32(r) ||
                    !cur.readU32(rgba)) {
                    DONG_LOG_WARN("[TsfgCmdDecoder] Truncated CMD_OVERLAY_CIRCLE at offset=%zu", cmd_start);
                    return executed;
                }
                active_bridge->overlay().drawCircleFast(cx, cy, r, rgba);
                ++executed;
                break;
            }

            case CMD_OVERLAY_TEXT: {
                float x = 0.0f, y = 0.0f, size = 0.0f;
                uint32_t rgba = 0;
                uint16_t text_len = 0;
                std::string_view text;
                if (!cur.readF32(x) || !cur.readF32(y) || !cur.readF32(size) ||
                    !cur.readU32(rgba) || !cur.readU16(text_len) ||
                    !cur.readBytes(text_len, text)) {
                    DONG_LOG_WARN("[TsfgCmdDecoder] Truncated CMD_OVERLAY_TEXT at offset=%zu", cmd_start);
                    return executed;
                }
                active_bridge->overlay().renderTextFast(x, y, size, rgba, text);
                ++executed;
                break;
            }

            case CMD_HOST_LISTEN: {
                uint64_t node_id = 0;
                uint32_t listener_id = 0;
                uint16_t type_len = 0;
                std::string_view ev_type;
                if (!cur.readU64(node_id) || !cur.readU32(listener_id) ||
                    !cur.readU16(type_len) || !cur.readBytes(type_len, ev_type)) {
                    DONG_LOG_WARN("[TsfgCmdDecoder] Truncated CMD_HOST_LISTEN at offset=%zu", cmd_start);
                    return executed;
                }
                active_bridge->addEventListener(node_id, std::string(ev_type), listener_id);
                ++executed;
                break;
            }

            case CMD_HOST_UNLISTEN: {
                uint64_t node_id = 0;
                uint32_t listener_id = 0;
                uint16_t type_len = 0;
                std::string_view ev_type;
                if (!cur.readU64(node_id) || !cur.readU32(listener_id) ||
                    !cur.readU16(type_len) || !cur.readBytes(type_len, ev_type)) {
                    DONG_LOG_WARN("[TsfgCmdDecoder] Truncated CMD_HOST_UNLISTEN at offset=%zu", cmd_start);
                    return executed;
                }
                active_bridge->removeEventListener(node_id, std::string(ev_type), listener_id);
                ++executed;
                break;
            }

            case CMD_HOST_TIMER_SET: {
                uint32_t timer_id = 0;
                double delay_ms = 0.0;
                uint8_t repeat = 0;
                if (!cur.readU32(timer_id) || !cur.readF64(delay_ms) || !cur.readU8(repeat)) {
                    DONG_LOG_WARN("[TsfgCmdDecoder] Truncated CMD_HOST_TIMER_SET at offset=%zu", cmd_start);
                    return executed;
                }
                active_bridge->setTimer(timer_id, delay_ms, repeat != 0);
                ++executed;
                break;
            }

            case CMD_HOST_TIMER_CLEAR: {
                uint32_t timer_id = 0;
                if (!cur.readU32(timer_id)) {
                    DONG_LOG_WARN("[TsfgCmdDecoder] Truncated CMD_HOST_TIMER_CLEAR at offset=%zu", cmd_start);
                    return executed;
                }
                active_bridge->clearTimer(timer_id);
                ++executed;
                break;
            }

            case CMD_HOST_RAF_REQUEST: {
                uint32_t raf_id = 0;
                if (!cur.readU32(raf_id)) {
                    DONG_LOG_WARN("[TsfgCmdDecoder] Truncated CMD_HOST_RAF_REQUEST at offset=%zu", cmd_start);
                    return executed;
                }
                active_bridge->requestAnimationFrame(raf_id);
                ++executed;
                break;
            }

            case CMD_HOST_RAF_CANCEL: {
                uint32_t raf_id = 0;
                if (!cur.readU32(raf_id)) {
                    DONG_LOG_WARN("[TsfgCmdDecoder] Truncated CMD_HOST_RAF_CANCEL at offset=%zu", cmd_start);
                    return executed;
                }
                active_bridge->cancelAnimationFrame(raf_id);
                ++executed;
                break;
            }

            case CMD_HOST_VIEW_SELECT: {
                uint32_t view_id = 0;
                if (!cur.readU32(view_id)) {
                    DONG_LOG_WARN("[TsfgCmdDecoder] Truncated CMD_HOST_VIEW_SELECT at offset=%zu", cmd_start);
                    return executed;
                }
                if (engine) {
                    if (ScriptHostBridge* target_bridge = engine->getViewBridge(view_id)) {
                        active_bridge = target_bridge;
                        batch_guard.touch(active_bridge);
                    } else {
                        DONG_LOG_WARN("[TsfgCmdDecoder] CMD_HOST_VIEW_SELECT unknown viewId=%u", view_id);
                    }
                }
                ++executed;
                break;
            }

            case CMD_HOST_FETCH_START: {
                uint32_t req_id = 0;
                uint16_t url_len = 0;
                std::string_view url;
                if (!cur.readU32(req_id) || !cur.readU16(url_len) ||
                    !cur.readBytes(url_len, url)) {
                    DONG_LOG_WARN("[TsfgCmdDecoder] Truncated CMD_HOST_FETCH_START at offset=%zu", cmd_start);
                    return executed;
                }
                active_bridge->startFetch(req_id, std::string(url.data(), url.size()));
                ++executed;
                break;
            }

            default:
                DONG_LOG_WARN("[TsfgCmdDecoder] Unknown opcode 0x%02X at offset=%zu (executed=%u)",
                              static_cast<unsigned int>(opcode), cmd_start, executed);
                return executed;
        }
    }

    return executed;
}

} // namespace dong::script
