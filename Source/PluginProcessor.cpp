// SPDX-License-Identifier: GPL-3.0-or-later

#include "PluginProcessor.h"
#include "PluginEditor.h"

namespace drumbuddy {

static const int kFillBars[] = { 0, 4, 8, 16 };

// The drum sounds and grooves: inside the plugin (Drum Buddy.vst3/Contents/Resources/DrumBuddyData), or the
// folder in DRUMBUDDY_DATA, or Drum Buddy's folder in the shared application data
static juce::File findDataDir() {
    const auto env = juce::SystemStats::getEnvironmentVariable("DRUMBUDDY_DATA", {});
    if (env.isNotEmpty() && juce::File(env).isDirectory()) return juce::File(env);
    const auto module = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
    const auto inBundle = module.getParentDirectory().getParentDirectory().getChildFile("Resources").getChildFile("DrumBuddyData");
    if (inBundle.isDirectory()) return inBundle;
    const auto beside = module.getParentDirectory().getChildFile("DrumBuddyData");
    if (beside.isDirectory()) return beside;
    return juce::File::getSpecialLocation(juce::File::commonApplicationDataDirectory)
        .getChildFile("Drum Buddy").getChildFile("DrumBuddyData");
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
    for (auto* id : { "style", "feel", "fills", "volume" }) mParams.addParameterListener(id, this);
    applyParams();
}

DrumBuddyProcessor::~DrumBuddyProcessor() {
    for (auto* id : { "style", "feel", "fills", "volume" }) mParams.removeParameterListener(id, this);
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
    return layout;
}

void DrumBuddyProcessor::parameterChanged(const juce::String&, float) { applyParams(); }

void DrumBuddyProcessor::applyParams() {
    auto get = [this](const char* id) { return mParams.getRawParameterValue(id)->load(); };
    mEngine.setStyle(juce::jlimit(0, juce::jmax(0, (int) mLib.styles().size() - 1), (int) std::lround(get("style"))));
    mEngine.setBusy((int) std::lround(get("feel")));
    mEngine.setAutoFill(kFillBars[juce::jlimit(0, 3, (int) std::lround(get("fills")))]);
    mEngine.setVolume(juce::Decibels::decibelsToGain(get("volume"), -40.0f));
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
    return "Playing " + name + ", " + bpm + ", bar " + juce::String(mEngine.getBar());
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
