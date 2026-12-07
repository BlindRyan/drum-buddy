// SPDX-License-Identifier: GPL-3.0-or-later
// 1 Man Band: keys, chords and chord progressions.

#pragma once

#include <JuceHeader.h>
#include <array>

namespace drumbuddy {

enum class Quality : int { major, minor, dom7, maj7, min7, dim, sus4, count };

struct Chord {
    int root = 0;                    // pitch class, 0 = C
    Quality quality = Quality::major;
    bool operator==(const Chord& o) const { return root == o.root && quality == o.quality; }
    bool operator!=(const Chord& o) const { return !(*this == o); }
    // Intervals above the root: root, third, fifth and (if any) seventh
    int third() const;
    int fifth() const;
    int seventh() const;             // -1 when the chord has none
    bool isMinor() const { return quality == Quality::minor || quality == Quality::min7 || quality == Quality::dim; }
    juce::String name() const;       // "E minor", "A seven"
    juce::String symbol() const;     // "Em", "A7"
};

struct Key {
    int tonic = 0;      // pitch class
    bool minor = false;
    juce::String name() const;   // "E minor"
    static int count() { return 24; }
    static Key fromIndex(int i) { return Key { i % 12, i >= 12 }; }
    int toIndex() const { return tonic + (minor ? 12 : 0); }
    bool contains(int pc) const;   // in the key's scale (natural minor; minor keys allow the raised 7th too)
};

juce::String pitchName(int pc, bool flats);

// A bar's harmony: up to two chords, the second starting at changeBeat
struct BarChords {
    Chord a, b;
    double changeBeat = 99.0;   // no change in this bar
    const Chord& at(double beat) const { return beat >= changeBeat ? b : a; }
};

// Progressions are written in Roman numerals relative to the key, one bar per "|":
// "I | IV | V | IV", "I7 | IV7 | I7 I7 | ..." and two chords in a bar as "ii V"
struct Progression {
    juce::String name;
    juce::String major, minor;   // the same progression in a major and in a minor key
};
const std::vector<Progression>& progressions();
std::vector<BarChords> realise(const juce::String& roman, const Key& key);

// The progression a style usually uses when no other is chosen
int usualProgressionFor(const juce::String& styleKey);

} // namespace drumbuddy
