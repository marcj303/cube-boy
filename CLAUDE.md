# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this is

**Cube Boy**: firmware for the Waveshare ESP32-S3-Touch-AMOLED-1.8 that turns it into a touch-first Game Boy / Game Boy Color handheld. The top-level sketch (`rpg-cube.ino` + `src/`) is the whole product: SH8601 AMOLED output, FT3168 touch controls, SD_MMC ROM picker, ES8311 audio, battery/power management, and a USB serial debug console. The emulator core is vendored gnuboy (`src/emulator/gnuboy/`, GPLv2 — keep its notices intact).

`CUBE-BOY.md` is the source of truth for current device-proven state, measured performance, controls, and the serial console commands. Update it when behavior changes.

The repo previously carried a legacy RPG-campaign game launcher (`apps/gameos-*`, `libraries/WaveshareAmoledPorts/StoryGameLite`, `tools/catalog/`, plus `src/Launcher.cpp`/`src/SerialShell.cpp`). It has been fully removed and archived to the sibling `rpg-cube-archive` repo — don't resurrect it here.

## Build, flash, verify

Requires `arduino-cli` with the `esp32:esp32` core (see `sketch.yaml` for the pinned platform and library versions). Shared libraries come from `libraries/` in-repo plus `~/Documents/Arduino/libraries` (override with `ARDUINO_LIB_ROOT`).

```bash
./tools/build-launcher.sh          # compile firmware → dist/launcher/
./tools/flash-launcher.sh [port]   # upload (auto-detects /dev/cu.usbmodem*, 1200-baud touch reset)
```

FQBN: `esp32:esp32:esp32s3:FlashSize=16M,PSRAM=opi,USBMode=hwcdc,CDCOnBoot=cdc,PartitionScheme=custom` with the repo's `partitions.csv`.

No unit tests. Verification tiers (defined in `CUBE-BOY.md`): *compile-ready* → *uploaded* → *device-proven*. Don't claim device-proven without observing the picker, ROM enumeration, touch, save creation, and gameplay on hardware. The serial console (115200 baud) is how you bench-drive the device: digits/`+`/`-`/`x` select and launch ROMs, `q` quits, `m` pause menu, `S`/`L` save/load state, `f` fast-forward, `i` state dump, w/a/s/d/j/k/g/h pulse the joypad, and a once-per-second `[perf]` line reports frame timing, fps, skip counts, audio under/overruns, and free heap.

## Boot-crash gotcha: never put setup()/loop() in a .ino

On this toolchain the sketch preprocessor can emit a self-recursive `setup()` when `setup()`/`loop()` are defined in a `.ino` — it compiles cleanly but panics at boot before any output. All real code lives in `src/` (`Main.cpp` owns setup/loop); the `.ino` stays code-free. `tools/check-setup-recursion.sh` disassembles the built ELF and fails the build if this fires; `build-launcher.sh` runs it automatically.

## Performance and audio constraints (device-measured, load-bearing)

- **80 MHz QSPI** to the SH8601 panel (`AMOLED_QSPI_HZ` in `src/BoardConfig.h`) is what gets full-speed emulation (59.7 fps, 5.9 ms present). Drop back to 40000000 only if a panel misbehaves.
- Fused internal 2× scale + raw pre-swapped `writeBytes` (not per-pixel paths) is part of that budget; the GB image renders at 320×288, leaving the lower AMOLED area for touch controls.
- **Audio must run at 32768 Hz** — the only rate where gnuboy's integer cycles-per-sample divider (2^21/64) is exact. Output goes through a same-task FIFO ring drained non-blocking into I2S DMA. Audio failure is soft: missing codec → game runs silent.
- `IRAM_ATTR` on `gb_cpu_emulate` was measured (<1% change) and deliberately reverted — don't re-add it expecting a win.

## Behavior contracts

- BOOT short press: pause menu (never exits a game). BOOT held 3 s: flush pending battery save, return to picker.
- ROM picker: alphabetical, 6 rows/page, 96-ROM cap; `/roms` on a FAT32 card, `/saves` auto-created for `.sav` and `.state` files.
- Volume/mute persist in NVS namespace `wamoledos` (`soundVol`, `soundMute`).
- Save states use gnuboy's own serializer — don't invent a parallel format.
- No ROMs are included or distributed by this project.

## Console scope

GB/GBC only (device-proven). NES (nofrendo) is the intended next port through the same ROM-picker seam but is not playable yet. GBA was researched and scrapped (see `CUBE-BOY.md`): the only viable GPLv2 core projects to ~25-40 emulated fps on this chip versus the GB/GBC core's locked 59.7 fps, and 16 MB titles can't fit any storage tier — don't re-litigate without new hardware. GameCube is out of scope. Don't advertise a console as supported until it meets the device-proven bar.
