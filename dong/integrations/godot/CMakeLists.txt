# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.20)
project(dong_godot VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# Paths to Dong Core static build (`zig build dong-core -Dbackend=none -Doptimize=ReleaseFast`)
set(DONG_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "Path to dong/ root directory")
set(DONG_LIB_DIR "${DONG_ROOT}/zig-out/lib" CACHE PATH "Directory containing libdong_core.a and pure-Zig deps")
set(TSFG_SDK_DIR "${DONG_ROOT}/third_party/tsfg_sdk" CACHE PATH "Directory containing unpacked tsfg Binary SDK")
set(GODOT_CPP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/godot-cpp" CACHE PATH "Path to godot-cpp 4.3+ checkout")

if(NOT EXISTS "${GODOT_CPP_DIR}/CMakeLists.txt")
    message(FATAL_ERROR
        "godot-cpp not found at '${GODOT_CPP_DIR}'. "
        "Clone godot-cpp 4.3+ (e.g. git clone -b 4.3 https://github.com/godotengine/godot-cpp.git) "
        "and pass -DGODOT_CPP_DIR=<path>.")
endif()

add_subdirectory("${GODOT_CPP_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/godot-cpp" EXCLUDE_FROM_ALL)

set(DONG_GODOT_SOURCES
    gdextension/register_types.cpp
    gdextension/dong_context_singleton.cpp
    gdextension/dong_filesystem_bridge.cpp
    gdextension/dong_drawlist_renderer.cpp
    gdextension/dong_view_control.cpp
    gdextension/dong_screen_3d.cpp
)

add_library(dong_godot SHARED ${DONG_GODOT_SOURCES})

target_compile_definitions(dong_godot PRIVATE DONG_STATIC)
target_include_directories(dong_godot PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/gdextension"
    "${DONG_ROOT}/include"
)

if(WIN32)
    set(DONG_CORE_LIBS
        "${DONG_LIB_DIR}/dong_core.lib"
        "${DONG_LIB_DIR}/yogacore.lib"
        "${DONG_LIB_DIR}/lexbor_static.lib"
        "${DONG_LIB_DIR}/harfbuzz.lib"
        "${DONG_LIB_DIR}/freetype.lib"
        "${DONG_LIB_DIR}/msdfgen-core.lib"
        "${DONG_LIB_DIR}/msdfgen-ext.lib"
        "${TSFG_SDK_DIR}/lib/tsfg_runtime.lib"
        bcrypt
        ntdll
        winhttp
        user32
        gdi32
        ole32
        shell32
        advapi32
    )
elseif(APPLE)
    set(DONG_CORE_LIBS
        "${DONG_LIB_DIR}/libdong_core.a"
        "${DONG_LIB_DIR}/libyogacore.a"
        "${DONG_LIB_DIR}/liblexbor_static.a"
        "${DONG_LIB_DIR}/libharfbuzz.a"
        "${DONG_LIB_DIR}/libfreetype.a"
        "${DONG_LIB_DIR}/libmsdfgen.a"
        "${TSFG_SDK_DIR}/lib/libtsfg_runtime.a"
        "-framework CoreFoundation"
        "-framework CoreText"
    )
else()
    set(DONG_CORE_LIBS
        "-Wl,--start-group"
        "${DONG_LIB_DIR}/libdong_core.a"
        "${DONG_LIB_DIR}/libyogacore.a"
        "${DONG_LIB_DIR}/liblexbor_static.a"
        "${DONG_LIB_DIR}/libharfbuzz.a"
        "${DONG_LIB_DIR}/libfreetype.a"
        "${DONG_LIB_DIR}/libmsdfgen.a"
        "${TSFG_SDK_DIR}/lib/libtsfg_runtime.a"
        "-Wl,--end-group"
        dl
        pthread
        m
    )
endif()

target_link_libraries(dong_godot PRIVATE
    godot::cpp
    ${DONG_CORE_LIBS}
)

# Stage directly into demo_project/addons/dong_ui/bin/ matching dong_ui.gdextension
if(WIN32)
    set(DONG_GODOT_PLATFORM "windows")
elseif(APPLE)
    set(DONG_GODOT_PLATFORM "macos")
else()
    set(DONG_GODOT_PLATFORM "linux")
endif()

if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64|ARM64")
    set(DONG_GODOT_ARCH "arm64")
else()
    set(DONG_GODOT_ARCH "x86_64")
endif()

if(NOT DEFINED DONG_GODOT_TARGET)
    if(CMAKE_BUILD_TYPE STREQUAL "Debug")
        set(DONG_GODOT_TARGET "template_debug")
    else()
        set(DONG_GODOT_TARGET "template_release")
    endif()
endif()

set(DONG_GODOT_OUT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/demo_project/addons/dong_ui/bin")
set_target_properties(dong_godot PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${DONG_GODOT_OUT_DIR}"
    LIBRARY_OUTPUT_DIRECTORY_DEBUG "${DONG_GODOT_OUT_DIR}"
    LIBRARY_OUTPUT_DIRECTORY_RELEASE "${DONG_GODOT_OUT_DIR}"
    LIBRARY_OUTPUT_DIRECTORY_RELWITHDEBINFO "${DONG_GODOT_OUT_DIR}"
    LIBRARY_OUTPUT_DIRECTORY_MINSIZEREL "${DONG_GODOT_OUT_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${DONG_GODOT_OUT_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${DONG_GODOT_OUT_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${DONG_GODOT_OUT_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${DONG_GODOT_OUT_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${DONG_GODOT_OUT_DIR}"
    PREFIX "lib"
    OUTPUT_NAME "dong_godot.${DONG_GODOT_PLATFORM}.${DONG_GODOT_TARGET}.${DONG_GODOT_ARCH}"
    UNITY_BUILD OFF
)
