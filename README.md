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
| Sky Flyer | Free flight over a cartoon New York or the real San Francisco Bay Area (pick a map with ◀ ▶). Tilt to bank and turn, tilt forward to climb and back to dive, hold OK to boost. Fly past the Golden Gate and Bay bridges, the SF skyline and Sutro Tower, or the Manhattan skyscrapers; fly through rings, dodge birds, and land on a runway (follow the yellow compass arrow). Speed and altitude dials, ▶ = mini-map. Its own repo: [gatoravi/sky-flyer](https://github.com/gatoravi/sky-flyer), included here as a git submodule |
| Echo | Record 3 s and play it back in 5 voices: Normal, Chipmunk, Monster, Giant, Backwards |
| Parrot | Talk to it and it answers with a random sentence in English, French, Spanish, Italian, Russian, Japanese, Chinese or Hindi (400 in all), showing the language and flag, the sentence in its own script, a pronunciation guide and the English meaning, at 80% volume. Hold OK to choose one language (or Random); ◀ says it again, ▶ says it slowly |
| Speaker | A Wi-Fi speaker: open the tile, and a Mac, a Linux box or an Android TV box plays its sound through the Captain (RTP L16 48 kHz mono, captain.local:46000). Senders and setup: [speaker/README.md](speaker/README.md). ◀ ▶ volume |
| TV Remote | Learns buttons from your TV's remote (hold a button 2 s, then press the real remote at it) and sends them: OK = Power, ◀/▶ = Volume |
| Sleep | Sleep now: screen, sound, IR and ports off; any front button wakes it |

**Controls:** hold ◀+▶ to leave a game; on the launcher, ◀+▶ means sleep. After 2 minutes idle on battery it
deep-sleeps; any front button wakes it. Sleep switches off the screen, sound chip, IR and ports. It never uses the power chip's software
shutdown: on USB that left the screen dark with the green LED on, and on battery the red button then
wouldn't start it again. The red power button isn't used: holding it puts the Captain
into download mode (black screen, green LED). Double-press it to turn off, single-press to turn on.

## Build

Use these exact versions; newer ones may not compile the same.

| Tool | Version |
|---|---|
| arduino-cli | 1.6.1, in `~/.local/bin` (official release tarball) |
| Board package | `m5stack:esp32@3.3.10` |
| Libraries | `M5Unified@0.3.1`, `M5GFX@0.3.1`, `DevLab_LibHelix@0.9.4` (AAC decoder for Parrot) |

Sky Flyer is a git submodule, so clone with `git clone --recursive`, or run
`git submodule update --init` in an existing clone (`build.sh` does this for you if it's missing).

One-time setup (Linux or macOS):

```
arduino-cli config init
arduino-cli config add board_manager.additional_urls https://static-cdn.m5stack.com/resource/arduino/package_m5stack_index.json
arduino-cli core update-index
arduino-cli core install m5stack:esp32@3.3.10
arduino-cli lib install M5Unified@0.3.1 M5GFX@0.3.1 DevLab_LibHelix@0.9.4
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

All sounds are synthesised in code (the Sky Flyer engine too, in the sky-flyer repo).

## Parrot phrases

The sentences come from the [phrasebook](https://github.com/gatoravi/phrasebook) repo (git submodule in
`lib/phrasebook`): 50 everyday sentences, each in 7 languages with a pronunciation guide and the English
meaning. To add or fix sentences, edit the phrasebook, push it, then `git pull` inside `lib/phrasebook`.
On a Mac:

```
./build.sh phrases   # speak every sentence with the macOS voices (Samantha, Thomas, Paulina, Alice, Milena, Kyoko,
                     # Tingting, Lekha; Premium/Enhanced versions are used if downloaded), render the text
                     # cards with CoreText (tools/phrases/render_cards.swift), pack build/phrases.bin
./build.sh data      # flash build/phrases.bin into the ffat partition at 0x610000
./build.sh upload    # the app itself
```

`build/phrases.bin` holds per sentence and language a normal clip and a slow clip as AAC (the bitrate is the
highest that fits the 10 MB partition; the Captain decodes it with the Helix AAC decoder from the
`DevLab_LibHelix` library, GPLv3/RPSL), plus 4-bit text cards shrunk to fit the screen. The format is
described at the top of `tools/phrases/make_phrases.py`. It is generated locally from Apple's voices and is not
committed. For nicer voices, download the Enhanced or Premium versions in System Settings > Accessibility >
Spoken Content > System voice > Manage Voices, then run `./build.sh phrases` and `./build.sh data` again.
Without the data flashed, the Parrot tile says "No phrase data yet".
