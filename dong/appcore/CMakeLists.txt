cmake_minimum_required(VERSION 3.24)
project(dong_appcore LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)

set(APPCORE_SOURCES
    src/app.c
    src/scene3d.c
    src/scene3d_world_gpu.cpp
    src/overlay.c
    src/dock.c
    src/dock_title.c
    src/dock_events.c
    src/dock_drag.c
    src/dock_window.c
    src/dock_lifecycle.c
    src/dock_render.c
    src/dock_api_misc.c
    src/dock_layout_io.c
    src/dock_pane.c
    src/dock_pane_api.c
    src/dock_split.c
    ${CMAKE_SOURCE_DIR}/backends/gpu/dong_gpu_app_platform.c
)

add_library(dong_appcore SHARED ${APPCORE_SOURCES})

# Keep dong_appcore.dll alongside executables in top-level build dir on Windows.
set_target_properties(dong_appcore PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
)

target_include_directories(dong_appcore PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/src
)

target_include_directories(dong_appcore PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/backends/gpu
    ${CMAKE_SOURCE_DIR}/third_party/gpu/src
)

target_compile_definitions(dong_appcore PRIVATE
    DONG_APPCORE_BUILDING_DLL
    DONG_GPU_SHADER_DIR="${CMAKE_SOURCE_DIR}/backends/gpu/shaders"
)

target_link_libraries(dong_appcore PUBLIC dong dong_gpu_backend)
if(TARGET gpu)
    target_link_libraries(dong_appcore PRIVATE gpu)
endif()

if(UNIX AND NOT APPLE)
    target_link_libraries(dong_appcore PRIVATE stdc++)
endif()

if(DONG_OPTIMIZE_SIZE)
    if(WIN32 AND NOT MINGW)
        target_link_options(dong_appcore PRIVATE /OPT:REF /OPT:ICF=3)
    else()
        target_compile_options(dong_appcore PRIVATE -ffunction-sections -fdata-sections)
        target_compile_options(dong_appcore PRIVATE -fvisibility=hidden -fvisibility-inlines-hidden)
        target_link_options(dong_appcore PRIVATE -Wl,--gc-sections -Wl,--icf=safe)
    endif()
endif()

install(TARGETS dong_appcore
    ARCHIVE DESTINATION lib
    LIBRARY DESTINATION lib
    RUNTIME DESTINATION bin
)

install(DIRECTORY include/
    DESTINATION include/dong/appcore
    FILES_MATCHING PATTERN "*.h"
)
