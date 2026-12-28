# The product's own screen code (main/core) on the emulated board, timed by instructions run.
set(core ../../../main/core)
file(GLOB CORE_SRC ${core}/*.c)
list(FILTER CORE_SRC EXCLUDE REGEX "/(link|talk|link_crypto|voice)\\.c$")
idf_component_register(SRCS "main.c" ${CORE_SRC} INCLUDE_DIRS ${core} ../.. ../../../host ../../../main
                       PRIV_REQUIRES esp_timer esp_psram esp_hw_support)
target_compile_options(${COMPONENT_LIB} PRIVATE -w)
target_compile_definitions(${COMPONENT_LIB} PRIVATE BRICK_PAINT_STATS=1)
set_source_files_properties(${core}/render.c ${core}/draw_apps.c ${core}/draw_fun.c ${core}/bars.c ${core}/living.c
                            PROPERTIES COMPILE_OPTIONS "-fno-math-errno;-ffinite-math-only")
