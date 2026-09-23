/* SPDX-License-Identifier: Apache-2.0 */
#include <gtest/gtest.h>
#include <chrono>
#include <cmath>
#include <thread>
#include <vector>
#include "TailWorker.h"
#include "BridgeEngine.h"
TEST(TailWorker, UsesActualSonicLengthWithoutHeldSamplePadding) {
    for (float speed : {.94f, 1.06f}) {
        bridge::TailWorker worker(48000, 2);
        std::vector<float> in(96000);
        for (int f = 0; f < 48000; ++f)
            in[f * 2] = in[f * 2 + 1] = .2f * std::sin(2 * M_PI * 440 * f / 48000);
        ASSERT_TRUE(worker.submit(in.data(), 48000, speed, 42));
        const float* result = nullptr; size_t frames = 0; uint32_t epoch = 0;
        for (int i = 0; i < 1000 && !result; ++i) {
            result = worker.result(frames, epoch);
            if (!result) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ASSERT_NE(result, nullptr); EXPECT_EQ(epoch, 42u);
        EXPECT_NEAR(frames, 48000 / speed, 2400);
        int crossings = 0;
        for (size_t f = 1; f < frames; ++f)
            if (result[(f-1)*2] <= 0 && result[f*2] > 0) ++crossings;
        EXPECT_NEAR(crossings * 48000.0 / frames, 440, 10);
        worker.consume();
        EXPECT_TRUE(worker.submit(in.data(), 48000, 1, 43));
    }
}
TEST(TailWorker, StalePreparedAudioCannotReviveCancelledTransition) {
    bridge::BridgeEngine e(48000, 2); e.enable();
    const auto oldEpoch = e.epoch();
    e.resync();
    std::vector<float> old(96000, .3f), silence(960, 0), out(960, 1);
    e.applyStretchedTail(old.data(), 48000, oldEpoch);
    e.process(silence.data(), out.data(), out.size());
    for (float sample : out) EXPECT_EQ(sample, 0);
}
