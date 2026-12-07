// SPDX-License-Identifier: GPL-3.0-or-later
// 1 Man Band: the band's sampled instruments (bass, piano, horns) and the voices that play their notes.

#pragma once

#include <JuceHeader.h>
#include <array>
#include <atomic>

namespace drumbuddy {

enum class Inst : int {
    bass, bassPicked, bassUpright, piano, trumpet, trumpetStab, trombone, tromboneStab, sax,
    violins, violas, cellos, violinsPizz, cellosPizz,
    flute, fluteStac, clarinet, clarinetStac,
    percussion,
    count
};
// Percussion sounds, as notes of the percussion instrument
namespace perc { enum : int { tambHit = 60, tambShake, congaOpen, congaTap, quinto, tumba, cowbell, claves, triangle, guiro }; }
constexpr int kNumInsts = (int) Inst::count;
const char* instFolder(Inst i);

// One sampled instrument: notes are played from the nearest sampled note, pitched up or down.
// Samples are kept as 16-bit to save memory (the piano alone has over a hundred stereo notes).
class Instrument {
public:
    bool load(const juce::File& folder, juce::String& error);   // any thread but the audio thread
    bool isLoaded() const { return mLoaded; }
    juce::String getCredit() const { return mCredit; }
    float releaseSeconds() const { return mRelease; }
    int lowestNote() const { return mLowest; }
    int highestNote() const { return mHighest; }

    struct Sample {
        std::vector<int16_t> data;   // interleaved
        int channels = 1, frames = 0;
        double rate = 44100.0;
    };
    struct Zone { int lo, hi, root, lovel, hivel; std::vector<Sample> takes; int lastTake = -1; };
    // The sample for a note: its zone, a take that is not the last one played, and the pitch ratio
    const Sample* choose(int note, int velocity, double& pitchRatio, float& gain);

private:
    std::vector<Zone> mZones;
    juce::Random mRandom;
    juce::String mCredit;
    float mRelease = 0.1f;
    int mLowest = 0, mHighest = 127;
    bool mLoaded = false;
};

// All the band's instruments
struct InstrumentSet {
    std::array<Instrument, kNumInsts> insts;
    bool load(const juce::File& folder, juce::String& error);
};

// Plays notes: each starts at a sample offset and lasts a number of samples, then fades over the instrument's
// release time. Audio thread only, apart from setInstruments (call while not processing).
class BandVoices {
public:
    BandVoices() { for (auto& g : mGains) g.store(1.0f); }
    void setInstruments(InstrumentSet* s) { mSet = s; }
    void prepare(double sampleRate) { mRate = sampleRate; }
    void noteOn(Inst inst, int note, int velocity, int sampleOffset, int lengthSamples, float pan);
    void render(juce::AudioBuffer<float>& out, int startSample, int numSamples);
    void allNotesOff(bool immediately);
    void setGain(Inst i, float g) { mGains[(size_t) i].store(g); }
    void setMaster(float g) { mMaster.store(g); }

private:
    struct Voice {
        const Instrument::Sample* s = nullptr;
        Inst inst = Inst::bass;
        double pos = 0.0, inc = 1.0;
        int delay = 0, left = 0;           // samples until it starts, and until its release
        int relLen = 1, relPos = -1;       // releasing when relPos >= 0
        int age = 0;
        float gl = 0.0f, gr = 0.0f;        // gain with pan
        int note = 0;
    };
    static constexpr int kMaxVoices = 128;
    std::array<Voice, kMaxVoices> mVoices;
    InstrumentSet* mSet = nullptr;
    double mRate = 44100.0;
    std::array<std::atomic<float>, kNumInsts> mGains {};
    std::atomic<float> mMaster { 1.0f };
};

} // namespace drumbuddy
