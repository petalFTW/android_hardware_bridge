/* SPDX-License-Identifier: Apache-2.0 */
#include "BridgeEngine.h"
#include "Loop.h"
#include "AnalysisTiming.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace bridge {
namespace {
constexpr float kPi = 3.14159265358979323846f;
float clean(float x) { return std::isfinite(x) ? std::clamp(x, -8.0f, 8.0f) : 0.0f; }
float smoothstep(float e0, float e1, float x) {
    const float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
} // namespace

// Phase-coherent 4-band split: sub + low + mid + high == x for any choice of
// crossover coefficients, because each band is a difference of low passes.
void split4(Crossover& s, float x, float k1, float k2, float k3, float out[4]) {
    s.l1a += k1 * (x - s.l1a);    s.l1b += k1 * (s.l1a - s.l1b);
    s.l2a += k2 * (x - s.l2a);    s.l2b += k2 * (s.l2a - s.l2b);
    s.l3a += k3 * (x - s.l3a);    s.l3b += k3 * (s.l3a - s.l3b);
    const float lp1 = s.l1b, lp2 = s.l2b, lp3 = s.l3b;
    out[0] = lp1;          // sub
    out[1] = lp2 - lp1;    // low
    out[2] = lp3 - lp2;    // mid
    out[3] = x - lp3;      // high
}

BridgeEngine::BridgeEngine(int rate, int channels)
    : mRate(std::clamp(rate, 8000, 192000)), mChannels(std::clamp(channels, 1, 8)),
      mRingFrames(static_cast<size_t>(mRate) * 12),
      mRing(mRingFrames * mChannels, 0), mTail(static_cast<size_t>(mRate) * 4 * mChannels, 0),
      mLast(mChannels, 0),
      mVerb(static_cast<size_t>(mRate) * 600 / 1000 * mChannels, 0),
      mPrepared((static_cast<size_t>(mRate) * 4300 / 1000 + 64) * mChannels, 0),
      mTailX(mChannels), mLiveX(mChannels), mEnvA(mChannels), mEnvB(mChannels),
      mSweepTail(mChannels), mSweepLive(mChannels) {
    const float nyq = mRate * 0.45f;
    auto coeff = [&](float hz) {
        return 1 - std::exp(-2 * kPi * std::min(hz, nyq) / mRate);
    };
    mX1Coeff = coeff(90.0f);    // sub
    mX2Coeff = coeff(250.0f);   // low
    mX3Coeff = coeff(2000.0f);  // mid
    mCarveCoeff = 1 - std::exp(-1.0f / (mRate * 0.03f)); // ~30 ms band envelopes
}

void BridgeEngine::enable() { if (!mEnabled) { reset(); mEnabled = true; } }
void BridgeEngine::disable() { mEnabled = false; reset(); }
void BridgeEngine::reset() {
    mState = State::Live;
    mPreparedFrames = 0;
    mValid = mWrite = mTailFrames = mTailPos = 0;
    mCountdown = mWait = mMixPos = 0;
    mBarFrames = 0;
    mIntroWait = 0;
    mEntryFrames = 0;
    mSweepTick = 0;
    mBandRms[0] = mBandRms[1] = mBandRms[2] = mBandRms[3] = 0;
    mVerbDelay = static_cast<size_t>(mRate) / 8;
    mSinceBoundary = mRate * 10LL;
    mAnalysis = mOutgoing = mIncoming = mLiveIncoming = MusicalAnalysis{};
    mPlan = TransitionPlan{};
    mIncomingGain = mGainStart = mLimiterGain = mTailGain = 1;
    mPeak = 0;
    mFallback = Fallback::None;
    std::fill(mLast.begin(), mLast.end(), 0);
    std::fill(mTailX.begin(), mTailX.end(), Crossover{});
    std::fill(mLiveX.begin(), mLiveX.end(), Crossover{});
    std::fill(mSweepTail.begin(), mSweepTail.end(), 0);
    std::fill(mSweepLive.begin(), mSweepLive.end(), 0);
    for (auto& e : mEnvA) e = {0, 0, 0, 0};
    for (auto& e : mEnvB) e = {0, 0, 0, 0};
    ++mEpoch;
}
void BridgeEngine::resync() { reset(); }
void BridgeEngine::abortTransition() { reset(); }
void BridgeEngine::setFadeMs(int32_t ms) { mFadeMs = std::clamp(ms, 250, 12000); }
void BridgeEngine::setStyle(int32_t style) { mStyle = std::clamp(style, 0, 3); }
void BridgeEngine::setIncomingProfile(const MusicalAnalysis& analysis) {
    // Also retain it for a new confirmed skip that interrupts this mix.
    mIncoming = analysis;
    if (mState == State::Mixing || mState == State::AwaitIncoming) {
        updateIncomingAnalysis(analysis);
    }
}
void BridgeEngine::updateIncomingAnalysis(const MusicalAnalysis& analysis) {
    if (mState != State::Mixing && mState != State::AwaitIncoming) return;
    if (analysis.loudnessRms <= 1e-5f) return;
    mLiveIncoming = analysis;
    const auto candidate = planTransition(mOutgoing, analysis, mRate,
            static_cast<int>(mFadeFrames), 1, mStyle);
    mPlan.gainB = candidate.gainB;
    // Freeze the chosen EQ character/curves once audio has started. Late
    // analysis may refine level and early tempo, never restart the envelopes.
    if (mMixPos < mFadeFrames / 4) mPlan.speedA = candidate.speedA;
}
void BridgeEngine::armTransition(int32_t ms) {
    if (!mEnabled || mState == State::Mixing || mState == State::AwaitIncoming ||
        mState == State::Preparing) return;
    mCountdown = static_cast<int64_t>(std::clamp(ms, 0, 30000)) * mRate / 1000;
    mState = State::Armed;
    // A deadline does not identify new PCM. Continue retaining/pass-through
    // until metadata or a playback-origin change confirms the boundary.
}
bool BridgeEngine::deferBoundary(uint32_t id) {
    if (!mEnabled || (id && id <= mLastTransitionId)) return false;
    if (!id && (mState == State::Mixing || mState == State::AwaitIncoming ||
                mState == State::Preparing || mSinceBoundary < mRate / 2)) return false;
    if (id) mLastTransitionId = id;
    mOutgoing = mAnalysis; mAnalysis = {};
    mLiveIncoming = {};
    ++mEpoch; ++mTransitions;
    mTailFrames = mPreparedFrames = mValid = 0;
    mSinceBoundary = 0; mState = State::Preparing;
    return true;
}
void BridgeEngine::record(const float* in, int samples) {
    for (int f = 0; f < samples / mChannels; ++f) {
        for (int c = 0; c < mChannels; ++c)
            mRing[mWrite * mChannels + c] = clean(in[f * mChannels + c]);
        mWrite = (mWrite + 1) % mRingFrames;
        mValid = std::min(mValid + 1, mRingFrames);
        ++mSinceBoundary; ++mFrames;
    }
}
void BridgeEngine::adoptPrepared(BridgeEngine& s, uint32_t epoch) {
    if (epoch != mEpoch || mState != State::Preparing) return;
    mFallback = s.mFallback;
    if (!s.mTailFrames) { finish(); return; }
    mTail.swap(s.mTail); mVerb.swap(s.mVerb); mTailX.swap(s.mTailX);
    mTailFrames = s.mTailFrames;
    const int64_t held = std::min<int64_t>(mSinceBoundary, s.mIntroWait);
    mTailPos = static_cast<size_t>(s.mTailPos + (mSinceBoundary - held)) % mTailFrames;
    mIntroWait = s.mIntroWait > held ? s.mIntroWait - held : 0;
    mFadeFrames = s.mFadeFrames; mBarFrames = s.mBarFrames;
    mJoinFrames = s.mJoinFrames; mEntryFrames = s.mEntryFrames;
    mVerbDelay = s.mVerbDelay; mVerbPos = 0;
    mPlan = s.mPlan;
    mOutgoing = advanceAnalysis(s.mOutgoing, 0, mSinceBoundary, mRate);
    alignBass();
    mWait = mMixPos = 0; mPreparedFrames = 0;
    mTailGain = mTailLevel = mLimiterGain = 1;
    mIncomingGain = mGainStart = mPlan.gainB;
    std::fill(mLiveX.begin(), mLiveX.end(), Crossover{});
    std::fill(mSweepLive.begin(), mSweepLive.end(), 0);
    std::fill(mSweepTail.begin(), mSweepTail.end(), 0);
    for (auto& e : mEnvA) e = {0, 0, 0, 0};
    for (auto& e : mEnvB) e = {0, 0, 0, 0};
    mSweepTick = 0; mState = State::AwaitIncoming;
    updateIncomingAnalysis(mIncoming);
    mIncoming = {};
    s.finish();
}
void BridgeEngine::adoptStretched(std::vector<float>& data, size_t frames, uint32_t epoch) {
    if (epoch != mEpoch || !mTailFrames || frames < static_cast<size_t>(mRate / 50)) return;
    mPrepared.swap(data);
    mPreparedFrames = std::min(frames, mPrepared.size() / mChannels);
    mPreparedPos = mTailPos * mPreparedFrames / mTailFrames;
    if (mLiveIncoming.beatConfidence >= .5f && mLiveIncoming.samplesToNextBeat > 0 &&
        mOutgoing.beatConfidence >= .5f && mOutgoing.beatPeriodSamples > 0) {
        const int64_t period = std::max<int64_t>(1,
                static_cast<int64_t>(mOutgoing.beatPeriodSamples) * mPreparedFrames / mTailFrames);
        const int64_t target = (period - mLiveIncoming.samplesToNextBeat % period) % period;
        int64_t shift = (target - static_cast<int64_t>(mPreparedPos % period) + period) % period;
        if (shift > period / 2) shift -= period;
        mPreparedPos = (static_cast<int64_t>(mPreparedPos) + shift + mPreparedFrames) % mPreparedFrames;
    }
    mPreparedMix = 0;
}
void BridgeEngine::boundary(int32_t ageMs, uint32_t transitionId) {
    if (!mEnabled) return;
    if (transitionId != 0) {
        if (transitionId <= mLastTransitionId) return;
        mLastTransitionId = transitionId;
        // A genuinely new skip can interrupt an existing mix. Its history
        // contains only raw input, never the previous mixed output.
        begin(std::clamp(ageMs, 0, 1000));
        return;
    }
    // A metadata confirmation must not restart a predicted transition.
    if (mState == State::Mixing || mState == State::AwaitIncoming ||
        mSinceBoundary < mRate / 2) return;
    begin(std::clamp(ageMs, 0, 1000));
}
void BridgeEngine::begin(int ageMs) {
    mSinceBoundary = 0;
    mPreparedFrames = 0;
    ++mTransitions;
    ++mEpoch;
    mOutgoing = mAnalysis;
    mLiveIncoming = {};
    mAnalysis = MusicalAnalysis{};
    const size_t boundaryAge = std::min(mValid, static_cast<size_t>(ageMs) * mRate / 1000);
    size_t age = boundaryAge;
    size_t available = mValid - age;
    const float tempoRatio = mOutgoing.bpm > 0 ? static_cast<float>(mIncoming.bpm) / mOutgoing.bpm : 0;
    const bool adaptiveRepeat = mStyle != static_cast<int>(Style::Adaptive) ||
            (mIncoming.tempoConfidence >= .55f && tempoRatio >= .94f && tempoRatio <= 1.06f &&
             mOutgoing.sustainedMidrange <= .7f && mIncoming.sustainedMidrange <= .7f);
    const bool rhythmic = mOutgoing.bpm >= 60 && mOutgoing.bpm <= 200 &&
                          mOutgoing.tempoConfidence >= 0.55f && mOutgoing.beatConfidence >= .5f &&
                          adaptiveRepeat;
    size_t capture;
    mBarFrames = 0;
    mIntroWait = 0;
    if (rhythmic) {
        // Quantize the overlap and the looped tail to whole bars so every seam
        // and gain change lands on a beat instead of an arbitrary sample.
        const int64_t beat = mOutgoing.beatPeriodSamples > 0 ? mOutgoing.beatPeriodSamples
                : std::max<int64_t>(1, static_cast<int64_t>(mRate) * 60 / mOutgoing.bpm);
        const int meter = mOutgoing.downbeatEveryBeats >= 2 && mOutgoing.downbeatEveryBeats <= 8
                ? mOutgoing.downbeatEveryBeats : 4;
        const int64_t bar = beat * meter;
        mBarFrames = bar;
        const int64_t maximum = static_cast<int64_t>(mFadeMs) * mRate / 1000;
        // Whole bars when they fit; the user's maximum always takes precedence.
        mFadeFrames = maximum >= bar ? (maximum / bar) * bar : maximum;
        capture = static_cast<size_t>(mStyle == static_cast<int>(Style::Stutter) ? beat : bar);
        if (capture > mTail.size() / mChannels) capture = static_cast<size_t>(beat);
        // Echo the outgoing on an eighth note so the repeat is musical.
        mVerbDelay = std::clamp<size_t>(static_cast<size_t>(beat) / 2,
                static_cast<size_t>(mRate) * 30 / 1000, static_cast<size_t>(mRate) * 600 / 1000);
    } else {
        // Avoid long repeated vocal fragments when rhythm is uncertain.
        const int length = std::min(mFadeMs, 750);
        mFadeFrames = std::max<int64_t>(1, static_cast<int64_t>(length) * mRate / 1000);
        capture = static_cast<size_t>(mRate) * 500 / 1000;
        mVerbDelay = static_cast<size_t>(mRate) / 8;
    }
    if (rhythmic && mOutgoing.samplesToNextDownbeat > 0 && mBarFrames > 0) {
        const int64_t phase = ((-static_cast<int64_t>(age) - mOutgoing.samplesToNextDownbeat)
                % mBarFrames + mBarFrames) % mBarFrames;
        if (available >= capture + static_cast<size_t>(phase)) {
            age += phase; available -= phase;
        }
        // hold off until the next downbeat so we enter on the bar, not mid-beat.
        // D counts from now, so a full bar means we're already sitting on one.
        mIntroWait = mOutgoing.samplesToNextDownbeat % mBarFrames;
    }
    mTailFrames = std::min(capture, available);
    mFallback = rhythmic ? Fallback::None : Fallback::LowConfidence;
    if (mTailFrames < static_cast<size_t>(mRate / 50)) {
        mFallback = Fallback::NoHistory;
        finish();
        mValid = 0;
        return;
    }
    // loop the bar right before the track ends. reaching further back gave us the
    // "song just rewound" complaint, so only do it when the ending really faded
    // out and the last bar has nothing left to ride on.
    auto windowEnergy = [&](size_t start) {
        double e = 0;
        for (size_t f = 0; f < mTailFrames; ++f)
            for (int c = 0; c < mChannels; ++c) {
                const float s = mRing[((start + f) % mRingFrames) * mChannels + c];
                e += static_cast<double>(s) * s;
            }
        return e;
    };
    size_t first = (mWrite + mRingFrames - age - mTailFrames) % mRingFrames;
    double energy = windowEnergy(first);
    if (rhythmic) {
        const size_t maxBack = available / std::max<size_t>(1, mTailFrames);
        double best = energy;
        size_t bestStart = first;
        for (size_t k = 1; k <= maxBack; ++k) {
            const size_t offset = mTailFrames * (k + 1);
            if (offset > available) break;
            const size_t start = (mWrite + mRingFrames - age - offset) % mRingFrames;
            const double e = windowEnergy(start);
            if (e > best) { best = e; bestStart = start; }
        }
        if (bestStart != first && energy < 0.25 * best) { first = bestStart; energy = best; }
    }
    for (size_t f = 0; f < mTailFrames; ++f)
        for (int c = 0; c < mChannels; ++c)
            mTail[f * mChannels + c] = mRing[((first + f) % mRingFrames) * mChannels + c];
    if (energy / (mTailFrames * mChannels) < 1e-8) {
        mFallback = Fallback::NoHistory;
        finish();
        mValid = 0;
        return;
    }
    // keep the loop at full level; the ending faded but the bar we picked didn't
    mTailGain = 1;
    const int bars = mBarFrames > 0 ? std::max<int64_t>(1, mFadeFrames / mBarFrames) : 1;
    mPlan = planTransition(mOutgoing, mIncoming, mRate, static_cast<int>(mFadeFrames), bars, mStyle);
    if (mStyle == static_cast<int>(Style::Adaptive)) mFadeFrames = mPlan.fadeFrames;
    // Hand the sub band over on a real downbeat when the grid is trusted, so the
    // kick exchange lands on the bar instead of wherever the midpoint happens.
    alignBass();
    mTailPos = 0; // start on the downbeat instead of halfway through the bar
    mJoinFrames = std::min(mTailFrames / 8, static_cast<size_t>(mRate / 500));
    // A longer entry ramp masks both the loop seam and the cold crossover
    // transient, which is what made the first looped moments sound like a cut.
    mEntryFrames = std::max<int64_t>(1, std::min<int64_t>(
            static_cast<int64_t>(mTailFrames / 2), static_cast<int64_t>(mRate) * 250 / 1000));
    mWait = mMixPos = 0;
    // Seed the feedback echo with the outgoing audio so the continuation is
    // audible immediately instead of after one delay period.
    const size_t verbFrames = mVerb.size() / mChannels;
    std::fill(mVerb.begin(), mVerb.end(), 0);
    {
        const size_t seed = std::min(verbFrames, available);
        for (size_t i = 0; i < seed; ++i)
            for (int c = 0; c < mChannels; ++c) {
                const size_t idx = (mWrite + mRingFrames - boundaryAge - seed + i) % mRingFrames;
                mVerb[(verbFrames - seed + i) * mChannels + c] = mRing[idx * mChannels + c];
            }
    }
    mVerbPos = 0;
    // Pre-warm the outgoing split so the first looped samples are not
    // high-passed while the crossover state converges.
    std::fill(mTailX.begin(), mTailX.end(), Crossover{});
    {
        const size_t warm = std::min(mTailFrames, static_cast<size_t>(mRate / 50));
        for (size_t f = mTailFrames - warm; f < mTailFrames; ++f)
            for (int c = 0; c < mChannels; ++c) {
                float band[4];
                split4(mTailX[c], mTail[f * mChannels + c], mX1Coeff, mX2Coeff, mX3Coeff, band);
            }
    }
    mTailLevel = 1;
    mGainStart = mIncomingGain = mPlan.gainB;
    std::fill(mLiveX.begin(), mLiveX.end(), Crossover{});
    std::fill(mSweepTail.begin(), mSweepTail.end(), 0);
    std::fill(mSweepLive.begin(), mSweepLive.end(), 0);
    mSweepCoeffTail = mSweepCoeffLive = 0;
    mSweepTick = 0;
    mBandRms[0] = mBandRms[1] = mBandRms[2] = mBandRms[3] = 0;
    for (auto& e : mEnvA) e = {0, 0, 0, 0};
    for (auto& e : mEnvB) e = {0, 0, 0, 0};
    mState = State::AwaitIncoming;
    // Only new raw input can populate the next song's history.
    mValid = 0;
    mIncoming = MusicalAnalysis{};
}
void BridgeEngine::alignBass() {
    if (!mPlan.bassSwap || mBarFrames <= 0 || mOutgoing.samplesToNextDownbeat <= 0 ||
        mOutgoing.beatPeriodSamples <= 0) return;
    const int64_t s2d = std::clamp<int64_t>(mOutgoing.samplesToNextDownbeat, 0, mFadeFrames);
    const int64_t k = static_cast<int64_t>(std::llround(
            static_cast<double>(mFadeFrames / 2 - s2d) / static_cast<double>(mBarFrames)));
    const int64_t center = std::clamp<int64_t>(s2d + k * mBarFrames, 0, mFadeFrames);
    // A handover at the very start or end cannot be moved onto an interior
    // downbeat; leave the planner's default sub window in place.
    if (center <= 0 || center >= mFadeFrames) return;
    const float cx = static_cast<float>(center) / static_cast<float>(mFadeFrames);
    const float half = std::clamp(static_cast<float>(mOutgoing.beatPeriodSamples) * 0.5f /
                                  static_cast<float>(mFadeFrames), 0.04f, 0.20f);
    mPlan.bands[0].aStart = std::clamp(cx - half, 0.0f, 1.0f);
    mPlan.bands[0].aEnd = std::clamp(cx + half, 0.0f, 1.0f);
    mPlan.bands[0].bStart = mPlan.bands[0].aStart;
    mPlan.bands[0].bEnd = mPlan.bands[0].aEnd;
}
void BridgeEngine::applyStretchedTail(const float* data, size_t frames, uint32_t epoch) {
    if (epoch != mEpoch || !mTailFrames || frames < static_cast<size_t>(mRate / 50)) return;
    mPreparedFrames = std::min(frames, mPrepared.size() / mChannels);
    std::memcpy(mPrepared.data(), data, mPreparedFrames * mChannels * sizeof(float));
    mPreparedPos = mTailPos * mPreparedFrames / mTailFrames;
    mPreparedMix = 0;
}
float BridgeEngine::tailSample(int c) const {
    float value = loopSample(mTail.data(), mTailFrames, mChannels, mTailPos, c, mJoinFrames);
    if (mPreparedFrames) {
        float prepared = loopSample(mPrepared.data(), mPreparedFrames, mChannels,
                mPreparedPos, c, static_cast<size_t>(mRate / 500));
        // Ramp into the tempo-matched tail gradually instead of stepping speed.
        const float ramp = std::min(static_cast<float>(mRate) * 1.5f,
            std::max(static_cast<float>(mRate) / 50, static_cast<float>(mFadeFrames) * 0.5f));
        const float blend = smoothstep(0.0f, 1.0f,
            std::min(1.0f, static_cast<float>(mPreparedMix) / ramp));
        value = value * (1-blend) + prepared * blend;
    }
    return value;
}
void BridgeEngine::finish() {
    mState = State::Live;
    mTailFrames = mPreparedFrames = 0;
    mIncomingGain = mGainStart = 1;
    mIncoming = MusicalAnalysis{};
}
int BridgeEngine::process(float* in, float* out, int samples) {
    if (!in || !out || samples <= 0) return 0;
    if (!mEnabled) {
        if (in != out) std::memcpy(out, in, samples * sizeof(float));
        return samples;
    }
    const int frames = samples / mChannels;
    const float release = 1 - std::exp(-1.0f / (mRate * 0.05f));
    const int64_t waitMax = mRate * 2LL;
    const int64_t join = std::max<int64_t>(1, mEntryFrames); // boundary crossfade
    for (int f = 0; f < frames; ++f) {
        if (mState == State::Preparing && mSinceBoundary > mRate / 4) {
            mFallback = Fallback::PreparationExpired; finish();
        }
        if (mState == State::Armed && mCountdown > 0) --mCountdown;
        float inputPeak = 0;
        for (int c = 0; c < mChannels; ++c)
            inputPeak = std::max(inputPeak, std::fabs(clean(in[f * mChannels + c])));
        if (mState == State::AwaitIncoming && mWait >= mIntroWait && inputPeak > 0.0001f) {
            mState = State::Mixing;
            mMixPos = 0;
            // fresh entry ramp after holding dry for the bar line
            if (mIntroWait > 0) mWait = 0;
            // Match observed incoming level when no cached level is available.
            // Full-window analysis arrives asynchronously; no single-sample gain estimate.
        }
        const bool mixing = mState == State::Mixing;
        const bool waiting = mState == State::AwaitIncoming;
        // stay dry until the next downbeat; don't rewind into the bar we just heard
        const bool introHold = waiting && mWait < mIntroWait;
        const bool bridge = mixing || (waiting && !introHold);
        const float x = mixing ? std::min(1.0f, static_cast<float>(mMixPos) / mFadeFrames) : 0;
        const float dryReturn = mixing ? smoothstep(
                static_cast<float>(mFadeFrames - std::min<int64_t>(mRate / 10, mFadeFrames / 3)),
                static_cast<float>(mFadeFrames - 1), static_cast<float>(mMixPos)) : 0;
        // A late metadata event must not suddenly suppress the already audible intro.
        // Smooth from the preceding output at every bridge entry.
        const int64_t elapsed = mWait + mMixPos;
        const float entry = std::min(1.0f, static_cast<float>(elapsed) / join);
        const float gainTarget = 1 + (mPlan.gainB - 1) * (1 - x) * (1 - x);
        mIncomingGain += release * (gainTarget - mIncomingGain);
        // Per-band EQ envelopes (sub, low, mid, high). While waiting only the
        // outgoing tail plays; once mixing each band trades on its own schedule.
        float baseA[4] = {0, 0, 0, 0}, baseB[4] = {0, 0, 0, 0};
        if (bridge) {
            for (int band = 0; band < 4; ++band) {
                baseA[band] = mTailLevel * bandCurveA(mPlan.bands[band], x);
                baseB[band] = mIncomingGain * bandCurveB(mPlan.bands[band], x);
            }
        }
        // Optional dual low-pass sweep: the outgoing closes while the incoming
        // opens, which masks a key clash more gracefully than hard band cuts.
        const bool sweeping = mixing && mPlan.sweepDepth > 0.01f;
        if (sweeping && (mSweepTick++ & 63u) == 0u) {
            const float nyq = mRate * 0.45f;
            const float lo = std::min(250.0f, nyq * 0.5f);
            const float hi = std::min(18000.0f, nyq);
            const float d = std::clamp(x * mPlan.sweepDepth, 0.0f, 1.0f);
            const float fcTail = hi * std::pow(lo / hi, d);
            const float fcLive = lo * std::pow(hi / lo, d);
            mSweepCoeffTail = 1 - std::exp(-2 * kPi * fcTail / mRate);
            mSweepCoeffLive = 1 - std::exp(-2 * kPi * fcLive / mRate);
        }
        float peak = 0;
        for (int c = 0; c < mChannels; ++c) {
            const size_t i = static_cast<size_t>(f) * mChannels + c;
            const float live = clean(in[i]);
            float tail = bridge ? tailSample(c) * mTailGain : 0;
            if (bridge) {
                // DJ-style continuation: a feedback delay on the outgoing tail
                // rather than a bare hard loop. Seeded from the retained audio at
                // the boundary so it carries the real ending forward, then decays.
                const size_t verbFrames = mVerb.size() / mChannels;
                const size_t tap = (mVerbPos + verbFrames - mVerbDelay) % verbFrames;
                const float echo = mVerb[tap * mChannels + c];
                mVerb[mVerbPos * mChannels + c] = tail + echo * 0.45f;
                const float wet = mStyle == static_cast<int>(Style::Reverb)
                        ? 0.35f : mPlan.reverbSend;
                tail = tail * (1 - wet) + echo * wet;
            }
            float y = live;
            if (bridge) {
                float tailF = tail, liveF = live;
                if (sweeping) {
                    mSweepTail[c] += mSweepCoeffTail * (tail - mSweepTail[c]);
                    tailF = mSweepTail[c];
                    mSweepLive[c] += mSweepCoeffLive * (live - mSweepLive[c]);
                    liveF = mSweepLive[c];
                }
                float tb[4], lb[4];
                split4(mTailX[c], tailF, mX1Coeff, mX2Coeff, mX3Coeff, tb);
                split4(mLiveX[c], liveF, mX1Coeff, mX2Coeff, mX3Coeff, lb);
                float gA[4], gB[4];
                for (int band = 0; band < 4; ++band) {
                    gA[band] = baseA[band];
                    gB[band] = baseB[band];
                    mEnvA[c][band] += mCarveCoeff * (std::fabs(tb[band]) - mEnvA[c][band]);
                    mEnvB[c][band] += mCarveCoeff * (std::fabs(lb[band]) - mEnvB[c][band]);
                    const float eA = mEnvA[c][band], eB = mEnvB[c][band];
                    // Mild carve, only when both bands are genuinely present and
                    // one clearly dominates, so smooth pairs stay full.
                    const float presence = std::clamp(std::min(eA * gA[band], eB * gB[band]) /
                            0.03f, 0.0f, 1.0f);
                    const float dom = (eA + eB > 1e-5f) ? (eB - eA) / (eA + eB) : 0.0f;
                    const float carveB = std::clamp((dom - 0.2f) / 0.5f, 0.0f, 1.0f) * presence;
                    const float carveA = std::clamp((-dom - 0.2f) / 0.5f, 0.0f, 1.0f) * presence;
                    gA[band] *= 1.0f - 0.3f * carveA;
                    gB[band] *= 1.0f - 0.3f * carveB;
                }
                y = 0;
                for (int band = 0; band < 4; ++band) {
                    const float part = tb[band] * gA[band] + lb[band] * gB[band];
                    y += part;
                    // Per-band output level for diagnostics (analysis-side only).
                    if (c == 0) mBandRms[band] += mCarveCoeff * (std::fabs(part) - mBandRms[band]);
                }
            }
            if (bridge && entry < 1) y = mLast[c] * (1 - entry) + y * entry;
            // Record input before writing output (including in-place processing).
            mRing[mWrite * mChannels + c] = live;
            out[i] = clean(y);
            peak = std::max(peak, std::fabs(out[i]));
        }
        mPeak = std::max(mPeak, peak);
        // Headroom limiting is only for summed overlap. Live audio must be
        // bit-exact, otherwise the limiter gain rides on loud material forever.
        if (bridge) {
            const float required = peak > 0.98f ? 0.98f / peak : 1;
            if (required < mLimiterGain) mLimiterGain = required;
            else mLimiterGain += release * (required - mLimiterGain);
        } else {
            mLimiterGain = 1;
        }
        for (int c = 0; c < mChannels; ++c) {
            const size_t i = static_cast<size_t>(f) * mChannels + c;
            // Live unity is bit-exact when no limiter attenuation is needed.
            out[i] *= mLimiterGain;
            if (dryReturn > 0) out[i] = out[i] * (1 - dryReturn) +
                    mRing[mWrite * mChannels + c] * dryReturn;
            mLast[c] = out[i];
        }
        mWrite = (mWrite + 1) % mRingFrames;
        mValid = std::min(mValid + 1, mRingFrames);
        if (bridge && ++mTailPos >= mTailFrames) mTailPos = 0;
        if (bridge && mPreparedFrames) {
            ++mPreparedMix;
            if (++mPreparedPos >= mPreparedFrames)
                mPreparedPos = 0;
        }
        if (bridge) mVerbPos = (mVerbPos + 1) % (mVerb.size() / mChannels);
        if (waiting) {
            ++mWait;
            if (mWait >= mIntroWait) {
                const int64_t held = mWait - mIntroWait;
                mTailLevel = std::max(0.0f, 1 - static_cast<float>(held) / waitMax);
                if (held >= waitMax) { mFallback = Fallback::WaitExpired; finish(); }
            }
        } else if (mixing && ++mMixPos >= mFadeFrames) finish();
        ++mSinceBoundary;
        ++mFrames;
    }
    // Never leave a non-frame-aligned suffix uninitialized.
    for (int i = frames * mChannels; i < samples; ++i) out[i] = clean(in[i]);
    return samples;
}
void BridgeEngine::getAnalysis(int32_t* out, int n) const {
    const int32_t values[] = {mAnalysis.bpm, static_cast<int32_t>(mAnalysis.loudnessRms * 1e6f),
        mStyle, mAnalysis.samplesToNextBeat, static_cast<int32_t>(mAnalysis.tempoConfidence * 1000),
        mAnalysis.keyPitchClass, static_cast<int32_t>(mAnalysis.keyConfidence * 1000),
        mAnalysis.camelot, mAnalysis.camelotMinor, mAnalysis.samplesToNextDownbeat,
        mAnalysis.beatPeriodSamples, static_cast<int32_t>(mAnalysis.beatConfidence * 1000),
        mAnalysis.downbeatEveryBeats, static_cast<int32_t>(mAnalysis.sustainedMidrange * 1000)};
    std::copy_n(values, std::min(n, 14), out);
}
void BridgeEngine::getDiagnostics(int32_t* out, int n) const {
    const int32_t values[] = {3, stateId(), static_cast<int32_t>(mTransitions),
        static_cast<int32_t>(mValid * 1000 / mRate), static_cast<int32_t>(mFallback),
        static_cast<int32_t>(mFrames & 0x7fffffff), static_cast<int32_t>(mEpoch),
        0, 0, 0, 0, static_cast<int32_t>(mPeak * 10000),
        static_cast<int32_t>(mBandRms[0] * 10000), static_cast<int32_t>(mBandRms[1] * 10000),
        static_cast<int32_t>(mBandRms[2] * 10000), static_cast<int32_t>(mBandRms[3] * 10000)};
    std::copy_n(values, std::min(n, 16), out);
}
} // namespace bridge
