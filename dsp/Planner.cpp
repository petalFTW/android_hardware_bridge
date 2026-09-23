/*
 * Planner implementation.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "Planner.h"

#include <algorithm>
#include <cmath>

namespace bridge {

namespace {
// shortest signed distance between two Camelot positions (1..12 each side)
int camelotSteps(int a, int b) {
    if (a <= 0 || b <= 0) return 99;
    int d = std::abs(a - b);
    if (d > 6) d = 12 - d;
    return d;
}
} // namespace

int camelotDistance(int camelotA, int minorA, int camelotB, int minorB) {
    if (camelotA <= 0 || camelotB <= 0) return 99;
    if (camelotA == camelotB && minorA == minorB) return 0;
    // same number, opposite side = relative major/minor: very compatible
    if (camelotA == camelotB) return 1;
    int d = camelotSteps(camelotA, camelotB);
    if (minorA == minorB) return d;      // same ring
    return d + 1;                        // cross ring is a step less smooth
}

namespace {
void setCurve(BandCurve& c, float aS, float aE, float bS, float bE) {
    c.aStart = aS; c.aEnd = aE; c.bStart = bS; c.bEnd = bE;
}
// Band order is sub, low, mid, high. Highs trade first, then mids, while the
// sub is handed over last so the kick never doubles up or drops out.
void blendCurves(BandCurve bands[4]) {
    // The incoming opens from the start (quietly), while the outgoing bands are
    // released in order: highs, then lows/mids, and the sub last.
    setCurve(bands[0], 0.42f, 0.58f, 0.44f, 0.60f); // sub hands over late
    setCurve(bands[1], 0.30f, 0.70f, 0.10f, 0.78f); // low
    setCurve(bands[2], 0.18f, 0.80f, 0.00f, 0.85f); // mid
    setCurve(bands[3], 0.04f, 0.50f, 0.00f, 0.45f); // high trades first
}
} // namespace

TransitionPlan planTransition(const MusicalAnalysis& a, const MusicalAnalysis& b,
                              int sampleRate, int maxFadeFrames, int fadeBars,
                              int style) {
    TransitionPlan p;
    if (sampleRate <= 0 || maxFadeFrames <= 0) return p;
    const bool tempoKnown = a.bpm >= 60 && b.bpm >= 60 &&
            a.tempoConfidence >= 0.55f && b.tempoConfidence >= 0.55f;
    if (fadeBars < 1) fadeBars = 8;

    const double beatB = 60.0 / (tempoKnown ? b.bpm : (a.bpm >= 60 ? a.bpm : 120));
    const int meter = b.downbeatEveryBeats >= 2 && b.downbeatEveryBeats <= 8
            ? b.downbeatEveryBeats : (a.downbeatEveryBeats >= 2 && a.downbeatEveryBeats <= 8
                    ? a.downbeatEveryBeats : 4);
    int fade = static_cast<int>(std::lround(fadeBars * meter * beatB * sampleRate));
    fade = std::clamp(fade, 1, maxFadeFrames);
    p.fadeFrames = fade;

    // tempo match: play the outgoing tail at the incoming tempo
    const float ratio = tempoKnown ? static_cast<float>(b.bpm) / a.bpm : 1;
    const bool compatibleTempo = tempoKnown && ratio >= .94f && ratio <= 1.06f;
    p.speedA = compatibleTempo ? ratio : 1.0f;

    // key harmony: if both keys known and they clash, nudge the outgoing pitch
    // by the smallest semitone offset that lands on the incoming tonic.
    int keyDist = -1;
    if (a.keyPitchClass >= 0 && b.keyPitchClass >= 0 &&
        a.keyConfidence >= 0.55f && b.keyConfidence >= 0.55f) {
        int diff = (b.keyPitchClass - a.keyPitchClass) % 12;
        if (diff > 6) diff -= 12;
        if (diff < -6) diff += 12;
        keyDist = camelotDistance(a.camelot, a.camelotMinor, b.camelot, b.camelotMinor);
        if (keyDist >= 2 && std::abs(diff) <= 2) {
            // Pitch changes are intentionally disabled until listening validation.
            p.reverbSend = 0.2f;
        } else if (keyDist >= 4) {
            // too far to shift cleanly: mask with reverb instead
            p.reverbSend = 0.5f;
        }
    }

    // loudness match: bring the incoming track to the outgoing level
    if (a.loudnessRms > 1e-5f && b.loudnessRms > 1e-5f) {
        p.gainB = std::clamp(a.loudnessRms / b.loudnessRms, 0.7f, 1.4f);
    }

    // Character + EQ windows. The engine can still shift the sub handover onto
    // a real downbeat; these are the musical defaults.
    switch (style) {
        case 3:
            if (!tempoKnown || a.beatConfidence < .5f ||
                a.sustainedMidrange > .7f || b.sustainedMidrange > .7f) {
                p.character = TransitionCharacter::Blend;
                p.fadeFrames = std::min(p.fadeFrames, sampleRate * 750 / 1000);
                p.speedA = 1; p.reverbSend = 0; p.bassSwap = false;
            } else if (!compatibleTempo) {
                p.character = TransitionCharacter::EchoOut;
                p.fadeFrames = std::min(p.fadeFrames, sampleRate);
            } else {
                p.character = keyDist >= 4 ? TransitionCharacter::Filter : TransitionCharacter::BassSwap;
                if (keyDist >= 4) p.fadeFrames = std::min(p.fadeFrames, sampleRate);
            }
            break;
        case 1: p.character = TransitionCharacter::EchoOut; break;   // Reverb
        case 2: p.character = TransitionCharacter::BassSwap; break;  // Stutter
        // Clean: a hard key clash is masked with a filter sweep rather than a blend.
        default: p.character = keyDist >= 4 ? TransitionCharacter::Filter
                                            : TransitionCharacter::Blend; break;
    }
    blendCurves(p.bands);
    switch (p.character) {
        case TransitionCharacter::BassSwap:
            setCurve(p.bands[0], 0.42f, 0.54f, 0.46f, 0.58f);
            setCurve(p.bands[1], 0.30f, 0.64f, 0.20f, 0.72f);
            break;
        case TransitionCharacter::Filter:
            setCurve(p.bands[0], 0.20f, 0.80f, 0.15f, 0.85f);
            setCurve(p.bands[1], 0.15f, 0.85f, 0.05f, 0.90f);
            setCurve(p.bands[2], 0.10f, 0.90f, 0.00f, 0.90f);
            setCurve(p.bands[3], 0.05f, 0.90f, 0.00f, 0.90f);
            p.sweepDepth = 0.8f;
            break;
        case TransitionCharacter::EchoOut:
            setCurve(p.bands[0], 0.30f, 0.72f, 0.45f, 0.90f);
            setCurve(p.bands[1], 0.20f, 0.78f, 0.25f, 0.92f);
            setCurve(p.bands[2], 0.10f, 0.88f, 0.10f, 0.92f);
            setCurve(p.bands[3], 0.04f, 0.60f, 0.00f, 0.60f);
            p.reverbSend = std::max(p.reverbSend, 0.35f);
            break;
        case TransitionCharacter::Blend:
        default:
            break;
    }
    // A hard key clash also benefits from a sweep to mask the seam.
    if (p.reverbSend >= 0.5f && p.sweepDepth < 0.5f) p.sweepDepth = 0.5f;

    if (style == 3 && !p.bassSwap) {
        // Sparse/unknown material gets a plain gentle blend, with no delayed
        // bass entrance or repeated effect chosen from a tempo-only estimate.
        for (auto& band : p.bands) setCurve(band, 0, 1, 0, 1);
    }
    p.valid = true;
    return p;
}

} // namespace bridge
