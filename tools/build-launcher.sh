#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="${ROOT}/dist/launcher"
PROFILE="${1:-waveshare}"
ARDUINO_LIB_ROOT="${ARDUINO_LIB_ROOT:-${HOME}/Documents/Arduino/libraries}"
case "${PROFILE}" in
  waveshare)
    FQBN="esp32:esp32:esp32s3:FlashSize=16M,PSRAM=opi,USBMode=hwcdc,CDCOnBoot=cdc,PartitionScheme=custom"
    EXTRA_FLAGS=(--build-property "compiler.cpp.extra_flags=")
    ;;
  amoled206)
    FQBN="esp32:esp32:esp32s3:FlashSize=16M,PSRAM=opi,USBMode=hwcdc,CDCOnBoot=cdc,PartitionScheme=custom"
    EXTRA_FLAGS=(--build-property "compiler.cpp.extra_flags=-DCUBE_BOY_AMOLED206=1")
    ;;
  lcd2)
    FQBN="esp32:esp32:esp32s3:FlashSize=16M,PSRAM=opi,USBMode=default,CDCOnBoot=cdc,PartitionScheme=custom,FlashMode=qio"
    EXTRA_FLAGS=(--build-property "compiler.cpp.extra_flags=-DCUBE_BOY_LCD2=1")
    ;;
  *)
    echo "[launcher] unknown profile: ${PROFILE} (expected waveshare, amoled206, or lcd2)"
    exit 2
    ;;
esac

ARDUINO_CLI="${ARDUINO_CLI:-$(command -v arduino-cli || true)}"
if [[ -z "${ARDUINO_CLI}" && -x /opt/homebrew/bin/arduino-cli ]]; then
  ARDUINO_CLI="/opt/homebrew/bin/arduino-cli"
fi

if [[ -z "${ARDUINO_CLI}" ]]; then
  echo "[launcher] arduino-cli not found on PATH"
  exit 127
fi

rm -rf "${OUT}"
mkdir -p "${OUT}"

echo "[launcher] compiling Cube Boy profile=${PROFILE}"
"${ARDUINO_CLI}" compile \
  --fqbn "${FQBN}" \
  "${EXTRA_FLAGS[@]}" \
  --library "${ARDUINO_LIB_ROOT}/Adafruit_GFX_Library" \
  --library "${ARDUINO_LIB_ROOT}/Adafruit_BusIO" \
  --library "${ARDUINO_LIB_ROOT}/Adafruit_XCA9554" \
  --library "${ARDUINO_LIB_ROOT}/GFX_Library_for_Arduino" \
  --library "${ARDUINO_LIB_ROOT}/Arduino_DriveBus" \
  --library "${ARDUINO_LIB_ROOT}/XPowersLib" \
  --library "${ARDUINO_LIB_ROOT}/SensorLib" \
  --library "${ARDUINO_LIB_ROOT}/NimBLE-Arduino" \
  --library "${ROOT}/libraries/WaveshareAmoledSensors" \
  --output-dir "${OUT}" \
  "${ROOT}"

echo "[launcher] output: ${OUT}"

# Boot-crash guard: a self-recursive setup() compiles cleanly but panics at boot.
"${ROOT}/tools/check-setup-recursion.sh" "${OUT}/cube-boy.ino.elf"
