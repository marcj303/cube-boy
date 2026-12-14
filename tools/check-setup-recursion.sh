#!/usr/bin/env bash
# Fail the build if any firmware image contains a self-recursive setup().
#
# The arduino-cli sketch preprocessor can emit a setup() whose first instruction
# calls setup() itself when setup()/loop() are defined in a .ino. The resulting
# firmware recurses until the loop task stack is destroyed and panics with a
# double exception at boot, before any application output. It compiles cleanly,
# so only the disassembly catches it.
#
# Fix when this fires: move setup()/loop() out of the .ino into a .cpp.
#
# Usage: check-setup-recursion.sh <file.elf> [more.elf ...]
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

find_tool() {
  local name="$1"
  local found
  # arduino-cli data directory: ~/Library/Arduino15 on macOS, ~/.arduino15 on Linux.
  found="$(find "${HOME}/Library/Arduino15/packages/esp32/tools" \
    "${HOME}/.arduino15/packages/esp32/tools" -name "${name}" -type f 2>/dev/null | head -1)"
  if [[ -z "${found}" ]]; then
    found="$(command -v "${name}" || true)"
  fi
  printf '%s' "${found}"
}

NM="$(find_tool xtensa-esp32s3-elf-nm)"
OBJDUMP="$(find_tool xtensa-esp32s3-elf-objdump)"

if [[ -z "${NM}" || -z "${OBJDUMP}" ]]; then
  echo "[check] xtensa toolchain not found; cannot verify setup() - SKIPPING"
  exit 0
fi

if [[ "$#" -eq 0 ]]; then
  echo "[check] usage: $(basename "$0") <file.elf> [more.elf ...]"
  exit 2
fi

failed=0
checked=0

for elf in "$@"; do
  if [[ ! -f "${elf}" ]]; then
    echo "[check] missing elf: ${elf}"
    failed=1
    continue
  fi

  name="${elf#"${ROOT}/"}"
  addr="$("${NM}" "${elf}" 2>/dev/null | grep ' _Z5setupv$' | awk '{print $1}' | head -1)"

  if [[ -z "${addr}" ]]; then
    echo "[check] ${name}: no setup() symbol; skipped"
    continue
  fi

  checked=$((checked + 1))
  body="$("${OBJDUMP}" -d --start-address="0x${addr}" --stop-address="$((0x${addr} + 16))" \
    "${elf}" 2>/dev/null)"

  # A call to setup()'s own address inside setup() is the recursion signature.
  if printf '%s' "${body}" | grep -qiE "call[0-9x]*[[:space:]]+0*${addr}\b"; then
    echo "[check] ${name}: FAIL - setup() calls itself (0x${addr})"
    printf '%s\n' "${body}" | grep -E '^[0-9a-f]+:' | head -4 | sed 's/^/          /'
    failed=1
  else
    echo "[check] ${name}: ok"
  fi
done

if [[ "${failed}" -ne 0 ]]; then
  echo "[check] FAILED - firmware would crash-loop at boot."
  echo "[check] Move setup()/loop() out of the .ino into a .cpp file."
  exit 1
fi

echo "[check] ${checked} image(s) verified: no recursive setup()"
