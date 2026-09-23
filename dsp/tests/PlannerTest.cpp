/*
 * Host tests for bridge::planTransition.
 * SPDX-License-Identifier: Apache-2.0
 */
#include <gtest/gtest.h>

#include "Planner.h"

namespace {

bridge::MusicalAnalysis makeAnalysis(int bpm, int keyPc, bool major, float rms) {
    bridge::MusicalAnalysis a;
    a.bpm = bpm;
    a.tempoConfidence = a.keyConfidence = 0.9f;
    a.beatPeriodSamples = bpm > 0 ? 48000 * 60 / bpm : 0;
    a.keyPitchClass = keyPc;
    a.keyMajor = major ? 1 : 0;
    // Camelot for a few keys used below
    static const int majCamelot[12] = {8, 3, 10, 5, 12, 7, 2, 9, 4, 11, 6, 1};
    static const int minCamelot[12] = {5, 12, 7, 2, 9, 4, 11, 6, 1, 8, 3, 10};
    a.camelot = major ? majCamelot[keyPc] : minCamelot[keyPc];
    a.camelotMinor = major ? 0 : 1;
    a.loudnessRms = rms;
    return a;
}

} // namespace

TEST(Planner, SameTempoAndKeyIsSimple) {
    auto a = makeAnalysis(120, 0, true, 0.3f);
    auto b = makeAnalysis(120, 0, true, 0.3f);
    auto p = bridge::planTransition(a, b, 48000, 2000000, 8);
    ASSERT_TRUE(p.valid);
    EXPECT_NEAR(p.speedA, 1.0f, 0.01f);
    EXPECT_NEAR(p.pitchSemitonesA, 0.0f, 0.01f);
    EXPECT_NEAR(p.gainB, 1.0f, 0.01f);
    // 8 bars at 120 BPM: 8*4*0.5 s = 16 s
    EXPECT_EQ(p.fadeFrames, 48000 * 16);
}

TEST(Planner, MatchesTempoToIncoming) {
    auto a = makeAnalysis(120, 0, true, 0.3f);
    auto b = makeAnalysis(126, 0, true, 0.3f);
    auto p = bridge::planTransition(a, b, 48000, 48000, 8);
    ASSERT_TRUE(p.valid);
    EXPECT_NEAR(p.speedA, 1.05f, 0.001f);
}
TEST(Planner, AdaptiveUnknownMusicGetsShortPlainBlend) {
    auto a = makeAnalysis(120, 0, true, .3f);
    auto p = bridge::planTransition(a, {}, 48000, 480000, 8, 3);
    EXPECT_LE(p.fadeFrames, 36000); EXPECT_EQ(p.reverbSend, 0);
    EXPECT_FALSE(p.bassSwap); EXPECT_EQ(p.speedA, 1);
}
TEST(Planner, AdaptiveMismatchDoesNotPretendPartialStretchMatchesBeats) {
    auto a = makeAnalysis(120, 0, true, .3f); a.beatConfidence = .9f;
    auto b = makeAnalysis(160, 0, true, .3f);
    auto p = bridge::planTransition(a, b, 48000, 480000, 8, 3);
    EXPECT_EQ(p.speedA, 1); EXPECT_LE(p.fadeFrames, 48000);
    EXPECT_EQ(p.character, bridge::TransitionCharacter::EchoOut);
}
TEST(Planner, AdaptiveRhythmicPairTradesBass) {
    auto a = makeAnalysis(120, 0, true, .3f); a.beatConfidence = .9f;
    auto b = makeAnalysis(124, 0, true, .3f);
    auto p = bridge::planTransition(a, b, 48000, 480000, 8, 3);
    EXPECT_EQ(p.character, bridge::TransitionCharacter::BassSwap);
    EXPECT_NEAR(p.speedA, 124.0f / 120, .001f);
}
TEST(Planner, AdaptiveSustainedMidrangeAvoidsLongRepetition) {
    auto a = makeAnalysis(120, 0, true, .3f); a.beatConfidence = .9f;
    auto b = makeAnalysis(124, 0, true, .3f); b.sustainedMidrange = .9f;
    auto p = bridge::planTransition(a, b, 48000, 480000, 8, 3);
    EXPECT_FALSE(p.bassSwap); EXPECT_LE(p.fadeFrames, 36000);
    EXPECT_EQ(p.reverbSend, 0);
}

TEST(Planner, DoesNotShiftPitchWithoutListeningValidation) {
    auto a = makeAnalysis(120, 0, true, 0.3f);   // C major (8B)
    auto b = makeAnalysis(120, 2, true, 0.3f);   // D major (10B), distance 2
    auto p = bridge::planTransition(a, b, 48000, 48000, 8);
    ASSERT_TRUE(p.valid);
    EXPECT_NEAR(p.pitchSemitonesA, 0.0f, 0.01f);
}

TEST(Planner, MatchesLoudness) {
    auto a = makeAnalysis(120, 0, true, 0.5f);
    auto b = makeAnalysis(120, 0, true, 0.25f);
    auto p = bridge::planTransition(a, b, 48000, 48000, 8);
    ASSERT_TRUE(p.valid);
    EXPECT_NEAR(p.gainB, 1.4f, 0.01f);
}

TEST(Planner, UnknownTempoStillAllowsSafeLevelBlend) {
    auto a = makeAnalysis(120, 0, true, 0.3f);
    auto b = makeAnalysis(0, 0, true, 0.3f);
    auto p = bridge::planTransition(a, b, 48000, 48000, 8);
    EXPECT_TRUE(p.valid);
    EXPECT_FLOAT_EQ(p.speedA, 1.0f);
}

TEST(Planner, StyleSelectsCharacter) {
    auto a = makeAnalysis(120, 0, true, 0.3f);
    auto b = makeAnalysis(120, 0, true, 0.3f);
    EXPECT_EQ(bridge::planTransition(a, b, 48000, 48000, 8, 0).character,
              bridge::TransitionCharacter::Blend);
    EXPECT_EQ(bridge::planTransition(a, b, 48000, 48000, 8, 1).character,
              bridge::TransitionCharacter::EchoOut);
    EXPECT_EQ(bridge::planTransition(a, b, 48000, 48000, 8, 2).character,
              bridge::TransitionCharacter::BassSwap);
}

TEST(Planner, SevereClashSweepsInsteadOfBlending) {
    auto a = makeAnalysis(120, 0, true, 0.3f); // C major, 8B
    auto b = makeAnalysis(120, 6, true, 0.3f); // F# major, 2B: distance 6
    auto p = bridge::planTransition(a, b, 48000, 48000, 8, 0);
    EXPECT_EQ(p.character, bridge::TransitionCharacter::Filter);
    EXPECT_GT(p.sweepDepth, 0.5f);
    EXPECT_GT(p.reverbSend, 0.3f);
}

TEST(Planner, EqBandsTradeHighsBeforeSub) {
    auto a = makeAnalysis(120, 0, true, 0.3f);
    auto b = makeAnalysis(120, 0, true, 0.3f);
    auto p = bridge::planTransition(a, b, 48000, 48000, 8, 0);
    for (int i = 0; i < 4; ++i) {
        EXPECT_LT(p.bands[i].aStart, p.bands[i].aEnd);
        EXPECT_LT(p.bands[i].bStart, p.bands[i].bEnd);
    }
    EXPECT_LT(p.bands[3].aEnd, p.bands[0].aEnd);   // highs leave before the sub
    EXPECT_GT(p.bands[0].bStart, p.bands[3].bStart); // sub arrives after the highs
}
