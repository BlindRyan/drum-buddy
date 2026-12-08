// SPDX-License-Identifier: GPL-3.0-or-later
// 1 Man Band: the application. Also, for testing without a window:
//   --render <out.wav> [--style rock] [--tempo 100] [--bars 8] [--feel 1] [--fills 4] [--rate 44100] [--countin]
//   --listen-test <in.wav>     prints the tempo and first bar line it hears
//   --jam-test [--tempo 100] [--drift 8] [--jitter 15] [--latency 20] [--latency-error 0] [--eighths] [--next-bar]
//                              a pretend player (with drifting tempo) plays; the band listens, comes in and follows
//   --data <folder>            where kit/ and grooves.json are

#include "MainComponent.h"
#include "ChordListener.h"
#include "LiveListener.h"
#include "JamController.h"
#include <set>

using namespace drumbuddy;

static juce::File findDataDir(const juce::StringArray& args) {
    const int i = args.indexOf("--data");
    if (i >= 0 && i + 1 < args.size()) return juce::File::getCurrentWorkingDirectory().getChildFile(args[i + 1]);
    const auto env = juce::SystemStats::getEnvironmentVariable("DRUMBUDDY_DATA", {});
    if (env.isNotEmpty()) return juce::File(env);
    const auto exe = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
   #if JUCE_MAC
    const auto res = exe.getParentDirectory().getParentDirectory().getChildFile("Resources").getChildFile("1ManBandData");
    if (res.isDirectory()) return res;
   #endif
    return exe.getParentDirectory().getChildFile("1ManBandData");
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
    // The band: --band bass,piano,horns  --key 4 (E major; 12-23 minor)  --prog 0..11
    const auto band = argAfter(args, "--band", "");
    if (band.isNotEmpty()) {
        auto set = std::make_unique<InstrumentSet>();
        juce::String e;
        if (!set->load(data.getChildFile("instruments"), e)) std::cerr << e << std::endl;
        engine.setInstruments(std::move(set));
        engine.setPart(Part::bass, band.contains("bass"));
        engine.setPart(Part::piano, band.contains("piano"));
        engine.setPart(Part::horns, band.contains("horns"));
        engine.setPart(Part::strings, band.contains("strings"));
        engine.setPart(Part::winds, band.contains("winds"));
        engine.setPart(Part::percussion, band.contains("percussion"));
        engine.setKey(Key::fromIndex(argAfter(args, "--key", "4").getIntValue()));
        engine.setProgression(argAfter(args, "--prog", "-1").getIntValue());
        engine.setBassSound(argAfter(args, "--basssound", "0").getIntValue());
    }
    if (args.contains("--nodrums")) engine.setVolume(0.0f);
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

// Pretends to be a DAW: plays from the middle of bar 1, loops bars 2-3 once, stops, then plays from the start.
// Prints where the drummer's bars begin, to check they stay on the host's bar lines.
static int runHostTest(const juce::StringArray& args) {
    const juce::File out = juce::File::getCurrentWorkingDirectory().getChildFile(argAfter(args, "--host-test", "host.wav"));
    const juce::File data = findDataDir(args);
    const double rate = 48000.0, bpm = argAfter(args, "--tempo", "120").getDoubleValue();
    const int block = argAfter(args, "--block", "512").getIntValue();
    GrooveLibrary lib;
    juce::String err;
    if (!lib.load(data.getChildFile("grooves.json"), err)) { std::cerr << err << std::endl; return 1; }
    auto kit = std::make_unique<DrumKit>();
    if (!kit->load(data.getChildFile("kit"), rate, err)) { std::cerr << err << std::endl; return 1; }
    DrumEngine engine;
    engine.setLibrary(&lib);
    engine.setKit(std::move(kit));
    engine.prepare(rate);
    engine.setStyle(juce::jmax(0, lib.indexOf("rock")));
    engine.setAutoFill(4);
    const double ppqPerSample = bpm / 60.0 / rate;
    juce::AudioBuffer<float> all(2, (int) (rate * 40)), tmp(2, block);
    int written = 0, lastBar = -1, lastState = -1;
    auto run = [&](double fromPpq, double toPpq, bool playing) {
        double ppq = fromPpq;
        const int blocks = playing ? (int) std::ceil((toPpq - fromPpq) / ppqPerSample / block) : (int) (rate * 0.5 / block);
        for (int b = 0; b < blocks && written + block <= all.getNumSamples(); ++b) {
            DrumEngine::HostPosition hp;
            hp.playing = playing; hp.bpm = bpm; hp.ppq = ppq;
            hp.barStartPpq = std::floor(ppq / 4.0 + 1e-9) * 4.0;
            engine.processHost(nullptr, 0, tmp.getArrayOfWritePointers(), 2, block, hp);
            for (int ch = 0; ch < 2; ++ch) all.copyFrom(ch, written, tmp, ch, 0, block);
            if (engine.getBar() != lastBar || (int) engine.getState() != lastState)
                std::cout << "host ppq " << juce::String(ppq, 3) << ": drummer bar " << engine.getBar() << ", state " << (int) engine.getState() << std::endl;
            lastBar = engine.getBar(); lastState = (int) engine.getState();
            written += block;
            if (playing) ppq += block * ppqPerSample;
        }
        return ppq;
    };
    run(1.5, 12.0, true);    // from beat 2.5 of bar 1 to the end of bar 3
    run(4.0, 12.0, true);    // loop back to bar 2
    run(0, 0, false);        // stop
    run(0.0, 16.0, true);    // play from the start
    engine.requestEnding();
    run(16.0, 24.0, true);
    out.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(new juce::FileOutputStream(out), rate, 2, 24, {}, 0));
    if (w != nullptr) w->writeFromAudioSampleBuffer(all, 0, written);
    std::cout << "peak " << juce::Decibels::gainToDecibels(all.getMagnitude(0, written)) << " dB" << std::endl;
    return 0;
}

// Test aid: the chords heard in a recording that starts on a bar line at a known tempo, a bar per line
static int runChordTest(const juce::StringArray& args) {
    const juce::File in = juce::File::getCurrentWorkingDirectory().getChildFile(argAfter(args, "--chord-test", ""));
    const double bpm = argAfter(args, "--tempo", "100").getDoubleValue();
    const int keyIndex = argAfter(args, "--key", "-1").getIntValue();
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> r(fm.createReaderFor(in));
    if (r == nullptr) { std::cerr << "Can't read " << in.getFullPathName() << std::endl; return 1; }
    const int n = (int) r->lengthInSamples;
    juce::AudioBuffer<float> b((int) r->numChannels, n);
    r->read(&b, 0, n, 0, true, true);
    const int decim = juce::jmax(1, (int) std::lround(r->sampleRate / 11025.0));
    std::vector<float> mono((size_t) (n / decim));
    for (size_t i = 0; i < mono.size(); ++i) {
        float s = 0;
        for (int k = 0; k < decim; ++k) for (int ch = 0; ch < b.getNumChannels(); ++ch) s += b.getSample(ch, (int) i * decim + k);
        mono[i] = s / (float) (decim * b.getNumChannels());
    }
    ChromaAnalyser an;
    an.prepare(r->sampleRate, decim);
    an.push(mono.data(), (int) mono.size(), 0);
    const double spb = r->sampleRate * 60.0 / bpm;
    std::optional<Key> key;
    if (keyIndex >= 0) key = Key::fromIndex(keyIndex);
    KeyFinder kf;
    ChordFollower follower;
    const int halves = (int) (n / (2.0 * spb));
    juce::String line;
    for (int h = 0; h < halves; ++h) {
        Chroma c {}, bass {};
        const bool heard = beatChroma(an.frames(), (juce::int64) (h * 2 * spb), (juce::int64) ((h + 1) * 2 * spb), r->sampleRate, an.noiseFloor(), c, bass);
        if (heard) kf.add(c, 1.0f);
        float kconf = 0;
        const auto heardKey = kf.key(kconf);
        const auto g = guessChord(c, bass, key ? key : (kconf > 0.08f ? heardKey : std::nullopt));
        const bool ok = heard && g.confidence > 0.02f;
        follower.halfHeard(h / 2 + 1, h % 2, ok ? std::optional<Chord>(g.chord) : std::nullopt);
        line << (ok ? g.chord.symbol() : juce::String("-")) << " ";
        if (h % 2 == 1) {
            const auto p = follower.predict(h / 2 + 2);
            std::cout << "bar " << (h / 2 + 1) << ": " << line << "  cycle " << follower.cycleLength()
                      << ", next bar predicted " << (p ? p->a.symbol() + (p->changeBeat < 4 ? " " + p->b.symbol() : juce::String()) : juce::String("?")) << std::endl;
            line.clear();
        }
    }
    float kc = 0;
    if (auto k = kf.key(kc)) std::cout << "key heard: " << k->name() << " (confidence " << kc << ")" << std::endl;
    return 0;
}

// Test aid: plays a recording into the band as if it were the player (starting on a bar line, at a known tempo),
// with the band following the chords live; prints the chord the band played on each beat
static int runFollowTest(const juce::StringArray& args) {
    const juce::File in = juce::File::getCurrentWorkingDirectory().getChildFile(argAfter(args, "--follow-test", ""));
    const juce::File data = findDataDir(args);
    const double bpm = argAfter(args, "--tempo", "100").getDoubleValue();
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> r(fm.createReaderFor(in));
    if (r == nullptr) { std::cerr << "Can't read " << in.getFullPathName() << std::endl; return 1; }
    const double rate = r->sampleRate;
    const int n = (int) r->lengthInSamples;
    juce::AudioBuffer<float> input(2, n);
    r->read(&input, 0, n, 0, true, true);
    GrooveLibrary lib;
    juce::String err;
    lib.load(data.getChildFile("grooves.json"), err);
    auto kit = std::make_unique<DrumKit>();
    kit->load(data.getChildFile("kit"), rate, err);
    auto set = std::make_unique<InstrumentSet>();
    set->load(data.getChildFile("instruments"), err);
    DrumEngine engine;
    engine.setLibrary(&lib);
    engine.setKit(std::move(kit));
    engine.setInstruments(std::move(set));
    engine.prepare(rate);
    engine.setStyle(juce::jmax(0, lib.indexOf(argAfter(args, "--style", "rock"))));
    engine.setAutoFill(0);
    for (auto p : { Part::bass, Part::piano }) engine.setPart(p, true);
    engine.setProgression(DrumEngine::kFollow);
    LiveListener live(engine);
    const int keyIndex = argAfter(args, "--key", "-1").getIntValue();
    if (keyIndex >= 0) { live.setChosenKey(Key::fromIndex(keyIndex)); engine.setKey(Key::fromIndex(keyIndex)); }
    live.start(rate);
    const double spb = rate * 60.0 / bpm;
    engine.startAt((juce::int64) (4 * spb), bpm);   // the band comes in on the player's second bar
    const int block = 512;
    juce::AudioBuffer<float> out(2, n), tmp(2, block);
    std::map<int, juce::String> played;
    int lastBeat = -1;
    for (int pos = 0; pos + block <= n; pos += block) {
        const float* ins[2] = { input.getReadPointer(0, pos), input.getReadPointer(1, pos) };
        engine.process(ins, 2, tmp.getArrayOfWritePointers(), 2, block);
        for (int ch = 0; ch < 2; ++ch) out.copyFrom(ch, pos, tmp, ch, 0, block);
        if ((pos / block) % 4 == 0) live.poll();
        int bar = 0, bpb = 4;
        juce::int64 barStart = 0;
        double sp = 0;
        if (engine.getTimeline(bar, barStart, sp, bpb)) {
            const int beat = (int) ((pos + block - barStart) / sp);
            const int key = bar * 4 + beat;
            if (key != lastBeat) {
                Chord c;
                played[bar] << (engine.getCurrentChord(c) ? c.symbol() : juce::String("-")) << " ";
                lastBeat = key;
            }
        }
    }
    for (const auto& [bar, text] : played) std::cout << "band bar " << bar << " (player's bar " << bar + 1 << "): " << text << std::endl;
    std::cout << "listener: " << live.describe() << std::endl;
    const auto outFile = juce::File::getCurrentWorkingDirectory().getChildFile(argAfter(args, "--out", "follow.wav"));
    outFile.deleteFile();
    juce::WavAudioFormat wav;
    out.addFrom(0, 0, input, 0, 0, n, 0.7f);
    out.addFrom(1, 0, input, 1, 0, n, 0.7f);
    std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(new juce::FileOutputStream(outFile), rate, 2, 24, {}, 0));
    if (w != nullptr) w->writeFromAudioSampleBuffer(out, 0, n);
    return 0;
}

// Test aid: a pretend DAW with "wait for me" on: the project plays from bar 1, the player (a recording) starts
// part way through bar 2; prints when the band comes in and the chords it plays
static int runWaitTest(const juce::StringArray& args) {
    const juce::File in = juce::File::getCurrentWorkingDirectory().getChildFile(argAfter(args, "--wait-test", ""));
    const juce::File data = findDataDir(args);
    const double bpm = argAfter(args, "--tempo", "100").getDoubleValue();
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> r(fm.createReaderFor(in));
    if (r == nullptr) return 1;
    const double rate = r->sampleRate;
    const double spb = rate * 60.0 / bpm;
    const int offset = (int) (spb * argAfter(args, "--start-beat", "4").getDoubleValue());   // when the player starts (beats from the project start)
    const int n = (int) r->lengthInSamples + offset;
    juce::AudioBuffer<float> input(2, n);
    input.clear();
    r->read(&input, offset, (int) r->lengthInSamples, 0, true, true);
    GrooveLibrary lib;
    juce::String err;
    lib.load(data.getChildFile("grooves.json"), err);
    auto kit = std::make_unique<DrumKit>();
    kit->load(data.getChildFile("kit"), rate, err);
    auto set = std::make_unique<InstrumentSet>();
    set->load(data.getChildFile("instruments"), err);
    DrumEngine engine;
    engine.setLibrary(&lib);
    engine.setKit(std::move(kit));
    engine.setInstruments(std::move(set));
    engine.prepare(rate);
    engine.setStyle(juce::jmax(0, lib.indexOf("pop")));
    engine.setAutoFill(0);
    for (auto p : { Part::bass, Part::piano }) engine.setPart(p, true);
    engine.setProgression(DrumEngine::kFollow);
    engine.setWaitForPlayer(true);
    LiveListener live(engine);
    live.start(rate);
    const int block = 512;
    juce::AudioBuffer<float> tmp(2, block);
    int lastBar = -1;
    bool wasWaiting = true;
    for (int pos = 0; pos + block <= n; pos += block) {
        DrumEngine::HostPosition hp;
        hp.playing = true; hp.bpm = bpm; hp.ppq = pos / spb;
        hp.barStartPpq = std::floor(hp.ppq / 4.0 + 1e-9) * 4.0;
        // the plugin's input and output share the buffer
        tmp.copyFrom(0, 0, input, 0, pos, block);
        tmp.copyFrom(1, 0, input, 1, pos, block);
        engine.processHost(tmp.getArrayOfReadPointers(), 2, tmp.getArrayOfWritePointers(), 2, block, hp);
        if ((pos / block) % 4 == 0) live.poll();
        const int hostBar = (int) (hp.ppq / 4.0) + 1;
        if (wasWaiting && !engine.isWaitingForPlayer())
            std::cout << "band came in at project bar " << hostBar << " beat " << juce::String(std::fmod(hp.ppq, 4.0) + 1.0, 2) << std::endl;
        wasWaiting = engine.isWaitingForPlayer();
        Chord c;
        if (hostBar != lastBar && engine.getState() == DrumEngine::State::playing) {
            std::cout << "project bar " << hostBar << ": band " << (engine.getCurrentChord(c) ? c.symbol() : juce::String("silent")) << std::endl;
            lastBar = hostBar;
        }
    }
    std::cout << "listener: " << live.describe() << std::endl;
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

// Test aid: a pretend player plucks on every beat (and, with --eighths, softer in between), starting at 120 BPM-ish
// and drifting; their timing wobbles by --jitter ms. The band listens, comes in and follows. Prints how long the
// band took to come in and how far its beats were from the player's, and writes both to --out (jam.wav)
static int runJamTest(const juce::StringArray& args) {
    const juce::File data = findDataDir(args);
    const double rate = 48000.0;
    const double bpm0 = argAfter(args, "--tempo", "100").getDoubleValue();
    const double drift = argAfter(args, "--drift", "8").getDoubleValue();          // BPM gained over the test
    const double jitterMs = argAfter(args, "--jitter", "15").getDoubleValue();
    const double latMs = argAfter(args, "--latency", "20").getDoubleValue();        // input latency (real)
    const double latErrMs = argAfter(args, "--latency-error", "0").getDoubleValue();// what the program believes is off by
    const double seconds = argAfter(args, "--seconds", "40").getDoubleValue();
    const double startAt = 0.7;
    const int n = (int) (rate * seconds);
    // The player's beats: tempo drifting in a slow curve, so it speeds up and settles
    juce::Random rnd(argAfter(args, "--seed", "3").getIntValue());
    std::vector<double> beats;
    {
        double t = startAt, b = 0;
        while (t < seconds - 1.0) {
            beats.push_back(t + (rnd.nextFloat() * 2.0 - 1.0) * jitterMs / 1000.0 * 0.866);
            const double frac = (t - startAt) / (seconds - startAt);
            const double bpm = bpm0 + drift * std::sin(frac * juce::MathConstants<double>::pi * 1.5);
            t += 60.0 / bpm;
            b += 1;
        }
    }
    juce::AudioBuffer<float> player(1, n);
    player.clear();
    auto pluck = [&](double time, float amp, float freq) {
        const int s0 = (int) (time * rate);
        for (int i = 0; i < (int) (rate * 0.5) && s0 + i < n; ++i) {
            if (s0 + i < 0) continue;
            const double t = i / rate;
            const double env = std::exp(-t / 0.25) * juce::jmin(1.0, t / 0.002);
            double v = 0.6 * std::sin(2 * juce::MathConstants<double>::pi * freq * t) + 0.3 * std::sin(2 * juce::MathConstants<double>::pi * freq * 2 * t)
                     + 0.15 * std::sin(2 * juce::MathConstants<double>::pi * freq * 3 * t);
            if (t < 0.006) v += (rnd.nextFloat() * 2 - 1) * 0.6;
            player.addSample(0, s0 + i, (float) (amp * env * v));
        }
    };
    const float chordFreqs[4] = { 196.0f, 146.8f, 164.8f, 130.8f };
    for (size_t i = 0; i < beats.size(); ++i) {
        const float f = chordFreqs[(i / 4) % 4];
        pluck(beats[i], i % 4 == 0 ? 0.6f : 0.45f, f);
        if (args.contains("--eighths") && i + 1 < beats.size()) pluck(0.5 * (beats[i] + beats[i + 1]), 0.3f, f * 1.5f);
    }
    for (int i = 0; i < n; ++i) player.addSample(0, i, (rnd.nextFloat() * 2 - 1) * 0.0003f);

    GrooveLibrary lib;
    juce::String err;
    lib.load(data.getChildFile("grooves.json"), err);
    auto kit = std::make_unique<DrumKit>();
    if (!kit->load(data.getChildFile("kit"), rate, err)) std::cerr << "No kit: " << err << std::endl;
    DrumEngine engine;
    engine.setLibrary(&lib);
    engine.setKit(std::move(kit));
    engine.prepare(rate);
    engine.setStyle(juce::jmax(0, lib.indexOf(argAfter(args, "--style", "rock"))));
    engine.setAutoFill(0);
    JamController jam(engine);
    jam.setComeIn(args.contains("--next-bar") ? JamController::ComeIn::nextBar : JamController::ComeIn::nextBeat);
    jam.setFollowTiming(!args.contains("--no-follow"));
    const int latency = (int) std::lround(latMs / 1000.0 * rate);
    jam.setLatency((juce::int64) std::lround((latMs + latErrMs) / 1000.0 * rate));
    jam.beginListening();

    const int block = 480;
    juce::AudioBuffer<float> out(2, n), tmp(2, block), in(1, block);
    out.clear();
    std::set<juce::int64> bandBeats;
    double startedAt = -1;
    for (int pos = 0; pos + block <= n; pos += block) {
        in.clear();
        for (int i = 0; i < block; ++i) if (pos + i - latency >= 0) in.setSample(0, i, player.getSample(0, pos + i - latency));
        const float* ins[1] = { in.getReadPointer(0) };
        engine.process(ins, 1, tmp.getArrayOfWritePointers(), 2, block);
        for (int ch = 0; ch < 2; ++ch) out.copyFrom(ch, pos, tmp, ch, 0, block);
        if ((pos / block) % 5 == 0) {   // the window's timer: 20 times a second
            if (jam.poll() && startedAt < 0) {
                startedAt = pos / rate;
                std::cout << "Decided at " << juce::String(startedAt - beats[0], 2) << " s after the first note: " << juce::String(jam.heardBpm(), 1)
                          << " BPM (the player was at " << juce::String(60.0 / (beats[4] - beats[3]), 1) << ")" << std::endl;
            }
            juce::int64 bc[30];
            const int nb = engine.recentBeatClocks(bc, 30);
            for (int i = 0; i < nb; ++i) bandBeats.insert(bc[i]);
        }
    }
    if (bandBeats.empty()) { std::cout << "The band never came in" << std::endl; return 2; }
    // Each band beat (heard at once: no output latency here) against the player's nearest beat
    std::vector<std::pair<double, double>> errs;   // (time, ms)
    for (auto b : bandBeats) {
        const double t = b / rate;
        if (t > beats.back() + 0.1) break;   // the player has stopped
        double best = 1e9;
        for (double p : beats) if (std::abs(t - p) < std::abs(best)) best = t - p;
        errs.push_back({ t, best * 1000.0 });
    }
    const double first = errs.front().first;
    std::cout << "The band's first beat: " << juce::String(first - beats[0], 2) << " s after the player's first note, "
              << juce::String(errs.front().second, 0) << " ms off" << std::endl;
    auto window = [&](double from, double to) {
        double sum = 0, mx = 0, sgn = 0; int c = 0;
        for (auto& e : errs) if (e.first - first >= from && e.first - first < to) { sum += std::abs(e.second); sgn += e.second; mx = juce::jmax(mx, std::abs(e.second)); ++c; }
        std::cout << "  " << from << "-" << to << " s in: " << c << " beats, average " << juce::String(c ? sum / c : 0.0, 1)
                  << " ms off (band " << juce::String(c ? std::abs(sgn / c) : 0.0, 0) << (sgn > 0 ? " ms late" : " ms early") << " on average), worst " << juce::String(mx, 0) << " ms" << std::endl;
    };
    window(0, 4); window(4, 10); window(10, 20); window(20, 1000);
    std::cout << "Band tempo at the end " << juce::String(engine.getTempo(), 1) << " BPM, the player's "
              << juce::String(60.0 / (beats.back() - beats[beats.size() - 2]), 1) << " (single beat)" << std::endl;
    const auto outFile = juce::File::getCurrentWorkingDirectory().getChildFile(argAfter(args, "--out", "jam.wav"));
    outFile.deleteFile();
    for (int ch = 0; ch < 2; ++ch) out.addFrom(ch, 0, player, 0, 0, n, 0.8f);
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(new juce::FileOutputStream(outFile), rate, 2, 24, {}, 0));
    if (w != nullptr) w->writeFromAudioSampleBuffer(out, 0, n);
    return 0;
}

class DrumBuddyApp : public juce::JUCEApplication {
public:
    const juce::String getApplicationName() override { return "1 Man Band"; }
    const juce::String getApplicationVersion() override { return JUCE_APPLICATION_VERSION_STRING; }
    bool moreThanOneInstanceAllowed() override { return false; }

    void initialise(const juce::String& commandLine) override {
        const auto args = juce::StringArray::fromTokens(commandLine, true);
        if (args.contains("--render")) { setApplicationReturnValue(runRender(args)); quit(); return; }
    if (args.contains("--wait-test")) { setApplicationReturnValue(runWaitTest(args)); quit(); return; }
    if (args.contains("--follow-test")) { setApplicationReturnValue(runFollowTest(args)); quit(); return; }
    if (args.contains("--chord-test")) { setApplicationReturnValue(runChordTest(args)); quit(); return; }
    if (args.contains("--host-test")) { setApplicationReturnValue(runHostTest(args)); quit(); return; }
    if (args.contains("--jam-test")) { setApplicationReturnValue(runJamTest(args)); quit(); return; }
    if (args.contains("--listen-test")) { setApplicationReturnValue(runListenTest(args)); quit(); return; }

        juce::PropertiesFile::Options o;
        o.applicationName = "1 Man Band";
        o.filenameSuffix = ".settings";
        o.folderName = "1 Man Band";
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
            : DocumentWindow("1 Man Band", juce::Desktop::getInstance().getDefaultLookAndFeel()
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
