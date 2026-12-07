// SPDX-License-Identifier: GPL-3.0-or-later

#include "Harmony.h"

namespace drumbuddy {

static const char* const kSharp[12] = { "C", "C sharp", "D", "E flat", "E", "F", "F sharp", "G", "A flat", "A", "B flat", "B" };
static const char* const kSym[12] = { "C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B" };

juce::String pitchName(int pc, bool) { return kSharp[((pc % 12) + 12) % 12]; }

int Chord::third() const {
    switch (quality) {
        case Quality::minor: case Quality::min7: case Quality::dim: return 3;
        case Quality::sus4: return 5;
        default: return 4;
    }
}
int Chord::fifth() const { return quality == Quality::dim ? 6 : 7; }
int Chord::seventh() const {
    switch (quality) {
        case Quality::dom7: case Quality::min7: return 10;
        case Quality::maj7: return 11;
        case Quality::dim: return 9;
        default: return -1;
    }
}

juce::String Chord::name() const {
    const juce::String r = pitchName(root, false);
    switch (quality) {
        case Quality::minor: return r + " minor";
        case Quality::dom7: return r + " seven";
        case Quality::maj7: return r + " major seven";
        case Quality::min7: return r + " minor seven";
        case Quality::dim: return r + " diminished";
        case Quality::sus4: return r + " sus four";
        default: return r;
    }
}

juce::String Chord::symbol() const {
    static const char* const q[] = { "", "m", "7", "maj7", "m7", "dim", "sus4" };
    return juce::String(kSym[root]) + q[(int) quality];
}

juce::String Key::name() const { return pitchName(tonic, false) + (minor ? " minor" : " major"); }

bool Key::contains(int pc) const {
    static const int majorScale[] = { 0, 2, 4, 5, 7, 9, 11 };
    static const int minorScale[] = { 0, 2, 3, 5, 7, 8, 10, 11 };
    const int d = ((pc - tonic) % 12 + 12) % 12;
    if (minor) { for (int x : minorScale) if (x == d) return true; }
    else for (int x : majorScale) if (x == d) return true;
    return false;
}

// ─── Roman numerals ─────────────────────────────────────────────────────────
// I ii iii IV V vi vii°, with b for a flat (bVII), 7 / maj7 / dim / sus4 after it
static bool parseRoman(juce::String t, const Key& key, Chord& out) {
    int flat = 0;
    while (t.startsWithChar('b')) { --flat; t = t.substring(1); }
    while (t.startsWithChar('#')) { ++flat; t = t.substring(1); }
    static const char* const numerals[] = { "VII", "III", "VI", "IV", "II", "V", "I" };
    static const int degree[] = { 7, 3, 6, 4, 2, 5, 1 };
    int deg = 0;
    bool upper = true;
    juce::String rest;
    for (int i = 0; i < 7; ++i) {
        const juce::String n(numerals[i]);
        if (t.startsWith(n)) { deg = degree[i]; upper = true; rest = t.substring(n.length()); break; }
        if (t.startsWith(n.toLowerCase())) { deg = degree[i]; upper = false; rest = t.substring(n.length()); break; }
    }
    if (deg == 0) return false;
    // Degrees from the key's own scale: major, or natural minor
    static const int majorSteps[] = { 0, 2, 4, 5, 7, 9, 11 };
    static const int minorSteps[] = { 0, 2, 3, 5, 7, 8, 10 };
    const int step = (key.minor ? minorSteps : majorSteps)[deg - 1];
    out.root = ((key.tonic + step + flat) % 12 + 12) % 12;
    out.quality = upper ? Quality::major : Quality::minor;
    if (rest == "7") out.quality = upper ? Quality::dom7 : Quality::min7;
    else if (rest == "maj7") out.quality = Quality::maj7;
    else if (rest == "dim" || rest == "o") out.quality = Quality::dim;
    else if (rest == "sus4") out.quality = Quality::sus4;
    return true;
}

std::vector<BarChords> realise(const juce::String& roman, const Key& key) {
    std::vector<BarChords> bars;
    for (const auto& barText : juce::StringArray::fromTokens(roman, "|", {})) {
        const auto tokens = juce::StringArray::fromTokens(barText.trim(), " ", {});
        std::vector<Chord> chords;
        for (const auto& t : tokens) {
            Chord c;
            if (t.isNotEmpty() && parseRoman(t, key, c)) chords.push_back(c);
        }
        if (chords.empty()) continue;
        BarChords b;
        b.a = chords[0];
        b.b = chords.size() > 1 ? chords[1] : chords[0];
        b.changeBeat = chords.size() > 1 ? 2.0 : 99.0;
        bars.push_back(b);
    }
    if (bars.empty()) { BarChords b; b.a = b.b = Chord { key.tonic, key.minor ? Quality::minor : Quality::major }; bars.push_back(b); }
    return bars;
}

const std::vector<Progression>& progressions() {
    static const std::vector<Progression> list = {
        { "One, four, five, four",            "I | IV | V | IV",                  "i | iv | v | iv" },
        { "One, five, six, four (pop)",       "I | V | vi | IV",                  "i | bVII | bVI | bVII" },
        { "Six, four, one, five",             "vi | IV | I | V",                  "i | bVI | bIII | bVII" },
        { "One, six, four, five (fifties)",   "I | vi | IV | V",                  "i | bVI | iv | v" },
        { "One, flat seven, four, one (rock)", "I | bVII | IV | I",               "i | bVII | iv | i" },
        { "Twelve bar blues",                 "I7 | IV7 | I7 | I7 | IV7 | IV7 | I7 | I7 | V7 | IV7 | I7 | V7",
                                              "i7 | iv7 | i7 | i7 | iv7 | iv7 | i7 | i7 | bVI7 | V7 | i7 | V7" },
        { "Country two-step",                 "I | I | IV | IV | V | V | I | I", "i | i | iv | iv | v | v | i | i" },
        { "Jazz two, five, one",              "ii7 | V7 | Imaj7 | Imaj7",         "ii7 | V7 | i7 | i7" },
        { "One, six, two, five (swing)",      "Imaj7 vi7 | ii7 V7 | Imaj7 vi7 | ii7 V7", "i7 bVI7 | ii7 V7 | i7 bVI7 | ii7 V7" },
        { "Funk vamp",                        "I7 | I7 | IV7 | I7",               "i7 | i7 | iv7 | i7" },
        { "Reggae one, four",                 "I | IV | I | V",                   "i | iv | i | v" },
        { "Just the one chord",               "I",                                 "i" },
    };
    return list;
}

int usualProgressionFor(const juce::String& k) {
    if (k == "pop" || k == "dance" || k == "gospel") return 1;
    if (k == "country") return 6;
    if (k == "swing") return 8;
    if (k == "blues" || k == "neworleans") return 5;
    if (k == "funk" || k == "hiphop" || k == "afrobeat") return 9;
    if (k == "reggae") return 10;
    if (k.startsWith("latin") || k.startsWith("afrocuban")) return 3;
    return 0;   // rock and the rest
}

} // namespace drumbuddy
