/*
 * Host tests for bridge::TempoStretch (Sonic wrapper).
 * SPDX-License-Identifier: Apache-2.0
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <vector>

#include "TempoStretch.h"

namespace {

constexpr int kRate = 48000;
constexpr int kCh = 2;

std::vector<float> sine(int frames, float hz, float amp) {
    std::vector<float> b(static_cast<size_t>(frames) * kCh, 0.0f);
    for (int f = 0; f < frames; ++f) {
        const float s = amp * sinf(2.0f * static_cast<float>(M_PI) * hz * f / kRate);
        for (int c = 0; c < kCh; ++c) b[static_cast<size_t>(f) * kCh + c] = s;
    }
    return b;
}

std::vector<float> run(bridge::TempoStretch& ts, const std::vector<float>& in) {
    std::vector<float> out;
    std::vector<float> tmp(2048 * kCh);
    const int inFrames = static_cast<int>(in.size() / kCh);
    int off = 0;
    while (off < inFrames) {
        const int n = std::min(2048, inFrames - off);
        ts.write(in.data() + static_cast<size_t>(off) * kCh, n);
        off += n;
        int r;
        while ((r = ts.read(tmp.data(), 2048)) > 0) {
            out.insert(out.end(), tmp.begin(), tmp.begin() + static_cast<size_t>(r) * kCh);
        }
    }
    ts.flush();
    int r;
    while ((r = ts.read(tmp.data(), 2048)) > 0) {
        out.insert(out.end(), tmp.begin(), tmp.begin() + static_cast<size_t>(r) * kCh);
    }
    return out;
}

// rough frequency estimate via zero crossings on the left channel
float estimateHz(const std::vector<float>& interleaved) {
    int crossings = 0;
    int first = -1, last = -1;
    for (size_t f = 1; f < interleaved.size() / kCh; ++f) {
        const float a = interleaved[(f - 1) * kCh];
        const float b = interleaved[f * kCh];
        if (a <= 0.0f && b > 0.0f) {
            if (first < 0) first = static_cast<int>(f);
            last = static_cast<int>(f);
            ++crossings;
        }
    }
    if (crossings < 2 || last <= first) return 0.0f;
    return static_cast<float>(kRate) * (crossings - 1) / (last - first);
}

} // namespace

TEST(TempoStretch, PreservesPitchWhileChangingTempo) {
    for (float speed : {0.75f, 0.9f, 1.1f, 1.25f}) {
        bridge::TempoStretch ts(kRate, kCh);
        ts.setSpeed(speed);
        auto in = sine(kRate, 440.0f, 0.5f);
        auto out = run(ts, in);
        ASSERT_FALSE(out.empty()) << "speed " << speed;
        // pitch must stay ~440 Hz (that is the whole point vs resampling)
        EXPECT_NEAR(estimateHz(out), 440.0f, 30.0f) << "speed " << speed;
    }
}

TEST(TempoStretch, OutputLengthTracksSpeed) {
    bridge::TempoStretch slow(kRate, kCh);
    slow.setSpeed(0.5f);
    auto in = sine(kRate / 2, 440.0f, 0.5f); // 0.5 s
    auto outSlow = run(slow, in);

    bridge::TempoStretch fast(kRate, kCh);
    fast.setSpeed(2.0f);
    auto outFast = run(fast, in);

    ASSERT_FALSE(outSlow.empty());
    ASSERT_FALSE(outFast.empty());
    // slower speed -> more output samples for the same input
    EXPECT_GT(outSlow.size(), outFast.size());
    EXPECT_GT(outSlow.size(), in.size());
}
