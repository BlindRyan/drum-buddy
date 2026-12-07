// SPDX-License-Identifier: GPL-3.0-or-later

#include "Band.h"

namespace drumbuddy {

static constexpr float kPanTrumpet = 0.3f, kPanSax = -0.35f, kPanTrombone = 0.05f;

Band::Family Band::familyOf(const juce::String& k) {
    if (k == "pop" || k == "dance" || k == "gospel") return Family::pop;
    if (k == "country") return Family::country;
    if (k == "swing") return Family::swing;
    if (k == "blues" || k == "neworleans") return Family::blues;
    if (k == "funk" || k == "hiphop" || k == "afrobeat") return Family::funk;
    if (k == "reggae") return Family::reggae;
    if (k.startsWith("latin") || k.startsWith("afrocuban")) return Family::latin;
    return Family::rock;
}

// The note of pitch class pc nearest to target, kept within lo..hi
int Band::nearest(int pc, int target, int lo, int hi) {
    int best = -1, bestD = 1000;
    for (int n = lo; n <= hi; ++n)
        if (((n % 12) + 12) % 12 == pc) {
            const int d = std::abs(n - target);
            if (d < bestD) { bestD = d; best = n; }
        }
    return best >= 0 ? best : lo + ((pc - lo) % 12 + 12) % 12;
}

double Band::jitter(const Context& c, double ms) {
    return (mRandom.nextDouble() * 2.0 - 1.0) * ms * 0.001 * c.tempo / 60.0;
}

void Band::planBar(const Context& c, BandBar& out) {
    out.count = 0;
    if (c.drums == nullptr && !c.endHit) return;
    if (c.parts[(size_t) Part::bass]) bass(c, out);
    if (c.parts[(size_t) Part::piano]) piano(c, out);
    if (c.parts[(size_t) Part::horns]) horns(c, out);
    if (c.parts[(size_t) Part::strings]) strings(c, out);
    if (c.parts[(size_t) Part::winds]) winds(c, out);
    if (c.parts[(size_t) Part::percussion]) percussion(c, out);
    for (int i = 0; i < out.count; ++i) out.notes[(size_t) i].beat = juce::jmax(0.0, out.notes[(size_t) i].beat);
}

// ─── Bass ───────────────────────────────────────────────────────────────────
void Band::bass(const Context& c, BandBar& out) {
    const double bpb = c.beatsPerBar;
    auto add = [&](double beat, int note, int v, double len) {
        out.add({ beat + jitter(c, 4.0), c.bassInst, note, vel(v), len, 0.0f });
        mPrevBass = note;
    };
    auto root = [&](const Chord& ch, int target) { return nearest(ch.root, target, 28, 45); };

    if (c.endHit) { add(0.0, root(c.chords.a, 33), 112, 3.0); return; }
    const Chord& first = c.chords.a;

    if (c.isFill) {   // the drummer has the spotlight: a held note, then out of the way
        add(0.0, root(first, mPrevBass), 100, 1.8);
        return;
    }

    if (c.family == Family::swing) {   // walking quarter notes
        for (int b = 0; b < (int) bpb; ++b) {
            const Chord& ch = c.chords.at(b);
            int n;
            if (b == 0 || (double) b == c.chords.changeBeat) n = root(ch, mPrevBass);
            else if (b == (int) bpb - 1) {   // leads into the next chord, a half step away
                const int target = nearest(c.nextChord.root, mPrevBass, 30, 48);
                n = target + (mRandom.nextBool() ? 1 : -1);
                if (c.nextChord == ch && mRandom.nextBool()) n = nearest((ch.root + ch.fifth()) % 12, mPrevBass, 30, 48);
            } else {
                const int tones[] = { ch.third(), ch.fifth(), ch.seventh() >= 0 ? ch.seventh() : 12, 2 };
                n = nearest((ch.root + tones[mRandom.nextInt(c.busy >= 1 ? 4 : 2)]) % 12, mPrevBass + (mRandom.nextBool() ? 3 : -3), 30, 48);
            }
            add((double) b, n, b == 0 ? 96 : 86, 0.85);
        }
        return;
    }

    if (c.family == Family::blues) {   // the boogie line: 1 3 5 6, b7 6 5 3, a bar each
        const bool up = (c.barInPhrase % 2) == 0;
        const int upLine[] = { 0, 4, 7, 9 }, downLine[] = { 10, 9, 7, 4 };
        for (int b = 0; b < (int) bpb; ++b) {
            const Chord& ch = c.chords.at(b);
            const int r = root(ch, 36);
            const int n = r + (up ? upLine : downLine)[b % 4];
            add((double) b, n, b == 0 ? 100 : 88, 0.8);
            if (c.busy >= 2) add(off8(c, b), n, 70, 0.25);
        }
        return;
    }

    if (c.family == Family::country) {   // root and fifth, walking up or down into a new chord
        const int r = root(first, mPrevBass);
        add(0.0, r, 100, 0.9);
        const bool change = c.nextChord.root != c.chords.at(bpb - 0.1).root;
        if (c.busy >= 1 && change) {
            const int target = nearest(c.nextChord.root, r, 28, 45);
            const int step = target > r ? 2 : -2;
            add(1.0, r - 5 >= 28 ? r - 5 : r + 7, 88, 0.9);
            add(2.0, target - 2 * step, 90, 0.9);
            add(3.0, target - step, 92, 0.9);
        } else {
            const Chord& second = c.chords.at(2.0);
            const int r2 = root(second, r);
            add(2.0, second == first ? (r - 5 >= 28 ? r - 5 : r + 7) : r2, 92, 0.9);
            if (c.busy >= 2) { add(1.0, r + 12 <= 50 ? r + 12 : r, 75, 0.45); add(3.0, r2, 80, 0.45); }
        }
        return;
    }

    // Rock, pop, funk, reggae, latin: a note with each kick drum
    std::array<double, 32> kicks {};
    int nk = 0;
    for (const auto& h : c.drums->hits)
        if (h.piece == Piece::kick && h.beat >= -0.05 && h.beat < bpb && h.velocity > 35) {
            double b = juce::jmax(0.0, h.beat);
            if (c.busy == 0 && std::abs(b - std::round(b)) > 0.08) continue;   // simple: on the beats only
            if (nk > 0 && b - kicks[(size_t) nk - 1] < 0.2) continue;
            if (nk < 32) kicks[(size_t) nk++] = b;
        }
    if (nk == 0 || kicks[0] > 0.1) {   // always the one
        for (int i = juce::jmin(nk, 31); i > 0; --i) kicks[(size_t) i] = kicks[(size_t) i - 1];
        kicks[0] = 0.0;
        nk = juce::jmin(nk + 1, 32);
    }
    // A chord change in the bar gets a note even without a kick
    if (c.chords.changeBeat < bpb) {
        bool has = false;
        for (int i = 0; i < nk; ++i) if (std::abs(kicks[(size_t) i] - c.chords.changeBeat) < 0.15) has = true;
        if (!has && nk < 32) {
            kicks[(size_t) nk++] = c.chords.changeBeat;
            std::sort(kicks.begin(), kicks.begin() + nk);
        }
    }
    // Rock, busy: driving eighth notes
    if (c.family == Family::rock && c.busy == 2) {
        nk = 0;
        for (int i = 0; i < (int) (bpb * 2) && nk < 32; ++i) kicks[(size_t) nk++] = i * 0.5;
    }
    if (nk < 2 && c.family != Family::reggae) kicks[(size_t) nk++] = 2.0;   // at least the three
    std::sort(kicks.begin(), kicks.begin() + nk);
    const bool approach = c.busy >= 1 && c.nextChord.root != c.chords.at(bpb - 0.1).root && kicks[(size_t) nk - 1] < bpb - 0.75;
    for (int i = 0; i < nk; ++i) {
        const double b = kicks[(size_t) i];
        const double next = i + 1 < nk ? kicks[(size_t) i + 1] : (approach ? bpb - 0.5 : bpb);
        const Chord& ch = c.chords.at(b + 0.01);
        int n = root(ch, i == 0 ? 36 : mPrevBass);
        const bool offbeat = std::abs(b - std::round(b)) > 0.1;
        if (c.family == Family::funk && offbeat && mRandom.nextFloat() < 0.4f && n + 12 <= 52) n += 12;
        if (c.family == Family::pop && offbeat && c.busy == 2 && mRandom.nextFloat() < 0.3f) n = nearest((ch.root + 7) % 12, n, 28, 47);
        const double len = c.family == Family::funk ? juce::jmin(0.4, (next - b) * 0.8)
                         : c.family == Family::reggae ? juce::jmin(0.9, (next - b) * 0.7)
                         : juce::jmax(0.2, juce::jmin(1.9, (next - b) * 0.92));
        add(b, n, b < 0.05 ? 104 : (offbeat ? 84 : 94), len);
    }
    if (approach) {
        const int target = nearest(c.nextChord.root, mPrevBass, 28, 45);
        const int n = mRandom.nextBool() ? target - 1 : nearest((c.nextChord.root + 7) % 12, target - 5, 28, 45);
        add(bpb - (c.swing ? 1.0 / 3.0 : 0.5), n, 82, 0.4);
    }
}

// ─── Piano ──────────────────────────────────────────────────────────────────
void Band::pianoChord(const Context& c, BandBar& out, double beat, double length, int velocity, const Chord& chord, bool rootless) {
    // Chord tones, then the inversion nearest the last chord (smooth voice leading)
    std::array<int, 4> pcs {};
    int n = 0;
    if (!rootless) pcs[(size_t) n++] = chord.root;
    pcs[(size_t) n++] = (chord.root + chord.third()) % 12;
    pcs[(size_t) n++] = (chord.root + chord.fifth()) % 12;
    if (chord.seventh() >= 0) pcs[(size_t) n++] = (chord.root + chord.seventh()) % 12;
    else if (rootless) pcs[(size_t) n++] = (chord.root + 9) % 12;   // a sixth for colour
    std::array<int, 4> best {};
    int bestCost = 1 << 30;
    for (int inv = 0; inv < n; ++inv)
        for (int base = 52; base <= 64; ++base) {
            if (((base % 12) + 12) % 12 != pcs[(size_t) inv]) continue;
            std::array<int, 4> v {};
            v[0] = base;
            for (int k = 1; k < n; ++k) {
                int x = v[(size_t) k - 1] + 1;
                while (((x % 12) + 12) % 12 != pcs[(size_t) ((inv + k) % n)]) ++x;
                v[(size_t) k] = x;
            }
            if (v[(size_t) n - 1] > 79) continue;
            int cost = 0;
            for (int k = 0; k < n; ++k) cost += std::abs(v[(size_t) k] - mPrevVoicing[(size_t) juce::jmin(k, mVoicingSize - 1)]);
            if (cost < bestCost) { bestCost = cost; best = v; }
        }
    if (bestCost == (1 << 30)) return;
    mPrevVoicing = best;
    mVoicingSize = n;
    const double t = beat + jitter(c, 5.0);
    for (int k = 0; k < n; ++k)   // a slight spread, low to high, as a hand plays
        out.add({ t + k * 0.004, Inst::piano, best[(size_t) k], vel(velocity - 4 + k * 2), length, 0.0f });
    // The left hand plays the root when there is no bass
    if (!c.parts[(size_t) Part::bass] && !rootless)
        out.add({ t, Inst::piano, nearest(chord.root, 40, 36, 47), vel(velocity), length, 0.0f });
}

void Band::piano(const Context& c, BandBar& out) {
    const double bpb = c.beatsPerBar;
    if (c.endHit) { pianoChord(c, out, 0.0, 3.5, 108, c.chords.a, false); return; }
    if (c.isFill) { pianoChord(c, out, 0.0, 1.8, 92, c.chords.a, false); return; }
    const int accent = c.crashOnOne ? 112 : 96;
    auto hit = [&](double b, double len, int v) { pianoChord(c, out, b, len, v, c.chords.at(b + 0.01), c.family == Family::swing); };

    switch (c.family) {
        case Family::swing: {   // comping: short chords, the patterns change from bar to bar
            static const double pats[][2] = { { 0.0, 5.0 / 3.0 }, { 2.0 / 3.0, 2.0 }, { 1.0, 8.0 / 3.0 }, { 2.0, 11.0 / 3.0 }, { 5.0 / 3.0, 3.0 } };
            const int count = c.busy == 0 ? 1 : (c.busy == 1 ? 1 : 2);
            for (int k = 0; k < count; ++k) {
                const auto* p = pats[c.busy == 0 ? 0 : mRandom.nextInt(5)];
                for (double b : { p[0], p[1] })
                    if (b < bpb) {
                        // A chord on the last "and" anticipates the next bar's chord
                        const Chord& ch = b > bpb - 0.5 ? c.nextChord : c.chords.at(b + 0.01);
                        pianoChord(c, out, b, 0.45, b < 0.05 ? 88 : 80, ch, true);
                    }
            }
            break;
        }
        case Family::blues:
            if (c.busy == 0) { hit(0.0, 1.9, accent); hit(2.0, 1.9, 88); }
            else for (int b = c.busy == 1 ? 1 : 0; b < (int) bpb; b += c.busy == 1 ? 2 : 1) {
                hit((double) b, 0.55, b == 0 ? accent : 92);
                hit(off8(c, b), 0.25, 70);
            }
            break;
        case Family::country:
            if (c.busy == 0) { hit(0.0, 1.9, accent); hit(2.0, 1.9, 86); }
            else for (int b = 1; b < (int) bpb; b += 2) { hit((double) b, 0.45, 90); if (c.busy == 2) hit(off8(c, b), 0.3, 72); }
            break;
        case Family::pop:
            if (c.busy == 0) { hit(0.0, 1.9, accent); hit(2.0, 1.9, 86); }
            else if (c.busy == 1) { hit(0.0, 1.4, accent); hit(1.5, 0.45, 80); hit(2.5, 0.9, 84); hit(3.5, 0.45, 76); }
            else for (int i = 0; i < (int) (bpb * 2); ++i) hit(i * 0.5, 0.4, i == 0 ? accent : (i % 2 == 0 ? 88 : 72));
            break;
        case Family::funk: {
            static const double normal[] = { 0.0, 0.75, 1.5, 2.75, 3.5 };
            static const double busy[] = { 0.0, 0.5, 0.75, 1.5, 2.25, 2.75, 3.5 };
            if (c.busy == 0) { hit(0.0, 0.3, accent); hit(2.5, 0.3, 86); }
            else if (c.busy == 1) for (double b : normal) hit(b, 0.22, b < 0.05 ? accent : 86);
            else for (double b : busy) hit(b, 0.2, b < 0.05 ? accent : 84);
            break;
        }
        case Family::reggae:   // the skank: chords on the offbeats
            if (c.busy == 2) for (int b = 0; b < (int) bpb; ++b) hit(b + 0.5, 0.25, 84);
            else { hit(1.0, 0.3, 88); hit(3.0, 0.3, 88); }
            break;
        case Family::latin:
            if (c.busy == 0) { hit(0.0, 1.4, accent); hit(2.0, 1.4, 86); }
            else for (double b : { 0.0, 1.5, 2.5, 3.0, 3.5 }) hit(b, 0.3, b < 0.05 ? accent : 84);
            break;
        case Family::rock:
        default:
            if (c.busy == 0) hit(0.0, bpb - 0.2, accent);
            else if (c.busy == 1) for (int b = 0; b < (int) bpb; ++b) hit((double) b, 0.85, b == 0 ? accent : 82);
            else for (int i = 0; i < (int) (bpb * 2); ++i) hit(i * 0.5, 0.42, i == 0 ? accent : (i % 2 == 0 ? 88 : 70));
            break;
    }
}

// ─── Horns: trumpet, alto sax and trombone ──────────────────────────────────
void Band::hornChord(const Context& c, BandBar& out, double beat, double length, int velocity, const Chord& chord, bool stab) {
    // Three different chord tones, close together: trumpet on top, then sax, then trombone
    std::array<int, 4> pcs {};
    int n = 0;
    pcs[(size_t) n++] = chord.root;
    pcs[(size_t) n++] = (chord.root + chord.third()) % 12;
    pcs[(size_t) n++] = (chord.root + chord.fifth()) % 12;
    if (chord.seventh() >= 0) pcs[(size_t) n++] = (chord.root + chord.seventh()) % 12;
    // The top note: a chord tone near the last one
    int top = -1, bestD = 1000;
    for (int k = 0; k < n; ++k) {
        const int x = nearest(pcs[(size_t) k], mPrevTop, 67, 79);
        if (std::abs(x - mPrevTop) < bestD) { bestD = std::abs(x - mPrevTop); top = x; }
    }
    mPrevTop = top;
    auto below = [&](int from, int avoidPc) {
        for (int x = from - 1; x > from - 12; --x) {
            const int pc = ((x % 12) + 12) % 12;
            if (pc == avoidPc) continue;
            for (int k = 0; k < n; ++k) if (pcs[(size_t) k] == pc) return x;
        }
        return from - 5;
    };
    const int sax = below(top, top % 12);
    int bone = below(sax, sax % 12);
    if (bone % 12 == top % 12 && n > 3) bone = below(bone, top % 12);
    if (bone > 60) bone -= 12;
    const double t = beat + jitter(c, 6.0);
    out.add({ t, stab ? Inst::trumpetStab : Inst::trumpet, top, vel(velocity), length, kPanTrumpet });
    out.add({ t + jitter(c, 4.0), Inst::sax, sax, vel(velocity - 6), length, kPanSax });
    out.add({ t + jitter(c, 4.0), stab ? Inst::tromboneStab : Inst::trombone, bone, vel(velocity - 4), length, kPanTrombone });
}

void Band::horns(const Context& c, BandBar& out) {
    const double bpb = c.beatsPerBar;
    if (c.endHit) { hornChord(c, out, 0.0, 3.0, 110, c.chords.a, false); return; }
    if (c.isFill) return;
    const bool lastOfPhrase = c.barInPhrase == c.phraseLength - 1;
    auto pad = [&](double from) {
        const Chord& ch = c.chords.at(from + 0.01);
        const double to = c.chords.changeBeat > from + 0.01 && c.chords.changeBeat < bpb ? c.chords.changeBeat : bpb;
        hornChord(c, out, from, (to - from) * 0.95, 62, ch, false);
    };
    auto stab = [&](double b, int v) {
        const Chord& ch = b > bpb - 0.5 ? c.nextChord : c.chords.at(b + 0.01);
        hornChord(c, out, b, 0.35, v, ch, true);
    };

    // After a fill the horns hit with the crash
    if (c.crashOnOne) stab(0.0, 112);

    switch (c.family) {
        case Family::funk:
            if (!c.crashOnOne) stab(0.0, 100);
            if (c.busy >= 1) stab(2.75, 96);
            if (c.busy == 2) { stab(0.75, 90); stab(3.5, 94); }
            break;
        case Family::swing:
            if (c.busy == 0) { if (!c.crashOnOne) pad(0.0); if (c.chords.changeBeat < bpb) pad(c.chords.changeBeat); }
            else if (c.busy == 1) {
                if (c.barInPhrase % 2 == 0) { if (!c.crashOnOne) hornChord(c, out, 0.0, 1.8, 70, c.chords.a, false); }
                else stab(bpb - 1.0 / 3.0, 100);   // a push into the next bar
            } else { if (!c.crashOnOne) stab(0.0, 100); stab(5.0 / 3.0, 92); if (lastOfPhrase || c.barInPhrase % 2 == 1) stab(bpb - 1.0 / 3.0, 100); }
            break;
        case Family::blues:
            if (c.busy == 0 || !c.crashOnOne) { if (!c.crashOnOne) pad(0.0); }
            if (c.chords.changeBeat < bpb) pad(c.chords.changeBeat);
            if (c.busy == 2) stab(off8(c, 3.0), 96);
            break;
        default:   // rock, pop, country, reggae, latin: held chords, with hits when it is busy
            if (!c.crashOnOne) pad(0.0);
            if (c.chords.changeBeat < bpb) pad(c.chords.changeBeat);
            if (c.busy == 2 && c.barInPhrase % 2 == 1) { stab(1.0, 96); stab(3.0, 96); }
            if (c.busy >= 1 && lastOfPhrase && c.family != Family::country) stab(bpb - 0.5, 100);
            break;
    }
}

// The chord tone nearest a target note, within lo..hi (optionally not a given pitch class)
int Band::chordTone(const Chord& ch, int target, int lo, int hi, int skipPc) {
    const int tones[] = { 0, ch.third(), ch.fifth(), ch.seventh() };
    int best = -1, bestD = 1000;
    for (int t : tones) {
        if (t < 0) continue;
        const int pc = (ch.root + t) % 12;
        if (pc == skipPc) continue;
        const int n = nearest(pc, target, lo, hi);
        if (std::abs(n - target) < bestD) { bestD = std::abs(n - target); best = n; }
    }
    return best >= 0 ? best : nearest(ch.root, target, lo, hi);
}

// ─── Strings: violins, violas and cellos ────────────────────────────────────
// Held chords that move smoothly; plucked (pizzicato) when it is busy in country, swing, pop and latin
void Band::strings(const Context& c, BandBar& out) {
    const double bpb = c.beatsPerBar;
    auto pad = [&](double from, double to, int v, const Chord& ch) {
        const int vln = chordTone(ch, mPrevViolin, 67, 84);
        const int vla = chordTone(ch, mPrevViola, 55, 69, vln % 12);
        const int vc = c.parts[(size_t) Part::bass] ? nearest((ch.root + ch.fifth()) % 12, 50, 43, 55) : nearest(ch.root, 45, 36, 52);
        mPrevViolin = vln; mPrevViola = vla;
        const double len = (to - from) + 0.05;   // a little overlap: legato
        out.add({ from + jitter(c, 10.0), Inst::violins, vln, vel(v), len, 0.35f });
        out.add({ from + jitter(c, 10.0), Inst::violas, vla, vel(v - 4), len, -0.15f });
        out.add({ from + jitter(c, 10.0), Inst::cellos, vc, vel(v - 4), len, -0.4f });
    };
    if (c.endHit) { pad(0.0, 3.5, 96, c.chords.a); return; }
    const bool pluck = c.busy == 2 && (c.family == Family::country || c.family == Family::swing || c.family == Family::pop || c.family == Family::latin);
    if (pluck) {
        for (int b = 0; b < (int) bpb; ++b) {   // boom (cellos) on one and three, chick (violins) on two and four
            const Chord& ch = c.chords.at(b + 0.01);
            if (b % 2 == 0) out.add({ (double) b + jitter(c, 5.0), Inst::cellosPizz, nearest(ch.root, 48, 36, 52), vel(92), 0.9, -0.4f });
            else {
                const int n = chordTone(ch, mPrevViolin + (mRandom.nextBool() ? 4 : -4), 67, 81);
                mPrevViolin = n;
                out.add({ (double) b + jitter(c, 5.0), Inst::violinsPizz, n, vel(84), 0.5, 0.35f });
            }
        }
        return;
    }
    const int v = c.busy == 0 ? 60 : (c.busy == 1 ? 68 : 76);
    if (c.chords.changeBeat < bpb) { pad(0.0, c.chords.changeBeat, v, c.chords.a); pad(c.chords.changeBeat, bpb, v, c.chords.b); }
    else pad(0.0, bpb, c.crashOnOne ? v + 14 : v, c.chords.a);
}

// ─── Winds: flute and clarinet ──────────────────────────────────────────────
// A gentle line above the band: long notes moving between chord tones, or little staccato runs when busy
void Band::winds(const Context& c, BandBar& out) {
    const double bpb = c.beatsPerBar;
    if (c.endHit) {
        out.add({ 0.0, Inst::flute, chordTone(c.chords.a, mPrevFlute, 72, 88), vel(90), 3.5, 0.2f });
        out.add({ 0.0, Inst::clarinet, chordTone(c.chords.a, mPrevClarinet, 55, 72), vel(86), 3.5, -0.25f });
        return;
    }
    if (c.isFill) return;
    if (c.busy == 2 && c.family != Family::swing) {   // an arpeggio up and back down in eighths
        int n = chordTone(c.chords.a, 76, 72, 84);
        for (int i = 0; i < (int) (bpb * 2); ++i) {
            const double b = (i % 2 == 0) ? i * 0.5 : off8(c, (i - 1) * 0.5);
            const Chord& ch = c.chords.at(b + 0.01);
            const int dir = i < (int) bpb ? 1 : -1;
            n = chordTone(ch, n + dir * 3, 72, 91);
            out.add({ b + jitter(c, 5.0), Inst::fluteStac, n, vel(i % 2 == 0 ? 86 : 72), 0.4, 0.2f });
        }
        out.add({ 0.0, Inst::clarinet, chordTone(c.chords.a, mPrevClarinet, 55, 70), vel(70), bpb - 0.1, -0.25f });
        return;
    }
    // Long notes: one per chord when simple, a half-bar line otherwise
    const int steps = c.busy == 0 ? 1 : 2;
    const double len = bpb / steps;
    for (int k = 0; k < steps; ++k) {
        const double b = k * len;
        const Chord& ch = c.chords.at(b + 0.01);
        const int f = chordTone(ch, mPrevFlute + (k == 1 ? (mRandom.nextBool() ? 3 : -3) : 0), 72, 88);
        const int cl = chordTone(ch, f - 5, 55, 72, f % 12);
        mPrevFlute = f; mPrevClarinet = cl;
        out.add({ b + jitter(c, 8.0), Inst::flute, f, vel(c.crashOnOne && k == 0 ? 88 : 72), len * 0.97, 0.2f });
        out.add({ b + jitter(c, 8.0), Inst::clarinet, cl, vel(68), len * 0.97, -0.25f });
    }
}

// ─── Percussion: tambourine, congas, cowbell, claves, triangle, guiro ───────
void Band::percussion(const Context& c, BandBar& out) {
    const double bpb = c.beatsPerBar;
    auto hit = [&](double b, int sound, int v) {
        if (b < bpb) out.add({ b + jitter(c, 4.0), Inst::percussion, sound, vel(v), 0.9, sound == perc::tumba ? -0.3f : 0.25f });
    };
    if (c.endHit) { hit(0.0, perc::tambHit, 110); return; }
    if (c.isFill) return;
    auto backbeats = [&](int sound, int v) { for (int b = 1; b < (int) bpb; b += 2) hit((double) b, sound, v); };
    auto shakes = [&](int perBeat, int v) {
        for (int b = 0; b < (int) bpb; ++b)
            for (int k = 0; k < perBeat; ++k) {
                const double t = perBeat == 2 && c.swing ? b + (k ? 2.0 / 3.0 : 0.0) : b + k / (double) perBeat;
                hit(t, perc::tambShake, k == 0 ? v : v - 18);
            }
    };
    switch (c.family) {
        case Family::latin: {
            // Clave (son, 3-2) and the conga's tumbao; cowbell and guiro when busier
            const bool three = c.barInPhrase % 2 == 0;
            if (three) { hit(0.0, perc::claves, 96); hit(1.5, perc::claves, 96); hit(3.0, perc::claves, 96); }
            else { hit(1.0, perc::claves, 96); hit(2.0, perc::claves, 96); }
            hit(0.0, perc::congaTap, 70); hit(1.0, perc::quinto, 88); hit(2.0, perc::congaTap, 70);
            hit(3.0, perc::congaOpen, 96); hit(3.5, perc::congaOpen, 92);
            if (c.busy >= 1) for (int b = 0; b < (int) bpb; ++b) hit((double) b, perc::guiro, 70);
            if (c.busy == 2) for (int b = 0; b < (int) bpb; ++b) hit((double) b, perc::cowbell, b == 0 ? 96 : 80);
            break;
        }
        case Family::funk:
            shakes(c.busy == 2 ? 4 : 2, 72);
            hit(1.5, perc::congaOpen, 88); hit(2.75, perc::tumba, 90);
            if (c.busy >= 1) { hit(3.5, perc::congaOpen, 86); hit(1.0, perc::quinto, 80); }
            if (c.busy == 2) for (int b = 0; b < (int) bpb; ++b) hit((double) b, perc::cowbell, 78);
            break;
        case Family::swing:
            if (c.busy >= 1) backbeats(perc::triangle, 70);
            if (c.busy == 2) for (int b = 0; b < (int) bpb; ++b) hit(b + 2.0 / 3.0, perc::triangle, 56);
            break;
        case Family::reggae:
            for (int b = 0; b < (int) bpb; ++b) hit(b + 0.5, perc::tambShake, 78);
            if (c.busy >= 1) backbeats(perc::tambHit, 80);
            if (c.busy == 2) { hit(0.0, perc::tumba, 86); hit(2.5, perc::congaOpen, 84); }
            break;
        case Family::pop:
            backbeats(perc::tambHit, 92);
            if (c.busy >= 1) shakes(c.busy == 2 ? 4 : 2, 68);
            break;
        default:   // rock, country, blues: tambourine on two and four, shaking in between when busier
            backbeats(perc::tambHit, c.crashOnOne ? 100 : 92);
            if (c.busy >= 1) shakes(2, 64);
            if (c.busy == 2 && c.family == Family::rock) for (int b = 0; b < (int) bpb; ++b) hit((double) b, perc::cowbell, 72);
            break;
    }
}

} // namespace drumbuddy
