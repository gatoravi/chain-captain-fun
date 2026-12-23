"""Turn one recording of "Find the letter, A, B, ... Z" (pauses between) into the Captain's alphabet clips.

    python3 split_recording.py ~/Downloads/letters.m4a

Needs only macOS (afconvert) or ffmpeg, plus the Python standard library. It splits the recording at the
pauses (expects exactly 27 pieces), trims and evens out each piece, converts to 16 kHz unsigned 8-bit,
and rewrites ../KidGames/alphabet_audio.h:
  learn_A..Z   = your letter ("A")
  find_A..Z    = "Find the letter" + your letter
  ok_*, bad_0, intro = kept from the current header (the Piper voice)
"""
import array, math, pathlib, re, shutil, subprocess, sys, tempfile, wave

RATE = 16000
HERE = pathlib.Path(__file__).resolve().parent
HEADER = HERE.parent / "KidGames" / "alphabet_audio.h"
KEEP = ["ok_0", "ok_1", "ok_2", "bad_0", "intro"]


def load(path):
    """Any audio file -> list of float samples, 16 kHz mono."""
    tmp = pathlib.Path(tempfile.mkdtemp()) / "in.wav"
    if shutil.which("afconvert"):
        subprocess.run(["afconvert", "-f", "WAVE", "-d", f"LEI16@{RATE}", "-c", "1", str(path), str(tmp)], check=True)
    else:
        subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-i", str(path), "-ar", str(RATE), "-ac", "1", str(tmp)], check=True)
    with wave.open(str(tmp)) as w:
        a = array.array("h", w.readframes(w.getnframes()))
    return [s / 32768.0 for s in a]


def segments(x, min_gap=0.45, min_len=0.12):
    """Find the spoken pieces: 20 ms frames louder than a threshold set from the recording's own levels."""
    fr = RATE // 50
    rms = [math.sqrt(sum(v * v for v in x[i:i + fr]) / fr) for i in range(0, len(x) - fr, fr)]
    s = sorted(rms)
    noise, loud = s[len(s) // 10], s[int(len(s) * 0.98)]
    thr = noise + (loud - noise) * 0.12
    on = [r > thr for r in rms]
    segs, start, quiet = [], None, 0
    for i, v in enumerate(on + [False] * int(min_gap * 50 + 1)):
        if v:
            if start is None:
                start = i
            quiet = 0
        elif start is not None:
            quiet += 1
            if quiet > min_gap * 50:
                end = i - quiet + 1
                if (end - start) / 50 >= min_len:
                    segs.append((start, end))
                start, quiet = None, 0
    pad = int(0.06 * RATE)  # keep soft starts/ends of consonants
    return [(max(0, a * fr - pad), min(len(x), b * fr + pad)) for a, b in segs]


def clean(x):
    """Fade the edges, normalise to about 90% of full scale."""
    x = list(x)
    f = min(len(x) // 4, int(0.015 * RATE))
    for i in range(f):
        x[i] *= i / f
        x[-1 - i] *= i / f
    peak = max(1e-6, max(abs(v) for v in x))
    return [v * 0.9 / peak for v in x]


def u8(x):
    return bytes(max(0, min(255, int(round(128 + v * 127)))) for v in x)


def kept_arrays():
    """Copy the clips we keep (praise etc.) verbatim from the current header."""
    text = HEADER.read_text()
    out = {}
    for k in KEEP:
        m = re.search(r"static const uint8_t snd_%s\[\d+\] = \{[^}]*\};\n" % k, text)
        if not m:
            sys.exit(f"couldn't find snd_{k} in {HEADER}")
        out[k] = m.group(0)
    return out


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    x = load(sys.argv[1])
    segs = segments(x)
    print(f"found {len(segs)} pieces:", ", ".join(f"{a / RATE:.1f}s" for a, _ in segs))
    if len(segs) != 27:
        sys.exit("expected 27 (\"Find the letter\" + A-Z). Re-record with clearer pauses, or check the list above.")
    pieces = [clean(x[a:b]) for a, b in segs]
    find, letters = pieces[0], pieces[1:]
    gap = [0.0] * int(0.15 * RATE)
    keep = kept_arrays()
    total = 0
    with open(HEADER, "w") as h:
        h.write("// Letters and \"Find the letter\": recorded voice, split by tts/split_recording.py.\n"
                "// ok_*, bad_0, intro: Piper (en_US-amy-medium) via tts/gen_alphabet.py. 16 kHz unsigned 8-bit mono.\n"
                "#pragma once\n#include <stdint.h>\n#include <stddef.h>\n")
        for i, p in enumerate(letters):
            L = chr(65 + i)
            for key, data in ((f"learn_{L}", u8(p)), (f"find_{L}", u8(find + gap + p))):
                total += len(data)
                h.write(f"static const uint8_t snd_{key}[{len(data)}] = {{{','.join(map(str, data))}}};\n")
        for k in KEEP:
            h.write(keep[k])
        h.write("#define SND(k) snd_##k, sizeof(snd_##k)\n")
        for name in ("learn", "find"):
            h.write("static const uint8_t* const snd_%s[26] = {%s};\n" % (name, ",".join(f"snd_{name}_{chr(65 + i)}" for i in range(26))))
            h.write("static const size_t snd_%s_len[26] = {%s};\n" % (name, ",".join(f"sizeof(snd_{name}_{chr(65 + i)})" for i in range(26))))
    print(f"wrote {HEADER.name}: {total / 1024:.0f} KB of letter audio")


if __name__ == "__main__":
    main()
