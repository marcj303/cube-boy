#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DIST="${ROOT}/dist/apps"
BUILD_ROOT="${ROOT}/build/apps"
SOURCE_ROOT="${BUILD_ROOT}/sources"
OUT_ROOT="${BUILD_ROOT}/out"
CATALOG_TSV="${BUILD_ROOT}/catalog.tsv"
ARDUINO_LIB_ROOT="${ARDUINO_LIB_ROOT:-${HOME}/Documents/Arduino/libraries}"

FQBN="esp32:esp32:esp32s3:FlashSize=16M,PSRAM=opi,USBMode=hwcdc,CDCOnBoot=cdc,PartitionScheme=custom"
VERSION="0.1.0"

RETURN_LIB="${ROOT}/libraries/WaveshareAmoledReturn"
APPKIT_LIB="${ROOT}/libraries/WaveshareAmoledAppKit"
PORTS_LIB="${ROOT}/libraries/WaveshareAmoledPorts"
CYPHERBOX_LIB="${ROOT}/libraries/WaveshareCypherboxPort"
SENSORS_LIB="${ROOT}/libraries/WaveshareAmoledSensors"

ARDUINO_CLI="${ARDUINO_CLI:-$(command -v arduino-cli || true)}"
if [[ -z "${ARDUINO_CLI}" && -x /opt/homebrew/bin/arduino-cli ]]; then
  ARDUINO_CLI="/opt/homebrew/bin/arduino-cli"
fi

if [[ -z "${ARDUINO_CLI}" ]]; then
  echo "[apps] arduino-cli not found on PATH"
  exit 127
fi

rm -rf "${DIST}" "${BUILD_ROOT}"
mkdir -p "${DIST}" "${SOURCE_ROOT}" "${OUT_ROOT}"
: > "${CATALOG_TSV}"

LIB_FLAGS=(
  --library "${RETURN_LIB}"
  --library "${APPKIT_LIB}"
  --library "${PORTS_LIB}"
  --library "${CYPHERBOX_LIB}"
  --library "${SENSORS_LIB}"
)

add_lib() {
  local name="$1"
  if [[ -d "${ARDUINO_LIB_ROOT}/${name}" ]]; then
    LIB_FLAGS+=(--library "${ARDUINO_LIB_ROOT}/${name}")
  fi
}

add_lib "Adafruit_GFX_Library"
add_lib "Adafruit_BusIO"
add_lib "Adafruit_XCA9554"
add_lib "GFX_Library_for_Arduino"
add_lib "Arduino_DriveBus"
add_lib "ArduinoJson"
add_lib "XPowersLib"
add_lib "SensorLib"
add_lib "TinyGPSPlus"
add_lib "M5GFX"
add_lib "M5Unified"
add_lib "M5Cardputer"
add_lib "FastLED"
add_lib "IRremote"
add_lib "Adafruit_SSD1306"
add_lib "Adafruit_PN532"
add_lib "ESP8266_and_ESP32_OLED_driver_for_SSD1306_displays"
add_lib "NimBLE-Arduino"
add_lib "QRCode"

json_record() {
  local name="$1"
  local slug="$2"
  local binary="$3"
  local status="$4"
  local installable="$5"
  local notes="$6"
  printf "%s\t%s\t%s\t%s\t%s\t%s\t%s\n" \
    "${name}" "${slug}" "${binary}" "${VERSION}" "${status}" "${installable}" "${notes}" >> "${CATALOG_TSV}"
}

prepare_source() {
  local src="$1"
  local slug="$2"
  local base
  base="$(basename "${src}")"
  local prepared="${SOURCE_ROOT}/${base}"
  rm -rf "${prepared}"
  mkdir -p "${prepared}"
  rsync -a \
    --exclude ".git" \
    --exclude ".pio" \
    --exclude "build" \
    --exclude "dist" \
    --exclude ".DS_Store" \
    "${src}/" "${prepared}/"
  cp -f "${ROOT}/partitions.csv" "${prepared}/partitions.csv"
  echo "${prepared}"
}

patch_prepared_source() {
  # No source patching needed: every catalog entry is a local Game OS
  # sketch that builds cleanly against the bundled libraries.
  :
}

copy_app_bin() {
  local build_dir="$1"
  local dest="$2"
  local found

  found="$(find "${build_dir}" -maxdepth 1 -type f -name "*.ino.bin" | head -n 1 || true)"
  if [[ -z "${found}" ]]; then
    found="$(find "${build_dir}" -maxdepth 1 -type f -name "*.bin" \
      ! -name "*.merged.bin" ! -name "*.bootloader.bin" ! -name "*.partitions.bin" | head -n 1 || true)"
  fi
  if [[ -z "${found}" ]]; then
    echo "[apps] no sketch app .bin found in ${build_dir}"
    return 1
  fi
  cp -f "${found}" "${DIST}/${dest}"
  echo "[apps] packaged ${dest}"
}

build_sketch() {
  local name="$1"
  local slug="$2"
  local src="$3"
  local binary="$4"
  local status="$5"
  local installable="$6"
  local notes="$7"
  local extra_flags="${8:-}"
  local required="${9:-1}"
  local prepared out rc

  if [[ ! -d "${src}" ]]; then
    echo "[apps] missing source for ${slug}: ${src}"
    json_record "${name}" "${slug}" "${binary}" "build_failed" "false" "Source not found: ${src}"
    if [[ "${required}" == "1" ]]; then FAILED_REQUIRED=1; fi
    return 0
  fi

  prepared="$(prepare_source "${src}" "${slug}")"
  patch_prepared_source "${slug}" "${prepared}"
  out="${OUT_ROOT}/${slug}"
  rm -rf "${out}"
  mkdir -p "${out}"

  echo "[apps] building ${slug}"
  set +e
  if [[ -n "${extra_flags}" ]]; then
    "${ARDUINO_CLI}" compile \
      --fqbn "${FQBN}" \
      "${LIB_FLAGS[@]}" \
      --build-property "build.extra_flags=${extra_flags}" \
      --output-dir "${out}" \
      "${prepared}"
    rc=$?
  else
    "${ARDUINO_CLI}" compile \
      --fqbn "${FQBN}" \
      "${LIB_FLAGS[@]}" \
      --output-dir "${out}" \
      "${prepared}"
    rc=$?
  fi
  set -e

  if [[ "${rc}" -ne 0 ]]; then
    echo "[apps] build failed: ${slug}"
    json_record "${name}" "${slug}" "${binary}" "build_failed" "false" "Build failed; see terminal output."
    if [[ "${required}" == "1" ]]; then FAILED_REQUIRED=1; fi
    return 0
  fi

  if ! copy_app_bin "${out}" "${binary}"; then
    json_record "${name}" "${slug}" "${binary}" "build_failed" "false" "Compiled but no sketch app binary was produced."
    if [[ "${required}" == "1" ]]; then FAILED_REQUIRED=1; fi
    return 0
  fi

  json_record "${name}" "${slug}" "${binary}" "${status}" "${installable}" "${notes}"
}

FAILED_REQUIRED=0

build_local() {
  build_sketch "$1" "$2" "${ROOT}/apps/$2" "$3" "$4" "$5" "$6" "" "${7:-1}"
}

# Catalog order = launcher menu order. All entries are Game OS RPG campaigns
# built on the shared StoryGameLite engine (libraries/WaveshareAmoledPorts).

build_local "Cryptid Ranger" "gameos-cryptid-park-ranger" "gameos-cryptid-park-ranger.bin" "ready" "true" \
  "Patrol a strange park, log sightings, manage gear, and keep visitors calm."
build_local "Cyber Ranger" "gameos-cyber-ranger" "gameos-cyber-ranger.bin" "ready" "true" \
  "Guard a small mesh outpost from probes, outages, and bad field intel."
build_local "Cyberdeck RPG" "gameos-cyberdeck-hacker-rpg" "gameos-cyberdeck-hacker-rpg.bin" "ready" "true" \
  "Run careful ops from a pocket deck, balancing heat, access, and reputation."
build_local "Dungeon Courier" "gameos-dungeon-courier" "gameos-dungeon-courier.bin" "ready" "true" \
  "Deliver sealed parcels through trap rooms, guild halls, and monster tolls."
build_local "Guildmaster" "gameos-guildmaster-pocket" "gameos-guildmaster-pocket.bin" "ready" "true" \
  "Assign jobs, keep supplies moving, and make your tiny guild matter."
build_local "Haunted Radio" "gameos-haunted-radio-operator" "gameos-haunted-radio-operator.bin" "ready" "true" \
  "Tune ghost traffic, triage strange messages, and survive the night shift."
build_local "Monster Ranch" "gameos-monster-ranch-trail" "gameos-monster-ranch-trail.bin" "ready" "true" \
  "Guide odd little beasts across ranch land without losing feed or trust."
build_local "Pocket Detective" "gameos-pocket-detective-agency" "gameos-pocket-detective-agency.bin" "ready" "true" \
  "Work tiny cases with clues, witnesses, stakeouts, and careful notes."
build_local "Pocket Kingdom" "gameos-pocket-kingdom-manager" "gameos-pocket-kingdom-manager.bin" "ready" "true" \
  "Balance workers, food, trade, and morale in a palm-sized kingdom."
build_local "Signal Rat" "gameos-signal-rat-cyberdeck-rpg" "gameos-signal-rat-cyberdeck-rpg.bin" "ready" "true" \
  "Crawl signal tunnels, avoid bad nodes, and recover packets for hire."
build_local "Star Trader" "gameos-star-trader-pocket-frontier" "gameos-star-trader-pocket-frontier.bin" "ready" "true" \
  "Haul cargo, read prices, dodge risk, and keep the little ship flying."
build_local "Star Trail" "gameos-star-trail-rancher" "gameos-star-trail-rancher.bin" "ready" "true" \
  "Drive a cosmic ranch convoy through weather, markets, and odd signals."
build_local "Tiny Wasteland" "gameos-tiny-wasteland" "gameos-tiny-wasteland.bin" "ready" "true" \
  "Scavenge, shelter, and keep a small crew alive across harsh ground."
build_local "Wasteland Guild" "gameos-wasteland-guildmaster" "gameos-wasteland-guildmaster.bin" "ready" "true" \
  "Run a dusty guild that brokers jobs between towns, crews, and caravans."

python3 - "${CATALOG_TSV}" "${DIST}/apps.json" <<'PY'
import csv
import json
import sys
from pathlib import Path

tsv = Path(sys.argv[1])
out = Path(sys.argv[2])
apps = []
with tsv.open(newline="", encoding="utf-8") as handle:
    for row in csv.reader(handle, delimiter="\t"):
        if not row:
            continue
        name, slug, binary, version, status, installable, notes = row
        apps.append({
            "name": name,
            "slug": slug,
            "binary": binary,
            "version": version,
            "status": status,
            "installable": installable == "true" and status != "build_failed",
            "notes": notes,
        })

manifest = {
    "schema": 1,
    "target": "waveshare-esp32-s3-touch-amoled-1.8",
    "launcher_slot": "app1",
    "generated_by": "tools/build-apps.sh",
    "apps": apps,
}
out.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
PY

echo "[apps] manifest: ${DIST}/apps.json"

if [[ "${FAILED_REQUIRED}" -ne 0 ]]; then
  echo "[apps] one or more required catalog apps failed"
  exit 1
fi
