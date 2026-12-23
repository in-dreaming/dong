// SPDX-License-Identifier: MIT
#pragma once

#include <cstdint>

#include <godot_cpp/classes/area3d.hpp>
#include <godot_cpp/classes/box_shape3d.hpp>
#include <godot_cpp/classes/collision_shape3d.hpp>
#include <godot_cpp/classes/input_event.hpp>
#include <godot_cpp/classes/mesh_instance3d.hpp>
#include <godot_cpp/classes/node3d.hpp>
#include <godot_cpp/classes/quad_mesh.hpp>
#include <godot_cpp/classes/standard_material3d.hpp>
#include <godot_cpp/classes/sub_viewport.hpp>
#include <godot_cpp/variant/array.hpp>
#include <godot_cpp/variant/dictionary.hpp>
#include <godot_cpp/variant/string.hpp>
#include <godot_cpp/variant/variant.hpp>
#include <godot_cpp/variant/vector2.hpp>
#include <godot_cpp/variant/vector2i.hpp>
#include <godot_cpp/variant/vector3.hpp>

#include "dong_view_control.hpp"

namespace dong::godot_ext {

// Godot 4.3+ 3D Spatial HTML/tsfg Screen node (`DongScreen3D : Node3D`).
// Internally owns a transparent `SubViewport` -> `DongViewControl`, a `MeshInstance3D` (`QuadMesh`
// sampling the `ViewportTexture`), and an `Area3D` collider mapping 3D raycast hits to 2D UI input.
class DongScreen3D : public godot::Node3D {
    GDCLASS(DongScreen3D, godot::Node3D)

public:
    DongScreen3D();
    ~DongScreen3D() override = default;

    void _ready() override;
    void _unhandled_input(const godot::Ref<godot::InputEvent>& event) override;

    // Exported properties
    void set_screen_size(const godot::Vector2& size);
    godot::Vector2 get_screen_size() const;

    void set_pixel_size(const godot::Vector2i& size);
    godot::Vector2i get_pixel_size() const;

    void set_html_path(const godot::String& path);
    godot::String get_html_path() const;

    void set_tsfg_module_path(const godot::String& path);
    godot::String get_tsfg_module_path() const;

    void set_unshaded(bool enabled);
    bool get_unshaded() const;

    void set_double_sided(bool enabled);
    bool get_double_sided() const;

    // GDScript API
    DongViewControl* get_view_control() const { return view_control_; }
    bool load_html_file(const godot::String& path);
    bool load_html(const godot::String& html, const godot::String& base_root = godot::String());
    bool load_tsfg_module(const godot::String& module_path);
    int64_t call_tsfg(const godot::String& export_name, const godot::Array& args = godot::Array());
    bool share_script_from(DongViewControl* other, const godot::String& view_name);
    bool share_script_from_screen(DongScreen3D* other_screen, const godot::String& view_name);
    godot::Dictionary get_devtools_stats() const;

protected:
    static void _bind_methods();

private:
    void ensure_scene_rig();
    void update_geometry_and_material();
    void on_area_input_event(godot::Node* camera,
                             const godot::Ref<godot::InputEvent>& event,
                             const godot::Vector3& position,
                             const godot::Vector3& normal,
                             int32_t shape_idx);
    void on_child_tsfg_event(const godot::String& event_name, const godot::Variant& payload);
    godot::Vector2 world_point_to_pixel(const godot::Vector3& world_pos) const;

    godot::SubViewport* sub_viewport_ = nullptr;
    DongViewControl* view_control_ = nullptr;
    godot::MeshInstance3D* mesh_instance_ = nullptr;
    godot::Area3D* input_area_ = nullptr;
    godot::CollisionShape3D* collision_shape_ = nullptr;

    godot::Ref<godot::QuadMesh> quad_mesh_;
    godot::Ref<godot::StandardMaterial3D> material_;
    godot::Ref<godot::BoxShape3D> box_shape_;

    godot::Vector2 screen_size_ = godot::Vector2(2.0f, 1.2f);
    godot::Vector2i pixel_size_ = godot::Vector2i(800, 600);
    godot::String html_path_;
    godot::String tsfg_module_path_;
    bool unshaded_ = true;
    bool double_sided_ = false;
    bool screen_focused_ = false;
};

} // namespace dong::godot_ext
