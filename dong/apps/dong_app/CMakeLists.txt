# dong_app - Standalone HTML/tsfg Viewer using AppCore (in-dreaming/gpu)

add_executable(dong_app
    src/main.c
)

target_include_directories(dong_app PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/appcore/include
)

target_link_libraries(dong_app PRIVATE dong_appcore dong)

if(WIN32)
    target_link_libraries(dong_app PRIVATE user32 gdi32 ole32 shell32 advapi32)
elseif(APPLE)
    target_link_libraries(dong_app PRIVATE
        "-framework CoreFoundation"
        "-framework CoreGraphics"
        "-framework CoreText"
    )
elseif(NOT ANDROID)
    target_link_libraries(dong_app PRIVATE stdc++)
endif()

install(TARGETS dong_app RUNTIME DESTINATION bin)
