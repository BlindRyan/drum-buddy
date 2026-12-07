// SPDX-License-Identifier: GPL-3.0-or-later
// 1 Man Band: the drummer. Plays the grooves of a style at the chosen tempo, with count-in, fills and an
// ending, and passes what it hears on the input to the tempo listener.

#pragma once

#include "DrumKit.h"
#include "Grooves.h"
#include "Band.h"
#include <atomic>

namespace drumbuddy {

class DrumEngine {
public:
    enum class State : int { stopped, waiting, countIn, playing };

    DrumEngine();

    // Setup (message thread, before or between audio callbacks)
    void setLibrary(const GrooveLibrary* lib) { mLib = lib; updateHarmony(); }
    void setKit(std::unique_ptr<DrumKit> kit);   // swaps safely while audio runs
    DrumKit* getKit() const { return mKit.get(); }
    void prepare(double sampleRate);

    // Audio thread
    void process(const float* const* in, int numIn, float* const* out, int numOut, int numSamples);

    // Controls (any thread)
    void setTempo(double bpm);
    double getTempo() const { return mTempo.load(); }
    void setStyle(int index) { mStyleRequest.store(index); updateHarmony(); }
    int getStyle() const { return mStyle.load(); }
    void setBusy(int b) { mBusy.store(juce::jlimit(0, 2, b)); }
    void setAutoFill(int everyBars) { mAutoFill.store(juce::jmax(0, everyBars)); }
    void setCountIn(bool b) { mCountIn.store(b); }
    void setVolume(float gain) { mVoices.setGain(gain); }
    void setMonitorInput(bool b) { mMonitor.store(b); }

    // The band (message thread)
    void setInstruments(std::unique_ptr<InstrumentSet> set);   // swaps safely while audio runs
    void setPart(Part p, bool on) { mParts[(size_t) p].store(on); }
    bool getPart(Part p) const { return mParts[(size_t) p].load(); }
    void setKey(const Key& k) { mKeyIndex.store(k.toIndex()); updateHarmony(); }
    Key getKey() const { return Key::fromIndex(mKeyIndex.load()); }
    void setProgression(int index) { mProgChoice.store(index); updateHarmony(); }   // -1: the style's usual one
    int getProgression() const { return mProgChoice.load(); }
    int progressionInUse() const;
    void setBandVolume(float gain) { mBandVoices.setMaster(gain); }
    // The bass: 0 the style's choice, 1 fingered, 2 picked, 3 upright
    void setBassSound(int s) { mBassSound.store(juce::jlimit(0, 3, s)); }
    int getBassSound() const { return mBassSound.load(); }
    static juce::StringArray bassSoundNames() { return { "The style's choice", "Fingered (electric)", "Picked (electric)", "Upright (double bass)" }; }
    bool getCurrentChord(Chord& c) const;   // while playing

    void start();                                   // count-in first if it is on
    void startAt(juce::int64 clock, double bpm);    // the first bar starts exactly at that sample (listen mode)
    void stop();                                    // at once, with a short fade
    void requestFill() { mFillRequest.store(true); }
    void requestEnding() { mEndRequest.store(true); }

    State getState() const { return (State) mState.load(); }
    int getBar() const { return mBarNumber.load(); }   // 1 = the first bar after the count-in
    juce::int64 getClock() const { return mClock.load(); }
    double getSampleRate() const { return mSampleRate; }

    // What the input heard, for the tempo listener: one frame every 10 ms
    struct Frame { juce::int64 clock; float onset; float levelDb; };
    int readFrames(Frame* dest, int max);
    void setListening(bool b) { mListening.store(b); }

    // In a DAW: plays while the host plays, locked to its bars and tempo
    struct HostPosition {
        bool playing = false;
        double bpm = 120.0;
        double ppq = 0.0;            // quarter notes from the project start
        double barStartPpq = -1.0;   // where this bar started, if the host says
    };
    void processHost(float* const* out, int numOut, int numSamples, const HostPosition& pos);

    // Renders bars offline into a buffer (tests, --render)
    void renderOffline(juce::AudioBuffer<float>& out);

private:
    struct BarRef {
        const Bar* bar = nullptr;
        bool countIn = false, crashOnOne = false, endHit = false, isFill = false;
        int barNumber = 0;
        BarChords chords;
        BandBar band;
    };

    void beginPlaying(bool withCountIn);
    BarRef chooseNextBar(bool allowFill, int barNumber);
    void planBand(BarRef& b);
    void updateHarmony();
    bool bandOn() const { for (auto& p : mParts) if (p.load()) return true; return false; }
    void pickGroove(const Style& s);
    const Groove* pickFill(const Style& s);
    void advanceBar();
    void runBars(int pos, int numSamples);
    void alignToHostBar(double barStart, double bpb);
    double beatsPerBar() const;
    void playHits(const BarRef& b, double from, double to, double shift, int sampleStart, double spb);
    const Style* currentStyle() const;
    void analyseInput(const float* const* in, int numIn, int numSamples);
    void limit(juce::AudioBuffer<float>& b, int n);
    float mLimitGain = 1.0f;

    const GrooveLibrary* mLib = nullptr;
    std::unique_ptr<DrumKit> mKit, mOldKit;
    juce::SpinLock mKitLock;
    DrumVoices mVoices;
    std::unique_ptr<InstrumentSet> mInsts, mOldInsts;
    BandVoices mBandVoices;
    Band mBand;
    std::array<std::atomic<bool>, kNumParts> mParts {};
    std::atomic<int> mKeyIndex { 4 }, mProgChoice { -1 }, mChordCode { -1 }, mBassSound { 0 };
    juce::SpinLock mHarmonyLock;
    std::array<BarChords, 32> mProg;
    int mProgLen = 1, mProgOffset = 0;
    double mSampleRate = 44100.0;
    juce::Random mRandom;

    std::atomic<double> mTempo { 100.0 };
    std::atomic<int> mStyle { 0 }, mStyleRequest { 0 }, mBusy { 1 }, mAutoFill { 8 };
    std::atomic<bool> mCountIn { true }, mMonitor { false }, mListening { false };
    std::atomic<int> mStartRequest { 0 };     // 1 start, 2 start at mStartClock
    std::atomic<juce::int64> mStartClock { 0 };
    std::atomic<bool> mStopRequest { false }, mFillRequest { false }, mEndRequest { false };
    std::atomic<int> mState { (int) State::stopped }, mBarNumber { 0 };
    std::atomic<juce::int64> mClock { 0 };

    // Sequencer (audio thread)
    const Groove* mGroove = nullptr;
    int mGrooveBar = 0, mCountInLeft = 0, mBarsPlayed = 0, mPlayingStyle = -1;
    BarRef mCur, mNext;
    double mBeat = 0.0;
    bool mCrashNext = false, mEnding = false;
    bool mHostPlaying = false;
    double mHostBarStart = 0.0;

    // Input analysis (audio thread -> listener)
    int mHop = 441, mHopPos = 0;
    double mHopEnergy = 0.0;
    float mPrevSample = 0.0f;
    double mPrevLogE = -10.0;
    juce::AbstractFifo mFifo { 2048 };
    std::array<Frame, 2048> mFrames;
};

} // namespace drumbuddy
