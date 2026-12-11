cmake_minimum_required(VERSION 3.12)
project(cyberdeck_sim C)

set(CMAKE_C_STANDARD 11)

add_subdirectory(lvgl)

# lv_conf.h lives in this directory; make it visible to all lvgl sources
target_include_directories(lvgl PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lvgl PUBLIC LV_CONF_INCLUDE_SIMPLE)

add_executable(cyberdeck_sim main.c)

find_package(SDL2 REQUIRED)
if(TARGET SDL2::SDL2)
    target_link_libraries(cyberdeck_sim PRIVATE lvgl::lvgl SDL2::SDL2)
else()
    target_link_libraries(cyberdeck_sim PRIVATE lvgl::lvgl ${SDL2_LIBRARIES})
    target_include_directories(cyberdeck_sim PRIVATE ${SDL2_INCLUDE_DIRS})
endif()