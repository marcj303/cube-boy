# Cube Boy

Cube Boy turns a Waveshare ESP32-S3-Touch-AMOLED-1.8 into a touch-first Game
Boy / Game Boy Color handheld: SH8601 AMOLED output, FT3168 touch controls,
SD-card ROM picker, ES8311 audio, battery/power management, and a USB serial
debug console.

See [CUBE-BOY.md](CUBE-BOY.md) for controls, measured performance, the serial
console commands, and device-proven state.

## Build & Flash

Requires `arduino-cli` with the `esp32:esp32` core installed (see
`sketch.yaml` for the pinned platform and library versions).

```bash
./tools/build-launcher.sh          # compile firmware -> dist/launcher/
./tools/flash-launcher.sh [port]   # upload (auto-detects /dev/cu.usbmodem*)
```

## Hardware

- Board: Waveshare ESP32-S3-Touch-AMOLED-1.8
- Flash: 16 MB, OPI PSRAM, custom partition scheme (`partitions.csv`)
- Serial: 115200 baud

## Repo Layout

- `rpg-cube.ino` + `src/` — the firmware. `src/emulator/gnuboy/` is the
  vendored GPLv2 gnuboy core (keep its notices intact).
- `libraries/WaveshareAmoledSensors` — onboard sensor/audio HAL (battery,
  RTC, IMU, ES8311).
- `libraries/Arduino_DriveBus`, `GFX_Library_for_Arduino`, etc. — bundled
  Waveshare/Arduino display and touch drivers.
- `tools/` — build, flash, and boot-safety check scripts.
- `partitions.csv` — the flash partition table.

## No ROMs included

This project does not include, bundle, or distribute any ROMs. Place legally
dumped `.gb`/`.gbc` files in `/roms` on the microSD card yourself.

## Legacy RPG catalog

The original RPG Cube touchscreen game launcher and its 14-game
`StoryGameLite` catalog were retired when this repo became Cube Boy. That
work lives on unchanged in the sibling
[rpg-cube-archive](../rpg-cube-archive) repo.
