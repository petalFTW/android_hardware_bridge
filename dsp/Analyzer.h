/*
 * Analyzer — lightweight music information retrieval for the bridge engine.
 * SPDX-License-Identifier: Apache-2.0
 *
 * Spectral-flux onset detection + comb-filter tempo + beat phase/PLL + chroma
 * key estimation + loudness. Self-contained (own radix-2 FFT, no external MIR
 * deps) and host-testable.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace bridge {

struct MusicalAnalysis {
    int bpm = 0;                  // 0 until confident
    int beatPeriodSamples = 0;    // output-rate samples per beat
    int samplesToNextBeat = 0;    // from "now" to the next predicted beat
    int downbeatEveryBeats = 0;   // 0 until meter is observed
    int samplesToNextDownbeat = 0;
    int keyPitchClass = -1;       // 0..11 = C..B, -1 unknown
    int keyMajor = 1;             // 1 major, 0 minor
    int camelot = 0;              // 1..12, 0 unknown
    int camelotMinor = 0;         // 1 if B-side (minor) Camelot
    float loudnessRms = 0.0f;
    float tempoConfidence = 0.0f;
    float beatConfidence = 0.0f;  // distinct from a tempo-only estimate
    float sustainedMidrange = -1; // conservative repetition-risk feature, not vocal identification
    float keyConfidence = 0.0f;
};

class Analyzer {
  public:
    Analyzer(int sampleRate, int channels);

    void reset();
    // Feed interleaved audio (any block size).
    void process(const float* interleaved, int samples);

    const MusicalAnalysis& analysis() const { return mResult; }

    // normalized chroma (diagnostics/tests)
    void chroma(float out[12]) const;

  private:
    void processFrame();
    void updateTempo();
    void updateKey();
    int fftSize() const { return kFft; }

    static constexpr int kFft = 4096;
    static constexpr int kHop = 512;
    static constexpr int kOnsetSize = 2048; // ~21 s at the hop rate

    int mSampleRate;
    int mChannels;

    std::vector<float> mFrame; // mono accumulation buffer
    size_t mFrameFill = 0;

    // FFT scratch / precomputed twiddles
    std::vector<float> mRe, mIm, mWindow;
    std::vector<float> mMag, mPrevMag;

    // onset envelope (hop rate)
    std::vector<float> mOnset;
    std::vector<float> mEnvScratch; // reused, avoids allocation in the audio path
    size_t mOnsetPos = 0;
    size_t mOnsetCount = 0;
    uint32_t mTempoTick = 0;

    // chroma accumulator
    float mChroma[12] = {0};
    int mChromaFrames = 0;

    // PLL beat tracking
    int64_t mSamplesToBeat = 0;
    int64_t mBeatsSinceDownbeat = 0;

    MusicalAnalysis mResult;
};

} // namespace bridge
