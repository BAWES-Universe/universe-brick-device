# Brick firmware, Waveshare ESP32-S3-Touch-AMOLED-1.75C

    idf.py set-target esp32s3 && idf.py build && idf.py merge-bin -o brick-merged.bin     # ESP-IDF 5.5.5
    cmake -S host -B build-host && cmake --build build-host -j && ./build-host/brick_test && ./build-host/test_sound  # after idf.py fetched LVGL
    node tools/gen_assets.js <mock index.html>                                             # art, scenes, text from the mock
    mkdir -p <ppm dir> && ./build-host/brick_snap <ppm dir> && node tools/compare.js <mock> <ppm dir> <out dir>  # pictures beside the mock

- `main/core/` plain C: movement and game (`world.c`), tilt and shake (`motion.c`), drawing (`render.c`).
- The apps: how they behave is `core/apps.c`, how they look is `core/draw_apps.c`.
- Sound: `core/sound.c` mixes (plain C, `host/test_sound.c`), `audio.c` feeds the speaker. Microphones are never set up.
- `tools/gen_ui.js <mock>` makes the apps' text and icons (`core/brick_ui.h`).
- `main/screen.c` LVGL glue, also run by the tests. `main/main.c` the board.
- Dimming and sleep: rules, times and levels in `main/core/power.h`; `power.c` decides, `screen.c` acts.
- Tilt direction: two lines at the top of `main/core/motion.h`.
- `sdkconfig.final` is the settings file this image was built with, kept for reading.
- `tools/fonts/Rubik.ttf` is under the SIL Open Font License (`OFL.txt` beside it).
