// SPDX-License-Identifier: GPL-3.0-or-later
// 1 Man Band: hears the player's chords. The input (a guitar, a keyboard) is turned into "chroma": how much of
// each of the 12 notes is sounding. Each beat's chroma is matched against chord shapes; the key, if it is not
// chosen, is worked out from everything heard. The follower remembers the chords bar by bar, and once the
// player's progression repeats it predicts the next bar so the band changes chord with the player, not after.

#pragma once

#include "Harmony.h"
#include <JuceHeader.h>
#include <array>
#include <deque>
#include <map>
#include <optional>

namespace drumbuddy {

using Chroma = std::array<float, 12>;

// Chroma frames from audio: about 11 kHz mono in, a frame every ~90 ms out
class ChromaAnalyser {
public:
    struct Frame { juce::int64 clock; Chroma chroma, bass; float energy; };
    void prepare(double inputRate, int decimation);   // inputRate = the audio's own rate
    // samples at the decimated rate; clockOfFirst = audio-rate clock of the first one
    void push(const float* samples, int n, juce::int64 clockOfFirst);
    std::vector<Frame>& frames() { return mFrames; }   // the caller removes what it has used
    float noiseFloor() const { return mFloor; }

private:
    static constexpr int kOrder = 11, kSize = 1 << kOrder, kHop = 512;   // a window of about 0.19 s, every 46 ms
    std::unique_ptr<juce::dsp::FFT> mFft;
    std::vector<float> mWindow, mBuf, mWork;
    int mFill = 0;
    juce::int64 mClockOfBuf0 = 0;
    double mRate = 11025.0;   // decimated rate
    int mDecim = 4;
    float mFloor = 1e-6f, mPeak = 0.0f;
    std::vector<Frame> mFrames;
    void analyse();
};

// The chroma of one beat: the frames that mostly fall inside it (the analysis window is about a third of a second,
// so a frame near the end of a beat already hears the next one). False if the player was quiet.
bool beatChroma(const std::vector<ChromaAnalyser::Frame>& frames, juce::int64 beatStart, juce::int64 beatEnd, double rate,
                float noiseFloor, Chroma& chroma, Chroma& bass);

struct ChordGuess { Chord chord; float score = 0, confidence = 0; };

// The chord a chroma sounds like. With a key, chords that belong to it are preferred.
ChordGuess guessChord(const Chroma& chroma, const Chroma& bass, const std::optional<Key>& key);

// The key of everything heard (Krumhansl's profiles)
class KeyFinder {
public:
    void add(const Chroma& c, float weight);
    std::optional<Key> key(float& confidence) const;
    void reset() { mSum.fill(0.0f); mTotal = 0; }
private:
    Chroma mSum {};
    float mTotal = 0;
};

// Remembers the chords of each bar and predicts what comes next
class ChordFollower {
public:
    void reset();
    // Half a bar has been heard: its chord (or nothing, if the player was quiet or it was unclear)
    void halfHeard(int bar, int half, const std::optional<Chord>& chord);
    // The chords expected in a bar: from the learned progression, or else what was heard most recently
    std::optional<BarChords> predict(int bar) const;
    std::optional<Chord> lastHeard() const { return mLast; }
    int cycleLength() const { return mCycle; }

private:
    struct HeardBar { std::array<std::optional<Chord>, 2> half; };   // the two halves of the bar
    std::map<int, HeardBar> mBars;
    std::optional<Chord> mLast;
    int mCycle = 0;
    void findCycle(int upToBar);
};

} // namespace drumbuddy
