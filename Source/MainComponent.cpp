// SPDX-License-Identifier: GPL-3.0-or-later

#include "MainComponent.h"
#include "ScreenReaderAnnouncer.h"

namespace drumbuddy {

static const char* const kFeelNames[] = { "Simple", "Normal", "Busy" };
static const int kFillChoices[] = { 0, 4, 8, 16 };

juce::String MainComponent::keyHelp() {
    return "Keys that work anywhere in 1 Man Band:\n"
           "Space: start or stop the drums (on a button, Space presses the button).\n"
           "L: listen to you play, then bring the band in at your tempo, on your next beat. While you play, the band "
           "keeps with your timing (Follow my timing).\n"
           "F: a fill at the end of this bar. E: end with a crash on the next bar.\n"
           "T: tap the tempo, four taps or more.\n"
           "With Chords set to Follow me, the band listens to the chords you play and plays them with you; "
           "with Key set to Listen for the key, it works out your key.\n"
           "Ctrl+Up and Ctrl+Down: tempo up or down by 1. Page Up and Page Down: by 10.\n"
           "Ctrl+1 to Ctrl+9: choose a style. S: say what is playing, with the chord.\n"
           "B, P, H, R, W and C: the bass, piano, horns, strings, winds and percussion on or off.";
}

MainComponent::MainComponent(juce::AudioDeviceManager& dm, juce::ApplicationProperties& props, const juce::File& dataDir)
    : mDevices(dm), mProps(props), mDataDir(dataDir) {
    juce::String err;
    if (!mLib.load(dataDir.getChildFile("grooves.json"), err)) mLoadError = err;
    mEngine.setLibrary(&mLib);

    auto* settings = mProps.getUserSettings();

    mTitle.setText("1 Man Band", juce::dontSendNotification);
    mTitle.setFont(juce::Font(26.0f, juce::Font::bold));
    addAndMakeVisible(mTitle);

    auto label = [this](juce::Label& l, const juce::String& text, juce::Component& forComp) {
        l.setText(text, juce::dontSendNotification);
        l.attachToComponent(&forComp, true);
        l.setAccessible(false);   // the control carries the name itself
        addAndMakeVisible(l);
    };

    // Style
    for (size_t i = 0; i < mLib.styles().size(); ++i) mStyle.addItem(mLib.styles()[i].name, (int) i + 1);
    mStyle.setTitle("Style");
    mStyle.setTooltip("The kind of groove the drummer plays. Ctrl+1 to Ctrl+9 choose one from anywhere.");
    label(mStyleLabel, "Style", mStyle);
    addAndMakeVisible(mStyle);
    mStyle.onChange = [this] { chooseStyle(mStyle.getSelectedItemIndex(), false); };

    // Tempo
    mTempo.setSliderStyle(juce::Slider::LinearHorizontal);
    mTempo.setTextBoxStyle(juce::Slider::TextBoxRight, true, 80, 26);   // shown, not a stop of its own
    mTempo.setWantsKeyboardFocus(true);
    mTempo.setRange(40.0, 240.0, 1.0);
    mTempo.setTextValueSuffix(" BPM");
    mTempo.setTitle("Tempo");
    mTempo.setTooltip("Beats per minute. Arrow keys here change it by 1; Ctrl+Up and Ctrl+Down, or Page Up and Page Down, from anywhere.");
    label(mTempoLabel, "Tempo", mTempo);
    addAndMakeVisible(mTempo);
    mTempo.onValueChange = [this] { mEngine.setTempo(mTempo.getValue()); };

    auto button = [this](juce::TextButton& b, const juce::String& text, std::function<void()> f) {
        b.setButtonText(text);
        b.onClick = std::move(f);
        addAndMakeVisible(b);
    };
    button(mPlay, "Start (Space)", [this] { togglePlay(); });
    button(mListen, "Listen and start (L)", [this] { toggleListen(); });
    button(mFill, "Fill (F)", [this] { fill(); });
    button(mEnd, "End (E)", [this] { ending(); });
    button(mTap, "Tap tempo (T)", [this] { tapTempo(); });
    mListen.setTooltip("Start playing your instrument: after a few notes 1 Man Band has your tempo and the band comes in on your next beat.");

    // Feel and fills
    for (auto* n : kFeelNames) mFeel.addItem(n, mFeel.getNumItems() + 1);
    mFeel.setTitle("Feel");
    mFeel.setTooltip("Simple, normal or busy drumming.");
    label(mFeelLabel, "Feel", mFeel);
    addAndMakeVisible(mFeel);
    mFeel.onChange = [this] { mEngine.setBusy(mFeel.getSelectedItemIndex()); saveSettings(); };

    mFills.addItem("Off", 1);
    mFills.addItem("Every 4 bars", 2);
    mFills.addItem("Every 8 bars", 3);
    mFills.addItem("Every 16 bars", 4);
    mFills.setTitle("Automatic fills");
    label(mFillsLabel, "Automatic fills", mFills);
    addAndMakeVisible(mFills);
    mFills.onChange = [this] { mEngine.setAutoFill(kFillChoices[juce::jlimit(0, 3, mFills.getSelectedItemIndex())]); saveSettings(); };

    mCountIn.setButtonText("Count in before starting");
    mCountIn.onClick = [this] { mEngine.setCountIn(mCountIn.getToggleState()); saveSettings(); };
    addAndMakeVisible(mCountIn);
    mMonitor.setButtonText("Hear my instrument through 1 Man Band");
    mMonitor.setTooltip("Leave this off if you already hear your instrument through your audio interface.");
    mMonitor.onClick = [this] { mEngine.setMonitorInput(mMonitor.getToggleState()); saveSettings(); };
    addAndMakeVisible(mMonitor);

    // Playing with the player: when the band comes in, following their timing, and correcting for the audio delay
    mComeIn.addItem("On my next beat (quickest)", 1);
    mComeIn.addItem("On my next bar line", 2);
    mComeIn.setTitle("Band comes in");
    mComeIn.setTooltip("After Listen and start has your tempo, the band comes in on your next beat, or waits for the start of your next bar.");
    label(mComeInLabel, "Band comes in", mComeIn);
    addAndMakeVisible(mComeIn);
    mComeIn.onChange = [this] {
        mJam.setComeIn(mComeIn.getSelectedItemIndex() == 1 ? JamController::ComeIn::nextBar : JamController::ComeIn::nextBeat);
        saveSettings();
    };
    mFollowTiming.setButtonText("Follow my timing (the band speeds up and slows down with me)");
    mFollowTiming.setTooltip("While the band plays, it listens to you and keeps with your beat. Turn it off for a steady drummer to practise against.");
    mFollowTiming.onClick = [this] { mJam.setFollowTiming(mFollowTiming.getToggleState()); saveSettings(); };
    addAndMakeVisible(mFollowTiming);
    mTiming.setSliderStyle(juce::Slider::LinearHorizontal);
    mTiming.setTextBoxStyle(juce::Slider::TextBoxRight, true, 150, 26);
    mTiming.setWantsKeyboardFocus(true);
    mTiming.setRange(-150.0, 300.0, 5.0);
    mTiming.textFromValueFunction = [](double v) {
        const int ms = (int) std::lround(v);
        if (ms == 0) return juce::String("no correction");
        return juce::String(std::abs(ms)) + " ms " + (ms > 0 ? "earlier" : "later");
    };
    mTiming.valueFromTextFunction = [](const juce::String& t) {
        const double v = t.retainCharacters("0123456789").getDoubleValue();
        return t.containsIgnoreCase("later") ? -v : v;
    };
    mTiming.setTitle("Timing correction");
    mTiming.setTooltip("If the band sounds a little late compared with you, move it earlier; if it sounds early, move it later. "
                       "Arrow keys change it by 5 ms. Your audio interface's ASIO driver gives the most exact timing.");
    label(mTimingLabel, "Timing correction", mTiming);
    addAndMakeVisible(mTiming);
    mTiming.onValueChange = [this] {
        mJam.setLatency(totalLatency());
        mLive.setLatency(totalLatency());
        saveSettings();
    };

    // Volume
    mVolume.setSliderStyle(juce::Slider::LinearHorizontal);
    mVolume.setTextBoxStyle(juce::Slider::TextBoxRight, true, 80, 26);
    mVolume.setWantsKeyboardFocus(true);
    mVolume.setRange(-40.0, 6.0, 1.0);
    mVolume.setTextValueSuffix(" dB");
    mVolume.setTitle("Drum volume");
    label(mVolumeLabel, "Drum volume", mVolume);
    addAndMakeVisible(mVolume);
    mVolume.onValueChange = [this] { mEngine.setVolume(juce::Decibels::decibelsToGain((float) mVolume.getValue(), -40.0f)); };

    // The band: key, chords, and which instruments play
    mKey.addItemList(DrumEngine::keyChoices(), 1);
    mKey.setTitle("Key");
    mKey.setTooltip("The key the band plays in, or listen for the key you play in.");
    label(mKeyLabel, "Key", mKey);
    addAndMakeVisible(mKey);
    mKey.onChange = [this] {
        const int i = mKey.getSelectedItemIndex();
        if (i >= 1) mEngine.setKey(Key::fromIndex(i - 1));
        mLive.setChosenKey(i >= 1 ? std::optional<Key>(Key::fromIndex(i - 1)) : std::nullopt);
        updateLiveListener(false);
        saveSettings();
    };

    mProg.addItemList(DrumEngine::chordChoices(), 1);
    mProg.setTitle("Chords");
    mProg.setTooltip("The chords the band plays: the style's usual ones, yours (Follow me), or a progression in the key.");
    label(mProgLabel, "Chords", mProg);
    addAndMakeVisible(mProg);
    mProg.onChange = [this] {
        mEngine.setProgression(DrumEngine::progressionFromChoice(mProg.getSelectedItemIndex()));
        updateLiveListener(false);
        saveSettings();
    };

    auto part = [this](juce::ToggleButton& b, const juce::String& text, Part p) {
        b.setButtonText(text);
        b.onClick = [this, &b, p] { mEngine.setPart(p, b.getToggleState()); saveSettings(); };
        addAndMakeVisible(b);
    };
    part(mBass, "Bass (B)", Part::bass);
    part(mPiano, "Piano (P)", Part::piano);
    part(mHorns, "Horns (H)", Part::horns);
    part(mStrings, "Strings (R)", Part::strings);
    part(mWinds, "Winds (W)", Part::winds);
    part(mPercussion, "Percussion (C)", Part::percussion);

    mBassSound.addItemList(DrumEngine::bassSoundNames(), 1);
    mBassSound.setTitle("Bass sound");
    mBassSound.setTooltip("Which bass plays: the style's choice is upright for swing, picked for rock, fingered for the rest.");
    label(mBassSoundLabel, "Bass sound", mBassSound);
    addAndMakeVisible(mBassSound);
    mBassSound.onChange = [this] { mEngine.setBassSound(mBassSound.getSelectedItemIndex()); saveSettings(); };

    mBandVolume.setSliderStyle(juce::Slider::LinearHorizontal);
    mBandVolume.setTextBoxStyle(juce::Slider::TextBoxRight, true, 80, 26);
    mBandVolume.setWantsKeyboardFocus(true);
    mBandVolume.setRange(-40.0, 6.0, 1.0);
    mBandVolume.setTextValueSuffix(" dB");
    mBandVolume.setTitle("Band volume");
    label(mBandVolumeLabel, "Band volume", mBandVolume);
    addAndMakeVisible(mBandVolume);
    mBandVolume.onValueChange = [this] { mEngine.setBandVolume(juce::Decibels::decibelsToGain((float) mBandVolume.getValue(), -40.0f)); };

    // Presets
    mPresets.setTitle("Presets");
    mPresets.setTooltip("Your saved styles and tempos. Choosing one sets them.");
    mPresets.setTextWhenNothingSelected("Choose a preset");
    label(mPresetLabel, "Presets", mPresets);
    addAndMakeVisible(mPresets);
    mPresets.onChange = [this] { applyPreset(mPresets.getSelectedItemIndex()); };
    button(mSavePreset, "Save as preset...", [this] { savePreset(); });
    button(mDeletePreset, "Delete preset", [this] { deletePreset(); });
    button(mAudio, "Audio settings...", [this] { showAudioSettings(); });
    button(mAbout, "About and keys...", [this] { showAbout(); });

    mStatus.setWantsKeyboardFocus(true);   // screen readers can Tab to what is happening
    addAndMakeVisible(mStatus);

    // Settings from last time
    const int style = juce::jmax(0, mLib.indexOf(settings->getValue("style", "rock")));
    mStyle.setSelectedItemIndex(style, juce::dontSendNotification);
    mEngine.setStyle(style);
    setTempo(settings->getDoubleValue("tempo", 100.0), false);
    mFeel.setSelectedItemIndex(settings->getIntValue("feel", 1), juce::sendNotificationSync);
    mFills.setSelectedItemIndex(settings->getIntValue("fills", 2), juce::sendNotificationSync);
    mCountIn.setToggleState(settings->getBoolValue("countIn", true), juce::sendNotificationSync);
    mMonitor.setToggleState(settings->getBoolValue("monitor", false), juce::sendNotificationSync);
    mComeIn.setSelectedItemIndex(juce::jlimit(0, 1, settings->getIntValue("comeIn", 0)), juce::sendNotificationSync);
    mFollowTiming.setToggleState(settings->getBoolValue("followTiming", true), juce::sendNotificationSync);
    mTiming.setValue(settings->getDoubleValue("timingMs", 0.0), juce::sendNotificationSync);
    mVolume.setValue(settings->getDoubleValue("volumeDb", 0.0), juce::sendNotificationSync);
    mKey.setSelectedItemIndex(juce::jlimit(0, 24, settings->getIntValue("key", 4) + 1), juce::sendNotificationSync);
    mProg.setSelectedItemIndex(juce::jlimit(0, mProg.getNumItems() - 1, settings->getIntValue("chords", 0)), juce::sendNotificationSync);
    mBass.setToggleState(settings->getBoolValue("bass", false), juce::sendNotificationSync);
    mPiano.setToggleState(settings->getBoolValue("piano", false), juce::sendNotificationSync);
    mHorns.setToggleState(settings->getBoolValue("horns", false), juce::sendNotificationSync);
    mStrings.setToggleState(settings->getBoolValue("strings", false), juce::sendNotificationSync);
    mWinds.setToggleState(settings->getBoolValue("winds", false), juce::sendNotificationSync);
    mPercussion.setToggleState(settings->getBoolValue("percussion", false), juce::sendNotificationSync);
    mBassSound.setSelectedItemIndex(juce::jlimit(0, 3, settings->getIntValue("bassSound", 0)), juce::sendNotificationSync);
    mBandVolume.setValue(settings->getDoubleValue("bandVolumeDb", 0.0), juce::sendNotificationSync);
    refreshPresets();
    mReady = true;
    updateLiveListener(false);

    setSize(580, 910);
    mDevices.addChangeListener(this);
    loadKitForCurrentRate();
    loadBand();
    mDevices.addAudioCallback(this);
    startTimerHz(20);
    juce::Timer::callAfterDelay(300, [sp = juce::Component::SafePointer<MainComponent>(this)] {
        if (sp != nullptr && sp->isShowing()) sp->mStyle.grabKeyboardFocus();
    });
    // Test aid: DRUMBUDDY_FOCUSWALK=<file> writes every Tab stop and what a screen reader is told about it
    const auto walk = juce::SystemStats::getEnvironmentVariable("DRUMBUDDY_FOCUSWALK", {});
    if (walk.isNotEmpty())
        juce::Timer::callAfterDelay(1500, [sp = juce::Component::SafePointer<MainComponent>(this), walk] {
            if (sp == nullptr) return;
            juce::String text;
            int n = 0;
            for (auto* c : juce::KeyboardFocusTraverser().getAllComponents(sp.getComponent())) {
                auto* h = c->getAccessibilityHandler();
                text << ++n << ". ";
                if (h == nullptr) { text << "(nothing for screen readers)\n"; continue; }
                text << "[role " << (int) h->getRole() << "] \"" << h->getTitle() << "\"";
                if (auto* v = h->getValueInterface()) text << " value \"" << v->getCurrentValueAsString() << "\"";
                if (h->getTitle().trim().isEmpty()) text << "  <-- NO NAME";
                text << "\n";
            }
            juce::File(walk).replaceWithText(text);
            std::cout << "focus walk written" << std::endl;
            juce::JUCEApplication::getInstance()->systemRequestedQuit();
        });
}

MainComponent::~MainComponent() {
    mPool.removeAllJobs(true, 20000);
    mDevices.removeAudioCallback(this);
    mDevices.removeChangeListener(this);
    saveSettings();
}

// ─── Layout ─────────────────────────────────────────────────────────────────
void MainComponent::resized() {
    auto r = getLocalBounds().reduced(16);
    mTitle.setBounds(r.removeFromTop(40));
    r.removeFromTop(6);
    const int lw = 130, h = 30, gap = 8;
    auto row = [&](juce::Component& c) { auto rr = r.removeFromTop(h); rr.removeFromLeft(lw); c.setBounds(rr); r.removeFromTop(gap); };
    row(mStyle);
    row(mTempo);
    {
        auto rr = r.removeFromTop(h + 6);
        const int w = rr.getWidth() / 3;
        mPlay.setBounds(rr.removeFromLeft(w).reduced(2));
        mListen.setBounds(rr.removeFromLeft(w).reduced(2));
        mTap.setBounds(rr.reduced(2));
        r.removeFromTop(gap);
    }
    {
        auto rr = r.removeFromTop(h);
        const int w = rr.getWidth() / 2;
        mFill.setBounds(rr.removeFromLeft(w).reduced(2));
        mEnd.setBounds(rr.reduced(2));
        r.removeFromTop(gap);
    }
    row(mFeel);
    row(mFills);
    mCountIn.setBounds(r.removeFromTop(h)); r.removeFromTop(2);
    mMonitor.setBounds(r.removeFromTop(h)); r.removeFromTop(gap);
    row(mComeIn);
    mFollowTiming.setBounds(r.removeFromTop(h)); r.removeFromTop(gap);
    row(mTiming);
    row(mVolume);
    row(mKey);
    row(mProg);
    {
        auto rr = r.removeFromTop(h);
        const int w = rr.getWidth() / 3;
        mBass.setBounds(rr.removeFromLeft(w));
        mPiano.setBounds(rr.removeFromLeft(w));
        mHorns.setBounds(rr);
        r.removeFromTop(gap);
    }
    {
        auto rr = r.removeFromTop(h);
        const int w = rr.getWidth() / 3;
        mStrings.setBounds(rr.removeFromLeft(w));
        mWinds.setBounds(rr.removeFromLeft(w));
        mPercussion.setBounds(rr);
        r.removeFromTop(gap);
    }
    row(mBassSound);
    row(mBandVolume);
    row(mPresets);
    {
        auto rr = r.removeFromTop(h);
        const int w = rr.getWidth() / 4;
        mSavePreset.setBounds(rr.removeFromLeft(w).reduced(2));
        mDeletePreset.setBounds(rr.removeFromLeft(w).reduced(2));
        mAudio.setBounds(rr.removeFromLeft(w).reduced(2));
        mAbout.setBounds(rr.reduced(2));
        r.removeFromTop(gap);
    }
    mStatus.setBounds(r.removeFromTop(h));
}

void MainComponent::paint(juce::Graphics& g) {
    g.fillAll(getLookAndFeel().findColour(juce::ResizableWindow::backgroundColourId));
}

// ─── Keys ───────────────────────────────────────────────────────────────────
bool MainComponent::keyPressed(const juce::KeyPress& key) {
    const auto mods = key.getModifiers();
    auto* focused = juce::Component::getCurrentlyFocusedComponent();
    if (dynamic_cast<juce::TextEditor*>(focused) != nullptr) return false;   // typing a tempo or a name

    if (key.isKeyCode(juce::KeyPress::spaceKey) && !mods.isAnyModifierKeyDown()) {
        if (auto* b = dynamic_cast<juce::Button*>(focused)) { b->triggerClick(); return true; }
        togglePlay();
        return true;
    }
    if (key.isKeyCode(juce::KeyPress::upKey) && mods.isCommandDown()) { changeTempo(+1, true); return true; }
    if (key.isKeyCode(juce::KeyPress::downKey) && mods.isCommandDown()) { changeTempo(-1, true); return true; }
    if (key.isKeyCode(juce::KeyPress::pageUpKey)) { changeTempo(+10, true); return true; }
    if (key.isKeyCode(juce::KeyPress::pageDownKey)) { changeTempo(-10, true); return true; }
    if (mods.isCommandDown() && key.getKeyCode() >= '1' && key.getKeyCode() <= '9') {
        const int i = key.getKeyCode() - '1';
        if (i < (int) mLib.styles().size()) { mStyle.setSelectedItemIndex(i, juce::dontSendNotification); chooseStyle(i, true); }
        return true;
    }
    if (mods.isAnyModifierKeyDown() && !mods.isShiftDown()) return false;
    switch (juce::CharacterFunctions::toLowerCase(key.getTextCharacter())) {
        case 'l': toggleListen(); return true;
        case 'f': fill(); return true;
        case 'e': ending(); return true;
        case 't': tapTempo(); return true;
        case 's': say(statusText()); return true;
        case 'b': togglePart(Part::bass, mBass, "Bass"); return true;
        case 'p': togglePart(Part::piano, mPiano, "Piano"); return true;
        case 'h': togglePart(Part::horns, mHorns, "Horns"); return true;
        case 'r': togglePart(Part::strings, mStrings, "Strings"); return true;
        case 'w': togglePart(Part::winds, mWinds, "Winds"); return true;
        case 'c': togglePart(Part::percussion, mPercussion, "Percussion"); return true;
        default: break;
    }
    return false;
}

// ─── Actions ────────────────────────────────────────────────────────────────
void MainComponent::say(const juce::String& text, bool interrupt) { ScreenReaderAnnouncer::announce(this, text, interrupt); }

juce::String MainComponent::styleName(int i) const {
    return (i >= 0 && i < (int) mLib.styles().size()) ? mLib.styles()[(size_t) i].name : juce::String();
}

void MainComponent::togglePlay() {
    if (mListening) { stopListening("Stopped listening"); return; }
    if (mLoadError.isNotEmpty()) { say(mLoadError); return; }
    const auto st = mEngine.getState();
    if (st == DrumEngine::State::stopped) {
        updateLiveListener(true);
        mEngine.start();
        say(mCountIn.getToggleState() ? "Counting in" : "Playing");
    } else {
        mEngine.stop();
        say("Stopped");
    }
}

void MainComponent::toggleListen() {
    if (mLoadError.isNotEmpty()) { say(mLoadError); return; }
    if (mListening) { stopListening("Stopped listening"); return; }
    if (mEngine.getState() != DrumEngine::State::stopped) mEngine.stop();
    auto* dev = mDevices.getCurrentAudioDevice();
    if (dev == nullptr || dev->getActiveInputChannels().countNumberOfSetBits() == 0) {
        say("No input is on. Choose your instrument's input in Audio settings first.");
        return;
    }
    mJam.setLatency(totalLatency());
    mJam.beginListening();
    updateLiveListener(true);
    mListening = true;
    mListenStartMs = juce::Time::currentTimeMillis();
    mListen.setButtonText("Stop listening (L)");
    say(mComeIn.getSelectedItemIndex() == 1 ? "Listening. Start playing on the one; the band comes in on your next bar line."
                                            : "Listening. Start playing; after a few notes the band comes in on your next beat.");
}

void MainComponent::stopListening(const juce::String& text) {
    mListening = false;
    mJam.cancelListening();
    mListen.setButtonText("Listen and start (L)");
    if (text.isNotEmpty()) say(text);
}

void MainComponent::fill() {
    if (mEngine.getState() == DrumEngine::State::playing) { mEngine.requestFill(); say("Fill", false); }
    else say("Not playing");
}

void MainComponent::ending() {
    if (mEngine.getState() == DrumEngine::State::playing || mEngine.getState() == DrumEngine::State::countIn) {
        mEngine.requestEnding();
        mEndingAsked = true;
        say("Ending", false);
    } else say("Not playing");
}

void MainComponent::tapTempo() {
    const double now = juce::Time::getMillisecondCounterHiRes();
    if (!mTaps.empty() && now - mTaps.back() > 2000.0) mTaps.clear();
    mTaps.push_back(now);
    if (mTaps.size() > 8) mTaps.erase(mTaps.begin());
    if (mTaps.size() < 4) { say(juce::String((int) mTaps.size())); return; }
    const double avg = (mTaps.back() - mTaps.front()) / (double) (mTaps.size() - 1);
    setTempo(60000.0 / avg, true);
}

void MainComponent::setTempo(double bpm, bool speak) {
    bpm = juce::jlimit(40.0, 240.0, std::round(bpm));
    mTempo.setValue(bpm, juce::dontSendNotification);
    mEngine.setTempo(bpm);
    if (speak) say(juce::String((int) bpm));
    saveSettings();
}

void MainComponent::changeTempo(double delta, bool speak) { setTempo(mTempo.getValue() + delta, speak); }

void MainComponent::chooseStyle(int index, bool speak) {
    if (index < 0) return;
    mEngine.setStyle(index);
    if (speak) say(styleName(index));
    saveSettings();
}

bool MainComponent::anyBand() const {
    for (auto* b : { &mBass, &mPiano, &mHorns, &mStrings, &mWinds, &mPercussion }) if (b->getToggleState()) return true;
    return false;
}

void MainComponent::togglePart(Part, juce::ToggleButton& b, const juce::String& name) {
    b.setToggleState(!b.getToggleState(), juce::sendNotificationSync);
    juce::String text = name + (b.getToggleState() ? " on" : " off");
    if (b.getToggleState() && mBandState.load() == 0) text << ". Its sounds are still loading";
    if (b.getToggleState() && mBandState.load() == 2) text << ". " << mBandError;
    say(text);
}

// The band's sounds load in the background (they take a few seconds); the drums can play meanwhile
void MainComponent::loadBand() {
    mPool.addJob([this] {
        auto set = std::make_unique<InstrumentSet>();
        juce::String err;
        const bool ok = set->load(mDataDir.getChildFile("instruments"), err);
        mEngine.setInstruments(std::move(set));
        if (!ok) mBandError = err.isNotEmpty() ? err : juce::String("The band's sounds are missing");
        mBandState.store(ok ? 1 : 2);
    });
}

// ─── Presets ────────────────────────────────────────────────────────────────
static std::unique_ptr<juce::XmlElement> readPresets(juce::PropertiesFile* s) {
    auto xml = s->getXmlValue("presets");
    return xml != nullptr ? std::move(xml) : std::make_unique<juce::XmlElement>("Presets");
}

void MainComponent::refreshPresets() {
    mPresets.clear(juce::dontSendNotification);
    auto xml = readPresets(mProps.getUserSettings());
    int id = 1;
    for (auto* p : xml->getChildIterator())
        mPresets.addItem(p->getStringAttribute("name"), id++);
    mDeletePreset.setEnabled(mPresets.getNumItems() > 0);
}

void MainComponent::savePreset() {
    auto* w = new juce::AlertWindow("Save as preset", "A name for this style and tempo:", juce::MessageBoxIconType::NoIcon, this);
    w->addTextEditor("name", styleName(mStyle.getSelectedItemIndex()) + " " + juce::String((int) mTempo.getValue())
                                 + (anyBand() ? " in " + mKey.getText() : juce::String()),
                     "Preset name");
    w->addButton("Save", 1, juce::KeyPress(juce::KeyPress::returnKey));
    w->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    w->enterModalState(true, juce::ModalCallbackFunction::create([this, w](int result) {
        const auto name = w->getTextEditorContents("name").trim();
        if (result != 1 || name.isEmpty()) return;
        auto* settings = mProps.getUserSettings();
        auto xml = readPresets(settings);
        for (auto* p : xml->getChildIterator())
            if (p->getStringAttribute("name") == name) { xml->removeChildElement(p, true); break; }
        auto* p = xml->createNewChildElement("Preset");
        p->setAttribute("name", name);
        p->setAttribute("style", mLib.styles().empty() ? juce::String() : mLib.styles()[(size_t) juce::jmax(0, mStyle.getSelectedItemIndex())].key);
        p->setAttribute("tempo", (int) mTempo.getValue());
        p->setAttribute("feel", mFeel.getSelectedItemIndex());
        p->setAttribute("fills", mFills.getSelectedItemIndex());
        p->setAttribute("key", mKey.getSelectedItemIndex() - 1);
        p->setAttribute("chords", mProg.getSelectedItemIndex());
        p->setAttribute("bass", mBass.getToggleState());
        p->setAttribute("piano", mPiano.getToggleState());
        p->setAttribute("horns", mHorns.getToggleState());
        p->setAttribute("strings", mStrings.getToggleState());
        p->setAttribute("winds", mWinds.getToggleState());
        p->setAttribute("percussion", mPercussion.getToggleState());
        p->setAttribute("bassSound", mBassSound.getSelectedItemIndex());
        settings->setValue("presets", xml.get());
        settings->saveIfNeeded();
        refreshPresets();
        say("Saved " + name);
    }), true);
}

void MainComponent::applyPreset(int index) {
    if (index < 0) return;
    auto xml = readPresets(mProps.getUserSettings());
    auto* p = xml->getChildElement(index);
    if (p == nullptr) return;
    const int style = mLib.indexOf(p->getStringAttribute("style"));
    if (style >= 0) { mStyle.setSelectedItemIndex(style, juce::dontSendNotification); chooseStyle(style, false); }
    setTempo(p->getIntAttribute("tempo", 100), false);
    mFeel.setSelectedItemIndex(p->getIntAttribute("feel", 1), juce::sendNotificationSync);
    mFills.setSelectedItemIndex(p->getIntAttribute("fills", 2), juce::sendNotificationSync);
    if (p->hasAttribute("key")) {
        mKey.setSelectedItemIndex(p->getIntAttribute("key", 4) + 1, juce::sendNotificationSync);
        mProg.setSelectedItemIndex(p->getIntAttribute("chords", 0), juce::sendNotificationSync);
        mBass.setToggleState(p->getBoolAttribute("bass"), juce::sendNotificationSync);
        mPiano.setToggleState(p->getBoolAttribute("piano"), juce::sendNotificationSync);
        mHorns.setToggleState(p->getBoolAttribute("horns"), juce::sendNotificationSync);
        mStrings.setToggleState(p->getBoolAttribute("strings"), juce::sendNotificationSync);
        mWinds.setToggleState(p->getBoolAttribute("winds"), juce::sendNotificationSync);
        mPercussion.setToggleState(p->getBoolAttribute("percussion"), juce::sendNotificationSync);
        mBassSound.setSelectedItemIndex(p->getIntAttribute("bassSound", 0), juce::sendNotificationSync);
    }
}

void MainComponent::deletePreset() {
    const int index = mPresets.getSelectedItemIndex();
    if (index < 0) { say("Choose the preset to delete in Presets first"); return; }
    const auto name = mPresets.getItemText(index);
    juce::AlertWindow::showOkCancelBox(juce::MessageBoxIconType::QuestionIcon, "Delete preset", "Delete the preset \"" + name + "\"?",
        "Delete", "Cancel", this, juce::ModalCallbackFunction::create([this, index, name](int result) {
            if (result != 1) return;
            auto* settings = mProps.getUserSettings();
            auto xml = readPresets(settings);
            if (auto* p = xml->getChildElement(index)) xml->removeChildElement(p, true);
            settings->setValue("presets", xml.get());
            settings->saveIfNeeded();
            refreshPresets();
            say("Deleted " + name);
        }));
}

// ─── Dialogs ────────────────────────────────────────────────────────────────
void MainComponent::showAudioSettings() {
    auto* sel = new juce::AudioDeviceSelectorComponent(mDevices, 0, 2, 2, 2, false, false, true, false);
    sel->setSize(520, 420);
    juce::DialogWindow::LaunchOptions o;
    o.content.setOwned(sel);
    o.dialogTitle = "Audio settings: choose your audio interface, its output, and the input your instrument is on";
    o.componentToCentreAround = this;
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = true;
    o.resizable = true;
    o.launchAsync();
}

void MainComponent::showAbout() {
    juce::String text;
    text << "1 Man Band " << JUCE_APPLICATION_VERSION_STRING << ": a band to play along with.\n\n"
         << keyHelp() << "\n\n"
         << "Drums: " << (mEngine.getKit() != nullptr ? mEngine.getKit()->getCredit() : juce::String()) << "\n\n"
         << "Basses: Black And Blue Basses and Meatbass by Karoryfer Lecolds (CC0). Piano: Salamander Grand Piano by Alexander Holm (CC BY 3.0). "
         << "Trumpet, trombone, strings, flute, clarinet and percussion: Versilian Studios VSCO 2 Community Edition (CC0). "
         << "Alto sax: Weresax by Karoryfer Lecolds (CC0).\n\n"
         << mLib.getCredit() << "\n\n"
         << "Made by BlindRyan with Claude. Free software (GPL 3).";
    juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::NoIcon, "About 1 Man Band", text, "Close", this);
}

// ─── Audio ──────────────────────────────────────────────────────────────────
void MainComponent::audioDeviceIOCallbackWithContext(const float* const* in, int numIn, float* const* out, int numOut,
                                                     int numSamples, const juce::AudioIODeviceCallbackContext&) {
    mEngine.process(in, numIn, out, numOut, numSamples);
}

void MainComponent::audioDeviceAboutToStart(juce::AudioIODevice* device) {
    mEngine.prepare(device->getCurrentSampleRate());
}

void MainComponent::changeListenerCallback(juce::ChangeBroadcaster*) {
    loadKitForCurrentRate();
    saveSettings();
}

void MainComponent::loadKitForCurrentRate() {
    auto* dev = mDevices.getCurrentAudioDevice();
    const double rate = dev != nullptr ? dev->getCurrentSampleRate() : 44100.0;
    if (rate <= 0 || (mEngine.getKit() != nullptr && std::abs(rate - mKitRate) < 1.0)) return;
    auto kit = std::make_unique<DrumKit>();
    juce::String err;
    if (!kit->load(mDataDir.getChildFile("kit"), rate, err)) { mLoadError = err; return; }
    mKitRate = rate;
    mEngine.setKit(std::move(kit));
}

// ─── Status ─────────────────────────────────────────────────────────────────
juce::String MainComponent::statusText() const {
    if (mLoadError.isNotEmpty()) return mLoadError;
    const juce::String style = styleName(mEngine.getStyle());
    const juce::String tempo = juce::String((int) std::round(mEngine.getTempo())) + " BPM";
    if (mListening) return mJam.listenStatus() == TempoListener::Status::hearing ? "Listening: hearing you" : "Listening: waiting for you to play";
    switch (mEngine.getState()) {
        case DrumEngine::State::stopped: {
            juce::String t = "Stopped. " + style + ", " + tempo;
            if (anyBand()) t << ", in " << mKey.getText();
            return t;
        }
        case DrumEngine::State::waiting: return "Coming in on the next bar, " + tempo;
        case DrumEngine::State::countIn: return "Counting in, " + tempo;
        case DrumEngine::State::playing: {
            juce::String t = "Playing " + style + ", " + tempo + ", bar " + juce::String(mEngine.getBar());
            Chord ch;
            if (anyBand() && mEngine.getCurrentChord(ch)) t << ", " << ch.name();
            if (mLive.isRunning()) t << ". You: " << mLive.describe();
            return t;
        }
    }
    return {};
}

// The chord listener runs while the band follows the player's chords or listens for the key
void MainComponent::updateLiveListener(bool restart) {
    if (!mReady) return;
    if (!listeningForChords()) { if (mLive.isRunning()) mLive.stop(); return; }
    if (restart || !mLive.isRunning()) {
        mLive.setLatency(totalLatency());
        mLive.start(mEngine.getSampleRate());
    }
}

void MainComponent::timerCallback() {
    mLive.poll();
    mJam.setLatency(totalLatency());
    if (mJam.poll()) {
        const double bpm = mJam.heardBpm();
        mTempo.setValue(std::round(bpm), juce::dontSendNotification);
        stopListening({});
        juce::String heard = "Heard " + juce::String((int) std::round(bpm)) + " beats per minute";
        if (mLive.isRunning()) if (auto c = mLive.lastHeard()) heard << ", " << c->name();
        say(heard, false);
    } else if (mListening && juce::Time::currentTimeMillis() - mListenStartMs > 60000) {
        stopListening("Stopped listening: no steady beat heard");
    }
    // Following the player: the tempo shown is the band's tempo now
    if (mEngine.getState() == DrumEngine::State::playing && std::abs(mTempo.getValue() - std::round(mEngine.getTempo())) >= 1.0)
        mTempo.setValue(std::round(mEngine.getTempo()), juce::dontSendNotification);
    const int st = (int) mEngine.getState();
    if (st != mLastState) {
        const bool playing = st != (int) DrumEngine::State::stopped;
        mPlay.setButtonText(playing ? "Stop (Space)" : "Start (Space)");
        if (!playing && mEndingAsked) say("Ended", false);   // the last crash has been played
        if (!playing) mEndingAsked = false;
        mLastState = st;
    }
    const auto s = statusText();
    if (mStatus.getText() != s) mStatus.setText(s, juce::dontSendNotification);
}

juce::int64 MainComponent::totalLatency() const {
    auto* dev = mDevices.getCurrentAudioDevice();
    const double rate = mEngine.getSampleRate();
    const juce::int64 lat = dev != nullptr ? dev->getInputLatencyInSamples() + dev->getOutputLatencyInSamples() : 0;
    return lat + (juce::int64) std::llround(mTiming.getValue() / 1000.0 * rate);
}

void MainComponent::saveSettings() {
    if (!mReady) return;   // not while the settings are being put back
    auto* s = mProps.getUserSettings();
    const int style = mStyle.getSelectedItemIndex();
    if (style >= 0 && style < (int) mLib.styles().size()) s->setValue("style", mLib.styles()[(size_t) style].key);
    s->setValue("tempo", mTempo.getValue());
    s->setValue("feel", mFeel.getSelectedItemIndex());
    s->setValue("fills", mFills.getSelectedItemIndex());
    s->setValue("countIn", mCountIn.getToggleState());
    s->setValue("monitor", mMonitor.getToggleState());
    s->setValue("comeIn", mComeIn.getSelectedItemIndex());
    s->setValue("followTiming", mFollowTiming.getToggleState());
    s->setValue("timingMs", mTiming.getValue());
    s->setValue("volumeDb", mVolume.getValue());
    s->setValue("key", mKey.getSelectedItemIndex() - 1);   // -1: listen for the key
    s->setValue("chords", mProg.getSelectedItemIndex());
    s->setValue("bass", mBass.getToggleState());
    s->setValue("piano", mPiano.getToggleState());
    s->setValue("horns", mHorns.getToggleState());
    s->setValue("strings", mStrings.getToggleState());
    s->setValue("winds", mWinds.getToggleState());
    s->setValue("percussion", mPercussion.getToggleState());
    s->setValue("bandVolumeDb", mBandVolume.getValue());
    s->setValue("bassSound", mBassSound.getSelectedItemIndex());
    if (auto xml = mDevices.createStateXml()) s->setValue("audio", xml.get());
    s->saveIfNeeded();
}

} // namespace drumbuddy
