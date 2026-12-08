// SPDX-License-Identifier: GPL-3.0-or-later

#include "DrumEngine.h"

namespace drumbuddy {

static constexpr double kEarly = 0.12;   // beats before a bar line that may belong to the next bar

DrumEngine::DrumEngine() {
    mRandom.setSeedRandomly();
    updateHarmony();
    // The band's balance against the drums (measured: bass a few dB under the drums, piano and horns lower)
    mBandVoices.setGain(Inst::bass, 0.8f);          // each bass about 4 dB under the drums
    mBandVoices.setGain(Inst::bassPicked, 0.54f);
    mBandVoices.setGain(Inst::bassUpright, 0.62f);
    mBandVoices.setGain(Inst::piano, 0.3f);
    for (auto i : { Inst::trumpet, Inst::trumpetStab, Inst::trombone, Inst::tromboneStab, Inst::sax }) mBandVoices.setGain(i, 0.32f);
    for (auto i : { Inst::violins, Inst::violas, Inst::cellos, Inst::violinsPizz, Inst::cellosPizz }) mBandVoices.setGain(i, 0.38f);
    for (auto i : { Inst::flute, Inst::fluteStac, Inst::clarinet, Inst::clarinetStac }) mBandVoices.setGain(i, 0.3f);
    mBandVoices.setGain(Inst::percussion, 0.4f);
}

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

void DrumEngine::setInstruments(std::unique_ptr<InstrumentSet> set) {
    {
        const juce::SpinLock::ScopedLockType lock(mKitLock);
        mBandVoices.allNotesOff(true);
        mOldInsts = std::move(mInsts);
        mInsts = std::move(set);
        mBandVoices.setInstruments(mInsts.get());
    }
    mOldInsts.reset();
}

int DrumEngine::progressionInUse() const {
    const int choice = mProgChoice.load();
    if (choice >= 0) return juce::jmin(choice, (int) progressions().size() - 1);
    const int st = mStyleRequest.load();
    if (mLib != nullptr && juce::isPositiveAndBelow(st, (int) mLib->styles().size()))
        return usualProgressionFor(mLib->styles()[(size_t) st].key);
    return 0;
}

void DrumEngine::updateHarmony() {
    const auto& prog = progressions()[(size_t) progressionInUse()];
    const Key key = getKey();
    const auto bars = realise(key.minor ? prog.minor : prog.major, key);
    const juce::SpinLock::ScopedLockType lock(mHarmonyLock);
    mProgLen = juce::jlimit(1, (int) mProg.size(), (int) bars.size());
    for (int i = 0; i < mProgLen; ++i) mProg[(size_t) i] = bars[(size_t) i];
}

bool DrumEngine::getChordAt(int bar, int beat, Chord& c) const {
    if (bar < 0 || beat < 0 || beat > 7) return false;
    const int v = mBeatChords[(size_t) ((bar % 8) * 8 + beat)].load();
    if ((v >> 8) != bar || (v & 0xff) == 255) return false;
    c.root = (v & 0xff) / 16;
    c.quality = (Quality) ((v & 0xff) % 16);
    return true;
}

bool DrumEngine::getCurrentChord(Chord& c) const {
    const int code = mChordCode.load();
    if (code < 0 || (getState() != State::playing)) return false;
    c.root = code / 16;
    c.quality = (Quality) (code % 16);
    return true;
}

void DrumEngine::setPrediction(int bar, const BarChords& chords) {
    {
        const juce::SpinLock::ScopedLockType lock(mHarmonyLock);
        auto& slot = mPredictions[(size_t) (((bar % 8) + 8) % 8)];
        slot.bar = bar;
        slot.chords = chords;
    }
    mReplanNext.store(true);
}

void DrumEngine::requestChordChange(int bar, double beat, const Chord& c) {
    const juce::int64 packed = ((juce::int64) bar << 24) | ((juce::int64) juce::jlimit(0, 255, (int) std::lround(beat * 16)) << 8) | (c.root * 16 + (int) c.quality);
    mChangeRequest.store(packed);
}

bool DrumEngine::getTimeline(int& bar, juce::int64& barStartClock, double& spb, int& bpb) const {
    if (getState() != State::playing) return false;
    for (int tries = 0; tries < 3; ++tries) {
        bar = mTimelineBar.load();
        barStartClock = mBarStartClock.load();
        if (bar == mTimelineBar.load()) break;
    }
    spb = mSampleRate * 60.0 / mTempo.load();
    bpb = (int) beatsPerBar();
    return true;
}

int DrumEngine::recentBeatClocks(juce::int64* dest, int max) const {
    const juce::int64 n = mBeatCount.load();
    const int count = (int) juce::jmin((juce::int64) juce::jmin(max, kBeatRing - 2), n);
    for (int i = 0; i < count; ++i) dest[i] = mBeatClocks[(size_t) ((n - count + i) % kBeatRing)].load();
    return count;
}

void DrumEngine::markBarStart(juce::int64 clock) {
    mBarStartClock.store(clock);
    mTimelineBar.store(mBarNumber.load());
}

void DrumEngine::setCapture(bool on) {
    if (on && !mCapture.load()) mCapReset.store(true);
    mCapture.store(on);
}

// The input, mixed to mono and brought down to about 11 kHz (averaging, which also filters the highs away)
void DrumEngine::capture(const float* const* in, int numIn, int numSamples) {
    if (!mCapture.load() || in == nullptr || numIn <= 0) return;
    if (mCapReset.exchange(false)) {
        mCapFifo.reset();
        mDecimPos = 0;
        mDecimAcc = 0.0f;
        mCapWriteClock = mBlockClock;
        mCapClock.store(mBlockClock);
    }
    int s1, n1, s2, n2;
    mCapFifo.prepareToWrite(numSamples / mDecim + 1, s1, n1, s2, n2);
    int written = 0;
    for (int i = 0; i < numSamples; ++i) {
        float x = 0.0f;
        int used = 0;
        for (int ch = 0; ch < numIn; ++ch) if (in[ch] != nullptr) { x += in[ch][i]; ++used; }
        mDecimAcc += used > 0 ? x / (float) used : 0.0f;
        if (++mDecimPos >= mDecim) {
            const float v = mDecimAcc / (float) mDecim;
            mDecimAcc = 0.0f;
            mDecimPos = 0;
            if (written < n1) mCapBuf[(size_t) (s1 + written)] = v;
            else if (written < n1 + n2) mCapBuf[(size_t) (s2 + written - n1)] = v;
            else { mCapReset.store(true); break; }   // the reader has fallen behind: start again
            ++written;
        }
    }
    mCapFifo.finishedWrite(written);
}

int DrumEngine::readCapture(float* dest, int max, juce::int64& clockOfFirst) {
    clockOfFirst = mCapClock.load();
    int s1, n1, s2, n2;
    mCapFifo.prepareToRead(max, s1, n1, s2, n2);
    for (int i = 0; i < n1; ++i) dest[i] = mCapBuf[(size_t) (s1 + i)];
    for (int i = 0; i < n2; ++i) dest[n1 + i] = mCapBuf[(size_t) (s2 + i)];
    mCapFifo.finishedRead(n1 + n2);
    mCapClock.store(clockOfFirst + (juce::int64) (n1 + n2) * mDecim);
    return n1 + n2;
}

// The player changed chord: the band changes too, from the beat asked for, letting go of what it was holding
void DrumEngine::applyChordChange() {
    const juce::int64 req = mChangeRequest.exchange(-1);
    if (req < 0) return;
    const int bar = (int) (req >> 24);
    const double beat = ((req >> 8) & 0xff) / 16.0;
    const int c = (int) (req & 0xff);
    const Chord chord { c / 16, (Quality) (c % 16) };
    BarRef* target = mCur.barNumber == bar ? &mCur : (mNext.barNumber == bar ? &mNext : nullptr);
    if (target == nullptr || target->countIn || target->endHit || target->isFill) return;
    if (target == &mCur && beat <= mBeat + 0.02) return;   // too late
    BarRef changed = *target;
    if (beat <= 0.01) { changed.chords.a = changed.chords.b = chord; changed.chords.changeBeat = 99.0; }
    else { changed.chords.b = chord; changed.chords.a = target->chords.at(beat - 0.01); changed.chords.changeBeat = beat; }
    changed.silent = false;
    planBand(changed, &changed.chords);
    // Keep what was already planned before the change, then the new chord's notes from it on
    BandBar merged;
    for (int i = 0; i < target->band.count; ++i) if (target->band.notes[(size_t) i].beat < beat - 0.01) merged.add(target->band.notes[(size_t) i]);
    for (int i = 0; i < changed.band.count; ++i) if (changed.band.notes[(size_t) i].beat >= beat - 0.01) merged.add(changed.band.notes[(size_t) i]);
    target->band = merged;
    target->chords = changed.chords;
    target->silent = false;
    target->releaseAt = beat;
}

// The band's notes for a bar: its chords from the progression, and its parts written around the drums
void DrumEngine::planBand(BarRef& b, const BarChords* given) {
    b.band.count = 0;
    b.releaseAt = 99.0;
    const Key key = getKey();
    BarChords next;
    {
        const juce::SpinLock::ScopedTryLockType lock(mHarmonyLock);
        if (!lock.isLocked()) return;
        if (following()) {
            // What the player is expected to play: the prediction for this bar, or else the last chord heard
            const auto& p = mPredictions[(size_t) (((b.barNumber % 8) + 8) % 8)];
            const auto& pn = mPredictions[(size_t) ((((b.barNumber + 1) % 8) + 8) % 8)];
            const int heard = mHeardCode.load();
            b.silent = false;
            if (given != nullptr) b.chords = *given;
            else if (p.bar == b.barNumber) b.chords = p.chords;
            else if (heard >= 0) { b.chords.a = b.chords.b = Chord { heard / 16, (Quality) (heard % 16) }; b.chords.changeBeat = 99.0; }
            else b.silent = true;
            next = pn.bar == b.barNumber + 1 ? pn.chords : b.chords;
            next.a = next.a;   // (the first chord of the next bar, for lines that lead into it)
            if (b.silent && !b.endHit) return;
        } else {
            const int L = mProgLen;
            const int i = (((b.barNumber - 1 + mProgOffset) % L) + L) % L;
            b.chords = given != nullptr ? *given : mProg[(size_t) i];
            next = mProg[(size_t) ((i + 1) % L)];
        }
    }
    if (b.endHit) {
        // The last chord: the key's own chord (when following, the chord the player has come back to)
        Chord last { key.tonic, key.minor ? Quality::minor : Quality::major };
        if (following() && mHeardCode.load() >= 0) last = Chord { mHeardCode.load() / 16, (Quality) (mHeardCode.load() % 16) };
        if (last.quality == Quality::dom7) last.quality = Quality::major;
        b.chords.a = b.chords.b = last;
        b.chords.changeBeat = 99.0;
    }
    if (b.countIn || !bandOn()) return;
    const Style* s = currentStyle();
    Band::Context c;
    c.drums = b.bar;
    c.isFill = b.isFill;
    c.crashOnOne = b.crashOnOne;
    c.endHit = b.endHit;
    c.chords = b.chords;
    c.nextChord = next.a;
    c.family = Band::familyOf(s != nullptr ? s->key : juce::String("rock"));
    c.swing = s != nullptr && (s->swing || c.family == Band::Family::blues);
    c.busy = mBusy.load();
    c.beatsPerBar = s != nullptr ? (double) s->beatsPerBar : 4.0;
    c.tempo = mTempo.load();
    c.phraseLength = mProgLen;
    c.barInPhrase = (((b.barNumber - 1 + mProgOffset) % mProgLen) + mProgLen) % mProgLen;
    for (int p = 0; p < kNumParts; ++p) c.parts[(size_t) p] = mParts[(size_t) p].load();
    switch (mBassSound.load()) {
        case 1: c.bassInst = Inst::bass; break;
        case 2: c.bassInst = Inst::bassPicked; break;
        case 3: c.bassInst = Inst::bassUpright; break;
        default: {   // the style's choice: upright for swing and New Orleans, picked for rock and punk
            const juce::String k = s != nullptr ? s->key : juce::String("rock");
            c.bassInst = (k == "swing" || k == "neworleans") ? Inst::bassUpright
                       : (k == "rock" || k == "punk") ? Inst::bassPicked : Inst::bass;
        }
    }
    mBand.planBar(c, b.band);
}

void DrumEngine::prepare(double sampleRate) {
    mSampleRate = sampleRate;
    mBandVoices.prepare(sampleRate);
    mDecim = juce::jmax(1, (int) std::lround(sampleRate / 11025.0));
    mCapReset.store(true);
    mHop = juce::jmax(64, (int) std::lround(sampleRate * 0.01));
    mHopPos = 0;
    mHopEnergy = 0.0;
}

void DrumEngine::setTempo(double bpm) { mTempo.store(juce::jlimit(30.0, 300.0, bpm)); }

void DrumEngine::start() { mStartRequest.store(1); }

void DrumEngine::startAt(juce::int64 clock, double bpm, double beatInBar) {
    setTempo(bpm);
    mStartClock.store(clock);
    mStartBeat.store(beatInBar);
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

DrumEngine::BarRef DrumEngine::chooseNextBar(bool allowFill, int barNumber) {
    BarRef b;
    b.barNumber = barNumber;
    const Style* s = currentStyle();
    if (s == nullptr) return b;
    // Automatic fills every 4, 8 or 16 bars; with the band, at the end of the progression instead
    const int every = mAutoFill.load();
    int period = every;
    if (every > 0 && bandOn() && mProgLen > 1) period = mProgLen * juce::jmax(1, (int) std::lround((double) every / mProgLen));
    const bool autoFill = period > 0 && barNumber > 1 && (barNumber - 1 + mProgOffset + 1) % period == 0;
    const bool fillNow = allowFill && (mFillRequest.exchange(false) || autoFill);
    if (fillNow)
        if (const Groove* f = pickFill(*s)) {
            b.bar = &f->bars.back();
            b.isFill = true;
            mCrashNext = true;   // a crash on the one after a fill
            ++mGrooveBar;
            planBand(b);
            return b;
        }
    if (mGroove == nullptr || mGrooveBar >= (int) mGroove->bars.size()) pickGroove(*s);
    if (mGroove == nullptr) return b;
    b.bar = &mGroove->bars[(size_t) mGrooveBar++];
    if (mCrashNext) { b.crashOnOne = true; mCrashNext = false; }
    planBand(b);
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
    mProgOffset = 0;
    mBand.reset();
    mNudgeDone = mNudgeRequested.load();   // nothing left over from before
    if (withCountIn) {
        mCur = BarRef();
        mCur.countIn = true;
        mState.store((int) State::countIn);
    } else {
        mCrashNext = true;
        mCur = chooseNextBar(false, 1);
        mBarNumber.store(1);
        mState.store((int) State::playing);
    }
    mCrashNext = mCrashNext || withCountIn;
    mNext = chooseNextBar(false, withCountIn ? 1 : 2);
    if (withCountIn) { mNext.crashOnOne = true; mCrashNext = false; planBand(mNext); }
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
    mNext = mEnding ? BarRef() : chooseNextBar(true, mBarNumber.load() + 1);
}

// Hits of bar b with from <= beat + shift < to, at their sample positions
void DrumEngine::playHits(const BarRef& b, double from, double to, double shift, int sampleStart, double spb) {
    auto hitAt = [&](double beat, Piece p, int vel) {
        const double t = beat + shift;
        if (t >= from && t < to) mVoices.trigger(p, vel, sampleStart + (int) std::floor((t - from) * spb));
    };
    if (shift == 0.0)
        for (int i = 0; i < b.band.count; ++i) {
            const auto& n = b.band.notes[(size_t) i];
            if (n.beat >= from && n.beat < to)
                mBandVoices.noteOn(n.inst, n.note, n.velocity, sampleStart + (int) std::floor((n.beat - from) * spb),
                                   (int) (n.length * spb), n.pan);
        }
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
        mBandVoices.allNotesOff(false);
    }
    if (const int req = mStartRequest.exchange(0)) {
        if (req == 2) mState.store((int) State::waiting);
        else { beginPlaying(mCountIn.load()); markBarStart(mClock.load()); }
    }

    const juce::int64 clock = mClock.load();
    mBlockClock = clock;
    capture(in, numIn, numSamples);
    int pos = 0;
    if (mState.load() == (int) State::waiting) {
        const juce::int64 startAt = mStartClock.load();
        if (startAt >= clock + numSamples) pos = numSamples;   // not yet
        else {
            pos = (int) juce::jmax((juce::int64) 0, startAt - clock);
            beginPlaying(false);
            // Coming in part way through the bar: from that beat, as if the bar had started that many beats earlier
            const double startBeat = juce::jlimit(0.0, beatsPerBar() - 1.0, mStartBeat.exchange(0.0));
            mBeat = startBeat;
            markBarStart(clock + pos - (juce::int64) std::llround(startBeat * mSampleRate * 60.0 / mTempo.load()));
        }
    }

    if (mEndRequest.exchange(false) && (mState.load() == (int) State::playing || mState.load() == (int) State::countIn)) {
        mNext = BarRef();
        mNext.endHit = true;   // the rest of this bar, then the last hit on the one
        mNext.barNumber = mBarNumber.load() + 1;
        planBand(mNext);
    }

    runBars(pos, numSamples, true);

    mVoices.render(outBuf, 0, numSamples);
    mBandVoices.render(outBuf, 0, numSamples);
    limit(outBuf, numSamples);
    mClock.store(clock + numSamples);
}

double DrumEngine::beatsPerBar() const {
    const Style* s = currentStyle();
    return s != nullptr ? (double) s->beatsPerBar : 4.0;
}

// Plays from sample pos to the end of the block, a bar at a time
void DrumEngine::runBars(int pos, int numSamples, bool allowNudge) {
    const double bpb = beatsPerBar();
    if (mState.load() == (int) State::playing || mState.load() == (int) State::countIn) {
        // New expectations from the listener: the next bar is planned again if there is still time
        if (mReplanNext.exchange(false) && !mNext.countIn && !mNext.endHit && !mNext.isFill && mBeat < bpb - kEarly - 0.05)
            planBand(mNext);
        applyChordChange();
    }
    while (pos < numSamples && (mState.load() == (int) State::playing || mState.load() == (int) State::countIn)) {
        const double baseSpb = mSampleRate * 60.0 / mTempo.load();
        // Following the player: a nudge is played off by running up to 6% faster or slower for a moment
        double adj = 0.0;
        if (allowNudge && mState.load() == (int) State::playing)
            adj = juce::jlimit(-0.06, 0.06, mNudgeRequested.load() - mNudgeDone);
        else mNudgeDone = mNudgeRequested.load();
        const double spb = baseSpb / (1.0 + adj);
        // A fill asked for during this bar replaces the next bar, if there is still time before it
        if (mFillRequest.load() && !mNext.isFill && !mNext.endHit && !mNext.countIn && mBeat < bpb - kEarly - 0.05) {
            BarRef f = chooseNextBar(true, mBarNumber.load() + 1);
            if (f.isFill) mNext = f;
        }
        const double beatsLeft = bpb - mBeat;
        const int toBarEnd = juce::jmax(1, (int) std::ceil(beatsLeft * spb - 1e-9));
        const int chunk = juce::jmin(numSamples - pos, toBarEnd);
        const double to = mBeat + chunk / spb;
        if (mCur.releaseAt >= mBeat && mCur.releaseAt < to) { mBandVoices.allNotesOff(false); mCur.releaseAt = 99.0; }
        playHits(mCur, mBeat, to, 0.0, pos, spb);
        playHits(mNext, mBeat, to, bpb, pos, spb);   // the next bar's hits played just before its first beat
        if (!mCur.countIn) {
            const Chord& ch = mCur.chords.at(mBeat);
            const int code = mCur.silent ? 255 : ch.root * 16 + (int) ch.quality;
            mChordCode.store(mCur.silent ? -1 : code);
            const int beatIndex = juce::jlimit(0, 7, (int) mBeat);
            mBeatChords[(size_t) ((mCur.barNumber % 8) * 8 + beatIndex)].store((mCur.barNumber << 8) | code);
        }
        // The clock of each beat that starts in this chunk (for following the player)
        if (!mCur.countIn)
            for (double k = std::ceil(mBeat - 1e-9); k < to - 1e-9; k += 1.0) {
                const juce::int64 n = mBeatCount.load();
                mBeatClocks[(size_t) (n % kBeatRing)].store(mBlockClock + pos + (juce::int64) std::llround((k - mBeat) * spb));
                mBeatCount.store(n + 1);
            }
        mNudgeDone += chunk / spb - chunk / baseSpb;
        mBeat = to;
        pos += chunk;
        if (chunk == toBarEnd) {
            advanceBar();
            markBarStart(mBlockClock + pos);
            mHostBarStart += bpb;
            if (mState.load() == (int) State::stopped) break;
        }
    }
}

// The progression lines up with the host's bars: bar 1 of the project is its first chord
void DrumEngine::alignToHostBar(double barStart, double bpb) {
    const int hostBar = (int) std::lround(barStart / bpb);
    mProgOffset = hostBar - (mBarNumber.load() - 1);
    planBand(mCur);
    planBand(mNext);
}

// ─── In a DAW (the plugin) ─────────────────────────────────────────────────
// The drums play while the host plays, locked to its bars: they start with the transport (a crash if that is
// on a bar line), follow its tempo, and find their place again after a loop or a jump.
void DrumEngine::processHost(const float* const* in, int numIn, float* const* out, int numOut, int numSamples, const HostPosition& hp) {
    mBlockClock = mClock.load();
    capture(in, numIn, numSamples);   // before the output is written: in and out may share buffers
    // How loud the player is (for waiting): the loudest sample of the block
    float inPeak = 0.0f;
    if (in != nullptr) for (int ch = 0; ch < numIn; ++ch) if (in[ch] != nullptr) inPeak = juce::jmax(inPeak, juce::FloatVectorOperations::findMaximum(in[ch], numSamples), -juce::FloatVectorOperations::findMinimum(in[ch], numSamples));
    juce::AudioBuffer<float> outBuf(const_cast<float**>(out), numOut, numSamples);
    outBuf.clear();
    const juce::SpinLock::ScopedTryLockType lock(mKitLock);
    if (!lock.isLocked()) { mClock.store(mClock.load() + numSamples); return; }

    if (!hp.playing) {
        mWaiting.store(false);
        mStartAtPpq = -1.0;
        mHeardBlocks = 0;
        if (mHostPlaying) {
            mHostPlaying = false;
            mState.store((int) State::stopped);
            mVoices.allNotesOff(false);
            mBandVoices.allNotesOff(false);
        }
    } else {
        setTempo(hp.bpm);
        const double bpb = beatsPerBar();
        const double barStart = hp.barStartPpq >= 0.0 && hp.ppq >= hp.barStartPpq && hp.ppq - hp.barStartPpq < bpb + 0.01
                                    ? hp.barStartPpq
                                    : std::floor(hp.ppq / bpb + 1e-9) * bpb;
        const double hostBeat = juce::jlimit(0.0, bpb - 1e-6, hp.ppq - barStart);
        if (!mHostPlaying && mWaitForPlayer.load()) {
            // Waiting for the player: silence until they play, then everyone comes in on the project's next beat
            mWaiting.store(true);
            if (mStartAtPpq < 0.0) {
                mHeardBlocks = inPeak > 0.02f ? mHeardBlocks + 1 : 0;
                if (mHeardBlocks * numSamples > (int) (0.04 * mSampleRate))
                    mStartAtPpq = std::floor(hp.ppq + 1e-9) + 1.0;
            }
            if (mStartAtPpq >= 0.0 && hp.ppq >= mStartAtPpq - 1e-6) mWaiting.store(false);
        }
        if (!mHostPlaying && !mWaiting.load()) {
            mHostPlaying = true;
            beginPlaying(false);
            mBeat = hostBeat;
            mHostBarStart = barStart;
            alignToHostBar(barStart, bpb);
            markBarStart(mBlockClock - (juce::int64) (hostBeat * mSampleRate * 60.0 / hp.bpm));
        } else if (!mHostPlaying) {
            // still waiting
        } else if (mState.load() == (int) State::playing) {
            const bool slightlyAhead = std::abs(barStart + bpb - mHostBarStart) < 1e-3 && mBeat < 0.05 && hostBeat > bpb - 0.05;
            if (slightlyAhead) {
                // this block finishes the host's bar that we have just ended: nothing to do
            } else if (std::abs(barStart - mHostBarStart) > 1e-3) {   // a new bar we had not reached, a loop or a jump
                const bool justNext = std::abs(barStart - (mHostBarStart + bpb)) < 1e-3 && mBeat > bpb - 0.05;
                if (!justNext) { mVoices.allNotesOff(false); mBandVoices.allNotesOff(false); }
                advanceBar();
                mHostBarStart = barStart;
                mBeat = hostBeat;
                if (!justNext) alignToHostBar(barStart, bpb);
                markBarStart(mBlockClock - (juce::int64) (hostBeat * mSampleRate * 60.0 / hp.bpm));
            } else if (std::abs(hostBeat - mBeat) > 0.02) {
                mBeat = hostBeat;   // drifted or moved within the bar
            }
        }
        if (mEndRequest.exchange(false) && mState.load() == (int) State::playing) {
            mNext = BarRef();
            mNext.endHit = true;
            mNext.barNumber = mBarNumber.load() + 1;
            planBand(mNext);
        }
        runBars(0, numSamples, false);
    }

    mVoices.render(outBuf, 0, numSamples);
    mBandVoices.render(outBuf, 0, numSamples);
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
