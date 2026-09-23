/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <array>
#include <cstdint>
#include <vector>
#include "Analyzer.h"
#include "Planner.h"

namespace bridge {
// Keep Live's wire value compatible with the original controller.
enum class State { Armed = 1, Mixing = 2, Live = 4, AwaitIncoming = 11, Preparing = 12 };

// Three cascaded two-pole low passes, used as a phase-coherent 4-band split.
struct Crossover {
    float l1a = 0, l1b = 0;
    float l2a = 0, l2b = 0;
    float l3a = 0, l3b = 0;
};

// Band order: sub, low, mid, high. Sum of the four outputs equals `x` for any
// coefficient choice, so per-band gains can never comb-filter the mix.
void split4(Crossover& s, float x, float k1, float k2, float k3, float out[4]);
enum class Style : int32_t { Clean = 0, Reverb = 1, Stutter = 2, Adaptive = 3 };
enum class Fallback { None = 0, NoHistory = 1, LowConfidence = 2, WaitExpired = 3,
                      PreparationExpired = 4 };

// One live PCM input plus a bounded, retained outgoing tail. No playback delay,
// allocation, analysis, time-stretcher or blocking operation in process().
// The caller serializes controls with process, and supplies off-thread analysis.
class BridgeEngine {
 public:
    BridgeEngine(int sampleRate, int channelCount);
    void enable();
    void disable();
    void reset();
    void resync();
    void abortTransition();
    void setFadeMs(int32_t ms);
    void setStyle(int32_t style);
    void armTransition(int32_t countdownMs);
    // ageMs locates the boundary in history when metadata arrives late.
    // Nonzero IDs are monotonic within an owner and survive cancellation.
    void boundary(int32_t ageMs = 0, uint32_t transitionId = 0);
    // Production preparation happens on a worker; installation only swaps
    // preallocated buffers. boundary() remains an offline convenience API.
    bool deferBoundary(uint32_t transitionId);
    void adoptPrepared(BridgeEngine& source, uint32_t epoch);
    void adoptStretched(std::vector<float>& data, size_t frames, uint32_t epoch);
    void record(const float* in, int samples);
    const MusicalAnalysis& outgoing() const { return mOutgoing; }
    const MusicalAnalysis& incoming() const { return mIncoming; }
    void setAnalysis(const MusicalAnalysis& analysis) { mAnalysis = analysis; }
    void setIncomingProfile(const MusicalAnalysis& analysis);
    void updateIncomingAnalysis(const MusicalAnalysis& analysis);
    int process(float* in, float* out, int samples);
    void getAnalysis(int32_t* out, int n) const;
    void getDiagnostics(int32_t* out, int n) const;
    int sampleRate() const { return mRate; }
    int channelCount() const { return mChannels; }
    int32_t fadeMs() const { return mFadeMs; }
    int32_t styleId() const { return mStyle; }
    int32_t latencyMs() const { return 0; }
    int stateId() const { return static_cast<int>(mState); }
    bool enabled() const { return mEnabled; }
    uint32_t epoch() const { return mEpoch; }
    const float* tail() const { return mTail.data(); }
    size_t tailFrames() const { return mTailFrames; }
    void applyStretchedTail(const float* data, size_t frames, uint32_t epoch);
    const TransitionPlan& plan() const { return mPlan; }
 private:
    void begin(int ageMs);
    float tailSample(int channel) const;
    void finish();
    void alignBass();
    int mRate, mChannels;
    bool mEnabled = false;
    State mState = State::Live;
    Fallback mFallback = Fallback::None;
    int mFadeMs = 2000, mStyle = 0;
    uint32_t mEpoch = 1, mTransitions = 0;
    uint32_t mLastTransitionId = 0;
    int64_t mFrames = 0, mCountdown = 0, mWait = 0, mMixPos = 0, mFadeFrames = 0;
    int64_t mSinceBoundary = 0;
    int64_t mBarFrames = 0;    // outgoing bar length, 0 when the tempo is unknown
    int64_t mIntroWait = 0;    // dry frames to hold until the bridge lands on a downbeat
    int64_t mEntryFrames = 0;  // boundary crossfade length
    size_t mRingFrames, mWrite = 0, mValid = 0, mTailFrames = 0, mTailPos = 0;
    size_t mJoinFrames = 0;
    std::vector<float> mRing, mTail, mLast, mVerb, mPrepared;
    std::vector<Crossover> mTailX, mLiveX; // per-channel band-filter state
    std::vector<std::array<float, 4>> mEnvA, mEnvB; // per-band duck envelopes
    float mX1Coeff = 0, mX2Coeff = 0, mX3Coeff = 0; // sub/low/mid crossovers
    float mCarveCoeff = 0;
    // Optional low-pass sweep applied to both tracks before the band split.
    std::vector<float> mSweepTail, mSweepLive; // per-channel one-pole state
    float mSweepCoeffTail = 0, mSweepCoeffLive = 0;
    uint32_t mSweepTick = 0;
    float mBandRms[4] = {0, 0, 0, 0}; // output band levels, diagnostics only
    size_t mPreparedFrames = 0, mPreparedPos = 0, mPreparedMix = 0;
    size_t mVerbPos = 0, mVerbDelay = 0; // feedback-delay tap for the echo-out
    MusicalAnalysis mAnalysis, mOutgoing, mIncoming, mLiveIncoming;
    TransitionPlan mPlan;
    float mTailLevel = 1, mTailGain = 1, mIncomingGain = 1, mGainStart = 1;
    float mLimiterGain = 1;
    float mPeak = 0;
};
} // namespace bridge
