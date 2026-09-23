/* SPDX-License-Identifier: Apache-2.0 */
#include <gtest/gtest.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>
#include "BridgeEngine.h"
namespace {
constexpr int rate = 48000;
std::vector<float> tone(int frames, float hz, float amp = .3f, int channels = 2, int sr = rate) {
    std::vector<float> v(frames * channels);
    for (int i = 0; i < frames; ++i)
        for (int c = 0; c < channels; ++c) v[i * channels + c] = amp * std::sin(2 * M_PI * hz * i / sr);
    return v;
}
std::vector<float> feed(bridge::BridgeEngine& e, std::vector<float> in) {
    std::vector<float> out(in.size());
    // Realistic callback size, also exercise in-place processing in other tests.
    for (size_t i = 0; i < in.size();) {
        const int n = std::min<size_t>(480 * e.channelCount(), in.size() - i);
        e.process(in.data() + i, out.data() + i, n); i += n;
    }
    return out;
}
float component(const std::vector<float>& v, float hz, int first, int frames) {
    double re = 0, im = 0;
    for (int f = 0; f < frames; ++f) {
        const double phase = 2 * M_PI * hz * f / rate;
        re += v[(first + f) * 2] * std::cos(phase);
        im += v[(first + f) * 2] * std::sin(phase);
    }
    return 2 * std::hypot(re, im) / frames;
}
std::vector<float> chord(std::initializer_list<float> hz, int frames, float amp) {
    std::vector<float> v(frames * 2, 0.0f);
    for (float f : hz)
        for (int i = 0; i < frames; ++i) {
            const float s = amp * std::sin(2 * M_PI * f * i / rate);
            v[i * 2] += s; v[i * 2 + 1] += s;
        }
    return v;
}
bridge::MusicalAnalysis rhythm(int bpm = 120) {
    bridge::MusicalAnalysis a; a.bpm = bpm; a.tempoConfidence = .9f;
    a.beatConfidence = .9f; a.beatPeriodSamples = rate * 60 / bpm;
    a.downbeatEveryBeats = 4; a.samplesToNextBeat = a.beatPeriodSamples;
    a.samplesToNextDownbeat = a.beatPeriodSamples * 4;
    a.loudnessRms = .2f; return a;
}
}
TEST(BridgeEngine, DisabledAndLiveAreIdentity) {
    bridge::BridgeEngine e(rate, 2);
    const auto input = tone(4800, 440);
    EXPECT_EQ(feed(e, input), input);
    e.enable(); EXPECT_EQ(feed(e, input), input);
    EXPECT_EQ(e.latencyMs(), 0);
}
TEST(BridgeEngine, BothTracksOverlapWithoutSilencePriming) {
    for (int fade : {250, 1000, 4000, 6000, 12000}) {
        bridge::BridgeEngine e(rate, 2); e.enable(); e.setFadeMs(fade);
        feed(e, tone(rate * 2, 440)); e.setAnalysis(rhythm());
        e.boundary();
        auto out = feed(e, tone(rate * (std::max(2000, fade) / 1000 + 1), 880));
        const int mid = std::min(fade * rate / 4000, rate);
        const int window = std::min(fade * rate / 4000, 4800);
        EXPECT_GT(component(out, 440, mid, window), .03f) << fade;
        EXPECT_GT(component(out, 880, mid, window), .01f) << fade;
        EXPECT_EQ(e.stateId(), static_cast<int>(bridge::State::Live));
    }
}
TEST(BridgeEngine, TwentyConsecutiveTransitionsRetainOnlyOutgoingSong) {
    bridge::BridgeEngine e(rate, 2); e.enable();
    float outgoing = 400;
    feed(e, tone(rate * 2, outgoing));
    for (int i = 0; i < 20; ++i) {
        e.setAnalysis(rhythm()); e.armTransition(100);
        feed(e, tone(rate / 10, outgoing));
        e.boundary(0, i + 1);
        const float incoming = 600 + i * 100;
        auto out = feed(e, tone(rate * 3, incoming));
        EXPECT_GT(component(out, outgoing, 4800, 4800), .04f) << i;
        EXPECT_GT(component(out, incoming, 4800, 4800), .02f) << i;
        EXPECT_LT(component(out, outgoing, rate * 2, 4800), .005f) << i;
        EXPECT_EQ(e.latencyMs(), 0);
        outgoing = incoming;
    }
}
TEST(BridgeEngine, AwaitIncomingBridgesSilenceAndTimesOut) {
    bridge::BridgeEngine e(rate, 2); e.enable();
    feed(e, tone(rate, 440)); e.boundary();
    auto gap = feed(e, std::vector<float>(rate, 0)); // half a second
    EXPECT_GT(component(gap, 440, 4800, 4800), .02f);
    EXPECT_EQ(e.stateId(), static_cast<int>(bridge::State::AwaitIncoming));
    auto out = feed(e, tone(rate, 880));
    EXPECT_GT(component(out, 440, 2400, 4800), .01f);
    EXPECT_GT(component(out, 880, 2400, 4800), .02f);
    e.boundary();
    auto silence = feed(e, std::vector<float>(rate * 6, 0));
    EXPECT_EQ(e.stateId(), static_cast<int>(bridge::State::Live));
    EXPECT_EQ(silence.back(), 0);
}
TEST(BridgeEngine, CancelClearsTailAndAnalysis) {
    for (int mode = 0; mode < 3; ++mode) {
        bridge::BridgeEngine e(rate, 2); e.enable();
        feed(e, tone(rate, 440)); e.setAnalysis(rhythm()); e.boundary();
        feed(e, tone(4800, 880));
        if (mode == 0) e.resync(); else if (mode == 1) e.abortTransition(); else { e.disable(); e.enable(); }
        auto out = feed(e, std::vector<float>(rate * 2, 0));
        EXPECT_TRUE(std::all_of(out.begin(), out.end(), [](float x) { return x == 0; }));
        int32_t a[9] = {}; e.getAnalysis(a, 9); EXPECT_EQ(a[0], 0);
    }
}
TEST(BridgeEngine, LateBoundarySelectsHistoryBeforeIncoming) {
    bridge::BridgeEngine e(rate, 2); e.enable();
    feed(e, tone(rate * 2, 440)); feed(e, tone(rate / 4, 880));
    e.setAnalysis(rhythm()); e.boundary(250);
    auto out = feed(e, tone(rate, 880));
    EXPECT_GT(component(out, 440, 4800, 4800), .05f);
    EXPECT_GT(component(out, 880, 4800, 4800), .02f);
}
TEST(BridgeEngine, ConfirmationDoesNotRestartPredictedBridge) {
    bridge::BridgeEngine e(rate, 2); e.enable(); feed(e, tone(rate, 440));
    e.armTransition(0); e.boundary(0, 1); feed(e, tone(4800, 880));
    int32_t before[7] = {}, after[7] = {};
    e.getDiagnostics(before, 7); e.boundary(100, 1); e.getDiagnostics(after, 7);
    EXPECT_EQ(before[2], after[2]); EXPECT_EQ(before[6], after[6]);
}
TEST(BridgeEngine, PredictionCannotMixOutgoingWithItself) {
    bridge::BridgeEngine e(rate, 2); e.enable();
    feed(e, tone(rate, 440)); e.armTransition(100);
    const auto outgoing = tone(rate * 2, 440);
    EXPECT_EQ(feed(e, outgoing), outgoing);
    int32_t d[7] = {}; e.getDiagnostics(d, 7);
    EXPECT_EQ(d[2], 0);
    e.boundary(0, 1);
    auto out = feed(e, tone(rate, 880));
    EXPECT_GT(component(out, 440, 2400, 4800), .02f);
    EXPECT_GT(component(out, 880, 2400, 4800), .02f);
}
TEST(BridgeEngine, ConfirmedIdCannotReplayAfterCompletionOrCancellation) {
    bridge::BridgeEngine e(rate, 2); e.enable();
    feed(e, tone(rate, 440)); e.boundary(0, 7);
    feed(e, tone(rate * 2, 880));
    int32_t before[7] = {}, after[7] = {}; e.getDiagnostics(before, 7);
    e.boundary(0, 7); e.boundary(0, 6); e.getDiagnostics(after, 7);
    EXPECT_EQ(before[2], after[2]); EXPECT_EQ(before[6], after[6]);
    e.resync(); feed(e, tone(rate, 1200)); e.boundary(0, 7);
    e.getDiagnostics(after, 7); EXPECT_EQ(before[2], after[2]);
}
TEST(BridgeEngine, DistinctRapidSkipReplacesOlderTail) {
    bridge::BridgeEngine e(rate, 2); e.enable();
    feed(e, tone(rate, 440)); e.boundary(0, 1);
    feed(e, tone(rate / 4, 880)); e.boundary(0, 2);
    auto out = feed(e, tone(rate, 1320));
    EXPECT_LT(component(out, 440, 4800, 4800), .005f);
    EXPECT_GT(component(out, 880, 4800, 4800), .02f);
    EXPECT_GT(component(out, 1320, 4800, 4800), .02f);
    int32_t d[7] = {}; e.getDiagnostics(d, 7); EXPECT_EQ(d[2], 2);
}
TEST(BridgeEngine, NoHistoryDoesNotDuckIncoming) {
    bridge::BridgeEngine e(rate, 2); e.enable(); e.boundary();
    const auto input = tone(4800, 880); EXPECT_EQ(input, feed(e, input));
}
TEST(BridgeEngine, StereoLimiterAndFormatsStayFinite) {
    for (int sr : {8000, 44100, 48000, 96000, 192000}) for (int ch : {1, 2, 6, 8}) {
        bridge::BridgeEngine e(sr, ch); e.enable();
        feed(e, tone(sr, 440, .99f, ch, sr)); e.setAnalysis(rhythm()); e.boundary();
        auto input = tone(sr, 880, .99f, ch, sr);
        e.process(input.data(), input.data(), input.size());
        for (float s : input) ASSERT_TRUE(std::isfinite(s) && std::fabs(s) <= .981f);
    }
}
TEST(BridgeEngine, MalformedSamplesCannotPoisonHistory) {
    bridge::BridgeEngine e(rate, 2); e.enable();
    std::vector<float> bad = {NAN, INFINITY, -INFINITY, .2f, .3f};
    e.process(bad.data(), bad.data(), bad.size());
    for (float s : bad) EXPECT_TRUE(std::isfinite(s));
}
TEST(BridgeEngine, RhythmicOverlapQuantizesToWholeBars) {
    bridge::BridgeEngine e(rate, 2); e.enable(); e.setFadeMs(5000);
    feed(e, tone(rate, 440)); e.setAnalysis(rhythm(120)); // 120 BPM -> 2 s bar
    e.boundary();
    feed(e, tone(rate * 39 / 10, 880)); // 3.9 s: still inside 2 bars (4 s)
    EXPECT_EQ(e.stateId(), static_cast<int>(bridge::State::Mixing));
    feed(e, tone(rate / 5, 880));       // 4.1 s: whole-bar overlap finished
    EXPECT_EQ(e.stateId(), static_cast<int>(bridge::State::Live));
}
TEST(BridgeEngine, WaitsForTheNextDownbeatBeforeBridging) {
    bridge::BridgeEngine e(rate, 2); e.enable(); e.setFadeMs(4000);
    feed(e, tone(rate * 2, 440, .3f));
    auto a = rhythm(120);
    a.samplesToNextDownbeat = a.beatPeriodSamples; // next downbeat half a second away
    e.setAnalysis(a); e.boundary();
    auto out = feed(e, tone(rate, 880, .3f));
    // no tail for the first beat: the old code rewound into the last bar here
    EXPECT_LT(component(out, 440, 4800, 4800), .01f);
    EXPECT_GT(component(out, 880, 4800, 4800), .1f);
    // once the bar line hits, the retained bar enters instead of mid-beat
    EXPECT_GT(component(out, 440, 28800, 4800), .05f);
}
TEST(BridgeEngine, ShortMaximumDoesNotExpandToABar) {
    bridge::BridgeEngine e(rate, 2); e.enable(); e.setFadeMs(250);
    feed(e, tone(rate, 440)); e.setAnalysis(rhythm(60)); e.boundary();
    auto out = feed(e, tone(rate / 2, 880));
    EXPECT_EQ(e.stateId(), static_cast<int>(bridge::State::Live));
    EXPECT_LT(component(out, 440, rate * 3 / 10, 4800), .001f);
}
TEST(BridgeEngine, DetectedThreeBeatMeterControlsDuration) {
    bridge::BridgeEngine e(rate, 2); e.enable(); e.setFadeMs(3500);
    feed(e, tone(rate * 2, 440));
    auto a = rhythm(120); a.downbeatEveryBeats = 3;
    a.samplesToNextDownbeat = a.beatPeriodSamples * 3; e.setAnalysis(a); e.boundary();
    feed(e, tone(rate * 29 / 10, 880));
    EXPECT_EQ(e.stateId(), static_cast<int>(bridge::State::Mixing));
    feed(e, tone(rate / 5, 880));
    EXPECT_EQ(e.stateId(), static_cast<int>(bridge::State::Live));
}
TEST(BridgeEngine, LongMeterFitsTailCapacity) {
    bridge::BridgeEngine e(rate, 2); e.enable();
    feed(e, tone(rate * 10, 440));
    auto a = rhythm(60); a.downbeatEveryBeats = 8;
    a.samplesToNextDownbeat = a.beatPeriodSamples * 8; e.setAnalysis(a); e.boundary();
    EXPECT_LE(e.tailFrames(), static_cast<size_t>(rate * 4));
}
TEST(BridgeEngine, LateProfilePreservesSelectedStyle) {
    for (int style : {1, 2}) {
        bridge::BridgeEngine e(rate, 2); e.enable(); e.setStyle(style);
        feed(e, tone(rate, 440)); e.setAnalysis(rhythm()); e.boundary();
        const auto character = e.plan().character;
        e.setIncomingProfile(rhythm(125));
        EXPECT_EQ(e.plan().character, character);
    }
}
TEST(BridgeEngine, RapidSkipUsesNewIncomingProfile) {
    bridge::BridgeEngine e(rate, 2); e.enable();
    feed(e, tone(rate, 440)); e.setAnalysis(rhythm()); e.boundary(0, 1);
    feed(e, tone(rate / 4, 880)); e.setAnalysis(rhythm());
    e.setIncomingProfile(rhythm(126)); e.boundary(0, 2);
    EXPECT_NEAR(e.plan().speedA, 1.05f, .001f);
}
TEST(BridgeEngine, BassSwapDelaysIncomingLow) {
    bridge::BridgeEngine e(rate, 2); e.enable(); e.setFadeMs(2000); // 1 bar @120
    feed(e, chord({50, 3000}, rate, .25f));
    e.setAnalysis(rhythm(120)); e.boundary();
    auto out = feed(e, chord({60, 6000}, rate * 2, .25f));
    // Early: the incoming high is audible but its sub-bass is still held back.
    const float earlyHigh = component(out, 6000, 19200, 4800);
    const float earlyLow = component(out, 60, 19200, 4800);
    const float lateLow = component(out, 60, 72000, 4800);
    EXPECT_GT(earlyHigh, .02f);
    EXPECT_GT(lateLow, .05f);
    EXPECT_LT(earlyLow, lateLow * .6f);
    EXPECT_LT(earlyLow, earlyHigh);
}
TEST(BridgeEngine, FadeOutTailRollsStrongEarlierBar) {
    bridge::BridgeEngine e(rate, 2); e.enable(); e.setFadeMs(2000);
    feed(e, tone(rate * 2, 440, .3f));   // strong bar
    feed(e, tone(rate * 2, 440, .015f)); // fading final bar
    e.setAnalysis(rhythm(120)); e.boundary();
    auto out = feed(e, std::vector<float>(rate / 2, 0));
    // The retained loop must be the loud bar, not the quiet ending.
    EXPECT_GT(component(out, 440, 0, 4800), .1f);
}
TEST(BridgeEngine, ContinuousEndingLoopsRecentBarNotEarlier) {
    bridge::BridgeEngine e(rate, 2); e.enable(); e.setFadeMs(2000);
    feed(e, tone(rate * 2, 440, .3f)); // earlier energetic bar
    feed(e, tone(rate * 2, 660, .3f)); // recent energetic bar, same level
    e.setAnalysis(rhythm(120)); e.boundary();
    auto out = feed(e, std::vector<float>(rate / 2, 0));
    // A continuous ending keeps looping the bar it ended on, rather than
    // jumping back to an older, unrelated bar (the audible "rewind").
    EXPECT_GT(component(out, 660, 0, 4800), .1f);
    EXPECT_LT(component(out, 440, 0, 4800), .05f);
}
TEST(BridgeEngine, FourBandSplitReconstructsInput) {
    bridge::Crossover state;
    const float k1 = 1 - std::exp(-2 * M_PI * 90 / rate);
    const float k2 = 1 - std::exp(-2 * M_PI * 250 / rate);
    const float k3 = 1 - std::exp(-2 * M_PI * 2000 / rate);
    uint32_t seed = 12345;
    for (int i = 0; i < 20000; ++i) {
        seed = seed * 1664525u + 1013904223u;
        const float x = static_cast<int32_t>(seed) / 2147483648.0f;
        float band[4];
        bridge::split4(state, x, k1, k2, k3, band);
        EXPECT_NEAR(band[0] + band[1] + band[2] + band[3], x, 1e-3f) << i;
    }
}
TEST(BridgeEngine, AlignsSubSwapToDownbeat) {
    bridge::BridgeEngine e(rate, 2); e.enable(); e.setFadeMs(2000);
    feed(e, tone(rate, 440));
    bridge::MusicalAnalysis a = rhythm(120);
    a.beatPeriodSamples = 24000;     // 120 BPM at 48 kHz
    a.samplesToNextDownbeat = 24000; // next downbeat half a second away
    e.setAnalysis(a); e.boundary();
    const auto& p = e.plan();
    const float center = 0.5f * (p.bands[0].aStart + p.bands[0].aEnd);
    EXPECT_NEAR(center, 0.25f, 0.06f);
}
TEST(BridgeEngine, ReportsPerBandLevels) {
    bridge::BridgeEngine e(rate, 2); e.enable(); e.setFadeMs(2000);
    feed(e, chord({50, 3000}, rate, .25f));
    e.setAnalysis(rhythm(120)); e.boundary();
    feed(e, chord({60, 6000}, rate * 2, .25f));
    int32_t d[16] = {}; e.getDiagnostics(d, 16);
    EXPECT_GT(d[12], 0); // sub band carried energy
    EXPECT_GT(d[15], 0); // high band carried energy
}
TEST(BridgeEngine, ExposesBeatGridFromAnalysis) {
    bridge::BridgeEngine e(rate, 2); e.enable();
    bridge::MusicalAnalysis a = rhythm(120);
    a.samplesToNextBeat = 11025; a.samplesToNextDownbeat = 44100; a.beatPeriodSamples = 24000;
    e.setAnalysis(a);
    int32_t v[11] = {}; e.getAnalysis(v, 11);
    EXPECT_EQ(v[3], 11025); EXPECT_EQ(v[9], 44100); EXPECT_EQ(v[10], 24000);
}

TEST(BridgeEngine, LongQuietEndingDoesNotEraseOutgoingLoop) {
    bridge::BridgeEngine e(rate, 2); e.enable(); e.setFadeMs(2000);
    feed(e, tone(rate * 4, 440, .003f));
    feed(e, tone(rate * 6, 440, .000001f));
    e.setAnalysis(rhythm(120)); e.boundary();
    int32_t d[12] = {}; e.getDiagnostics(d, 12);
    EXPECT_NE(d[4], static_cast<int>(bridge::Fallback::NoHistory));
    auto out = feed(e, std::vector<float>(rate / 2, 0));
    EXPECT_GT(component(out, 440, 0, 4800), .001f);
}
TEST(BridgeEngine, ContinuousInputsDoNotAcquireZeroEnergyDip) {
    bridge::BridgeEngine e(rate, 2); e.enable();
    feed(e, tone(rate, 440)); e.setAnalysis(rhythm()); e.boundary();
    auto out = feed(e, tone(rate * 3, 880));
    for (size_t i = 0; i + 960 <= out.size(); i += 960) {
        double energy = 0;
        for (size_t j = i; j < i + 960; ++j) energy += out[j] * out[j];
        EXPECT_GT(energy / 960, .001) << i;
    }
}
TEST(BridgeEngine, TempoWithoutPhaseCannotCreateLongRhythmicLoop) {
    bridge::BridgeEngine e(rate, 2); e.enable(); e.setFadeMs(10000);
    feed(e, tone(rate, 440)); auto a = rhythm(); a.beatConfidence = 0;
    e.setAnalysis(a); e.boundary(); feed(e, tone(rate, 880));
    EXPECT_EQ(e.stateId(), static_cast<int>(bridge::State::Live));
}
TEST(BridgeEngine, FilterExitReturnsToDryWithoutAnEndpointStep) {
    bridge::BridgeEngine e(rate, 2); e.enable(); e.setFadeMs(1000);
    auto a = rhythm(); a.keyConfidence = 1; a.keyPitchClass = 0; a.camelot = 8;
    auto b = a; b.keyPitchClass = 6; b.camelot = 2;
    feed(e, tone(rate, 440)); e.setAnalysis(a); e.setIncomingProfile(b); e.boundary();
    const auto in = tone(rate * 2, 6000);
    auto out = feed(e, in);
    EXPECT_NEAR(out[rate * 2 - 2], in[rate * 2 - 2], 1e-5f);
    for (int i = rate * 2; i < rate * 2 + 960; ++i) EXPECT_EQ(out[i], in[i]);
}
TEST(BridgeEngine, OutputIsIndependentOfCallbackSize) {
    auto outgoing = chord({50, 3000}, rate, .25f);
    auto incoming = chord({60, 6000}, rate * 2, .25f);
    std::vector<float> reference;
    for (int chunk : {120, 256, 480, 960}) {
        bridge::BridgeEngine e(rate, 2); e.enable(); e.setFadeMs(2000);
        std::vector<float> out(outgoing.size() + incoming.size());
        auto run = [&](std::vector<float>& in, size_t offset) {
            for (size_t i = 0; i < in.size();) {
                const int n = static_cast<int>(std::min<size_t>(
                        static_cast<size_t>(chunk) * 2, in.size() - i));
                e.process(in.data() + i, out.data() + offset + i, n);
                i += n;
            }
        };
        run(outgoing, 0);
        e.setAnalysis(rhythm(120));
        e.boundary();
        run(incoming, outgoing.size());
        if (reference.empty()) reference = out;
        else EXPECT_EQ(out, reference) << "chunk=" << chunk;
    }
}
