// SPDX-License-Identifier: GPL-3.0-or-later
// 1 Man Band (the program): listening for the player and keeping the band with them.
//  - Before the band plays: hears the player's tempo and where the beats fall (TempoListener), then starts the
//    band on the player's next beat (or next bar line).
//  - While the band plays: hears each note the player plays near a beat and moves the band towards it, a little
//    at a time, and changes the band's tempo when the player keeps getting faster or slower.
// Message thread (a timer); the engine does the playing.

#pragma once

#include "TempoListener.h"

namespace drumbuddy {

class JamController {
public:
    explicit JamController(DrumEngine& e) : mEngine(e) {}

    enum class ComeIn { nextBeat, nextBar };
    void setComeIn(ComeIn c) { mComeIn = c; }
    void setFollowTiming(bool b) { mFollow = b; }
    bool getFollowTiming() const { return mFollow; }
    // How much later than it is played a note reaches the program and the band's sound reaches the player
    // (input + output latency + the player's correction), in samples
    void setLatency(juce::int64 samples) { mLatency = samples; }

    void beginListening();
    void cancelListening();
    bool isListening() const { return mListening; }
    TempoListener::Status listenStatus() const { return mListener.getStatus(); }

    // Call often. Returns true when the band has just been told to start (heardBpm() says the tempo)
    bool poll();
    double heardBpm() const { return mHeardBpm; }

    // While following: how far off the player's notes have been lately, in milliseconds (for tests)
    double recentErrorMs() const { return mRecentErrMs; }

    // Margin between deciding and the band's first note: the timer's interval and an audio block or two
    double startMarginSeconds = 0.12;

private:
    void follow(const DrumEngine::Frame* frames, int n);
    void onsetHeard(juce::int64 clock, float strength);
    void processPending();

    DrumEngine& mEngine;
    TempoListener mListener;
    std::vector<DrumEngine::Frame> mBuf = std::vector<DrumEngine::Frame>(2048);
    ComeIn mComeIn = ComeIn::nextBeat;
    bool mFollow = true, mListening = false;
    juce::int64 mLatency = 0;
    double mHeardBpm = 0.0;

    // Following
    std::deque<DrumEngine::Frame> mWin;        // the last few frames, to find each note's peak
    float mPeak = 0.0f, mFloor = 0.0f;
    bool mFloorInit = false;
    juce::int64 mLastOnset = 0;
    std::deque<std::pair<juce::int64, float>> mPending;   // notes heard, waiting until the band's beat is known
    double mRecentErrMs = 0.0;
    int mGood = 0;
};

} // namespace drumbuddy
