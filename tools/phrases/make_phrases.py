#!/usr/bin/env python3
"""Build build/phrases.bin for the Parrot app: spoken clips + text cards for every sentence in the
phrasebook (lib/phrasebook/phrasebook.json, github.com/gatoravi/phrasebook) in every language.

    python3 tools/phrases/make_phrases.py        # then: ./build.sh data   (flashes it to the ffat partition)

Audio comes from the macOS `say` voices, so the .bin is built locally and not committed. The best installed
version of each voice is used: "<name> (Premium)", then "<name> (Enhanced)", then the compact "<name>".
Per sentence and language: clip 0 = normal voice, clip 2 = the same voice speaking slowly (clip 1 unused).
Audio: 22.05 kHz mono, trimmed, normalised, encoded as AAC-LC (ADTS) by macOS afconvert; the bitrate is the
highest of 32/24/20/16 kbps that fits the ffat partition. The Captain decodes it with the Helix AAC decoder.
Cards: rendered by render_cards.swift (CoreText), 4-bit coverage (2 px per byte, high nibble first), stored
zlib-compressed (v3: u32 length, then the zlib stream);
fonts shrink until the native card fits 112 px and the English card 52 px, so long sentences fit the screen.

File layout (little-endian):
  header  16 B: "PRT1", u16 version=3, u16 count, u32 entries_offset=16, u32 total_size
  entry   48 B: u8 lang, u8 n_normal_clips, u16 sample_rate, u16 nat_w, u16 nat_h, u32 nat_off, u16 en_w,
                u16 en_h, u32 en_off, u32 clip_off[3], u32 clip_samples[3], u32 codecs
  codecs (v3): 2 bits per clip (clip i at bits 2i): 0 = IMA ADPCM, 1 = mu-law, 2 = AAC
  AAC clip: u32 byte length, then the ADTS stream
  ADPCM clip: i16 first_sample, u8 step_index(0), u8 0, then nibbles (low nibble = earlier sample)
  mu-law clip: one byte per sample
  (v2: codecs = 1 bit per clip, 1 = mu-law else ADPCM; v1: 16 kHz, all ADPCM)
Device language numbers (lang byte): 0 fr, 1 ja, 2 it, 3 hi, 4 zh, 5 es, 6 ru, 7 en. English cards have only
the sentence (the English card is a blank 1-px strip).
"""
import array
import hashlib
import json
import struct
import subprocess
import sys
import tempfile
import wave
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SRC = ROOT / "lib" / "phrasebook" / "phrasebook.json"
OUT = ROOT / "build" / "phrases.bin"
CACHE = ROOT / "build" / "phrases_cache"
SWIFT = Path(__file__).resolve().parent / "render_cards.swift"
FFAT_SIZE = 0x9E0000          # ffat partition in app3M_fat9M_16MB
RATE = 22050
SLOW_WPM = 110
CARD_W = 232
# device order (lang byte) and the macOS voice for each language
DEVICE_LANGS = ["fr", "ja", "it", "hi", "zh", "es", "ru", "en"]
VOICE = {"fr": "Thomas", "ja": "Kyoko", "it": "Alice", "hi": "Lekha", "zh": "Tingting", "es": "Paulina", "ru": "Milena",
         "en": "Samantha"}
NATIVE_FONT = {"fr": ("HelveticaNeue-Bold", 22), "it": ("HelveticaNeue-Bold", 22), "es": ("HelveticaNeue-Bold", 22),
               "ru": ("HelveticaNeue-Bold", 22), "ja": ("HiraginoSans-W6", 22), "zh": ("PingFangSC-Semibold", 24),
               "hi": ("KohinoorDevanagari-Semibold", 23), "en": ("HelveticaNeue-Bold", 24)}
PRON_FONT = ("HelveticaNeue-Medium", 15)
EN_FONT = ("HelveticaNeue-Medium", 17)
NAT_MAX_H, EN_MAX_H = 112, 52            # card heights that fit the 240 px screen with the header and footer
BITRATES = [32000, 24000, 20000, 18000, 16000]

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


def aac(samples, bitrate):
    """AAC-LC ADTS bytes for 22.05 kHz int16 samples (cached)."""
    key = hashlib.sha1(array.array("h", samples).tobytes() + str(bitrate).encode()).hexdigest()[:16]
    out = CACHE / f"{key}.aac"
    if not out.exists():
        with tempfile.TemporaryDirectory() as t:
            wav = Path(t) / "x.wav"
            with wave.open(str(wav), "wb") as w:
                w.setnchannels(1); w.setsampwidth(2); w.setframerate(RATE)
                w.writeframes(array.array("h", samples).tobytes())
            subprocess.run(["afconvert", "-f", "adts", "-d", f"aac@{RATE}", "-b", str(bitrate), "-c", "1",
                            str(wav), str(out)], check=True)
    return out.read_bytes()


def zcard(px):
    """Cards are mostly background, so they are stored zlib-compressed: u32 length, then the zlib stream."""
    z = zlib.compress(px, 9)
    return struct.pack("<I", len(z)) + z


def render_cards(items):
    """items: list of (index, lang, text, pron, en). Renders, shrinking fonts until each card fits."""
    scale = {i: 1.0 for i, *_ in items}
    todo = list(items)
    while todo:
        jobs = []
        for i, lang, text, pron, en in todo:
            nf, f = NATIVE_FONT[lang], scale[i]
            blocks = [{"text": text, "font": nf[0], "size": round(nf[1] * f, 1), "gap": 6}]
            if pron:
                blocks.append({"text": pron, "font": PRON_FONT[0], "size": round(PRON_FONT[1] * f, 1), "gap": 0})
            jobs.append({"out": str(CACHE / f"card{i}_nat.pgm"), "width": CARD_W, "blocks": blocks})
            jobs.append({"out": str(CACHE / f"card{i}_en.pgm"), "width": CARD_W, "blocks": [
                {"text": en, "font": EN_FONT[0], "size": round(EN_FONT[1] * min(1.0, f + 0.1), 1), "gap": 0}]})
        jf = CACHE / "jobs.json"
        jf.write_text(json.dumps(jobs, ensure_ascii=False))
        subprocess.run(["swift", str(SWIFT), str(jf)], check=True, stdout=subprocess.DEVNULL)
        again = []
        for item in todo:
            i = item[0]
            nh = read_pgm(CACHE / f"card{i}_nat.pgm")[1]
            eh = read_pgm(CACHE / f"card{i}_en.pgm")[1]
            if (nh > NAT_MAX_H or eh > EN_MAX_H) and scale[i] > 0.6:
                scale[i] -= 0.08
                again.append(item)
        todo = again
    return scale


def main():
    book = json.loads(SRC.read_text())
    items = []                                      # (index, lang, text, pron, en)
    for p in book["phrases"]:
        for lang in DEVICE_LANGS:
            if lang == "en":                        # English: the sentence itself, no guide or translation
                items.append((len(items), lang, p["en"], "", ""))
            else:
                items.append((len(items), lang, p[lang]["text"], p[lang]["pron"], p["en"]))
    CACHE.mkdir(parents=True, exist_ok=True)

    # 1. cards (shrunk to fit)
    scale = render_cards(items)
    print(f"cards: {len(items)}, {sum(1 for v in scale.values() if v < 1)} shrunk to fit")

    # 2. audio (speech once, AAC at the highest bitrate that fits)
    speech = []
    for i, lang, text, pron, en in items:
        v = best_voice(VOICE[lang])
        speech.append((speak(text, v, None), speak(text, v, SLOW_WPM), v))
        if i % 25 == 0:
            print(f"speech {i + 1}/{len(items)} ({lang}: {v})", flush=True)

    for bitrate in BITRATES:
        header_size, entry_size = 16, 48
        blob = bytearray()
        entries = []
        base = header_size + entry_size * len(items)

        def add(b):
            nonlocal blob
            while len(blob) % 4:
                blob.append(0)
            off = base + len(blob)
            blob += b
            return off

        total_samples = 0
        for (i, lang, text, pron, en), (normal, slow, v) in zip(items, speech):
            nw, nh, nat = read_pgm(CACHE / f"card{i}_nat.pgm")
            ew, eh, enpx = read_pgm(CACHE / f"card{i}_en.pgm")
            nat_off, en_off = add(zcard(nat)), add(zcard(enpx))
            offs, ns = [0, 0, 0], [0, 0, 0]
            for k, c in ((0, normal), (2, slow)):
                a = aac(c, bitrate)
                offs[k] = add(struct.pack("<I", len(a)) + a)
                ns[k] = len(c); total_samples += len(c)
            codecs = (2 << 0) | (2 << 4)
            entries.append(struct.pack("<BBHHHIHHI3I3II", DEVICE_LANGS.index(lang), 1, RATE, nw, nh, nat_off,
                                       ew, eh, en_off, *offs, *ns, codecs))
        total = base + len(blob)
        print(f"AAC {bitrate // 1000} kbps: {total / 1048576:.2f} MB ({100 * total / FFAT_SIZE:.0f}% of ffat)")
        if total <= FFAT_SIZE:
            break
    else:
        sys.exit("phrases.bin doesn't fit the ffat partition even at the lowest bitrate")
    out = struct.pack("<4sHHII", b"PRT1", 3, len(items), header_size, total) + b"".join(entries) + bytes(blob)
    assert len(out) == total
    OUT.write_bytes(out)
    voices = sorted({v for _, _, v in speech})
    print(f"wrote {OUT}: {len(items)} phrases, {total / 1048576:.2f} MB, {total_samples / RATE / 60:.1f} min of audio, "
          f"AAC {bitrate // 1000} kbps, voices: {', '.join(voices)}")


if __name__ == "__main__":
    main()
