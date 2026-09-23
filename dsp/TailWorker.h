/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <atomic>
#include <thread>
#include <vector>
#include "TempoStretch.h"
namespace bridge {
// One bounded preparation job. Sonic and its allocations never run on the
// audio callback. Publication uses release/acquire; stale epochs are discarded.
class TailWorker {
 public:
    TailWorker(int rate, int channels);
    ~TailWorker();
    bool submit(const float* data, size_t frames, float speed, uint32_t epoch);
    const float* result(size_t& frames, uint32_t& epoch) const;
    void consume();
 private:
    void run();
    int mChannels;
    std::vector<float> mInput, mOutput;
    size_t mInputFrames = 0, mOutputFrames = 0;
    float mSpeed = 1;
    uint32_t mEpoch = 0;
    TempoStretch mStretch;
    std::atomic<int> mState{0}; // idle, queued, working, result
    std::atomic<bool> mStop{false};
    std::thread mThread;
};
} // namespace bridge
