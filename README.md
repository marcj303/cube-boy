# RPG Cube

RPG Cube is a pocket-sized touchscreen **game launcher** for the Waveshare
ESP32-S3-Touch-AMOLED-1.8. Flash the launcher once, copy the game binaries to a
microSD card, then tap the campaign you want to play.

It reuses the Cypher Cube launcher engine, but the catalog is all games: a set
of tiny text-driven RPG campaigns built on a shared story engine
(`libraries/WaveshareAmoledPorts/StoryGameLite`).

## How It Works

- Touchscreen launcher with SD-card game installs.
- One-tap game switching without reflashing from your computer each time.
- USB serial fallback shell for status, listing, install, erase, and boot.
- BOOT button shortcuts: short press backs out, long press forces the launcher.
- Each game shares onboard hardware support for battery, clock, motion, display,
  touch, and audio.

## Included Games

All 14 campaigns run on the same `StoryGameLite` engine — stats, chapters, lore,
inventory unlocks, and branching outcomes, driven entirely by touch:

| Game | Premise |
| --- | --- |
| **Cryptid Ranger** | Patrol a strange park, log sightings, manage gear, keep visitors calm. |
| **Cyber Ranger** | Guard a small mesh outpost from probes, outages, and bad field intel. |
| **Cyberdeck RPG** | Run careful ops from a pocket deck, balancing heat, access, reputation. |
| **Dungeon Courier** | Deliver sealed parcels through trap rooms, guild halls, monster tolls. |
| **Guildmaster** | Assign jobs, keep supplies moving, and make your tiny guild matter. |
| **Haunted Radio** | Tune ghost traffic, triage strange messages, survive the night shift. |
| **Monster Ranch** | Guide odd little beasts across ranch land without losing feed or trust. |
| **Pocket Detective** | Work tiny cases with clues, witnesses, stakeouts, careful notes. |
| **Pocket Kingdom** | Balance workers, food, trade, and morale in a palm-sized kingdom. |
| **Signal Rat** | Crawl signal tunnels, avoid bad nodes, recover packets for hire. |
| **Star Trader** | Haul cargo, read prices, dodge risk, keep the little ship flying. |
| **Star Trail** | Drive a cosmic ranch convoy through weather, markets, odd signals. |
| **Tiny Wasteland** | Scavenge, shelter, and keep a small crew alive across harsh ground. |
| **Wasteland Guild** | Run a dusty guild brokering jobs between towns, crews, caravans. |

## Build & Flash

Requires `arduino-cli` with the `esp32:esp32` core installed.

```bash
# 1. Compile the launcher firmware
./tools/build-launcher.sh

# 2. Flash it to a connected board (auto-detects the port)
./tools/flash-launcher.sh

# 3. Compile every game into dist/apps/ and generate apps.json
./tools/build-apps.sh

# 4. Stage the SD-card layout under dist/sd-card/
./tools/package-sd.sh
```

Then copy the contents of `dist/sd-card/` (the `rpg-cube/` folder) to the root of
a FAT32 microSD card. The launcher reads `rpg-cube/apps/apps.json` and installs
each selected game into the `app1` partition.

## Hardware

- Board: Waveshare ESP32-S3-Touch-AMOLED-1.8
- Flash: 16MB, OPI PSRAM, custom partition scheme (`partitions.csv`)
- Serial fallback: 115200 baud

## Repo Layout

- `rpg-cube.ino` + `src/` — the launcher firmware.
- `libraries/` — bundled Waveshare AMOLED ports, including the `StoryGameLite`
  game engine every campaign is built on.
- `apps/gameos-*` — the 14 game sketches.
- `tools/` — build, flash, and SD-packaging scripts.
- `partitions.csv` — the flash partition table.
