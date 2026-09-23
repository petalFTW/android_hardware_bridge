/*
 * Planner — turns two musical analyses into a transition plan.
 * SPDX-License-Identifier: Apache-2.0
 *
 * Pure function, no audio. The engine executes the plan. This is where the
 * musical decisions live: tempo match, key harmony, loudness match, bass swap.
 */
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "Analyzer.h"

namespace bridge {

// Named EQ characters. The engine realises the band windows; the planner
// chooses the character from the user's style and the track relationship.
enum class TransitionCharacter : int32_t {
    Blend = 0,    // slow three/four-band crossfade
    BassSwap = 1, // tight sub handover, otherwise a blend
    Filter = 2,   // low-pass sweep instead of band cuts
    EchoOut = 3,  // outgoing rings out through the delay while it fades
};

// Per-band EQ windows as fractions of the blend (0 = boundary, 1 = end).
// `a` fades the outgoing band out, `b` fades the incoming band in; the two
// windows are independent, so bands can overlap or trade early/late.
struct BandCurve {
    float aStart = 0.0f, aEnd = 1.0f;
    float bStart = 0.0f, bEnd = 1.0f;
};

// Equal-power band envelopes. Guarded so a zero-width window is a step.
inline float bandCurveA(const BandCurve& c, float x) {
    if (c.aEnd <= c.aStart) return x < c.aStart ? 1.0f : 0.0f;
    const float t = std::clamp((x - c.aStart) / (c.aEnd - c.aStart), 0.0f, 1.0f);
    return std::cos(t * 1.5707963267948966f);
}
inline float bandCurveB(const BandCurve& c, float x) {
    if (c.bEnd <= c.bStart) return x < c.bStart ? 0.0f : 1.0f;
    const float t = std::clamp((x - c.bStart) / (c.bEnd - c.bStart), 0.0f, 1.0f);
    return std::sin(t * 1.5707963267948966f);
}

struct TransitionPlan {
    bool valid = false;
    int fadeFrames = 0;         // overlap length in output frames
    float speedA = 1.0f;        // Sonic speed for the outgoing tail (tB/tA)
    float pitchSemitonesA = 0.0f;
    float gainA = 1.0f;
    float gainB = 1.0f;         // loudness match applied to the incoming track
    bool bassSwap = true;
    float reverbSend = 0.0f;    // fallback masking when keys clash hard
    TransitionCharacter character = TransitionCharacter::Blend;
    BandCurve bands[4];         // sub, low, mid, high
    float sweepDepth = 0.0f;    // 0..1 low-pass sweep on both tracks
};

// Camelot wheel distance (0 = same, 1 = adjacent/relative, 2 = two steps...).
int camelotDistance(int camelotA, int minorA, int camelotB, int minorB);

// fadeBars = number of 4/4 bars the overlap should last (e.g. 8 or 16).
// style: 0 Clean, 1 Reverb, 2 Stutter (the user-facing transition style).
TransitionPlan planTransition(const MusicalAnalysis& a, const MusicalAnalysis& b,
                              int sampleRate, int maxFadeFrames, int fadeBars,
                              int style = 0);

} // namespace bridge
