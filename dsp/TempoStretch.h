/*
 * TempoStretch — RAII wrapper over Sonic (pitch-preserving time-stretch).
 * SPDX-License-Identifier: Apache-2.0
 *
 * Tempo changes (speed) and pitch changes are independent: this is what lets a
 * transition beat-match without detuning (harmony).
 */
#pragma once

#include <cstdint>
#include <vector>

namespace bridge {

class TempoStretch {
  public:
    TempoStretch(int sampleRate, int channels);
    ~TempoStretch();

    TempoStretch(const TempoStretch&) = delete;
    TempoStretch& operator=(const TempoStretch&) = delete;

    // speed: input/output duration ratio (1.0 = unchanged, >1 = faster tempo).
    // pitch: pitch multiplier (1.0 = unchanged, 2^(1/12) = +1 semitone).
    void setSpeed(float speed);
    void setPitch(float pitch);
    // Discard buffered state (call before reusing for a new tail).
    void reset();

    // Write interleaved input (numFrames frames). Returns frames accepted.
    int write(const float* samples, int numFrames);
    // Read up to maxFrames of stretched output (out holds maxFrames*channels
    // floats). Returns frames read.
    int read(float* out, int maxFrames);
    int available() const;
    void flush();

    int sampleRate() const { return mSampleRate; }
    int channels() const { return mChannels; }

  private:
    void* mStream = nullptr; // sonicStream
    int mSampleRate;
    int mChannels;
};

} // namespace bridge
