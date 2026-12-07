#!/usr/bin/env python3
"""Builds Drum Buddy's drum kit from the DRSKit (DrumGizmo team, CC BY 4.0, SFZ port by kinwie).

Every hit of the DRSKit was recorded with 13 microphones (close mics, overheads, room). This mixes each hit
down to stereo the way an engineer would mix a real kit, keeps every velocity layer and up to four
round-robin takes of each, trims the silent tails and writes

    <out>/kit.json                       which hits make up each drum, by velocity
    <out>/<piece>/<layer>-<take>.flac    stereo, 44.1 kHz, 16-bit

Usage: make_kit.py <DRSKit folder (the one with Data and Samples)> <out folder>
"""
import json, os, re, sys
import numpy as np
import soundfile as sf

# Drum Buddy's pieces -> DRSKit instrument (region file), and how long its tail may ring (seconds)
PIECES = {
    "kick":       ("Kdrum_with_contact", 1.2),
    "snare":      ("Snare", 1.2),
    "snare_rim":  ("Snare_rim", 1.2),      # rim shot, also used for side stick
    "tom1":       ("Tom1", 2.0),
    "tom2":       ("Tom2", 2.2),
    "tom3":       ("Tom3", 2.4),
    "hh_closed":  ("Hihat_closed", 0.6),
    "hh_closed_edge": ("Hihat_closed_shank", 0.6),
    "hh_semi":    ("Hihat_semi_open", 1.2),
    "hh_open":    ("Hihat_open", 2.5),
    "hh_pedal":   ("Hihat_foot", 0.6),
    "ride":       ("Ride_tip", 3.5),
    "ride_edge":  ("Ride_shank", 3.5),
    "ride_bell":  ("Ride_tip_bell", 3.5),
    "crash":      ("Crash_left_shank", 4.5),
    "crash2":     ("Crash_right_shank", 4.5),
}

# The mix: level in dB and pan (-1 left .. +1 right, from the drummer's seat) for each microphone.
MICS = {
    "Kdrum_back":   (-1.0, 0.0),
    "Kdrum_front":  (-4.0, 0.0),
    "Snare_top":    (-2.0, 0.0),
    "Snare_bottom": (-13.0, 0.0),
    "Tom1":         (-5.0, -0.15),
    "Tom2":         (-5.0, 0.25),
    "Tom3":         (-5.0, 0.45),
    "Hihat":        (-10.0, -0.45),
    "Ride":         (-10.0, 0.45),
    "OHL":          (0.0, -0.8),
    "OHR":          (0.0, 0.8),
    "AmbL":         (-16.0, -1.0),
    "AmbR":         (-16.0, 1.0),
}
MAX_TAKES = 4          # round-robin takes kept per velocity layer
SR = 44100


def read_macros(data_dir):
    defs = {}
    with open(os.path.join(data_dir, "macro.txt"), encoding="utf-8", errors="replace") as f:
        for m in re.finditer(r"#define\s+\$(\w+)\s+(\S+)", f.read()):
            defs[m.group(1)] = m.group(2)
    return defs


def read_layers(data_dir, instr, defs):
    """[(lovel, hivel, [sample numbers...]), ...] from the instrument's region file."""
    layers = {}
    with open(os.path.join(data_dir, "region", instr + ".txt"), encoding="utf-8", errors="replace") as f:
        for line in f:
            if "<region>" not in line:
                continue
            lo = re.search(r"lovel=\$(\w+)", line)
            hi = re.search(r"hivel=\$(\w+)", line)
            smp = re.search(r"sample=\$instr/(\d+)-", line)
            if not (lo and hi and smp):
                continue
            key = (int(defs[lo.group(1)]), int(defs[hi.group(1)]))
            layers.setdefault(key, []).append(int(smp.group(1)))
    return sorted((lo, hi, nums) for (lo, hi), nums in layers.items())


def pan_gains(pan):
    a = (pan + 1.0) * np.pi / 4.0          # constant power
    return np.cos(a), np.sin(a)


def mix_hit(samples_dir, instr, num):
    chans = []
    for mic, (db, pan) in MICS.items():
        p = os.path.join(samples_dir, instr, f"{num}-{instr}-{mic}.flac")
        if not os.path.exists(p):
            continue
        x, sr = sf.read(p, dtype="float32", always_2d=False)
        if sr != SR:
            raise SystemExit(f"{p}: {sr} Hz, expected {SR}")
        if x.ndim > 1:
            x = x.mean(axis=1)
        chans.append((x * (10 ** (db / 20.0)), pan))
    if not chans:
        return None
    n = max(len(x) for x, _ in chans)
    out = np.zeros((n, 2), dtype=np.float32)
    for x, pan in chans:
        gl, gr = pan_gains(pan)
        out[: len(x), 0] += x * gl
        out[: len(x), 1] += x * gr
    return out


def trim(x, max_seconds):
    """Cut the silent tail (below -72 dBFS), at most max_seconds, with a short fade at the end."""
    level = np.abs(x).max(axis=1)
    above = np.nonzero(level > 10 ** (-72 / 20.0))[0]
    end = (above[-1] + 1) if len(above) else min(len(x), SR // 10)
    end = min(end, int(max_seconds * SR))
    x = x[:end].copy()
    fade = min(len(x), int(0.03 * SR))
    if fade > 0:
        x[-fade:] *= np.linspace(1.0, 0.0, fade, dtype=np.float32)[:, None]
    return x


def main():
    kit_dir, out_dir = sys.argv[1], sys.argv[2]
    data_dir, samples_dir = os.path.join(kit_dir, "Data"), os.path.join(kit_dir, "Samples")
    defs = read_macros(data_dir)
    os.makedirs(out_dir, exist_ok=True)

    hits = {}   # piece -> [(lo, hi, [arrays])]
    peak = 0.0
    for piece, (instr, max_s) in PIECES.items():
        layers = []
        for lo, hi, nums in read_layers(data_dir, instr, defs):
            takes = []
            for num in nums[:MAX_TAKES]:
                x = mix_hit(samples_dir, instr, num)
                if x is not None:
                    takes.append(trim(x, max_s))
            if takes:
                layers.append((lo, hi, takes))
                peak = max(peak, max(float(np.abs(t).max()) for t in takes))
        if not layers:
            raise SystemExit(f"No samples for {piece} ({instr})")
        hits[piece] = layers
        print(f"{piece:15s} {instr:20s} {len(layers)} layers, {sum(len(l[2]) for l in layers)} hits")

    scale = (10 ** (-1.0 / 20.0)) / peak    # the loudest hit of the kit peaks at -1 dBFS
    kit = {
        "name": "DRS Kit",
        "credit": "DRSKit by the DrumGizmo team (Lars Muldjord, Bent Bisballe Nyeng) with Jes Eiler of DRSDrums, "
                  "SFZ port by kinwie. CC BY 4.0. Mixed to stereo for Drum Buddy.",
        "sampleRate": SR,
        "pieces": {},
    }
    total = 0
    for piece, layers in hits.items():
        os.makedirs(os.path.join(out_dir, piece), exist_ok=True)
        entry = []
        for li, (lo, hi, takes) in enumerate(layers):
            files = []
            for ti, x in enumerate(takes):
                name = f"{piece}/{li + 1:02d}-{ti + 1}.flac"
                sf.write(os.path.join(out_dir, name), np.clip(x * scale, -1.0, 1.0), SR, subtype="PCM_16")
                total += os.path.getsize(os.path.join(out_dir, name))
                files.append(name)
            entry.append({"lo": lo, "hi": hi, "files": files})
        kit["pieces"][piece] = entry
    with open(os.path.join(out_dir, "kit.json"), "w") as f:
        json.dump(kit, f, indent=1)
    print(f"Kit written: {total / 1e6:.1f} MB")


if __name__ == "__main__":
    main()
