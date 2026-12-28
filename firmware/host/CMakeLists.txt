# Builds the drawing, movement and screen code on a PC with the same LVGL as the board.
#   cmake -S host -B build-host [-DLVGL_DIR=...] && cmake --build build-host -j
#   ./build-host/brick_test            host tests
#   ./build-host/brick_snap out_dir    pictures (PPM) of each scene and mood
#   ./build-host/brick_feel --check    fingers and tilts on home: what moves it and what must not
#   ./build-host/brick_speed           every screen played for 5 s: fails if one is too slow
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

add_library(brick STATIC ${MAIN}/core/world.c ${MAIN}/core/motion.c ${MAIN}/core/wake.c ${MAIN}/core/render.c ${MAIN}/core/power.c ${MAIN}/core/apps.c ${MAIN}/core/draw_apps.c ${MAIN}/core/reactions.c ${MAIN}/core/draw_fun.c ${MAIN}/core/bars.c ${MAIN}/core/charge.c ${MAIN}/core/sound.c ${MAIN}/core/pack.c ${MAIN}/core/player.c ${MAIN}/core/mp3.c ${MAIN}/core/answer.c ${MAIN}/core/setup.c ${MAIN}/core/portal.c ${MAIN}/core/clock.c ${MAIN}/core/netview.c ${MAIN}/core/draw_net.c ${MAIN}/core/linkview.c ${MAIN}/core/draw_link.c ${MAIN}/core/talkui.c ${MAIN}/core/draw_talk.c ${MAIN}/core/qrcodegen.c ${MAIN}/screen.c ${MAIN}/core/touch_latch.c ${MAIN}/core/keep.c ${MAIN}/core/te.c ${MAIN}/core/living.c ${MAIN}/core/life.c ${MAIN}/core/city.c ${MAIN}/core/weather.c ${MAIN}/core/carry.c ${MAIN}/core/restarts.c pc.c)
target_include_directories(brick PUBLIC ${MAIN} ${MAIN}/core ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(brick PUBLIC lvgl m)

option(SANITIZE "address and undefined-behaviour checks" OFF)
if(SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=all)
  add_link_options(-fsanitize=address,undefined)
  target_compile_options(brick PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=all)
endif()

# libopus, the same sources and fixed-point build as the board's (fetched by "idf.py build")
set(OPUS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../managed_components/78__esp-opus)
if(EXISTS ${OPUS_DIR})
  file(GLOB OPUS_SRC ${OPUS_DIR}/celt/*.c ${OPUS_DIR}/silk/*.c ${OPUS_DIR}/silk/fixed/*.c)
  list(FILTER OPUS_SRC EXCLUDE REGEX "(demo|compare)[^/]*$")     # the file's name, not the folders above it
  foreach(f opus opus_decoder opus_encoder extensions repacketizer)
    list(APPEND OPUS_SRC ${OPUS_DIR}/src/${f}.c)
  endforeach()
  add_library(opus STATIC ${OPUS_SRC})
  target_include_directories(opus PUBLIC ${OPUS_DIR}/include PRIVATE ${OPUS_DIR} ${OPUS_DIR}/celt ${OPUS_DIR}/silk ${OPUS_DIR}/silk/fixed)
  target_compile_definitions(opus PRIVATE FIXED_POINT=1 DISABLE_FLOAT_API USE_ALLOCA HAVE_ALLOCA_H HAVE_LRINT HAVE_LRINTF OPUS_BUILD)
  target_compile_options(opus PRIVATE -w)
  add_executable(test_voice test_voice.c ${MAIN}/core/voice.c)
  target_include_directories(test_voice PRIVATE ${MAIN}/core)
  target_link_libraries(test_voice opus m)
endif()

foreach(t brick_test brick_snap brick_speed brick_feel test_strips)
  string(REPLACE brick_ "" src ${t})
  add_executable(${t} ${src}.c)
  target_link_libraries(${t} PRIVATE brick)
  target_compile_options(${t} PRIVATE -Wall -Wextra -Wshadow)
endforeach()
target_compile_options(brick PRIVATE -Wall -Wextra -Wshadow -Wno-unused-parameter)

add_executable(test_nap test_nap.c ${MAIN}/core/nap.c ${MAIN}/core/drain.c ${MAIN}/core/batch.c)
target_include_directories(test_nap PRIVATE ${MAIN}/core)
target_compile_options(test_nap PRIVATE -Wall -Wextra -Wshadow)

add_executable(test_weather test_weather.c ${MAIN}/core/weather.c)
target_include_directories(test_weather PRIVATE fake_esp ${MAIN} ${MAIN}/core)

add_executable(test_sound test_sound.c)
target_link_libraries(test_sound PRIVATE brick)

add_executable(test_music test_music.c)
target_link_libraries(test_music PRIVATE brick pthread)
target_compile_definitions(test_music PRIVATE TONES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tones")
target_compile_options(test_music PRIVATE -Wall -Wextra -Wshadow)

add_executable(test_net test_net.c)
target_link_libraries(test_net PRIVATE brick)
target_compile_definitions(test_net PRIVATE MAIN_DIR="${MAIN}")
target_compile_options(test_net PRIVATE -Wall -Wextra -Wshadow)

# linking, with the cJSON and mbedTLS that ESP-IDF builds into the board
set(IDF_DIR $ENV{IDF_PATH} CACHE PATH "ESP-IDF, for the linking test")
if(EXISTS ${IDF_DIR}/components/mbedtls/mbedtls/library)
  file(GLOB MBEDTLS_SRC ${IDF_DIR}/components/mbedtls/mbedtls/library/*.c)
  add_library(mbed STATIC ${MBEDTLS_SRC} ${IDF_DIR}/components/json/cJSON/cJSON.c)
  target_include_directories(mbed PUBLIC ${IDF_DIR}/components/mbedtls/mbedtls/include ${IDF_DIR}/components/json/cJSON)
  target_include_directories(mbed PRIVATE ${IDF_DIR}/components/mbedtls/mbedtls/library)
  target_compile_options(mbed PRIVATE -w)
  add_executable(test_link test_link.c ${MAIN}/core/link.c ${MAIN}/core/link_crypto.c ${MAIN}/core/talk.c)
  target_include_directories(test_link PRIVATE ${MAIN}/core)
  target_link_libraries(test_link PRIVATE mbed)
  target_compile_options(test_link PRIVATE -Wall -Wextra -Wshadow)
  add_executable(test_talk test_talk.c ${MAIN}/core/talk.c ${MAIN}/core/link_crypto.c)
  target_include_directories(test_talk PRIVATE ${MAIN}/core)
  target_link_libraries(test_talk PRIVATE mbed)
  target_compile_options(test_talk PRIVATE -Wall -Wextra -Wshadow)
  add_executable(link_pipe link_pipe.c ${MAIN}/core/link.c ${MAIN}/core/link_crypto.c ${MAIN}/core/talk.c)
  target_include_directories(link_pipe PRIVATE ${MAIN}/core)
  target_link_libraries(link_pipe PRIVATE mbed)
  target_compile_options(link_pipe PRIVATE -Wall -Wextra -Wshadow)
endif()
