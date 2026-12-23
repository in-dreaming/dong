# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.20)
project(dong_godot VERSION 0.2.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(ANDROID)
    add_link_options(-Wl,-z,max-page-size=16384 -Wl,-z,common-page-size=16384)
endif()

# Paths to Dong v2 static build (`zig build dong-core -Dvulkan=false -Doptimize=ReleaseFast`)
set(DONG_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "Path to dong/ root directory")
set(DONG_LIB_DIR "${DONG_ROOT}/zig-out/lib" CACHE PATH "Directory containing libdong.a, libharfbuzz_lean.a, and libdong_taffy.a")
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

if(MSVC)
    set(_dong_default_link_shared ON)
else()
    set(_dong_default_link_shared OFF)
endif()
option(DONG_LINK_SHARED "Link against Dong v2 shared import library (dong.lib / dong.dll) instead of static archives on Windows. Defaults ON for MSVC to avoid GNU/MSVC C++ runtime mismatches across the C ABI boundary." ${_dong_default_link_shared})

if(NOT DONG_LINK_SHARED)
    target_compile_definitions(dong_godot PRIVATE DONG_STATIC)
endif()
target_include_directories(dong_godot PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/gdextension"
    "${DONG_ROOT}/include"
    "${DONG_ROOT}/deps/taffy_ffi/include"
)

function(_dong_resolve_archive out_var base_name)
    if(base_name STREQUAL "dong" AND EXISTS "${DONG_LIB_DIR}/dong_static.lib")
        set(${out_var} "${DONG_LIB_DIR}/dong_static.lib" PARENT_SCOPE)
    elseif(EXISTS "${DONG_LIB_DIR}/${base_name}.lib")
        set(${out_var} "${DONG_LIB_DIR}/${base_name}.lib" PARENT_SCOPE)
    else()
        set(${out_var} "${DONG_LIB_DIR}/lib${base_name}.a" PARENT_SCOPE)
    endif()
endfunction()

_dong_resolve_archive(DONG_CORE_ARCHIVE "dong")
_dong_resolve_archive(DONG_HB_ARCHIVE "harfbuzz_lean")
_dong_resolve_archive(DONG_TAFFY_ARCHIVE "dong_taffy")

if(WIN32)
    set(DONG_GODOT_TSFG_RUNTIME_LIB "${TSFG_SDK_DIR}/lib/tsfg_runtime.lib")
else()
    set(_godot_tsfg_rt_id "")
    if(ANDROID)
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64|ARM64")
            set(_godot_tsfg_rt_id "android-arm64")
        endif()
    elseif(APPLE)
        if(IOS OR CMAKE_SYSTEM_NAME STREQUAL "iOS")
            if(CMAKE_OSX_SYSROOT MATCHES "Simulator|iphonesimulator" OR (DEFINED IOS_SIMULATOR AND IOS_SIMULATOR))
                set(_godot_tsfg_rt_id "ios-arm64-sim")
            elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64|ARM64")
                set(_godot_tsfg_rt_id "ios-arm64")
            endif()
        elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64|ARM64")
            set(_godot_tsfg_rt_id "macos-arm64")
        elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|amd64|AMD64")
            set(_godot_tsfg_rt_id "macos-x64")
        endif()
    elseif(UNIX)
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64|ARM64")
            set(_godot_tsfg_rt_id "linux-arm64")
        elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|amd64|AMD64")
            set(_godot_tsfg_rt_id "linux-x64")
        endif()
    endif()

    set(_godot_tsfg_is_cross FALSE)
    if(ANDROID OR IOS OR CMAKE_CROSSCOMPILING OR CMAKE_SYSTEM_NAME STREQUAL "iOS")
        set(_godot_tsfg_is_cross TRUE)
    elseif(CMAKE_HOST_SYSTEM_PROCESSOR AND CMAKE_SYSTEM_PROCESSOR
           AND NOT CMAKE_SYSTEM_PROCESSOR STREQUAL CMAKE_HOST_SYSTEM_PROCESSOR)
        set(_godot_tsfg_is_cross TRUE)
    endif()

    set(DONG_GODOT_TSFG_RUNTIME_LIB "${TSFG_SDK_DIR}/lib/libtsfg_runtime.a")
    if(_godot_tsfg_is_cross AND _godot_tsfg_rt_id)
        set(_godot_tsfg_primary "${TSFG_SDK_DIR}/runtime-targets/lib/${_godot_tsfg_rt_id}/libtsfg_runtime.a")
        set(_godot_tsfg_alt "${TSFG_SDK_DIR}/lib/${_godot_tsfg_rt_id}/libtsfg_runtime.a")
        if(NOT EXISTS "${_godot_tsfg_primary}" AND EXISTS "${_godot_tsfg_alt}")
            set(DONG_GODOT_TSFG_RUNTIME_LIB "${_godot_tsfg_alt}")
        else()
            set(DONG_GODOT_TSFG_RUNTIME_LIB "${_godot_tsfg_primary}")
        endif()
    elseif(NOT EXISTS "${DONG_GODOT_TSFG_RUNTIME_LIB}" AND _godot_tsfg_rt_id)
        set(_godot_tsfg_primary "${TSFG_SDK_DIR}/runtime-targets/lib/${_godot_tsfg_rt_id}/libtsfg_runtime.a")
        if(EXISTS "${_godot_tsfg_primary}")
            set(DONG_GODOT_TSFG_RUNTIME_LIB "${_godot_tsfg_primary}")
        endif()
    endif()
endif()

if(WIN32)
    # Note: Zig 0.16 defaults to x86_64-windows-gnu. Mixing GNU static C++ archives
    # with MSVC-compiled godot-cpp hits C++ runtime/ABI mismatches; either compile
    # dong-core with -Dtarget=x86_64-windows-msvc or enable -DDONG_LINK_SHARED=ON
    # to link strictly across Dong's C ABI via dong.dll import library.
    if(DONG_LINK_SHARED)
        set(DONG_CORE_LIBS
            "${DONG_LIB_DIR}/dong.lib"
            ws2_32
        )
    else()
        set(DONG_CORE_LIBS
            "${DONG_CORE_ARCHIVE}"
            "${DONG_HB_ARCHIVE}"
            "${DONG_TAFFY_ARCHIVE}"
            "${DONG_GODOT_TSFG_RUNTIME_LIB}"
            bcrypt
            ntdll
            winhttp
            ws2_32
            user32
            gdi32
            ole32
            shell32
            advapi32
        )
    endif()
elseif(APPLE)
    set(DONG_CORE_LIBS
        "${DONG_CORE_ARCHIVE}"
        "${DONG_HB_ARCHIVE}"
        "${DONG_TAFFY_ARCHIVE}"
        "${DONG_GODOT_TSFG_RUNTIME_LIB}"
        "-framework CoreFoundation"
        "-framework CoreText"
        "-framework Foundation"
        "-framework AVFoundation"
        "-framework CoreMedia"
        "-framework CoreVideo"
        "-framework AudioToolbox"
        "-framework Metal"
        "-framework QuartzCore"
        "-framework IOSurface"
    )
elseif(ANDROID)
    set(DONG_CORE_LIBS
        "-Wl,--start-group"
        "${DONG_CORE_ARCHIVE}"
        "${DONG_HB_ARCHIVE}"
        "${DONG_TAFFY_ARCHIVE}"
        "${DONG_GODOT_TSFG_RUNTIME_LIB}"
        "-Wl,--end-group"
        dl
        m
    )
else()
    set(DONG_CORE_LIBS
        "-Wl,--start-group"
        "${DONG_CORE_ARCHIVE}"
        "${DONG_HB_ARCHIVE}"
        "${DONG_TAFFY_ARCHIVE}"
        "${DONG_GODOT_TSFG_RUNTIME_LIB}"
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
elseif(ANDROID)
    set(DONG_GODOT_PLATFORM "android")
elseif(APPLE)
    if(IOS OR CMAKE_SYSTEM_NAME STREQUAL "iOS")
        set(DONG_GODOT_PLATFORM "ios")
    else()
        set(DONG_GODOT_PLATFORM "macos")
    endif()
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
