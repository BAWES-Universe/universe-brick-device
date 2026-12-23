# First Brick screen, Waveshare ESP32-S3-Touch-AMOLED-1.75C

    idf.py set-target esp32s3 && idf.py build && idf.py merge-bin -o brick-merged.bin     # ESP-IDF 5.5.5
    cmake -S host -B build-host && cmake --build build-host -j && ./build-host/brick_test  # after idf.py fetched LVGL
    node tools/gen_assets.js <mock index.html>                                             # art, scenes, text from the mock
    mkdir -p <ppm dir> && ./build-host/brick_snap <ppm dir> && node tools/compare.js <mock> <ppm dir> <out dir>  # pictures beside the mock

- `main/core/` plain C: movement and game (`world.c`), tilt and shake (`motion.c`), drawing (`render.c`).
- `main/screen.c` LVGL glue, also run by the tests. `main/main.c` the board.
- Dimming and sleep: rules, times and levels in `main/core/power.h`; `power.c` decides, `screen.c` acts.
- Tilt direction: two lines at the top of `main/core/motion.h`.
- `sdkconfig.final` is the settings file this image was built with, kept for reading.
- `tools/fonts/Rubik.ttf` is under the SIL Open Font License (`OFL.txt` beside it).
