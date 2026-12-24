# Brick firmware, Waveshare ESP32-S3-Touch-AMOLED-1.75C

    idf.py set-target esp32s3 && idf.py build && idf.py merge-bin -o brick-merged.bin     # ESP-IDF 5.5.5
    cmake -S host -B build-host && cmake --build build-host -j && ./build-host/brick_test && ./build-host/test_sound && ./build-host/test_music && ./build-host/test_net && ./build-host/test_strips && ./build-host/test_link && ./build-host/brick_speed  # after idf.py fetched LVGL
    node tools/gen_assets.js <mock index.html>                                             # art, scenes, text from the mock
    mkdir -p <ppm dir> && ./build-host/brick_snap <ppm dir> && node tools/compare.js <mock> <ppm dir> <out dir>  # pictures beside the mock

- `main/core/` plain C: movement and game (`world.c`), tilt and shake (`motion.c`), drawing (`render.c`).
- The apps: how they behave is `core/apps.c`, how they look is `core/draw_apps.c`.
- Sound: `core/sound.c` mixes (plain C, `host/test_sound.c`), `audio.c` feeds the speaker. Microphones are never set up.
- `tools/gen_ui.js <mock>` makes the apps' text and icons (`core/brick_ui.h`).
- `main/screen.c` LVGL glue, also run by the tests. `main/main.c` the board.
- Dimming and sleep: rules, times and levels in `main/core/power.h`; `power.c` decides, `screen.c` acts.
- Playing with the Brick on home (tickle, stroke, poke, throw, shake, sleep): what each sets off in
  `core/reactions.c`, how the stickers are drawn in `core/draw_fun.c`, their shapes in `tools/gen_stickers.js`
  (writes `core/stickers.h`). Tests: `host/test_fun.inc`.
- Tilt direction: two lines at the top of `main/core/motion.h`.
- `sdkconfig.final` is the settings file this image was built with, kept for reading.
- `tools/fonts/Rubik.ttf` is under the SIL Open Font License (`OFL.txt` beside it).
- Wi-Fi setup by phone and the clock: `core/setup.c` (what happens when), `core/portal.c` (form, name answers,
  redirects), `core/clock.c` with `core/zones.h` (`tools/gen_zones.py`), `core/netview.c` and `core/draw_net.c`
  (the screens), `net.c` (the radio, the only place that uses it), `setup_page.c` (the page). Tests: `host/test_net.c`.
- Linking: `core/link.c` (what the Brick says to a server and what it keeps), `core/link_crypto.c`,
  `core/linkview.c` and `core/draw_link.c` (the screens), `link_net.c` (the connection). Not available yet: the
  server address (`CONFIG_BRICK_GATEWAY_URL`) is empty. Tests: `host/test_link.c`; `host/link_pipe.c` runs the
  same code line by line, for a script to put in front of a test server with a test account.
- `core/qrcodegen.c` is Project Nayuki's QR Code generator 1.8.0 (MIT licence, in the file).
- The saved Wi-Fi password is kept in `nvs` in plain form.
