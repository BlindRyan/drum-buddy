// SPDX-License-Identifier: GPL-3.0-or-later
// 1 Man Band: the sampled drum kit, and the voices that play its hits.

#pragma once

#include <JuceHeader.h>
#include <array>
#include <atomic>

namespace drumbuddy {

// The drums and cymbals of a kit. The names match kit.json and grooves.json.
enum class Piece : int {
    kick, snare, snare_rim, tom1, tom2, tom3,
    hh_closed, hh_closed_edge, hh_semi, hh_open, hh_pedal,
    ride, ride_edge, ride_bell, crash, crash2,
    count
};
constexpr int kNumPieces = (int) Piece::count;
const char* pieceName(Piece p);
Piece pieceFromName(const juce::String& name, bool& ok);

class DrumKit {
public:
    // Loads <folder>/kit.json and its hits, converted to the given sample rate. Message thread.
    bool load(const juce::File& folder, double sampleRate, juce::String& error);
    bool isLoaded() const { return mLoaded; }
    juce::String getName() const { return mName; }
    juce::String getCredit() const { return mCredit; }

    struct Hit { juce::AudioBuffer<float> audio; };
    struct Layer { int lo = 1, hi = 127; std::vector<Hit> takes; };
    // The hit for a velocity; a different take each time, never the same take twice in a row.
    const Hit* chooseHit(Piece p, int velocity, float& gain);

private:
    struct PieceHits { std::vector<Layer> layers; int lastTake = -1; };
    std::array<PieceHits, kNumPieces> mPieces;
    juce::Random mRandom;
    juce::String mName, mCredit;
    bool mLoaded = false;
};

// Plays hits. Audio thread only, apart from setKit (call while not processing).
class DrumVoices {
public:
    void setKit(DrumKit* kit) { mKit = kit; }
    void trigger(Piece p, int velocity, int sampleOffset);
    void render(juce::AudioBuffer<float>& out, int startSample, int numSamples);
    void allNotesOff(bool immediately);   // immediately = cut; otherwise a short fade
    void setGain(float g) { mGain.store(g); }

private:
    struct Voice {
        const DrumKit::Hit* hit = nullptr;
        Piece piece = Piece::kick;
        int pos = 0, delay = 0;
        float gain = 0.0f;
        int fadeLen = 0, fadePos = 0;   // fading out (choke)
    };
    static constexpr int kMaxVoices = 96;
    std::array<Voice, kMaxVoices> mVoices;
    DrumKit* mKit = nullptr;
    std::atomic<float> mGain { 1.0f };
    void choke(Piece byPiece);
};

} // namespace drumbuddy
