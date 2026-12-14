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

#include "dong.h"
#include "dong_drawlist.h"

namespace dong::godot_ext {

static bool g_dong_module_active = false;

void initialize_dong_module(godot::ModuleInitializationLevel p_level) {
    if (p_level != godot::MODULE_INITIALIZATION_LEVEL_SCENE) {
        return;
    }

    const uint32_t core_api = dong_get_api_version();
    if (core_api != DONG_API_VERSION) {
        godot::UtilityFunctions::push_error(
            "[DongGodot] Dong Core API version mismatch: runtime=", static_cast<int64_t>(core_api),
            " compiled=", static_cast<int64_t>(DONG_API_VERSION), ". Refusing to load extension.");
        return;
    }

    const uint32_t dl_abi = dong_drawlist_get_abi_version();
    if (dl_abi != DONG_DRAWLIST_ABI_VERSION) {
        godot::UtilityFunctions::push_error(
            "[DongGodot] DongDrawList ABI version mismatch: runtime=", static_cast<int64_t>(dl_abi),
            " compiled=", static_cast<int64_t>(DONG_DRAWLIST_ABI_VERSION), ". Refusing to load extension.");
        return;
    }

    DongFileSystemBridge::install();
    if (!DongContextSingleton::initialize()) {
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
