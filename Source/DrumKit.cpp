// SPDX-License-Identifier: GPL-3.0-or-later

#include "DrumKit.h"

namespace drumbuddy {

static const char* const kPieceNames[kNumPieces] = {
    "kick", "snare", "snare_rim", "tom1", "tom2", "tom3",
    "hh_closed", "hh_closed_edge", "hh_semi", "hh_open", "hh_pedal",
    "ride", "ride_edge", "ride_bell", "crash", "crash2",
};

const char* pieceName(Piece p) { return kPieceNames[juce::jlimit(0, kNumPieces - 1, (int) p)]; }

Piece pieceFromName(const juce::String& name, bool& ok) {
    for (int i = 0; i < kNumPieces; ++i)
        if (name == kPieceNames[i]) { ok = true; return (Piece) i; }
    ok = false;
    return Piece::kick;
}

// ─── DrumKit ────────────────────────────────────────────────────────────────
static juce::AudioBuffer<float> readResampled(juce::AudioFormatManager& fm, const juce::File& f, double targetRate) {
    std::unique_ptr<juce::AudioFormatReader> reader(fm.createReaderFor(f));
    if (reader == nullptr) return {};
    const int n = (int) reader->lengthInSamples;
    juce::AudioBuffer<float> src(2, n);
    reader->read(&src, 0, n, 0, true, true);
    if (reader->numChannels == 1) src.copyFrom(1, 0, src, 0, 0, n);
    if (std::abs(reader->sampleRate - targetRate) < 1.0) return src;

    const double ratio = reader->sampleRate / targetRate;
    const int outN = (int) std::ceil(n / ratio);
    juce::AudioBuffer<float> out(2, outN);
    for (int ch = 0; ch < 2; ++ch) {
        juce::LagrangeInterpolator interp;
        interp.process(ratio, src.getReadPointer(ch), out.getWritePointer(ch), outN, n, 0);
    }
    return out;
}

bool DrumKit::load(const juce::File& folder, double sampleRate, juce::String& error) {
    mLoaded = false;
    const auto json = juce::JSON::parse(folder.getChildFile("kit.json"));
    auto* obj = json.getDynamicObject();
    if (obj == nullptr) { error = "The drum sounds are missing (kit.json)"; return false; }
    mName = obj->getProperty("name").toString();
    mCredit = obj->getProperty("credit").toString();

    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    auto* pieces = obj->getProperty("pieces").getDynamicObject();
    if (pieces == nullptr) { error = "The drum sounds file is damaged"; return false; }
    for (auto& p : mPieces) p.layers.clear();

    for (const auto& prop : pieces->getProperties()) {
        bool ok = false;
        const Piece piece = pieceFromName(prop.name.toString(), ok);
        if (!ok) continue;
        auto* layers = prop.value.getArray();
        if (layers == nullptr) continue;
        for (const auto& l : *layers) {
            Layer layer;
            layer.lo = (int) l["lo"];
            layer.hi = (int) l["hi"];
            if (auto* files = l["files"].getArray())
                for (const auto& f : *files) {
                    Hit h;
                    h.audio = readResampled(fm, folder.getChildFile(f.toString()), sampleRate);
                    if (h.audio.getNumSamples() > 0) layer.takes.push_back(std::move(h));
                }
            if (!layer.takes.empty()) mPieces[(size_t) piece].layers.push_back(std::move(layer));
        }
        std::sort(mPieces[(size_t) piece].layers.begin(), mPieces[(size_t) piece].layers.end(),
                  [](const Layer& a, const Layer& b) { return a.lo < b.lo; });
    }
    for (int i = 0; i < kNumPieces; ++i)
        if (mPieces[(size_t) i].layers.empty()) { error = juce::String("No sound for ") + kPieceNames[i]; return false; }
    mLoaded = true;
    return true;
}

const DrumKit::Hit* DrumKit::chooseHit(Piece p, int velocity, float& gain) {
    auto& ph = mPieces[(size_t) p];
    if (ph.layers.empty()) return nullptr;
    velocity = juce::jlimit(1, 127, velocity);
    const Layer* layer = &ph.layers.back();
    for (auto& l : ph.layers)
        if (velocity <= l.hi) { layer = &l; break; }
    // Within a layer the hit is a little softer or louder, so steps between layers aren't heard
    const float span = (float) juce::jmax(1, layer->hi - layer->lo);
    gain = 0.78f + 0.22f * juce::jlimit(0.0f, 1.0f, (float) (velocity - layer->lo) / span);
    const int n = (int) layer->takes.size();
    int take = mRandom.nextInt(n);
    if (n > 1 && take == ph.lastTake) take = (take + 1) % n;
    ph.lastTake = take;
    return &layer->takes[(size_t) take];
}

// ─── DrumVoices ─────────────────────────────────────────────────────────────
static bool isHihat(Piece p) {
    return p == Piece::hh_closed || p == Piece::hh_closed_edge || p == Piece::hh_semi || p == Piece::hh_open || p == Piece::hh_pedal;
}

void DrumVoices::choke(Piece byPiece) {
    // Closing the hi-hat stops it ringing open
    if (!(byPiece == Piece::hh_closed || byPiece == Piece::hh_closed_edge || byPiece == Piece::hh_pedal || byPiece == Piece::hh_semi)) return;
    for (auto& v : mVoices)
        if (v.hit != nullptr && v.fadeLen == 0 && (v.piece == Piece::hh_open || (v.piece == Piece::hh_semi && byPiece != Piece::hh_semi)))
            { v.fadeLen = 600; v.fadePos = 0; }
}

void DrumVoices::trigger(Piece p, int velocity, int sampleOffset) {
    if (mKit == nullptr || !mKit->isLoaded()) return;
    float gain = 1.0f;
    const auto* hit = mKit->chooseHit(p, velocity, gain);
    if (hit == nullptr) return;
    if (isHihat(p)) choke(p);
    // A free voice, or else the one that has played longest
    Voice* use = nullptr;
    for (auto& v : mVoices) if (v.hit == nullptr) { use = &v; break; }
    if (use == nullptr) {
        use = &mVoices[0];
        for (auto& v : mVoices) if (v.pos > use->pos) use = &v;
    }
    use->hit = hit;
    use->piece = p;
    use->pos = 0;
    use->delay = juce::jmax(0, sampleOffset);
    use->gain = gain;
    use->fadeLen = 0;
    use->fadePos = 0;
}

void DrumVoices::render(juce::AudioBuffer<float>& out, int startSample, int numSamples) {
    const float master = mGain.load();
    const int outCh = out.getNumChannels();
    for (auto& v : mVoices) {
        if (v.hit == nullptr) continue;
        int i = 0;
        if (v.delay > 0) {
            const int skip = juce::jmin(v.delay, numSamples);
            v.delay -= skip;
            i = skip;
        }
        const auto& a = v.hit->audio;
        const int len = a.getNumSamples();
        const float* l = a.getReadPointer(0);
        const float* r = a.getReadPointer(1);
        for (; i < numSamples && v.pos < len; ++i, ++v.pos) {
            float g = v.gain * master;
            if (v.fadeLen > 0) {
                g *= 1.0f - (float) v.fadePos / (float) v.fadeLen;
                if (++v.fadePos >= v.fadeLen) { v.pos = len; break; }
            }
            if (outCh > 0) out.addSample(0, startSample + i, l[v.pos] * g);
            if (outCh > 1) out.addSample(1, startSample + i, r[v.pos] * g);
        }
        if (v.pos >= len) v.hit = nullptr;
    }
}

void DrumVoices::allNotesOff(bool immediately) {
    for (auto& v : mVoices)
        if (v.hit != nullptr) {
            if (immediately) v.hit = nullptr;
            else if (v.fadeLen == 0) { v.fadeLen = 2000; v.fadePos = 0; }
        }
}

} // namespace drumbuddy
