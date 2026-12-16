cmake_minimum_required(VERSION 3.16)
project(dong LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 11)

# Build type
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# =============================================================================
# macOS / Linux: Ensure installed executables and shared libs locate sibling libs
# =============================================================================
if(APPLE)
    set(CMAKE_MACOSX_RPATH ON)
    set(CMAKE_INSTALL_RPATH "@executable_path/../lib")
    set(CMAKE_BUILD_WITH_INSTALL_RPATH ON)
elseif(UNIX)
    set(CMAKE_INSTALL_RPATH "$ORIGIN/../lib:$ORIGIN")
    set(CMAKE_BUILD_WITH_INSTALL_RPATH ON)
endif()

# Android 15+ (API 35+) 16 KB ELF page alignment across all shared targets (dong, dong_gpu_backend, dong_appcore, etc.)
if(ANDROID)
    add_link_options(-Wl,-z,max-page-size=16384 -Wl,-z,common-page-size=16384)
endif()

# Graphics backend: gpu (in-dreaming/gpu + Slang, sole GPU backend) | none (core/headless)
set(DONG_BACKEND "gpu" CACHE STRING "Graphics backend: gpu | none")
set_property(CACHE DONG_BACKEND PROPERTY STRINGS gpu none)
if(NOT DONG_BACKEND MATCHES "^(gpu|none)$")
    message(FATAL_ERROR "Invalid DONG_BACKEND='${DONG_BACKEND}' (expected gpu or none)")
endif()
if(DONG_BACKEND STREQUAL "gpu")
    add_compile_definitions(DONG_BACKEND_GPU=1)
else()
    add_compile_definitions(DONG_BACKEND_NONE=1)
endif()

# Windows MSVC runtime
if(WIN32 AND NOT MINGW)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")
    add_compile_options(/MD)
endif()

# =============================================================================
# Binary size optimization (controlled by -DDONG_OPTIMIZE_SIZE=ON)
# =============================================================================
option(DONG_OPTIMIZE_SIZE "Optimize for binary size (LTO, /O1, no RTTI, etc.)" OFF)

if(DONG_OPTIMIZE_SIZE)
    if(WIN32 AND NOT MINGW)
        string(REPLACE "/O2" "/O1" CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE}")
        string(REPLACE "/O2" "/O1" CMAKE_C_FLAGS_RELEASE "${CMAKE_C_FLAGS_RELEASE}")
    else()
        string(REPLACE "-O2" "-Os" CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE}")
        string(REPLACE "-O2" "-Os" CMAKE_C_FLAGS_RELEASE "${CMAKE_C_FLAGS_RELEASE}")
    endif()

    include(CheckIPOSupported)
    check_ipo_supported(RESULT ipo_supported OUTPUT ipo_error)
    if(ipo_supported)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)
    else()
        message(WARNING "LTO not supported: ${ipo_error}")
    endif()

    message(STATUS "DONG_OPTIMIZE_SIZE: ON (LTO=${CMAKE_INTERPROCEDURAL_OPTIMIZATION}, size-opt codegen)")
endif()

# =============================================================================
# Configuration & third-party prefixes (built by zig build)
# =============================================================================
set(VULKAN_SDK_PATH "$ENV{VULKAN_SDK}" CACHE PATH "Vulkan SDK path")

include(${CMAKE_SOURCE_DIR}/cmake/DongGtc.cmake)
set(FREETYPE_PREFIX "${CMAKE_SOURCE_DIR}/zig-out/freetype")
set(HARFBUZZ_PREFIX "${CMAKE_SOURCE_DIR}/zig-out/harfbuzz")
set(MSDFGEN_PREFIX "${CMAKE_SOURCE_DIR}/zig-out/msdfgen")
set(ZIG_OUT_PREFIX "${CMAKE_SOURCE_DIR}/zig-out")

# =============================================================================
# tsfg_runtime library (static, from prebuilt tsfg Binary SDK / runtime-targets)
# =============================================================================
set(TSFG_SDK_PATH "${CMAKE_SOURCE_DIR}/third_party/tsfg_sdk" CACHE PATH "Path to unpacked tsfg Binary SDK")
get_filename_component(TSFG_SDK_PATH_ABS "${TSFG_SDK_PATH}" ABSOLUTE BASE_DIR "${CMAKE_SOURCE_DIR}")

add_library(tsfg_runtime STATIC IMPORTED GLOBAL)
if(WIN32)
    # tsfg v1.0.0-rc.8 bundles compiler-rt builtins directly into tsfg_runtime.lib.
    set(TSFG_RUNTIME_LIB_PATH "${TSFG_SDK_PATH_ABS}/lib/tsfg_runtime.lib")
    set_target_properties(tsfg_runtime PROPERTIES
        IMPORTED_LOCATION "${TSFG_RUNTIME_LIB_PATH}"
        INTERFACE_INCLUDE_DIRECTORIES "${TSFG_SDK_PATH_ABS}/include"
        INTERFACE_LINK_LIBRARIES "kernel32;ntdll;bcrypt"
    )
else()
    set(_tsfg_rt_target_id "")
    if(ANDROID)
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64|ARM64")
            set(_tsfg_rt_target_id "android-arm64")
        endif()
    elseif(APPLE)
        if(IOS OR CMAKE_SYSTEM_NAME STREQUAL "iOS")
            if(CMAKE_OSX_SYSROOT MATCHES "Simulator|iphonesimulator" OR (DEFINED IOS_SIMULATOR AND IOS_SIMULATOR))
                set(_tsfg_rt_target_id "ios-arm64-sim")
            elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64|ARM64")
                set(_tsfg_rt_target_id "ios-arm64")
            endif()
        elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64|ARM64")
            set(_tsfg_rt_target_id "macos-arm64")
        endif()
    elseif(UNIX)
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64|ARM64")
            set(_tsfg_rt_target_id "linux-arm64")
        elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|amd64|AMD64")
            set(_tsfg_rt_target_id "linux-x64")
        endif()
    endif()

    set(_tsfg_is_cross FALSE)
    if(ANDROID OR IOS OR CMAKE_CROSSCOMPILING OR CMAKE_SYSTEM_NAME STREQUAL "iOS")
        set(_tsfg_is_cross TRUE)
    elseif(CMAKE_HOST_SYSTEM_PROCESSOR AND CMAKE_SYSTEM_PROCESSOR
           AND NOT CMAKE_SYSTEM_PROCESSOR STREQUAL CMAKE_HOST_SYSTEM_PROCESSOR)
        set(_tsfg_is_cross TRUE)
    endif()

    set(TSFG_RUNTIME_LIB_PATH "${TSFG_SDK_PATH_ABS}/lib/libtsfg_runtime.a")
    if(_tsfg_is_cross AND _tsfg_rt_target_id)
        set(_tsfg_rt_primary "${TSFG_SDK_PATH_ABS}/runtime-targets/lib/${_tsfg_rt_target_id}/libtsfg_runtime.a")
        set(_tsfg_rt_alt "${TSFG_SDK_PATH_ABS}/lib/${_tsfg_rt_target_id}/libtsfg_runtime.a")
        if(NOT EXISTS "${_tsfg_rt_primary}" AND EXISTS "${_tsfg_rt_alt}")
            set(TSFG_RUNTIME_LIB_PATH "${_tsfg_rt_alt}")
        else()
            set(TSFG_RUNTIME_LIB_PATH "${_tsfg_rt_primary}")
        endif()
    elseif(NOT EXISTS "${TSFG_RUNTIME_LIB_PATH}" AND _tsfg_rt_target_id)
        set(_tsfg_rt_primary "${TSFG_SDK_PATH_ABS}/runtime-targets/lib/${_tsfg_rt_target_id}/libtsfg_runtime.a")
        if(EXISTS "${_tsfg_rt_primary}")
            set(TSFG_RUNTIME_LIB_PATH "${_tsfg_rt_primary}")
        endif()
    endif()

    if(ANDROID)
        # Android Bionic includes pthreads in libc and does not ship libpthread.so.
        set(_tsfg_rt_link_libs "m;dl")
    else()
        set(_tsfg_rt_link_libs "pthread;m;dl")
    endif()

    set_target_properties(tsfg_runtime PROPERTIES
        IMPORTED_LOCATION "${TSFG_RUNTIME_LIB_PATH}"
        INTERFACE_INCLUDE_DIRECTORIES "${TSFG_SDK_PATH_ABS}/include"
        INTERFACE_LINK_LIBRARIES "${_tsfg_rt_link_libs}"
    )
endif()

# =============================================================================
# Lexbor library
# =============================================================================
file(GLOB_RECURSE LEXBOR_SOURCES "third_party/lexbor/source/*.c")
if(WIN32)
    list(FILTER LEXBOR_SOURCES EXCLUDE REGEX ".*/ports/posix/.*")
else()
    list(FILTER LEXBOR_SOURCES EXCLUDE REGEX ".*/ports/windows.*")
endif()

add_library(lexbor STATIC ${LEXBOR_SOURCES})
set_target_properties(lexbor PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(lexbor PUBLIC third_party/lexbor/source)
target_compile_definitions(lexbor PUBLIC LEXBOR_STATIC)

if(DONG_OPTIMIZE_SIZE AND NOT WIN32)
    target_compile_options(lexbor PRIVATE -ffunction-sections -fdata-sections)
endif()

# =============================================================================
# Yoga library
# =============================================================================
add_library(yoga STATIC
    third_party/yoga/yoga/YGConfig.cpp
    third_party/yoga/yoga/YGEnums.cpp
    third_party/yoga/yoga/YGNode.cpp
    third_party/yoga/yoga/YGNodeLayout.cpp
    third_party/yoga/yoga/YGNodeStyle.cpp
    third_party/yoga/yoga/YGValue.cpp
    third_party/yoga/yoga/algorithm/AbsoluteLayout.cpp
    third_party/yoga/yoga/algorithm/Baseline.cpp
    third_party/yoga/yoga/algorithm/Cache.cpp
    third_party/yoga/yoga/algorithm/CalculateLayout.cpp
    third_party/yoga/yoga/algorithm/FlexLine.cpp
    third_party/yoga/yoga/algorithm/PixelGrid.cpp
    third_party/yoga/yoga/config/Config.cpp
    third_party/yoga/yoga/debug/AssertFatal.cpp
    third_party/yoga/yoga/debug/Log.cpp
    third_party/yoga/yoga/event/event.cpp
    third_party/yoga/yoga/node/LayoutResults.cpp
    third_party/yoga/yoga/node/Node.cpp
)
target_include_directories(yoga PUBLIC third_party/yoga)
set_target_properties(yoga PROPERTIES POSITION_INDEPENDENT_CODE ON CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
if(NOT MSVC)
    target_compile_options(yoga PRIVATE -fno-exceptions -fno-rtti)
else()
    target_compile_options(yoga PRIVATE /EHs-c- /GR-)
endif()

if(DONG_OPTIMIZE_SIZE AND NOT WIN32)
    target_compile_options(yoga PRIVATE -ffunction-sections -fdata-sections)
endif()

# =============================================================================
# Dong Core (single-compilation platform-agnostic shared library: dong.dll)
# =============================================================================
add_library(dong SHARED
    src/api_bindings.cpp
    src/render/drawlist_emitter.cpp
    src/devtools/devtools_overlay.cpp
    src/world/world_text.cpp
    src/world/world_text_api.cpp
    src/world/decal.cpp
    src/world/decal_api.cpp
    src/world/world_overlay.cpp
    src/world/world_overlay_api.cpp
    src/resource/resource_pack.cpp
    src/resource/resource_pack_api.cpp
    src/vector/vector_animation.cpp
    src/vector/vector_api.cpp
    # Core & GlobalShared (sole owner across all DLLs)
    src/core/context.cpp
    src/core/devtools_inspector.cpp
    src/core/dong_context.cpp
    src/core/engine_view.cpp
    src/core/hit_tester.cpp
    src/core/input_controller.cpp
    src/core/media_controller.cpp
    src/core/live_reloader.cpp
    src/core/global_shared.cpp
    src/core/global_shared_c_api.cpp
    src/core/glyph_atlas_c_api.cpp
    src/core/platform.c
    src/core/profiler.cpp
    src/core/resource_loader.cpp
    # Input
    src/input/spatial_nav.cpp
    # DOM & CSS
    src/dom/dom_manager.cpp
    src/dom/event_system.cpp
    src/dom/focus_manager.cpp
    src/dom/drag_manager.cpp
    src/dom/input_element.cpp
    src/dom/select_element.cpp
    src/dom/details_element.cpp
    src/dom/dialog_element.cpp
    src/dom/range.cpp
    src/dom/selection.cpp
    src/dom/text_hit_testing.cpp
    src/dom/contenteditable.cpp
    src/dom/editing_commands.cpp
    src/dom/scene_compiler.cpp
    src/dom/css/css_value.cpp
    src/dom/css/css_parser.cpp
    src/dom/css/css_property_handlers.cpp
    src/dom/css/css_value_parser.cpp
    src/dom/css/css_shorthand_parser.cpp
    src/dom/css/css_function_parser.cpp
    src/dom/css/css_at_rule_parser.cpp
    src/dom/css/computed_style.cpp
    src/dom/css/selector_matcher.cpp
    src/dom/css/style_engine.cpp
    src/dom/css/style_engine_apply.cpp
    src/dom/css/style_engine_cascade.cpp
    src/dom/css/style_engine_inheritance.cpp
    src/dom/css/style_engine_pseudo.cpp
    src/dom/css/css_environment.cpp
    src/dom/dom/dom_node.cpp
    src/dom/html/html_parser.cpp
    # Animation
    src/animation/animation_controller.cpp
    # Layout
    src/layout/layout_engine.cpp
    src/layout/layout_text_measure.cpp
    src/layout/layout_yoga_sync.cpp
    src/layout/layout_style_map.cpp
    src/layout/layout_bfc_ifc.cpp
    src/layout/layout_positioned.cpp
    src/layout/aspect_ratio_resolver.cpp
    src/layout/sticky_positioning.cpp
    src/layout/display_contents.cpp
    src/layout/table_layout.cpp
    src/layout/grid_layout.cpp
    # Script (tsfg v1.0.0-rc.8)
    src/script/script_engine.cpp
    src/script/script_host_bridge.cpp
    src/script/script_host_scene.cpp
    src/script/script_host_overlay.cpp
    src/script/tsfg_module_slot.cpp
    src/script/tsfg_static_registry_default.cpp
    src/script/tsfg_host_callbacks.cpp
    src/script/tsfg_cmd_decoder.cpp
    # Render (platform-agnostic IR, Painter, GlyphAtlas, Slug, UI Graph)
    src/render/scene_graph.cpp
    src/render/painter.cpp
    src/render/painter_select_overlays.cpp
    src/render/painter/painter_media.cpp
    src/render/painter/painter_text.cpp
    src/render/painter/painter_children.cpp
    src/render/painter/painter_backdrop.cpp
    src/render/painter/painter_caret.cpp
    src/render/render_surface.cpp
    src/render/resource_manager.cpp
    src/render/glyph_atlas.cpp
    src/render/dong_ui_graph.cpp
    src/render/ui_pass_compiler.cpp
    src/render/embedded_fallback_font.cpp
    src/render/font_resolver.cpp
    src/render/font_finder.cpp
    src/render/text_shaper.cpp
    src/render/font_metrics.cpp
    src/render/list_marker.cpp
    src/render/text_layout_core.cpp
    src/render/text_renderer_selector.cpp
    src/render/slug/slug_outline_loader.cpp
    src/render/slug/slug_curve_encoder.cpp
    src/render/slug/slug_band_builder.cpp
    src/render/slug/slug_font_cache.cpp
)

set_target_properties(dong PROPERTIES
    NO_SYSTEM_FROM_IMPORTED ON
    WINDOWS_EXPORT_ALL_SYMBOLS ON
)
target_include_directories(dong BEFORE PUBLIC
    "${TSFG_SDK_PATH_ABS}/include"
)
target_include_directories(dong PUBLIC
    include
    src
    ${ZIG_OUT_PREFIX}/include
    third_party/lexbor/source
    third_party/yoga
    ${FREETYPE_PREFIX}/include/freetype2
    ${HARFBUZZ_PREFIX}/include/harfbuzz
    ${MSDFGEN_PREFIX}/include
    third_party
)

target_compile_definitions(dong PRIVATE DONG_BUILDING_DLL)
target_compile_definitions(dong PUBLIC MSDFGEN_PUBLIC= MSDFGEN_EXT_PUBLIC=)

target_link_libraries(dong PUBLIC tsfg_runtime lexbor yoga)
dong_apply_gtc_target(dong)

if(WIN32)
    target_link_libraries(dong PUBLIC winhttp)
    target_link_libraries(dong PUBLIC
        "${ZIG_OUT_PREFIX}/lib/freetype.lib"
        "${ZIG_OUT_PREFIX}/lib/harfbuzz.lib"
        "${ZIG_OUT_PREFIX}/lib/msdfgen-core.lib"
        "${ZIG_OUT_PREFIX}/lib/msdfgen-ext.lib"
    )
else()
    target_link_libraries(dong PUBLIC
        "${ZIG_OUT_PREFIX}/lib/libfreetype.a"
        "${ZIG_OUT_PREFIX}/lib/libharfbuzz.a"
        "${ZIG_OUT_PREFIX}/lib/libmsdfgen.a"
    )
    if(APPLE)
        target_link_libraries(dong PUBLIC
            "-framework CoreFoundation"
            "-framework CoreText"
        )
    endif()
endif()

if(DONG_OPTIMIZE_SIZE)
    if(WIN32 AND NOT MINGW)
        target_compile_options(dong PRIVATE /GR-)
        target_link_options(dong PRIVATE /OPT:REF /OPT:ICF=3)
    else()
        target_compile_options(dong PRIVATE -fno-rtti -ffunction-sections -fdata-sections)
        target_compile_options(dong PRIVATE -fvisibility=hidden -fvisibility-inlines-hidden)
        target_link_options(dong PRIVATE -Wl,--gc-sections -Wl,--icf=safe)
    endif()
endif()

# =============================================================================
# Backend (sole GPU backend: in-dreaming/gpu + Slang)
# =============================================================================
if(DONG_BACKEND STREQUAL "gpu")
    if(CMAKE_VERSION VERSION_LESS "3.24")
        message(FATAL_ERROR "DONG_BACKEND=gpu requires CMake 3.24+ (in-dreaming/gpu dependency)")
    endif()
    add_subdirectory(backends/gpu)

    # Stage dong_gpu_backend's runtime DLL dependencies (slang, in-dreaming/gpu) next to the
    # executables. POST_BUILD custom commands must live in the directory that defines the target,
    # so use a top-level custom target instead. $<TARGET_FILE:dong_gpu_backend> keeps the copy list
    # non-empty when the backend has no extra runtime DLLs (copying it onto itself is a no-op).
    if(WIN32)
        add_custom_target(dong_copy_runtime_dlls ALL
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_RUNTIME_DLLS:dong_gpu_backend>
                $<TARGET_FILE:dong_gpu_backend>
                "${CMAKE_BINARY_DIR}"
            COMMAND_EXPAND_LISTS
            DEPENDS dong_gpu_backend
            COMMENT "Staging in-dreaming/gpu runtime DLLs into ${CMAKE_BINARY_DIR}"
        )
    endif()
endif()

# =============================================================================
# AppCore (in-dreaming/gpu native)
# =============================================================================
option(BUILD_APPCORE "Build dong appcore library" ON)
if(BUILD_APPCORE AND DONG_BACKEND STREQUAL "gpu")
    add_subdirectory(appcore)
elseif(BUILD_APPCORE)
    message(STATUS "Skipping AppCore: requires DONG_BACKEND=gpu")
endif()

# =============================================================================
# Apps (unified dong_app on AppCore)
# =============================================================================
option(BUILD_APPS "Build dong apps" ON)
if(BUILD_APPS AND BUILD_APPCORE AND DONG_BACKEND STREQUAL "gpu")
    add_subdirectory(apps/dong_app)
elseif(BUILD_APPS)
    message(STATUS "Skipping apps: requires DONG_BACKEND=gpu and BUILD_APPCORE=ON")
endif()

# =============================================================================
# Tools
# =============================================================================
option(BUILD_TOOLS "Build dong tools" ON)
if(BUILD_TOOLS)
    add_subdirectory(tools/runner)
endif()

# =============================================================================
# Examples (unified on dong + dong_gpu_backend + dong_appcore)
# =============================================================================
option(BUILD_EXAMPLES "Build examples" ON)

if(BUILD_EXAMPLES AND DONG_BACKEND STREQUAL "gpu")
    function(dong_link_platform_libs target)
        if(WIN32)
            target_link_libraries(${target} PRIVATE user32 gdi32 ole32 shell32 advapi32)
        elseif(APPLE)
            target_link_libraries(${target} PRIVATE
                "-framework CoreFoundation"
                "-framework CoreGraphics"
                "-framework CoreText"
            )
        elseif(NOT ANDROID)
            target_link_libraries(${target} PRIVATE stdc++)
        endif()
    endfunction()

    function(add_dong_appcore_example name source)
        add_executable(${name} ${source})
        target_link_libraries(${name} PRIVATE dong_appcore dong)
        dong_link_platform_libs(${name})
        install(TARGETS ${name} RUNTIME DESTINATION bin)
    endfunction()

    function(add_dong_gpu_example name)
        add_executable(${name} ${ARGN})
        target_include_directories(${name} PRIVATE
            ${CMAKE_SOURCE_DIR}/backends/gpu
            ${CMAKE_SOURCE_DIR}/include
        )
        target_link_libraries(${name} PRIVATE dong dong_gpu_backend)
        dong_link_platform_libs(${name})
        install(TARGETS ${name} RUNTIME DESTINATION bin)
    endfunction()

    if(BUILD_APPCORE)
        if(EXISTS "${CMAKE_SOURCE_DIR}/examples/minimal/main.c")
            add_dong_appcore_example(minimal_dong_demo "examples/minimal/main.c")
        endif()
        if(EXISTS "${CMAKE_SOURCE_DIR}/examples/interactive_demo_new.c")
            add_dong_appcore_example(interactive_demo_new "examples/interactive_demo_new.c")
        endif()
        if(EXISTS "${CMAKE_SOURCE_DIR}/examples/hdr_demo.c")
            add_dong_appcore_example(hdr_demo "examples/hdr_demo.c")
        endif()
        if(EXISTS "${CMAKE_SOURCE_DIR}/examples/3d_screens_simple/main.c")
            add_dong_appcore_example(3d_screens_simple "examples/3d_screens_simple/main.c")
        endif()
        if(EXISTS "${CMAKE_SOURCE_DIR}/examples/dock_demo.c")
            add_dong_appcore_example(dock_demo "examples/dock_demo.c")
        endif()
        if(EXISTS "${CMAKE_SOURCE_DIR}/examples/multiview_1js.cpp")
            add_dong_appcore_example(multiview_1js "examples/multiview_1js.cpp")
            target_include_directories(multiview_1js PRIVATE
                ${CMAKE_SOURCE_DIR}/backends/gpu
            )
            target_link_libraries(multiview_1js PRIVATE dong_gpu_backend)
        endif()
    endif()

    if(EXISTS "${CMAKE_SOURCE_DIR}/examples/gpu_ui_inject/main.c")
        add_dong_gpu_example(gpu_ui_inject "examples/gpu_ui_inject/main.c")
    endif()

    if(EXISTS "${CMAKE_SOURCE_DIR}/examples/html_render_test.cpp")
        add_dong_gpu_example(html_render_test "examples/html_render_test.cpp")
    endif()

    if(EXISTS "${CMAKE_SOURCE_DIR}/examples/features/run_feature_tests.cpp")
        add_dong_gpu_example(run_feature_tests
            "examples/features/run_feature_tests.cpp"
            "examples/features/feature_test_framework.cpp"
        )
    endif()

    if(EXISTS "${CMAKE_SOURCE_DIR}/examples/data")
        install(DIRECTORY "${CMAKE_SOURCE_DIR}/examples/data"
            DESTINATION bin
            FILES_MATCHING
                PATTERN "*.html"
                PATTERN "*.tbc"
                PATTERN "*.tmeta"
                PATTERN "*.tpkg"
                PATTERN "*.js"
                PATTERN "*.css"
                PATTERN "*.json"
                PATTERN "*.txt"
                PATTERN "*.png"
                PATTERN "*.mp4"
                PATTERN "*.woff"
                PATTERN "*.woff2"
                PATTERN "*.ttf"
        )
    endif()
    if(EXISTS "${CMAKE_SOURCE_DIR}/data")
        install(DIRECTORY "${CMAKE_SOURCE_DIR}/data"
            DESTINATION bin
            FILES_MATCHING
                PATTERN "*.html"
                PATTERN "*.tbc"
                PATTERN "*.tmeta"
                PATTERN "*.tpkg"
                PATTERN "*.js"
                PATTERN "*.css"
                PATTERN "*.json"
                PATTERN "*.txt"
                PATTERN "*.png"
                PATTERN "*.mp4"
        )
    endif()
elseif(BUILD_EXAMPLES)
    message(STATUS "Skipping examples: requires DONG_BACKEND=gpu")
endif()

# =============================================================================
# Standalone Core & tsfg C++ Unit Tests (link dong directly, no GPU required)
# =============================================================================
function(add_dong_core_unit_test name source)
    if(NOT EXISTS "${CMAKE_SOURCE_DIR}/${source}")
        return()
    endif()
    add_executable(${name} ${source})
    target_link_libraries(${name} PRIVATE dong)
    if(WIN32)
        target_link_libraries(${name} PRIVATE user32 gdi32 ole32 shell32 advapi32)
    elseif(APPLE)
        target_link_libraries(${name} PRIVATE
            "-framework CoreFoundation"
            "-framework CoreText"
        )
    else()
        set_target_properties(${name} PROPERTIES
            INSTALL_RPATH "$ORIGIN/../lib:$ORIGIN"
            BUILD_WITH_INSTALL_RPATH ON
        )
        if(NOT ANDROID)
            target_link_libraries(${name} PRIVATE stdc++)
        endif()
    endif()
    install(TARGETS ${name} RUNTIME DESTINATION bin)
endfunction()

add_dong_core_unit_test(tsfg_unit_tests "examples/tsfg_unit_tests.cpp")
add_dong_core_unit_test(css_anim_unit_tests "tests/css_anim_unit_tests.cpp")
add_dong_core_unit_test(layout_render_unit_tests "tests/layout_render_unit_tests.cpp")
add_dong_core_unit_test(core_hit_test_unit_tests "tests/core_hit_test_unit_tests.cpp")

# =============================================================================
# Install core libraries, headers, and in-dreaming/gpu runtime libraries
# =============================================================================
install(TARGETS dong lexbor yoga
    ARCHIVE DESTINATION lib
    LIBRARY DESTINATION lib
    RUNTIME DESTINATION bin
)

install(DIRECTORY include/ DESTINATION include)
if(EXISTS "${TSFG_SDK_PATH_ABS}/include/tsfg_runtime.h")
    install(FILES "${TSFG_SDK_PATH_ABS}/include/tsfg_runtime.h" DESTINATION include)
endif()
if(EXISTS "${TSFG_SDK_PATH_ABS}/include/tsfg_val_helpers.h")
    install(FILES "${TSFG_SDK_PATH_ABS}/include/tsfg_val_helpers.h" DESTINATION include)
endif()
if(DEFINED TSFG_RUNTIME_LIB_PATH AND EXISTS "${TSFG_RUNTIME_LIB_PATH}")
    install(FILES "${TSFG_RUNTIME_LIB_PATH}" DESTINATION lib)
endif()

if(DONG_BACKEND STREQUAL "gpu")
    if(WIN32)
        install(CODE "
            file(GLOB _top_dlls \"${CMAKE_BINARY_DIR}/slang*.dll\")
            file(GLOB_RECURSE _gpu_dlls \"${CMAKE_BINARY_DIR}/dong_in_dreaming_gpu/*.dll\")
            set(_all_dlls \${_top_dlls} \${_gpu_dlls})
            list(REMOVE_DUPLICATES _all_dlls)
            foreach(_dll IN LISTS _all_dlls)
                file(INSTALL DESTINATION \"\${CMAKE_INSTALL_PREFIX}/bin\" TYPE SHARED_LIBRARY FILES \"\${_dll}\")
            endforeach()
        ")
    elseif(APPLE)
        install(CODE "
            file(GLOB _top_dylibs \"${CMAKE_BINARY_DIR}/libslang*.dylib\")
            file(GLOB_RECURSE _gpu_dylibs \"${CMAKE_BINARY_DIR}/dong_in_dreaming_gpu/*.dylib\")
            set(_all_libs \${_top_dylibs} \${_gpu_dylibs})
            list(REMOVE_DUPLICATES _all_libs)
            foreach(_lib IN LISTS _all_libs)
                file(INSTALL DESTINATION \"\${CMAKE_INSTALL_PREFIX}/lib\" TYPE SHARED_LIBRARY FILES \"\${_lib}\")
            endforeach()
        ")
    else()
        install(CODE "
            file(GLOB _top_sos \"${CMAKE_BINARY_DIR}/libslang*.so*\")
            file(GLOB_RECURSE _gpu_sos \"${CMAKE_BINARY_DIR}/dong_in_dreaming_gpu/*.so*\")
            set(_all_libs \${_top_sos} \${_gpu_sos})
            list(REMOVE_DUPLICATES _all_libs)
            foreach(_lib IN LISTS _all_libs)
                file(INSTALL DESTINATION \"\${CMAKE_INSTALL_PREFIX}/lib\" TYPE SHARED_LIBRARY FILES \"\${_lib}\")
            endforeach()
        ")
    endif()
endif()
