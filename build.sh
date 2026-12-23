#!/usr/bin/env bash
# Build + flash KidGames. The board def defaults to 4MB flash; the Captain has 16MB, and the
# alphabet audio needs the 3MB app partition.
set -e
cd "$(dirname "$0")"
FQBN="m5stack:esp32:m5stack_chain_captain:PartitionScheme=app3M_fat9M_16MB"
~/.local/bin/arduino-cli compile -b "$FQBN" --build-property build.flash_size=16MB --output-dir build KidGames
if [ "$1" = "upload" ]; then
  # Serial port: PORT=... overrides; otherwise /dev/ttyACM0 on Linux, /dev/cu.usbmodem* on macOS.
  if [ -z "$PORT" ]; then
    if [ "$(uname)" = "Darwin" ]; then PORT=$(ls /dev/cu.usbmodem* 2>/dev/null | head -1); else PORT=/dev/ttyACM0; fi
  fi
  [ -n "$PORT" ] && [ -e "$PORT" ] || { echo "Captain not found (plug it in, or set PORT=...)" >&2; exit 1; }
  ~/.local/bin/arduino-cli upload -b "$FQBN" -p "$PORT" --input-dir build KidGames
fi
exit 0
