// SPDX-License-Identifier: GPL-3.0-or-later

#include "TempoListener.h"

namespace drumbuddy {

void TempoListener::begin(double sampleRate) {
    mSampleRate = sampleRate;
    mFrames.clear();
    mQuiet = 0;
    mResult = Result();
    mStatus = Status::waitingForPlaying;
    mNoiseFloor = 0.0f;
    mFloorInit = false;
    mLastPeriod = 0.0;
    mAgreed = 0;
}

bool TempoListener::addFrames(const DrumEngine::Frame* frames, int n) {
    if (mStatus == Status::idle || mStatus == Status::found) return mStatus == Status::found;
    for (int i = 0; i < n; ++i) {
        const auto& f = frames[i];
        mRecentLevel = f.levelDb;
        // The noise floor: follows quiet levels quickly, loud ones very slowly
        if (!mFloorInit) { mNoiseFloor = f.levelDb; mFloorInit = true; }
        mNoiseFloor = f.levelDb < mNoiseFloor ? 0.9f * mNoiseFloor + 0.1f * f.levelDb : mNoiseFloor + 0.002f;
        const bool loud = f.levelDb > juce::jmax(-75.0f, mNoiseFloor + 12.0f);

        if (mStatus == Status::waitingForPlaying) {
            if (loud && f.onset > 0.4f) { mStatus = Status::hearing; mFrames.clear(); mQuiet = 0; }
            else continue;
        }
        mFrames.push_back(f);
        mQuiet = loud ? 0 : mQuiet + 1;
        if (mQuiet > 150) {   // 1.5 s of silence before the tempo was clear: start over
            mLastPeriod = 0.0;
            if (juce::SystemStats::getEnvironmentVariable("DRUMBUDDY_DEBUG", {}).isNotEmpty()) std::cerr << "reset after silence at frame " << mFrames.size() << std::endl;
            mStatus = Status::waitingForPlaying;
            mFrames.clear();
            continue;
        }
        // Enough heard: try every tenth of a second until the beat is clear (the same beat twice in a row)
        if (mFrames.size() > (size_t) (minSeconds / kHopSeconds) && mFrames.size() % 10 == 0 && estimate()) {
            mStatus = Status::found;
            break;
        }
    }
    return mStatus == Status::found;
}

bool TempoListener::estimate() {
    const int n = (int) mFrames.size();
    std::vector<double> o((size_t) n);
    // Onset strength, less its local average, so only sharp attacks count
    for (int i = 0; i < n; ++i) {
        double avg = 0.0; int c = 0;
        for (int j = juce::jmax(0, i - 8); j <= juce::jmin(n - 1, i + 8); ++j) { avg += mFrames[(size_t) j].onset; ++c; }
        o[(size_t) i] = juce::jmax(0.0, (double) mFrames[(size_t) i].onset - avg / c);
    }
    double peak = 0.0;
    for (double v : o) peak = juce::jmax(peak, v);
    if (peak <= 0.0) return false;
    int onsets = 0;
    for (int i = 1; i + 1 < n; ++i)
        if (o[(size_t) i] > 0.3 * peak && o[(size_t) i] >= o[(size_t) i - 1] && o[(size_t) i] >= o[(size_t) i + 1]) ++onsets;
    static const bool dbg = juce::SystemStats::getEnvironmentVariable("DRUMBUDDY_DEBUG", {}).isNotEmpty();
    if (dbg) std::cerr << "estimate: frames " << n << " onsets " << onsets << " peak " << peak << std::endl;
    if (onsets < 5) return false;

    // The gaps between the notes: the beat is the usual gap, or twice or half it (eighths, or notes on 1 and 3)
    std::vector<double> peaks;
    for (int i = 1; i + 1 < n; ++i)
        if (o[(size_t) i] > 0.3 * peak && o[(size_t) i] >= o[(size_t) i - 1] && o[(size_t) i] >= o[(size_t) i + 1]) peaks.push_back(i);
    std::vector<double> gaps;
    for (size_t i = 1; i < peaks.size(); ++i) if (peaks[i] - peaks[i - 1] >= 8) gaps.push_back(peaks[i] - peaks[i - 1]);
    double usual = 0.0;
    if (gaps.size() >= 3) {
        auto g = gaps;
        std::nth_element(g.begin(), g.begin() + (long) g.size() / 2, g.end());
        usual = g[g.size() / 2];
    }
    auto nearUsual = [&](int lag) {
        if (usual <= 0.0) return true;
        for (double m : { 0.5, 1.0, 2.0 }) if (std::abs(lag / (usual * m) - 1.0) < 0.09) return true;
        return false;
    };

    // How alike the onsets are at each lag; the beat is the lag that repeats best, preferring usual tempos
    const int minLag = (int) std::floor(60.0 / 220.0 / kHopSeconds), maxLag = (int) std::ceil(60.0 / 50.0 / kHopSeconds);
    // (a note may come a frame or two early or late: people are not machines)
    auto ac = [&](int lag) {
        if (lag <= 0 || lag >= n) return 0.0;
        double s = 0.0;
        for (int i = 0; i + lag < n; ++i) {
            double m = 0.0;
            for (int j = juce::jmax(0, i + lag - 2); j <= juce::jmin(n - 1, i + lag + 2); ++j) m = juce::jmax(m, o[(size_t) j]);
            s += o[(size_t) i] * m;
        }
        return s / (n - lag);
    };
    double zero = 0.0;
    for (double v : o) zero += v * v;
    zero /= n;
    std::vector<double> score((size_t) maxLag + 2, 0.0);
    for (int lag = minLag; lag <= maxLag; ++lag) {
        if (!nearUsual(lag)) continue;
        const double bpm = 60.0 / (lag * kHopSeconds);
        const double prior = std::exp(-0.5 * std::pow(std::log2(bpm / 115.0) / 0.85, 2.0));
        double s = ac(lag);
        if (2 * lag < n / 2) s += 0.5 * ac(2 * lag);
        if (4 * lag < n / 2) s += 0.25 * ac(4 * lag);
        score[(size_t) lag] = s * prior;
    }
    int best = minLag;
    for (int lag = minLag; lag <= maxLag; ++lag) if (score[(size_t) lag] > score[(size_t) best]) best = lag;
    if (score[(size_t) best] <= 0.0) return false;
    double period = best;
    if (best > minLag && best < maxLag) {   // between frames
        const double a = score[(size_t) best - 1], b = score[(size_t) best], c = score[(size_t) best + 1];
        const double d = a - 2 * b + c;
        if (d < 0) period += juce::jlimit(-0.5, 0.5, 0.5 * (a - c) / d);
    }

    // Where the beats fall: the grid of beats that lands on the most (and strongest) notes
    auto strengthAt = [&](double t) {
        const int i = (int) std::lround(t);
        double m = 0.0;
        for (int j = juce::jmax(0, i - 1); j <= juce::jmin(n - 1, i + 1); ++j) m = juce::jmax(m, o[(size_t) j]);
        return m;
    };
    auto gridSum = [&](double ph, double per) {
        double sum = 0.0;
        for (double t = ph; t < n; t += per) sum += strengthAt(t);
        return sum;
    };
    double bestPhase = 0.0, bestSum = -1.0;
    for (double ph = 0.0; ph < period; ph += 0.5) {
        const double sum = gridSum(ph, period);
        if (sum > bestSum) { bestSum = sum; bestPhase = ph; }
    }
    // Busy playing (eighth notes): every other note on the grid is clearly weaker, so the beat is twice as long,
    // on the stronger ones. Only for fast results: a slower player who accents 1 and 3 keeps their tempo
    {
        double even = 0.0, odd = 0.0;
        int k = 0;
        for (double t = bestPhase; t < n; t += period, ++k) (k % 2 == 0 ? even : odd) += strengthAt(t);
        const double bpmNow = 60.0 / (period * kHopSeconds);
        if (dbg) std::cerr << "beat " << bpmNow << " BPM, on-beat strength " << even << ", off-beat " << odd << std::endl;
        if (bpmNow > 165.0 && 2.0 * period <= maxLag) {
            if (odd < 0.55 * even) period *= 2.0;
            else if (even < 0.55 * odd) { bestPhase += period; period *= 2.0; }
        }
    }
    // Fine tuning: a straight line through the onsets that fall on the beats gives the tempo more exactly than
    // the 10 ms frames alone
    {
        std::vector<std::pair<double, double>> pts;   // (beat number, frame)
        for (int i = 1; i + 1 < n; ++i) {
            const double v = o[(size_t) i];
            if (v < 0.3 * peak || v < o[(size_t) i - 1] || v < o[(size_t) i + 1]) continue;
            const double a2 = o[(size_t) i - 1], c2 = o[(size_t) i + 1], d2 = a2 - 2 * v + c2;
            const double pos = i + (d2 < 0 ? juce::jlimit(-0.5, 0.5, 0.5 * (a2 - c2) / d2) : 0.0);
            const double k = std::round((pos - bestPhase) / period);
            if (std::abs(pos - (bestPhase + k * period)) < 0.15 * period) pts.push_back({ k, pos });
        }
        if (pts.size() >= 4 && pts.back().first > pts.front().first + 3) {
            double sk = 0, sp = 0, skk = 0, skp = 0;
            for (auto& q : pts) { sk += q.first; sp += q.second; skk += q.first * q.first; skp += q.first * q.second; }
            const double m = (double) pts.size(), den = m * skk - sk * sk;
            if (den > 0) {
                const double b = (m * skp - sk * sp) / den, a1 = (sp - b * sk) / m;
                if (std::abs(b / period - 1.0) < 0.05) { period = b; bestPhase = a1; }
            }
        }
    }
    // The one: the first strong note on the beat (people start on the one; a stray noise before it is not counted)
    double firstOn = bestPhase;
    for (int i = 1; i + 1 < n; ++i) {
        const double v = o[(size_t) i];
        if (v < 0.3 * peak || v < o[(size_t) i - 1] || v < o[(size_t) i + 1]) continue;
        const double k = std::round((i - bestPhase) / period);
        if (std::abs(i - (bestPhase + k * period)) < 0.15 * period) { firstOn = i; break; }
    }
    const double k0 = std::round((firstOn - bestPhase) / period);
    const double downbeatFrame = bestPhase + k0 * period;
    const double hopSamples = n > 1 ? (double) (mFrames.back().clock - mFrames.front().clock) / (n - 1) : mSampleRate * kHopSeconds;
    mResult.bpm = 60.0 / (period * hopSamples / mSampleRate);
    mResult.beatSamples = period * hopSamples;
    mResult.downbeatClock = mFrames.front().clock + (juce::int64) std::llround(downbeatFrame * hopSamples);
    mResult.confidence = zero > 0 ? ac(best) / zero : 0.0;
    // Decided once two estimates in a row agree on the beat (within 3%); with many notes heard, one is enough
    const bool agrees = mLastPeriod > 0.0 && std::abs(period / mLastPeriod - 1.0) < 0.03;
    mLastPeriod = period;
    return agrees || onsets >= 12 || mOffline;
}

juce::int64 TempoListener::nextDownbeatAfter(juce::int64 notBefore) const {
    const double bar = 4.0 * mResult.beatSamples;
    if (bar <= 0) return notBefore;
    const double k = std::ceil((double) (notBefore - mResult.downbeatClock) / bar);
    return mResult.downbeatClock + (juce::int64) std::llround(juce::jmax(0.0, k) * bar);
}

TempoListener::Result TempoListener::analyseOffline(const float* x, int n, double sampleRate) {
    // The same frames as DrumEngine::analyseInput
    const int hop = juce::jmax(64, (int) std::lround(sampleRate * kHopSeconds));
    std::vector<DrumEngine::Frame> frames;
    double prevLog = -10.0, e = 0.0;
    float prev = 0.0f;
    for (int i = 0; i < n; ++i) {
        const float d = x[i] - prev; prev = x[i];
        e += (double) d * d;
        if ((i + 1) % hop == 0) {
            const double logE = std::log10(e / hop + 1e-12);
            frames.push_back({ (juce::int64) (i - hop / 2), (float) juce::jmax(0.0, logE - prevLog), (float) (10.0 * logE) });
            prevLog = logE; e = 0.0;
        }
    }
    TempoListener l;
    l.begin(sampleRate);
    l.mOffline = true;
    l.addFrames(frames.data(), (int) frames.size());
    return l.getResult();
}

} // namespace drumbuddy
