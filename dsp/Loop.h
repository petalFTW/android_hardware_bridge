/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <algorithm>
#include <cstddef>

namespace bridge {
// A short endpoint correction preserves the exact loop period. Skipping a
// crossfaded head would advance every subsequent beat by the overlap length.
inline float loopSample(const float* data, size_t frames, int channels,
                        size_t position, int channel, size_t seam) {
    if (!frames) return 0;
    position %= frames;
    float v = data[position * channels + channel];
    seam = std::min(seam, frames / 8);
    if (seam && position < seam) {
        const float x = static_cast<float>(position) / seam;
        const float blend = 1 - x * x * (3 - 2 * x);
        v += (data[(frames - 1) * channels + channel] - data[channel]) * blend;
    }
    return v;
}
} // namespace bridge
