# Cube Boy

Cube Boy turns a Waveshare ESP32-S3-Touch-AMOLED-1.8 into a pocket Game Boy /
Game Boy Color handheld. No physical buttons — everything, including the
D-pad, runs off the touchscreen, at a locked 59.7 fps.

<p align="center">
  <img src="docs/screenshots/picker.jpg" width="180" alt="ROM picker, sorted list with GB/GBC badges">
  <img src="docs/screenshots/gameplay-mario-tennis.jpg" width="180" alt="Mario Tennis gameplay with the touch controller">
  <img src="docs/screenshots/pause-menu.jpg" width="180" alt="Pause menu: save/load state, volume, theme">
  <br>
  <img src="docs/screenshots/gameplay-megaman-matrix-theme.jpg" width="180" alt="Mega Man in the Matrix theme, fast-forward active">
  <img src="docs/screenshots/gameplay-kirby-pinball.jpg" width="180" alt="Kirby's Pinball Land gameplay">
  <img src="docs/screenshots/title-pokemon-crystal-inheritance.jpg" width="180" alt="Pokémon Crystal Inheritance title screen">
</p>

## Features

- **Full-speed GB/GBC emulation** — 59.7 fps, measured and held steady on
  real hardware (not a compile-time claim).
- **Touch controller** — a big 3x2 button grid (B / Up / A, Left / Down /
  Right) plus SEL and MENU pills, with two-finger chording so you can hold a
  face button while steering.
- **Pause menu** — resume, save state, load state, volume, mute, fast
  forward, and a theme picker, all without leaving the game.
- **10 color themes** — dark and light palettes, switchable live, applied
  across the picker, menu, and in-game chrome.
- **Fast forward** — roughly 2.5x speed for grinding through slow menus.
- **Save states + battery saves** — both persist to the microSD card
  per-ROM.
- **Sorted, paged ROM picker** — recursively scans `/roms` and its subfolders,
  with GB/GBC badges, up to 96 ROMs.
- **Real audio** — Game Boy sound through the onboard speaker, tuned to the
  emulator's exact native sample rate.
- **USB serial console** — bench-drive the whole device (pick a ROM, press
  buttons, save/load state, watch live performance) without touching the
  screen.

For controls in detail, measured performance data, the serial console
command reference, and hardware/firmware internals, see
**[CUBE-BOY.md](CUBE-BOY.md)**.

## Build & Flash

Requires `arduino-cli` with the `esp32:esp32` core installed (see
`sketch.yaml` for the pinned platform and library versions).

```bash
./tools/build-launcher.sh waveshare       # compile AMOLED firmware
./tools/build-launcher.sh amoled206        # compile AMOLED-2.06 firmware
./tools/build-launcher.sh lcd2             # compile LCD-2 firmware
./tools/flash-launcher.sh [port] waveshare # upload AMOLED firmware
./tools/flash-launcher.sh [port] amoled206 # upload AMOLED-2.06 firmware
./tools/flash-launcher.sh [port] lcd2      # upload LCD-2 firmware
```

## Hardware

- Board: [Waveshare ESP32-S3-Touch-AMOLED-1.8](https://amzn.to/3Tdvasb)
- Flash: 16 MB, OPI PSRAM, custom partition scheme (`partitions.csv`)
- Serial: 115200 baud

The `lcd2` profile targets the [Waveshare ESP32-S3-Touch-LCD-2](https://www.waveshare.com/esp32-s3-touch-lcd-2.htm):
240×320 ST7789T3 SPI display, CST816D single-point touch, TF storage, 8 MB
PSRAM, and 16 MB flash. This board has no onboard audio codec, so Cube Boy
runs silently and labels audio as unavailable. The LCD-2 build is compile-ready
until it has been uploaded and exercised on the physical board.

The LCD-2 target is portrait with USB-C at the bottom. Its CST816D touch
coordinates use the same direct, unswapped portrait mapping already proven on
this board in the Starbeam firmware.

The `amoled206` profile targets the [Waveshare ESP32-S3-Touch-AMOLED-2.06](https://docs.waveshare.com/ESP32-S3-Touch-AMOLED-2.06):
410×502 CO5300 AMOLED, FT3168 touch, microSD, ES8311 audio, and 8 MB PSRAM.
Cube Boy draws the same layout as on the 1.8, centered on the larger screen.
The 2.06 build is compile-ready until it has been uploaded and exercised on
the physical board.

## No ROMs included

This project does not include, bundle, or distribute any ROMs. Place legally
dumped `.gb`/`.gbc` files in `/roms` or any subfolder on the microSD card
yourself.
