idf_component_register(SRCS "main.c" "screen.c" "core/world.c" "core/motion.c" "core/render.c" "core/power.c"
                       "core/apps.c" "core/draw_apps.c" "core/sound.c" "audio.c"
                       INCLUDE_DIRS "." "core"
                       PRIV_REQUIRES nvs_flash esp_timer
                       EMBED_FILES "assets/scene_sunset.bin" "assets/scene_night.bin" "assets/scene_rain.bin")
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Wshadow -Wno-unused-parameter)
