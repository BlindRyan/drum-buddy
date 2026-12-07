#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Makes Drum Buddy's band instruments from free sample libraries.

    make_instruments.py <sources folder> <out folder>

<sources folder> holds:
    karoryfer.black-and-blue-basses (Karoryfer Lecolds, CC0), unzipped from its release:
        https://github.com/sfzinstruments/karoryfer.black-and-blue-basses/releases/download/v1.002/Black_And_Blue_Basses_1002.zip
    karoryfer.meatbass     (Karoryfer Lecolds, CC0, plucked)  https://github.com/sfzinstruments/karoryfer.meatbass
    SalamanderGrandPiano   (Alexander Holm, CC BY 3.0)        https://github.com/sfzinstruments/SalamanderGrandPiano
    VSCO-2-CE              (Versilian Studios, CC0)           https://github.com/sgossner/VSCO-2-CE
    karoryfer.weresax      (Karoryfer Lecolds, CC0)           https://github.com/sfzinstruments/karoryfer.weresax

Each instrument is written to <out>/<name>/ as FLAC files and inst.json:
    {name, credit, sampleRate, release, zones:[{lo, hi, root, lovel, hivel, files:[...]}]}
Every note's real pitch is measured, so the root keys are right even where a library names its notes an octave
off (bass libraries often do).
"""

import json
import math
import os
import re
import sys
from collections import defaultdict

import numpy as np
import soundfile as sf

NOTE_PC = {"c": 0, "d": 2, "e": 4, "f": 5, "g": 7, "a": 9, "b": 11}


def note_number(name):
    """'C#3', 'db2', 'A#0' -> (pitch class, octave as written)"""
    m = re.fullmatch(r"([a-gA-G])([#b]?)(-?\d)", name)
    if not m:
        return None
    pc = NOTE_PC[m.group(1).lower()] + {"#": 1, "b": -1, "": 0}[m.group(2)]
    return pc, int(m.group(3))


# ─── SFZ ─────────────────────────────────────────────────────────────────────
def parse_sfz(path, base=None):
    """Regions of an SFZ file with their inherited opcodes (global, master, group, region; #define; default_path)."""
    text = open(path, encoding="utf-8", errors="replace").read()
    text = re.sub(r"//.*", "", text)
    defines = dict(re.findall(r"#define\s+(\$\w+)\s+(\S+)", text))
    text = re.sub(r"#define\s+\$\w+\s+\S+", "", text)
    for k, v in sorted(defines.items(), key=lambda kv: -len(kv[0])):
        text = text.replace(k, v)
    tokens = re.split(r"(<\w+>)", text)
    levels = {"control": {}, "global": {}, "master": {}, "group": {}}
    regions, current = [], None

    def opcodes(s):
        # values may hold spaces (sample paths): an opcode runs until the next "name="
        out = {}
        parts = re.split(r"\s(?=[A-Za-z_][A-Za-z0-9_]*=)", " " + s.strip())
        for p in parts:
            p = p.strip()
            if "=" in p:
                k, v = p.split("=", 1)
                out[k.strip()] = v.strip()
        return out

    for tok in tokens:
        m = re.fullmatch(r"<(\w+)>", tok)
        if m:
            current = m.group(1)
            if current == "region":
                regions.append({})
            elif current in levels:
                levels[current] = {}
                if current == "global":
                    levels["master"] = {}
                    levels["group"] = {}
                elif current == "master":
                    levels["group"] = {}
            continue
        if current is None:
            continue
        ops = opcodes(tok)
        if current == "region":
            regions[-1].update(ops)
        elif current in levels:
            levels[current].update(ops)
        if current == "region":
            merged = {}
            for lv in ("global", "master", "group"):
                merged.update(levels[lv])
            merged.update(regions[-1])
            regions[-1] = merged
            regions[-1]["_default_path"] = levels["control"].get("default_path", "")
    base = base or os.path.dirname(path)
    out = []
    for r in regions:
        if "sample" not in r or r.get("trigger", "attack") != "attack":
            continue
        sample = (r["_default_path"] + r["sample"]).replace("\\", "/")
        key = r.get("key")
        lo = int(r.get("lokey", key if key is not None else 0))
        hi = int(r.get("hikey", key if key is not None else 127))
        root = int(r.get("pitch_keycenter", key if key is not None else lo))
        out.append({
            "file": os.path.normpath(os.path.join(base, sample)).replace("\\", "/"),
            "lo": lo, "hi": hi, "root": root,
            "lovel": int(r.get("lovel", 1)), "hivel": int(r.get("hivel", 127)),
        })
    return out


# ─── Libraries named by file ─────────────────────────────────────────────────
def regions_from_names(folder, pattern):
    """VSCO style: <...>_<note>_v<layer>_<rr>.wav. Velocity layers are spread over 1..127; key ranges are filled in
    between sampled notes later."""
    rx = re.compile(pattern)
    by_layer = defaultdict(list)
    for f in sorted(os.listdir(folder)):
        m = rx.fullmatch(f)
        if not m:
            continue
        nn = note_number(m.group("note"))
        if nn is None:
            continue
        pc, octv = nn
        written = (octv + 1) * 12 + pc
        by_layer[int(m.group("v"))].append((written, os.path.join(folder, f)))
    layers = sorted(by_layer)
    out = []
    for i, v in enumerate(layers):
        lovel = 1 + (127 * i) // len(layers)
        hivel = (127 * (i + 1)) // len(layers)
        for written, f in by_layer[v]:
            out.append({"file": f, "lo": written, "hi": written, "root": written, "lovel": lovel, "hivel": hivel})
    return out


# ─── Pitch ───────────────────────────────────────────────────────────────────
def measured_midi(x, sr):
    """The pitch of a note (YIN-like difference function on the steady part), as a MIDI number, or None"""
    if x.ndim > 1:
        x = x.mean(axis=1)
    start = int(0.15 * sr)
    n = int(0.25 * sr)
    seg = x[start:start + n]
    if len(seg) < n or np.max(np.abs(seg)) < 1e-4:
        seg = x[:n]
    if len(seg) < 2048:
        return None
    seg = seg - seg.mean()
    max_lag = int(sr / 25.0)          # down to 25 Hz (a bass's low notes)
    min_lag = int(sr / 1500.0)
    w = len(seg) - max_lag
    if w < 1024:
        return None
    d = np.array([np.sum((seg[:w] - seg[lag:lag + w]) ** 2) for lag in range(min_lag, max_lag)])
    cmnd = d * np.arange(1, len(d) + 1) / np.maximum(np.cumsum(d), 1e-12)
    below = np.where(cmnd < 0.15)[0]
    if len(below) == 0:
        i = int(np.argmin(cmnd))
    else:
        i = int(below[0])
        while i + 1 < len(cmnd) and cmnd[i + 1] < cmnd[i]:
            i += 1
    if 0 < i < len(d) - 1:   # parabolic interpolation
        a, b, c = d[i - 1], d[i], d[i + 1]
        den = a - 2 * b + c
        frac = 0.5 * (a - c) / den if den != 0 else 0.0
    else:
        frac = 0.0
    lag = min_lag + i + frac
    f0 = sr / lag
    return 69 + 12 * math.log2(f0 / 440.0)


def octave_shift(regions, cache):
    """How many octaves the library's names are off from the real pitch (the most common answer over its notes)"""
    votes = defaultdict(int)
    seen = set()
    for r in regions:
        if r["root"] in seen:
            continue
        seen.add(r["root"])
        x, sr = cache(r["file"])
        m = measured_midi(x, sr)
        if m is None:
            continue
        diff = m - r["root"]
        k = round(diff / 12.0)
        if abs(diff - 12 * k) < 1.0:     # within a semitone of a whole number of octaves
            votes[k] += 1
    if not votes:
        return 0, 0
    k = max(votes, key=votes.get)
    return k, votes[k]


# ─── Building an instrument ─────────────────────────────────────────────────
VSCO_NOTE = r"(?:.*_)?(?P<note>[A-G]#?\d)_v(?P<v>\d+)(?:_(?:rr|RR)?\d+)?(?:_[Ss]um)?\.wav"

# Percussion: each sound on a note of its own (not pitched): (note, file name prefix)
PERCUSSION = [
    (60, "Tamb1-Hit_"), (61, "Tamb1-Shake_"), (62, "Conga-HitN_"), (63, "Conga-Tap1_"), (64, "Quinto-HitN_"),
    (65, "Tumba-HitN_"), (66, "Cowbell1_Hit_"), (67, "Claves1_Hit_"), (68, "Triangle3-Hit_"), (69, "Guiro-Hit_"),
]


def regions_percussion(folder):
    out = []
    files = sorted(os.listdir(folder))
    for note, prefix in PERCUSSION:
        layers = sorted({int(m.group(1)) for f in files if f.startswith(prefix) for m in [re.search(r"_v(\d+)", f)] if m})
        if len(layers) > 3:   # three loudness layers at most: softest, middle, loudest
            layers = [layers[0], layers[len(layers) // 2], layers[-1]]
        for i, v in enumerate(layers):
            lovel = 1 + (127 * i) // len(layers)
            hivel = (127 * (i + 1)) // len(layers)
            for f in files:
                if f.startswith(prefix) and re.search(rf"_v{v}(?:_|\.)", f):
                    out.append({"file": os.path.join(folder, f), "lo": note, "hi": note, "root": note, "lovel": lovel, "hivel": hivel})
    return out


def build(name, credit, regions, out_dir, *, layers, takes, max_seconds, mono, release, keyrange=None, gain_db=0.0, pitched=True):
    if not regions:
        raise SystemExit(f"{name}: no samples found")
    cache_d = {}

    def cache(f):
        if f not in cache_d:
            x, sr = sf.read(f, dtype="float32", always_2d=True)
            cache_d[f] = (x, sr)
        return cache_d[f]

    shift, votes = octave_shift(regions, cache) if pitched else (0, 0)
    print(f"{name}: {len(regions)} samples, names are {shift:+d} octave(s) from the real pitch ({votes} notes agree)")
    for r in regions:
        r["lo"] += 12 * shift
        r["hi"] += 12 * shift
        r["root"] += 12 * shift

    # Velocity layers: keep `layers` of them, spread evenly over what the library has
    vel_ranges = sorted({(r["lovel"], r["hivel"]) for r in regions})
    if not pitched:
        keep = vel_ranges   # each sound has its own layers already
    elif len(vel_ranges) > layers:
        keep_idx = [round(i * (len(vel_ranges) - 1) / (layers - 1)) for i in range(layers)] if layers > 1 else [len(vel_ranges) - 1]
        keep = [vel_ranges[i] for i in sorted(set(keep_idx))]
    else:
        keep = vel_ranges
    new_range = {}
    for i, vr in enumerate(keep):
        lo = 1 if i == 0 else keep[i - 1][1] + 1
        hi = 127 if i == len(keep) - 1 else vr[1]
        new_range[vr] = (lo, hi) if pitched else vr
    regions = [dict(r, lovel=new_range[(r["lovel"], r["hivel"])][0], hivel=new_range[(r["lovel"], r["hivel"])][1])
               for r in regions if (r["lovel"], r["hivel"]) in new_range]

    # Zones: one per (root, velocity layer), round robins as takes
    zones = defaultdict(list)
    spans = {}
    for r in regions:
        k = (r["root"], r["lovel"], r["hivel"])
        if len(zones[k]) < takes:
            zones[k].append(r["file"])
        spans[k] = (min(r["lo"], spans.get(k, (999, 0))[0]), max(r["hi"], spans.get(k, (0, -1))[1]))
    if keyrange:
        zones = {k: v for k, v in zones.items() if keyrange[0] - 6 <= k[0] <= keyrange[1] + 6}

    # Key ranges filled between sampled notes, per velocity layer
    by_layer = defaultdict(list)
    for (root, lv, hv) in zones:
        by_layer[(lv, hv)].append(root)
    ranges = {}
    for (lv, hv), roots in by_layer.items():
        roots.sort()
        for i, root in enumerate(roots):
            lo = 0 if i == 0 else (roots[i - 1] + root) // 2 + 1
            hi = 127 if i == len(roots) - 1 else (root + roots[i + 1]) // 2
            ranges[(root, lv, hv)] = (lo, hi) if pitched else (root, root)

    os.makedirs(out_dir, exist_ok=True)
    sr_out = None
    peak = 0.0
    rendered = {}
    for k, files in zones.items():
        for f in files:
            x, sr = cache(f)
            if sr_out is None:
                sr_out = sr
            if sr != sr_out:
                raise SystemExit(f"{f}: {sr} Hz, expected {sr_out}")
            if mono and x.shape[1] > 1:
                x = x.mean(axis=1, keepdims=True)
            # start at the attack (a few ms before the sound), end at max_seconds with a fade, or where it dies away
            env = np.max(np.abs(x), axis=1)
            thresh = max(env.max() * 10 ** (-50 / 20), 1e-5)
            above = np.where(env > thresh)[0]
            if len(above) == 0:
                continue
            s0 = max(0, above[0] - int(0.003 * sr))
            tail = np.where(env > env.max() * 10 ** (-66 / 20))[0]
            s1 = min(len(x), tail[-1] + 1, s0 + int(max_seconds * sr))
            y = x[s0:s1].copy()
            fade = min(len(y), int(0.25 * sr))
            if s1 - s0 >= int(max_seconds * sr) - 1 and fade > 0:
                y[-fade:] *= np.linspace(1, 0, fade)[:, None] ** 2
            peak = max(peak, float(np.max(np.abs(y))))
            rendered[f] = y
    gain = 10 ** ((-3.0 + gain_db) / 20) / max(peak, 1e-6)
    # Unpitched sounds (percussion) are each levelled on their own: a cowbell is far louder than a shaker
    root_gain = {}
    if not pitched:
        for (root, lv, hv), files in zones.items():
            p = max((float(np.max(np.abs(rendered[f]))) for f in files if f in rendered), default=0.0)
            root_gain[root] = max(root_gain.get(root, 0.0), p)
        root_gain = {r: 10 ** ((-3.0 + gain_db) / 20) / max(p, 1e-6) for r, p in root_gain.items()}
    out_zones = []
    for k in sorted(zones):
        root, lv, hv = k
        names = []
        for j, f in enumerate(zones[k]):
            if f not in rendered:
                continue
            fn = f"n{root:03d}_v{hv:03d}_{j + 1}.flac"
            g = root_gain.get(root, gain)
            sf.write(os.path.join(out_dir, fn), np.clip(rendered[f] * g, -1, 1), sr_out, subtype="PCM_16")
            names.append(fn)
        if names:
            lo, hi = ranges[k]
            out_zones.append({"lo": lo, "hi": hi, "root": root, "lovel": lv, "hivel": hv, "files": names})
    info = {"name": name, "credit": credit, "sampleRate": sr_out, "release": release, "zones": out_zones}
    with open(os.path.join(out_dir, "inst.json"), "w") as fh:
        json.dump(info, fh, indent=1)
    roots = sorted({z["root"] for z in out_zones})
    print(f"  {len(out_zones)} zones, notes {roots[0]}..{roots[-1]}, {len(rendered)} files, "
          f"{sum(os.path.getsize(os.path.join(out_dir, f)) for f in os.listdir(out_dir)) // 1048576} MB")


def main():
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    src, out = sys.argv[1], sys.argv[2]
    os.makedirs(out, exist_ok=True)

    # Basses (Karoryfer Lecolds, CC0): a 5-string hollowbody played with the fingers, a 5-string solidbody played
    # with a pick, and a 1958 double bass plucked. Every note sampled; the loudness layers are weighted so that
    # ordinary playing uses the middle (warmer) ones and accents the loudest.
    bb = os.path.join(src, "karoryfer.black-and-blue-basses", "Programs", "maps")
    fingered = []
    for dyn, lo, hi in (("p", 1, 50), ("mp", 51, 80), ("mf", 81, 104), ("f", 105, 127)):
        fingered += [dict(r, lovel=lo, hivel=hi) for r in parse_sfz(os.path.join(bb, f"darkblack_reg_{dyn}_map.sfz"), os.path.dirname(bb))]
    build("bass", "Black And Blue Basses (fingered) by Karoryfer Lecolds (CC0)", fingered, os.path.join(out, "bass"),
          layers=4, takes=2, max_seconds=3.0, mono=True, release=0.06, keyrange=(26, 52))
    picked = []
    for dyn, lo, hi in (("f", 1, 100), ("ff", 101, 127)):
        picked += [dict(r, lovel=lo, hivel=hi) for r in parse_sfz(os.path.join(bb, f"babyblue_reg_{dyn}_map.sfz"), os.path.dirname(bb))]
    build("bass_picked", "Black And Blue Basses (picked) by Karoryfer Lecolds (CC0)", picked, os.path.join(out, "bass_picked"),
          layers=2, takes=2, max_seconds=3.0, mono=True, release=0.06, keyrange=(26, 52))
    upright = regions_from_names(os.path.join(src, "karoryfer.meatbass", "Samples", "pizz"),
                                 r"(?P<note>[a-gA-G][#b]?\d)_vl(?P<v>\d)_rr\d+\.wav")
    build("bass_upright", "Meatbass (a 1958 double bass, plucked) by Karoryfer Lecolds (CC0)", upright,
          os.path.join(out, "bass_upright"), layers=4, takes=2, max_seconds=3.0, mono=True, release=0.08)

    # Piano: Salamander Grand Piano (a Yamaha C5)
    piano = regions_from_names(os.path.join(src, "SalamanderGrandPiano", "Samples"), r"(?P<note>[A-G]#?\d)v(?P<v>\d+)\.flac")
    build("piano", "Salamander Grand Piano by Alexander Holm (CC BY 3.0)", piano, os.path.join(out, "piano"),
          layers=4, takes=1, max_seconds=6.0, mono=False, release=0.35, keyrange=(33, 96))

    # Horns: trumpet and trombone (VSCO 2 CE), alto sax (Weresax)
    vsco = os.path.join(src, "VSCO-2-CE")
    vcredit = "Versilian Studios Chamber Orchestra 2 Community Edition (CC0)"
    for inst, folder, maxs, rel in (
            ("trumpet", "Brass/Trumpet/sus", 3.0, 0.12), ("trumpet_stab", "Brass/Trumpet/stac", 1.0, 0.12),
            ("trombone", "Brass/Tenor Trombone/sus", 3.0, 0.12), ("trombone_stab", "Brass/Tenor Trombone/stac", 1.0, 0.12),
            ("violins", "Strings/Violin Section/susVib", 5.0, 0.35), ("violas", "Strings/Viola Section/susvib", 5.0, 0.35),
            ("cellos", "Strings/Cello Section/susvib", 5.0, 0.35),
            ("violins_pizz", "Strings/Violin Section/Pizz", 1.2, 0.1), ("cellos_pizz", "Strings/Cello Section/pizzT", 1.5, 0.1),
            ("flute", "Woodwinds/Flute/susvib", 4.0, 0.2), ("flute_stac", "Woodwinds/Flute/stac", 0.8, 0.08),
            ("clarinet", "Woodwinds/Clarinet/susLong", 4.0, 0.2), ("clarinet_stac", "Woodwinds/Clarinet/stac", 0.8, 0.08)):
        regions = regions_from_names(os.path.join(vsco, folder), VSCO_NOTE)
        build(inst, vcredit, regions, os.path.join(out, inst), layers=3, takes=2, max_seconds=maxs, mono=True, release=rel)
    build("percussion", vcredit, regions_percussion(os.path.join(vsco, "Percussion")), os.path.join(out, "percussion"),
          layers=3, takes=2, max_seconds=2.0, mono=True, release=0.05, pitched=False)

    wsax = os.path.join(src, "karoryfer.weresax", "Programs")
    soft = [dict(r, lovel=1, hivel=84) for r in parse_sfz(os.path.join(wsax, "alto_map_piano_dynamic.sfz"))]
    loud = [dict(r, lovel=85, hivel=127) for r in parse_sfz(os.path.join(wsax, "alto_map_forte_dynamic.sfz"))]
    build("sax", "Weresax by Karoryfer Lecolds (CC0)", soft + loud, os.path.join(out, "sax"),
          layers=2, takes=2, max_seconds=3.0, mono=True, release=0.12)


if __name__ == "__main__":
    main()
