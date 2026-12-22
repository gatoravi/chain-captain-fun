#!/usr/bin/env bash
# Build + flash KidGames. The board def defaults to 4MB flash; the Captain has 16MB, and the
# alphabet audio needs the 3MB app partition.
set -e
cd "$(dirname "$0")"
FQBN="m5stack:esp32:m5stack_chain_captain:PartitionScheme=app3M_fat9M_16MB"
~/.local/bin/arduino-cli compile -b "$FQBN" --build-property build.flash_size=16MB --output-dir build KidGames
[ "$1" = "upload" ] && ~/.local/bin/arduino-cli upload -b "$FQBN" -p /dev/ttyACM0 --input-dir build KidGames
exit 0
