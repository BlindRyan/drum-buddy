// SPDX-License-Identifier: GPL-3.0-or-later

#include "Instrument.h"

namespace drumbuddy {

static const char* const kFolders[kNumInsts] = {
    "bass", "bass_picked", "bass_upright", "piano", "trumpet", "trumpet_stab", "trombone", "trombone_stab", "sax",
    "violins", "violas", "cellos", "violins_pizz", "cellos_pizz",
    "flute", "flute_stac", "clarinet", "clarinet_stac", "percussion",
};
const char* instFolder(Inst i) { return kFolders[juce::jlimit(0, kNumInsts - 1, (int) i)]; }

bool Instrument::load(const juce::File& folder, juce::String& error) {
    mLoaded = false;
    mZones.clear();
    const auto json = juce::JSON::parse(folder.getChildFile("inst.json"));
    auto* obj = json.getDynamicObject();
    if (obj == nullptr) { error = "The " + folder.getFileName() + " sounds are missing"; return false; }
    mCredit = obj->getProperty("credit").toString();
    mRelease = (float) (double) obj->getProperty("release");
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    mLowest = 127;
    mHighest = 0;
    if (auto* zones = obj->getProperty("zones").getArray())
        for (const auto& zv : *zones) {
            Zone z;
            z.lo = zv["lo"]; z.hi = zv["hi"]; z.root = zv["root"];
            z.lovel = zv["lovel"]; z.hivel = zv["hivel"];
            if (auto* files = zv["files"].getArray())
                for (const auto& f : *files) {
                    std::unique_ptr<juce::AudioFormatReader> r(fm.createReaderFor(folder.getChildFile(f.toString())));
                    if (r == nullptr) continue;
                    Sample s;
                    s.channels = juce::jmin(2, (int) r->numChannels);
                    s.frames = (int) r->lengthInSamples;
                    s.rate = r->sampleRate;
                    juce::AudioBuffer<float> b(s.channels, s.frames);
                    r->read(&b, 0, s.frames, 0, true, s.channels > 1);
                    s.data.resize((size_t) s.frames * (size_t) s.channels);
                    for (int i = 0; i < s.frames; ++i)
                        for (int ch = 0; ch < s.channels; ++ch)
                            s.data[(size_t) (i * s.channels + ch)] = (int16_t) juce::jlimit(-32767.0f, 32767.0f, std::round(b.getSample(ch, i) * 32767.0f));
                    z.takes.push_back(std::move(s));
                }
            if (z.takes.empty()) continue;
            mLowest = juce::jmin(mLowest, z.root - 3);
            mHighest = juce::jmax(mHighest, z.root + 3);
            mZones.push_back(std::move(z));
        }
    if (mZones.empty()) { error = "The " + folder.getFileName() + " sounds are missing"; return false; }
    mLoaded = true;
    return true;
}

const Instrument::Sample* Instrument::choose(int note, int velocity, double& pitchRatio, float& gain) {
    Zone* best = nullptr;
    int bestDist = 1000;
    for (auto& z : mZones) {
        if (velocity < z.lovel || velocity > z.hivel) continue;
        const int d = note < z.lo ? z.lo - note : (note > z.hi ? note - z.hi : 0);
        if (d < bestDist) { bestDist = d; best = &z; }
    }
    if (best == nullptr) return nullptr;
    int t = 0;
    const int n = (int) best->takes.size();
    if (n > 1) { t = mRandom.nextInt(n - 1); if (t >= best->lastTake) ++t; }
    best->lastTake = t;
    pitchRatio = std::pow(2.0, (note - best->root) / 12.0);
    // Louder within the layer as the velocity rises
    const float span = (float) juce::jmax(1, best->hivel - best->lovel);
    gain = 0.7f + 0.3f * (float) (velocity - best->lovel) / span;
    return &best->takes[(size_t) t];
}

bool InstrumentSet::load(const juce::File& folder, juce::String& error) {
    bool all = true;
    for (int i = 0; i < kNumInsts; ++i) {
        juce::String e;
        if (!insts[(size_t) i].load(folder.getChildFile(instFolder((Inst) i)), e)) { all = false; if (error.isEmpty()) error = e; }
    }
    return all;
}

// ─── Voices ─────────────────────────────────────────────────────────────────
void BandVoices::noteOn(Inst inst, int note, int velocity, int sampleOffset, int lengthSamples, float pan) {
    if (mSet == nullptr) return;
    auto& instrument = mSet->insts[(size_t) inst];
    if (!instrument.isLoaded()) return;
    double ratio = 1.0;
    float gain = 1.0f;
    const auto* s = instrument.choose(note, juce::jlimit(1, 127, velocity), ratio, gain);
    if (s == nullptr) return;
    // Bass and horns are one note at a time per pitch: a repeated note releases the one still sounding
    Voice* use = nullptr;
    for (auto& v : mVoices) if (v.s == nullptr) { use = &v; break; }
    if (use == nullptr) {
        use = &mVoices[0];
        for (auto& v : mVoices) if (v.age > use->age) use = &v;
    }
    use->s = s;
    use->inst = inst;
    use->note = note;
    use->pos = 0.0;
    use->inc = ratio * s->rate / mRate;
    use->delay = juce::jmax(0, sampleOffset);
    use->left = juce::jmax(1, lengthSamples);
    use->relLen = juce::jmax(64, (int) (instrument.releaseSeconds() * mRate));
    use->relPos = -1;
    use->age = 0;
    const float angle = (juce::jlimit(-1.0f, 1.0f, pan) + 1.0f) * juce::MathConstants<float>::pi * 0.25f;
    use->gl = gain * std::cos(angle) * 1.4142f;
    use->gr = gain * std::sin(angle) * 1.4142f;
}

void BandVoices::render(juce::AudioBuffer<float>& out, int startSample, int numSamples) {
    const float master = mMaster.load();
    const int outCh = out.getNumChannels();
    float* L = out.getWritePointer(0, startSample);
    float* R = outCh > 1 ? out.getWritePointer(1, startSample) : nullptr;
    for (auto& v : mVoices) {
        if (v.s == nullptr) continue;
        const float g0 = master * mGains[(size_t) v.inst].load();
        v.age += numSamples;
        int i = 0;
        if (v.delay > 0) {
            const int skip = juce::jmin(v.delay, numSamples);
            v.delay -= skip;
            i = skip;
        }
        const auto& s = *v.s;
        const int16_t* d = s.data.data();
        const int ch = s.channels;
        constexpr float k = 1.0f / 32767.0f;
        for (; i < numSamples; ++i) {
            const int p = (int) v.pos;
            if (p + 2 >= s.frames) { v.s = nullptr; break; }
            const float f = (float) (v.pos - p);
            float env = 1.0f;
            if (v.relPos >= 0) {
                env = 1.0f - (float) v.relPos / (float) v.relLen;
                env *= env;
                if (++v.relPos >= v.relLen) { v.s = nullptr; break; }
            } else if (--v.left <= 0) {
                v.relPos = 0;
            }
            if (v.pos < 32.0) env *= (float) (v.pos / 32.0);   // no click if the sample does not start at zero
            // Hermite interpolation between samples (pitched notes)
            auto sampleAt = [&](int c) {
                const int pm = juce::jmax(0, p - 1);
                const float y0 = d[pm * ch + c] * k, y1 = d[p * ch + c] * k, y2 = d[(p + 1) * ch + c] * k, y3 = d[(p + 2) * ch + c] * k;
                const float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
                return ((c3 * f + c2) * f + c1) * f + y1;
            };
            const float a = sampleAt(0);
            const float b = ch > 1 ? sampleAt(1) : a;
            const float g = g0 * env;
            L[i] += a * v.gl * g;
            if (R != nullptr) R[i] += b * v.gr * g;
            v.pos += v.inc;
        }
    }
}

void BandVoices::allNotesOff(bool immediately) {
    for (auto& v : mVoices)
        if (v.s != nullptr) {
            if (immediately) v.s = nullptr;
            else if (v.relPos < 0) { v.relPos = 0; v.relLen = juce::jmax(v.relLen, 2000); }
        }
}

} // namespace drumbuddy
