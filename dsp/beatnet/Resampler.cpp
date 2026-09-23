/* SPDX-License-Identifier: Apache-2.0 */
#include "Resampler.h"

#include <algorithm>
#include <cmath>

namespace bridge {
namespace {
constexpr float kPi = 3.14159265358979323846f;

int64_t gcd64(int64_t a, int64_t b) { while (b) { const int64_t t = a % b; a = b; b = t; } return a; }
} // namespace

void Resampler::init(int inputRate, int outputRate) {
    mIn = std::max(1, inputRate);
    mOut = std::max(1, outputRate);
    reset();
    const int64_t g = gcd64(mIn, mOut);
    mM = static_cast<int>(mIn / g);
    mL = static_cast<int>(mOut / g);
    if (mM == 1 && mL == 1) { mTaps.clear(); return; }

    // Reconstruction kernel: cutoff * sinc(cutoff * s) * Blackman, DC-normalised
    // per phase. cutoff is relative to the input Nyquist.
    const double cutoff = std::min(1.0, static_cast<double>(mL) / mM);
    const int taps = 2 * mHalf;
    mTaps.resize(static_cast<size_t>(mL) * taps);
    for (int phase = 0; phase < mL; ++phase) {
        const double frac = static_cast<double>(phase) / mL;
        std::vector<double> k(taps);
        double sum = 0.0;
        for (int i = 0; i < taps; ++i) {
            const double s = frac - (i - mHalf); // distance from tap to ideal sample
            const double x = s / mHalf;
            const double window = (x <= -1.0 || x >= 1.0)
                ? 0.0
                : 0.42 + 0.5 * std::cos(kPi * x) + 0.08 * std::cos(2 * kPi * x);
            const double arg = kPi * cutoff * s;
            const double sinc = std::abs(arg) < 1e-12 ? 1.0 : std::sin(arg) / arg;
            k[i] = cutoff * sinc * window;
            sum += k[i];
        }
        float* out = mTaps.data() + static_cast<size_t>(phase) * taps;
        const double norm = std::abs(sum) > 1e-12 ? 1.0 / sum : 1.0;
        for (int i = 0; i < taps; ++i) out[i] = static_cast<float>(k[i] * norm);
    }
}

void Resampler::reset() {
    mBuf.assign(static_cast<size_t>(mHalf), 0.0f); // pre-history is silence
    mBase = -mHalf;                                // absolute index of mBuf[0]
    mNum = 0;
}

void Resampler::process(const float* in, int samples, std::vector<float>& out) {
    if (passthrough()) {
        if (samples > 0) out.insert(out.end(), in, in + samples);
        return;
    }
    if (samples > 0) mBuf.insert(mBuf.end(), in, in + samples);
    for (;;) {
        const int64_t baseAbs = mNum / mL;          // floor(pos)
        const int phase = static_cast<int>(mNum % mL);
        const int base = static_cast<int>(baseAbs - mBase);
        // Kernel reads x[base - mHalf .. base + mHalf - 1].
        if (base + mHalf > static_cast<int>(mBuf.size())) break; // need more input
        const float* h = mTaps.data() + static_cast<size_t>(phase) * 2 * mHalf;
        float acc = 0.0f;
        for (int k = -mHalf; k < mHalf; ++k) acc += mBuf[static_cast<size_t>(base + k)] * h[k + mHalf];
        out.push_back(acc);
        mNum += mM;
        // Input before (nextBase - mHalf) can never be read again.
        const int64_t nextBase = mNum / mL;
        const int64_t drop = std::max<int64_t>(0, nextBase - mHalf - mBase);
        if (drop > 0) {
            mBuf.erase(mBuf.begin(), mBuf.begin() + static_cast<size_t>(drop));
            mBase += drop;
        }
    }
}

} // namespace bridge
