// SPDX-License-Identifier: GPL-3.0-or-later
// 1 Man Band: the grooves and fills, played by real drummers (grooves.json, made by tools/make_grooves.py).

#pragma once

#include "DrumKit.h"

namespace drumbuddy {

struct Hit {
    double beat;      // quarter notes from the start of the bar; slightly below 0 = just before the bar line
    Piece piece;
    int velocity;
};

struct Bar { std::vector<Hit> hits; };

struct Groove {
    juce::String id, drummer, sub;
    int bpm = 120;
    int busy = 1;               // 0 simple, 1 normal, 2 busy
    std::vector<Bar> bars;
};

struct Style {
    juce::String key, name;
    bool swing = false;
    int beatsPerBar = 4;
    std::vector<Groove> grooves, fills;
};

class GrooveLibrary {
public:
    bool load(const juce::File& file, juce::String& error);
    const std::vector<Style>& styles() const { return mStyles; }
    int indexOf(const juce::String& key) const;
    juce::String getCredit() const { return mCredit; }

    // The order styles are listed in: the ones asked for first, then the rest as the file has them
    static const juce::StringArray& preferredOrder();

private:
    std::vector<Style> mStyles;
    juce::String mCredit;
};

} // namespace drumbuddy
