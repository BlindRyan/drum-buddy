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
    // The choices for Key and Chords, as the app and plugin list them
    static juce::StringArray keyChoices() {
        juce::StringArray a { "Listen for the key" };
        for (int i = 0; i < Key::count(); ++i) a.add(Key::fromIndex(i).name());
        return a;
    }
    static juce::StringArray chordChoices() {
        juce::StringArray a { "The style's usual chords", "Follow me (listens to your chords)" };
        for (const auto& p : progressions()) a.add(p.name);
        return a;
    }
    // Chords list index to progression choice: 0 usual (-1), 1 follow (kFollow), then the progressions
    static int progressionFromChoice(int i) { return i <= 0 ? -1 : (i == 1 ? kFollow : i - 2); }
    static juce::StringArray bassSoundNames() { return { "The style's choice", "Fingered (electric)", "Picked (electric)", "Upright (double bass)" }; }
    bool getCurrentChord(Chord& c) const;   // while playing
    bool getChordAt(int bar, int beat, Chord& c) const;   // what the band played on a recent beat

    // Following the player's chords (progression choice kFollow). The listener, on the message thread, tells the
    // engine what it heard and what it expects; the band plays that.
    static constexpr int kFollow = -2;
    bool following() const { return mProgChoice.load() == kFollow; }
    void setHeardChord(const Chord& c) { mHeardCode.store(c.root * 16 + (int) c.quality); }
    void clearHeard() { mHeardCode.store(-1); const juce::SpinLock::ScopedLockType l(mHarmonyLock); for (auto& p : mPredictions) p.bar = -1; }
    void setPrediction(int bar, const BarChords& chords);    // the chords expected in a bar
    void requestChordChange(int bar, double beat, const Chord& c);   // the player changed chord: from this beat
    // Where the music is: the bar now playing and the sample clock it started at (output clock)
    bool getTimeline(int& bar, juce::int64& barStartClock, double& samplesPerBeat, int& beatsPerBar) const;

    // The input, at about 11 kHz, for the chord listener (message thread reads)
    void setCapture(bool on);
    int readCapture(float* dest, int max, juce::int64& clockOfFirst);
    int captureDecimation() const { return mDecim; }

    // In a DAW: wait for the player before starting (plugin)
    void setWaitForPlayer(bool b) { mWaitForPlayer.store(b); }
    bool isWaitingForPlayer() const { return mWaiting.load(); }

    void start();                                   // count-in first if it is on
    // Listen mode: the band starts exactly at that sample, on that beat of the bar (0 = the one)
    void startAt(juce::int64 clock, double bpm, double beatInBar = 0.0);
    void stop();                                    // at once, with a short fade
    void requestFill() { mFillRequest.store(true); }
    void requestEnding() { mEndRequest.store(true); }

    State getState() const { return (State) mState.load(); }
    int getBar() const { return mBarNumber.load(); }   // 1 = the first bar after the count-in
    juce::int64 getClock() const { return mClock.load(); }
    double getSampleRate() const { return mSampleRate; }
    int getBeatsPerBar() const { return (int) beatsPerBar(); }

    // Following the player's timing (standalone). The output clock of each beat the band has played, newest last;
    // returns how many it gave (up to max)
    int recentBeatClocks(juce::int64* dest, int max) const;
    // Moves the band by this many beats (positive: ahead), smoothly over the next beat or two
    void nudgeBeats(double beats) { mNudgeRequested.store(mNudgeRequested.load() + beats); }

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
    void processHost(const float* const* in, int numIn, float* const* out, int numOut, int numSamples, const HostPosition& pos);

    // Renders bars offline into a buffer (tests, --render)
    void renderOffline(juce::AudioBuffer<float>& out);

private:
    struct BarRef {
        const Bar* bar = nullptr;
        bool countIn = false, crashOnOne = false, endHit = false, isFill = false;
        int barNumber = 0;
        BarChords chords;
        BandBar band;
        double releaseAt = 99.0;   // the band lets go of its held notes here (a chord change mid-bar)
        bool silent = false;       // following, with nothing heard yet
    };

    void beginPlaying(bool withCountIn);
    BarRef chooseNextBar(bool allowFill, int barNumber);
    void planBand(BarRef& b, const BarChords* given = nullptr);
    void updateHarmony();
    bool bandOn() const { for (auto& p : mParts) if (p.load()) return true; return false; }
    void pickGroove(const Style& s);
    const Groove* pickFill(const Style& s);
    void advanceBar();
    void runBars(int pos, int numSamples, bool allowNudge);
    void alignToHostBar(double barStart, double bpb);
    void capture(const float* const* in, int numIn, int numSamples);
    void applyChordChange();
    void markBarStart(juce::int64 clock);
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
    struct Prediction { int bar = -1; BarChords chords; };
    std::array<Prediction, 8> mPredictions;
    std::atomic<int> mHeardCode { -1 };
    std::array<std::atomic<int>, 64> mBeatChords {};   // the band's chord on each beat of the last 8 bars: bar << 8 | code

    std::atomic<bool> mReplanNext { false };
    std::atomic<juce::int64> mChangeRequest { -1 };   // bar << 24 | beat * 16 << 8 | chord code
    // Timeline (written by the audio thread)
    std::atomic<int> mTimelineBar { 0 };
    std::atomic<juce::int64> mBarStartClock { 0 };
    juce::int64 mBlockClock = 0;
    // Capture
    std::atomic<bool> mCapture { false };
    juce::AbstractFifo mCapFifo { 1 << 17 };
    std::vector<float> mCapBuf = std::vector<float>(1 << 17);
    std::atomic<juce::int64> mCapClock { 0 };   // the clock of the next sample to be read
    int mDecim = 4, mDecimPos = 0;
    float mDecimAcc = 0.0f;
    juce::int64 mCapWriteClock = 0;
    std::atomic<bool> mCapReset { true };
    // Waiting for the player (plugin)
    std::atomic<bool> mWaitForPlayer { false }, mWaiting { false };
    int mHeardBlocks = 0;
    double mStartAtPpq = -1.0;
    double mSampleRate = 44100.0;
    juce::Random mRandom;

    std::atomic<double> mTempo { 100.0 };
    std::atomic<int> mStyle { 0 }, mStyleRequest { 0 }, mBusy { 1 }, mAutoFill { 8 };
    std::atomic<bool> mCountIn { true }, mMonitor { false }, mListening { false };
    std::atomic<int> mStartRequest { 0 };     // 1 start, 2 start at mStartClock
    std::atomic<juce::int64> mStartClock { 0 };
    std::atomic<double> mStartBeat { 0.0 };
    // Following the player's timing
    std::atomic<double> mNudgeRequested { 0.0 };   // written by the message thread
    double mNudgeDone = 0.0;                        // audio thread
    static constexpr int kBeatRing = 32;
    std::array<std::atomic<juce::int64>, kBeatRing> mBeatClocks {};
    std::atomic<juce::int64> mBeatCount { 0 };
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
