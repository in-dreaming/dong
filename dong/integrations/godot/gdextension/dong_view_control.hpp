// SPDX-License-Identifier: MIT
#pragma once

#include <cstdint>

#include <godot_cpp/classes/control.hpp>
#include <godot_cpp/classes/input_event.hpp>
#include <godot_cpp/variant/array.hpp>
#include <godot_cpp/variant/dictionary.hpp>
#include <godot_cpp/variant/string.hpp>
#include <godot_cpp/variant/variant.hpp>
#include <godot_cpp/variant/vector2.hpp>

#include "dong.h"
#include "dong_drawlist_renderer.hpp"

namespace dong::godot_ext {

// Godot 4.3+ 2D Control node hosting an embedded Dong HTML/CSS/tsfg view.
// Supports transparent hit-test passthrough, HiDPI scaling, multi-view shared tsfg scripts,
// res:// (.pck) asset loading, and live DevTools inspection.
class DongViewControl : public godot::Control {
    GDCLASS(DongViewControl, godot::Control)

public:
    DongViewControl();
    ~DongViewControl() override;

    // Godot lifecycle overrides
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
    int64_t call_tsfg(const godot::String& export_name, const godot::Array& args = godot::Array());
    bool share_script_from(DongViewControl* other, const godot::String& view_name);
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
    void inject_mouse_move(const godot::Vector2& local_pos);
    void inject_mouse_button(int32_t button_index, bool pressed, const godot::Vector2& local_pos);
    void inject_mouse_wheel(float delta_x, float delta_y);

    dong_engine_t* raw_engine() const { return engine_; }

protected:
    static void _bind_methods();

private:
    bool ensure_engine();
    void destroy_engine();
    void sync_viewport_size();
    float compute_dpi_scale() const;
    static void on_host_event_trampoline(const char* event_name, const char* payload_utf8, void* user_data);
    static uint32_t map_godot_key(int64_t keycode);
    static godot::Control::CursorShape map_css_cursor(const char* cursor_name);

    dong_engine_t* engine_ = nullptr;
    bool context_acquired_ = false;
    uint32_t last_width_ = 0u;
    uint32_t last_height_ = 0u;
    float current_dpi_scale_ = 1.0f;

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
