// SPDX-License-Identifier: GPL-3.0-or-later

#include "PluginEditor.h"
#include "ScreenReaderAnnouncer.h"

namespace drumbuddy {

DrumBuddyEditor::DrumBuddyEditor(DrumBuddyProcessor& p) : juce::AudioProcessorEditor(p), mProc(p) {
    setTitle("Drum Buddy");
    setWantsKeyboardFocus(true);

    mTitle.setText("Drum Buddy", juce::dontSendNotification);
    mTitle.setFont(juce::Font(24.0f, juce::Font::bold));
    addAndMakeVisible(mTitle);

    auto label = [this](juce::Label& l, const juce::String& text, juce::Component& forComp) {
        l.setText(text, juce::dontSendNotification);
        l.attachToComponent(&forComp, true);
        l.setAccessible(false);   // the control carries the name itself
        addAndMakeVisible(l);
    };
    auto combo = [&](juce::ComboBox& c, const juce::String& name, const juce::StringArray& items, juce::Label& l) {
        c.addItemList(items, 1);
        c.setTitle(name);
        label(l, name, c);
        addAndMakeVisible(c);
    };

    combo(mStyle, "Style", DrumBuddyProcessor::styleNames(mProc.library()), mStyleLabel);
    mStyle.setTooltip("The kind of groove the drummer plays. Ctrl+1 to Ctrl+9 choose one.");
    combo(mFeel, "Feel", { "Simple", "Normal", "Busy" }, mFeelLabel);
    combo(mFills, "Automatic fills", { "Off", "Every 4 bars", "Every 8 bars", "Every 16 bars" }, mFillsLabel);
    mStyleAtt = std::make_unique<ComboAttachment>(mProc.params(), "style", mStyle);
    mFeelAtt = std::make_unique<ComboAttachment>(mProc.params(), "feel", mFeel);
    mFillsAtt = std::make_unique<ComboAttachment>(mProc.params(), "fills", mFills);

    mVolume.setSliderStyle(juce::Slider::LinearHorizontal);
    mVolume.setTextBoxStyle(juce::Slider::TextBoxRight, true, 80, 26);
    mVolume.setWantsKeyboardFocus(true);
    mVolume.setTitle("Drum volume");
    label(mVolumeLabel, "Drum volume", mVolume);
    addAndMakeVisible(mVolume);
    mVolumeAtt = std::make_unique<SliderAttachment>(mProc.params(), "volume", mVolume);
    mVolume.setTextValueSuffix(" dB");

    auto button = [this](juce::TextButton& b, const juce::String& text, std::function<void()> f) {
        b.setButtonText(text);
        b.onClick = std::move(f);
        addAndMakeVisible(b);
    };
    button(mFill, "Fill (F)", [this] { fill(); });
    button(mEnd, "End (E)", [this] { ending(); });
    button(mAbout, "About and keys...", [this] { showAbout(); });

    mStatus.setWantsKeyboardFocus(true);   // screen readers can Tab to what is happening
    addAndMakeVisible(mStatus);

    setSize(500, 330);
    timerCallback();
    startTimerHz(5);
}

DrumBuddyEditor::~DrumBuddyEditor() { stopTimer(); }

void DrumBuddyEditor::paint(juce::Graphics& g) { g.fillAll(getLookAndFeel().findColour(juce::ResizableWindow::backgroundColourId)); }

void DrumBuddyEditor::resized() {
    auto r = getLocalBounds().reduced(16);
    mTitle.setBounds(r.removeFromTop(36));
    r.removeFromTop(6);
    auto row = [&r] { auto x = r.removeFromTop(30); r.removeFromTop(8); return x.withTrimmedLeft(140); };
    mStyle.setBounds(row());
    mFeel.setBounds(row());
    mFills.setBounds(row());
    mVolume.setBounds(row());
    auto buttons = r.removeFromTop(32);
    r.removeFromTop(10);
    mFill.setBounds(buttons.removeFromLeft(110));
    buttons.removeFromLeft(10);
    mEnd.setBounds(buttons.removeFromLeft(110));
    buttons.removeFromLeft(10);
    mAbout.setBounds(buttons.removeFromLeft(150));
    mStatus.setBounds(r.removeFromTop(48));
}

void DrumBuddyEditor::timerCallback() {
    const auto s = mProc.statusText();
    if (s != mLastStatus) {
        mLastStatus = s;
        mStatus.setText(s, juce::dontSendNotification);
        mStatus.setTitle(s);
    }
}

void DrumBuddyEditor::say(const juce::String& text) { ScreenReaderAnnouncer::announce(this, text, true); }

void DrumBuddyEditor::fill() {
    if (!mProc.hostPlaying()) { say("Fills play while the project plays"); return; }
    mProc.engine().requestFill();
    say("Fill");
}

void DrumBuddyEditor::ending() {
    if (!mProc.hostPlaying()) { say("The ending plays while the project plays"); return; }
    mProc.engine().requestEnding();
    say("Ending");
}

void DrumBuddyEditor::showAbout() {
    juce::AlertWindow::showMessageBoxAsync(
        juce::MessageBoxIconType::InfoIcon, "Drum Buddy",
        "The drums play while the project plays, at the project's tempo, starting with each bar.\n"
        "F: a fill at the end of this bar. E: end with a crash on the next bar; they start again the next time the project plays.\n"
        "S: say what is playing. Ctrl+1 to Ctrl+9: choose a style.\n"
        "Style, feel, automatic fills and drum volume are saved with the project, and can be changed from the "
        "host's list of parameters too.\n\n"
        "Drum sounds: the DRSKit by the DrumGizmo team (CC BY 4.0). Grooves: the Groove MIDI Dataset by Google "
        "(CC BY 4.0). Free software under the GNU GPL 3.");
}

bool DrumBuddyEditor::keyPressed(const juce::KeyPress& key) {
    const auto c = juce::CharacterFunctions::toLowerCase(key.getTextCharacter());
    const auto mods = key.getModifiers();
    if (!mods.isCommandDown() && !mods.isAltDown()) {
        if (c == 'f') { fill(); return true; }
        if (c == 'e') { ending(); return true; }
        if (c == 's') { say(mProc.statusText()); return true; }
    }
    if (mods.isCommandDown() && key.getKeyCode() >= '1' && key.getKeyCode() <= '9') {
        const int i = key.getKeyCode() - '1';
        if (i < mStyle.getNumItems()) {
            mStyle.setSelectedItemIndex(i, juce::sendNotificationSync);
            say(mStyle.getText());
        }
        return true;
    }
    return false;
}

} // namespace drumbuddy
