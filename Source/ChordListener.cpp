// SPDX-License-Identifier: GPL-3.0-or-later

#include "ChordListener.h"

namespace drumbuddy {

static int code(const Chord& c) { return c.root * 16 + (int) c.quality; }
static Chord fromCode(int k) { return Chord { k / 16, (Quality) (k % 16) }; }

// ─── Chroma ─────────────────────────────────────────────────────────────────
void ChromaAnalyser::prepare(double inputRate, int decimation) {
    mDecim = juce::jmax(1, decimation);
    mRate = inputRate / mDecim;
    mFft = std::make_unique<juce::dsp::FFT>(kOrder);
    mWindow.resize(kSize);
    for (int i = 0; i < kSize; ++i) mWindow[(size_t) i] = 0.5f - 0.5f * std::cos(2.0f * juce::MathConstants<float>::pi * i / (kSize - 1));
    mBuf.assign(kSize, 0.0f);
    mWork.assign(2 * kSize, 0.0f);
    mFill = 0;
    mFrames.clear();
    mFloor = 1e-6f;
    mPeak = 0.0f;
}

void ChromaAnalyser::push(const float* s, int n, juce::int64 clockOfFirst) {
    for (int i = 0; i < n; ++i) {
        if (mFill == 0) mClockOfBuf0 = clockOfFirst + (juce::int64) i * mDecim;
        mBuf[(size_t) mFill++] = s[i];
        if (mFill == kSize) {
            analyse();
            std::memmove(mBuf.data(), mBuf.data() + kHop, sizeof(float) * (kSize - kHop));
            mFill = kSize - kHop;
            mClockOfBuf0 += (juce::int64) kHop * mDecim;
        }
    }
}

void ChromaAnalyser::analyse() {
    for (int i = 0; i < kSize; ++i) mWork[(size_t) i] = mBuf[(size_t) i] * mWindow[(size_t) i];
    std::fill(mWork.begin() + kSize, mWork.end(), 0.0f);
    mFft->performFrequencyOnlyForwardTransform(mWork.data(), true);
    const float* mag = mWork.data();
    const double binHz = mRate / kSize;
    const int lo = juce::jmax(2, (int) (40.0 / binHz)), hi = juce::jmin(kSize / 2 - 2, (int) (2000.0 / binHz));
    float maxMag = 0.0f, energy = 0.0f;
    for (int k = lo; k <= hi; ++k) { maxMag = juce::jmax(maxMag, mag[k]); energy += mag[k] * mag[k]; }
    Frame f;
    f.clock = mClockOfBuf0 + (juce::int64) (kSize / 2) * mDecim;
    f.chroma.fill(0.0f);
    f.bass.fill(0.0f);
    f.energy = energy;
    // The noise floor follows the quietest frames, rising slowly so it can recover from a quiet moment, but never
    // above a thousandth of the recent loudest (playing without a break must not come to count as noise)
    mPeak = juce::jmax(energy, mPeak * 0.998f);
    mFloor = energy < mFloor ? energy : mFloor * 1.01f;
    mFloor = juce::jmin(mFloor, mPeak * 1e-3f);
    float lowestFreq = 1e9f, lowestV = 0.0f;
    int lowestPc = -1;
    if (maxMag > 0.0f)
        for (int k = lo + 1; k < hi; ++k) {
            const float m = mag[k];
            if (m < mag[k - 1] || m < mag[k + 1] || m < 0.03f * maxMag) continue;   // peaks only
            const float a = mag[k - 1], b = m, c = mag[k + 1];
            const float den = a - 2.0f * b + c;
            const double freq = (k + (den != 0.0f ? 0.5f * (a - c) / den : 0.0f)) * binHz;
            const double midi = 69.0 + 12.0 * std::log2(freq / 440.0);
            const double nearestNote = std::round(midi);
            const float w = (float) (1.0 - std::abs(midi - nearestNote) * 2.0);   // 1 in tune, 0 a quarter-tone off
            if (w <= 0.0f) continue;
            const int pc = ((int) nearestNote % 12 + 12) % 12;
            const float v = std::log1p(m / (0.02f * maxMag)) * w;
            if (freq >= 100.0) f.chroma[(size_t) pc] += v;
            // The lowest clear note is usually the chord's root (a bass note, or a guitar's lowest string)
            if (freq < 330.0 && m >= 0.12f * maxMag && freq < lowestFreq) { lowestFreq = (float) freq; lowestPc = pc; lowestV = v; }
        }
    if (lowestPc >= 0) f.bass[(size_t) lowestPc] += lowestV;
    mFrames.push_back(f);
}

bool beatChroma(const std::vector<ChromaAnalyser::Frame>& frames, juce::int64 beatStart, juce::int64 beatEnd, double rate,
                float noiseFloor, Chroma& chroma, Chroma& bass) {
    chroma.fill(0.0f);
    bass.fill(0.0f);
    const auto len = beatEnd - beatStart;
    const auto lo = beatStart + juce::jmin((juce::int64) (0.06 * rate), len / 4);
    const auto hi = beatEnd - juce::jmin((juce::int64) (0.09 * rate), len / 2);
    int used = 0;
    for (int pass = 0; pass < 2 && used == 0; ++pass)
        for (const auto& f : frames) {
            const bool inside = pass == 0 ? (f.clock >= lo && f.clock < hi) : (f.clock >= beatStart && f.clock < beatEnd);
            if (!inside || f.energy < noiseFloor * 30.0f) continue;
            for (int i = 0; i < 12; ++i) { chroma[(size_t) i] += f.chroma[(size_t) i]; bass[(size_t) i] += f.bass[(size_t) i]; }
            ++used;
        }
    return used > 0;
}

// ─── Chords ─────────────────────────────────────────────────────────────────
ChordGuess guessChord(const Chroma& chroma, const Chroma& bass, const std::optional<Key>& key) {
    ChordGuess best;
    float sum = 0.0f, bsum = 0.0f, norm = 0.0f;
    for (int i = 0; i < 12; ++i) { sum += chroma[(size_t) i]; bsum += bass[(size_t) i]; }
    if (sum <= 1e-6f) return best;
    for (int i = 0; i < 12; ++i) norm += (chroma[(size_t) i] / sum) * (chroma[(size_t) i] / sum);
    norm = std::sqrt(norm);
    struct Scored { Chord ch; float score; };
    std::array<Scored, 36> all {};
    int n = 0;
    for (int root = 0; root < 12; ++root)
        for (auto q : { Quality::major, Quality::minor, Quality::dom7 }) {
            const Chord ch { root, q };
            std::array<float, 12> t {};
            t[(size_t) root] = 1.0f;
            t[(size_t) ((root + ch.third()) % 12)] = 1.0f;
            t[(size_t) ((root + ch.fifth()) % 12)] = 0.9f;
            if (ch.seventh() >= 0) t[(size_t) ((root + ch.seventh()) % 12)] = 0.8f;
            float dot = 0.0f, tn = 0.0f;
            for (int i = 0; i < 12; ++i) { dot += (chroma[(size_t) i] / sum) * t[(size_t) i]; tn += t[(size_t) i] * t[(size_t) i]; }
            float score = dot / (norm * std::sqrt(tn));
            if (bsum > 1e-6f) score += 0.25f * bass[(size_t) root] / bsum;   // the lowest note is usually the root
            if (q == Quality::dom7) score -= 0.04f;                         // a plain chord unless the 7th is there
            if (key.has_value()) {
                bool in = key->contains(root) && key->contains((root + ch.third()) % 12) && key->contains((root + ch.fifth()) % 12);
                if (q == Quality::dom7 && !key->contains((root + ch.seventh()) % 12)) in = false;
                score += in ? 0.06f : -0.06f;
            }
            all[(size_t) n++] = { ch, score };
        }
    int bi = 0;
    for (int i = 1; i < n; ++i) if (all[(size_t) i].score > all[(size_t) bi].score) bi = i;
    best.chord = all[(size_t) bi].ch;
    best.score = all[(size_t) bi].score;
    // Confidence: how far ahead of the best different chord (the same chord with or without its 7th is not different)
    float second = 0.0f;
    for (int i = 0; i < n; ++i) {
        const auto& c = all[(size_t) i].ch;
        if (c.root == best.chord.root && c.isMinor() == best.chord.isMinor()) continue;
        second = juce::jmax(second, all[(size_t) i].score);
    }
    best.confidence = best.score - second;
    return best;
}

// ─── Key ────────────────────────────────────────────────────────────────────
void KeyFinder::add(const Chroma& c, float weight) {
    float s = 0.0f;
    for (float v : c) s += v;
    if (s <= 1e-6f) return;
    for (int i = 0; i < 12; ++i) mSum[(size_t) i] += weight * c[(size_t) i] / s;
    mTotal += weight;
}

std::optional<Key> KeyFinder::key(float& confidence) const {
    confidence = 0.0f;
    if (mTotal < 4.0f) return std::nullopt;
    static const float major[12] = { 6.35f, 2.23f, 3.48f, 2.33f, 4.38f, 4.09f, 2.52f, 5.19f, 2.39f, 3.66f, 2.29f, 2.88f };
    static const float minor[12] = { 6.33f, 2.68f, 3.52f, 5.38f, 2.60f, 3.53f, 2.54f, 4.75f, 3.98f, 2.69f, 3.34f, 3.17f };
    auto corr = [&](const float* prof, int tonic) {
        float mx = 0, my = 0;
        for (int i = 0; i < 12; ++i) { mx += mSum[(size_t) i]; my += prof[i]; }
        mx /= 12; my /= 12;
        float sxy = 0, sxx = 0, syy = 0;
        for (int i = 0; i < 12; ++i) {
            const float x = mSum[(size_t) ((i + tonic) % 12)] - mx, y = prof[i] - my;
            sxy += x * y; sxx += x * x; syy += y * y;
        }
        return sxy / std::sqrt(juce::jmax(1e-9f, sxx * syy));
    };
    float best = -2, second = -2;
    Key k;
    for (int t = 0; t < 12; ++t)
        for (int m = 0; m < 2; ++m) {
            const float r = corr(m ? minor : major, t);
            if (r > best) { second = best; best = r; k = Key { t, m == 1 }; }
            else second = juce::jmax(second, r);
        }
    confidence = best - second;
    return k;
}

// ─── Following ──────────────────────────────────────────────────────────────
void ChordFollower::reset() { mBars.clear(); mLast.reset(); mCycle = 0; }

void ChordFollower::halfHeard(int bar, int half, const std::optional<Chord>& chord) {
    auto& hb = mBars[bar];
    hb.half[(size_t) juce::jlimit(0, 1, half)] = chord;
    if (chord) mLast = chord;
    if (half == 1) {
        // A half that was unclear takes the other half's chord
        if (!hb.half[0] && hb.half[1]) hb.half[0] = hb.half[1];
        if (!hb.half[1] && hb.half[0]) hb.half[1] = hb.half[0];
        while (mBars.size() > 64) mBars.erase(mBars.begin());
        findCycle(bar);
    }
}

// The progression repeats every P bars if the last P bars match the P before them
void ChordFollower::findCycle(int n) {
    auto matches = [&](int P, int span, double need) {
        int same = 0, total = 0;
        for (int k = 0; k < span; ++k) {
            const auto a = mBars.find(n - k), b = mBars.find(n - k - P);
            if (a == mBars.end() || b == mBars.end()) return false;
            for (int h = 0; h < 2; ++h) {
                const auto& x = a->second.half[(size_t) h];
                const auto& y = b->second.half[(size_t) h];
                if (!x || !y) continue;
                ++total;
                if (x->root == y->root && x->isMinor() == y->isMinor()) ++same;   // A and A7 count as the same
            }
        }
        return total >= span && same >= (int) std::ceil(total * need - 1e-9);
    };
    // A progression once learned is kept while it mostly holds; a new one must repeat exactly
    if (mCycle > 0 && matches(mCycle, mCycle, 0.75)) return;
    mCycle = 0;
    for (int P : { 2, 4, 8, 12, 16 })
        if (matches(P, P, 0.95)) { mCycle = P; return; }
    if (matches(1, 3, 0.95)) mCycle = 1;   // one chord, over and over
}

std::optional<BarChords> ChordFollower::predict(int bar) const {
    auto toBar = [](const HeardBar& hb) -> std::optional<BarChords> {
        if (!hb.half[0]) return std::nullopt;
        BarChords b;
        b.a = *hb.half[0];
        b.b = *hb.half[1];
        b.changeBeat = b.a == b.b ? 99.0 : 2.0;
        return b;
    };
    if (mCycle > 0)
        for (int k = 1; k <= 3; ++k) {
            const auto it = mBars.find(bar - k * mCycle);
            if (it != mBars.end()) if (auto b = toBar(it->second)) return b;
        }
    if (mLast) { BarChords b; b.a = b.b = *mLast; return b; }
    return std::nullopt;
}

} // namespace drumbuddy
