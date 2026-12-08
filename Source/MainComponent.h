// SPDX-License-Identifier: GPL-3.0-or-later
// 1 Man Band: the window. Every control has a name a screen reader reads, and the main actions have keys
// that work from anywhere in the window.

#pragma once

#include "DrumEngine.h"
#include "TempoListener.h"
#include "LiveListener.h"
#include "JamController.h"

namespace drumbuddy {

class MainComponent : public juce::Component,
                      private juce::Timer,
                      private juce::AudioIODeviceCallback,
                      private juce::ChangeListener {
public:
    MainComponent(juce::AudioDeviceManager& dm, juce::ApplicationProperties& props, const juce::File& dataDir);
    ~MainComponent() override;

    void resized() override;
    void paint(juce::Graphics& g) override;
    bool keyPressed(const juce::KeyPress& key) override;

    static juce::String keyHelp();

private:
    // Audio
    void audioDeviceIOCallbackWithContext(const float* const* in, int numIn, float* const* out, int numOut,
                                          int numSamples, const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart(juce::AudioIODevice* device) override;
    void audioDeviceStopped() override {}
    void changeListenerCallback(juce::ChangeBroadcaster*) override;
    void loadKitForCurrentRate();

    // Actions
    void togglePlay();
    void toggleListen();
    void stopListening(const juce::String& say);
    void fill();
    void ending();
    void tapTempo();
    void changeTempo(double delta, bool speak);
    void setTempo(double bpm, bool speak);
    void chooseStyle(int index, bool speak);
    void savePreset();
    void deletePreset();
    void applyPreset(int index);
    void refreshPresets();
    void showAudioSettings();
    void togglePart(Part p, juce::ToggleButton& b, const juce::String& name);
    void loadBand();
    void showAbout();
    void say(const juce::String& text, bool interrupt = true);
    void saveSettings();
    void timerCallback() override;
    juce::String statusText() const;
    juce::String styleName(int i) const;

    juce::AudioDeviceManager& mDevices;
    juce::ApplicationProperties& mProps;
    juce::File mDataDir;
    GrooveLibrary mLib;
    DrumEngine mEngine;
    JamController mJam { mEngine };
    juce::int64 totalLatency() const;   // input + output latency + the timing correction, in samples
    double mKitRate = 0.0;
    juce::String mLoadError;
    std::vector<double> mTaps;
    bool mListening = false, mEndingAsked = false, mReady = false;
    int mLastState = -1;
    juce::int64 mListenStartMs = 0;

    juce::Label mTitle, mStatus;
    juce::Label mStyleLabel, mTempoLabel, mFeelLabel, mFillsLabel, mVolumeLabel, mPresetLabel;
    juce::ComboBox mStyle, mFeel, mFills, mPresets;
    juce::Slider mTempo, mVolume;
    juce::TextButton mPlay, mListen, mFill, mEnd, mTap, mSavePreset, mDeletePreset, mAudio, mAbout;
    juce::ToggleButton mCountIn, mMonitor, mFollowTiming;
    juce::Label mComeInLabel, mTimingLabel;
    juce::ComboBox mComeIn;
    juce::Slider mTiming;

    // The band
    juce::Label mKeyLabel, mProgLabel, mBandVolumeLabel, mBassSoundLabel;
    juce::ComboBox mKey, mProg, mBassSound;
    juce::ToggleButton mBass, mPiano, mHorns, mStrings, mWinds, mPercussion;
    bool anyBand() const;
    juce::Slider mBandVolume;
    LiveListener mLive { mEngine };
    void updateLiveListener(bool restart);
    bool listeningForChords() const { return mProg.getSelectedItemIndex() == 1 || mKey.getSelectedItemIndex() == 0; }
    std::atomic<int> mBandState { 0 };   // 0 loading, 1 ready, 2 failed
    juce::String mBandError;
    juce::ThreadPool mPool { 1 };        // loads the band's sounds; declared last so it finishes first

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MainComponent)
};

} // namespace drumbuddy
