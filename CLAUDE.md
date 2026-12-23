# KidGames (M5Stack Chain Captain)

- Build: `./build.sh`; build and flash: `./build.sh upload` (finds the port on Linux and macOS; `PORT=` overrides).
  Toolchain versions are pinned in README.md; don't upgrade them casually.
- **Commit every finished change** (it compiles, ideally flashed and tried) before moving to the next request.
  Stage only the files you changed; build/ and .venv/ are gitignored. Push only when asked.
- KidGames/alphabet_audio.h is generated but tracked: letters from tts/split_recording.py (recorded voice),
  praise clips from tts/gen_alphabet.py (Piper).
- The red button is unused on purpose (holding it enters download mode). Exit a game = hold ◀+▶.
