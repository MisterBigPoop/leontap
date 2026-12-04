cmake_minimum_required(VERSION 3.22.1)
project("internal_cheat")

set(IMGUI_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui)

add_library(cheat SHARED
    cheat_payload.cpp
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp
)

target_include_directories(cheat PRIVATE
    ${IMGUI_DIR}
    ${IMGUI_DIR}/backends
)

find_library(log-lib log)
find_library(egl-lib EGL)
find_library(gles-lib GLESv3)

target_link_libraries(cheat
    ${log-lib}
    ${egl-lib}
    ${gles-lib}
)

add_library(injector SHARED
    injector_main.cpp
)
target_link_libraries(injector ${log-lib})

add_executable(injector_bin
    injector_main.cpp
)
target_link_libraries(injector_bin ${log-lib})

add_custom_command(TARGET injector_bin POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_SOURCE_DIR}/../jniLibs/${ANDROID_ABI}"
    COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:injector_bin>" "${CMAKE_CURRENT_SOURCE_DIR}/../jniLibs/${ANDROID_ABI}/libinjector_bin.so"
)
