#!/usr/bin/env bash
# Build + flash KidGames.   ./build.sh            compile
#                           ./build.sh upload     compile + flash the app
#                           ./build.sh phrases    regenerate build/phrases.bin (Parrot app clips + cards, macOS only)
#                           ./build.sh data       flash build/phrases.bin into the ffat partition (0x610000)
# The board def defaults to 4MB flash; the Captain has 16MB, so pick app3M_fat9M_16MB explicitly.
set -e
cd "$(dirname "$0")"
FQBN="m5stack:esp32:m5stack_chain_captain:PartitionScheme=app3M_fat9M_16MB,USBMode=hwcdc,CDCOnBoot=cdc"
# Never flash the Xteink e-reader: in its normal mode it is an Espressif USB serial port (303a:1001) like
# the Captain. Ports whose USB serial number is listed here are skipped (or refused if named in PORT).
NEVER_FLASH="EC:D6:1B:C3:B9:04"
usb_serial() {  # $1 = /dev/cu.usbmodemXXXX -> USB serial number (macOS ioreg; empty elsewhere)
  [ "$(uname)" = "Darwin" ] || return 0
  /usr/bin/python3 -c 'import plistlib,subprocess,sys
p=sys.argv[1]
def walk(n,s=None):
    s=n.get("USB Serial Number",s)
    if n.get("IOCalloutDevice")==p: print(s or ""); sys.exit()
    for c in n.get("IORegistryEntryChildren",[]): walk(c,s)
for d in plistlib.loads(subprocess.run(["ioreg","-a","-r","-c","IOUSBHostDevice","-l"],capture_output=True).stdout): walk(d)' "$1"
}
find_port() {
  # Serial port: PORT=... overrides; otherwise /dev/ttyACM0 on Linux, the first /dev/cu.usbmodem* on macOS
  # that isn't on the NEVER_FLASH list.
  if [ -n "$PORT" ]; then
    case " $NEVER_FLASH " in *" $(usb_serial "$PORT") "*) echo "$PORT is the Xteink e-reader, not a Captain: refusing" >&2; exit 1 ;; esac
  elif [ "$(uname)" = "Darwin" ]; then
    for p in /dev/cu.usbmodem*; do
      [ -e "$p" ] || continue
      case " $NEVER_FLASH " in *" $(usb_serial "$p") "*) echo "skipping $p (Xteink e-reader)" >&2; continue ;; esac
      PORT=$p; break
    done
  else
    PORT=/dev/ttyACM0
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
