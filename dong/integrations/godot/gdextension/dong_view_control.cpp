// SPDX-License-Identifier: MIT
#include "dong_view_control.hpp"

#include "dong_context_singleton.hpp"
#include "dong_filesystem_bridge.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include <godot_cpp/classes/display_server.hpp>
#include <godot_cpp/classes/engine.hpp>
#include <godot_cpp/classes/input_event_key.hpp>
#include <godot_cpp/classes/input_event_mouse_button.hpp>
#include <godot_cpp/classes/input_event_mouse_motion.hpp>
#include <godot_cpp/classes/project_settings.hpp>
#include <godot_cpp/classes/window.hpp>
#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/variant/rect2.hpp>
#include <godot_cpp/variant/utility_functions.hpp>

namespace dong::godot_ext {

DongViewControl::DongViewControl() {
    set_focus_mode(FOCUS_ALL);
    set_mouse_filter(MOUSE_FILTER_PASS);
}

DongViewControl::~DongViewControl() {
    destroy_engine();
}

void DongViewControl::_bind_methods() {
    using namespace godot;

    ClassDB::bind_method(D_METHOD("set_html_path", "path"), &DongViewControl::set_html_path);
    ClassDB::bind_method(D_METHOD("get_html_path"), &DongViewControl::get_html_path);
    ADD_PROPERTY(PropertyInfo(Variant::STRING, "html_path", PROPERTY_HINT_FILE, "*.html,*.htm"),
                 "set_html_path", "get_html_path");

    ClassDB::bind_method(D_METHOD("set_tsfg_module_path", "path"), &DongViewControl::set_tsfg_module_path);
    ClassDB::bind_method(D_METHOD("get_tsfg_module_path"), &DongViewControl::get_tsfg_module_path);
    ADD_PROPERTY(PropertyInfo(Variant::STRING, "tsfg_module_path", PROPERTY_HINT_FILE, "*.tbc,*.so,*.dll,*.dylib"),
                 "set_tsfg_module_path", "get_tsfg_module_path");

    ClassDB::bind_method(D_METHOD("set_resource_root", "root"), &DongViewControl::set_resource_root);
    ClassDB::bind_method(D_METHOD("get_resource_root"), &DongViewControl::get_resource_root);
    ADD_PROPERTY(PropertyInfo(Variant::STRING, "resource_root", PROPERTY_HINT_DIR),
                 "set_resource_root", "get_resource_root");

    ClassDB::bind_method(D_METHOD("set_auto_load", "enabled"), &DongViewControl::set_auto_load);
    ClassDB::bind_method(D_METHOD("get_auto_load"), &DongViewControl::get_auto_load);
    ADD_PROPERTY(PropertyInfo(Variant::BOOL, "auto_load"), "set_auto_load", "get_auto_load");

    ClassDB::bind_method(D_METHOD("set_transparent_passthrough", "enabled"), &DongViewControl::set_transparent_passthrough);
    ClassDB::bind_method(D_METHOD("get_transparent_passthrough"), &DongViewControl::get_transparent_passthrough);
    ADD_PROPERTY(PropertyInfo(Variant::BOOL, "transparent_passthrough"),
                 "set_transparent_passthrough", "get_transparent_passthrough");

    ClassDB::bind_method(D_METHOD("set_dpi_scale_aware", "enabled"), &DongViewControl::set_dpi_scale_aware);
    ClassDB::bind_method(D_METHOD("get_dpi_scale_aware"), &DongViewControl::get_dpi_scale_aware);
    ADD_PROPERTY(PropertyInfo(Variant::BOOL, "dpi_scale_aware"), "set_dpi_scale_aware", "get_dpi_scale_aware");

    ClassDB::bind_method(D_METHOD("load_html_file", "path"), &DongViewControl::load_html_file);
    ClassDB::bind_method(D_METHOD("load_html", "html", "base_root"),
                         &DongViewControl::load_html, DEFVAL(String()));
    ClassDB::bind_method(D_METHOD("load_tsfg_module", "module_path"), &DongViewControl::load_tsfg_module);
    ClassDB::bind_method(D_METHOD("call_tsfg", "export_name", "args"),
                         &DongViewControl::call_tsfg, DEFVAL(Array()));
    ClassDB::bind_method(D_METHOD("share_script_from", "other", "view_name"),
                         &DongViewControl::share_script_from);
    ClassDB::bind_method(D_METHOD("emit_tsfg_event", "event_name", "payload"),
                         &DongViewControl::emit_tsfg_event);

    ClassDB::bind_method(D_METHOD("get_devtools_stats"), &DongViewControl::get_devtools_stats);
    ClassDB::bind_method(D_METHOD("hit_test_node", "pos"), &DongViewControl::hit_test_node);
    ClassDB::bind_method(D_METHOD("inspect_node_json", "node_id"), &DongViewControl::inspect_node_json);
    ClassDB::bind_method(D_METHOD("set_node_inline_style", "node_id", "prop", "value"),
                         &DongViewControl::set_node_inline_style);
    ClassDB::bind_method(D_METHOD("get_gc_alloc_count"), &DongViewControl::get_gc_alloc_count);
    ClassDB::bind_method(D_METHOD("get_last_tsfg_trap"), &DongViewControl::get_last_tsfg_trap);
    ClassDB::bind_method(D_METHOD("get_last_tsfg_error"), &DongViewControl::get_last_tsfg_error);

    ADD_SIGNAL(MethodInfo("tsfg_event",
                          PropertyInfo(Variant::STRING, "event_name"),
                          PropertyInfo(Variant::NIL, "payload")));
}

float DongViewControl::compute_dpi_scale() const {
    // Godot Control coordinates are already CSS-equivalent logical pixels; Godot's Viewport
    // and TextServer handle HiDPI physical pixel rasterization natively without shrinking CSS layout.
    return 1.0f;
}

void DongViewControl::on_host_event_trampoline(
    const char* event_name,
    const char* payload_utf8,
    void* user_data
) {
    auto* self = static_cast<DongViewControl*>(user_data);
    if (!self || !event_name || !event_name[0]) return;
    self->emit_tsfg_event(
        godot::String::utf8(event_name),
        godot::String::utf8(payload_utf8 ? payload_utf8 : ""));
}

bool DongViewControl::ensure_engine() {
    if (engine_ != nullptr) return true;

    dong_context_t* shared_ctx = DongContextSingleton::acquire();
    context_acquired_ = (shared_ctx != nullptr);

    current_dpi_scale_ = compute_dpi_scale();
    const godot::Vector2 sz = get_size();
    const uint32_t w = std::max<uint32_t>(1u, static_cast<uint32_t>(std::round(sz.x * current_dpi_scale_)));
    const uint32_t h = std::max<uint32_t>(1u, static_cast<uint32_t>(std::round(sz.y * current_dpi_scale_)));

    dong_engine_desc_t desc{};
    desc.api_version = DONG_API_VERSION;
    desc.plugin_api_version = DONG_PLUGIN_API_VERSION;
    desc.width = (w > 1u) ? w : 800u;
    desc.height = (h > 1u) ? h : 600u;
    desc.context = shared_ctx;

    const dong_result_t rc = dong_engine_create(&desc, &engine_);
    if (rc != DONG_OK || engine_ == nullptr) {
        godot::UtilityFunctions::push_error(
            "[DongGodot] dong_engine_create failed (rc=", static_cast<int32_t>(rc), ")");
        if (context_acquired_) {
            DongContextSingleton::release();
            context_acquired_ = false;
        }
        return false;
    }

    last_width_ = desc.width;
    last_height_ = desc.height;
    dong_engine_set_host_event_callback(engine_, &DongViewControl::on_host_event_trampoline, this);
    if (!resource_root_.is_empty()) {
        const godot::CharString root_utf8 = resource_root_.utf8();
        dong_engine_set_resource_root(engine_, root_utf8.get_data());
    }
    return true;
}

void DongViewControl::destroy_engine() {
    renderer_.clear();
    if (engine_ != nullptr) {
        dong_engine_set_host_event_callback(engine_, nullptr, nullptr);
        dong_engine_destroy(engine_);
        engine_ = nullptr;
    }
    if (context_acquired_) {
        DongContextSingleton::release();
        context_acquired_ = false;
    }
    last_width_ = 0u;
    last_height_ = 0u;
}

void DongViewControl::sync_viewport_size() {
    if (!engine_) return;
    current_dpi_scale_ = compute_dpi_scale();
    const godot::Vector2 sz = get_size();
    const uint32_t w = std::max<uint32_t>(1u, static_cast<uint32_t>(std::round(sz.x * current_dpi_scale_)));
    const uint32_t h = std::max<uint32_t>(1u, static_cast<uint32_t>(std::round(sz.y * current_dpi_scale_)));
    if (w != last_width_ || h != last_height_) {
        last_width_ = w;
        last_height_ = h;
        dong_engine_resize(engine_, w, h);
    }
}

void DongViewControl::_ready() {
    if (godot::Engine::get_singleton()->is_editor_hint()) {
        return;
    }
    if (!ensure_engine()) return;
    sync_viewport_size();
    if (auto_load_) {
        if (!html_path_.is_empty()) {
            load_html_file(html_path_);
        }
        if (!tsfg_module_path_.is_empty()) {
            load_tsfg_module(tsfg_module_path_);
        }
    }
    set_process(true);
}

void DongViewControl::_notification(int p_what) {
    switch (p_what) {
        case NOTIFICATION_ENTER_TREE:
            if (!godot::Engine::get_singleton()->is_editor_hint() && engine_ == nullptr && is_node_ready()) {
                if (ensure_engine()) {
                    sync_viewport_size();
                    if (!html_path_.is_empty()) {
                        load_html_file(html_path_);
                    } else if (!inline_html_.is_empty()) {
                        load_html(inline_html_, inline_base_root_);
                    }
                    if (!tsfg_module_path_.is_empty()) {
                        load_tsfg_module(tsfg_module_path_);
                    }
                }
            }
            break;
        case NOTIFICATION_RESIZED:
            sync_viewport_size();
            queue_redraw();
            break;
        case NOTIFICATION_MOUSE_EXIT:
            if (engine_) {
                dong_engine_send_mouse_move(engine_, -1, -1);
                set_default_cursor_shape(CURSOR_ARROW);
                queue_redraw();
            }
            break;
        case NOTIFICATION_EXIT_TREE:
            destroy_engine();
            break;
        default:
            break;
    }
}

void DongViewControl::_process(double /*delta*/) {
    if (!engine_) return;
    sync_viewport_size();
    dong_engine_tick(engine_);
    queue_redraw();
}

void DongViewControl::_draw() {
    if (!engine_) return;
    const float inv_scale = (current_dpi_scale_ > 0.01f) ? (1.0f / current_dpi_scale_) : 1.0f;
    renderer_.render(get_canvas_item(), engine_, inv_scale);
}

bool DongViewControl::_has_point(const godot::Vector2& p_point) const {
    const godot::Rect2 bounds(godot::Vector2(0.0f, 0.0f), get_size());
    if (!bounds.has_point(p_point)) {
        return false;
    }
    if (transparent_passthrough_ && engine_ != nullptr) {
        return hit_test_node(p_point) > 0;
    }
    return true;
}

void DongViewControl::set_html_path(const godot::String& path) { html_path_ = path; }
godot::String DongViewControl::get_html_path() const { return html_path_; }

void DongViewControl::set_tsfg_module_path(const godot::String& path) { tsfg_module_path_ = path; }
godot::String DongViewControl::get_tsfg_module_path() const { return tsfg_module_path_; }

void DongViewControl::set_resource_root(const godot::String& root) {
    resource_root_ = root;
    if (engine_ && !root.is_empty()) {
        const godot::CharString u = root.utf8();
        dong_engine_set_resource_root(engine_, u.get_data());
    }
}
godot::String DongViewControl::get_resource_root() const { return resource_root_; }

void DongViewControl::set_auto_load(bool enabled) { auto_load_ = enabled; }
bool DongViewControl::get_auto_load() const { return auto_load_; }

void DongViewControl::set_transparent_passthrough(bool enabled) { transparent_passthrough_ = enabled; }
bool DongViewControl::get_transparent_passthrough() const { return transparent_passthrough_; }

void DongViewControl::set_dpi_scale_aware(bool enabled) { dpi_scale_aware_ = enabled; }
bool DongViewControl::get_dpi_scale_aware() const { return dpi_scale_aware_; }

bool DongViewControl::load_html_file(const godot::String& path) {
    if (!ensure_engine()) return false;
    std::string html_utf8;
    if (!DongFileSystemBridge::read_file_utf8(path, html_utf8)) {
        godot::UtilityFunctions::push_error("[DongGodot] Failed to read HTML file: ", path);
        return false;
    }
    html_path_ = path;
    inline_html_ = godot::String();
    inline_base_root_ = godot::String();
    const godot::String base_dir = path.get_base_dir();
    if (!base_dir.is_empty()) {
        set_resource_root(base_dir);
    }
    const dong_result_t rc = dong_engine_load_html(engine_, html_utf8.c_str());
    if (rc != DONG_OK) {
        godot::UtilityFunctions::push_error("[DongGodot] dong_engine_load_html failed for: ", path);
        return false;
    }
    dong_engine_tick(engine_);
    queue_redraw();
    return true;
}

bool DongViewControl::load_html(const godot::String& html, const godot::String& base_root) {
    if (!ensure_engine()) return false;
    html_path_ = godot::String();
    inline_html_ = html;
    inline_base_root_ = base_root;
    if (!base_root.is_empty()) {
        set_resource_root(base_root);
    }
    const godot::CharString html_utf8 = html.utf8();
    const dong_result_t rc = dong_engine_load_html(engine_, html_utf8.get_data());
    if (rc != DONG_OK) {
        return false;
    }
    dong_engine_tick(engine_);
    queue_redraw();
    return true;
}

bool DongViewControl::load_tsfg_module(const godot::String& module_path) {
    if (!ensure_engine()) return false;
    tsfg_module_path_ = module_path;

    // For `.tbc` modules inside `res://` / `.pck`, read bytes via FileAccess and load from memory
    // so exported Godot `.pck` packages work identically to loose filesystem files.
    const godot::String lower = module_path.to_lower();
    if (lower.ends_with(".tbc")) {
        godot::PackedByteArray bytes;
        if (!DongFileSystemBridge::read_file_bytes(module_path, bytes) || bytes.is_empty()) {
            godot::UtilityFunctions::push_error("[DongGodot] Failed to read .tbc module: ", module_path);
            return false;
        }
        const godot::CharString name_utf8 = module_path.utf8();
        const dong_result_t rc = dong_engine_load_tsfg_bytecode(
            engine_,
            name_utf8.get_data(),
            bytes.ptr(),
            static_cast<size_t>(bytes.size()));
        if (rc != DONG_OK) {
            godot::UtilityFunctions::push_error("[DongGodot] dong_engine_load_tsfg_bytecode failed: ", module_path);
            return false;
        }
        queue_redraw();
        return true;
    }

    // Native AOT `.so` / `.dll` / `.dylib` module path: resolve `res://` / `user://` to OS path.
    godot::String resolved_path = module_path;
    if (resolved_path.begins_with("res://") || resolved_path.begins_with("user://")) {
        if (godot::ProjectSettings* ps = godot::ProjectSettings::get_singleton()) {
            resolved_path = ps->globalize_path(resolved_path);
        }
    }
    const godot::CharString path_utf8 = resolved_path.utf8();
    const dong_result_t rc = dong_engine_load_tsfg_module(engine_, path_utf8.get_data());
    if (rc != DONG_OK) {
        godot::UtilityFunctions::push_error("[DongGodot] dong_engine_load_tsfg_module failed: ", module_path);
        return false;
    }
    queue_redraw();
    return true;
}

int64_t DongViewControl::call_tsfg(const godot::String& export_name, const godot::Array& args) {
    if (!engine_ || export_name.is_empty()) return 0;

    const int64_t argc = args.size();
    std::vector<dong_script_arg_t> c_args(static_cast<size_t>(argc));
    std::vector<godot::CharString> owned_strings;
    owned_strings.reserve(static_cast<size_t>(argc));

    for (int64_t i = 0; i < argc; ++i) {
        const godot::Variant& v = args[i];
        dong_script_arg_t& dst = c_args[static_cast<size_t>(i)];
        switch (v.get_type()) {
            case godot::Variant::BOOL:
                dst.kind = DONG_SCRIPT_ARG_BOOL;
                dst.bool_val = static_cast<bool>(v) ? 1 : 0;
                break;
            case godot::Variant::INT: {
                const int64_t iv = static_cast<int64_t>(v);
                if (iv >= INT32_MIN && iv <= INT32_MAX) {
                    dst.kind = DONG_SCRIPT_ARG_I32;
                    dst.i32_val = static_cast<int32_t>(iv);
                } else {
                    dst.kind = DONG_SCRIPT_ARG_I64;
                    dst.i64_val = iv;
                }
                break;
            }
            case godot::Variant::FLOAT:
                dst.kind = DONG_SCRIPT_ARG_F64;
                dst.f64_val = static_cast<double>(v);
                break;
            case godot::Variant::STRING:
            case godot::Variant::STRING_NAME: {
                owned_strings.push_back(godot::String(v).utf8());
                dst.kind = DONG_SCRIPT_ARG_UTF8;
                dst.utf8_str = owned_strings.back().get_data();
                break;
            }
            default: {
                owned_strings.push_back(godot::String(v).utf8());
                dst.kind = DONG_SCRIPT_ARG_UTF8;
                dst.utf8_str = owned_strings.back().get_data();
                break;
            }
        }
    }

    const godot::CharString fn_utf8 = export_name.utf8();
    int64_t result = 0;
    const dong_result_t rc = dong_engine_call_tsfg(
        engine_,
        fn_utf8.get_data(),
        c_args.empty() ? nullptr : c_args.data(),
        static_cast<uint32_t>(c_args.size()),
        &result);
    if (rc != DONG_OK) {
        godot::UtilityFunctions::push_warning(
            "[DongGodot] call_tsfg('", export_name, "') failed: ", get_last_tsfg_error());
    }
    queue_redraw();
    return result;
}

bool DongViewControl::share_script_from(DongViewControl* other, const godot::String& view_name) {
    if (!other || other == this || !other->ensure_engine()) {
        godot::UtilityFunctions::push_error("[DongGodot] share_script_from: invalid source DongViewControl");
        return false;
    }

    destroy_engine();
    dong_context_t* shared_ctx = DongContextSingleton::acquire();
    context_acquired_ = (shared_ctx != nullptr);

    current_dpi_scale_ = compute_dpi_scale();
    const godot::Vector2 sz = get_size();
    const uint32_t w = std::max<uint32_t>(1u, static_cast<uint32_t>(std::round(sz.x * current_dpi_scale_)));
    const uint32_t h = std::max<uint32_t>(1u, static_cast<uint32_t>(std::round(sz.y * current_dpi_scale_)));

    dong_engine_desc_t desc{};
    desc.api_version = DONG_API_VERSION;
    desc.plugin_api_version = DONG_PLUGIN_API_VERSION;
    desc.width = (w > 1u) ? w : 800u;
    desc.height = (h > 1u) ? h : 600u;
    desc.context = shared_ctx;

    const godot::CharString name_utf8 = view_name.utf8();
    const dong_result_t rc = dong_engine_create_shared_script(
        &desc, other->raw_engine(), name_utf8.get_data(), &engine_);
    if (rc != DONG_OK || engine_ == nullptr) {
        godot::UtilityFunctions::push_error(
            "[DongGodot] dong_engine_create_shared_script failed (rc=", static_cast<int32_t>(rc), ")");
        if (context_acquired_) {
            DongContextSingleton::release();
            context_acquired_ = false;
        }
        return false;
    }

    last_width_ = desc.width;
    last_height_ = desc.height;
    dong_engine_set_host_event_callback(engine_, &DongViewControl::on_host_event_trampoline, this);
    if (!resource_root_.is_empty()) {
        const godot::CharString root_utf8 = resource_root_.utf8();
        dong_engine_set_resource_root(engine_, root_utf8.get_data());
    }
    if (!html_path_.is_empty()) {
        load_html_file(html_path_);
    } else if (!inline_html_.is_empty()) {
        load_html(inline_html_, inline_base_root_);
    } else {
        dong_engine_tick(engine_);
        queue_redraw();
    }
    return true;
}

void DongViewControl::emit_tsfg_event(const godot::String& event_name, const godot::Variant& payload) {
    emit_signal("tsfg_event", event_name, payload);
}

godot::Dictionary DongViewControl::get_devtools_stats() const {
    godot::Dictionary d;
    if (!engine_) return d;
    dong_devtools_frame_stats_t s{};
    if (dong_engine_get_devtools_stats(engine_, &s) != DONG_OK) return d;

    d["frame_ms"] = s.frame_ms;
    d["layout_ms"] = s.layout_ms;
    d["paint_ms"] = s.paint_ms;
    d["script_ms"] = s.script_ms;
    d["dom_node_count"] = static_cast<int64_t>(s.dom_node_count);
    d["layout_dirty_nodes"] = static_cast<int64_t>(s.layout_dirty_nodes);
    d["gpu_draw_calls"] = static_cast<int64_t>(s.gpu_draw_calls);
    d["gpu_uber_instances"] = static_cast<int64_t>(s.gpu_uber_instances);
    d["drawlist_commands"] = static_cast<int64_t>(renderer_.last_command_count());
    d["atlas_pages"] = static_cast<int64_t>(s.atlas_pages);
    d["atlas_occupancy"] = s.atlas_occupancy;
    d["tsfg_gc_alloc_total"] = static_cast<int64_t>(s.tsfg_gc_alloc_total);
    d["tsfg_gc_alloc_frame_delta"] = static_cast<int64_t>(s.tsfg_gc_alloc_frame_delta);
    d["tsfg_fuel_used_frame"] = static_cast<int64_t>(s.tsfg_fuel_used_frame);
    d["tsfg_last_trap_code"] = s.tsfg_last_trap_code;
    return d;
}

int64_t DongViewControl::hit_test_node(const godot::Vector2& pos) const {
    if (!engine_) return 0;
    const int32_t px = static_cast<int32_t>(std::round(pos.x * current_dpi_scale_));
    const int32_t py = static_cast<int32_t>(std::round(pos.y * current_dpi_scale_));
    uint64_t node_id = 0u;
    if (dong_engine_hit_test_node(engine_, px, py, &node_id) != DONG_OK) return 0;
    return static_cast<int64_t>(node_id);
}

godot::String DongViewControl::inspect_node_json(int64_t node_id) const {
    if (!engine_ || node_id < 0) return godot::String();
    size_t len = 0u;
    if (dong_engine_inspect_node_json(engine_, static_cast<uint64_t>(node_id), nullptr, 0u, &len) != DONG_OK || len == 0u) {
        return godot::String();
    }
    std::string buf(len, '\0');
    size_t written = 0u;
    if (dong_engine_inspect_node_json(engine_, static_cast<uint64_t>(node_id), buf.data(), buf.size() + 1u, &written) != DONG_OK) {
        return godot::String();
    }
    return godot::String::utf8(buf.data(), static_cast<int64_t>(written));
}

bool DongViewControl::set_node_inline_style(
    int64_t node_id,
    const godot::String& prop,
    const godot::String& value
) {
    if (!engine_ || node_id < 0 || prop.is_empty()) return false;
    const godot::CharString p_utf8 = prop.utf8();
    const godot::CharString v_utf8 = value.utf8();
    const bool ok = dong_engine_devtools_set_inline_style(
        engine_, static_cast<uint64_t>(node_id), p_utf8.get_data(), v_utf8.get_data()) == DONG_OK;
    if (ok) queue_redraw();
    return ok;
}

int64_t DongViewControl::get_gc_alloc_count() const {
    return engine_ ? static_cast<int64_t>(dong_engine_get_gc_alloc_count(engine_)) : 0;
}

int32_t DongViewControl::get_last_tsfg_trap() const {
    return engine_ ? dong_engine_get_last_tsfg_trap(engine_) : 0;
}

godot::String DongViewControl::get_last_tsfg_error() const {
    if (!engine_) return godot::String();
    size_t len = 0u;
    if (dong_engine_get_last_tsfg_error(engine_, nullptr, 0u, &len) != DONG_OK || len == 0u) {
        return godot::String();
    }
    std::string buf(len, '\0');
    size_t written = 0u;
    if (dong_engine_get_last_tsfg_error(engine_, buf.data(), buf.size() + 1u, &written) != DONG_OK) {
        return godot::String();
    }
    return godot::String::utf8(buf.data(), static_cast<int64_t>(written));
}

void DongViewControl::inject_mouse_move(const godot::Vector2& local_pos) {
    if (!engine_) return;
    const int32_t px = static_cast<int32_t>(std::round(local_pos.x * current_dpi_scale_));
    const int32_t py = static_cast<int32_t>(std::round(local_pos.y * current_dpi_scale_));
    dong_engine_send_mouse_move(engine_, px, py);
    const char* cursor = dong_engine_get_cursor_at(engine_, px, py);
    set_default_cursor_shape(map_css_cursor(cursor));
    queue_redraw();
}

void DongViewControl::inject_mouse_button(int32_t button_index, bool pressed, const godot::Vector2& local_pos) {
    if (!engine_) return;
    const int32_t px = static_cast<int32_t>(std::round(local_pos.x * current_dpi_scale_));
    const int32_t py = static_cast<int32_t>(std::round(local_pos.y * current_dpi_scale_));
    dong_engine_send_mouse_move(engine_, px, py);
    dong_engine_send_mouse_button(engine_, button_index, pressed ? 1 : 0);
    queue_redraw();
}

void DongViewControl::inject_mouse_wheel(float delta_x, float delta_y) {
    if (!engine_) return;
    dong_engine_send_mouse_wheel(engine_, delta_x, delta_y);
    queue_redraw();
}

void DongViewControl::_gui_input(const godot::Ref<godot::InputEvent>& event) {
    if (!engine_ || !event.is_valid()) return;

    if (const auto* mm = godot::Object::cast_to<godot::InputEventMouseMotion>(event.ptr())) {
        inject_mouse_move(mm->get_position());
        return;
    }

    if (const auto* mb = godot::Object::cast_to<godot::InputEventMouseButton>(event.ptr())) {
        const godot::Vector2 pos = mb->get_position();
        const godot::MouseButton btn = mb->get_button_index();

        // Scroll wheel convention in Dong: positive delta_y = scroll down (content moves up).
        if (btn == godot::MOUSE_BUTTON_WHEEL_DOWN || btn == godot::MOUSE_BUTTON_WHEEL_UP ||
            btn == godot::MOUSE_BUTTON_WHEEL_LEFT || btn == godot::MOUSE_BUTTON_WHEEL_RIGHT) {
            if (mb->is_pressed()) {
                if (transparent_passthrough_ && hit_test_node(pos) == 0) {
                    return;
                }
                const float factor = std::max(1.0f, static_cast<float>(mb->get_factor()));
                float dx = 0.0f;
                float dy = 0.0f;
                if (btn == godot::MOUSE_BUTTON_WHEEL_DOWN) dy = 40.0f * factor;
                else if (btn == godot::MOUSE_BUTTON_WHEEL_UP) dy = -40.0f * factor;
                else if (btn == godot::MOUSE_BUTTON_WHEEL_RIGHT) dx = 40.0f * factor;
                else if (btn == godot::MOUSE_BUTTON_WHEEL_LEFT) dx = -40.0f * factor;
                inject_mouse_wheel(dx, dy);
                accept_event();
            }
            return;
        }

        // Dong Core mouse button convention (1-based): 1 = LEFT, 2 = RIGHT, 3 = MIDDLE.
        int32_t dong_btn = 0;
        if (btn == godot::MOUSE_BUTTON_LEFT) dong_btn = 1;
        else if (btn == godot::MOUSE_BUTTON_RIGHT) dong_btn = 2;
        else if (btn == godot::MOUSE_BUTTON_MIDDLE) dong_btn = 3;

        if (dong_btn > 0) {
            const int64_t hit_id = hit_test_node(pos);
            if (transparent_passthrough_ && hit_id == 0 && mb->is_pressed()) {
                return;
            }
            if (mb->is_pressed()) {
                grab_focus();
            }
            inject_mouse_button(dong_btn, mb->is_pressed(), pos);
            if (!transparent_passthrough_ || hit_id > 0) {
                accept_event();
            }
        }
        return;
    }

    if (const auto* ke = godot::Object::cast_to<godot::InputEventKey>(event.ptr())) {
        const godot::Key keycode = ke->get_keycode();
        const uint32_t dong_key = map_godot_key(static_cast<int64_t>(keycode));
        if (dong_key != DONG_KEY_UNKNOWN) {
            dong_engine_send_key(engine_, dong_key, ke->is_pressed() ? 1 : 0);
        }
        if (ke->is_pressed()) {
            const char32_t uc = static_cast<char32_t>(ke->get_unicode());
            if (uc >= 0x20 && uc != 0x7F) {
                godot::String s = godot::String::chr(static_cast<int64_t>(uc));
                const godot::CharString u8 = s.utf8();
                dong_engine_send_text(engine_, u8.get_data());
            }
        }
        queue_redraw();
        // Let scene-level hotkeys (F12 DevTools, Tab scene switch, Escape) propagate to _unhandled_input.
        if (keycode != godot::KEY_F12 && keycode != godot::KEY_TAB && keycode != godot::KEY_ESCAPE) {
            accept_event();
        }
    }
}

uint32_t DongViewControl::map_godot_key(int64_t keycode) {
    if (keycode >= 0x21 && keycode <= 0x7E) {
        if (keycode >= 'A' && keycode <= 'Z') {
            return static_cast<uint32_t>(keycode - 'A' + 'a');
        }
        return static_cast<uint32_t>(keycode);
    }
    switch (keycode) {
        case godot::KEY_BACKSPACE: return DONG_KEY_BACKSPACE;
        case godot::KEY_TAB: return DONG_KEY_TAB;
        case godot::KEY_ENTER: return DONG_KEY_ENTER;
        case godot::KEY_KP_ENTER: return DONG_KEY_KP_ENTER;
        case godot::KEY_ESCAPE: return DONG_KEY_ESCAPE;
        case godot::KEY_SPACE: return DONG_KEY_SPACE;
        case godot::KEY_DELETE: return DONG_KEY_DELETE;
        case godot::KEY_INSERT: return DONG_KEY_INSERT;
        case godot::KEY_HOME: return DONG_KEY_HOME;
        case godot::KEY_END: return DONG_KEY_END;
        case godot::KEY_PAGEUP: return DONG_KEY_PAGE_UP;
        case godot::KEY_PAGEDOWN: return DONG_KEY_PAGE_DOWN;
        case godot::KEY_LEFT: return DONG_KEY_LEFT;
        case godot::KEY_RIGHT: return DONG_KEY_RIGHT;
        case godot::KEY_UP: return DONG_KEY_UP;
        case godot::KEY_DOWN: return DONG_KEY_DOWN;
        case godot::KEY_F1: return DONG_KEY_F1;
        case godot::KEY_F2: return DONG_KEY_F2;
        case godot::KEY_F3: return DONG_KEY_F3;
        case godot::KEY_F4: return DONG_KEY_F4;
        case godot::KEY_F5: return DONG_KEY_F5;
        case godot::KEY_F6: return DONG_KEY_F6;
        case godot::KEY_F7: return DONG_KEY_F7;
        case godot::KEY_F8: return DONG_KEY_F8;
        case godot::KEY_F9: return DONG_KEY_F9;
        case godot::KEY_F10: return DONG_KEY_F10;
        case godot::KEY_F11: return DONG_KEY_F11;
        case godot::KEY_F12: return DONG_KEY_F12;
        case godot::KEY_CTRL: return DONG_KEY_LEFT_CTRL;
        case godot::KEY_SHIFT: return DONG_KEY_LEFT_SHIFT;
        case godot::KEY_ALT: return DONG_KEY_LEFT_ALT;
        case godot::KEY_META: return DONG_KEY_LEFT_META;
        default: return DONG_KEY_UNKNOWN;
    }
}

godot::Control::CursorShape DongViewControl::map_css_cursor(const char* cursor_name) {
    if (!cursor_name || !cursor_name[0]) return CURSOR_ARROW;
    if (std::strcmp(cursor_name, "pointer") == 0) return CURSOR_POINTING_HAND;
    if (std::strcmp(cursor_name, "text") == 0) return CURSOR_IBEAM;
    if (std::strcmp(cursor_name, "crosshair") == 0) return CURSOR_CROSS;
    if (std::strcmp(cursor_name, "move") == 0) return CURSOR_MOVE;
    if (std::strcmp(cursor_name, "not-allowed") == 0) return CURSOR_FORBIDDEN;
    if (std::strcmp(cursor_name, "wait") == 0) return CURSOR_WAIT;
    if (std::strcmp(cursor_name, "ew-resize") == 0) return CURSOR_HSIZE;
    if (std::strcmp(cursor_name, "ns-resize") == 0) return CURSOR_VSIZE;
    return CURSOR_ARROW;
}

} // namespace dong::godot_ext
