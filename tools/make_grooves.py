#!/usr/bin/env python3
"""Builds Drum Buddy's grooves from the Groove MIDI Dataset (Google, CC BY 4.0): professional drummers
playing to a click on an electronic kit, so every hit keeps the drummer's own timing and dynamics.

Each performance is cut into bars. A bar is a list of hits [beat, piece, velocity], where beat is the position
in quarter notes from the start of the bar (slightly below 0 for a hit played just before the bar line).
Performances in a style become "grooves" (runs of consecutive bars by the same drummer); the dataset's
fill recordings become "fills" (the bar with the fill).

Usage: make_grooves.py <groove folder with info.csv> <out grooves.json> [report.txt]
"""
import csv, json, os, sys
from collections import defaultdict
import mido

# Drum Buddy's styles -> the dataset's style names (the part before the "/")
STYLES = {
    "rock":    {"name": "Rock",    "gmd": ["rock", "punk"]},
    "pop":     {"name": "Pop",     "gmd": ["pop", "soul"]},
    "country": {"name": "Country", "gmd": ["country"]},
    "swing":   {"name": "Swing",   "gmd": ["jazz"], "swing": True},
    "blues":   {"name": "Blues",   "gmd": ["blues"]},
    "funk":    {"name": "Funk",    "gmd": ["funk"]},
    "reggae":  {"name": "Reggae",  "gmd": ["reggae"]},
    "latin":   {"name": "Latin",   "gmd": ["latin", "afrocuban"]},
    "hiphop":  {"name": "Hip hop", "gmd": ["hiphop"]},
    "gospel":  {"name": "Gospel",  "gmd": ["gospel"]},
    "neworleans": {"name": "New Orleans", "gmd": ["neworleans"]},
    "dance":   {"name": "Dance",   "gmd": ["dance"]},
    "afrobeat": {"name": "Afrobeat", "gmd": ["afrobeat", "highlife"]},
}

# Roland TD-11 notes (as recorded in the dataset) -> Drum Buddy's pieces
NOTE_TO_PIECE = {
    36: "kick",
    38: "snare", 40: "snare_rim", 37: "snare_rim",
    48: "tom1", 50: "tom1",
    45: "tom2", 47: "tom2",
    43: "tom3", 58: "tom3",
    42: "hh_closed", 22: "hh_closed_edge", 44: "hh_pedal",
    46: "hh_open", 26: "hh_open",
    51: "ride", 59: "ride_edge", 53: "ride_bell",
    49: "crash", 55: "crash", 57: "crash2", 52: "crash2",
}

EARLY = 0.12          # a hit up to this many beats before a bar line belongs to the next bar
MAX_BARS = 32         # per performance
MIN_HITS = 4          # bars with fewer hits are skipped (silence, count-ins)


def read_hits(path):
    """[(beat, piece, velocity)] with beats counted from the start of the file (the dataset is click-aligned)."""
    mid = mido.MidiFile(path)
    tpb = mid.ticks_per_beat
    hits = []
    for track in mid.tracks:
        t = 0
        for msg in track:
            t += msg.time
            if msg.type == "note_on" and msg.velocity > 0:
                piece = NOTE_TO_PIECE.get(msg.note)
                if piece:
                    hits.append((t / tpb, piece, msg.velocity))
    hits.sort()
    return hits


def to_bars(hits, beats_per_bar=4):
    bars = defaultdict(list)
    for beat, piece, vel in hits:
        b = int((beat + EARLY) // beats_per_bar)
        bars[b].append([round(beat - b * beats_per_bar, 4), piece, vel])
    if not bars:
        return []
    last = max(bars)
    return [bars.get(i, []) for i in range(0, last + 1)]


def good_run(bars):
    """The longest run of consecutive bars that all have enough hits (skips count-ins and the last bar)."""
    best, cur = [], []
    for bar in bars[:-1]:            # the last bar is usually cut off
        if len(bar) >= MIN_HITS:
            cur.append(bar)
            if len(cur) > len(best):
                best = list(cur)
        else:
            cur = []
    return best[:MAX_BARS]


def density(bars):
    return sum(len(b) for b in bars) / max(1, len(bars))


def main():
    root, out = sys.argv[1], sys.argv[2]
    report_path = sys.argv[3] if len(sys.argv) > 3 else None
    rows = list(csv.DictReader(open(os.path.join(root, "info.csv"))))
    result = {
        "credit": "Grooves played by professional drummers, from the Groove MIDI Dataset by Google "
                  "(Gillick et al., 2019), CC BY 4.0.",
        "styles": {},
    }
    report = []
    # Every style name in the dataset, with how many beat and fill recordings it has (4/4 and other meters)
    counts = defaultdict(lambda: [0, 0])
    for r in rows:
        counts[(r["style"], r["time_signature"])][0 if r["beat_type"] == "beat" else 1] += 1
    report.append("All styles (beats, fills): " + ", ".join(f"{k[0]} {k[1]} {v[0]}/{v[1]}" for k, v in sorted(counts.items())))
    for key, st in STYLES.items():
        grooves, fills = [], []
        for r in rows:
            primary = r["style"].split("/")[0]
            if primary not in st["gmd"] or r["time_signature"] != "4-4":
                continue
            path = os.path.join(root, r["midi_filename"])
            if not os.path.exists(path):
                continue
            bars = to_bars(read_hits(path))
            if r["beat_type"] == "beat":
                run = good_run(bars)
                if len(run) >= 2:
                    grooves.append({"id": r["id"], "drummer": r["drummer"], "sub": r["style"], "bpm": int(r["bpm"]),
                                    "bars": run})
            else:
                # A fill recording: the bar with the most toms and snare is the fill
                cand = [b for b in bars if len(b) >= MIN_HITS]
                if cand:
                    fill = max(cand, key=lambda b: sum(1 for h in b if h[1].startswith("tom") or h[1] == "snare"))
                    fills.append({"id": r["id"], "bpm": int(r["bpm"]), "bars": [fill]})
        if not grooves:
            report.append(f"{key}: no grooves")
            continue
        # Simple, normal and busy: thirds of the grooves by how many hits a bar has
        ds = sorted(density(g["bars"]) for g in grooves)
        lo, hi = ds[len(ds) // 3], ds[(2 * len(ds)) // 3]
        for g in grooves:
            d = density(g["bars"])
            g["busy"] = 0 if d < lo else (2 if d >= hi else 1)
        result["styles"][key] = {"name": st["name"], "swing": bool(st.get("swing")), "beatsPerBar": 4,
                                 "grooves": grooves, "fills": fills}
        bpms = sorted(g["bpm"] for g in grooves)
        report.append(f"{key}: {len(grooves)} grooves ({sum(len(g['bars']) for g in grooves)} bars), "
                      f"{len(fills)} fills, tempos {bpms[0]}-{bpms[-1]}: {bpms}")
    with open(out, "w") as f:
        json.dump(result, f, separators=(",", ":"))
    text = "\n".join(report)
    print(text)
    if report_path:
        open(report_path, "w").write(text + "\n")


if __name__ == "__main__":
    main()
