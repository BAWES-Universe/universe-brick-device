# Brick firmware, Waveshare ESP32-S3-Touch-AMOLED-1.75C

    idf.py set-target esp32s3 && idf.py build && idf.py merge-bin -o brick-merged.bin     # ESP-IDF 5.5.5
    cmake -S host -B build-host && cmake --build build-host -j && ./build-host/brick_test && ./build-host/test_sound && ./build-host/test_music && ./build-host/test_net && ./build-host/test_strips && ./build-host/test_link && ./build-host/test_talk && ./build-host/test_voice && ./build-host/test_weather && ./build-host/test_nap && ./build-host/brick_feel --check && ./build-host/brick_speed  # after idf.py fetched LVGL
    node tools/gen_assets.js <mock index.html>                                             # art and text from the mock
    mkdir -p <ppm dir> && ./build-host/brick_snap <ppm dir> && node tools/compare.js <mock> <ppm dir> <out dir>  # pictures beside the mock

- `main/core/` plain C: movement and game (`world.c`), tilt and shake (`motion.c`), drawing (`render.c`).
- The apps: how they behave is `core/apps.c`, how they look is `core/draw_apps.c`.
- Sound: `core/sound.c` mixes (plain C, `host/test_sound.c`), `audio.c` feeds the speaker.
- Hold to talk: `core/talkui.c` and `core/draw_talk.c` are the screens, `talk_board.c` the microphones (powered only while the side button is held) and the answer's sound, `core/talk.c` the turn over the link. Nothing said or heard is written to flash or to the log.
- `tools/gen_ui.js <mock>` makes the apps' text and icons (`core/brick_ui.h`).
- `main/screen.c` LVGL glue, also run by the tests. `main/main.c` the board.
- The background on home follows city, hour, weather and temperature: `core/living.c` paints the still picture,
  `core/life.c` says what it is like outside and when the Brick sleeps, `core/city.c` the cities
  (`tools/cities.txt`, `tools/gen_cities.py`), `core/land_data.h` the landmarks (`node tools/gen_land.js <mock>`),
  `core/weather.c` and `weather_net.c` the sheet that `weather/` makes. Weather data from MET Norway, CC BY 4.0. No sheet address is built in (`CONFIG_BRICK_WEATHER_URL`).
- Dimming and sleep: rules, times and levels in `main/core/power.h`; `power.c` decides, `screen.c` acts.
  What wakes it: `screen.c`, with a lift told apart from walking by `main/core/wake.c`.
- Playing with the Brick on home (tickle, stroke, poke, throw, shake, sleep): what each sets off in
  `core/reactions.c`, how the stickers are drawn in `core/draw_fun.c`, their shapes in `tools/gen_stickers.js`
  (writes `core/stickers.h`). Tests: `host/test_fun.inc`.
- How the Brick moves on home, beside an older version: `tools/feel.sh <older source folder>`.
- Tilt direction: two lines at the top of `main/core/motion.h`.
- `sdkconfig.final` is the settings file this image was built with, kept for reading.
- `tools/fonts/Rubik.ttf` is under the SIL Open Font License (`OFL.txt` beside it).
- Wi-Fi setup by phone and the clock: `core/setup.c` (what happens when), `core/portal.c` (form, name answers,
  redirects), `core/clock.c` with `core/zones.h` (`tools/gen_zones.py`), `core/netview.c` and `core/draw_net.c`
  (the screens), `net.c` (the radio, the only place that uses it), `setup_page.c` (serves the page). Tests: `host/test_net.c`.
- The page on the phone is `web/setup.html`. After changing it: `python3 tools/pack_page.py` (writes
  `main/setup_page_data.h`, gzipped), then `node tools/test_page.js` (the page in a browser against a made-up Brick; once before it,
  `npm install --no-save playwright` and `npx playwright install chromium`).
  `tools/pack_page.py --check` says whether the packed page is up to date. Its heading font is Rubik Bold, cut to the
  Latin letters by `tools/gen_font.py` (SIL Open Font License, `web/OFL.txt`).
- Linking: `core/link.c` (what the Brick says to a server and what it keeps), `core/link_crypto.c`,
  `core/linkview.c` and `core/draw_link.c` (the screens), `link_net.c` (the connection). Not available yet: the
  server address (`CONFIG_BRICK_GATEWAY_URL`) is empty. Tests: `host/test_link.c`, `host/test_talk.c`;
  `host/link_pipe.c` runs the same code line by line, for a script to put in front of a test server with a test
  account.
- Battery: `sleeper.c` lets the chip sleep only with the screen off and no cable (`core/nap.c`, `core/drain.c`,
  tests in `host/test_nap.c`). While it may sleep, the motion sensor saves its readings and they are fetched in
  batches (`imu_batch.c`, `core/batch.c`). A battery line in the log says how often the chip woke, when it was
  allowed to sleep for long enough to tell.
- `core/qrcodegen.c` is Project Nayuki's QR Code generator 1.8.0 (MIT licence, in the file).
- The saved Wi-Fi password is kept in `nvs` in plain form.
