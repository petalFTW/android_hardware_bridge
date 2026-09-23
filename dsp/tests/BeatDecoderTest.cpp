/* SPDX-License-Identifier: Apache-2.0 */
#include <gtest/gtest.h>
#include <algorithm>
#include <cmath>
#include <vector>
#include "beatnet/BeatDecoder.h"
#include "beatnet/BeatNet.h"
#include "beatnet/InputLevel.h"
#include "beatnet/Resampler.h"

namespace {
constexpr int kRate = 48000;

// Feed a synthetic activation grid: pulses at `bpm`, every `beatsPerBar`-th
// pulse tagged as a downbeat. Pulse shape approximates BeatNet softmax output.
void feedGrid(bridge::BeatDecoder& d, int frames, float bpm, int beatsPerBar,
              float strength = 0.95f) {
    const float beatFrames = 60.0f / bpm / bridge::BeatDecoder::kFrameSeconds;
    for (int f = 0; f < frames; ++f) {
        float beat = 0.02f, down = 0.02f;
        const float dist = std::fmod(f, beatFrames);
        if (dist < 1.0f) {
            const int beatIndex = static_cast<int>(std::lround(f / beatFrames));
            if (beatIndex % beatsPerBar == 0) down = strength; else beat = strength;
        }
        d.push(beat, down, kRate);
    }
}
} // namespace

TEST(BeatNet, StreamingHistoryPreservesFrameIndicesAndProbabilities) {
    bridge::BeatNet net;
    ASSERT_TRUE(net.initEmbedded());
    EXPECT_EQ(net.lastFeature(), nullptr);
    std::vector<float> input(bridge::BeatNet::kHop), beat, down;
    int consumed = 0;
    // Cross both feature and activation history limits, including two evictions.
    for (int block = 0; block < 6200; ++block) {
        for (size_t i = 0; i < input.size(); ++i)
            input[i] = 0.1f * std::sin((block * input.size() + i) * 0.125);
        net.process(input.data(), static_cast<int>(input.size()));
        net.copyActivations(consumed, beat, down);
        ASSERT_EQ(beat.size(), static_cast<size_t>(net.frameCount() - consumed));
        ASSERT_EQ(down.size(), beat.size());
        if (!beat.empty()) {
            const float* logits = net.lastLogits();
            const float mx = std::max({logits[0], logits[1], logits[2]});
            const float sum = std::exp(logits[0] - mx) + std::exp(logits[1] - mx) +
                              std::exp(logits[2] - mx);
            EXPECT_NEAR(beat.back(), std::exp(logits[0] - mx) / sum, 1e-6);
            EXPECT_NEAR(down.back(), std::exp(logits[1] - mx) / sum, 1e-6);
            ASSERT_LE(net.features().size(), 1024u * bridge::BeatNet::kFeatureDim);
            EXPECT_EQ(net.lastFeature(), net.features().data() + net.features().size() -
                      bridge::BeatNet::kFeatureDim);
        }
        consumed = net.frameCount();
    }
    net.copyActivations(0, beat, down);
    EXPECT_EQ(beat, net.beatActivation());
    EXPECT_EQ(down, net.downbeatActivation());
    net.reset();
    EXPECT_EQ(net.frameCount(), 0);
    EXPECT_EQ(net.lastFeature(), nullptr);
}

TEST(Resampler, OutputDoesNotDependOnInputChunkSize) {
    for (int rate : {22050, 44100, 48000, 96000}) {
        bridge::Resampler whole, chunked;
        whole.init(rate, 22050);
        chunked.init(rate, 22050);
        std::vector<float> input(4096), expected, actual;
        for (size_t i = 0; i < input.size(); ++i) input[i] = std::sin(i * 0.13);
        whole.process(input.data(), input.size(), expected);
        for (const float& sample : input) chunked.process(&sample, 1, actual);
        EXPECT_EQ(expected, actual) << rate;
    }
}

TEST(InputLevel, SilenceAndResetStaySilent) {
    bridge::InputLevel level;
    std::vector<float> input(512, 0), output;
    for (int i = 0; i < 100; ++i) level.process(input.data(), input.size(), kRate, output);
    EXPECT_EQ(input, output);
    EXPECT_FLOAT_EQ(level.gain(), 1);
    input.assign(512, 0.001f);
    for (int i = 0; i < 100; ++i) level.process(input.data(), input.size(), kRate, output);
    EXPECT_GT(level.gain(), 10);
    EXPECT_FLOAT_EQ(input[0], 0.001f);
    level.reset();
    EXPECT_FLOAT_EQ(level.gain(), 1);
}

TEST(BeatDecoder, LocksOntoSteady120BpmGrid) {
    bridge::BeatDecoder d;
    feedGrid(d, 1500, 120, 4); // 30 s
    EXPECT_TRUE(d.confident());
    EXPECT_NEAR(d.bpm(), 120, 2);
    EXPECT_EQ(d.beatsPerBar(), 4);
    EXPECT_GT(d.confidence(), 0.5f);
    EXPECT_GT(d.samplesToNextBeat(), 0);
    EXPECT_LE(d.samplesToNextBeat(), d.beatPeriodSamples() + kRate / 50);
    EXPECT_GT(d.samplesToNextDownbeat(), 0);
    EXPECT_LE(d.samplesToNextDownbeat(), 4 * d.beatPeriodSamples() + kRate / 50);
    EXPECT_NEAR(d.beatPeriodSamples(), 60.0 * kRate / 120, kRate / 50.0);
}

TEST(BeatDecoder, TracksThreeBeatMeter) {
    bridge::BeatDecoder d;
    feedGrid(d, 1500, 90, 3);
    EXPECT_TRUE(d.confident());
    EXPECT_NEAR(d.bpm(), 90, 2);
    EXPECT_EQ(d.beatsPerBar(), 3);
}

TEST(BeatDecoder, SilenceAndSubThresholdNoiseProduceNoGrid) {
    bridge::BeatDecoder d;
    for (int f = 0; f < 1500; ++f) d.push(0.01f, 0.01f, kRate);
    EXPECT_FALSE(d.confident());
    d.reset();
    // Flicker that never reaches the trigger threshold must stay unarmed.
    for (int f = 0; f < 1500; ++f) {
        const float v = 0.15f + 0.15f * std::sin(f * 0.7f) + 0.12f * std::sin(f * 2.3f);
        d.push(v, v * 0.5f, kRate);
    }
    EXPECT_FALSE(d.confident());
}

TEST(BeatDecoder, ResetClearsState) {
    bridge::BeatDecoder d;
    feedGrid(d, 1500, 120, 4);
    ASSERT_TRUE(d.confident());
    d.reset();
    EXPECT_FALSE(d.confident());
    EXPECT_EQ(d.beatCount(), 0);
}

TEST(BeatDecoder, WeakGridDoesNotOverrideFallback) {
    bridge::BeatDecoder d;
    feedGrid(d, 1500, 120, 4, 0.51f);
    EXPECT_EQ(d.bpm(), 120);
    EXPECT_LT(d.confidence(), 0.5f);
    EXPECT_FALSE(d.confident());
}

TEST(BeatDecoder, ScoresRisingPeaksAndDelayedDownbeatClass) {
    bridge::BeatDecoder d;
    for (int f = 0; f < 1500; ++f) {
        const int phase = f % 25;
        const bool downbeat = (f / 25) % 4 == 0;
        float beat = 0.01f, down = 0.01f;
        if (phase == 0) { beat = 0.3f; down = 0.22f; }
        if (phase == 1) { beat = downbeat ? 0.03f : 0.95f; down = downbeat ? 0.95f : 0.03f; }
        d.push(beat, down, kRate);
    }
    EXPECT_TRUE(d.confident());
    EXPECT_EQ(d.bpm(), 120);
    EXPECT_EQ(d.beatsPerBar(), 4);
    EXPECT_GT(d.samplesToNextDownbeat(), 0);
}

TEST(Resampler, PreservesToneFrequencyAcrossRates) {
    for (int inRate : {44100, 48000, 96000}) {
        bridge::Resampler r;
        r.init(inRate, 22050);
        std::vector<float> out;
        constexpr float hz = 440.0f;
        const int frames = inRate * 2;
        std::vector<float> in(frames);
        for (int i = 0; i < frames; ++i) in[i] = 0.5f * std::sin(2 * M_PI * hz * i / inRate);
        // Feed in blocks to exercise streaming state.
        for (size_t o = 0; o < in.size(); o += 1000)
            r.process(in.data() + o, static_cast<int>(std::min<size_t>(1000, in.size() - o)), out);
        const size_t want = static_cast<size_t>(inRate) * 2 * 22050 / inRate; // 2 s
        EXPECT_GT(out.size(), want - 100) << inRate;  // filter delay only
        EXPECT_LT(out.size(), want + 100) << inRate;
        // Measure frequency on the steady part (skip the first 0.25 s).
        const size_t start = 5512, n = 11025;
        ASSERT_GT(out.size(), start + n);
        double re = 0, im = 0;
        for (size_t i = 0; i < n; ++i) {
            const double ph = 2 * M_PI * hz * i / 22050.0;
            re += out[start + i] * std::cos(ph);
            im += out[start + i] * std::sin(ph);
        }
        const double amp = 2 * std::hypot(re, im) / n;
        EXPECT_GT(amp, 0.35) << inRate; // little energy lost at 440 Hz
    }
}

TEST(Resampler, PassthroughAtTargetRate) {
    bridge::Resampler r;
    r.init(22050, 22050);
    EXPECT_TRUE(r.passthrough());
    std::vector<float> out;
    const std::vector<float> in(1000, 0.25f);
    r.process(in.data(), static_cast<int>(in.size()), out);
    EXPECT_EQ(out.size(), in.size());
    EXPECT_EQ(out[500], in[500]);
}
