#!/usr/bin/env bash
# Build + flash KidGames.   ./build.sh            compile
#                           ./build.sh upload     compile + flash the app
#                           ./build.sh phrases    regenerate build/phrases.bin (Parrot app clips + cards, macOS only)
#                           ./build.sh data       flash build/phrases.bin into the ffat partition (0x610000)
# The board def defaults to 4MB flash; the Captain has 16MB, so pick app3M_fat9M_16MB explicitly.
set -e
cd "$(dirname "$0")"
FQBN="m5stack:esp32:m5stack_chain_captain:PartitionScheme=app3M_fat9M_16MB,USBMode=hwcdc,CDCOnBoot=cdc"
find_port() {
  # Serial port: PORT=... overrides; otherwise /dev/ttyACM0 on Linux, /dev/cu.usbmodem* on macOS.
  if [ -z "$PORT" ]; then
    if [ "$(uname)" = "Darwin" ]; then PORT=$(ls /dev/cu.usbmodem* 2>/dev/null | head -1); else PORT=/dev/ttyACM0; fi
  fi
  [ -n "$PORT" ] && [ -e "$PORT" ] || { echo "Captain not found (plug it in, or set PORT=...)" >&2; exit 1; }
}
if [ "$1" = "phrases" ]; then python3 tools/phrases/make_phrases.py; exit 0; fi
if [ "$1" = "data" ]; then
  [ -f build/phrases.bin ] || { echo "build/phrases.bin missing: run ./build.sh phrases first" >&2; exit 1; }
  find_port
  ESPTOOL=$(ls -d ~/Library/Arduino15/packages/m5stack/tools/esptool_py/*/esptool ~/.arduino15/packages/m5stack/tools/esptool_py/*/esptool 2>/dev/null | tail -1)
  "$ESPTOOL" --chip esp32s3 --port "$PORT" --baud 921600 write-flash 0x610000 build/phrases.bin
  exit 0
fi
# Sky Flyer lives in its own repo, included as a git submodule
[ -f lib/sky-flyer/src/SkyFlyer.h ] || git submodule update --init lib/sky-flyer
~/.local/bin/arduino-cli compile -b "$FQBN" --build-property build.flash_size=16MB --library lib/sky-flyer --output-dir build KidGames
if [ "$1" = "upload" ]; then
  find_port
  ~/.local/bin/arduino-cli upload -b "$FQBN" -p "$PORT" --input-dir build KidGames
fi
exit 0
