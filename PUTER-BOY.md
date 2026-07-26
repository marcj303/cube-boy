# Puter Boy for Waveshare AMOLED 1.8

The RPG campaign catalog is being replaced by a touch-first ROM launcher for
the Waveshare ESP32-S3-Touch-AMOLED-1.8. The launcher keeps the board-specific
hardware work: SH8601 AMOLED output, FT3168 touch, SD_MMC, ES8311 audio
support, power management, and USB serial boot diagnostics.

## GB and GBC

Place legally dumped, uncompressed .gb and .gbc files in the /roms directory
at the root of a FAT32 microSD card. Puter Boy creates /saves automatically
and writes battery-backed .sav files there.

The screen uses an integer 2x render of the native 160x144 Game Boy image
(320x288), leaving the lower AMOLED area for touch controls. Tap a list row
to select it and tap it again to launch. During a game, the lower controls are
left, right, B, and A; tapping the display sends START. The hardware BOOT
button returns safely to the ROM list and flushes a pending battery save.

No ROMs are included or distributed by this project.

## Console scope

- **GB/GBC:** implemented with the vendored gnuboy core from Puter Boy /
  Cypher Boy. The core is GPLv2; its source and notices live in
  src/emulator/gnuboy/.
- **NES:** intended next port, using Puter Boy's vendored nofrendo core and
  the same ROM-picker seam. It is not yet exposed as playable in this build.
- **GBA:** research-only. The referenced mgba-esp32 fork is an old ESP-IDF
  3.x port, not an Arduino library. It must first pass a modern ESP32-S3
  compile, controller/display integration, and on-device frame-time test
  before it can be advertised as supported.
- **GameCube:** out of scope for local emulation on an ESP32-S3.

## Proof labels

compile-ready means the Arduino image links against this target's current
toolchain. uploaded means a particular board accepted the image. device-
proven requires observing the picker, SD ROM enumeration, touch controls,
save creation, and gameplay on the AMOLED hardware.
