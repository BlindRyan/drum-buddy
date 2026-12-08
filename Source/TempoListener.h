// SPDX-License-Identifier: GPL-3.0-or-later
// 1 Man Band: listens to the player, finds their tempo and where the beats fall, so the drums can come in
// on the next bar. Message thread; fed with the engine's 10 ms input frames.

#pragma once

#include "DrumEngine.h"

namespace drumbuddy {

class TempoListener {
public:
    enum class Status { idle, waitingForPlaying, hearing, found };

    struct Result {
        double bpm = 0.0;
        juce::int64 downbeatClock = 0;   // a predicted bar start, in input (engine clock) samples
        double beatSamples = 0.0;
        double confidence = 0.0;
    };

    void begin(double sampleRate);
    void cancel() { mStatus = Status::idle; }
    // Adds frames; returns true once the tempo is known (then getResult())
    bool addFrames(const DrumEngine::Frame* frames, int n);
    Status getStatus() const { return mStatus; }
    const Result& getResult() const { return mResult; }
    float getRecentLevelDb() const { return mRecentLevel; }

    // Next bar start at or after `notBefore` (engine clock), from the result
    juce::int64 nextDownbeatAfter(juce::int64 notBefore) const;

    // Estimates from a whole recording (tests): onsets of a mono signal
    static Result analyseOffline(const float* x, int n, double sampleRate);

    static constexpr double kHopSeconds = 0.01;
    double minSeconds = 1.2;       // the least time to listen before deciding (with at least 4 notes heard)

private:
    bool estimate();
    Status mStatus = Status::idle;
    double mSampleRate = 44100.0;
    std::vector<DrumEngine::Frame> mFrames;   // from when playing started
    int mQuiet = 0;                           // frames of silence in a row
    float mRecentLevel = -100.0f;
    float mNoiseFloor = 0.0f;
    bool mFloorInit = false;
    Result mResult;
    double mLastPeriod = 0.0;   // the previous estimate's beat (frames): two in a row must agree
    int mAgreed = 0;
    bool mOffline = false;
};

} // namespace drumbuddy
