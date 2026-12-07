// SPDX-License-Identifier: GPL-3.0-or-later
// 1 Man Band plugin window: every control named for screen readers; F, E and S work when it has focus.

#pragma once

#include "PluginProcessor.h"

namespace drumbuddy {

class DrumBuddyEditor : public juce::AudioProcessorEditor, private juce::Timer {
public:
    explicit DrumBuddyEditor(DrumBuddyProcessor& p);
    ~DrumBuddyEditor() override;

    void resized() override;
    void paint(juce::Graphics& g) override;
    bool keyPressed(const juce::KeyPress& key) override;

private:
    void timerCallback() override;
    void fill();
    void ending();
    void say(const juce::String& text);
    void showAbout();

    DrumBuddyProcessor& mProc;
    using ComboAttachment = juce::AudioProcessorValueTreeState::ComboBoxAttachment;
    using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;

    juce::Label mTitle, mStatus;
    juce::Label mStyleLabel, mFeelLabel, mFillsLabel, mVolumeLabel, mKeyLabel, mChordsLabel, mBandVolumeLabel, mBassSoundLabel;
    juce::ComboBox mStyle, mFeel, mFills, mKey, mChords, mBassSound;
    juce::Slider mVolume, mBandVolume;
    std::array<juce::ToggleButton, kNumParts> mParts;
    juce::ToggleButton mWaitForMe;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> mWaitAtt;
    using ButtonAttachment = juce::AudioProcessorValueTreeState::ButtonAttachment;
    std::vector<std::unique_ptr<ButtonAttachment>> mPartAtts;
    void togglePart(int i);
    juce::TextButton mFill, mEnd, mAbout;
    std::unique_ptr<ComboAttachment> mStyleAtt, mFeelAtt, mFillsAtt, mKeyAtt, mChordsAtt, mBassSoundAtt;
    std::unique_ptr<SliderAttachment> mVolumeAtt, mBandVolumeAtt;
    juce::String mLastStatus;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(DrumBuddyEditor)
};

} // namespace drumbuddy
