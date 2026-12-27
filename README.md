# Chain Captain Fun

Arduino firmware with games and toys for kids on the [M5Stack Chain Captain](https://docs.m5stack.com/en/chain/Chain_Captain)
(ESP32-S3, 16 MB flash, 8 MB PSRAM, 240×240 LCD, BMI270 IMU, ES8311 audio).

## Games

The launcher is a carousel styled after the factory UI. ◀/▶ choose, OK starts.

| Tile | What it does |
|---|---|
| Tilt Maze | Tilt to roll a ball through random mazes that grow each level |
| Star Catcher | Tilt to catch stars and dodge rocks; high score kept in NVS |
| Road Racer | Pseudo-3D road with analog tilt steering, traffic and stars; OK honks |
| Sky Flyer | Free flight over a cartoon New York: take off from the airport in Queens, tilt to bank and turn (the view rolls), tilt forward to climb and back to dive, hold OK to boost. Weave between 3D skyscrapers (One WTC, Empire State, Chrysler, 432 Park, Midtown and downtown towers), climb through the clouds, fly through rings, dodge birds, and land back on the runway (follow the yellow arrow on the compass) |
| Echo | Record 3 s and play it back in 5 voices: Normal, Chipmunk, Monster, Giant, Backwards |
| Parrot | Talk to it and it answers with a random phrase in French, Japanese, Italian, Hindi or Chinese, showing the language and flag, the phrase in its own script, a pronunciation guide and the English meaning. Hold OK to choose one language (or Random); ◀ says it again, ▶ says it slowly |
| TV Remote | Learns buttons from your TV's remote (hold a button 2 s, then press the real remote at it) and sends them: OK = Power, ◀/▶ = Volume |
| Sleep | Power off now. On battery it cuts power completely (red button turns it on); on USB it sleeps until a front button is pressed |

**Controls:** hold ◀+▶ to leave a game; on the launcher, ◀+▶ means sleep. After 2 minutes idle on battery it
deep-sleeps; any front button wakes it. After 10 minutes asleep it powers off completely (deep sleep
still drains the battery), and then a single press of the red button turns it on. If the power chip can't cut
power (on USB), it sleeps until a front button is pressed instead of getting stuck with a dark screen. The red power button isn't used: holding it puts the Captain
into download mode (black screen, green LED). Double-press it to turn off, single-press to turn on.

## Build

Use these exact versions; newer ones may not compile the same.

| Tool | Version |
|---|---|
| arduino-cli | 1.6.1, in `~/.local/bin` (official release tarball) |
| Board package | `m5stack:esp32@3.3.10` |
| Libraries | `M5Unified@0.3.1`, `M5GFX@0.3.1` |

One-time setup (Linux or macOS):

```
arduino-cli config init
arduino-cli config add board_manager.additional_urls https://static-cdn.m5stack.com/resource/arduino/package_m5stack_index.json
arduino-cli core update-index
arduino-cli core install m5stack:esp32@3.3.10
arduino-cli lib install M5Unified@0.3.1 M5GFX@0.3.1
```

Serial port access:
- **Linux:** add the udev rule `SUBSYSTEM=="tty", ATTRS{idVendor}=="303a", TAG+="uaccess", MODE="0660"` to
  `/etc/udev/rules.d/70-espressif.rules`, then unplug and replug. The Captain shows up as `/dev/ttyACM0`.
- **macOS:** nothing to install. It shows up as `/dev/cu.usbmodem…`.

```
./build.sh                       # compile (about 2 minutes)
./build.sh upload                # compile + flash; finds the port by itself
PORT=/dev/ttyACM1 ./build.sh upload   # or name the port
```

If flashing can't find the Captain, check that it isn't in download mode or deep sleep: press a front button
to wake it, or double-press red (off) then single-press (on).

`build.sh` selects the `app3M_fat9M_16MB` partition scheme and overrides `build.flash_size=16MB`, because the
board definition defaults to 4 MB with a 1.25 MB app partition, and the Captain has 16 MB.

## Sounds

The Sky Flyer engine is a real propeller recording (credits in `sounds/CREDITS.md`). To add or change a
recorded sound, put the file in `sounds/`, list it in `sounds/make_sounds.py`, and run
`python3 sounds/make_sounds.py` to regenerate `KidGames/sounds.h`. Other sounds are synthesised in code.

## Parrot phrases

The Parrot app's 100 phrases (20 per language) are in `phrases/phrases.json`: native text, a pronunciation
guide and the English meaning. On a Mac:

```
./build.sh phrases   # speak every phrase with the macOS voices (Thomas/Amélie, Kyoko, Alice, Lekha, Tingting),
                     # render the text cards with CoreText (tools/phrases/render_cards.swift), pack build/phrases.bin
./build.sh data      # flash build/phrases.bin (about 4 MB) into the ffat partition at 0x610000
./build.sh upload    # the app itself
```

`build/phrases.bin` holds per phrase a normal clip, a second voice where one exists, and a slow clip
(16 kHz IMA ADPCM), plus 4-bit text cards; the format is described at the top of
`tools/phrases/make_phrases.py`. It is generated locally from Apple's voices and is not committed. The macOS
novelty voices (Grandma, Rocko...) can't be saved to files on macOS 13. Without the data flashed, the Parrot tile says "No phrase data yet".
