// SPDX-License-Identifier: GPL-3.0-or-later
// 1 Man Band as a VST3 instrument: the drummer plays while the host plays, at the host's tempo, locked to its
// bars. Style, feel, automatic fills and volume are parameters (saved with the project, and reachable from the
// host's parameter list, for example OSARA's FX parameters in REAPER).

#pragma once

#include "DrumEngine.h"
#include "LiveListener.h"

namespace drumbuddy {

class DrumBuddyProcessor : public juce::AudioProcessor, private juce::AudioProcessorValueTreeState::Listener, private juce::Timer {
public:
    DrumBuddyProcessor();
    ~DrumBuddyProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "1 Man Band"; }
    bool acceptsMidi() const override { return false; }
    LiveListener& live() { return mLive; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 2.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& dest) override;
    void setStateInformation(const void* data, int size) override;

    // For the window
    juce::AudioProcessorValueTreeState& params() { return mParams; }
    DrumEngine& engine() { return mEngine; }
    const GrooveLibrary& library() const { return mLib; }
    juce::String statusText() const;
    double hostTempo() const { return mHostBpm.load(); }
    bool hostPlaying() const { return mHostIsPlaying.load(); }
    static juce::StringArray styleNames(const GrooveLibrary& lib);

private:
    void parameterChanged(const juce::String& id, float value) override;
    void timerCallback() override;
    bool listeningForChords() const;
    void applyParams();
    juce::AudioProcessorValueTreeState::ParameterLayout makeLayout();
    void loadKit(double sampleRate);

    class KitLoader : public juce::Thread {
    public:
        explicit KitLoader(DrumBuddyProcessor& p) : juce::Thread("1 Man Band kit"), mOwner(p) {}
        void run() override;
        double rate = 0.0;
    private:
        DrumBuddyProcessor& mOwner;
    };

    juce::File mDataDir;
    GrooveLibrary mLib;
    juce::String mLibError;
    DrumEngine mEngine;
    KitLoader mLoader { *this };
    std::atomic<double> mKitRate { 0.0 };
    std::atomic<bool> mKitLoading { false };
    bool mBandLoaded = false;
    juce::CriticalSection mErrorLock;
    juce::String mKitError;
    std::atomic<double> mHostBpm { 0.0 };
    std::atomic<bool> mHostIsPlaying { false };

    juce::AudioProcessorValueTreeState mParams;
    LiveListener mLive { mEngine };
    double mRate = 44100.0;
    bool mWasPlaying = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(DrumBuddyProcessor)
};

} // namespace drumbuddy
