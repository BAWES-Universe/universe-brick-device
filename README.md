<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/images/bawes-universe-logo-dark.svg">
    <img src="docs/images/bawes-universe-logo-light.svg" alt="BAWES Universe" width="180">
  </picture>
</p>

<h1 align="center">Universe Brick</h1>

<p align="center">Your Brick, alive on a round touchscreen you can hold.</p>

<p align="center">
  <img src="docs/images/brick.webp" alt="The Brick at home over its city, poked and tickled, then Bubble wrap, Balance, Music, Spinner, Draw and Flappy Brick" width="400">
  <br>
  <sub>Drawn on a PC by the firmware's own drawing code, with a made-up time and temperature.</sub>
</p>

<p align="center">
  <a href="https://github.com/BAWES-Universe/universe-brick-device/actions/workflows/ci.yml"><img src="https://github.com/BAWES-Universe/universe-brick-device/actions/workflows/ci.yml/badge.svg?branch=main" alt="CI"></a>
  <img src="https://img.shields.io/badge/status-early-orange" alt="Status: early">
  <a href="https://docs.waveshare.com/ESP32-S3-Touch-AMOLED-1.75C"><img src="https://img.shields.io/badge/board-Waveshare%20AMOLED%201.75C-8629fc" alt="Board: Waveshare ESP32-S3-Touch-AMOLED-1.75C"></a>
  <img src="https://img.shields.io/badge/ESP--IDF-5.5.5-E7352C?logo=espressif&logoColor=white" alt="ESP-IDF 5.5.5">
  <img src="https://img.shields.io/badge/LVGL-9.5-343839" alt="LVGL 9.5">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-AGPL--3.0-blue" alt="License: AGPL-3.0"></a>
  <a href="https://discord.gg/CXceJWnwNT"><img src="https://img.shields.io/badge/Discord-Join%20us-5865F2?logo=discord&logoColor=white" alt="Discord"></a>
  <a href="https://bawes.net"><img src="https://img.shields.io/badge/website-bawes.net-0A0814" alt="Website"></a>
</p>

<p align="center">
  <a href="#quick-setup"><img src="https://img.shields.io/badge/Quick%20setup-8629fc?style=for-the-badge" alt="Quick setup"></a>
  <a href="#get-the-board"><img src="https://img.shields.io/badge/Get%20the%20board-14121E?style=for-the-badge" alt="Get the board"></a>
</p>

This is the start of a [Universe](https://universe.bawes.net) Brick you can carry: a small companion that lives on its own screen over a picture of your city, reacts to your finger, plays your own songs, has eight little apps, and tells the time over your Wi-Fi.

> [!IMPORTANT]
> **Early days.** The Brick **cannot talk yet**, and **linking it to your Universe account is not available yet**. The code for both is here, but there is no server for it in this build, so holding **BOOT** only says it is not linked (or has no Wi-Fi).
>
> This is version 0.9.20. A build of it went onto a real board on 28 December 2026: it started without errors, joined Wi-Fi, and the home screen drew at 61 to 62 frames a second. That build also had the address of a weather sheet, which this one does not. Fixes from code review added here since then have not run on a board. Not tried on a board yet: waking from sleep by tap, lift or button. Not measured yet for this version: how long the battery lasts (see [Get the board](#get-the-board) for an earlier one).

![The Brick at home at sunset and in the rain, the app ring, the controls, Music, Bubble wrap, Draw and Flappy Brick](docs/images/screens.png)

## What it does today

| Do this | And the Brick |
|---|---|
| Tap it | Squashes with a "BOING!". Keep poking and it gets annoyed, then somersaults |
| Stroke it slowly | Melts, with hearts, and falls in love if you keep going |
| Rub it fast, back and forth | Is tickled until it rolls over laughing |
| Flick or drag it | Flies, then glides back to the middle after a couple of seconds |
| Tilt the board | Rolls your way |
| Shake the board | Gets dizzy (in most apps, a shake takes you home) |
| Swipe up, or press **BOOT** | Opens the app ring. In an app, **BOOT** or a swipe up from the bottom edge goes back to the ring |
| On the home screen, swipe down, starting beside the Brick | Shows brightness, volume, Wi-Fi, quiet mode and the battery level (swipe up from the middle, between the two sliders, to close) |
| Leave it alone for 20 seconds | Dims and dozes off, and 10 seconds later the screen turns off |
| Tap it, lift it to look at it, or press **BOOT** | Wakes up |
| Press **PWR** briefly | Sleeps or wakes. Put off this way, a tap or a lift does not wake it |
| Turn it on its face | Sleeps at once, after it has learned which way is up (touch it twice while it lies flat) |
| Plug in the cable | Is glad, and shows the charge along the bottom |
| Let the battery run low (15% or less) | Looks sleepy and dims, with a red battery on the home screen |

Behind it is a picture of your city, chosen when you set up Wi-Fi, that changes with the hour.

### Eight apps on the ring

| App | What you do |
|---|---|
| Balance | A spirit level and a game: keep the ball in the ring. It starts level with how you hold it. Tap to set level, hold to go back to true level |
| Draw | Draw something, then wake it up and watch it come alive |
| Music | Play your own songs once you [put them on](#put-your-own-songs-on-it), or three built-in tunes |
| Calculator | Add, subtract, multiply and divide |
| Focus | Set a timer on the rim; the screen wakes when it ends |
| Spinner | Flick it, let it run, touch it to brake |
| Flappy Brick | Tap to fly between the walls |
| Bubble wrap | Pop them all |

Your city, best scores, drawing and settings are kept when you restart. The drawing is saved when you leave **Draw** or when the screen dozes off. Before you unplug, press **BOOT** to leave it and wait 15 seconds, which leaves time for a second try if the first save fails. The Brick does not show that a save worked (only the monitor reports a failed one), so take a photo of any drawing you would hate to lose. If it cannot save drawings at all, because it is low on memory or an old one will not load, only the monitor says so, as the Brick starts. A very busy drawing is not kept, and the one saved before it stays.

## Wi-Fi and the clock

1. On the home screen, swipe down beside the Brick and tap the **Wi-Fi** button.
2. Scan the code on the Brick with your phone. The phone joins the Brick's own network and opens a setup page. If your phone cannot scan it, wait 20 seconds and the screen shows the network name, password and address. If the phone joins but no page opens, or the page fails to load, type `http://192.168.4.1/` into the phone's browser.
3. Choose your city, pick your Wi-Fi and type its password. The Brick tells you whether it worked.

The home screen then shows the time, in your phone's time zone. As built from this code, apart from your network and two public time servers (`pool.ntp.org` and `time.google.com`), the Brick talks to nothing. Wi-Fi is off while it sleeps. To forget the network, hold the Wi-Fi button for two seconds (it asks first).

The Brick keeps your Wi-Fi password in plain form in its memory, so anyone who has the board can read it.

## Get the board

You need the **Waveshare ESP32-S3-Touch-AMOLED-1.75C**: a 1.75" round 466×466 AMOLED touchscreen in an aluminium case, with a motion sensor, two microphones and USB-C. See [Waveshare's page for it](https://docs.waveshare.com/ESP32-S3-Touch-AMOLED-1.75C).

It is sold two ways. **To carry it around, pick the one with the battery included.** The other one only runs while plugged in, unless you add a battery. In one run off the cable, version 0.9.15 went from 94% to empty in 24 hours 18 minutes. Later versions are not measured yet, and how you use it will change the figure.

The 1.75C is the only model this code is written for. Waveshare also sells a 1.75 without the C, which we have not tried.

You also need a USB-C cable that carries data, and a computer with Windows, macOS or Linux.

## Quick setup

### 1. Install ESP-IDF 5.5.5

Follow [Espressif's install guide](https://docs.espressif.com/projects/esp-idf/en/v5.5.5/esp32s3/get-started/index.html) and pick version **5.5.5**. Then open the ESP-IDF terminal (on Windows, the "ESP-IDF PowerShell" shortcut). Run every command below in that terminal.

### 2. Get the code

```sh
git clone https://github.com/BAWES-Universe/universe-brick-device.git
cd universe-brick-device/firmware
```

### 3. Plug in the board and find its port

It usually shows up as `COM3` or similar on Windows (check Device Manager), `/dev/cu.usbmodem…` on macOS and `/dev/ttyACM0` on Linux. Use yours in place of `PORT` below.

**For the first install,** turn the board off, hold **BOOT**, and plug the cable in while holding it. Later updates work without the button.

### 4. Back up the whole board, and check the copy

> [!WARNING]
> Step 5 **removes everything on the board**: the software it came with and all its settings, including saved Wi-Fi. Do not go on until the copy is the full size and matches.

Do this once, before the first install. If an older `stock-backup.bin` is in the folder, move it away first, so a failed copy cannot pass for a new one. Run the three commands one at a time and **stop at any error**.

```sh
python -m esptool --chip esp32s3 -p PORT -b 460800 --after no_reset read_flash 0 0x2000000 stock-backup.bin
python -c "import os; n = os.path.getsize('stock-backup.bin'); print(n, 'full size' if n == 33554432 else 'WRONG SIZE, do not go on')"
python -m esptool --chip esp32s3 -p PORT -b 460800 --after no_reset verify_flash 0 stock-backup.bin
```

1. The first copies all 32 MB, which takes several minutes.
2. The second must say `33554432 full size`.
3. The third compares the copy with the board and must end with `verify OK`.

`--after no_reset` keeps the board from starting up in between and changing its own memory. Keep the file somewhere safe and private: it can hold your Wi-Fi password.

### 5. Erase the board and install

```sh
idf.py set-target esp32s3
idf.py build
idf.py -p PORT erase-flash flash monitor
```

`erase-flash` removes everything on the board, so run this only after step 4. To update a Brick later, use `idf.py -p PORT flash monitor` to keep its settings, scores and drawing. Leave **Draw** first and wait 15 seconds, to give the drawing time to save.

The first build downloads the board's libraries, so it needs internet. `monitor` shows what the board prints; press `Ctrl+]` to leave.

**Screen still dark?** Unplug the board and plug it back in **without** holding BOOT. On Windows it can stay in download mode after writing.

**Computer does not see the board?** With the cable out and the screen off, the chip sleeps to save battery. Press **PWR** to wake it, then plug in. If that does not help, hold **PWR** for about 10 seconds and plug in.

### Put your own songs on it

No songs come with this code. To load your own MP3, M4A, WAV or FLAC files, you also need Python and ffmpeg (the first command brings one):

```sh
python -m pip install imageio-ffmpeg
python tools/make_songs.py path/to/your/music
python -m esptool --chip esp32s3 -p PORT -b 460800 write_flash 0x1030000 songs.bin
```

About half an hour of music fits at the best quality, and about an hour at the lowest. The songs stay when you update with `flash`; `erase-flash` removes them. `tools/songs.example.txt` shows how to choose the order and the titles.

### Go back to the original software

```sh
python -m esptool --chip esp32s3 -p PORT -b 460800 write_flash 0 stock-backup.bin
```

We have not tested restoring a backup yet.

No backup? Waveshare publishes a [factory image](https://docs.waveshare.com/ESP32-S3-Touch-AMOLED-1.75C/Firmware-Flashing) for this board. It restores their software, not your own settings.

## Found something?

The first people to run this on their own boards will teach us the most. [Open an issue](https://github.com/BAWES-Universe/universe-brick-device/issues/new/choose) and tell us what you saw. In particular:

- Does the picture appear, and do the colours look right?
- How long does the battery last, and does the Brick wake when you tap or lift it?
- Does the screen stay off in your pocket?
- Does Wi-Fi setup work with your phone, and is the time right?
- Is the sound clear and loud enough?
- How smooth are the game, the Music screen and the spinner? The monitor prints frames per second and free memory every 5 seconds.

## Work on it without a board

The movement, apps, sound, drawing and setup logic are plain C, so they run on a PC. After one `idf.py build` (which downloads LVGL), in the ESP-IDF terminal:

```sh
cmake -S host -B build-host && cmake --build build-host -j     # test_sound also needs ffmpeg installed
./build-host/brick_test
./build-host/test_sound
./build-host/test_music
./build-host/test_net
./build-host/test_strips
./build-host/test_link
./build-host/test_talk
./build-host/test_voice
./build-host/test_weather
./build-host/test_nap
./build-host/brick_feel --check
```

| Folder | What is in it |
|---|---|
| `firmware/main/core/` | The Brick and its apps: movement, tilt and shake, sleep, drawing, the city behind it, sound, Wi-Fi setup, clock, linking, talking |
| `firmware/main/` | The screen and board code |
| `firmware/host/` | The PC tests and picture maker |
| `firmware/web/` | The page your phone shows during Wi-Fi setup |
| `firmware/tools/` | The song packer, the scripts that made the art, icons, text and time zones, the font, and the city list |
| `firmware/weather/` | The hourly job that makes the [weather sheet](firmware/weather/README.md) |

Changes come in as pull requests to `main`. CI builds the firmware and runs the tests on each one, and keeps the built image (`brick-merged.bin`) with the run.

## Weather sheet

Every hour a job in this repository makes one small file with the weather of 456 cities, for Bricks to read. The firmware can read such a file, but no address is built in, so a Brick built from this code shows no temperature. To try it with a copy of your own, set **Address of the weather sheet** under `idf.py menuconfig`. Weather data from [MET Norway](https://api.met.no), licensed under [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/).

## Related

- [workadventure-universe](https://github.com/BAWES-Universe/workadventure-universe): the Universe world where Bricks live
- [workadventure-universe-admin](https://github.com/BAWES-Universe/workadventure-universe-admin): Orbit, the admin app

## License

[AGPL-3.0](LICENSE). The Rubik font in `firmware/tools/fonts`, and the cut of it in `firmware/web`, are under the [SIL Open Font License](firmware/tools/fonts/OFL.txt). Two pieces of other people's code are in `firmware/main/core`: [minimp3](firmware/main/core/minimp3_LICENSE) (CC0) and Project Nayuki's QR Code generator (MIT). ESP-IDF, LVGL, libopus and Waveshare's board libraries are downloaded when you build and keep their own licenses. The BAWES and Universe logos belong to BAWES.
