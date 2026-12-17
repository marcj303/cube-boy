# Cube Boy board profiles

Technical reference for Cube Boy: controls, audio, measured performance, the
serial console, console scope, and repo layout. For a features overview and
screenshots, see [README.md](README.md).

Cube Boy is a touch-first ROM launcher and GB/GBC emulator for the Waveshare
ESP32-S3-Touch-AMOLED-1.8, covering SH8601 AMOLED output, FT3168 touch,
SD_MMC, ES8311 audio, power management, and USB serial boot diagnostics.

## Repo Layout

- `cube-boy.ino` + `src/` — the firmware. `src/emulator/gnuboy/` is the
  vendored GPLv2 gnuboy core (keep its notices intact).
- `libraries/WaveshareAmoledSensors` — onboard sensor/audio HAL (battery,
  RTC, IMU, ES8311).
- `libraries/Arduino_DriveBus`, `GFX_Library_for_Arduino`, etc. — bundled
  Waveshare/Arduino display and touch drivers.
- `tools/` — build, flash, and boot-safety check scripts.
- `partitions.csv` — the flash partition table.

## Board profiles

The default `waveshare` profile is the field-proven AMOLED target. The `lcd2`
profile targets the Waveshare ESP32-S3-Touch-LCD-2 with an ST7789T3 240×320
SPI display, CST816D single-point touch, and SPI TF storage. It has no ES8311
codec, so audio is intentionally unavailable and the emulator runs without an
audio callback.

Build with `./tools/build-launcher.sh lcd2` and flash with
`./tools/flash-launcher.sh [port] lcd2`. A clean build is `compile-ready`;
successful upload is `uploaded`; only direct observation of the picker, TF
storage, touch controls, saves, and gameplay makes it `device-proven`.

The LCD-2 port reuses the board-field-proven 240×320 portrait display and
direct CST816D register mapping from the Starbeam project. LCD and TF use the
same ESP32 SPI host with independent chip selects, the display runs at 40 MHz,
and the LCD-2 profile uses native USB CDC with QIO flash. Its compact picker
shows five rows per page so pagination and the footer do not overlap.

The `amoled206` profile targets the Waveshare ESP32-S3-Touch-AMOLED-2.06 with
a CO5300 410×502 QSPI AMOLED, FT3168 touch, SD_MMC storage, and the ES8311
codec. It shares the AMOLED code path with `waveshare`. The same 368×448 UI is
centered on the larger panel, with a border of 20 to 28 px
(`UI_ORIGIN_X`/`UI_ORIGIN_Y` in `src/BoardConfig.h`). The CO5300 accepts only
address windows with an even start and an even size, so the UI draws into a
411 KB PSRAM framebuffer and sends each change in even-aligned windows. The
game image goes straight to the panel. The panel runs at 40 MHz
QSPI, because 80 MHz is not tested on the CO5300. Build with
`./tools/build-launcher.sh amoled206` and flash with
`./tools/flash-launcher.sh [port] amoled206`. The profile is `device-proven`.

## GB and GBC

Place legally dumped, uncompressed .gb and .gbc files in the /roms directory
or any subfolder on a FAT32 microSD card. Cube Boy scans recursively and
creates /saves automatically
and writes battery-backed .sav files and .state snapshots there.

The screen uses an integer 2x render of the native 160x144 Game Boy image
(320x288), leaving the lower AMOLED area for touch controls.

### Controls

- **Picker:** list is sorted alphabetically, six rows per page with PREV/NEXT
  page buttons (up to 96 ROMs). Tap a row to select, tap again to launch.
  The footer shows the page and the game count. The MENU pill in the header
  opens Settings. BOOT press rescans the card and returns to the list from
  Settings or Help. BOOT held 3 s enters USB drive mode on the AMOLED boards.
- **Settings:** Volume −/+, Brightness −/+, Theme, Screen off, USB drive
  mode, Help, and Back. Tap the left half of a −/+ row to lower the value
  and the right half to raise it. Volume 0 % is sound off. Brightness steps from 10 % to
  100 % and persists in NVS (`wamoledos/brightness`). The LCD-2 backlight is
  on or off only, so its brightness is fixed. Help lists the picker and
  in-game controls.
- **Screen off:** after 2 min (default), 5 min, or never without a touch or
  a BOOT press, the picker, Settings, Help, and the pause menu set the
  brightness to 0 to protect the AMOLED from burn-in. The next touch, BOOT
  press, or PWR press only wakes the screen. Gameplay and USB drive mode
  never blank the screen. The choice persists in NVS
  (`wamoledos/screenOff`).
- **Power off:** on the AMOLED boards, after 10 min without a touch or a
  BOOT press on battery, the picker, Settings, Help, and the pause menu
  flush the battery save and turn the board off through the AXP2101. USB
  power keeps the board on. Press PWR to turn the board back on.
  Holding PWR for 4 s turns the board off without writing the battery
  save.
- **Battery:** on the AMOLED boards, a pill in the center of the header
  shows the AXP2101 fuel gauge percent in the picker, Settings, Help, and
  the pause menu. In a game it sits in the top strip between SEL and MENU.
  It refreshes every 10 s. USB drive mode shows the reading from when the
  mode started. The pill is green, amber at 45 % or less, and
  red at 20 % or less, in the theme's colors. It is hollow while charging.
  A hollow "USB" pill means VBUS is present and the percent is unknown. It
  is hidden when the header text needs the space. The firmware enables the
  gauge and sets a 3.1 V PMU power cutoff on every AMOLED board. On the 2.06
  it also sets the charger to 200 mA up to 4.2 V for the 400 mAh cell.
- **In game:** a full-width 3x2 grid of large touch buttons (B / Up / A over
  Left / Down / Right), SEL and MENU pills in the top strip, and tapping the
  game image sends START. Pressed buttons flash a high-contrast style.
  Chording (A/B + a direction) works through a chord synthesizer: the FT3168
  is self-capacitive and cannot report two touches, but with two fingers down
  it rapidly alternates single-point reports between the contacts, so each
  button is held for 100 ms after its last report and the alternation fuses
  into a chord. A lone button still releases instantly; opposing directions
  are mutually excluded (newest wins).
- **BOOT short press:** pause menu — Resume, Save state, Load state,
  Volume −/+ (persisted, 0 % is sound off), Fast forward (~2.5x, video
  draws every 6th frame, audio muted while active), Theme (ten palettes
  ported from little-cube-os, persisted, applied across picker/menu/game
  chrome), Exit to ROM list.
- **BOOT held 3 s:** flush pending battery save and return to the picker.
  A short press can never exit a game.

### USB drive mode

Hold BOOT for 3 s in the picker, or tap USB drive mode in Settings, to
expose the SD card to the host as a USB mass-storage device named "Cube Boy
SD" (`303a:1001`). Copy ROMs to `/roms`,
then eject the drive on the host. The eject restarts the board, and the
picker rescans the card. BOOT also restarts the board. Press it only after
the eject, because the host can still hold unwritten data for the card.
Writes run at about 200 KB/s on the AMOLED-2.06. The LCD-2 build has no
drive mode, because its console already runs on TinyUSB.

The serial console and flashing are unavailable while drive mode is active,
because TinyUSB takes the USB pads from USB Serial/JTAG. A host that runs
USBGuard needs a rule that allows the device.

### Audio

gnuboy's stereo S16 output runs at 32768 Hz — the only rate where the core's
integer cycles-per-sample divider (2^21/64) is exact — through a same-task
FIFO ring drained non-blocking into the ES8311/I2S DMA (~44 ms, auto-clear
silence on starvation). Underrun/overrun/push counters appear in the once-per-
second `[perf]` serial line. Audio failure is soft: if the codec is missing
the game runs silent and serial notes it. Volume persists in NVS
(`wamoledos/soundVol`), and 0 % is sound off. At boot, a `soundMute` key
set to true sets the volume to 0 %, and the key is deleted.

### Performance (device-measured, Pokémon Blue)

| Stage | fps | emu | scale | present | frame |
|---|---|---|---|---|---|
| Baseline (PSRAM 2x + blocking writePixels @40 MHz) | 28.5 | 7.8 ms | 3.2 ms | 23.1 ms | 34.3 ms |
| Fused internal scale + raw pre-swapped `writeBytes` | 50 | 7.8 ms | 1.2 ms | 10.5 ms | 19.4 ms |
| + pacing rebase + bounded frameskip | full speed (drawn+skip = 60/s) | — | — | — | — |
| + 80 MHz QSPI | **59.7, skip=0** | 7.5 ms | 1.2 ms | 5.9 ms | **14.7 ms** |

Notes: enabling real `IRAM_ATTR` on `gb_cpu_emulate` was measured (<1% emu
change on the S3's split caches) and reverted. The SH8601 panel has run at
80 MHz QSPI through extended play without artifacts; drop
`AMOLED_QSPI_HZ` in src/BoardConfig.h back to 40000000 if a panel misbehaves.

### Serial debug console (115200)

Digits or `+`/`-`/`x` select and start ROMs, `q` quits to the picker, `m`
toggles the pause menu, `S`/`L` save/load the state slot, `f` toggles fast
forward, `t` cycles the theme, `R` restarts the board, Ctrl-P (byte 0x10)
powers off an AMOLED board even on USB power, `i` lists state, and
w/a/s/d/j/k/g/h pulse
Up/Left/Down/Right/B/A/SELECT/START. `[perf]` prints once per second during
gameplay with frame timing, fps, skip/rebase counts, audio counters, and free
internal heap. On the AMOLED boards, `[bat]` prints every 10 s in all states
with the gauge percent (-1 when unknown), the battery voltage in mV, and the
charging and VBUS flags.

The console ignores input for 250 ms after a host opens the port. A Linux tty
echoes the board's queued output back until the opener sets raw mode, and
those echoed bytes would otherwise act as keys.

No ROMs are included or distributed by this project.

## Console scope

- **GB/GBC:** implemented with the vendored gnuboy core from Cube Boy /
  Cypher Boy. The core is GPLv2; its source and notices live in
  src/emulator/gnuboy/ (save states use the core's own serializer).
- **NES:** intended next port, using Cube Boy's vendored nofrendo core and
  the same ROM-picker seam. It is not yet exposed as playable in this build.
- **GBA:** researched and **scrapped** (2026-07-26). The viable GPLv2 core is
  libretro/vba-next (the 44vba S3 port of the same core is GPL-3.0 and only
  reached ~20 fps with frameskip on this chip class); projected ceiling on
  the S3's Xtensa interpreter is ~25-40 emulated fps — far from the locked
  59.7 fps the GB/GBC core delivers — and 16 MB titles (Pokémon
  Ruby/FireRed/Emerald) cannot fit the 8 MB PSRAM or any flash partition
  tier. Not worth degrading the experience; decision recorded so it is not
  re-litigated without new hardware.
- **GameCube:** out of scope for local emulation on an ESP32-S3.

## Proof labels

compile-ready means the Arduino image links against this target's current
toolchain. uploaded means a particular board accepted the image. device-
proven requires observing the picker, SD ROM enumeration, touch controls,
save creation, and gameplay on the AMOLED hardware.

Current state (2026-07-26): GB/GBC gameplay, audio, pause menu, save/load
states, fast forward, and the paged picker are device-proven on the target
board (Pokémon Blue and Kirby's Pinball Land, serial `[perf]` captures on
record). Touch-feel and menu visuals were confirmed by hand on the device.

AMOLED-2.06 state (2026-12-17): the picker, SD ROM enumeration, touch
controls, `.sav` creation, and GB and GBC gameplay with audio are
device-proven on the 2.06 at 40 MHz QSPI, with serial `[perf]` captures on
record.

Battery state (2026-12-17): the battery pill in the screen headers and the
game strip, the hollow pill while charging, and the `[bat]` log are
device-proven on the 2.06, with serial `[bat]` and `[perf]` captures on
record during play. The amber and red levels, the gauge reading after a
full AXP2101 power loss, and the AMOLED-1.8 board are not yet verified.
