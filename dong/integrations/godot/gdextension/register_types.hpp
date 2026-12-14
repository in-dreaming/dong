// SPDX-License-Identifier: MIT
#pragma once

#include <godot_cpp/core/class_db.hpp>

namespace dong::godot_ext {

void initialize_dong_module(godot::ModuleInitializationLevel p_level);
void uninitialize_dong_module(godot::ModuleInitializationLevel p_level);

} // namespace dong::godot_ext
