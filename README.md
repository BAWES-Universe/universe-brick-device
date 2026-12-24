<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/images/bawes-universe-logo-dark.svg">
    <img src="docs/images/bawes-universe-logo-light.svg" alt="BAWES Universe" width="180">
  </picture>
</p>

<h1 align="center">Universe Brick</h1>

<p align="center">Your Brick, alive on a round touchscreen you can hold.</p>

<p align="center">
  <img src="docs/images/brick.webp" alt="The Brick being poked, petted and flung, then its app ring with Bubble wrap, Balance, Music, Pet, Draw and Flappy Brick" width="400">
  <br>
  <sub>Drawn on a PC by the firmware's own drawing code.</sub>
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

This is the start of a [Universe](https://universe.bawes.net) Brick you can carry: a small companion that lives on its own screen, reacts to your finger, and has eight little apps with sound and music built in.

> [!IMPORTANT]
> **Early days.** The Brick has **no Wi-Fi, no talking and no link to your Universe account** yet.
>
> Version 0.3.0 went onto a real board on 23 December 2026: it runs without errors, the home screen draws about 57 frames a second and the speaker starts. The code here is **0.3.1**, with fixes from review, and has not been on a board yet. Not yet checked by hand: waking from sleep, which way tilting slides things, and how loud it is.

![The Brick at home, the app ring, Bubble wrap, Balance, Music, Pet, Draw and Flappy Brick](docs/images/screens.png)

## What it does today

| Do this | And the Brick |
|---|---|
| Tap it | Squashes and bounces |
| Stroke it slowly | Enjoys it, with hearts |
| Rub it fast, back and forth | Is tickled |
| Drag it and let go | Flies and bounces around the screen |
| Tilt the board | Slides your way |
| Shake the board | Gets dizzy (in most apps, a shake takes you home) |
| Swipe sideways, away from the Brick | Moves to another scene: Sunset, Night, Rain, Black |
| Swipe up, or press **BOOT** | Opens the app ring. In an app, **BOOT** goes back to the ring, and on the ring it goes home |
| On the home screen, swipe down, starting beside the Brick | Shows brightness, volume, quiet mode and the battery level (swipe up from the middle, between the two sliders, to close) |
| Leave it alone for 20 seconds | Dims and dozes off, and 10 seconds later the screen turns off |
| Touch it, press **BOOT** or pick it up | Wakes up |
| Turn it on its face | Sleeps at once, after it has learned which way is up (touch it twice while it lies flat) |

### Eight apps on the ring

| App | What you do |
|---|---|
| Balance | Tilt the board to hold the ball in the middle |
| Draw | Draw something, then wake it up and watch it come alive |
| Music | Play three original tunes |
| Calculator | Add, subtract, multiply and divide |
| Focus | Set a timer on the rim; the screen wakes when it ends |
| Pet | Feed it, play with it, wash it |
| Flappy Brick | Tap to fly between the walls |
| Bubble wrap | Pop them all |

Your scene, best scores, drawing, pet and settings are kept when you restart. The drawing is saved when you leave **Draw** or when the screen dozes off. Before you unplug, press **BOOT** to leave it and wait 15 seconds, which leaves time for a second try if the first save fails. The Brick does not show that a save worked (only the monitor reports a failed one), so take a photo of any drawing you would hate to lose. If it cannot save drawings at all, because it is low on memory or an old one will not load, only the monitor says so, as the Brick starts. A very busy drawing is not kept, and the one saved before it stays. The pet’s needs are saved only once a minute, so also wait about 75 seconds after looking after it.

## Get the board

You need the **Waveshare ESP32-S3-Touch-AMOLED-1.75C**: a 1.75" round 466×466 AMOLED touchscreen in an aluminium case, with a motion sensor, two microphones and USB-C. See [Waveshare's page for it](https://docs.waveshare.com/ESP32-S3-Touch-AMOLED-1.75C).

It is sold two ways. **To carry it around, pick the one with the battery included.** The other one only runs while plugged in, unless you add a battery. We have not tested this firmware on battery yet.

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

`erase-flash` removes everything on the board, so run this only after step 4. To update a Brick later, use `idf.py -p PORT flash monitor` to keep its settings, scores and drawing. Leave **Draw** first and wait 15 seconds, to give the drawing time to save (75 seconds if you have just looked after the pet).

The first build downloads the board's libraries, so it needs internet. `monitor` shows what the board prints; press `Ctrl+]` to leave.

**Screen still dark?** Unplug the board and plug it back in **without** holding BOOT. On Windows it can stay in download mode after writing.

### Go back to the original software

```sh
python -m esptool --chip esp32s3 -p PORT -b 460800 write_flash 0 stock-backup.bin
```

We have not tested restoring a backup yet.

No backup? Waveshare publishes a [factory image](https://docs.waveshare.com/ESP32-S3-Touch-AMOLED-1.75C/Firmware-Flashing) for this board. It restores their software, not your own settings.

## Found something?

The first people to run this on their own boards will teach us the most. [Open an issue](https://github.com/BAWES-Universe/universe-brick-device/issues/new/choose) and tell us what you saw. In particular:

- Does the picture appear, and do the colours look right?
- When you tip the board, does the Brick slide the right way? The direction is not confirmed yet (`firmware/main/core/motion.h`).
- Does the screen sleep and wake when you expect?
- Is the sound clear and loud enough?
- How smooth are the game, the Music screen and the rainy scene? The monitor prints frames per second and free memory every 5 seconds.

## Work on it without a board

The movement, apps, sound and drawing are plain C, so they run on a PC. After one `idf.py build` (which downloads LVGL):

```sh
cmake -S host -B build-host && cmake --build build-host -j
./build-host/brick_test
./build-host/test_sound
```

| Folder | What is in it |
|---|---|
| `firmware/main/core/` | The Brick and its apps: movement, tilt and shake, sleep, drawing, sound |
| `firmware/main/` | The screen and board code |
| `firmware/host/` | The PC tests and picture maker |
| `firmware/tools/` | Scripts that made the art, icons and text from the design mock, and the font |

Changes come in as pull requests to `main`. CI builds the firmware and runs the tests on each one, and keeps the built image (`brick-merged.bin`) with the run.

## Related

- [workadventure-universe](https://github.com/BAWES-Universe/workadventure-universe): the Universe world where Bricks live
- [workadventure-universe-admin](https://github.com/BAWES-Universe/workadventure-universe-admin): Orbit, the admin app

## License

[AGPL-3.0](LICENSE). The Rubik font in `firmware/tools/fonts` is under the [SIL Open Font License](firmware/tools/fonts/OFL.txt). ESP-IDF, LVGL and Waveshare's board libraries are downloaded when you build and keep their own licenses. The BAWES and Universe logos belong to BAWES.
