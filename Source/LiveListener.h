// SPDX-License-Identifier: GPL-3.0-or-later
// 1 Man Band: listens to the player while the band plays (message thread, a few times a second). Each beat it
// works out the chord just played; if the band is on a different chord it changes from the next beat. Each half
// bar goes to the follower, which learns the progression and predicts the next bar, so once the player's chords
// repeat the band changes with them on the bar line.

#pragma once

#include "ChordListener.h"
#include "DrumEngine.h"

namespace drumbuddy {

class LiveListener {
public:
    explicit LiveListener(DrumEngine& e) : mEngine(e) {}

    void start(double sampleRate);          // capture on, everything heard so far forgotten
    void stop();
    bool isRunning() const { return mRunning; }
    void setLatency(juce::int64 samples) { mLatency = samples; }   // input + output: how late the player's sound arrives
    void setChosenKey(std::optional<Key> k) { mChosenKey = k; }    // nothing: listen for the key
    void poll();

    std::optional<Chord> lastHeard() const { return mFollower.lastHeard(); }
    std::optional<Key> heardKey() const;
    int cycleLength() const { return mFollower.cycleLength(); }
    juce::String describe() const;   // for the status line: "hearing A minor, progression of 4 bars learned"

private:
    void beatDone(int bar, int beat, int bpb, juce::int64 start, juce::int64 end);
    void primeFromRecent();
    std::optional<Key> keyForChords() const;

    DrumEngine& mEngine;
    ChromaAnalyser mAnalyser;
    KeyFinder mKeys;
    ChordFollower mFollower;
    std::deque<ChromaAnalyser::Frame> mFrames;
    std::vector<ChromaAnalyser::Frame> mFrameVec;
    std::vector<float> mCap = std::vector<float>(1 << 16);
    std::optional<Key> mChosenKey;
    std::optional<Chord> mPrevBeat;
    double mRate = 44100.0;
    juce::int64 mLatency = 0, mLatestFrame = 0;
    int mDoneBar = 0, mDoneBeat = -1;
    bool mRunning = false;
    Chroma mHalfChroma {}, mHalfBass {};
    bool mHalfHeard = false;
};

} // namespace drumbuddy
