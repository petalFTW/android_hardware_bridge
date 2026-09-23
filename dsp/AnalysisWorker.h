/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <array>
#include <atomic>
#include <thread>
#include "Analyzer.h"

namespace bridge {
// Single audio producer, single analysis consumer. Fixed memory; the audio
// callback never wakes, joins, allocates, or waits for the worker. Overflow
// discards a packet and forces a history reset on the next accepted packet.
// Runs the deterministic Analyzer plus the BeatNet tracker (resampled to
// 22050 Hz) off the audio thread and merges both into one MusicalAnalysis.
class AnalysisWorker {
  public:
    AnalysisWorker(int rate, int channels);
    ~AnalysisWorker();
    void push(const float* in, int samples, uint32_t epoch);
    MusicalAnalysis latest(uint32_t epoch) const;
    uint32_t dropped() const { return mDropped.load(); }
    void beatDiagnostics(int32_t* out, int count) const;
 private:
    static constexpr size_t kFrames = 512, kPackets = 64;
    struct Packet { std::array<float, kFrames> data; uint32_t epoch; int frames; int64_t firstFrame; };
    void run();
    const int mRate, mChannels;
    std::array<Packet, kPackets> mQueue;
    std::atomic<size_t> mWrite{0}, mRead{0};
    std::atomic<uint32_t> mDropped{0}, mResultEpoch{0}, mSequence{0};
    std::array<std::atomic<int32_t>, 13> mResult{};
    std::atomic<int64_t> mInputFrame{0}, mResultFrame{0};
    std::array<std::atomic<int32_t>, 8> mBeatDiagnostics{};
    std::atomic<bool> mStop{false};
    std::thread mThread;
};
} // namespace bridge
