cmake_minimum_required(VERSION 3.16)
project(hat_core_tests CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_options(-Wall -Wextra -Werror)

set(FW ${CMAKE_CURRENT_LIST_DIR}/../..)
add_executable(test_core
    test_core.cpp
    ${FW}/components/core/src/power_manager.cpp
    ${FW}/components/core/src/thermo.cpp)
target_include_directories(test_core PRIVATE
    ${FW}/components/core/include
    ${FW}/components/board/include)

add_executable(render_screens
    render_screens.cpp
    ${FW}/components/gfx/src/framebuffer.cpp
    ${FW}/components/gfx/src/fonts.cpp
    ${FW}/components/gfx/src/screens.cpp)
target_include_directories(render_screens PRIVATE ${FW}/components/gfx/include)

add_executable(test_settings
    test_settings.cpp
    ${FW}/components/core/src/setting_table.cpp
    ${FW}/components/core/src/power_manager.cpp
    ${FW}/components/core/src/thermo.cpp)
target_include_directories(test_settings PRIVATE
    ${FW}/components/core/include
    ${FW}/components/board/include)
