/* SPDX-License-Identifier: Apache-2.0 */
#include "BeatDecoder.h"

#include <algorithm>
#include <cmath>

namespace bridge {
namespace {
constexpr int kMinInterval = 12;  // 240 ms -> 250 bpm ceiling
constexpr int kMaxInterval = 100; // 2 s -> 30 bpm floor
constexpr float kOn = 0.5f;       // arm -> trigger threshold
constexpr float kOff = 0.25f;     // re-arm threshold
constexpr float kDownOn = 0.5f;   // downbeat threshold
constexpr size_t kIntervalHistory = 12;
constexpr size_t kMeterHistory = 8;
} // namespace

void BeatDecoder::reset() {
    mIntervals.clear();
    mMeters.clear();
    mLastBeatFrame = -1;
    mLastDownFrame = -1;
    mBeatsSinceDown = 0;
    mBeatCount = 0;
    mFrame = -1;
    mArmed = true;
    mLastBeatStrength = 0.0f;
    mBpm = 0;
    mPeriodSamples = 0;
    mNextBeatSamples = 0;
    mNextDownSamples = 0;
    mBeatsPerBar = 4;
    mConfidence = 0.0f;
}

float BeatDecoder::medianInterval() const {
    if (mIntervals.empty()) return 0.0f;
    std::deque<int> v = mIntervals;
    std::nth_element(v.begin(), v.begin() + static_cast<long>(v.size()) / 2, v.end());
    return static_cast<float>(v[v.size() / 2]);
}

void BeatDecoder::push(float beat, float down, int engineRate) {
    ++mFrame;
    // A downbeat activation is also a beat activation (joint model).
    const float presence = std::clamp(beat + down, 0.0f, 1.0f);

    if (mArmed) {
        if (presence > kOn && (mLastBeatFrame < 0 || mFrame - mLastBeatFrame >= kMinInterval)) {
            // Accepted beat.
            if (mLastBeatFrame >= 0) {
                const int interval = mFrame - mLastBeatFrame;
                if (interval >= kMinInterval && interval <= kMaxInterval) {
                    mIntervals.push_back(interval);
                    if (mIntervals.size() > kIntervalHistory) mIntervals.pop_front();
                }
            }
            ++mBeatsSinceDown;
            ++mBeatCount;
            mLastBeatFrame = mFrame;
            mLastBeatStrength = presence;
            mArmed = false;
        }
    } else if (presence < kOff) {
        mArmed = true;
    }
    if (!mArmed && mFrame - mLastBeatFrame < kMinInterval) {
        // The threshold crossing is the onset, not the peak strength. A ramp
        // through 0.51 must not permanently score a later 0.95 peak as weak.
        mLastBeatStrength = std::max(mLastBeatStrength, presence);
        if (down > kDownOn && mLastDownFrame != mLastBeatFrame) {
            if (mLastDownFrame >= 0 && mBeatsSinceDown >= 2 && mBeatsSinceDown <= 8) {
                mMeters.push_back(mBeatsSinceDown);
                if (mMeters.size() > kMeterHistory) mMeters.pop_front();
            }
            mLastDownFrame = mLastBeatFrame;
            mBeatsSinceDown = 0;
        }
    }

    // Now in the 22050 timeline: this frame covers up to +lookahead of audio.
    const float nowSec = (mFrame + kLookaheadFrames) * kFrameSeconds;
    publish(nowSec, engineRate);
}

void BeatDecoder::publish(float nowSec, int engineRate) {
    mBpm = 0;
    mConfidence = 0.0f;
    mNextBeatSamples = 0;
    mNextDownSamples = 0;
    mPeriodSamples = 0;
    if (mLastBeatFrame < 0 || mIntervals.size() < 6) return;

    const float interval = medianInterval();
    if (interval <= 0.0f) return;
    const float beatSec = interval * kFrameSeconds;
    const float nowBeat = static_cast<float>(mLastBeatFrame);
    // Stale grid: no beat for three periods means tempo is no longer trusted.
    if ((nowSec / kFrameSeconds) - nowBeat > 3.0f * interval) {
        mBeatsPerBar = mMeters.empty() ? 4 : mBeatsPerBar;
        return;
    }

    // Interval consistency drives confidence.
    double dev = 0.0;
    for (int v : mIntervals) dev += std::abs(v - interval);
    dev /= mIntervals.size() * interval;
    const float consistency = std::clamp(1.0f - static_cast<float>(dev) / 0.15f, 0.0f, 1.0f);
    const float strength = std::clamp((mLastBeatStrength - kOn) / (0.9f - kOn), 0.0f, 1.0f);
    mConfidence = std::clamp(0.35f + 0.65f * consistency * strength, 0.0f, 0.95f);

    float bpm = 60.0f / beatSec;
    if (bpm < 60.0f || bpm > 200.0f) return; // engine treats this range as rhythmic
    mBpm = static_cast<int>(std::lround(bpm));
    mPeriodSamples = static_cast<int>(std::lround(beatSec * engineRate));

    // Predict the grid forward from the last observed beat.
    float nextBeat = nowBeat + interval;
    while (nextBeat * kFrameSeconds <= nowSec) nextBeat += interval;
    mNextBeatSamples = static_cast<int>(std::lround((nextBeat * kFrameSeconds - nowSec) * engineRate));

    if (!mMeters.empty()) {
        std::deque<int> v = mMeters;
        std::nth_element(v.begin(), v.begin() + static_cast<long>(v.size()) / 2, v.end());
        mBeatsPerBar = v[v.size() / 2];
        if (mLastDownFrame >= 0) {
            float nextDown = static_cast<float>(mLastDownFrame) + mBeatsPerBar * interval;
            while (nextDown * kFrameSeconds <= nowSec) nextDown += mBeatsPerBar * interval;
            mNextDownSamples =
                static_cast<int>(std::lround((nextDown * kFrameSeconds - nowSec) * engineRate));
        }
    }
}

} // namespace bridge
