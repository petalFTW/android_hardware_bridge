/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "BridgeEngine.h"
#include "TempoStretch.h"
#include <array>
#include <atomic>
#include <thread>

namespace bridge {
// Ordered PCM/control queue. All tail search, copy, filter warmup and Sonic
// work happens here. The callback installs results by swapping owned buffers.
class PreparationWorker {
 public:
    PreparationWorker(int rate, int channels);
    ~PreparationWorker();
    void push(const float* in, int samples, uint32_t epoch);
    bool request(int age, int fade, int style, MusicalAnalysis outgoing,
                 MusicalAnalysis incoming, uint32_t epoch);
    bool requestStretch(float speed, uint32_t epoch);
    bool install(BridgeEngine& engine);
    uint32_t dropped() const { return mDropped.load(); }
 private:
    static constexpr size_t kFrames = 512, kPackets = 64;
    struct Packet {
        std::array<float, kFrames * 8> data;
        int kind = 0, frames = 0, age = 0, fade = 0, style = 0;
        uint32_t epoch = 0;
        int64_t firstFrame = 0;
        float speed = 1;
        MusicalAnalysis outgoing, incoming;
    };
    Packet* writable();
    void publish();
    void run();
    void stretch(float speed);
    const int mRate, mChannels;
    BridgeEngine mHistory;
    TempoStretch mStretch;
    std::vector<float> mOriginal, mStretched;
    size_t mOriginalFrames = 0, mStretchedFrames = 0;
    std::array<Packet, kPackets> mQueue;
    std::atomic<size_t> mRead{0}, mWrite{0};
    std::atomic<uint32_t> mDropped{0};
    int64_t mInputFrame = 0;
    uint32_t mResultEpoch = 0;
    std::atomic<int> mReady{0}; // 1 full transition, 2 stretch
    std::atomic<bool> mStop{false};
    std::thread mThread;
};
} // namespace bridge
