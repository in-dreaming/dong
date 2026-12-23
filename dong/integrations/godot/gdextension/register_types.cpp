// SPDX-License-Identifier: MIT
#include "register_types.hpp"

#include "dong_context_singleton.hpp"
#include "dong_filesystem_bridge.hpp"
#include "dong_screen_3d.hpp"
#include "dong_view_control.hpp"

#include <gdextension_interface.h>
#include <godot_cpp/core/defs.hpp>
#include <godot_cpp/godot.hpp>
#include <godot_cpp/variant/utility_functions.hpp>

#include "dong_drawlist_v2.h"
#include "dong_tsfg_abi.h"

namespace dong::godot_ext {

static bool g_dong_module_active = false;

void initialize_dong_module(godot::ModuleInitializationLevel p_level) {
    if (p_level != godot::MODULE_INITIALIZATION_LEVEL_SCENE) {
        return;
    }

    if (dong_tsfg_verify_abi(DONG_TSFG_ABI_VERSION, DONG_TSFG_ABI_SCHEMA_HASH) != DONG_RESULT_OK) {
        godot::UtilityFunctions::push_error(
            "[DongGodot] Dong v2 ABI mismatch: runtime_ver=",
            static_cast<int64_t>(dong_tsfg_get_abi_version()),
            " expected=", static_cast<int64_t>(DONG_TSFG_ABI_VERSION),
            ". Refusing to load extension.");
        return;
    }

    uint32_t layout_info[4] = {0u, 0u, 0u, 0u};
    const uint32_t count = dong_drawlist_v2_layout_info(layout_info, 4u);
    if (count < 3u ||
        layout_info[0] != DONG_DRAWLIST_V2_ABI_VERSION ||
        layout_info[2] != static_cast<uint32_t>(sizeof(DongDrawCmdV2))) {
        godot::UtilityFunctions::push_error(
            "[DongGodot] DongDrawListV2 ABI layout mismatch: runtime_abi=",
            static_cast<int64_t>(layout_info[0]),
            " cmd_size=", static_cast<int64_t>(layout_info[2]),
            " compiled_cmd_size=", static_cast<int64_t>(sizeof(DongDrawCmdV2)),
            ". Refusing to load extension.");
        return;
    }

    DongFileSystemBridge::install();
    DongViewControl::install_platform_bridges();
    if (!DongContextSingleton::initialize()) {
        DongViewControl::uninstall_platform_bridges();
        DongFileSystemBridge::uninstall();
        return;
    }

    GDREGISTER_CLASS(DongViewControl);
    GDREGISTER_CLASS(DongScreen3D);
    g_dong_module_active = true;
}

void uninitialize_dong_module(godot::ModuleInitializationLevel p_level) {
    if (p_level != godot::MODULE_INITIALIZATION_LEVEL_SCENE) {
        return;
    }
    if (!g_dong_module_active) {
        return;
    }
    DongContextSingleton::shutdown();
    DongViewControl::uninstall_platform_bridges();
    DongFileSystemBridge::uninstall();
    g_dong_module_active = false;
}

} // namespace dong::godot_ext

extern "C" {

GDExtensionBool GDE_EXPORT dong_godot_library_init(
    GDExtensionInterfaceGetProcAddress p_get_proc_address,
    const GDExtensionClassLibraryPtr p_library,
    GDExtensionInitialization* r_initialization
) {
    godot::GDExtensionBinding::InitObject init_obj(p_get_proc_address, p_library, r_initialization);
    init_obj.register_initializer(dong::godot_ext::initialize_dong_module);
    init_obj.register_terminator(dong::godot_ext::uninitialize_dong_module);
    init_obj.set_minimum_library_initialization_level(godot::MODULE_INITIALIZATION_LEVEL_SCENE);
    return init_obj.init();
}

}
