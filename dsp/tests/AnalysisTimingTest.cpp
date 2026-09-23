/* SPDX-License-Identifier: Apache-2.0 */
#include <gtest/gtest.h>
#include "AnalysisTiming.h"
#include "Loop.h"
#include <vector>
using namespace bridge;
TEST(AnalysisTiming, AdvancesBeatAndMeterOnPcmTimeline) {
    MusicalAnalysis a; a.bpm = 120; a.beatConfidence = .9f;
    a.beatPeriodSamples = 24000; a.samplesToNextBeat = 2400;
    a.downbeatEveryBeats = 3; a.samplesToNextDownbeat = 26400;
    auto b = advanceAnalysis(a, 100000, 104800, 48000);
    EXPECT_EQ(b.samplesToNextBeat, 21600);
    EXPECT_EQ(b.samplesToNextDownbeat, 21600);
    EXPECT_EQ(b.downbeatEveryBeats, 3);
}
TEST(AnalysisTiming, ExactBeatWrapsToFollowingBeat) {
    MusicalAnalysis a; a.beatConfidence = 1; a.beatPeriodSamples = 24000;
    a.samplesToNextBeat = 1000;
    EXPECT_EQ(advanceAnalysis(a, 0, 1000, 48000).samplesToNextBeat, 24000);
}
TEST(AnalysisTiming, BacklogCannotPublishAConfidentStaleGrid) {
    MusicalAnalysis a; a.bpm = 120; a.tempoConfidence = .9f; a.beatConfidence = .9f;
    a.beatPeriodSamples = a.samplesToNextBeat = 24000;
    auto b = advanceAnalysis(a, 0, 13000, 48000);
    EXPECT_EQ(b.bpm, 120); EXPECT_EQ(b.beatConfidence, 0); EXPECT_EQ(b.samplesToNextBeat, 0);
    EXPECT_EQ(advanceAnalysis(a, 0, 100000, 48000).bpm, 0);
    EXPECT_EQ(advanceAnalysis(a, 100, 0, 48000).bpm, 0);
}
TEST(Loop, SeamPreservesTransientSpacingForTwentyRepeats) {
    std::vector<float> samples(24000, 0);
    samples[1000] = .8f; samples.back() = .1f;
    int previous = -1, count = 0;
    for (int i = 0; i < 24000 * 20; ++i) {
        const float v = loopSample(samples.data(), samples.size(), 1, i, 0, 96);
        if (v > .7f) { if (previous >= 0) EXPECT_EQ(i - previous, 24000); previous = i; ++count; }
    }
    EXPECT_EQ(count, 20);
    EXPECT_FLOAT_EQ(loopSample(samples.data(), samples.size(), 1, 0, 0, 96), samples.back());
}
