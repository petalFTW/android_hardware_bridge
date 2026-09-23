/* SPDX-License-Identifier: Apache-2.0 */
#include "TailWorker.h"
#include <algorithm>
#include <chrono>
#include <cstring>
namespace bridge {
TailWorker::TailWorker(int rate, int channels)
    : mChannels(channels), mInput(static_cast<size_t>(rate) * channels * 4),
      mOutput(mInput.size()), mStretch(rate, channels), mThread(&TailWorker::run, this) {}
TailWorker::~TailWorker() { mStop.store(true); mThread.join(); }
bool TailWorker::submit(const float* data, size_t frames, float speed, uint32_t epoch) {
    if (mState.load(std::memory_order_acquire) != 0 || !frames) return false;
    mInputFrames = std::min(frames, mInput.size() / mChannels);
    std::memcpy(mInput.data(), data, mInputFrames * mChannels * sizeof(float));
    mSpeed = std::clamp(speed, .94f, 1.06f); mEpoch = epoch;
    mState.store(1, std::memory_order_release); return true;
}
const float* TailWorker::result(size_t& frames, uint32_t& epoch) const {
    if (mState.load(std::memory_order_acquire) != 3) return nullptr;
    frames = mOutputFrames; epoch = mEpoch; return mOutput.data();
}
void TailWorker::consume() { mState.store(0, std::memory_order_release); }
void TailWorker::run() {
    while (!mStop.load()) {
        if (mState.load(std::memory_order_acquire) != 1) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2)); continue;
        }
        mState.store(2);
        mStretch.reset(); mStretch.setSpeed(mSpeed); mStretch.setPitch(1);
        mOutputFrames = 0;
        const size_t capacity = mOutput.size() / mChannels;
        for (size_t f = 0; f < mInputFrames;) {
            const int n = std::min<size_t>(2048, mInputFrames - f);
            mStretch.write(mInput.data() + f * mChannels, n); f += n;
            mOutputFrames += mStretch.read(mOutput.data() + mOutputFrames * mChannels,
                    capacity - mOutputFrames);
        }
        mStretch.flush();
        mOutputFrames += mStretch.read(mOutput.data() + mOutputFrames * mChannels,
                capacity - mOutputFrames);
        // Use the actual output duration (~input/speed). Never pad with a held sample.
        mState.store(3, std::memory_order_release);
    }
}
} // namespace bridge
