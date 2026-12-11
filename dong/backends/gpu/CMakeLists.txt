cmake_minimum_required(VERSION 3.24)
project(dong_gpu_backend LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)

option(DONG_GPU_EMBED_IN_DREAMING "Link in-dreaming/gpu into dong_gpu_backend" ON)
option(DONG_GPU_PRECOMPILE_SHADERS "Precompile .slang shaders offline when slangc + Python are available" ON)

set(DONG_GPU_BACKEND_SOURCES
    dong_gpu_platform.c
    dong_gpu_image_decoder.c
    gpu_gpu_driver.cpp
    gpu_gpu_driver_vtable.cpp
    gpu_gpu_driver_init.cpp
    gpu_gpu_driver_execute.cpp
    gpu_gpu_driver_execute_dispatch.cpp
    gpu_gpu_driver_slug.cpp
    gpu_gpu_driver_ui_graph.cpp
    gpu_pipeline_registry.cpp
    gpu_resource_manager.cpp
    gpu_upload_queue.cpp
    gpu_image_atlas.cpp
    gpu_gtc_service.cpp
    scene3d_world_draw.cpp
)

add_library(dong_gpu_backend SHARED ${DONG_GPU_BACKEND_SOURCES})

# Keep dong_gpu_backend.dll alongside the example executables (top-level build dir) instead of
# this subdirectory's own binary dir. Windows' default DLL search order only checks the loading
# process's own directory (not arbitrary subfolders), so a nested output dir here would make
# every GPU example fail to launch with STATUS_DLL_NOT_FOUND outside of `cmake --install`.
set_target_properties(dong_gpu_backend PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    WINDOWS_EXPORT_ALL_SYMBOLS ON
)

target_include_directories(dong_gpu_backend PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/src

    # stb_image for image decoding (dong_gpu_image_decoder.c)
    ${CMAKE_SOURCE_DIR}/third_party/gpu_texture_compress/external/stb
)

target_compile_definitions(dong_gpu_backend PRIVATE DONG_GPU_BUILDING_DLL)
set(DONG_GPU_PRECOMPILED_SHADER_DIR "${CMAKE_BINARY_DIR}/dong_shaders_precompiled")
target_compile_definitions(dong_gpu_backend PRIVATE
    DONG_GPU_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
    DONG_GPU_PRECOMPILED_DIR="${DONG_GPU_PRECOMPILED_SHADER_DIR}"
)

if(DONG_GPU_EMBED_IN_DREAMING)
    # Dong-side platform helpers for in-dreaming/gpu (DPI pixel size, text input/IME,
    # cursor, title, wheel/text events, swapchain readback). Applied idempotently on
    # top of the pinned submodule until they land upstream.
    set(_dong_gpu_patch "${CMAKE_CURRENT_SOURCE_DIR}/patches/in-dreaming-gpu-dong-platform.patch")
    set(_dong_gpu_root "${CMAKE_SOURCE_DIR}/third_party/gpu")
    find_package(Git QUIET)
    if(GIT_FOUND AND EXISTS "${_dong_gpu_patch}" AND EXISTS "${_dong_gpu_root}/src/gpu")
        execute_process(
            COMMAND "${GIT_EXECUTABLE}" apply --reverse --check --ignore-whitespace "${_dong_gpu_patch}"
            WORKING_DIRECTORY "${_dong_gpu_root}"
            RESULT_VARIABLE _dong_gpu_patch_applied
            OUTPUT_QUIET ERROR_QUIET)
        if(NOT _dong_gpu_patch_applied EQUAL 0)
            execute_process(
                COMMAND "${GIT_EXECUTABLE}" apply --ignore-whitespace --whitespace=nowarn "${_dong_gpu_patch}"
                WORKING_DIRECTORY "${_dong_gpu_root}"
                RESULT_VARIABLE _dong_gpu_patch_result
                ERROR_VARIABLE _dong_gpu_patch_error)
            if(NOT _dong_gpu_patch_result EQUAL 0)
                message(FATAL_ERROR "Failed to apply ${_dong_gpu_patch} to third_party/gpu: ${_dong_gpu_patch_error}")
            endif()
            message(STATUS "Applied in-dreaming/gpu Dong platform patch")
        endif()
    endif()
    set(GPU_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(GPU_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(GPU_INSTALL OFF CACHE BOOL "" FORCE)
    if(APPLE)
        set(GPU_ENABLE_METAL ON CACHE BOOL "" FORCE)
    else()
        set(GPU_ENABLE_METAL OFF CACHE BOOL "" FORCE)
    endif()

    add_subdirectory(
        ${CMAKE_SOURCE_DIR}/third_party/gpu
        ${CMAKE_BINARY_DIR}/dong_in_dreaming_gpu
        EXCLUDE_FROM_ALL
    )

    # Dong uses clang-cl without /permissive-; relax slang-rhi Werror when embedded.
    if(TARGET slang-rhi-warnings-as-errors)
        set_property(TARGET slang-rhi-warnings-as-errors PROPERTY INTERFACE_COMPILE_OPTIONS "")
    endif()

    if(TARGET gpu)
        set_target_properties(gpu PROPERTIES POSITION_INDEPENDENT_CODE ON)
        if(MSVC)
            target_compile_options(gpu PRIVATE /W0 /wd4996)
        else()
            target_compile_options(gpu PRIVATE -w)
        endif()
        target_compile_definitions(dong_gpu_backend PRIVATE DONG_HAS_IN_DREAMING_GPU=1)
        target_include_directories(dong_gpu_backend PUBLIC
            ${CMAKE_SOURCE_DIR}/third_party/gpu/src
        )
        if(EXISTS "${CMAKE_SOURCE_DIR}/third_party/gpu/include")
            target_include_directories(dong_gpu_backend PUBLIC
                ${CMAKE_SOURCE_DIR}/third_party/gpu/include
            )
        endif()
        if(WIN32)
            # Embed gpu's object files directly into dong_gpu_backend so CMake's
            # WINDOWS_EXPORT_ALL_SYMBOLS scans every gpu*.obj and exports the full gpu*
            # C API from dong_gpu_backend.dll (single process-wide gpu + slang-rhi instance).
            target_sources(dong_gpu_backend PRIVATE $<TARGET_OBJECTS:gpu>)
            target_link_libraries(dong_gpu_backend PRIVATE slang-rhi SDL3::SDL3)
        else()
            target_link_libraries(dong_gpu_backend PRIVATE "$<LINK_LIBRARY:WHOLE_ARCHIVE,gpu>")
        endif()
    endif()
    if(TARGET slang-rhi)
        set_target_properties(slang-rhi PROPERTIES POSITION_INDEPENDENT_CODE ON)
        if(MSVC)
            target_compile_options(slang-rhi PRIVATE /W0 /wd4996 /std:c++20)
        else()
            target_compile_options(slang-rhi PRIVATE -w -Wno-error)
        endif()
        if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
            target_compile_options(slang-rhi PRIVATE -Wno-c++98-compat -Wno-error)
        endif()
    endif()
    if(TARGET SDL3-static)
        set_target_properties(SDL3-static PROPERTIES POSITION_INDEPENDENT_CODE ON)
        if(MSVC)
            target_compile_options(SDL3-static PRIVATE /W0)
        endif()
    endif()
    if(NOT TARGET gpu)
        message(WARNING "in-dreaming/gpu target not found; building gpu backend stub")
    endif()

    # G5: Offline Slang precompilation into build-local binary cache (non-fatal fallback to
    # runtime .slang compilation if Python or slangc is unavailable).
    if(DONG_GPU_PRECOMPILE_SHADERS)
        set(_dong_precompile_py "")
        if(DEFINED Python3_EXECUTABLE AND EXISTS "${Python3_EXECUTABLE}")
            set(_dong_precompile_py "${Python3_EXECUTABLE}")
        elseif(DEFINED ENV{PYTHON_EXE} AND EXISTS "$ENV{PYTHON_EXE}")
            set(_dong_precompile_py "$ENV{PYTHON_EXE}")
        else()
            find_package(Python3 COMPONENTS Interpreter QUIET)
            if(Python3_FOUND AND EXISTS "${Python3_EXECUTABLE}")
                set(_dong_precompile_py "${Python3_EXECUTABLE}")
            endif()
        endif()

        set(_dong_slangc "${CMAKE_BINARY_DIR}/_deps/slang-src/bin/slangc${CMAKE_EXECUTABLE_SUFFIX}")
        set(_dong_precompile_script "${CMAKE_SOURCE_DIR}/scripts/precompile_slang_shaders.py")
        set(_dong_precompiled_header "${CMAKE_CURRENT_BINARY_DIR}/dong_precompiled_shaders.h")
        if(_dong_precompile_py AND EXISTS "${_dong_precompile_script}")
            add_custom_target(dong_gpu_precompile_shaders
                COMMAND "${_dong_precompile_py}" "${_dong_precompile_script}"
                    --slangc "${_dong_slangc}"
                    --shader-dir "${CMAKE_CURRENT_SOURCE_DIR}/shaders"
                    --out-dir "${DONG_GPU_PRECOMPILED_SHADER_DIR}"
                    --emit-header "${_dong_precompiled_header}"
                    --allow-missing-slangc
                BYPRODUCTS "${_dong_precompiled_header}"
                COMMENT "Precompiling Dong .slang shaders to backend bytecode + embedded header"
                VERBATIM
            )
            if(TARGET slang-rhi-copy-files)
                add_dependencies(dong_gpu_precompile_shaders slang-rhi-copy-files)
            endif()
            add_dependencies(dong_gpu_backend dong_gpu_precompile_shaders)
            target_include_directories(dong_gpu_backend PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
            target_compile_definitions(dong_gpu_backend PRIVATE
                DONG_GPU_PRECOMPILED_HEADER="dong_precompiled_shaders.h"
            )
        else()
            message(STATUS "Skipping offline Slang shader precompilation (Python not found; runtime .slang fallback active)")
        endif()
    endif()
endif()

target_link_libraries(dong_gpu_backend PUBLIC dong)

if(DONG_OPTIMIZE_SIZE)
    if(WIN32 AND NOT MINGW)
        target_link_options(dong_gpu_backend PRIVATE /OPT:REF /OPT:ICF=3)
    else()
        target_compile_options(dong_gpu_backend PRIVATE -ffunction-sections -fdata-sections)
        target_compile_options(dong_gpu_backend PRIVATE -fvisibility=hidden -fvisibility-inlines-hidden)
        target_link_options(dong_gpu_backend PRIVATE -Wl,--gc-sections -Wl,--icf=safe)
    endif()
endif()

install(TARGETS dong_gpu_backend
    ARCHIVE DESTINATION lib
    LIBRARY DESTINATION lib
    RUNTIME DESTINATION bin
)

install(FILES
    dong_gpu_platform.h
    DESTINATION include/dong/backends/gpu
)

install(DIRECTORY shaders/
    DESTINATION share/dong/shaders
)
