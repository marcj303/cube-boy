#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PORT="${1:-}"
PROFILE="${2:-waveshare}"
case "${PROFILE}" in
  waveshare)
    FQBN="esp32:esp32:esp32s3:FlashSize=16M,PSRAM=opi,USBMode=hwcdc,CDCOnBoot=cdc,PartitionScheme=custom"
    ;;
  lcd2)
    FQBN="esp32:esp32:esp32s3:FlashSize=16M,PSRAM=opi,USBMode=default,CDCOnBoot=cdc,PartitionScheme=custom,FlashMode=qio"
    ;;
  *) echo "[flash] unknown profile: ${PROFILE} (expected waveshare or lcd2)"; exit 2 ;;
esac

ARDUINO_CLI="${ARDUINO_CLI:-$(command -v arduino-cli || true)}"
if [[ -z "${ARDUINO_CLI}" && -x /opt/homebrew/bin/arduino-cli ]]; then
  ARDUINO_CLI="/opt/homebrew/bin/arduino-cli"
fi

if [[ -z "${ARDUINO_CLI}" ]]; then
  echo "[flash] arduino-cli not found on PATH"
  exit 127
fi

# USB Serial/JTAG enumerates as /dev/cu.usbmodem* on macOS, /dev/ttyACM* on Linux.
# On Linux, only an Espressif device (USB VID 303a) is a candidate.
# Several candidates print nothing, so the caller must name the port.
detect_port() {
  if [[ "$(uname -s)" != Linux ]]; then
    ls /dev/cu.usbmodem* 2>/dev/null | head -n 1 || true
    return 0
  fi
  local tty
  local ports=()
  for tty in /sys/class/tty/ttyACM*; do
    if [[ "$(cat "${tty}/device/../idVendor" 2>/dev/null)" == "303a" ]]; then
      ports+=("/dev/${tty##*/}")
    fi
  done
  if (( ${#ports[@]} > 1 )); then
    echo "[flash] several Espressif ports: ${ports[*]}; pass one as the first argument" >&2
  elif (( ${#ports[@]} == 1 )); then
    echo "${ports[0]}"
  fi
  return 0
}

if [[ -z "${PORT}" ]]; then
  PORT="$(detect_port)"
fi

if [[ -z "${PORT}" ]]; then
  echo "[flash] connect the Waveshare ESP32-S3, then run: arduino-cli board list"
  exit 1
fi

if [[ ! -f "${ROOT}/dist/launcher/cube-boy.ino.bin" || "${PROFILE}" == "lcd2" ]]; then
  echo "[flash] launcher build missing; compiling first"
  "${ROOT}/tools/build-launcher.sh" "${PROFILE}"
fi

echo "[flash] touching ${PORT} at 1200 baud"
# BSD stty takes -f, GNU stty takes -F.
stty -f "${PORT}" 1200 2>/dev/null || stty -F "${PORT}" 1200 || true
sleep 2

# Detect again only if the touch re-enumerated the device under a new name.
if [[ ! -e "${PORT}" ]]; then
  NEW_PORT="$(detect_port)"
  if [[ -n "${NEW_PORT}" ]]; then
    PORT="${NEW_PORT}"
  fi
fi

echo "[flash] uploading on ${PORT}"
"${ARDUINO_CLI}" upload \
  --fqbn "${FQBN}" \
  --input-dir "${ROOT}/dist/launcher" \
  -p "${PORT}" \
  "${ROOT}"

echo "[flash] done"
