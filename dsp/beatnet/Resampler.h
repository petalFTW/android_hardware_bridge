/*
 * Resampler — fixed-ratio polyphase windowed-sinc resampler.
 * SPDX-License-Identifier: Apache-2.0
 *
 * Converts the session sample rate (e.g. 44100/48000) to the 22050 Hz mono
 * stream BeatNet expects. Exact rational positioning with int64 arithmetic;
 * per-phase kernels are DC-normalised. Streaming: keeps only the input history
 * the kernel still needs.
 */
#pragma once

#include <cstdint>
#include <vector>

namespace bridge {

class Resampler {
  public:
    void init(int inputRate, int outputRate);
    bool passthrough() const { return mM == 1 && mL == 1; }
    int inputRate() const { return mIn; }
    int outputRate() const { return mOut; }
    void reset();
    // Appends resampled samples to `out`.
    void process(const float* in, int samples, std::vector<float>& out);

  private:
    int mIn = 0, mOut = 0;
    int mM = 1, mL = 1;          // position advances by M/L input samples
    int mHalf = 64;              // taps per side (128 taps)
    std::vector<float> mTaps;    // mL phases x (2 * mHalf)
    std::vector<float> mBuf;     // pending input (absolute index mBase + i)
    int64_t mBase = 0;           // absolute input index of mBuf[0]
    int64_t mNum = 0;            // position numerator: pos = mNum / mL
};

} // namespace bridge
