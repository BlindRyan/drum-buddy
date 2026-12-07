// SPDX-License-Identifier: GPL-3.0-or-later
// 1 Man Band: the band. Writes a bar of bass, piano and horns for the style, the chords and what the drummer
// plays in that bar (the bass locks to the kick drum, the horns to the accents).

#pragma once

#include "Grooves.h"
#include "Harmony.h"
#include "Instrument.h"

namespace drumbuddy {

enum class Part : int { bass, piano, horns, strings, winds, percussion, count };
constexpr int kNumParts = (int) Part::count;

struct NoteEvent {
    double beat;      // from the start of the bar
    Inst inst;
    int note, velocity;
    double length;    // in beats
    float pan;
};

struct BandBar {
    std::array<NoteEvent, 128> notes;
    int count = 0;
    void add(const NoteEvent& e) { if (count < (int) notes.size()) notes[(size_t) count++] = e; }
};

class Band {
public:
    enum class Family { rock, pop, country, swing, blues, funk, reggae, latin };
    static Family familyOf(const juce::String& styleKey);

    struct Context {
        const Bar* drums = nullptr;
        bool isFill = false, crashOnOne = false, endHit = false;
        BarChords chords;
        Chord nextChord;        // the first chord of the next bar
        Family family = Family::rock;
        bool swing = false;
        int busy = 1;           // 0 simple, 1 normal, 2 busy
        Inst bassInst = Inst::bass;   // fingered, picked or upright
        double beatsPerBar = 4.0;
        double tempo = 100.0;
        int barInPhrase = 0, phraseLength = 4;   // where this bar is in the progression
        std::array<bool, kNumParts> parts {};
    };

    // Audio thread: no allocation
    void planBar(const Context& c, BandBar& out);
    void reset() { mPrevBass = 36; mPrevTop = 72; mPrevVoicing = { 60, 64, 67, 72 }; mVoicingSize = 3; mPrevViolin = 76; mPrevViola = 64; mPrevFlute = 79; mPrevClarinet = 67; }

private:
    void bass(const Context& c, BandBar& out);
    void piano(const Context& c, BandBar& out);
    void horns(const Context& c, BandBar& out);
    void strings(const Context& c, BandBar& out);
    void winds(const Context& c, BandBar& out);
    void percussion(const Context& c, BandBar& out);
    int chordTone(const Chord& ch, int target, int lo, int hi, int skipPc = -1);
    void pianoChord(const Context& c, BandBar& out, double beat, double length, int velocity, const Chord& chord, bool rootless);
    void hornChord(const Context& c, BandBar& out, double beat, double length, int velocity, const Chord& chord, bool stab);
    double off8(const Context& c, double beat) const { return beat + (c.swing ? 2.0 / 3.0 : 0.5); }   // the "and" after a beat
    double jitter(const Context& c, double ms);
    int vel(int v) { return juce::jlimit(1, 127, v + mRandom.nextInt(9) - 4); }
    static int nearest(int pc, int target, int lo, int hi);

    juce::Random mRandom;
    int mPrevBass = 36, mPrevTop = 72;
    std::array<int, 4> mPrevVoicing { 60, 64, 67, 72 };
    int mPrevViolin = 76, mPrevViola = 64, mPrevFlute = 79, mPrevClarinet = 67;
    int mVoicingSize = 3;
};

} // namespace drumbuddy
