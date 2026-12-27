#!/usr/bin/env python3
"""Build build/phrases.bin for the Parrot app: spoken clips + text cards for every phrase in phrases/phrases.json.

    python3 tools/phrases/make_phrases.py        # then: ./build.sh data   (flashes it to the ffat partition)

Audio comes from the macOS `say` voices, so the .bin is built locally and not committed.
Per phrase: clip 0 = normal voice, clip 1 = a second voice where the language has one (French: Amelie),
clip 2 = slow normal voice. (The macOS novelty voices -- Grandma, Rocko... -- can't be saved to files on macOS 13;
the Captain makes "funny" chipmunk/giant versions itself by changing playback speed.)
Audio: 22.05 kHz mono, trimmed, normalised. Normal clips (0, 1) are G.711 mu-law (8 bits/sample, clean);
the slow clip (2) is IMA ADPCM (4 bits/sample) to save space. The best installed version of each voice is
used: "<name> (Premium)", then "<name> (Enhanced)", then the compact "<name>".
Cards: rendered by render_cards.swift (CoreText), stored as 4-bit coverage (2 px per byte, high nibble first).

File layout (little-endian):
  header  16 B: "PRT1", u16 version=2, u16 count, u32 entries_offset=16, u32 total_size
  entry   48 B: u8 lang, u8 n_normal_clips, u16 sample_rate, u16 nat_w, u16 nat_h, u32 nat_off, u16 en_w,
                u16 en_h, u32 en_off, u32 clip_off[3], u32 clip_samples[3], u32 codec_bits (bit i = clip i is mu-law)
  ADPCM clip: i16 first_sample, u8 step_index(0), u8 0, then nibbles (low nibble = earlier sample)
  mu-law clip: one byte per sample
  (version 1 = 16 kHz, all clips ADPCM, sample_rate and codec_bits zero)
"""
import array
import audioop
import hashlib
import json
import random
import struct
import subprocess
import sys
import tempfile
import wave
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SRC = ROOT / "phrases" / "phrases.json"
OUT = ROOT / "build" / "phrases.bin"
CACHE = ROOT / "build" / "phrases_cache"
SWIFT = Path(__file__).resolve().parent / "render_cards.swift"
FFAT_SIZE = 0x9E0000          # ffat partition in app3M_fat9M_16MB
RATE = 22050
SLOW_WPM = 110
CARD_W = 232
NATIVE_FONT = {"fr": ("HelveticaNeue-Bold", 25), "it": ("HelveticaNeue-Bold", 25), "ja": ("HiraginoSans-W6", 26),
               "zh": ("PingFangSC-Semibold", 28), "hi": ("KohinoorDevanagari-Semibold", 27)}
PRON_FONT = ("HelveticaNeue-Medium", 16)
EN_FONT = ("HelveticaNeue-Medium", 18)

STEP = [7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97,
        107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
        876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428,
        4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350,
        22385, 24623, 27086, 29794, 32767]
IDX = [-1, -1, -1, -1, 2, 4, 6, 8]


def adpcm(samples):
    pred, idx, out, nib = samples[0], 0, bytearray(struct.pack("<hBB", samples[0], 0, 0)), None
    for s in samples:
        step, diff, code = STEP[idx], s - pred, 0
        if diff < 0:
            code, diff = 8, -diff
        delta = step >> 3
        if diff >= step: code |= 4; diff -= step; delta += step
        step >>= 1
        if diff >= step: code |= 2; diff -= step; delta += step
        step >>= 1
        if diff >= step: code |= 1; delta += step
        pred = max(-32768, min(32767, pred - delta if code & 8 else pred + delta))
        idx = max(0, min(88, idx + IDX[code & 7]))
        if nib is None:
            nib = code
        else:
            out.append(nib | (code << 4)); nib = None
    if nib is not None:
        out.append(nib)
    return bytes(out)


_VOICES = None


def best_voice(name):
    """Prefer the Premium, then Enhanced download of a voice; fall back to the compact one."""
    global _VOICES
    if _VOICES is None:
        out = subprocess.run(["say", "-v", "?"], capture_output=True, text=True).stdout
        _VOICES = {line.split("  ")[0].strip() for line in out.splitlines()}
    for v in (f"{name} (Premium)", f"{name} (Enhanced)", name):
        if v in _VOICES:
            return v
    return name


def speak(text, voice, wpm):
    """Return 16 kHz int16 samples for `text` in `voice` (cached by content)."""
    key = hashlib.sha1(f"{voice}|{wpm}|{RATE}|{text}".encode()).hexdigest()[:16]
    wav = CACHE / f"{key}.wav"
    if not wav.exists():
        with tempfile.TemporaryDirectory() as t:
            aiff = Path(t) / "x.aiff"
            cmd = ["say", "-v", voice, "-o", str(aiff)] + (["-r", str(wpm)] if wpm else []) + [text]
            subprocess.run(cmd, check=True)
            subprocess.run(["afconvert", "-f", "WAVE", "-d", f"LEI16@{RATE}", "-c", "1", str(aiff), str(wav)], check=True)
    with wave.open(str(wav)) as w:
        a = array.array("h", w.readframes(w.getnframes()))
    # trim quiet ends (keep 40 ms), normalise to ~80% full scale
    loud = [i for i, v in enumerate(a) if abs(v) > 300]
    if loud:
        pad = RATE // 25
        a = a[max(0, loud[0] - pad):min(len(a), loud[-1] + pad)]
    if not a:
        sys.exit(f"voice {voice!r} produced no audio (macOS novelty voices can't be saved to files)")
    peak = max(1, max(abs(v) for v in a))
    return [int(v * 26000 / peak) for v in a]


def read_pgm(path):
    data = path.read_bytes()
    parts = data.split(b"\n", 3)
    w, h = map(int, parts[1].split())
    px = parts[3][:w * h]
    packed = bytearray()
    for y in range(h):
        row = px[y * w:(y + 1) * w]
        for x in range(0, w, 2):
            hi = row[x] >> 4
            lo = (row[x + 1] >> 4) if x + 1 < w else 0
            packed.append((hi << 4) | lo)
    return w, h, bytes(packed)


def main():
    cfg = json.loads(SRC.read_text())
    langs = {l["code"]: (i, l) for i, l in enumerate(cfg["languages"])}
    phrases = cfg["phrases"]
    CACHE.mkdir(parents=True, exist_ok=True)

    # 1. cards
    jobs = []
    for i, p in enumerate(phrases):
        nf = NATIVE_FONT[p["lang"]]
        jobs.append({"out": str(CACHE / f"card{i}_nat.pgm"), "width": CARD_W, "blocks": [
            {"text": p["text"], "font": nf[0], "size": nf[1], "gap": 8},
            {"text": p["pron"], "font": PRON_FONT[0], "size": PRON_FONT[1], "gap": 0}]})
        jobs.append({"out": str(CACHE / f"card{i}_en.pgm"), "width": CARD_W, "blocks": [
            {"text": p["en"], "font": EN_FONT[0], "size": EN_FONT[1], "gap": 0}]})
    jf = CACHE / "jobs.json"
    jf.write_text(json.dumps(jobs, ensure_ascii=False))
    subprocess.run(["swift", str(SWIFT), str(jf)], check=True)

    # 2. audio + pack
    header_size, entry_size = 16, 48
    blob = bytearray()
    entries = []
    base = header_size + entry_size * len(phrases)
    rng = random.Random(42)

    def add(b):
        nonlocal blob
        while len(blob) % 4:
            blob.append(0)
        off = base + len(blob)
        blob += b
        return off

    total_samples = 0
    for i, p in enumerate(phrases):
        li, lang = langs[p["lang"]]
        nw, nh, nat = read_pgm(CACHE / f"card{i}_nat.pgm")
        ew, eh, en = read_pgm(CACHE / f"card{i}_en.pgm")
        nat_off, en_off = add(nat), add(en)
        voices = [best_voice(lang["voice"])] + ([best_voice(rng.choice(lang["alt"]))] if lang.get("alt") else [])
        clips = [speak(p["text"], v, None) for v in voices]
        while len(clips) < 2:
            clips.append(None)
        clips.append(speak(p["text"], voices[0], SLOW_WPM))
        offs, ns, codec = [], [], 0
        for k, c in enumerate(clips):
            if c is None:
                offs.append(0); ns.append(0)
                continue
            if k < 2:                                      # normal clips: mu-law
                offs.append(add(audioop.lin2ulaw(array.array("h", c).tobytes(), 2))); codec |= 1 << k
            else:                                          # slow clip: ADPCM
                offs.append(add(adpcm(c)))
            ns.append(len(c)); total_samples += len(c)
        entries.append(struct.pack("<BBHHHIHHI3I3II", li, len(voices), RATE, nw, nh, nat_off, ew, eh, en_off,
                                   *offs, *ns, codec))
        print(f"{i + 1:3}/{len(phrases)} {p['lang']} {p['en'][:40]:40} voices={','.join(v.split(' ')[0] for v in voices)}",
              flush=True)

    total = base + len(blob)
    out = struct.pack("<4sHHII", b"PRT1", 2, len(phrases), header_size, total) + b"".join(entries) + bytes(blob)
    assert len(out) == total
    if total > FFAT_SIZE:
        sys.exit(f"phrases.bin is {total} bytes, over the {FFAT_SIZE}-byte ffat partition")
    OUT.write_bytes(out)
    print(f"wrote {OUT} : {total / 1048576:.2f} MB ({100 * total / FFAT_SIZE:.0f}% of ffat), "
          f"{total_samples / RATE / 60:.1f} min of audio")


if __name__ == "__main__":
    main()
