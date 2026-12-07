// SPDX-License-Identifier: GPL-3.0-or-later

#include "PluginProcessor.h"
#include "PluginEditor.h"

namespace drumbuddy {

static const int kFillBars[] = { 0, 4, 8, 16 };
static const char* const kParamIds[] = { "style", "feel", "fills", "volume", "key", "chords",
                                          "bass", "piano", "horns", "strings", "winds", "percussion", "bassSound", "bandVolume" };
static const char* const kPartIds[] = { "bass", "piano", "horns", "strings", "winds", "percussion" };
static const char* const kPartNames[] = { "Bass", "Piano", "Horns", "Strings", "Winds", "Percussion" };

// The drum sounds and grooves: inside the plugin (1 Man Band.vst3/Contents/Resources/1ManBandData), or the
// folder in DRUMBUDDY_DATA, or 1 Man Band's folder in the shared application data
static juce::File findDataDir() {
    const auto env = juce::SystemStats::getEnvironmentVariable("DRUMBUDDY_DATA", {});
    if (env.isNotEmpty() && juce::File(env).isDirectory()) return juce::File(env);
    const auto module = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
    const auto inBundle = module.getParentDirectory().getParentDirectory().getChildFile("Resources").getChildFile("1ManBandData");
    if (inBundle.isDirectory()) return inBundle;
    const auto beside = module.getParentDirectory().getChildFile("1ManBandData");
    if (beside.isDirectory()) return beside;
    return juce::File::getSpecialLocation(juce::File::commonApplicationDataDirectory)
        .getChildFile("1 Man Band").getChildFile("1ManBandData");
}

juce::StringArray DrumBuddyProcessor::styleNames(const GrooveLibrary& lib) {
    juce::StringArray names;
    for (const auto& s : lib.styles()) names.add(s.name);
    if (names.isEmpty()) names.add("Rock");
    return names;
}

DrumBuddyProcessor::DrumBuddyProcessor()
    : juce::AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      mDataDir(findDataDir()),
      mParams(*this, nullptr, "DrumBuddy", (mLib.load(mDataDir.getChildFile("grooves.json"), mLibError), makeLayout())) {
    mEngine.setLibrary(&mLib);
    for (auto* id : kParamIds) mParams.addParameterListener(id, this);
    applyParams();
}

DrumBuddyProcessor::~DrumBuddyProcessor() {
    for (auto* id : kParamIds) mParams.removeParameterListener(id, this);
    mLoader.stopThread(10000);
}

juce::AudioProcessorValueTreeState::ParameterLayout DrumBuddyProcessor::makeLayout() {
    juce::AudioProcessorValueTreeState::ParameterLayout layout;
    const auto styles = styleNames(mLib);
    const int rock = juce::jmax(0, mLib.indexOf("rock"));
    layout.add(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID { "style", 1 }, "Style", styles, rock));
    layout.add(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID { "feel", 1 }, "Feel",
                                                            juce::StringArray { "Simple", "Normal", "Busy" }, 1));
    layout.add(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID { "fills", 1 }, "Automatic fills",
                                                            juce::StringArray { "Off", "Every 4 bars", "Every 8 bars", "Every 16 bars" }, 2));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "volume", 1 }, "Drum volume", juce::NormalisableRange<float>(-40.0f, 6.0f, 0.5f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel("dB")));
    // The band
    juce::StringArray keys, chords { "The style's usual chords" };
    for (int i = 0; i < Key::count(); ++i) keys.add(Key::fromIndex(i).name());
    for (const auto& p : progressions()) chords.add(p.name);
    layout.add(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID { "key", 1 }, "Key", keys, 4));
    layout.add(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID { "chords", 1 }, "Chords", chords, 0));
    for (int i = 0; i < kNumParts; ++i)
        layout.add(std::make_unique<juce::AudioParameterBool>(juce::ParameterID { kPartIds[i], 1 }, kPartNames[i], false));
    layout.add(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID { "bassSound", 1 }, "Bass sound", DrumEngine::bassSoundNames(), 0));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "bandVolume", 1 }, "Band volume", juce::NormalisableRange<float>(-40.0f, 6.0f, 0.5f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel("dB")));
    return layout;
}

void DrumBuddyProcessor::parameterChanged(const juce::String&, float) { applyParams(); }

void DrumBuddyProcessor::applyParams() {
    auto get = [this](const char* id) { return mParams.getRawParameterValue(id)->load(); };
    mEngine.setStyle(juce::jlimit(0, juce::jmax(0, (int) mLib.styles().size() - 1), (int) std::lround(get("style"))));
    mEngine.setBusy((int) std::lround(get("feel")));
    mEngine.setAutoFill(kFillBars[juce::jlimit(0, 3, (int) std::lround(get("fills")))]);
    mEngine.setVolume(juce::Decibels::decibelsToGain(get("volume"), -40.0f));
    const Key key = Key::fromIndex(juce::jlimit(0, 23, (int) std::lround(get("key"))));
    if (key.toIndex() != mEngine.getKey().toIndex()) mEngine.setKey(key);
    const int prog = (int) std::lround(get("chords")) - 1;
    if (prog != mEngine.getProgression()) mEngine.setProgression(prog);
    for (int i = 0; i < kNumParts; ++i) mEngine.setPart((Part) i, get(kPartIds[i]) > 0.5f);
    mEngine.setBandVolume(juce::Decibels::decibelsToGain(get("bandVolume"), -40.0f));
    mEngine.setBassSound((int) std::lround(get("bassSound")));
}

bool DrumBuddyProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const {
    const auto out = layouts.getMainOutputChannelSet();
    return out == juce::AudioChannelSet::stereo() || out == juce::AudioChannelSet::mono();
}

void DrumBuddyProcessor::prepareToPlay(double sampleRate, int) {
    mEngine.prepare(sampleRate);
    if (std::abs(mKitRate.load() - sampleRate) > 0.5 && !mKitLoading.load()) loadKit(sampleRate);
}

void DrumBuddyProcessor::loadKit(double sampleRate) {
    mLoader.stopThread(10000);
    mLoader.rate = sampleRate;
    mKitLoading.store(true);
    mLoader.startThread();
}

void DrumBuddyProcessor::KitLoader::run() {
    if (!mOwner.mBandLoaded) {
        auto set = std::make_unique<InstrumentSet>();
        juce::String e;
        set->load(mOwner.mDataDir.getChildFile("instruments"), e);
        mOwner.mEngine.setInstruments(std::move(set));
        mOwner.mBandLoaded = true;
    }
    juce::String error;
    auto kit = std::make_unique<DrumKit>();
    if (kit->load(mOwner.mDataDir.getChildFile("kit"), rate, error)) {
        mOwner.mEngine.setKit(std::move(kit));
        mOwner.mKitRate.store(rate);
        error = {};
    } else if (error.isEmpty()) {
        error = "The drum sounds could not be loaded";
    }
    {
        const juce::ScopedLock sl(mOwner.mErrorLock);
        mOwner.mKitError = error;
    }
    mOwner.mKitLoading.store(false);
}

void DrumBuddyProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) {
    juce::ScopedNoDenormals noDenormals;
    DrumEngine::HostPosition hp;
    if (auto* ph = getPlayHead())
        if (const auto pos = ph->getPosition()) {
            hp.playing = pos->getIsPlaying();
            if (const auto bpm = pos->getBpm()) hp.bpm = *bpm;
            if (const auto ppq = pos->getPpqPosition()) hp.ppq = *ppq;
            else hp.playing = false;   // without a position the drums can't follow
            if (const auto bar = pos->getPpqPositionOfLastBarStart()) hp.barStartPpq = *bar;
        }
    mHostBpm.store(hp.bpm);
    mHostIsPlaying.store(hp.playing);

    const int n = buffer.getNumSamples();
    if (buffer.getNumChannels() >= 2) {
        mEngine.processHost(buffer.getArrayOfWritePointers(), 2, n, hp);
    } else {
        juce::AudioBuffer<float> stereo(2, n);
        mEngine.processHost(stereo.getArrayOfWritePointers(), 2, n, hp);
        buffer.copyFrom(0, 0, stereo, 0, 0, n);
        buffer.addFrom(0, 0, stereo, 1, 0, n);
        buffer.applyGain(0.5f);
    }
    for (int ch = 2; ch < buffer.getNumChannels(); ++ch) buffer.clear(ch, 0, n);
}

juce::String DrumBuddyProcessor::statusText() const {
    if (mLibError.isNotEmpty()) return "Problem: " + mLibError + ". Looked in " + mDataDir.getFullPathName();
    {
        const juce::ScopedLock sl(mErrorLock);
        if (mKitError.isNotEmpty()) return "Problem: " + mKitError + ". Looked in " + mDataDir.getFullPathName();
    }
    if (mKitLoading.load() || mKitRate.load() <= 0.0) return "Loading the drum sounds";
    const int style = mEngine.getStyle();
    const auto name = juce::isPositiveAndBelow(style, (int) mLib.styles().size()) ? mLib.styles()[(size_t) style].name : juce::String();
    const auto bpm = juce::String(std::lround(mHostBpm.load())) + " BPM";
    if (!mHostIsPlaying.load()) return "Ready. " + name + ", " + bpm + ". The drums play when the project plays";
    if (mEngine.getState() == DrumEngine::State::stopped) return "Ended. They start again next time the project plays";
    juce::String t = "Playing " + name + ", " + bpm + ", bar " + juce::String(mEngine.getBar());
    Chord ch;
    if (mEngine.getCurrentChord(ch)) for (int i = 0; i < kNumParts; ++i) if (mEngine.getPart((Part) i)) { t << ", " << ch.name(); break; }
    return t;
}

void DrumBuddyProcessor::getStateInformation(juce::MemoryBlock& dest) {
    auto state = mParams.copyState();
    // The style by its name too, so a project keeps its style if more styles are added later
    const int style = (int) std::lround(mParams.getRawParameterValue("style")->load());
    if (juce::isPositiveAndBelow(style, (int) mLib.styles().size())) state.setProperty("styleKey", mLib.styles()[(size_t) style].key, nullptr);
    if (auto xml = state.createXml()) copyXmlToBinary(*xml, dest);
}

void DrumBuddyProcessor::setStateInformation(const void* data, int size) {
    auto xml = getXmlFromBinary(data, size);
    if (xml == nullptr || !xml->hasTagName(mParams.state.getType())) return;
    auto state = juce::ValueTree::fromXml(*xml);
    mParams.replaceState(state);
    const int byKey = mLib.indexOf(state.getProperty("styleKey").toString());
    if (byKey >= 0)
        if (auto* p = mParams.getParameter("style"))
            p->setValueNotifyingHost(p->convertTo0to1((float) byKey));
    applyParams();
}

juce::AudioProcessorEditor* DrumBuddyProcessor::createEditor() { return new DrumBuddyEditor(*this); }

} // namespace drumbuddy

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new drumbuddy::DrumBuddyProcessor(); }
