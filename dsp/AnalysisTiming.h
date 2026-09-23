/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "Analyzer.h"
#include <algorithm>
#include <cstdint>

namespace bridge {
// Phase is referenced to a PCM position, never to worker completion time.
inline MusicalAnalysis advanceAnalysis(MusicalAnalysis a, int64_t referenceFrame,
                                      int64_t currentFrame, int rate) {
    const int64_t age = currentFrame - referenceFrame;
    if (age < 0 || age > static_cast<int64_t>(rate) * 2) return {};
    if (age > rate / 4 || a.beatPeriodSamples <= 0 || a.beatConfidence < .5f) {
        a.samplesToNextBeat = a.samplesToNextDownbeat = 0;
        a.beatConfidence = 0;
        a.downbeatEveryBeats = 0;
        return a;
    }
    auto advance = [age](int next, int64_t period) {
        if (next <= 0 || period <= 0) return 0;
        int64_t phase = (static_cast<int64_t>(next) - age) % period;
        if (phase <= 0) phase += period;
        return static_cast<int>(phase);
    };
    a.samplesToNextBeat = advance(a.samplesToNextBeat, a.beatPeriodSamples);
    a.samplesToNextDownbeat = advance(a.samplesToNextDownbeat,
            static_cast<int64_t>(a.beatPeriodSamples) * a.downbeatEveryBeats);
    return a;
}
} // namespace bridge
