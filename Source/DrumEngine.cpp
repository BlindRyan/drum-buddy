// SPDX-License-Identifier: GPL-3.0-or-later

#include "DrumEngine.h"

namespace drumbuddy {

static constexpr double kEarly = 0.12;   // beats before a bar line that may belong to the next bar

DrumEngine::DrumEngine() { mRandom.setSeedRandomly(); }

void DrumEngine::setKit(std::unique_ptr<DrumKit> kit) {
    {
        const juce::SpinLock::ScopedLockType lock(mKitLock);
        mVoices.allNotesOff(true);
        mOldKit = std::move(mKit);
        mKit = std::move(kit);
        mVoices.setKit(mKit.get());
    }
    mOldKit.reset();   // freed here, outside the audio thread
}

void DrumEngine::prepare(double sampleRate) {
    mSampleRate = sampleRate;
    mHop = juce::jmax(64, (int) std::lround(sampleRate * 0.01));
    mHopPos = 0;
    mHopEnergy = 0.0;
}

void DrumEngine::setTempo(double bpm) { mTempo.store(juce::jlimit(30.0, 300.0, bpm)); }

void DrumEngine::start() { mStartRequest.store(1); }

void DrumEngine::startAt(juce::int64 clock, double bpm) {
    setTempo(bpm);
    mStartClock.store(clock);
    mStartRequest.store(2);
}

void DrumEngine::stop() { mStopRequest.store(true); }

const Style* DrumEngine::currentStyle() const {
    if (mLib == nullptr || mLib->styles().empty()) return nullptr;
    const int i = juce::jlimit(0, (int) mLib->styles().size() - 1, mStyle.load());
    return &mLib->styles()[(size_t) i];
}

// ─── Choosing what to play ──────────────────────────────────────────────────
// The grooves whose drummers played closest to this tempo (and as busy as asked) sound most natural
void DrumEngine::pickGroove(const Style& s) {
    const double tempo = mTempo.load();
    const int busy = mBusy.load();
    const Groove* best[3] = { nullptr, nullptr, nullptr };
    double bestCost[3] = { 1e9, 1e9, 1e9 };
    for (int pass = 0; pass < 2 && best[0] == nullptr; ++pass)
        for (const auto& g : s.grooves) {
            if (pass == 0 && g.busy != busy) continue;
            double cost = std::abs(std::log((double) g.bpm / tempo));
            if (&g == mGroove) cost += 0.15;   // something different next, unless nothing else fits
            for (int k = 0; k < 3; ++k)
                if (cost < bestCost[k]) {
                    for (int m = 2; m > k; --m) { best[m] = best[m - 1]; bestCost[m] = bestCost[m - 1]; }
                    best[k] = &g; bestCost[k] = cost;
                    break;
                }
        }
    int n = 0;
    for (int k = 0; k < 3; ++k)
        if (best[k] != nullptr && bestCost[k] < bestCost[0] + 0.12) n = k + 1;   // only those nearly as close
    mGroove = n > 0 ? best[mRandom.nextInt(n)] : (s.grooves.empty() ? nullptr : &s.grooves.front());
    mGrooveBar = 0;
}

const Groove* DrumEngine::pickFill(const Style& s) {
    if (s.fills.empty()) return nullptr;
    const double tempo = mTempo.load();
    const Groove* best[4] = {};
    double cost[4] = { 1e9, 1e9, 1e9, 1e9 };
    for (const auto& f : s.fills) {
        const double c = std::abs(std::log((double) f.bpm / tempo)) + mRandom.nextDouble() * 0.05;
        for (int k = 0; k < 4; ++k)
            if (c < cost[k]) {
                for (int m = 3; m > k; --m) { best[m] = best[m - 1]; cost[m] = cost[m - 1]; }
                best[k] = &f; cost[k] = c;
                break;
            }
    }
    int n = 0;
    for (int k = 0; k < 4; ++k) if (best[k] != nullptr) n = k + 1;
    return best[mRandom.nextInt(juce::jmax(1, n))];
}

DrumEngine::BarRef DrumEngine::chooseNextBar(bool allowFill) {
    BarRef b;
    const Style* s = currentStyle();
    if (s == nullptr) return b;
    const int every = mAutoFill.load();
    const bool fillNow = allowFill && (mFillRequest.exchange(false) || (every > 0 && (mBarsPlayed + 2) % every == 0));
    if (fillNow)
        if (const Groove* f = pickFill(*s)) {
            b.bar = &f->bars.back();
            b.isFill = true;
            mCrashNext = true;   // a crash on the one after a fill
            ++mGrooveBar;
            return b;
        }
    if (mGroove == nullptr || mGrooveBar >= (int) mGroove->bars.size()) pickGroove(*s);
    if (mGroove == nullptr) return b;
    b.bar = &mGroove->bars[(size_t) mGrooveBar++];
    if (mCrashNext) { b.crashOnOne = true; mCrashNext = false; }
    return b;
}

void DrumEngine::beginPlaying(bool withCountIn) {
    mStyle.store(mStyleRequest.load());
    mPlayingStyle = mStyle.load();
    mGroove = nullptr;
    mBarsPlayed = 0;
    mBeat = 0.0;
    mEnding = false;
    mFillRequest.store(false);
    mEndRequest.store(false);
    mBarNumber.store(0);
    if (withCountIn) {
        mCur = BarRef();
        mCur.countIn = true;
        mState.store((int) State::countIn);
    } else {
        mCrashNext = true;
        mCur = chooseNextBar(false);
        mBarNumber.store(1);
        mState.store((int) State::playing);
    }
    mCrashNext = mCrashNext || withCountIn;
    mNext = chooseNextBar(false);
    if (withCountIn) { mNext.crashOnOne = true; mCrashNext = false; }
}

void DrumEngine::advanceBar() {
    mBeat = 0.0;
    if (mState.load() == (int) State::countIn) {
        mState.store((int) State::playing);
    } else {
        ++mBarsPlayed;
    }
    if (mEnding) {   // the bar with the last hit has been played
        mState.store((int) State::stopped);
        mCur = mNext = BarRef();
        return;
    }
    mCur = mNext;
    mBarNumber.store(mBarNumber.load() + 1);
    if (mCur.endHit) mEnding = true;
    // A style change takes effect from the bar after this one
    if (mStyleRequest.load() != mPlayingStyle) {
        mStyle.store(mStyleRequest.load());
        mPlayingStyle = mStyle.load();
        mGroove = nullptr;
    }
    mNext = mEnding ? BarRef() : chooseNextBar(true);
}

// Hits of bar b with from <= beat + shift < to, at their sample positions
void DrumEngine::playHits(const BarRef& b, double from, double to, double shift, int sampleStart, double spb) {
    auto hitAt = [&](double beat, Piece p, int vel) {
        const double t = beat + shift;
        if (t >= from && t < to) mVoices.trigger(p, vel, sampleStart + (int) std::floor((t - from) * spb));
    };
    if (b.countIn) {
        if (shift == 0.0)   // the count: four hi-hat clicks, the first a little louder
            for (int i = 0; i < 4; ++i) hitAt((double) i, Piece::hh_closed, i == 0 ? 112 : 96);
        return;
    }
    if (b.endHit) {
        if (shift == 0.0) { hitAt(0.0, Piece::crash, 118); hitAt(0.0, Piece::kick, 115); hitAt(0.0, Piece::crash2, 100); }
        return;
    }
    if (b.bar == nullptr) return;
    bool crashPlayed = false;
    for (const auto& h : b.bar->hits) {
        if (shift == 0.0 && h.beat < 0.0) continue;        // played at the end of the bar before
        if (shift != 0.0 && h.beat >= 0.0) break;           // only the early hits of the next bar
        if (h.piece == Piece::crash || h.piece == Piece::crash2) if (h.beat < 0.25) crashPlayed = true;
        hitAt(h.beat, h.piece, h.velocity);
    }
    if (b.crashOnOne && shift == 0.0 && !crashPlayed) hitAt(0.0, Piece::crash, 108);
}

// ─── Audio ──────────────────────────────────────────────────────────────────
void DrumEngine::process(const float* const* in, int numIn, float* const* out, int numOut, int numSamples) {
    juce::AudioBuffer<float> outBuf(const_cast<float**>(out), numOut, numSamples);
    outBuf.clear();
    if (mMonitor.load())
        for (int ch = 0; ch < numOut; ++ch)
            if (numIn > 0 && in[juce::jmin(ch, numIn - 1)] != nullptr)
                outBuf.addFrom(ch, 0, in[juce::jmin(ch, numIn - 1)], numSamples);
    if (mListening.load()) analyseInput(in, numIn, numSamples);

    const juce::SpinLock::ScopedTryLockType lock(mKitLock);
    if (!lock.isLocked()) { mClock.store(mClock.load() + numSamples); return; }

    if (mStopRequest.exchange(false)) {
        mStartRequest.store(0);
        mState.store((int) State::stopped);
        mVoices.allNotesOff(false);
    }
    if (const int req = mStartRequest.exchange(0)) {
        if (req == 2) mState.store((int) State::waiting);
        else beginPlaying(mCountIn.load());
    }

    const juce::int64 clock = mClock.load();
    int pos = 0;
    if (mState.load() == (int) State::waiting) {
        const juce::int64 startAt = mStartClock.load();
        if (startAt >= clock + numSamples) pos = numSamples;   // not yet
        else { pos = (int) juce::jmax((juce::int64) 0, startAt - clock); beginPlaying(false); }
    }

    if (mEndRequest.exchange(false) && (mState.load() == (int) State::playing || mState.load() == (int) State::countIn)) {
        mNext = BarRef();
        mNext.endHit = true;   // the rest of this bar, then the last hit on the one
    }

    runBars(pos, numSamples);

    mVoices.render(outBuf, 0, numSamples);
    limit(outBuf, numSamples);
    mClock.store(clock + numSamples);
}

double DrumEngine::beatsPerBar() const {
    const Style* s = currentStyle();
    return s != nullptr ? (double) s->beatsPerBar : 4.0;
}

// Plays from sample pos to the end of the block, a bar at a time
void DrumEngine::runBars(int pos, int numSamples) {
    const double bpb = beatsPerBar();
    while (pos < numSamples && (mState.load() == (int) State::playing || mState.load() == (int) State::countIn)) {
        const double spb = mSampleRate * 60.0 / mTempo.load();
        // A fill asked for during this bar replaces the next bar, if there is still time before it
        if (mFillRequest.load() && !mNext.isFill && !mNext.endHit && !mNext.countIn && mBeat < bpb - kEarly - 0.05) {
            BarRef f = chooseNextBar(true);
            if (f.isFill) mNext = f;
        }
        const double beatsLeft = bpb - mBeat;
        const int toBarEnd = juce::jmax(1, (int) std::ceil(beatsLeft * spb - 1e-9));
        const int chunk = juce::jmin(numSamples - pos, toBarEnd);
        const double to = mBeat + chunk / spb;
        playHits(mCur, mBeat, to, 0.0, pos, spb);
        playHits(mNext, mBeat, to, bpb, pos, spb);   // the next bar's hits played just before its first beat
        mBeat = to;
        pos += chunk;
        if (chunk == toBarEnd) {
            advanceBar();
            mHostBarStart += bpb;
            if (mState.load() == (int) State::stopped) break;
        }
    }
}

// ─── In a DAW (the plugin) ─────────────────────────────────────────────────
// The drums play while the host plays, locked to its bars: they start with the transport (a crash if that is
// on a bar line), follow its tempo, and find their place again after a loop or a jump.
void DrumEngine::processHost(float* const* out, int numOut, int numSamples, const HostPosition& hp) {
    juce::AudioBuffer<float> outBuf(const_cast<float**>(out), numOut, numSamples);
    outBuf.clear();
    const juce::SpinLock::ScopedTryLockType lock(mKitLock);
    if (!lock.isLocked()) return;

    if (!hp.playing) {
        if (mHostPlaying) {
            mHostPlaying = false;
            mState.store((int) State::stopped);
            mVoices.allNotesOff(false);
        }
    } else {
        setTempo(hp.bpm);
        const double bpb = beatsPerBar();
        const double barStart = hp.barStartPpq >= 0.0 && hp.ppq >= hp.barStartPpq && hp.ppq - hp.barStartPpq < bpb + 0.01
                                    ? hp.barStartPpq
                                    : std::floor(hp.ppq / bpb + 1e-9) * bpb;
        const double hostBeat = juce::jlimit(0.0, bpb - 1e-6, hp.ppq - barStart);
        if (!mHostPlaying) {
            mHostPlaying = true;
            beginPlaying(false);
            mBeat = hostBeat;
            mHostBarStart = barStart;
        } else if (mState.load() == (int) State::playing) {
            const bool slightlyAhead = std::abs(barStart + bpb - mHostBarStart) < 1e-3 && mBeat < 0.05 && hostBeat > bpb - 0.05;
            if (slightlyAhead) {
                // this block finishes the host's bar that we have just ended: nothing to do
            } else if (std::abs(barStart - mHostBarStart) > 1e-3) {   // a new bar we had not reached, a loop or a jump
                const bool justNext = std::abs(barStart - (mHostBarStart + bpb)) < 1e-3 && mBeat > bpb - 0.05;
                if (!justNext) mVoices.allNotesOff(false);
                advanceBar();
                mHostBarStart = barStart;
                mBeat = hostBeat;
            } else if (std::abs(hostBeat - mBeat) > 0.02) {
                mBeat = hostBeat;   // drifted or moved within the bar
            }
        }
        if (mEndRequest.exchange(false) && mState.load() == (int) State::playing) {
            mNext = BarRef();
            mNext.endHit = true;
        }
        runBars(0, numSamples);
    }

    mVoices.render(outBuf, 0, numSamples);
    limit(outBuf, numSamples);
    mClock.store(mClock.load() + numSamples);
}

// Keeps loud moments (a crash on a kick and snare) from clipping: the level is turned down at once when a peak
// would pass -1 dB, and back up over about a tenth of a second
void DrumEngine::limit(juce::AudioBuffer<float>& b, int n) {
    const float ceiling = 0.89f;
    const float release = 1.0f - std::exp(-1.0f / (0.1f * (float) mSampleRate));
    const int chans = b.getNumChannels();
    for (int i = 0; i < n; ++i) {
        float peak = 0.0f;
        for (int ch = 0; ch < chans; ++ch) peak = juce::jmax(peak, std::abs(b.getSample(ch, i)));
        const float want = peak * mLimitGain > ceiling ? ceiling / peak : 1.0f;
        mLimitGain = want < mLimitGain ? want : mLimitGain + (want - mLimitGain) * release;
        for (int ch = 0; ch < chans; ++ch) b.setSample(ch, i, b.getSample(ch, i) * mLimitGain);
    }
}

// ─── Listening ──────────────────────────────────────────────────────────────
// One frame every 10 ms: how loud the input is, and how sharply it got louder (a strum, a pick attack).
// The energy is of the signal's first difference, which stresses attacks over held notes.
void DrumEngine::analyseInput(const float* const* in, int numIn, int numSamples) {
    const juce::int64 clock = mClock.load();
    for (int i = 0; i < numSamples; ++i) {
        float x = 0.0f;
        int used = 0;
        for (int ch = 0; ch < numIn; ++ch)
            if (in[ch] != nullptr) { x += in[ch][i]; ++used; }
        if (used > 1) x /= (float) used;
        const float d = x - mPrevSample;
        mPrevSample = x;
        mHopEnergy += (double) d * d;
        if (++mHopPos >= mHop) {
            const double e = mHopEnergy / mHop;
            const double logE = std::log10(e + 1e-12);
            Frame f;
            f.clock = clock + i - mHop / 2;
            f.onset = (float) juce::jmax(0.0, logE - mPrevLogE);
            f.levelDb = (float) (10.0 * logE);
            mPrevLogE = logE;
            mHopPos = 0;
            mHopEnergy = 0.0;
            int s1, n1, s2, n2;
            mFifo.prepareToWrite(1, s1, n1, s2, n2);
            if (n1 > 0) mFrames[(size_t) s1] = f;
            else if (n2 > 0) mFrames[(size_t) s2] = f;
            mFifo.finishedWrite(n1 + n2);
        }
    }
}

int DrumEngine::readFrames(Frame* dest, int max) {
    int s1, n1, s2, n2;
    mFifo.prepareToRead(max, s1, n1, s2, n2);
    for (int i = 0; i < n1; ++i) dest[i] = mFrames[(size_t) (s1 + i)];
    for (int i = 0; i < n2; ++i) dest[n1 + i] = mFrames[(size_t) (s2 + i)];
    mFifo.finishedRead(n1 + n2);
    return n1 + n2;
}

void DrumEngine::renderOffline(juce::AudioBuffer<float>& out) {
    const int block = 256;
    juce::AudioBuffer<float> tmp(2, block);
    for (int pos = 0; pos < out.getNumSamples(); pos += block) {
        const int n = juce::jmin(block, out.getNumSamples() - pos);
        float* chans[2] = { tmp.getWritePointer(0), tmp.getWritePointer(1) };
        process(nullptr, 0, chans, 2, n);
        for (int ch = 0; ch < 2; ++ch) out.copyFrom(ch, pos, tmp, ch, 0, n);
    }
}

} // namespace drumbuddy
