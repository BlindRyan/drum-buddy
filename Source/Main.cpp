// SPDX-License-Identifier: GPL-3.0-or-later
// Drum Buddy: the application. Also, for testing without a window:
//   --render <out.wav> [--style rock] [--tempo 100] [--bars 8] [--feel 1] [--fills 4] [--rate 44100] [--countin]
//   --listen-test <in.wav>     prints the tempo and first bar line it hears
//   --data <folder>            where kit/ and grooves.json are

#include "MainComponent.h"

using namespace drumbuddy;

static juce::File findDataDir(const juce::StringArray& args) {
    const int i = args.indexOf("--data");
    if (i >= 0 && i + 1 < args.size()) return juce::File::getCurrentWorkingDirectory().getChildFile(args[i + 1]);
    const auto env = juce::SystemStats::getEnvironmentVariable("DRUMBUDDY_DATA", {});
    if (env.isNotEmpty()) return juce::File(env);
    const auto exe = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
   #if JUCE_MAC
    const auto res = exe.getParentDirectory().getParentDirectory().getChildFile("Resources").getChildFile("DrumBuddyData");
    if (res.isDirectory()) return res;
   #endif
    return exe.getParentDirectory().getChildFile("DrumBuddyData");
}

static juce::String argAfter(const juce::StringArray& args, const juce::String& name, const juce::String& def) {
    const int i = args.indexOf(name);
    return (i >= 0 && i + 1 < args.size()) ? args[i + 1] : def;
}

static int runRender(const juce::StringArray& args) {
    const juce::File out = juce::File::getCurrentWorkingDirectory().getChildFile(argAfter(args, "--render", "drums.wav"));
    const juce::File data = findDataDir(args);
    const double rate = argAfter(args, "--rate", "44100").getDoubleValue();
    GrooveLibrary lib;
    juce::String err;
    if (!lib.load(data.getChildFile("grooves.json"), err)) { std::cerr << err << std::endl; return 1; }
    auto kit = std::make_unique<DrumKit>();
    if (!kit->load(data.getChildFile("kit"), rate, err)) { std::cerr << err << std::endl; return 1; }
    DrumEngine engine;
    engine.setLibrary(&lib);
    engine.setKit(std::move(kit));
    engine.prepare(rate);
    const int style = juce::jmax(0, lib.indexOf(argAfter(args, "--style", "rock")));
    engine.setStyle(style);
    const double tempo = argAfter(args, "--tempo", "100").getDoubleValue();
    engine.setTempo(tempo);
    engine.setBusy(argAfter(args, "--feel", "1").getIntValue());
    engine.setAutoFill(argAfter(args, "--fills", "4").getIntValue());
    engine.setCountIn(args.contains("--countin"));
    const int bars = argAfter(args, "--bars", "8").getIntValue();
    engine.start();
    const int n = (int) (rate * 60.0 / tempo * 4.0 * (bars + (args.contains("--countin") ? 1 : 0)) + rate * 2.0);
    juce::AudioBuffer<float> buf(2, n);
    // stop with an ending after the bars
    const int endAt = (int) (rate * 60.0 / tempo * 4.0 * (bars - 1 + (args.contains("--countin") ? 1 : 0)) + rate * 60.0 / tempo);
    juce::AudioBuffer<float> first(2, endAt), rest(2, n - endAt);
    engine.renderOffline(first);
    engine.requestEnding();
    engine.renderOffline(rest);
    for (int ch = 0; ch < 2; ++ch) { buf.copyFrom(ch, 0, first, ch, 0, endAt); buf.copyFrom(ch, endAt, rest, ch, 0, n - endAt); }
    out.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(new juce::FileOutputStream(out), rate, 2, 24, {}, 0));
    if (w == nullptr) { std::cerr << "Can't write " << out.getFullPathName() << std::endl; return 1; }
    w->writeFromAudioSampleBuffer(buf, 0, n);
    std::cout << "Rendered " << lib.styles()[(size_t) style].name << " at " << tempo << " BPM to " << out.getFullPathName()
              << ", peak " << juce::Decibels::gainToDecibels(buf.getMagnitude(0, n)) << " dB" << std::endl;
    return 0;
}

static int runListenTest(const juce::StringArray& args) {
    const juce::File in = juce::File::getCurrentWorkingDirectory().getChildFile(argAfter(args, "--listen-test", ""));
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> r(fm.createReaderFor(in));
    if (r == nullptr) { std::cerr << "Can't read " << in.getFullPathName() << std::endl; return 1; }
    juce::AudioBuffer<float> buf((int) r->numChannels, (int) r->lengthInSamples);
    r->read(&buf, 0, buf.getNumSamples(), 0, true, true);
    std::vector<float> mono((size_t) buf.getNumSamples());
    for (int i = 0; i < buf.getNumSamples(); ++i) {
        float s = 0; for (int ch = 0; ch < buf.getNumChannels(); ++ch) s += buf.getSample(ch, i);
        mono[(size_t) i] = s / buf.getNumChannels();
    }
    const auto res = TempoListener::analyseOffline(mono.data(), (int) mono.size(), r->sampleRate);
    std::cout << "Tempo " << res.bpm << " BPM, a bar line at " << res.downbeatClock / r->sampleRate << " s, confidence "
              << res.confidence << std::endl;
    return res.bpm > 0 ? 0 : 2;
}

class DrumBuddyApp : public juce::JUCEApplication {
public:
    const juce::String getApplicationName() override { return "Drum Buddy"; }
    const juce::String getApplicationVersion() override { return JUCE_APPLICATION_VERSION_STRING; }
    bool moreThanOneInstanceAllowed() override { return false; }

    void initialise(const juce::String& commandLine) override {
        const auto args = juce::StringArray::fromTokens(commandLine, true);
        if (args.contains("--render")) { setApplicationReturnValue(runRender(args)); quit(); return; }
        if (args.contains("--listen-test")) { setApplicationReturnValue(runListenTest(args)); quit(); return; }

        juce::PropertiesFile::Options o;
        o.applicationName = "Drum Buddy";
        o.filenameSuffix = ".settings";
        o.folderName = "Drum Buddy";
        o.osxLibrarySubFolder = "Application Support";
        mProps.setStorageParameters(o);

        auto saved = mProps.getUserSettings()->getXmlValue("audio");
        const auto err = mDevices.initialise(2, 2, saved.get(), true);
        if (err.isNotEmpty()) std::cerr << "Audio: " << err << std::endl;

        mWindow = std::make_unique<MainWindow>(new MainComponent(mDevices, mProps, findDataDir(args)));
    }

    void shutdown() override {
        mWindow.reset();
        mDevices.closeAudioDevice();
    }

    void systemRequestedQuit() override { quit(); }
    void anotherInstanceStarted(const juce::String&) override {
        if (mWindow != nullptr) mWindow->toFront(true);
    }

private:
    class MainWindow : public juce::DocumentWindow {
    public:
        explicit MainWindow(juce::Component* content)
            : DocumentWindow("Drum Buddy", juce::Desktop::getInstance().getDefaultLookAndFeel()
                             .findColour(juce::ResizableWindow::backgroundColourId), DocumentWindow::allButtons) {
            setUsingNativeTitleBar(true);
            setContentOwned(content, true);
            setResizable(true, false);
            centreWithSize(getWidth(), getHeight());
            setVisible(true);
        }
        void closeButtonPressed() override { juce::JUCEApplication::getInstance()->systemRequestedQuit(); }
    };

    juce::AudioDeviceManager mDevices;
    juce::ApplicationProperties mProps;
    std::unique_ptr<MainWindow> mWindow;
};

START_JUCE_APPLICATION(DrumBuddyApp)
