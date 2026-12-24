# The timing build (idf.py -DBRICK_MEASURE=1) plays every screen by itself; the normal build has none of it.
set(measure_src "")
set(measure_inc "")
set(hot_ld "")
if(BRICK_MEASURE)
    set(measure_src "measure.c")
    set(measure_inc "../host")
    if(BRICK_HOT)
        set(hot_ld "hot.lf")
    endif()
endif()

idf_component_register(SRCS "main.c" ${measure_src} "screen.c" "core/world.c" "core/motion.c" "core/render.c" "core/power.c"
                       "core/apps.c" "core/reactions.c" "core/draw_fun.c" "core/draw_apps.c" "core/bars.c" "core/charge.c" "core/sound.c" "audio.c"
                            "core/pack.c" "core/player.c" "core/mp3.c" "songfiles.c"
                            "core/setup.c" "core/portal.c" "core/clock.c" "core/netview.c" "core/draw_net.c"
                            "core/qrcodegen.c" "net.c" "setup_page.c"
                            "core/link.c" "core/link_crypto.c" "core/linkview.c" "core/draw_link.c" "link_net.c"
                       INCLUDE_DIRS "." "core" ${measure_inc}
                       LDFRAGMENTS ${hot_ld}
                       PRIV_REQUIRES nvs_flash esp_timer esp_partition esp_wifi esp_netif esp_event esp_http_server lwip
                                     esp_app_format json mbedtls espressif__esp_websocket_client
                       EMBED_FILES "assets/scene_sunset.bin" "assets/scene_night.bin" "assets/scene_rain.bin")
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Wshadow -Wno-unused-parameter)
# The painting: no error numbers or not-a-number cases, so that smaller-of and larger-of are a
# compare in place and not a call into a library.
set_source_files_properties("core/render.c" "core/draw_apps.c" "core/draw_fun.c" "core/bars.c"
                            PROPERTIES COMPILE_OPTIONS "-fno-math-errno;-ffinite-math-only")
# strips are turned round for the panel with the S3's vector instructions
target_compile_definitions(${COMPONENT_LIB} PRIVATE BRICK_PIE=1)
if(BRICK_MEASURE)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE BRICK_MEASURE=1 BRICK_PAINT_STATS=1)
endif()
