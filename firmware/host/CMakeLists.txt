# Builds the drawing, movement and screen code on a PC with the same LVGL as the board.
#   cmake -S host -B build-host [-DLVGL_DIR=...] && cmake --build build-host -j
#   ./build-host/brick_test            host tests
#   ./build-host/brick_snap out_dir    pictures (PPM) of each scene and mood
# LVGL_DIR defaults to the copy that "idf.py build" downloads.
cmake_minimum_required(VERSION 3.16)
project(brick_host C)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_EXTENSIONS ON)
set(MAIN ${CMAKE_CURRENT_SOURCE_DIR}/../main)
set(LVGL_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../managed_components/lvgl__lvgl CACHE PATH "LVGL 9.5 source")

file(GLOB_RECURSE LVGL_SRC ${LVGL_DIR}/src/*.c)
add_library(lvgl STATIC ${LVGL_SRC})
target_include_directories(lvgl PUBLIC ${LVGL_DIR} ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lvgl PUBLIC LV_CONF_INCLUDE_SIMPLE)
target_compile_options(lvgl PRIVATE -w)

add_library(brick STATIC ${MAIN}/core/world.c ${MAIN}/core/motion.c ${MAIN}/core/render.c ${MAIN}/core/power.c ${MAIN}/core/apps.c ${MAIN}/core/draw_apps.c ${MAIN}/core/sound.c ${MAIN}/screen.c pc.c)
target_include_directories(brick PUBLIC ${MAIN} ${MAIN}/core ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(brick PRIVATE ASSET_DIR="${MAIN}/assets")
target_link_libraries(brick PUBLIC lvgl m)

option(SANITIZE "address and undefined-behaviour checks" OFF)
if(SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=all)
  add_link_options(-fsanitize=address,undefined)
  target_compile_options(brick PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=all)
endif()

foreach(t brick_test brick_snap)
  string(REPLACE brick_ "" src ${t})
  add_executable(${t} ${src}.c)
  target_link_libraries(${t} PRIVATE brick)
  target_compile_options(${t} PRIVATE -Wall -Wextra -Wshadow)
endforeach()
target_compile_options(brick PRIVATE -Wall -Wextra -Wshadow -Wno-unused-parameter)

add_executable(test_sound test_sound.c)
target_link_libraries(test_sound PRIVATE brick)
