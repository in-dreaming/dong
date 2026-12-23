// SPDX-License-Identifier: MIT
#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include <godot_cpp/classes/control.hpp>
#include <godot_cpp/classes/input_event.hpp>
#include <godot_cpp/classes/input_event_key.hpp>
#include <godot_cpp/variant/array.hpp>
#include <godot_cpp/variant/dictionary.hpp>
#include <godot_cpp/variant/packed_byte_array.hpp>
#include <godot_cpp/variant/string.hpp>
#include <godot_cpp/variant/variant.hpp>
#include <godot_cpp/variant/vector2.hpp>

#include "dong_drawlist_renderer.hpp"
#include "dong_drawlist_v2.h"
#include "dong_script_v2.h"
#include "dong_view_v2.h"

namespace dong::godot_ext {

// Godot 4.3+ 2D Control node hosting an embedded Dong v2 HTML/CSS/tsfg view.
// Supports transparent hit-test passthrough, HiDPI scaling, multi-view shared tsfg scripts,
// signed .tpak live-patching, res:// (.pck) asset loading, and DevTools inspection.
class DongViewControl : public godot::Control {
    GDCLASS(DongViewControl, godot::Control)

public:
    struct SharedScriptHolder {
        DongScriptEngineV2* script = nullptr;
        std::vector<DongViewControl*> listeners;

        explicit SharedScriptHolder(DongScriptEngineV2* s) : script(s) {}
        ~SharedScriptHolder() {
            if (script) {
                dong_script_v2_set_host_event_callback(script, nullptr, nullptr);
                dong_script_v2_destroy(script);
                script = nullptr;
            }
        }
    };

    DongViewControl();
    ~DongViewControl() override;

    void _ready() override;
    void _process(double delta) override;
    void _draw() override;
    void _gui_input(const godot::Ref<godot::InputEvent>& event) override;
    bool _has_point(const godot::Vector2& p_point) const override;
    void _notification(int p_what);

    // Inspector properties
    void set_html_path(const godot::String& path);
    godot::String get_html_path() const;

    void set_tsfg_module_path(const godot::String& path);
    godot::String get_tsfg_module_path() const;

    void set_resource_root(const godot::String& root);
    godot::String get_resource_root() const;

    void set_auto_load(bool enabled);
    bool get_auto_load() const;

    void set_transparent_passthrough(bool enabled);
    bool get_transparent_passthrough() const;

    void set_dpi_scale_aware(bool enabled);
    bool get_dpi_scale_aware() const;

    // Content & tsfg script API exposed to GDScript
    bool load_html_file(const godot::String& path);
    bool load_html(const godot::String& html, const godot::String& base_root = godot::String());
    bool load_tsfg_module(const godot::String& module_path);
    bool load_tsfg_static_module(const godot::String& module_slug);
    bool register_memory_font(const godot::String& family,
                              const godot::PackedByteArray& bytes,
                              int32_t weight = 400,
                              bool italic = false);
    int64_t call_tsfg(const godot::String& export_name, const godot::Array& args = godot::Array());
    bool share_script_from(DongViewControl* other, const godot::String& view_name);
    int64_t mount_tpak_file(const godot::String& tpak_path);
    int64_t rollback_tpak();
    void emit_tsfg_event(const godot::String& event_name, const godot::Variant& payload);

    // DevTools & Hit-testing API
    godot::Dictionary get_devtools_stats() const;
    int64_t hit_test_node(const godot::Vector2& pos) const;
    godot::String inspect_node_json(int64_t node_id) const;
    bool set_node_inline_style(int64_t node_id, const godot::String& prop, const godot::String& value);
    int64_t get_gc_alloc_count() const;
    int32_t get_last_tsfg_trap() const;
    godot::String get_last_tsfg_error() const;

    // Direct mouse/key injection helpers (also used by DongScreen3D raycast forwarding)
    // Mouse button index uses W3C 0-based convention: 0 = LEFT, 1 = MIDDLE, 2 = RIGHT.
    void inject_mouse_move(const godot::Vector2& local_pos);
    void inject_mouse_button(int32_t button_index, bool pressed, const godot::Vector2& local_pos);
    void inject_mouse_wheel(float delta_x, float delta_y);
    void inject_key_event(const godot::Ref<godot::InputEventKey>& key_event);

    // Install/uninstall Godot DisplayServer clipboard & HTTPClient platform bridges.
    static void install_platform_bridges();
    static void uninstall_platform_bridges();

    DongView* raw_view() const { return view_; }
    std::shared_ptr<SharedScriptHolder> shared_script() const { return script_holder_; }

protected:
    static void _bind_methods();

private:
    bool ensure_engine();
    void destroy_engine();
    void sync_viewport_size();
    float compute_dpi_scale() const;
    void tick_and_build_drawlist(double dt_seconds);
    void sync_ime_state();
    void update_cursor_shape(const godot::Vector2& local_pos);
    bool dispatch_key_input(const godot::Ref<godot::InputEventKey>& ke);

    static void on_host_event_trampoline(const char* event_name, const char* payload_utf8, void* user_data);
    static uint32_t map_godot_key(int64_t keycode);
    static int64_t pack_handle(DongNodeHandle h);
    static DongNodeHandle unpack_handle(int64_t packed);

    DongHostContextV2* host_ctx_ = nullptr;
    DongView* view_ = nullptr;
    std::shared_ptr<SharedScriptHolder> script_holder_;
    bool context_acquired_ = false;

    uint32_t last_width_ = 0u;
    uint32_t last_height_ = 0u;
    int32_t last_mouse_x_ = 0;
    int32_t last_mouse_y_ = 0;
    float current_dpi_scale_ = 1.0f;
    bool ime_active_ = false;
    int32_t active_ime_codepoints_ = 0;
    godot::Vector2 last_ime_pos_ = godot::Vector2(-1.0f, -1.0f);

    godot::String html_path_;
    godot::String inline_html_;
    godot::String inline_base_root_;
    godot::String tsfg_module_path_;
    godot::String resource_root_ = "res://";
    bool auto_load_ = true;
    bool transparent_passthrough_ = true;
    bool dpi_scale_aware_ = true;

    DongDrawListRenderer renderer_;
};

} // namespace dong::godot_ext
