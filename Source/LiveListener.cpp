// SPDX-License-Identifier: GPL-3.0-or-later

#include "LiveListener.h"

namespace drumbuddy {

void LiveListener::start(double sampleRate) {
    mRate = sampleRate;
    mAnalyser.prepare(sampleRate, mEngine.captureDecimation());
    mKeys.reset();
    mFollower.reset();
    mFrames.clear();
    mPrevBeat.reset();
    mDoneBar = 0;
    mDoneBeat = -1;
    mHalfHeard = false;
    mHalfChroma.fill(0.0f);
    mHalfBass.fill(0.0f);
    mEngine.clearHeard();
    mEngine.setCapture(true);
    mRunning = true;
}

void LiveListener::stop() {
    mEngine.setCapture(false);
    mRunning = false;
}

std::optional<Key> LiveListener::heardKey() const {
    float conf = 0.0f;
    auto k = mKeys.key(conf);
    return conf > 0.08f ? k : std::nullopt;
}

// A key the player chose always helps the chord guesses; a key only heard helps once it is clear
std::optional<Key> LiveListener::keyForChords() const {
    if (mChosenKey) return mChosenKey;
    float conf = 0.0f;
    auto k = mKeys.key(conf);
    return conf > 0.2f ? k : std::nullopt;
}

juce::String LiveListener::describe() const {
    juce::String s;
    if (auto c = mFollower.lastHeard()) s << "hearing " << c->name();
    else s << "listening for your chords";
    if (!mChosenKey) if (auto k = heardKey()) s << ", key of " << k->name();
    if (mFollower.cycleLength() > 1) s << ", " << mFollower.cycleLength() << " bar progression learned";
    return s;
}

void LiveListener::poll() {
    if (!mRunning) return;
    // New input: into chroma frames, kept for the last 10 seconds
    for (;;) {
        juce::int64 clock = 0;
        const int n = mEngine.readCapture(mCap.data(), (int) mCap.size(), clock);
        if (n <= 0) break;
        mAnalyser.push(mCap.data(), n, clock);
    }
    for (const auto& f : mAnalyser.frames()) { mFrames.push_back(f); mLatestFrame = f.clock; }
    mAnalyser.frames().clear();
    while (!mFrames.empty() && mFrames.front().clock < mLatestFrame - (juce::int64) (10.0 * mRate)) mFrames.pop_front();

    int bar = 0, bpb = 4;
    juce::int64 barStart = 0;
    double spb = 0.0;
    if (!mEngine.getTimeline(bar, barStart, spb, bpb) || bar < 1) {
        primeFromRecent();   // not playing yet: what the player is playing now, ready for the start
        return;
    }
    // Beats whose sound has been fully analysed (a frame's window reaches about 0.19 s either side of it)
    const juce::int64 ready = mLatestFrame - (juce::int64) (0.1 * mRate) - mLatency;
    if (mDoneBar < bar - 1) { mDoneBar = bar - 1; mDoneBeat = -1; }   // started (or jumped) since last time
    for (int guard = 0; guard < 16; ++guard) {
        int b = mDoneBar, k = mDoneBeat + 1;
        if (k >= bpb) { ++b; k = 0; }
        if (b > bar) break;
        const juce::int64 start = barStart + (juce::int64) ((k + (b - bar) * bpb) * spb);
        const juce::int64 end = start + (juce::int64) spb;
        if (end > ready) break;
        beatDone(b, k, bpb, start + mLatency, end + mLatency);
        mDoneBar = b;
        mDoneBeat = k;
    }
}

void LiveListener::primeFromRecent() {
    if (mFrames.empty()) return;
    mFrameVec.assign(mFrames.begin(), mFrames.end());
    Chroma c {}, bass {};
    if (!beatChroma(mFrameVec, mLatestFrame - (juce::int64) (1.2 * mRate), mLatestFrame + 1, mRate, mAnalyser.noiseFloor(), c, bass)) return;
    mKeys.add(c, 0.25f);
    const auto g = guessChord(c, bass, keyForChords());
    if (g.confidence > 0.03f) mEngine.setHeardChord(g.chord);
}

void LiveListener::beatDone(int bar, int beat, int bpb, juce::int64 start, juce::int64 end) {
    mFrameVec.assign(mFrames.begin(), mFrames.end());
    Chroma c {}, bass {};
    const bool heard = beatChroma(mFrameVec, start, end, mRate, mAnalyser.noiseFloor(), c, bass);
    std::optional<Chord> chord;
    if (heard) {
        const auto g = guessChord(c, bass, keyForChords());
        if (g.confidence > 0.04f) chord = g.chord;
        for (int i = 0; i < 12; ++i) { mHalfChroma[(size_t) i] += c[(size_t) i]; mHalfBass[(size_t) i] += bass[(size_t) i]; }
        mHalfHeard = true;
        // The band follows a change: when what it played on this beat was not what the player played, it changes
        // from the next beat it can (unless it has already got there)
        Chord then, now;
        const bool bandThen = mEngine.getChordAt(bar, beat, then);
        const bool bandNow = mEngine.getCurrentChord(now);
        auto same = [](const Chord& a, const Chord& b) { return a.root == b.root && a.isMinor() == b.isMinor(); };
        if (chord) {
            const bool sameFamily = (bandThen && same(then, *chord)) || (bandNow && same(now, *chord));
            const bool sure = g.confidence > 0.06f || (mPrevBeat && mPrevBeat->root == chord->root && mPrevBeat->isMinor() == chord->isMinor());
            if (!sameFamily && sure) {
                // The first beat that can still be changed: just after now (the band is playing ahead of what
                // has been analysed, by the length of the analysis)
                int nowBar = 0, nowBpb = bpb;
                juce::int64 nowBarStart = 0;
                double nowSpb = 0.0;
                if (mEngine.getTimeline(nowBar, nowBarStart, nowSpb, nowBpb)) {
                    const double nowBeat = (double) (mEngine.getClock() + (juce::int64) (0.03 * mRate) - nowBarStart) / nowSpb;
                    int b = nowBar, k = (int) std::ceil(nowBeat);
                    if (k <= beat && b == bar) k = beat + 1;
                    while (k >= bpb) { k -= bpb; ++b; }
                    mEngine.requestChordChange(b, (double) k, *chord);
                    if (k == 0) { BarChords bc; bc.a = bc.b = *chord; mEngine.setPrediction(b, bc); }
                }
            }
            mEngine.setHeardChord(*chord);
        }
    }
    mPrevBeat = chord;
    static const bool debug = juce::SystemStats::getEnvironmentVariable("DRUMBUDDY_DEBUG", {}).isNotEmpty();
    if (debug) std::cerr << "beat bar " << bar << " beat " << beat << " clocks " << start << "-" << end
                         << " heard " << (chord ? chord->symbol() : juce::String("-")) << std::endl;

    // Each half bar: to the follower (the chord of the half as a whole), and then the prediction of the next bar
    const bool endOfHalf = beat == bpb / 2 - 1 || beat == bpb - 1;
    if (endOfHalf) {
        std::optional<Chord> half;
        if (mHalfHeard) {
            mKeys.add(mHalfChroma, 1.0f);
            const auto g = guessChord(mHalfChroma, mHalfBass, keyForChords());
            if (g.confidence > 0.02f) half = g.chord;
        }
        mFollower.halfHeard(bar, beat == bpb - 1 ? 1 : 0, half);
        mHalfChroma.fill(0.0f);
        mHalfBass.fill(0.0f);
        mHalfHeard = false;
    }
    // After the third beat (in time for the next bar), and at the end of the bar (for the bar after)
    if (beat == bpb - 2 || beat == bpb - 1)
        if (auto p = mFollower.predict(bar + 1)) mEngine.setPrediction(bar + 1, *p);
    if (beat == bpb - 1)
        if (auto p = mFollower.predict(bar + 2)) mEngine.setPrediction(bar + 2, *p);
    // With no key chosen, the band ends on the key it has heard
    if (!mChosenKey) if (auto k = heardKey()) if (k->toIndex() != mEngine.getKey().toIndex()) mEngine.setKey(*k);
}

} // namespace drumbuddy
