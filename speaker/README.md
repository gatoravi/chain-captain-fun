# Chain Captain as a Wi-Fi speaker

Play a computer's or TV box's sound on the M5Stack Chain Captain. Open the **Speaker** tile on the Captain,
start a sender on the other device, and whatever it plays comes out of the Captain.

| From | Sender | Status |
|---|---|---|
| Mac | `mac/` **Chain Captain.app** (menu-bar app) or `mac/chain-captain-mac` (Terminal) | Tested (macOS 13, Intel) |
| Linux | `linux/chain-captain-linux` (PipeWire's RTP sender, or `--ffmpeg`) | Written, not yet tested |
| Android TV (onn 4K box) | `android/` **Captain Speaker** app | Tested on the onn (Android TV 14): Tidy TV plays on the Captain; Spotify and The Roku Channel block capture |

## How it works

- **The stream:** RTP with L16 audio (16-bit big-endian PCM), 48 kHz, mono, unicast UDP to the Captain's port
  **46000**. The Captain answers to **captain.local** (mDNS) while the Speaker tile is open. Any sender that
  produces that stream works, e.g. `ffmpeg ... -ac 1 -ar 48000 -c:a pcm_s16be -f rtp rtp://captain.local:46000`.
- **The Captain side** (KidGames, Speaker tile):
  - **Wi-Fi:** joins the Wi-Fi network saved in its NVS storage, so no password is in the source (see Wi-Fi setup
    below). Wi-Fi power saving is off while the tile is open: with it on, packets arrived up to ~200 ms late
    and the sound was choppy.
  - **Buffering:** a ~300 ms jitter buffer, with 2 × 50 ms buffers queued at the speaker so screen redraws can't
    starve it.
  - **Lost packets:** filled in with the previous packet's audio, faded (by RTP sequence number), so a lost
    packet is a soft blip, not a pause.
  - **Sample rate:** the speaker runs at 48 kHz while the tile is open (M5Unified's default is 44.1 kHz with
    resampling).
  - **Several senders:** it stays with the one that is playing until it has been quiet for 1 s, so several
    senders can stay on.
  - **On screen:** `buf` (buffered ms), `lost` (packets concealed) and `gaps` (times the buffer ran dry).
    ◀ ▶ = volume, hold ◀+▶ = back.
- **Delay:** about 0.3–0.5 s. Fine for music, not for lip-sync.
- **Packets:** the senders use 1292-byte packets (640 samples, ~75 per second). Fewer, bigger packets lose less
  on Wi-Fi than tiny ones.

## Wi-Fi setup (once per Captain)

The Captain remembers the last network it joined. To set or change it, open the Speaker tile, plug the
Captain into a computer with USB, and run:

```sh
python3 speaker/set_wifi.py            # suggests this computer's network, asks for the password (not shown, not saved)
```

It sends the network over USB; the Captain joins and saves it in its own storage. If the tile shows
"No Wi-Fi", it is waiting for this. The Captain needs a 2.4 GHz network.

## Mac

1. **BlackHole** (a virtual audio device that apps can play into):
   [download](https://existential.audio/blackhole/) or `brew install blackhole-2ch`, then log out and in (or
   reboot).
2. **ffmpeg:** `speaker/mac/build-ffmpeg.sh` builds a small one (~2 MB: AVFoundation capture, PCM, RTP only)
   into `speaker/mac/bin/`. Homebrew has no prebuilt ffmpeg for older macOS. On newer macOS
   `brew install ffmpeg` works too.
3. **The app:** `speaker/mac/app/build.sh` builds **Chain Captain.app** into `~/Applications`. Click **Start**:
   it makes BlackHole the sound output, sends it, and puts your output back on **Stop**, quit or error. Allow
   Microphone access when asked (it records BlackHole, not a mic). `open -a "Chain Captain" --args -host <ip>`
   overrides captain.local.
4. **Or the Terminal sender:** `speaker/mac/chain-captain-mac`, then pick "BlackHole 2ch" (or a Multi-Output
   Device containing it) as the output. Ctrl+C stops.

The volume keys don't change BlackHole's level; use ◀ ▶ on the Captain.

## Linux

```sh
speaker/linux/chain-captain-linux           # adds a "Chain Captain" output via PipeWire's RTP sink while it runs
speaker/linux/chain-captain-linux --ffmpeg  # or: capture the default output's monitor with ffmpeg (PulseAudio too)
```

- **PipeWire mode** needs `libpipewire-module-rtp-sink` (PipeWire 0.3.60+) and `pw-cli`/`pactl`. It makes
  "Chain Captain" the default output and puts the old one back on Ctrl+C.
- **ffmpeg mode** keeps playing locally too.
- **Address:** both resolve captain.local with `getent` or `avahi-resolve`; `CAPTAIN_HOST=<ip>` overrides.

## Android TV (onn 4K Streaming Device, any Android 10+)

```sh
cd speaker/android
./build.sh                                   # SDK command-line tools only: aapt2, javac, d8, zipalign, apksigner
ANDROID_SERIAL=<ip>:5555 ./build.sh install  # adb install + grant RECORD_AUDIO + pre-approve capture (PROJECT_MEDIA)
```

Open **Captain Speaker** from the TV's apps and press **Start** (the address field can stay `captain.local`).
It captures what other apps play (Android's AudioPlaybackCapture) and sends the same RTP stream.

- **Finding the Captain:** Android TV 14 can't resolve `.local` names through DNS, so for a `.local` address the
  app looks up the `_rtp._udp` service the Captain announces (Android's NSD). An IP address works too.
- **Checking it:** `adb logcat -s CaptainSpeaker` shows every 5 s where it sends, the packet count and the
  peak level. "peak level 0 (silence)" means the playing app blocks capture.

- **What works:** apps that allow capture: tested with Tidy TV; SmartTube and most ExoPlayer-based players
  should too.
- **What doesn't:** Spotify (tested: peak level 0), The Roku Channel, Netflix and the official YouTube app block
  capture (DRM or their own opt-out), so they send silence. A Roku box itself runs Roku OS, so the app can't
  run there.
- **TV sound:** it also keeps playing on the TV itself.
- **Bluetooth won't work instead:** the Captain's ESP32-S3 has only Bluetooth Low Energy, not the Classic
  Bluetooth (A2DP) that phones and TVs use for speakers. For the same reason the Captain can't be a phone's
  speakerphone (HFP) for calls.

## Files

| Path | What |
|---|---|
| `../KidGames/KidGames.ino` (Speaker section) | The Captain side: Wi-Fi, mDNS, RTP receiver, jitter buffer, Wi-Fi setup over USB |
| `set_wifi.py` | Saves a Wi-Fi network on the Captain over USB |
| `mac/app/` | Chain Captain.app (SwiftUI, Core Audio) and its build script |
| `mac/chain-captain-mac`, `mac/build-ffmpeg.sh` | Terminal sender and the small ffmpeg build |
| `linux/chain-captain-linux` | Linux sender (PipeWire or ffmpeg) |
| `android/` | Captain Speaker for Android TV (Java, no Gradle) |
