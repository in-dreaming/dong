// SPDX-License-Identifier: MIT
#include "dong_screen_3d.hpp"

#include <algorithm>

#include <godot_cpp/classes/base_material3d.hpp>
#include <godot_cpp/classes/engine.hpp>
#include <godot_cpp/classes/input_event_key.hpp>
#include <godot_cpp/classes/input_event_mouse_button.hpp>
#include <godot_cpp/classes/input_event_mouse_motion.hpp>
#include <godot_cpp/classes/viewport.hpp>
#include <godot_cpp/classes/viewport_texture.hpp>
#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/variant/callable.hpp>

namespace dong::godot_ext {

DongScreen3D::DongScreen3D() = default;

void DongScreen3D::_bind_methods() {
    using namespace godot;

    ClassDB::bind_method(D_METHOD("set_screen_size", "size"), &DongScreen3D::set_screen_size);
    ClassDB::bind_method(D_METHOD("get_screen_size"), &DongScreen3D::get_screen_size);
    ADD_PROPERTY(PropertyInfo(Variant::VECTOR2, "screen_size"), "set_screen_size", "get_screen_size");

    ClassDB::bind_method(D_METHOD("set_pixel_size", "size"), &DongScreen3D::set_pixel_size);
    ClassDB::bind_method(D_METHOD("get_pixel_size"), &DongScreen3D::get_pixel_size);
    ADD_PROPERTY(PropertyInfo(Variant::VECTOR2I, "pixel_size"), "set_pixel_size", "get_pixel_size");

    ClassDB::bind_method(D_METHOD("set_html_path", "path"), &DongScreen3D::set_html_path);
    ClassDB::bind_method(D_METHOD("get_html_path"), &DongScreen3D::get_html_path);
    ADD_PROPERTY(PropertyInfo(Variant::STRING, "html_path", PROPERTY_HINT_FILE, "*.html,*.htm"),
                 "set_html_path", "get_html_path");

    ClassDB::bind_method(D_METHOD("set_tsfg_module_path", "path"), &DongScreen3D::set_tsfg_module_path);
    ClassDB::bind_method(D_METHOD("get_tsfg_module_path"), &DongScreen3D::get_tsfg_module_path);
    ADD_PROPERTY(PropertyInfo(Variant::STRING, "tsfg_module_path", PROPERTY_HINT_FILE, "*.tbc,*.so,*.dll,*.dylib"),
                 "set_tsfg_module_path", "get_tsfg_module_path");

    ClassDB::bind_method(D_METHOD("set_unshaded", "enabled"), &DongScreen3D::set_unshaded);
    ClassDB::bind_method(D_METHOD("get_unshaded"), &DongScreen3D::get_unshaded);
    ADD_PROPERTY(PropertyInfo(Variant::BOOL, "unshaded"), "set_unshaded", "get_unshaded");

    ClassDB::bind_method(D_METHOD("set_double_sided", "enabled"), &DongScreen3D::set_double_sided);
    ClassDB::bind_method(D_METHOD("get_double_sided"), &DongScreen3D::get_double_sided);
    ADD_PROPERTY(PropertyInfo(Variant::BOOL, "double_sided"), "set_double_sided", "get_double_sided");

    ClassDB::bind_method(D_METHOD("get_view_control"), &DongScreen3D::get_view_control);
    ClassDB::bind_method(D_METHOD("load_html_file", "path"), &DongScreen3D::load_html_file);
    ClassDB::bind_method(D_METHOD("load_html", "html", "base_root"),
                         &DongScreen3D::load_html, DEFVAL(String()));
    ClassDB::bind_method(D_METHOD("load_tsfg_module", "module_path"), &DongScreen3D::load_tsfg_module);
    ClassDB::bind_method(D_METHOD("call_tsfg", "export_name", "args"),
                         &DongScreen3D::call_tsfg, DEFVAL(Array()));
    ClassDB::bind_method(D_METHOD("share_script_from", "other", "view_name"),
                         &DongScreen3D::share_script_from);
    ClassDB::bind_method(D_METHOD("share_script_from_screen", "other_screen", "view_name"),
                         &DongScreen3D::share_script_from_screen);
    ClassDB::bind_method(D_METHOD("get_devtools_stats"), &DongScreen3D::get_devtools_stats);

    ClassDB::bind_method(D_METHOD("_on_area_input_event", "camera", "event", "position", "normal", "shape_idx"),
                         &DongScreen3D::on_area_input_event);
    ClassDB::bind_method(D_METHOD("_on_child_tsfg_event", "event_name", "payload"),
                         &DongScreen3D::on_child_tsfg_event);

    ADD_SIGNAL(MethodInfo("tsfg_event",
                          PropertyInfo(Variant::STRING, "event_name"),
                          PropertyInfo(Variant::NIL, "payload")));
}

void DongScreen3D::ensure_scene_rig() {
    if (sub_viewport_ != nullptr) return;

    sub_viewport_ = memnew(godot::SubViewport);
    sub_viewport_->set_name("DongSubViewport");
    sub_viewport_->set_size(pixel_size_);
    sub_viewport_->set_transparent_background(true);
    sub_viewport_->set_update_mode(godot::SubViewport::UPDATE_ALWAYS);
    sub_viewport_->set_clear_mode(godot::SubViewport::CLEAR_MODE_ALWAYS);
    sub_viewport_->set_disable_3d(true);
    add_child(sub_viewport_);

    view_control_ = memnew(DongViewControl);
    view_control_->set_name("DongViewControl");
    view_control_->set_dpi_scale_aware(false);
    view_control_->set_transparent_passthrough(false);
    view_control_->set_auto_load(false);
    view_control_->set_size(godot::Vector2(static_cast<float>(pixel_size_.x), static_cast<float>(pixel_size_.y)));
    view_control_->connect("tsfg_event", godot::Callable(this, "_on_child_tsfg_event"));
    sub_viewport_->add_child(view_control_);

    quad_mesh_.instantiate();
    material_.instantiate();
    material_->set_transparency(godot::BaseMaterial3D::TRANSPARENCY_ALPHA);
    material_->set_texture(godot::BaseMaterial3D::TEXTURE_ALBEDO, sub_viewport_->get_texture());

    mesh_instance_ = memnew(godot::MeshInstance3D);
    mesh_instance_->set_name("DongScreenMesh");
    mesh_instance_->set_mesh(quad_mesh_);
    mesh_instance_->set_material_override(material_);
    add_child(mesh_instance_);

    input_area_ = memnew(godot::Area3D);
    input_area_->set_name("DongInputArea");
    input_area_->set_ray_pickable(true);
    input_area_->connect("input_event", godot::Callable(this, "_on_area_input_event"));
    add_child(input_area_);

    box_shape_.instantiate();
    collision_shape_ = memnew(godot::CollisionShape3D);
    collision_shape_->set_name("DongCollider");
    collision_shape_->set_shape(box_shape_);
    input_area_->add_child(collision_shape_);

    update_geometry_and_material();
}

void DongScreen3D::update_geometry_and_material() {
    if (quad_mesh_.is_valid()) {
        quad_mesh_->set_size(screen_size_);
    }
    if (box_shape_.is_valid()) {
        box_shape_->set_size(godot::Vector3(screen_size_.x, screen_size_.y, 0.02f));
    }
    if (material_.is_valid()) {
        material_->set_shading_mode(unshaded_
            ? godot::BaseMaterial3D::SHADING_MODE_UNSHADED
            : godot::BaseMaterial3D::SHADING_MODE_PER_PIXEL);
        material_->set_cull_mode(double_sided_
            ? godot::BaseMaterial3D::CULL_DISABLED
            : godot::BaseMaterial3D::CULL_BACK);
    }
    if (sub_viewport_) {
        sub_viewport_->set_size(pixel_size_);
    }
    if (view_control_) {
        view_control_->set_size(godot::Vector2(static_cast<float>(pixel_size_.x), static_cast<float>(pixel_size_.y)));
    }
}

void DongScreen3D::_ready() {
    if (godot::Engine::get_singleton()->is_editor_hint()) {
        return;
    }
    ensure_scene_rig();
    if (!html_path_.is_empty()) {
        load_html_file(html_path_);
    }
    if (!tsfg_module_path_.is_empty()) {
        load_tsfg_module(tsfg_module_path_);
    }
    set_process_unhandled_input(true);
}

void DongScreen3D::_unhandled_input(const godot::Ref<godot::InputEvent>& event) {
    if (!screen_focused_ || !view_control_ || !event.is_valid()) return;
    if (const auto* ke = godot::Object::cast_to<godot::InputEventKey>(event.ptr())) {
        view_control_->inject_key_event(
            godot::Ref<godot::InputEventKey>(const_cast<godot::InputEventKey*>(ke)));
    }
}

void DongScreen3D::set_screen_size(const godot::Vector2& size) {
    screen_size_ = godot::Vector2(std::max(0.05f, size.x), std::max(0.05f, size.y));
    update_geometry_and_material();
}
godot::Vector2 DongScreen3D::get_screen_size() const { return screen_size_; }

void DongScreen3D::set_pixel_size(const godot::Vector2i& size) {
    pixel_size_ = godot::Vector2i(std::max(16, size.x), std::max(16, size.y));
    update_geometry_and_material();
}
godot::Vector2i DongScreen3D::get_pixel_size() const { return pixel_size_; }

void DongScreen3D::set_html_path(const godot::String& path) { html_path_ = path; }
godot::String DongScreen3D::get_html_path() const { return html_path_; }

void DongScreen3D::set_tsfg_module_path(const godot::String& path) { tsfg_module_path_ = path; }
godot::String DongScreen3D::get_tsfg_module_path() const { return tsfg_module_path_; }

void DongScreen3D::set_unshaded(bool enabled) {
    unshaded_ = enabled;
    update_geometry_and_material();
}
bool DongScreen3D::get_unshaded() const { return unshaded_; }

void DongScreen3D::set_double_sided(bool enabled) {
    double_sided_ = enabled;
    update_geometry_and_material();
}
bool DongScreen3D::get_double_sided() const { return double_sided_; }

bool DongScreen3D::load_html_file(const godot::String& path) {
    ensure_scene_rig();
    html_path_ = path;
    return view_control_ ? view_control_->load_html_file(path) : false;
}

bool DongScreen3D::load_html(const godot::String& html, const godot::String& base_root) {
    ensure_scene_rig();
    return view_control_ ? view_control_->load_html(html, base_root) : false;
}

bool DongScreen3D::load_tsfg_module(const godot::String& module_path) {
    ensure_scene_rig();
    tsfg_module_path_ = module_path;
    return view_control_ ? view_control_->load_tsfg_module(module_path) : false;
}

int64_t DongScreen3D::call_tsfg(const godot::String& export_name, const godot::Array& args) {
    return view_control_ ? view_control_->call_tsfg(export_name, args) : 0;
}

bool DongScreen3D::share_script_from(DongViewControl* other, const godot::String& view_name) {
    ensure_scene_rig();
    if (!view_control_ || !other || other == view_control_) return false;
    return view_control_->share_script_from(other, view_name);
}

bool DongScreen3D::share_script_from_screen(DongScreen3D* other_screen, const godot::String& view_name) {
    if (!other_screen || other_screen == this) return false;
    other_screen->ensure_scene_rig();
    return share_script_from(other_screen->get_view_control(), view_name);
}

godot::Dictionary DongScreen3D::get_devtools_stats() const {
    return view_control_ ? view_control_->get_devtools_stats() : godot::Dictionary();
}

godot::Vector2 DongScreen3D::world_point_to_pixel(const godot::Vector3& world_pos) const {
    const godot::Vector3 local = to_local(world_pos);
    const float u = std::clamp((local.x / std::max(1e-4f, screen_size_.x)) + 0.5f, 0.0f, 1.0f);
    const float v = std::clamp(0.5f - (local.y / std::max(1e-4f, screen_size_.y)), 0.0f, 1.0f);
    return godot::Vector2(u * static_cast<float>(pixel_size_.x),
                          v * static_cast<float>(pixel_size_.y));
}

void DongScreen3D::on_area_input_event(
    godot::Node* /*camera*/,
    const godot::Ref<godot::InputEvent>& event,
    const godot::Vector3& position,
    const godot::Vector3& /*normal*/,
    int32_t /*shape_idx*/
) {
    if (!view_control_ || !event.is_valid()) return;
    const godot::Vector2 px = world_point_to_pixel(position);

    if (godot::Object::cast_to<godot::InputEventMouseMotion>(event.ptr()) != nullptr) {
        view_control_->inject_mouse_move(px);
        return;
    }

    if (const auto* ke = godot::Object::cast_to<godot::InputEventKey>(event.ptr())) {
        view_control_->inject_key_event(
            godot::Ref<godot::InputEventKey>(const_cast<godot::InputEventKey*>(ke)));
        return;
    }

    if (const auto* mb = godot::Object::cast_to<godot::InputEventMouseButton>(event.ptr())) {
        const godot::MouseButton btn = mb->get_button_index();
        if (btn == godot::MOUSE_BUTTON_WHEEL_DOWN || btn == godot::MOUSE_BUTTON_WHEEL_UP) {
            if (mb->is_pressed()) {
                const float factor = std::max(1.0f, static_cast<float>(mb->get_factor()));
                const float dy = (btn == godot::MOUSE_BUTTON_WHEEL_DOWN) ? (48.0f * factor) : (-48.0f * factor);
                view_control_->inject_mouse_move(px);
                view_control_->inject_mouse_wheel(0.0f, dy);
            }
            return;
        }
        // Dong v2 W3C 0-based mouse button convention: 0 = LEFT, 1 = MIDDLE, 2 = RIGHT.
        int32_t dong_btn = -1;
        if (btn == godot::MOUSE_BUTTON_LEFT) dong_btn = 0;
        else if (btn == godot::MOUSE_BUTTON_MIDDLE) dong_btn = 1;
        else if (btn == godot::MOUSE_BUTTON_RIGHT) dong_btn = 2;
        if (dong_btn >= 0) {
            if (mb->is_pressed()) {
                screen_focused_ = true;
            }
            view_control_->inject_mouse_button(dong_btn, mb->is_pressed(), px);
        }
    }
}

void DongScreen3D::on_child_tsfg_event(const godot::String& event_name, const godot::Variant& payload) {
    emit_signal("tsfg_event", event_name, payload);
}

} // namespace dong::godot_ext
