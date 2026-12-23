// SPDX-License-Identifier: MIT
#include "dong_view_control.hpp"

#include "dong_context_singleton.hpp"
#include "dong_filesystem_bridge.hpp"
#include "dong_clipboard.h"
#include "dong_http_client.h"
#include "dong_platform.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include <godot_cpp/classes/display_server.hpp>
#include <godot_cpp/classes/engine.hpp>
#include <godot_cpp/classes/http_client.hpp>
#include <godot_cpp/classes/input_event_key.hpp>
#include <godot_cpp/classes/input_event_mouse_button.hpp>
#include <godot_cpp/classes/input_event_mouse_motion.hpp>
#include <godot_cpp/classes/main_loop.hpp>
#include <godot_cpp/classes/os.hpp>
#include <godot_cpp/classes/project_settings.hpp>
#include <godot_cpp/classes/tls_options.hpp>
#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/variant/packed_string_array.hpp>
#include <godot_cpp/variant/rect2.hpp>
#include <godot_cpp/variant/transform2d.hpp>
#include <godot_cpp/variant/utility_functions.hpp>
#include <godot_cpp/variant/vector2i.hpp>

namespace dong::godot_ext {

namespace {

std::string json_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8u);
    for (char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default: out.push_back(c); break;
        }
    }
    return out;
}

bool ascii_eq_ci(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0u; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

std::string_view trim_ascii(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1u);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1u);
    return s;
}

std::string_view extract_inline_cursor(std::string_view style_attr) {
    std::string_view result;
    size_t pos = 0u;
    while (pos < style_attr.size()) {
        const size_t semi = style_attr.find(';', pos);
        const std::string_view decl = (semi == std::string_view::npos)
            ? style_attr.substr(pos)
            : style_attr.substr(pos, semi - pos);
        const size_t colon = decl.find(':');
        if (colon != std::string_view::npos) {
            const std::string_view key = trim_ascii(decl.substr(0u, colon));
            if (ascii_eq_ci(key, "cursor")) {
                std::string_view val = trim_ascii(decl.substr(colon + 1u));
                const size_t bang = val.find('!');
                if (bang != std::string_view::npos) val = trim_ascii(val.substr(0u, bang));
                if (!val.empty()) result = val;
            }
        }
        if (semi == std::string_view::npos) break;
        pos = semi + 1u;
    }
    return result;
}

godot::Control::CursorShape map_css_cursor_shape(std::string_view css_cursor) {
    if (ascii_eq_ci(css_cursor, "pointer")) return godot::Control::CURSOR_POINTING_HAND;
    if (ascii_eq_ci(css_cursor, "text")) return godot::Control::CURSOR_IBEAM;
    if (ascii_eq_ci(css_cursor, "crosshair")) return godot::Control::CURSOR_CROSS;
    if (ascii_eq_ci(css_cursor, "move") || ascii_eq_ci(css_cursor, "all-scroll")) return godot::Control::CURSOR_MOVE;
    if (ascii_eq_ci(css_cursor, "grab") || ascii_eq_ci(css_cursor, "grabbing")) return godot::Control::CURSOR_DRAG;
    if (ascii_eq_ci(css_cursor, "not-allowed") || ascii_eq_ci(css_cursor, "no-drop")) return godot::Control::CURSOR_FORBIDDEN;
    if (ascii_eq_ci(css_cursor, "wait")) return godot::Control::CURSOR_WAIT;
    if (ascii_eq_ci(css_cursor, "progress")) return godot::Control::CURSOR_BUSY;
    if (ascii_eq_ci(css_cursor, "help")) return godot::Control::CURSOR_HELP;
    if (ascii_eq_ci(css_cursor, "ew-resize") || ascii_eq_ci(css_cursor, "col-resize")) return godot::Control::CURSOR_HSIZE;
    if (ascii_eq_ci(css_cursor, "ns-resize") || ascii_eq_ci(css_cursor, "row-resize")) return godot::Control::CURSOR_VSIZE;
    if (ascii_eq_ci(css_cursor, "nwse-resize")) return godot::Control::CURSOR_FDIAGSIZE;
    if (ascii_eq_ci(css_cursor, "nesw-resize")) return godot::Control::CURSOR_BDIAGSIZE;
    return godot::Control::CURSOR_ARROW;
}

char* godot_clipboard_get_text(DongClipboard* /*cb*/) {
    godot::DisplayServer* ds = godot::DisplayServer::get_singleton();
    if (!ds) return nullptr;
    const godot::CharString u8 = ds->clipboard_get().utf8();
    const size_t len = static_cast<size_t>(std::max<int64_t>(0, u8.length()));
    char* out = static_cast<char*>(std::malloc(len + 1u));
    if (!out) return nullptr;
    if (len > 0u) std::memcpy(out, u8.get_data(), len);
    out[len] = '\0';
    return out;
}

int godot_clipboard_set_text(DongClipboard* /*cb*/, const char* text) {
    godot::DisplayServer* ds = godot::DisplayServer::get_singleton();
    if (!ds) return 0;
    ds->clipboard_set(godot::String::utf8(text ? text : ""));
    return 1;
}

int godot_clipboard_has_text(DongClipboard* /*cb*/) {
    godot::DisplayServer* ds = godot::DisplayServer::get_singleton();
    if (!ds) return 0;
    return ds->clipboard_has() ? 1 : 0;
}

const DongClipboardVTable g_godot_clipboard_vtable = {
    &godot_clipboard_get_text,
    &godot_clipboard_set_text,
    &godot_clipboard_has_text,
};
DongClipboard g_godot_clipboard = {&g_godot_clipboard_vtable, nullptr};

bool parse_http_url(const char* url_cstr,
                    bool& out_https,
                    std::string& out_host,
                    int32_t& out_port,
                    std::string& out_path) {
    if (!url_cstr || !url_cstr[0]) return false;
    std::string_view url(url_cstr);
    if (url.substr(0u, 7u) == "http://") {
        out_https = false;
        out_port = 80;
        url.remove_prefix(7u);
    } else if (url.substr(0u, 8u) == "https://") {
        out_https = true;
        out_port = 443;
        url.remove_prefix(8u);
    } else {
        return false;
    }

    const size_t slash = url.find('/');
    const std::string_view authority = (slash == std::string_view::npos) ? url : url.substr(0u, slash);
    out_path = (slash == std::string_view::npos) ? std::string("/") : std::string(url.substr(slash));
    if (authority.empty()) return false;

    const size_t colon = authority.rfind(':');
    if (colon != std::string_view::npos && authority.find(']') == std::string_view::npos) {
        out_host.assign(authority.substr(0u, colon));
        const int parsed_port = std::atoi(std::string(authority.substr(colon + 1u)).c_str());
        if (parsed_port <= 0 || parsed_port > 65535) return false;
        out_port = parsed_port;
    } else {
        out_host.assign(authority);
    }
    return !out_host.empty();
}

DongHttpResult godot_http_get_sync(DongHttpClient* /*client*/,
                                   const char* url,
                                   DongHttpResponse* out_response) {
    if (!out_response) return DONG_HTTP_ERR_INVALID_URL;
    out_response->status_code = 0;
    out_response->body = nullptr;
    out_response->body_size = 0u;

    bool use_https = false;
    std::string host;
    int32_t port = 80;
    std::string path;
    if (!parse_http_url(url, use_https, host, port, path)) {
        return DONG_HTTP_ERR_INVALID_URL;
    }

    godot::Ref<godot::HTTPClient> http = memnew(godot::HTTPClient);
    godot::Ref<godot::TLSOptions> tls = use_https ? godot::TLSOptions::client() : godot::Ref<godot::TLSOptions>();
    if (http->connect_to_host(godot::String::utf8(host.c_str()), port, tls) != godot::OK) {
        return DONG_HTTP_ERR_NETWORK;
    }

    godot::OS* os = godot::OS::get_singleton();
    const uint64_t deadline_ms = (os ? os->get_ticks_msec() : 0u) + 5000u;
    auto timed_out = [&]() -> bool {
        return os != nullptr && os->get_ticks_msec() > deadline_ms;
    };

    while (http->get_status() == godot::HTTPClient::STATUS_CONNECTING ||
           http->get_status() == godot::HTTPClient::STATUS_RESOLVING) {
        if (timed_out()) {
            http->close();
            return DONG_HTTP_ERR_TIMEOUT;
        }
        http->poll();
        if (os) os->delay_usec(1000);
    }
    if (http->get_status() != godot::HTTPClient::STATUS_CONNECTED) {
        http->close();
        return DONG_HTTP_ERR_NETWORK;
    }

    godot::PackedStringArray headers;
    headers.push_back("User-Agent: DongGodot/2.0");
    if (http->request(godot::HTTPClient::METHOD_GET,
                      godot::String::utf8(path.c_str()),
                      headers) != godot::OK) {
        http->close();
        return DONG_HTTP_ERR_NETWORK;
    }

    while (http->get_status() == godot::HTTPClient::STATUS_REQUESTING) {
        if (timed_out()) {
            http->close();
            return DONG_HTTP_ERR_TIMEOUT;
        }
        http->poll();
        if (os) os->delay_usec(1000);
    }

    if (!http->has_response()) {
        http->close();
        return DONG_HTTP_ERR_NETWORK;
    }

    out_response->status_code = static_cast<int>(http->get_response_code());
    std::vector<uint8_t> body;
    while (http->get_status() == godot::HTTPClient::STATUS_BODY) {
        if (timed_out()) {
            http->close();
            return DONG_HTTP_ERR_TIMEOUT;
        }
        http->poll();
        const godot::PackedByteArray chunk = http->read_response_body_chunk();
        if (!chunk.is_empty()) {
            const size_t old_sz = body.size();
            body.resize(old_sz + static_cast<size_t>(chunk.size()));
            std::memcpy(body.data() + old_sz, chunk.ptr(), static_cast<size_t>(chunk.size()));
        } else if (os) {
            os->delay_usec(1000);
        }
    }
    http->close();

    if (!body.empty()) {
        void* buf = std::malloc(body.size());
        if (!buf) return DONG_HTTP_ERR_NETWORK;
        std::memcpy(buf, body.data(), body.size());
        out_response->body = buf;
        out_response->body_size = body.size();
    }
    return DONG_HTTP_OK;
}

void godot_http_free_response(DongHttpClient* /*client*/, DongHttpResponse* response) {
    if (!response) return;
    if (response->body) {
        std::free(response->body);
        response->body = nullptr;
    }
    response->body_size = 0u;
}

const DongHttpClientVTable g_godot_http_vtable = {
    &godot_http_get_sync,
    &godot_http_free_response,
};
DongHttpClient g_godot_http_client = {&g_godot_http_vtable, nullptr};

bool g_platform_bridges_installed = false;

} // namespace

void DongViewControl::install_platform_bridges() {
    if (g_platform_bridges_installed) return;
    DongPlatform* plat = dong_platform_get();
    if (!plat) return;
    dong_platform_set_clipboard(plat, &g_godot_clipboard);
    dong_platform_set_http_client(plat, &g_godot_http_client);
    g_platform_bridges_installed = true;
}

void DongViewControl::uninstall_platform_bridges() {
    if (!g_platform_bridges_installed) return;
    DongPlatform* plat = dong_platform_get();
    if (plat) {
        if (dong_platform_get_clipboard(plat) == &g_godot_clipboard) {
            dong_platform_set_clipboard(plat, nullptr);
        }
        if (dong_platform_get_http_client(plat) == &g_godot_http_client) {
            dong_platform_set_http_client(plat, nullptr);
        }
    }
    g_platform_bridges_installed = false;
}

DongViewControl::DongViewControl() {
    set_focus_mode(FOCUS_ALL);
    set_mouse_filter(MOUSE_FILTER_PASS);
}

DongViewControl::~DongViewControl() {
    destroy_engine();
}

int64_t DongViewControl::pack_handle(DongNodeHandle h) {
    if (h.generation == 0u) return 0;
    return static_cast<int64_t>(
        (static_cast<uint64_t>(h.generation) << 32u) | static_cast<uint64_t>(h.index));
}

DongNodeHandle DongViewControl::unpack_handle(int64_t packed) {
    if (packed <= 0) return DONG_NODE_HANDLE_INVALID;
    const uint64_t u = static_cast<uint64_t>(packed);
    return DongNodeHandle{
        static_cast<uint32_t>(u & 0xFFFFFFFFu),
        static_cast<uint32_t>((u >> 32u) & 0xFFFFFFFFu),
    };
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
    ClassDB::bind_method(D_METHOD("load_tsfg_static_module", "module_slug"), &DongViewControl::load_tsfg_static_module);
    ClassDB::bind_method(D_METHOD("register_memory_font", "family", "bytes", "weight", "italic"),
                         &DongViewControl::register_memory_font, DEFVAL(400), DEFVAL(false));
    ClassDB::bind_method(D_METHOD("call_tsfg", "export_name", "args"),
                         &DongViewControl::call_tsfg, DEFVAL(Array()));
    ClassDB::bind_method(D_METHOD("share_script_from", "other", "view_name"),
                         &DongViewControl::share_script_from);
    ClassDB::bind_method(D_METHOD("mount_tpak_file", "tpak_path"), &DongViewControl::mount_tpak_file);
    ClassDB::bind_method(D_METHOD("rollback_tpak"), &DongViewControl::rollback_tpak);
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
    if (!dpi_scale_aware_) {
        return 1.0f;
    }
    godot::DisplayServer* ds = godot::DisplayServer::get_singleton();
    if (!ds) {
        return 1.0f;
    }
    const int32_t screen = ds->window_get_current_screen();
    float scale = static_cast<float>(ds->screen_get_scale(screen));
    if (scale <= 1.01f) {
        const int32_t dpi = ds->screen_get_dpi(screen);
        if (dpi > 0) {
            const float dpi_scale = static_cast<float>(dpi) / 96.0f;
            if (dpi_scale > scale) scale = dpi_scale;
        }
    }
    if (!std::isfinite(scale) || scale <= 0.0f) {
        return 1.0f;
    }
    return std::clamp(scale, 0.5f, 4.0f);
}

void DongViewControl::on_host_event_trampoline(
    const char* event_name,
    const char* payload_utf8,
    void* user_data
) {
    auto* holder = static_cast<SharedScriptHolder*>(user_data);
    if (!holder || !event_name || !event_name[0]) return;
    const godot::String ev = godot::String::utf8(event_name);
    const godot::String pl = godot::String::utf8(payload_utf8 ? payload_utf8 : "");
    // Copy listener list in case a GDScript handler removes a node.
    const auto targets = holder->listeners;
    for (DongViewControl* ctrl : targets) {
        if (ctrl) {
            ctrl->emit_tsfg_event(ev, pl);
        }
    }
}

bool DongViewControl::ensure_engine() {
    if (view_ != nullptr && host_ctx_ != nullptr) return true;

    host_ctx_ = DongContextSingleton::acquire();
    context_acquired_ = (host_ctx_ != nullptr);
    if (!host_ctx_) {
        godot::UtilityFunctions::push_error("[DongGodot] DongContextSingleton::acquire failed");
        return false;
    }

    current_dpi_scale_ = compute_dpi_scale();
    const godot::Vector2 sz = get_size();
    const uint32_t w = std::max<uint32_t>(1u, static_cast<uint32_t>(std::round(sz.x * current_dpi_scale_)));
    const uint32_t h = std::max<uint32_t>(1u, static_cast<uint32_t>(std::round(sz.y * current_dpi_scale_)));
    const uint32_t init_w = (w > 1u) ? w : 800u;
    const uint32_t init_h = (h > 1u) ? h : 600u;

    view_ = dong_view_v2_create(init_w, init_h);
    if (!view_) {
        godot::UtilityFunctions::push_error("[DongGodot] dong_view_v2_create failed");
        if (context_acquired_) {
            DongContextSingleton::release();
            context_acquired_ = false;
        }
        host_ctx_ = nullptr;
        return false;
    }

    (void)dong_host_ctx_v2_attach_view(host_ctx_, view_);
    last_width_ = init_w;
    last_height_ = init_h;

    if (!script_holder_) {
        DongScriptEngineV2* raw_script = dong_script_v2_create(view_, "main");
        if (raw_script) {
            script_holder_ = std::make_shared<SharedScriptHolder>(raw_script);
            script_holder_->listeners.push_back(this);
            (void)dong_script_v2_set_host_event_callback(
                raw_script, &DongViewControl::on_host_event_trampoline, script_holder_.get());
        }
    }

    if (!resource_root_.is_empty()) {
        const godot::CharString root_utf8 = resource_root_.utf8();
        const DongStringView sv{root_utf8.get_data(), static_cast<size_t>(root_utf8.length())};
        (void)dong_view_v2_set_resource_root(view_, sv);
    }
    return true;
}

void DongViewControl::destroy_engine() {
    renderer_.clear();
    if (script_holder_) {
        auto& ls = script_holder_->listeners;
        ls.erase(std::remove(ls.begin(), ls.end(), this), ls.end());
        if (script_holder_->script && view_) {
            (void)dong_script_v2_detach_view(script_holder_->script, view_);
        }
        script_holder_.reset();
    }
    if (host_ctx_ && view_) {
        (void)dong_host_ctx_v2_detach_view(host_ctx_, view_);
    }
    if (view_) {
        dong_view_v2_destroy(view_);
        view_ = nullptr;
    }
    if (context_acquired_) {
        DongContextSingleton::release();
        context_acquired_ = false;
    }
    host_ctx_ = nullptr;
    last_width_ = 0u;
    last_height_ = 0u;
}

void DongViewControl::sync_viewport_size() {
    if (!view_) return;
    current_dpi_scale_ = compute_dpi_scale();
    const godot::Vector2 sz = get_size();
    const uint32_t w = std::max<uint32_t>(1u, static_cast<uint32_t>(std::round(sz.x * current_dpi_scale_)));
    const uint32_t h = std::max<uint32_t>(1u, static_cast<uint32_t>(std::round(sz.y * current_dpi_scale_)));
    if (w != last_width_ || h != last_height_) {
        last_width_ = w;
        last_height_ = h;
        (void)dong_view_v2_resize(view_, w, h);
    }
}

void DongViewControl::sync_ime_state() {
    godot::DisplayServer* ds = godot::DisplayServer::get_singleton();
    if (!ds) return;
    const bool want_ime = view_ != nullptr && has_focus() &&
                          (dong_view_v2_has_focused_text_input(view_) == DONG_TRUE);
    if (want_ime != ime_active_) {
        ime_active_ = want_ime;
        ds->window_set_ime_active(want_ime);
        if (!want_ime) {
            if (view_) (void)dong_view_v2_clear_text_composition(view_);
            last_ime_pos_ = godot::Vector2(-1.0f, -1.0f);
        }
    }
    if (want_ime) {
        const float inv_scale = (current_dpi_scale_ > 0.01f) ? (1.0f / current_dpi_scale_) : 1.0f;
        godot::Vector2 local_pos(0.0f, 24.0f);
        float cx = 0.0f, cy = 0.0f, cw = 0.0f, ch = 0.0f;
        if (dong_view_v2_get_ime_caret_rect(view_, &cx, &cy, &cw, &ch) == DONG_RESULT_OK) {
            local_pos.x = cx * inv_scale;
            local_pos.y = (cy + ch) * inv_scale;
        } else {
            DongNodeHandle focused = DONG_NODE_HANDLE_INVALID;
            if (dong_view_v2_get_focus(view_, &focused) == DONG_RESULT_OK && focused.generation != 0u) {
                DongTaffyLayout lay{};
                if (dong_view_v2_get_layout(view_, focused, &lay) == DONG_RESULT_OK) {
                    local_pos.x = lay.location.x * inv_scale;
                    local_pos.y = (lay.location.y + lay.size.height) * inv_scale;
                }
            }
        }
        const godot::Vector2 screen_pos = get_global_transform_with_canvas().xform(local_pos);
        if (screen_pos.distance_squared_to(last_ime_pos_) > 1.0f) {
            last_ime_pos_ = screen_pos;
            ds->window_set_ime_position(godot::Vector2i(
                static_cast<int32_t>(std::round(screen_pos.x)),
                static_cast<int32_t>(std::round(screen_pos.y))));
        }
    }
}

void DongViewControl::update_cursor_shape(const godot::Vector2& local_pos) {
    if (!view_) {
        set_default_cursor_shape(CURSOR_ARROW);
        return;
    }
    const int64_t hit_id = hit_test_node(local_pos);
    if (hit_id <= 0) {
        set_default_cursor_shape(CURSOR_ARROW);
        return;
    }

    // Note: dong_tsfg_abi.h / dong_view_v2.h currently expose attributes and inline styles,
    // not computed DONG_PROP_CURSOR or element tag-name getters; map available public signals.
    DongAtomId style_atom = 0u;
    DongAtomId href_atom = 0u;
    DongAtomId ce_atom = 0u;
    DongAtomId disabled_atom = 0u;
    DongAtomId type_atom = 0u;
    DongAtomId placeholder_atom = 0u;
    DongAtomId onclick_atom = 0u;
    (void)dong_atom_intern(view_, DongStringView{"style", 5u}, &style_atom);
    (void)dong_atom_intern(view_, DongStringView{"href", 4u}, &href_atom);
    (void)dong_atom_intern(view_, DongStringView{"contenteditable", 15u}, &ce_atom);
    (void)dong_atom_intern(view_, DongStringView{"disabled", 8u}, &disabled_atom);
    (void)dong_atom_intern(view_, DongStringView{"type", 4u}, &type_atom);
    (void)dong_atom_intern(view_, DongStringView{"placeholder", 11u}, &placeholder_atom);
    (void)dong_atom_intern(view_, DongStringView{"onclick", 7u}, &onclick_atom);

    CursorShape shape = CURSOR_ARROW;
    DongNodeHandle cur = unpack_handle(hit_id);
    for (int depth = 0; depth < 16 && cur.generation != 0u; ++depth) {
        DongNodeKind kind = DONG_NODE_INVALID;
        if (dong_dom_get_node_kind(view_, cur, &kind) == DONG_RESULT_OK && kind == DONG_NODE_ELEMENT) {
            DongStringView attr{};
            if (disabled_atom != 0u &&
                dong_dom_get_attr(view_, cur, disabled_atom, &attr) == DONG_RESULT_OK) {
                shape = CURSOR_FORBIDDEN;
                break;
            }
            if (style_atom != 0u &&
                dong_dom_get_attr(view_, cur, style_atom, &attr) == DONG_RESULT_OK &&
                attr.ptr && attr.len > 0u) {
                const std::string_view cursor_val = extract_inline_cursor(std::string_view(attr.ptr, attr.len));
                if (!cursor_val.empty()) {
                    shape = map_css_cursor_shape(cursor_val);
                    break;
                }
            }
            if (type_atom != 0u &&
                dong_dom_get_attr(view_, cur, type_atom, &attr) == DONG_RESULT_OK &&
                attr.ptr && attr.len > 0u) {
                const std::string_view tv = trim_ascii(std::string_view(attr.ptr, attr.len));
                if (ascii_eq_ci(tv, "checkbox") || ascii_eq_ci(tv, "radio") ||
                    ascii_eq_ci(tv, "button") || ascii_eq_ci(tv, "submit") ||
                    ascii_eq_ci(tv, "reset") || ascii_eq_ci(tv, "range") ||
                    ascii_eq_ci(tv, "color") || ascii_eq_ci(tv, "file")) {
                    shape = CURSOR_POINTING_HAND;
                    break;
                }
                if (ascii_eq_ci(tv, "text") || ascii_eq_ci(tv, "password") ||
                    ascii_eq_ci(tv, "search") || ascii_eq_ci(tv, "email") ||
                    ascii_eq_ci(tv, "url") || ascii_eq_ci(tv, "tel") ||
                    ascii_eq_ci(tv, "number")) {
                    shape = CURSOR_IBEAM;
                    break;
                }
            }
            if ((href_atom != 0u && dong_dom_get_attr(view_, cur, href_atom, &attr) == DONG_RESULT_OK) ||
                (onclick_atom != 0u && dong_dom_get_attr(view_, cur, onclick_atom, &attr) == DONG_RESULT_OK)) {
                shape = CURSOR_POINTING_HAND;
                break;
            }
            if ((placeholder_atom != 0u &&
                 dong_dom_get_attr(view_, cur, placeholder_atom, &attr) == DONG_RESULT_OK) ||
                (ce_atom != 0u &&
                 dong_dom_get_attr(view_, cur, ce_atom, &attr) == DONG_RESULT_OK &&
                 (!attr.ptr || !ascii_eq_ci(std::string_view(attr.ptr, attr.len), "false")))) {
                shape = CURSOR_IBEAM;
                break;
            }
        }
        DongNodeHandle parent = DONG_NODE_HANDLE_INVALID;
        if (dong_dom_get_parent(view_, cur, &parent) != DONG_RESULT_OK || parent.generation == 0u) {
            break;
        }
        cur = parent;
    }
    set_default_cursor_shape(shape);
}

void DongViewControl::tick_and_build_drawlist(double dt_seconds) {
    if (!view_ || !host_ctx_) return;
    const double clamped_dt = std::clamp(dt_seconds, 0.0, 0.1);
    (void)dong_view_v2_tick(view_, clamped_dt);
    (void)dong_view_v2_tick_events(view_);
    if (script_holder_ && script_holder_->script) {
        (void)dong_script_v2_tick_view(script_holder_->script, view_, static_cast<float>(clamped_dt * 1000.0));
    }
    sync_ime_state();
    DongDrawListV2 dl{};
    (void)dong_host_ctx_v2_build_drawlist(host_ctx_, view_, &dl);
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
            if (!godot::Engine::get_singleton()->is_editor_hint() && view_ == nullptr && is_node_ready()) {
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
            if (view_) {
                (void)dong_view_v2_send_mouse_move(view_, -1, -1);
                set_default_cursor_shape(CURSOR_ARROW);
                queue_redraw();
            }
            break;
        case NOTIFICATION_EXIT_TREE:
            if (ime_active_) {
                if (godot::DisplayServer* ds = godot::DisplayServer::get_singleton()) {
                    ds->window_set_ime_active(false);
                }
                if (view_) (void)dong_view_v2_clear_text_composition(view_);
                ime_active_ = false;
            }
            destroy_engine();
            break;
        case NOTIFICATION_FOCUS_EXIT:
            if (ime_active_) {
                if (godot::DisplayServer* ds = godot::DisplayServer::get_singleton()) {
                    ds->window_set_ime_active(false);
                }
                if (view_) (void)dong_view_v2_clear_text_composition(view_);
                ime_active_ = false;
            }
            last_ime_pos_ = godot::Vector2(-1.0f, -1.0f);
            break;
        case NOTIFICATION_FOCUS_ENTER:
            sync_ime_state();
            break;
        case godot::MainLoop::NOTIFICATION_OS_IME_UPDATE:
            if (view_ && ime_active_) {
                godot::DisplayServer* ds = godot::DisplayServer::get_singleton();
                if (ds) {
                    const godot::String comp = ds->ime_get_text();
                    if (!comp.is_empty()) {
                        const godot::CharString u8 = comp.utf8();
                        const godot::Vector2i sel = ds->ime_get_selection();
                        const int32_t cursor_chars = std::max<int32_t>(0, static_cast<int32_t>(sel.x));
                        const int32_t sel_len_chars = std::max<int32_t>(0, static_cast<int32_t>(sel.y));
                        (void)dong_view_v2_set_text_composition(
                            view_,
                            DongStringView{u8.get_data(), static_cast<size_t>(u8.length())},
                            cursor_chars,
                            sel_len_chars);
                    } else {
                        (void)dong_view_v2_clear_text_composition(view_);
                    }
                    queue_redraw();
                }
            }
            break;
        default:
            break;
    }
}

void DongViewControl::_process(double delta) {
    if (!view_ || !host_ctx_) return;
    sync_viewport_size();
    const double dt_seconds = std::clamp(delta, 0.0, 0.1);
    tick_and_build_drawlist(dt_seconds);
    queue_redraw();
}

void DongViewControl::_draw() {
    if (!view_ || !host_ctx_) return;
    const float inv_scale = (current_dpi_scale_ > 0.01f) ? (1.0f / current_dpi_scale_) : 1.0f;
    renderer_.render(get_canvas_item(), host_ctx_, view_, inv_scale);
}

bool DongViewControl::_has_point(const godot::Vector2& p_point) const {
    const godot::Rect2 bounds(godot::Vector2(0.0f, 0.0f), get_size());
    if (!bounds.has_point(p_point)) {
        return false;
    }
    if (transparent_passthrough_ && view_ != nullptr) {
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
    if (view_ && !root.is_empty()) {
        const godot::CharString u = root.utf8();
        const DongStringView sv{u.get_data(), static_cast<size_t>(u.length())};
        (void)dong_view_v2_set_resource_root(view_, sv);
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
    const DongStringView sv{html_utf8.data(), html_utf8.size()};
    const DongResult rc = dong_view_v2_load_html(view_, sv);
    if (rc != DONG_RESULT_OK) {
        godot::UtilityFunctions::push_error("[DongGodot] dong_view_v2_load_html failed for: ", path);
        return false;
    }
    dong_host_ctx_v2_invalidate_view(host_ctx_, view_);
    if (script_holder_ && script_holder_->script) {
        (void)dong_script_v2_load_scripts_from_view(script_holder_->script, view_);
    }
    tick_and_build_drawlist(0.0);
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
    const DongStringView sv{html_utf8.get_data(), static_cast<size_t>(html_utf8.length())};
    const DongResult rc = dong_view_v2_load_html(view_, sv);
    if (rc != DONG_RESULT_OK) {
        return false;
    }
    dong_host_ctx_v2_invalidate_view(host_ctx_, view_);
    if (script_holder_ && script_holder_->script) {
        (void)dong_script_v2_load_scripts_from_view(script_holder_->script, view_);
    }
    tick_and_build_drawlist(0.0);
    queue_redraw();
    return true;
}

bool DongViewControl::load_tsfg_module(const godot::String& module_path) {
    if (!ensure_engine() || !script_holder_ || !script_holder_->script) return false;
    tsfg_module_path_ = module_path;

    const godot::String lower = module_path.to_lower();
    if (lower.ends_with(".tbc")) {
        godot::PackedByteArray bytes;
        if (!DongFileSystemBridge::read_file_bytes(module_path, bytes) || bytes.is_empty()) {
            godot::UtilityFunctions::push_error("[DongGodot] Failed to read .tbc module: ", module_path);
            return false;
        }
        const godot::CharString name_utf8 = module_path.utf8();
        const DongResult rc = dong_script_v2_load_bytecode(
            script_holder_->script,
            name_utf8.get_data(),
            bytes.ptr(),
            static_cast<size_t>(bytes.size()));
        if (rc != DONG_RESULT_OK) {
            godot::UtilityFunctions::push_error("[DongGodot] dong_script_v2_load_bytecode failed: ", module_path);
            return false;
        }
        queue_redraw();
        return true;
    }

    godot::String resolved_path = module_path;
    if (resolved_path.begins_with("res://") || resolved_path.begins_with("user://")) {
        if (godot::ProjectSettings* ps = godot::ProjectSettings::get_singleton()) {
            resolved_path = ps->globalize_path(resolved_path);
        }
    }
    const godot::CharString path_utf8 = resolved_path.utf8();
    const DongResult rc = dong_script_v2_load_module(script_holder_->script, path_utf8.get_data());
    if (rc != DONG_RESULT_OK) {
        godot::UtilityFunctions::push_error("[DongGodot] dong_script_v2_load_module failed: ", module_path);
        return false;
    }
    queue_redraw();
    return true;
}

bool DongViewControl::load_tsfg_static_module(const godot::String& module_slug) {
    if (!ensure_engine() || !script_holder_ || !script_holder_->script || module_slug.is_empty()) return false;
    const godot::CharString slug_utf8 = module_slug.utf8();
    const DongResult rc = dong_script_v2_load_static_module(script_holder_->script, slug_utf8.get_data());
    if (rc != DONG_RESULT_OK) {
        godot::UtilityFunctions::push_error("[DongGodot] dong_script_v2_load_static_module failed: ", module_slug);
        return false;
    }
    queue_redraw();
    return true;
}

bool DongViewControl::register_memory_font(const godot::String& family,
                                           const godot::PackedByteArray& bytes,
                                           int32_t weight,
                                           bool italic) {
    if (bytes.is_empty()) return false;
    const godot::CharString fam_utf8 = family.utf8();
    const bool ok = DongContextSingleton::register_memory_font(
        fam_utf8.get_data(), weight, italic ? 1 : 0, bytes.ptr(), static_cast<size_t>(bytes.size()));
    if (ok && host_ctx_ && view_) {
        dong_host_ctx_v2_invalidate_view(host_ctx_, view_);
        queue_redraw();
    }
    return ok;
}

int64_t DongViewControl::call_tsfg(const godot::String& export_name, const godot::Array& args) {
    if (!script_holder_ || !script_holder_->script || export_name.is_empty()) return 0;

    const int64_t argc = args.size();
    std::vector<DongScriptArgV2> c_args(static_cast<size_t>(argc));
    std::vector<godot::CharString> owned_strings;
    owned_strings.reserve(static_cast<size_t>(argc));

    for (int64_t i = 0; i < argc; ++i) {
        const godot::Variant& v = args[i];
        DongScriptArgV2& dst = c_args[static_cast<size_t>(i)];
        switch (v.get_type()) {
            case godot::Variant::BOOL:
                dst.type = DONG_SCRIPT_ARG_BOOL;
                dst.value.boolean = static_cast<bool>(v) ? 1 : 0;
                break;
            case godot::Variant::INT: {
                const int64_t iv = static_cast<int64_t>(v);
                if (iv >= INT32_MIN && iv <= INT32_MAX) {
                    dst.type = DONG_SCRIPT_ARG_I32;
                    dst.value.i32 = static_cast<int32_t>(iv);
                } else {
                    dst.type = DONG_SCRIPT_ARG_I64;
                    dst.value.i64 = iv;
                }
                break;
            }
            case godot::Variant::FLOAT:
                dst.type = DONG_SCRIPT_ARG_F64;
                dst.value.f64 = static_cast<double>(v);
                break;
            default: {
                owned_strings.push_back(godot::String(v).utf8());
                dst.type = DONG_SCRIPT_ARG_STRING;
                dst.value.str = owned_strings.back().get_data();
                break;
            }
        }
    }

    const godot::CharString fn_utf8 = export_name.utf8();
    int64_t result = 0;
    const DongResult rc = dong_script_v2_call(
        script_holder_->script,
        fn_utf8.get_data(),
        c_args.empty() ? nullptr : c_args.data(),
        static_cast<uint32_t>(c_args.size()),
        &result);
    if (rc != DONG_RESULT_OK) {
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
    if (!ensure_engine()) return false;

    auto shared = other->shared_script();
    if (!shared || !shared->script) {
        godot::UtilityFunctions::push_error("[DongGodot] share_script_from: source has no tsfg script engine");
        return false;
    }

    // Detach from any previous standalone script holder.
    if (script_holder_ && script_holder_ != shared) {
        auto& ls = script_holder_->listeners;
        ls.erase(std::remove(ls.begin(), ls.end(), this), ls.end());
        if (script_holder_->script && view_) {
            (void)dong_script_v2_detach_view(script_holder_->script, view_);
        }
    }

    script_holder_ = shared;
    if (std::find(shared->listeners.begin(), shared->listeners.end(), this) == shared->listeners.end()) {
        shared->listeners.push_back(this);
    }

    const godot::CharString name_utf8 = view_name.utf8();
    uint32_t out_view_id = 0u;
    const DongResult rc = dong_script_v2_attach_view(
        shared->script, view_, name_utf8.get_data(), &out_view_id);
    if (rc != DONG_RESULT_OK) {
        godot::UtilityFunctions::push_error(
            "[DongGodot] dong_script_v2_attach_view failed (rc=", static_cast<int32_t>(rc), ")");
        return false;
    }

    if (!html_path_.is_empty()) {
        load_html_file(html_path_);
    } else if (!inline_html_.is_empty()) {
        load_html(inline_html_, inline_base_root_);
    } else {
        tick_and_build_drawlist(0.0);
        queue_redraw();
    }
    return true;
}

int64_t DongViewControl::mount_tpak_file(const godot::String& tpak_path) {
    if (!ensure_engine() || !script_holder_ || !script_holder_->script) return -1;
    godot::PackedByteArray bytes;
    if (!DongFileSystemBridge::read_file_bytes(tpak_path, bytes) || bytes.is_empty()) {
        godot::UtilityFunctions::push_error("[DongGodot] Failed to read .tpak file: ", tpak_path);
        return -1;
    }
    uint64_t epoch = 0u;
    const DongResult rc = dong_script_v2_mount_tpak(
        script_holder_->script, bytes.ptr(), static_cast<size_t>(bytes.size()), &epoch);
    if (rc != DONG_RESULT_OK) {
        godot::UtilityFunctions::push_error("[DongGodot] dong_script_v2_mount_tpak failed: ", get_last_tsfg_error());
        return -1;
    }
    queue_redraw();
    return static_cast<int64_t>(epoch);
}

int64_t DongViewControl::rollback_tpak() {
    if (!script_holder_ || !script_holder_->script) return -1;
    uint64_t epoch = 0u;
    const DongResult rc = dong_script_v2_rollback_tpak(script_holder_->script, &epoch);
    if (rc != DONG_RESULT_OK) return -1;
    queue_redraw();
    return static_cast<int64_t>(epoch);
}

void DongViewControl::emit_tsfg_event(const godot::String& event_name, const godot::Variant& payload) {
    emit_signal("tsfg_event", event_name, payload);
}

godot::Dictionary DongViewControl::get_devtools_stats() const {
    godot::Dictionary d;
    DongHostContextStatsV2 s{};
    if (DongContextSingleton::get_stats(s)) {
        d["attached_views"] = static_cast<int64_t>(s.attached_views);
        d["font_count"] = static_cast<int64_t>(s.font_count);
        d["image_count"] = static_cast<int64_t>(s.image_count);
        d["last_glyph_count"] = static_cast<int64_t>(s.last_glyph_count);
    }
    d["drawlist_commands"] = static_cast<int64_t>(renderer_.last_command_count());
    d["viewport_width"] = static_cast<int64_t>(last_width_);
    d["viewport_height"] = static_cast<int64_t>(last_height_);
    d["tsfg_gc_alloc_total"] = get_gc_alloc_count();
    d["tsfg_last_trap_code"] = get_last_tsfg_trap();
    return d;
}

int64_t DongViewControl::hit_test_node(const godot::Vector2& pos) const {
    if (!view_) return 0;
    const int32_t px = static_cast<int32_t>(std::round(pos.x * current_dpi_scale_));
    const int32_t py = static_cast<int32_t>(std::round(pos.y * current_dpi_scale_));
    DongNodeHandle hit = DONG_NODE_HANDLE_INVALID;
    if (dong_view_v2_hit_test(view_, px, py, transparent_passthrough_ ? 1u : 0u, &hit) != DONG_RESULT_OK) {
        return 0;
    }
    return pack_handle(hit);
}

godot::String DongViewControl::inspect_node_json(int64_t node_id) const {
    if (!view_ || node_id <= 0) return godot::String();
    const DongNodeHandle h = unpack_handle(node_id);
    if (!dong_dom_is_alive(view_, h)) return godot::String();

    DongNodeKind kind = DONG_NODE_INVALID;
    (void)dong_dom_get_node_kind(view_, h, &kind);

    DongTaffyLayout lay{};
    (void)dong_view_v2_get_layout(view_, h, &lay);

    DongStringView text{};
    (void)dong_dom_get_text(view_, h, &text);
    const std::string text_esc = (text.ptr && text.len > 0u)
        ? json_escape(std::string_view(text.ptr, text.len))
        : std::string();

    char buf[512];
    std::snprintf(buf, sizeof(buf),
                  "{\"index\":%u,\"generation\":%u,\"kind\":%u,"
                  "\"x\":%.2f,\"y\":%.2f,\"width\":%.2f,\"height\":%.2f,\"text\":\"%s\"}",
                  h.index, h.generation, static_cast<unsigned>(kind),
                  lay.location.x, lay.location.y, lay.size.width, lay.size.height, text_esc.c_str());
    return godot::String::utf8(buf);
}

bool DongViewControl::set_node_inline_style(
    int64_t node_id,
    const godot::String& prop,
    const godot::String& value
) {
    if (!view_ || node_id <= 0 || prop.is_empty()) return false;
    const DongNodeHandle h = unpack_handle(node_id);
    if (!dong_dom_is_alive(view_, h)) return false;

    // Note: dong_tsfg_abi.h / dong_view_v2.h currently expose attributes and inline styles,
    // not computed DONG_PROP_CURSOR or element tag-name getters; map available public signals.
    DongAtomId style_atom = 0u;
    if (dong_atom_intern(view_, DongStringView{"style", 5u}, &style_atom) != DONG_RESULT_OK) {
        return false;
    }

    std::string style_str;
    DongStringView existing{};
    if (dong_dom_get_attr(view_, h, style_atom, &existing) == DONG_RESULT_OK && existing.ptr && existing.len > 0u) {
        style_str.assign(existing.ptr, existing.len);
        if (!style_str.empty() && style_str.back() != ';') style_str.push_back(';');
    }
    const godot::CharString p_utf8 = prop.utf8();
    const godot::CharString v_utf8 = value.utf8();
    style_str.append(p_utf8.get_data(), static_cast<size_t>(p_utf8.length()));
    style_str.push_back(':');
    style_str.append(v_utf8.get_data(), static_cast<size_t>(v_utf8.length()));
    style_str.push_back(';');

    const bool ok = dong_dom_set_attr(
        view_, h, style_atom, DongStringView{style_str.data(), style_str.size()}) == DONG_RESULT_OK;
    if (ok) {
        dong_view_v2_mark_dirty(view_);
        queue_redraw();
    }
    return ok;
}

int64_t DongViewControl::get_gc_alloc_count() const {
    return (script_holder_ && script_holder_->script)
        ? static_cast<int64_t>(dong_script_v2_get_gc_alloc_count(script_holder_->script))
        : 0;
}

int32_t DongViewControl::get_last_tsfg_trap() const {
    return (script_holder_ && script_holder_->script)
        ? dong_script_v2_get_last_trap(script_holder_->script)
        : 0;
}

godot::String DongViewControl::get_last_tsfg_error() const {
    if (!script_holder_ || !script_holder_->script) return godot::String();
    size_t len = 0u;
    if (dong_script_v2_get_last_error(script_holder_->script, nullptr, 0u, &len) != DONG_RESULT_OK || len == 0u) {
        return godot::String();
    }
    std::string buf(len, '\0');
    size_t written = 0u;
    if (dong_script_v2_get_last_error(script_holder_->script, buf.data(), buf.size() + 1u, &written) != DONG_RESULT_OK) {
        return godot::String();
    }
    return godot::String::utf8(buf.data(), static_cast<int64_t>(written));
}

void DongViewControl::inject_mouse_move(const godot::Vector2& local_pos) {
    if (!view_) return;
    last_mouse_x_ = static_cast<int32_t>(std::round(local_pos.x * current_dpi_scale_));
    last_mouse_y_ = static_cast<int32_t>(std::round(local_pos.y * current_dpi_scale_));
    (void)dong_view_v2_send_mouse_move(view_, last_mouse_x_, last_mouse_y_);
    update_cursor_shape(local_pos);
    queue_redraw();
}

void DongViewControl::inject_mouse_button(int32_t button_index, bool pressed, const godot::Vector2& local_pos) {
    if (!view_) return;
    last_mouse_x_ = static_cast<int32_t>(std::round(local_pos.x * current_dpi_scale_));
    last_mouse_y_ = static_cast<int32_t>(std::round(local_pos.y * current_dpi_scale_));
    (void)dong_view_v2_send_mouse_move(view_, last_mouse_x_, last_mouse_y_);
    (void)dong_view_v2_send_mouse_button(view_, button_index, pressed ? 1 : 0, last_mouse_x_, last_mouse_y_);
    sync_ime_state();
    queue_redraw();
}

void DongViewControl::inject_mouse_wheel(float delta_x, float delta_y) {
    if (!view_) return;
    (void)dong_view_v2_send_mouse_wheel(view_, last_mouse_x_, last_mouse_y_, delta_x, delta_y);
    queue_redraw();
}

bool DongViewControl::dispatch_key_input(const godot::Ref<godot::InputEventKey>& ke) {
    if (!view_ || !ke.is_valid()) return false;
    const godot::Key keycode = ke->get_keycode();
    const uint32_t dong_key = map_godot_key(static_cast<int64_t>(keycode));
    if (ke->is_pressed()) {
        const char32_t uc = static_cast<char32_t>(ke->get_unicode());
        if ((uc >= 0x20 && uc != 0x7F) ||
            keycode == godot::KEY_ENTER || keycode == godot::KEY_KP_ENTER ||
            keycode == godot::KEY_ESCAPE) {
            (void)dong_view_v2_clear_text_composition(view_);
        }
    }
    if (dong_key != DONG_KEY_UNKNOWN) {
        (void)dong_view_v2_send_key(view_, dong_key, ke->is_pressed() ? 1 : 0);
    }
    if (ke->is_pressed()) {
        const char32_t uc = static_cast<char32_t>(ke->get_unicode());
        if (uc >= 0x20 && uc != 0x7F) {
            godot::String s = godot::String::chr(static_cast<int64_t>(uc));
            const godot::CharString u8 = s.utf8();
            (void)dong_view_v2_send_text(
                view_, DongStringView{u8.get_data(), static_cast<size_t>(u8.length())});
        }
    }
    sync_ime_state();
    queue_redraw();
    return keycode != godot::KEY_F12 && keycode != godot::KEY_TAB && keycode != godot::KEY_ESCAPE;
}

void DongViewControl::inject_key_event(const godot::Ref<godot::InputEventKey>& key_event) {
    (void)dispatch_key_input(key_event);
}

void DongViewControl::_gui_input(const godot::Ref<godot::InputEvent>& event) {
    if (!view_ || !event.is_valid()) return;

    if (const auto* mm = godot::Object::cast_to<godot::InputEventMouseMotion>(event.ptr())) {
        inject_mouse_move(mm->get_position());
        return;
    }

    if (const auto* mb = godot::Object::cast_to<godot::InputEventMouseButton>(event.ptr())) {
        const godot::Vector2 pos = mb->get_position();
        const godot::MouseButton btn = mb->get_button_index();

        if (btn == godot::MOUSE_BUTTON_WHEEL_DOWN || btn == godot::MOUSE_BUTTON_WHEEL_UP ||
            btn == godot::MOUSE_BUTTON_WHEEL_LEFT || btn == godot::MOUSE_BUTTON_WHEEL_RIGHT) {
            if (mb->is_pressed()) {
                if (transparent_passthrough_ && hit_test_node(pos) == 0) {
                    return;
                }
                const float factor = std::max(1.0f, static_cast<float>(mb->get_factor()));
                float dx = 0.0f;
                float dy = 0.0f;
                if (btn == godot::MOUSE_BUTTON_WHEEL_DOWN) dy = 48.0f * factor;
                else if (btn == godot::MOUSE_BUTTON_WHEEL_UP) dy = -48.0f * factor;
                else if (btn == godot::MOUSE_BUTTON_WHEEL_RIGHT) dx = 48.0f * factor;
                else if (btn == godot::MOUSE_BUTTON_WHEEL_LEFT) dx = -48.0f * factor;
                last_mouse_x_ = static_cast<int32_t>(std::round(pos.x * current_dpi_scale_));
                last_mouse_y_ = static_cast<int32_t>(std::round(pos.y * current_dpi_scale_));
                inject_mouse_wheel(dx, dy);
                accept_event();
            }
            return;
        }

        // Dong v2 W3C 0-based mouse button convention: 0 = LEFT, 1 = MIDDLE, 2 = RIGHT.
        int32_t dong_btn = -1;
        if (btn == godot::MOUSE_BUTTON_LEFT) dong_btn = 0;
        else if (btn == godot::MOUSE_BUTTON_MIDDLE) dong_btn = 1;
        else if (btn == godot::MOUSE_BUTTON_RIGHT) dong_btn = 2;

        if (dong_btn >= 0) {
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
        if (dispatch_key_input(godot::Ref<godot::InputEventKey>(const_cast<godot::InputEventKey*>(ke)))) {
            accept_event();
        }
    }
}

uint32_t DongViewControl::map_godot_key(int64_t keycode) {
    // Map Godot Key enum -> Dong v2 USB HID Usage IDs (`include/dong_tsfg_abi.h`).
    if (keycode >= godot::KEY_A && keycode <= godot::KEY_Z) {
        return DONG_KEY_A + static_cast<uint32_t>(keycode - godot::KEY_A);
    }
    if (keycode >= godot::KEY_1 && keycode <= godot::KEY_9) {
        return DONG_KEY_1 + static_cast<uint32_t>(keycode - godot::KEY_1);
    }
    if (keycode == godot::KEY_0) {
        return DONG_KEY_0;
    }
    switch (keycode) {
        case godot::KEY_BACKSPACE: return DONG_KEY_BACKSPACE;
        case godot::KEY_TAB: return DONG_KEY_TAB;
        case godot::KEY_ENTER:
        case godot::KEY_KP_ENTER: return DONG_KEY_ENTER;
        case godot::KEY_ESCAPE: return DONG_KEY_ESCAPE;
        case godot::KEY_SPACE: return DONG_KEY_SPACE;
        case godot::KEY_MINUS: return DONG_KEY_MINUS;
        case godot::KEY_EQUAL: return DONG_KEY_EQUAL;
        case godot::KEY_BRACKETLEFT: return DONG_KEY_LBRACKET;
        case godot::KEY_BRACKETRIGHT: return DONG_KEY_RBRACKET;
        case godot::KEY_BACKSLASH: return DONG_KEY_BACKSLASH;
        case godot::KEY_SEMICOLON: return DONG_KEY_SEMICOLON;
        case godot::KEY_APOSTROPHE: return DONG_KEY_APOSTROPHE;
        case godot::KEY_QUOTELEFT: return DONG_KEY_GRAVE;
        case godot::KEY_COMMA: return DONG_KEY_COMMA;
        case godot::KEY_PERIOD: return DONG_KEY_PERIOD;
        case godot::KEY_SLASH: return DONG_KEY_SLASH;
        case godot::KEY_CAPSLOCK: return DONG_KEY_CAPS_LOCK;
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

} // namespace dong::godot_ext
