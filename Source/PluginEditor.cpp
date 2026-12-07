// SPDX-License-Identifier: GPL-3.0-or-later

#include "PluginEditor.h"
#include "ScreenReaderAnnouncer.h"

namespace drumbuddy {

DrumBuddyEditor::DrumBuddyEditor(DrumBuddyProcessor& p) : juce::AudioProcessorEditor(p), mProc(p) {
    setTitle("1 Man Band");
    setWantsKeyboardFocus(true);

    mTitle.setText("1 Man Band", juce::dontSendNotification);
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

    // The band
    combo(mKey, "Key", DrumEngine::keyChoices(), mKeyLabel);
    combo(mChords, "Chords", DrumEngine::chordChoices(), mChordsLabel);
    mWaitForMe.setButtonText("Wait for me to play");
    mWaitForMe.setTooltip("When the project plays, the band waits until you play, listens for a bar, then comes in on the next bar line.");
    addAndMakeVisible(mWaitForMe);
    mWaitAtt = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(mProc.params(), "waitForMe", mWaitForMe);
    mKeyAtt = std::make_unique<ComboAttachment>(mProc.params(), "key", mKey);
    mChordsAtt = std::make_unique<ComboAttachment>(mProc.params(), "chords", mChords);
    static const char* const ids[] = { "bass", "piano", "horns", "strings", "winds", "percussion" };
    static const char* const names[] = { "Bass (B)", "Piano (P)", "Horns (H)", "Strings (R)", "Winds (W)", "Percussion (C)" };
    for (int i = 0; i < kNumParts; ++i) {
        mParts[(size_t) i].setButtonText(names[i]);
        addAndMakeVisible(mParts[(size_t) i]);
        mPartAtts.push_back(std::make_unique<ButtonAttachment>(mProc.params(), ids[i], mParts[(size_t) i]));
    }
    combo(mBassSound, "Bass sound", DrumEngine::bassSoundNames(), mBassSoundLabel);
    mBassSoundAtt = std::make_unique<ComboAttachment>(mProc.params(), "bassSound", mBassSound);
    mBandVolume.setSliderStyle(juce::Slider::LinearHorizontal);
    mBandVolume.setTextBoxStyle(juce::Slider::TextBoxRight, true, 80, 26);
    mBandVolume.setWantsKeyboardFocus(true);
    mBandVolume.setTitle("Band volume");
    label(mBandVolumeLabel, "Band volume", mBandVolume);
    addAndMakeVisible(mBandVolume);
    mBandVolumeAtt = std::make_unique<SliderAttachment>(mProc.params(), "bandVolume", mBandVolume);
    mBandVolume.setTextValueSuffix(" dB");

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

    setSize(520, 640);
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
    mKey.setBounds(row());
    mChords.setBounds(row());
    { auto rr = r.removeFromTop(30); r.removeFromTop(6); mWaitForMe.setBounds(rr.withTrimmedLeft(140)); }
    for (int line = 0; line < 2; ++line) {
        auto rr = r.removeFromTop(30);
        r.removeFromTop(6);
        const int w = rr.getWidth() / 3;
        for (int k = 0; k < 3; ++k) mParts[(size_t) (line * 3 + k)].setBounds(k < 2 ? rr.removeFromLeft(w) : rr);
    }
    mBassSound.setBounds(row());
    mBandVolume.setBounds(row());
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

void DrumBuddyEditor::togglePart(int i) {
    auto& b = mParts[(size_t) i];
    b.setToggleState(!b.getToggleState(), juce::sendNotificationSync);
    say(b.getButtonText().upToFirstOccurrenceOf(" (", false, false) + (b.getToggleState() ? " on" : " off"));
}

void DrumBuddyEditor::showAbout() {
    juce::AlertWindow::showMessageBoxAsync(
        juce::MessageBoxIconType::InfoIcon, "1 Man Band",
        "The drums play while the project plays, at the project's tempo, starting with each bar.\n"
        "F: a fill at the end of this bar. E: end with a crash on the next bar; they start again the next time the project plays.\n"
        "S: say what is playing. Ctrl+1 to Ctrl+9: choose a style.\n"
        "B, P, H, R, W and C: the bass, piano, horns, strings, winds and percussion on or off. They play in the key "
        "and chords you choose, lined up with the project's bars, or with Chords set to Follow me, the chords you play: "
        "the plugin hears the track it is on (arm or monitor your instrument's input on that track).\n"
        "Wait for me to play: when the project plays, nothing sounds until you play; after a bar everyone comes in.\n"
        "Style, feel, automatic fills and drum volume are saved with the project, and can be changed from the "
        "host's list of parameters too.\n\n"
        "Drum sounds: the DRSKit by the DrumGizmo team (CC BY 4.0). Grooves: the Groove MIDI Dataset by Google "
        "(CC BY 4.0). Basses (Black And Blue Basses, Meatbass) and alto sax: Karoryfer Lecolds (CC0). Piano: Salamander Grand Piano by Alexander Holm (CC BY 3.0). "
        "Brass, strings, winds and percussion: Versilian Studios VSCO 2 CE (CC0). Free software under the GNU GPL 3.");
}

bool DrumBuddyEditor::keyPressed(const juce::KeyPress& key) {
    const auto c = juce::CharacterFunctions::toLowerCase(key.getTextCharacter());
    const auto mods = key.getModifiers();
    if (!mods.isCommandDown() && !mods.isAltDown()) {
        if (c == 'f') { fill(); return true; }
        if (c == 'e') { ending(); return true; }
        if (c == 's') { say(mProc.statusText()); return true; }
        const char* keys = "bphrwc";
        for (int i = 0; i < kNumParts; ++i) if (c == keys[i]) { togglePart(i); return true; }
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
