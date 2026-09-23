/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

namespace bridge {
// Analysis-only gain: the effect receives volume-attenuated PCM. Maintain a
// slow level estimate so the model sees useful magnitudes without changing
// the audible signal or the loudness measurements used by the mixer.
class InputLevel {
 public:
    void reset() { mPower = 0; mGain = 1; }
    float gain() const { return mGain; }
    void process(const float* in, int n, int rate, std::vector<float>& out) {
        out.resize(n);
        if (n <= 0) return;
        double power = 0;
        for (int i = 0; i < n; ++i) power += in[i] * in[i];
        power /= n;
        const double seconds = static_cast<double>(n) / rate;
        const double time = power > mPower ? 0.1 : 3.0;
        mPower += (1 - std::exp(-seconds / time)) * (power - mPower);
        const float rms = std::sqrt(mPower);
        // Do not chase digital silence; cap amplification of very quiet input.
        const float target = rms > 0.00005f ? std::clamp(0.1f / rms, 1.0f, 128.0f) : 1.0f;
        const float end = mGain + (1 - std::exp(-seconds / 0.05)) * (target - mGain);
        for (int i = 0; i < n; ++i) {
            const float gain = mGain + (end - mGain) * (i + 1) / n;
            out[i] = std::clamp(in[i] * gain, -1.0f, 1.0f);
        }
        mGain = end;
    }
 private:
    double mPower = 0;
    float mGain = 1;
};
} // namespace bridge
