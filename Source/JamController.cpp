// SPDX-License-Identifier: GPL-3.0-or-later

#include "JamController.h"

namespace drumbuddy {

void JamController::beginListening() {
    mEngine.setListening(true);
    while (mEngine.readFrames(mBuf.data(), (int) mBuf.size()) > 0) {}   // nothing old
    mListener.begin(mEngine.getSampleRate());
    mListening = true;
}

void JamController::cancelListening() {
    mListening = false;
    mListener.cancel();
}

bool JamController::poll() {
    const bool playing = mEngine.getState() == DrumEngine::State::playing;
    const bool following = mFollow && playing && !mListening;
    mEngine.setListening(mListening || following);
    if (!following) { mPending.clear(); mWin.clear(); }

    int n;
    while ((n = mEngine.readFrames(mBuf.data(), (int) mBuf.size())) > 0) {
        if (mListening) { if (mListener.addFrames(mBuf.data(), n)) break; }
        else if (following) follow(mBuf.data(), n);
    }

    bool started = false;
    if (mListening && mListener.getStatus() == TempoListener::Status::found) {
        const auto& r = mListener.getResult();
        const double rate = mEngine.getSampleRate();
        const double bpm = juce::jlimit(40.0, 240.0, r.bpm);
        const double beat = rate * 60.0 / bpm;
        const int bpb = juce::jmax(1, mEngine.getBeatsPerBar());
        // The player's next beat that can still be reached (heard when they play it, so as early as the
        // latency allows), or their next bar line
        const juce::int64 earliest = mEngine.getClock() + mLatency + (juce::int64) (startMarginSeconds * rate);
        juce::int64 k = juce::jmax((juce::int64) 0, (juce::int64) std::ceil((double) (earliest - r.downbeatClock) / beat));
        if (mComeIn == ComeIn::nextBar) k = ((k + bpb - 1) / bpb) * bpb;
        const juce::int64 clock = r.downbeatClock + (juce::int64) std::llround((double) k * beat) - mLatency;
        mEngine.startAt(clock, bpm, (double) (k % bpb));
        if (juce::SystemStats::getEnvironmentVariable("DRUMBUDDY_DEBUG", {}).isNotEmpty())
            std::cerr << "start: downbeat heard at " << (double) r.downbeatClock / rate << " s, beat " << beat / rate << " s, k " << k
                      << ", band from " << (double) clock / rate << " s" << std::endl;
        mHeardBpm = bpm;
        mListening = false;
        mPending.clear();
        mWin.clear();
        mGood = 0;
        mRecentErrMs = 0.0;
        started = true;
    }
    if (following) processPending();
    return started;
}

// Finds each note's attack: a frame whose rise in loudness is the largest of its neighbours and well above the
// noise
void JamController::follow(const DrumEngine::Frame* frames, int n) {
    const double rate = mEngine.getSampleRate();
    for (int i = 0; i < n; ++i) {
        const auto& f = frames[i];
        if (!mFloorInit) { mFloor = f.levelDb; mFloorInit = true; }
        mFloor = f.levelDb < mFloor ? 0.9f * mFloor + 0.1f * f.levelDb : mFloor + 0.002f;
        mWin.push_back(f);
        if (mWin.size() > 5) mWin.pop_front();
        if (mWin.size() < 5) continue;
        const auto& m = mWin[2];
        mPeak = juce::jmax(m.onset, mPeak * 0.997f);
        bool isPeak = true;
        for (int j = 0; j < 5; ++j) if (j != 2 && mWin[(size_t) j].onset > m.onset) isPeak = false;
        const bool loud = mWin[3].levelDb > juce::jmax(-75.0f, mFloor + 10.0f) || m.levelDb > juce::jmax(-75.0f, mFloor + 10.0f);
        if (!isPeak || !loud || m.onset < 0.25f || m.onset < 0.35f * mPeak) continue;
        if (m.clock - mLastOnset < (juce::int64) (0.09 * rate)) continue;
        // Between frames: where the rise peaked
        const double a = mWin[1].onset, b = m.onset, c = mWin[3].onset, d = a - 2 * b + c;
        const double hop = (double) (mWin[3].clock - m.clock);
        const double shift = d < 0 ? juce::jlimit(-0.5, 0.5, 0.5 * (a - c) / d) : 0.0;
        const juce::int64 t = m.clock + (juce::int64) std::llround(shift * hop);
        mLastOnset = m.clock;
        onsetHeard(t, m.onset);
    }
}

void JamController::onsetHeard(juce::int64 clock, float strength) {
    mPending.push_back({ clock, strength });
    while (mPending.size() > 32) mPending.pop_front();
}

// Each note near one of the band's beats moves the band part of the way to it; a run of notes that are all
// late (or all early) changes the tempo
void JamController::processPending() {
    juce::int64 beats[30];
    const int nb = mEngine.recentBeatClocks(beats, 30);
    const double rate = mEngine.getSampleRate();
    const double spb = rate * 60.0 / mEngine.getTempo();
    static const bool debug = juce::SystemStats::getEnvironmentVariable("DRUMBUDDY_DEBUG", {}).isNotEmpty();
    while (!mPending.empty()) {
        const juce::int64 target = mPending.front().first - mLatency;   // when the player played it, in band clock
        if (nb == 0) { mPending.pop_front(); continue; }
        if (target > beats[nb - 1] + (juce::int64) (0.5 * spb)) {
            if (mEngine.getClock() > target + (juce::int64) (2.0 * spb)) { mPending.pop_front(); continue; }   // never came
            break;   // its nearest beat has not been played yet
        }
        mPending.pop_front();
        juce::int64 best = beats[0];
        for (int i = 1; i < nb; ++i) if (std::abs(beats[i] - target) < std::abs(best - target)) best = beats[i];
        const double e = (double) (target - best) / spb;   // beats; positive: the player is behind the band
        if (std::abs(e) > 0.2) continue;                     // between beats (an "and", a fill): not a beat
        ++mGood;
        // The first few notes after the start count fully: the tempo heard so far is a guess from a few notes
        static const double kp = juce::SystemStats::getEnvironmentVariable("DRUMBUDDY_KP", "0.7").getDoubleValue();
        static const double kt = juce::SystemStats::getEnvironmentVariable("DRUMBUDDY_KT", "0.3").getDoubleValue();
        const double phaseGain = kp;
        const double tempoGain = mGood <= 4 ? juce::jmax(0.25, kt) : kt;
        mEngine.nudgeBeats(-phaseGain * e);
        const double t0 = mEngine.getTempo();
        const double t1 = juce::jlimit(40.0, 240.0, t0 * (1.0 - juce::jlimit(-0.03, 0.03, tempoGain * e)));
        mEngine.setTempo(t1);
        mRecentErrMs = 0.75 * mRecentErrMs + 0.25 * std::abs(e) * spb / rate * 1000.0;
        if (debug) std::cerr << "note " << (double) target / rate << " s, off by " << e * spb / rate * 1000.0 << " ms, tempo " << t1 << std::endl;
    }
}

} // namespace drumbuddy
