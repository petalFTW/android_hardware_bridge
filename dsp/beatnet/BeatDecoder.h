/*
 * BeatDecoder — causal beat/downbeat grid from BeatNet activations.
 * SPDX-License-Identifier: Apache-2.0
 *
 * Consumes one (beat, downbeat) softmax pair per 20 ms frame and maintains a
 * running beat grid: tempo from median inter-beat interval, beat phase, and
 * meter (beats per bar) from downbeat spacing. Everything is expressed in the
 * engine's sample rate so the transition planner can align to bars.
 * Activations are delayed by the front-end lookahead, which is compensated so
 * the phase fields are relative to the audio the engine is processing now.
 */
#pragma once

#include <cstdint>
#include <deque>

namespace bridge {

class BeatDecoder {
  public:
    static constexpr float kFrameSeconds = 0.02f; // BeatNet 50 fps
    // 705 samples of window lookahead at 22050 Hz, in frames.
    static constexpr float kLookaheadFrames = 705.0f / 441.0f;

    void reset();
    // One activation frame; engineRate converts seconds to engine samples.
    void push(float beat, float down, int engineRate);

    bool confident() const { return mBpm > 0 && mConfidence >= 0.5f; }
    int bpm() const { return mBpm; }
    int beatPeriodSamples() const { return mPeriodSamples; }
    int samplesToNextBeat() const { return mNextBeatSamples; }
    int samplesToNextDownbeat() const { return mNextDownSamples; }
    int beatsPerBar() const { return mBeatsPerBar; }
    float confidence() const { return mConfidence; }
    int beatCount() const { return mBeatCount; }

  private:
    void publish(float nowSec, int engineRate);
    float medianInterval() const;

    std::deque<int> mIntervals;   // inter-beat intervals in frames
    std::deque<int> mMeters;      // beats per bar observations
    int mLastBeatFrame = -1;
    int mLastDownFrame = -1;
    int mBeatsSinceDown = 0;
    int mBeatCount = 0;
    int mFrame = -1;
    bool mArmed = true;
    float mLastBeatStrength = 0.0f;

    int mBpm = 0;
    int mPeriodSamples = 0;
    int mNextBeatSamples = 0;
    int mNextDownSamples = 0;
    int mBeatsPerBar = 4;
    float mConfidence = 0.0f;
};

} // namespace bridge
