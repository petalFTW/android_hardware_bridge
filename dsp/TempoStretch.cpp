/*
 * TempoStretch — Sonic wrapper.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "TempoStretch.h"

#include "sonic.h"

namespace bridge {

TempoStretch::TempoStretch(int sampleRate, int channels)
    : mSampleRate(sampleRate > 0 ? sampleRate : 48000),
      mChannels(channels > 0 ? channels : 2) {
    mStream = sonicCreateStream(mSampleRate, mChannels);
}

TempoStretch::~TempoStretch() {
    if (mStream != nullptr) {
        sonicDestroyStream(static_cast<sonicStream>(mStream));
        mStream = nullptr;
    }
}

void TempoStretch::setSpeed(float speed) {
    if (mStream == nullptr) return;
    if (speed < 0.5f) speed = 0.5f;
    if (speed > 2.0f) speed = 2.0f;
    sonicSetSpeed(static_cast<sonicStream>(mStream), speed);
}

void TempoStretch::setPitch(float pitch) {
    if (mStream == nullptr) return;
    if (pitch < 0.5f) pitch = 0.5f;
    if (pitch > 2.0f) pitch = 2.0f;
    sonicSetPitch(static_cast<sonicStream>(mStream), pitch);
}

void TempoStretch::reset() {
    if (mStream != nullptr) {
        sonicDestroyStream(static_cast<sonicStream>(mStream));
    }
    mStream = sonicCreateStream(mSampleRate, mChannels);
}

int TempoStretch::write(const float* samples, int numFrames) {
    if (mStream == nullptr || samples == nullptr || numFrames <= 0) return 0;
    const int ok = sonicWriteFloatToStream(static_cast<sonicStream>(mStream), samples,
                                           numFrames);
    return ok ? numFrames : 0;
}

int TempoStretch::read(float* out, int maxFrames) {
    if (mStream == nullptr || out == nullptr || maxFrames <= 0) return 0;
    return sonicReadFloatFromStream(static_cast<sonicStream>(mStream), out, maxFrames);
}

int TempoStretch::available() const {
    if (mStream == nullptr) return 0;
    return sonicSamplesAvailable(static_cast<sonicStream>(mStream));
}

void TempoStretch::flush() {
    if (mStream == nullptr) return;
    sonicFlushStream(static_cast<sonicStream>(mStream));
}

} // namespace bridge
