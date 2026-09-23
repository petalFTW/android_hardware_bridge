/*
 * Host tests for bridge::Analyzer (tempo / key / loudness).
 * SPDX-License-Identifier: Apache-2.0
 */
#include <gtest/gtest.h>

#include <cmath>
#include <cstdio>
#include <vector>

#include "Analyzer.h"

namespace {

constexpr int kRate = 48000;
constexpr int kCh = 2;

std::vector<float> clickTrack(int seconds, int bpm) {
    const int frames = kRate * seconds;
    std::vector<float> b(static_cast<size_t>(frames) * kCh, 0.0f);
    const int period = kRate * 60 / bpm;
    for (int f = 0; f < frames; ++f) {
        const float s = (f % period == 0) ? 1.0f : 0.0f;
        for (int c = 0; c < kCh; ++c) b[static_cast<size_t>(f) * kCh + c] = s;
    }
    return b;
}

// a chord (list of frequencies) for `seconds`
std::vector<float> chord(const std::vector<float>& freqs, float seconds) {
    const int frames = static_cast<int>(kRate * seconds);
    std::vector<float> b(static_cast<size_t>(frames) * kCh, 0.0f);
    const float amp = 0.2f / freqs.size();
    for (int f = 0; f < frames; ++f) {
        const float t = static_cast<float>(f) / kRate;
        float s = 0.0f;
        for (float hz : freqs) s += amp * sinf(2 * M_PI * hz * t);
        for (int c = 0; c < kCh; ++c) b[static_cast<size_t>(f) * kCh + c] = s;
    }
    return b;
}

void append(std::vector<float>& dst, const std::vector<float>& src) {
    dst.insert(dst.end(), src.begin(), src.end());
}

void feed(bridge::Analyzer& a, const std::vector<float>& x) {
    const int block = 960; // 480 frames
    for (size_t off = 0; off < x.size(); off += block) {
        const int n = static_cast<int>(std::min<size_t>(block, x.size() - off));
        a.process(x.data() + off, n);
    }
}

} // namespace

TEST(Analyzer, DetectsCMajorProgression) {
    // I-IV-V-I in C with bass roots: C, F, G, C
    std::vector<float> track;
    append(track, chord({130.81f, 261.63f, 329.63f, 392.00f}, 1.0f)); // C
    append(track, chord({174.61f, 349.23f, 440.00f, 523.25f}, 1.0f)); // F
    append(track, chord({196.00f, 392.00f, 493.88f, 587.33f}, 1.0f)); // G
    append(track, chord({130.81f, 261.63f, 329.63f, 392.00f}, 1.0f)); // C

    bridge::Analyzer a(kRate, kCh);
    feed(a, track);
    float c[12];
    a.chroma(c);
    const int k = a.analysis().keyPitchClass;
    const int maj = a.analysis().keyMajor;
    fprintf(stderr, "chroma:");
    for (int i = 0; i < 12; ++i) fprintf(stderr, " %.3f", c[i]);
    fprintf(stderr, " -> key %d %s\n", k, maj ? "major" : "minor");
    // Synthetic chords are ambiguous; require a harmonically related key
    // (C/G/F major or A/E minor - all within one step on the Camelot wheel).
    const bool related = (k == 0 && maj) || (k == 7 && maj) || (k == 5 && maj) ||
                         (k == 9 && !maj) || (k == 4 && !maj);
    EXPECT_TRUE(related) << "detected " << k << (maj ? " major" : " minor");
    EXPECT_GT(a.analysis().keyConfidence, 0.0f);
}

TEST(Analyzer, Detects120Bpm) {
    bridge::Analyzer a(kRate, kCh);
    auto track = clickTrack(12, 120);
    feed(a, track);
    // hop rate 93.75 Hz; 120 BPM -> ~47 hop lag (non-integer, tolerance window)
    EXPECT_NEAR(a.analysis().bpm, 120, 6);
    EXPECT_GT(a.analysis().beatPeriodSamples, 0);
    EXPECT_GT(a.analysis().tempoConfidence, 0.2f);
}

TEST(Analyzer, LoudnessTracksRms) {
    bridge::Analyzer a(kRate, kCh);
    const int N = kRate;
    std::vector<float> b(static_cast<size_t>(N) * kCh, 0.0f);
    for (int f = 0; f < N; ++f) {
        const float s = 0.5f * sinf(2 * M_PI * 440.0f * f / kRate);
        for (int c = 0; c < kCh; ++c) b[static_cast<size_t>(f) * kCh + c] = s;
    }
    feed(a, b);
    EXPECT_NEAR(a.analysis().loudnessRms, 0.5f / std::sqrt(2.0f), 0.02f);
}
