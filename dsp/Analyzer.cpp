/*
 * Analyzer — MIR implementation (FFT, tempo, key, loudness).
 * SPDX-License-Identifier: Apache-2.0
 */
#include "Analyzer.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace bridge {

namespace {
constexpr float kPi = 3.14159265358979323846f;
constexpr int kMinBpm = 60;
constexpr int kMaxBpm = 190;

// Krumhansl-Kessler key profiles
constexpr float kMajorProfile[12] = {6.35f, 2.23f, 3.48f, 2.33f, 4.38f, 4.09f,
                                     2.52f, 5.19f, 2.39f, 3.66f, 2.29f, 2.88f};
constexpr float kMinorProfile[12] = {6.33f, 2.68f, 3.52f, 5.38f, 2.60f, 3.53f,
                                     2.54f, 4.75f, 3.98f, 2.69f, 3.34f, 3.17f};

// Camelot wheel: index by pitch class for major (B side) and minor (A side).
constexpr int kCamelotMajor[12] = {8, 3, 10, 5, 12, 7, 2, 9, 4, 11, 6, 1};
constexpr int kCamelotMinor[12] = {5, 12, 7, 2, 9, 4, 11, 6, 1, 8, 3, 10};

void fft(std::vector<float>& re, std::vector<float>& im) {
    const int n = static_cast<int>(re.size());
    for (int i = 1, j = 0; i < n; ++i) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            std::swap(re[i], re[j]);
            std::swap(im[i], im[j]);
        }
    }
    for (int len = 2; len <= n; len <<= 1) {
        const float ang = -2.0f * kPi / len;
        const float wr = cosf(ang);
        const float wi = sinf(ang);
        for (int i = 0; i < n; i += len) {
            float cwr = 1.0f, cwi = 0.0f;
            for (int j = 0; j < len / 2; ++j) {
                const int a = i + j;
                const int b = a + len / 2;
                const float ur = re[a], ui = im[a];
                const float vr = re[b] * cwr - im[b] * cwi;
                const float vi = re[b] * cwi + im[b] * cwr;
                re[a] = ur + vr;
                im[a] = ui + vi;
                re[b] = ur - vr;
                im[b] = ui - vi;
                const float nwr = cwr * wr - cwi * wi;
                cwi = cwr * wi + cwi * wr;
                cwr = nwr;
            }
        }
    }
}
} // namespace

Analyzer::Analyzer(int sampleRate, int channels)
    : mSampleRate(sampleRate > 0 ? sampleRate : 48000),
      mChannels(channels > 0 ? channels : 2) {
    mFrame.assign(kFft, 0.0f);
    mRe.assign(kFft, 0.0f);
    mIm.assign(kFft, 0.0f);
    mMag.assign(kFft / 2 + 1, 0.0f);
    mPrevMag.assign(kFft / 2 + 1, 0.0f);
    mWindow.resize(kFft);
    for (int i = 0; i < kFft; ++i) {
        mWindow[i] = 0.5f * (1.0f - cosf(2.0f * kPi * i / (kFft - 1)));
    }
    mOnset.assign(kOnsetSize, 0.0f);
    mEnvScratch.assign(kOnsetSize, 0.0f);
}

void Analyzer::reset() {
    std::fill(mFrame.begin(), mFrame.end(), 0.0f);
    std::fill(mPrevMag.begin(), mPrevMag.end(), 0.0f);
    std::fill(mOnset.begin(), mOnset.end(), 0.0f);
    mFrameFill = 0;
    mOnsetPos = 0;
    mOnsetCount = 0;
    mTempoTick = 0;
    mChromaFrames = 0;
    std::memset(mChroma, 0, sizeof(mChroma));
    mSamplesToBeat = 0;
    mBeatsSinceDownbeat = 0;
    mResult = MusicalAnalysis{};
}

void Analyzer::process(const float* interleaved, int samples) {
    if (interleaved == nullptr || samples <= 0) return;
    const int frames = samples / mChannels;
    // Naive PLL beat phase + hardcoded 4/4 downbeat, disabled in favour of the
    // BeatNet tracker (dsp/beatnet). Kept for reference/revert.
    // const int64_t period = mResult.beatPeriodSamples;
    // if (period > 0) {
    //     mSamplesToBeat -= frames;
    //     while (mSamplesToBeat <= 0) {
    //         mSamplesToBeat += period;
    //         mBeatsSinceDownbeat = (mBeatsSinceDownbeat + 1) % 4;
    //     }
    //     mResult.samplesToNextBeat = static_cast<int>(std::max<int64_t>(0, mSamplesToBeat));
    //     const int64_t toDown =
    //             mSamplesToBeat + ((4 - mBeatsSinceDownbeat) % 4) * period;
    //     mResult.samplesToNextDownbeat = static_cast<int>(toDown);
    // }

    // downmix + accumulate, running the frame processor with hop overlap
    for (int f = 0; f < frames; ++f) {
        float s = 0.0f;
        for (int c = 0; c < mChannels; ++c) s += interleaved[f * mChannels + c];
        mFrame[mFrameFill++] = s / mChannels;
        if (mFrameFill == static_cast<size_t>(kFft)) {
            processFrame();
            // hop: keep the overlap
            std::memmove(mFrame.data(), mFrame.data() + kHop, (kFft - kHop) * sizeof(float));
            mFrameFill = kFft - kHop;
        }
    }
}

void Analyzer::processFrame() {
    for (int i = 0; i < kFft; ++i) {
        mRe[i] = mFrame[i] * mWindow[i];
        mIm[i] = 0.0f;
    }
    fft(mRe, mIm);

    const int bins = kFft / 2 + 1;
    const float binHz = static_cast<float>(mSampleRate) / kFft;
    double flux = 0.0;
    double magnitudeSum = 0, midrangeSum = 0;

    // reset chroma accumulator for this frame
    float chroma[12] = {0};
    for (int b = 0; b < bins; ++b) {
        const float mag = sqrtf(mRe[b] * mRe[b] + mIm[b] * mIm[b]);
        mMag[b] = mag;
        const float d = mag - mPrevMag[b];
        if (d > 0.0f) flux += d;
        mPrevMag[b] = mag;

        const float hz = b * binHz;
        magnitudeSum += mag;
        if (hz >= 250 && hz <= 3500) midrangeSum += mag;
        if (hz >= 55.0f && hz <= 2000.0f) {
            // weighted pitch-class accumulation: convert to (fractional) MIDI
            // note and distribute by triangular distance so a frequency near a
            // note lands cleanly instead of rounding to the nearest FFT bin.
            const float midi = 12.0f * log2f(hz / 440.0f) + 69.0f;
            const int nearest = static_cast<int>(std::lround(midi));
            const float w = 1.0f - std::fabs(midi - static_cast<float>(nearest));
            if (w > 0.0f) {
                int pc = nearest % 12;
                if (pc < 0) pc += 12;
                chroma[pc] += mag * mag * w; // power weighting sharpens the peak
            }
        }
    }

    const float sustained = magnitudeSum > 1e-8
            ? static_cast<float>(midrangeSum / magnitudeSum) *
                (1 - std::clamp(static_cast<float>(flux / magnitudeSum) * 8, 0.0f, 1.0f)) : 0;
    const float smoothing = 1 - std::exp(-static_cast<float>(kHop) / (mSampleRate * .5f));
    mResult.sustainedMidrange = std::max(0.0f, mResult.sustainedMidrange);
    mResult.sustainedMidrange += smoothing * (sustained - mResult.sustainedMidrange);

    mOnset[mOnsetPos] = static_cast<float>(flux);
    mOnsetPos = (mOnsetPos + 1) % kOnsetSize;
    if (mOnsetCount < kOnsetSize) ++mOnsetCount;

    for (int i = 0; i < 12; ++i) mChroma[i] += chroma[i];
    ++mChromaFrames;

    double e = 0.0;
    for (int i = 0; i < kFft; ++i) e += static_cast<double>(mFrame[i]) * mFrame[i];
    mResult.loudnessRms = static_cast<float>(sqrt(e / kFft));

    if ((++mTempoTick & 0x1F) == 0) updateTempo();
    if (mChromaFrames >= 128) updateKey();
}

void Analyzer::updateTempo() {
    const double hopRate = static_cast<double>(mSampleRate) / kHop;
    const int n = static_cast<int>(mOnsetCount);
    if (n < 256) return;

    // chronological copy (ring -> linear), reusing scratch (no audio-path alloc)
    if (mEnvScratch.size() < static_cast<size_t>(n)) mEnvScratch.resize(n);
    float* env = mEnvScratch.data();
    for (int i = 0; i < n; ++i) {
        const int idx = static_cast<int>((mOnsetPos + kOnsetSize - n + i) % kOnsetSize);
        env[i] = mOnset[idx];
    }
    double mean = 0.0;
    for (int i = 0; i < n; ++i) mean += env[i];
    mean /= n;
    double zero = 0.0;
    for (int i = 0; i < n; ++i) zero += (env[i] - mean) * (env[i] - mean);
    if (zero <= 1e-12) {
        mResult.bpm = 0; mResult.tempoConfidence = 0;
        mResult.beatPeriodSamples = 0;
        return;
    }

    auto ac = [&](int lag) {
        if (lag <= 0 || lag >= n) return 0.0;
        double c = 0.0;
        for (int i = 0; i + lag < n; ++i) c += (env[i] - mean) * (env[i + lag] - mean);
        return c / (zero * (1.0 - static_cast<double>(lag) / n));
    };

    const int minLag = std::max(1, static_cast<int>(hopRate * 60.0 / kMaxBpm));
    const int maxLag = std::min(n - 1, static_cast<int>(hopRate * 60.0 / kMinBpm));

    int bestLag = 0;
    double best = 0.0;
    for (int lag = minLag; lag <= maxLag; ++lag) {
        // tolerance window (±1 lag) makes it robust to jitter
        double score = ac(lag);
        if (lag - 1 > 0) score += 0.5 * ac(lag - 1);
        if (lag + 1 < n) score += 0.5 * ac(lag + 1);
        for (int k = 2; k <= 4; ++k) {
            const int L = lag * k;
            if (L >= n) break;
            score += 0.35 * ac(L);
        }
        // mild prior toward typical popular tempos (100-160 BPM)
        const double bpm = hopRate * 60.0 / lag;
        const double prior = 1.0 - std::min(1.0, std::fabs(bpm - 128.0) / 128.0) * 0.25;
        score *= prior;
        if (score > best) {
            best = score;
            bestLag = lag;
        }
    }
    if (bestLag <= 0 || best < 0.2) return;

    const int bpm = static_cast<int>(std::lround(hopRate * 60.0 / bestLag));
    if (bpm < kMinBpm || bpm > kMaxBpm) return;

    // smooth to avoid flapping
    if (mResult.bpm == 0 || std::abs(bpm - mResult.bpm) > mResult.bpm * 0.12) {
        mResult.bpm = bpm;
    } else {
        mResult.bpm = static_cast<int>(std::lround(0.75 * mResult.bpm + 0.25 * bpm));
    }
    mResult.tempoConfidence = static_cast<float>(best);
    mResult.beatPeriodSamples = static_cast<int>(std::lround(mSampleRate * 60.0 / mResult.bpm));
    if (mSamplesToBeat == 0) mSamplesToBeat = mResult.beatPeriodSamples;
}

void Analyzer::chroma(float out[12]) const {
    float norm = 0.0f;
    for (int i = 0; i < 12; ++i) norm += mChroma[i];
    if (norm <= 0.0f) {
        for (int i = 0; i < 12; ++i) out[i] = 0.0f;
        return;
    }
    for (int i = 0; i < 12; ++i) out[i] = mChroma[i] / norm;
}

void Analyzer::updateKey() {
    if (mChromaFrames <= 0) return;
    float chroma[12];
    float norm = 0.0f;
    for (int i = 0; i < 12; ++i) {
        chroma[i] = mChroma[i] / mChromaFrames;
        norm += chroma[i];
    }
    if (norm <= 0.0f) return;
    for (int i = 0; i < 12; ++i) chroma[i] /= norm;

    float bestMajor = -1e9f, bestMinor = -1e9f;
    int bestMajorKey = 0, bestMinorKey = 0;
    for (int root = 0; root < 12; ++root) {
        float cm = 0.0f, cn = 0.0f;
        for (int i = 0; i < 12; ++i) {
            cm += chroma[(root + i) % 12] * kMajorProfile[i];
            cn += chroma[(root + i) % 12] * kMinorProfile[i];
        }
        if (cm > bestMajor) {
            bestMajor = cm;
            bestMajorKey = root;
        }
        if (cn > bestMinor) {
            bestMinor = cn;
            bestMinorKey = root;
        }
    }
    const bool major = bestMajor >= bestMinor;
    mResult.keyPitchClass = major ? bestMajorKey : bestMinorKey;
    mResult.keyMajor = major ? 1 : 0;
    mResult.camelot = major ? kCamelotMajor[mResult.keyPitchClass]
                            : kCamelotMinor[mResult.keyPitchClass];
    mResult.camelotMinor = major ? 0 : 1;
    mResult.keyConfidence = std::fabs(bestMajor - bestMinor) /
                            std::max(1.0f, std::max(std::fabs(bestMajor), std::fabs(bestMinor)));

    // decay the accumulator so the key can change over time
    for (int i = 0; i < 12; ++i) mChroma[i] *= 0.5f;
    mChromaFrames = std::max(1, mChromaFrames / 2);
}

} // namespace bridge
