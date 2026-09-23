/* SPDX-License-Identifier: Apache-2.0 */
#include <gtest/gtest.h>
#include "PreparationWorker.h"
#include <chrono>
#include <thread>
#include <vector>
namespace {
bool install(bridge::PreparationWorker& worker, bridge::BridgeEngine& engine) {
    for (int i = 0; i < 1000; ++i) {
        if (worker.install(engine)) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return false;
}
void history(bridge::PreparationWorker& worker, uint32_t epoch) {
    std::vector<float> pcm(960, .2f);
    for (int i = 0; i < 50; ++i) {
        worker.push(pcm.data(), pcm.size(), epoch);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}
}
TEST(PreparationWorker, PreparesAndInstallsRetainedAudio) {
    bridge::BridgeEngine e(48000, 2); e.enable();
    bridge::PreparationWorker worker(48000, 2); history(worker, e.epoch());
    ASSERT_TRUE(e.deferBoundary(1));
    ASSERT_TRUE(worker.request(0, 2000, 0, {}, {}, e.epoch()));
    ASSERT_TRUE(install(worker, e));
    EXPECT_GT(e.tailFrames(), 1000u);
    std::vector<float> in(960, 0), out(960);
    e.process(in.data(), out.data(), in.size());
    EXPECT_GT(out.back(), .05f);
}
TEST(PreparationWorker, CancelledResultCannotRestoreOldAudio) {
    bridge::BridgeEngine e(48000, 2); e.enable();
    bridge::PreparationWorker worker(48000, 2); history(worker, e.epoch());
    e.deferBoundary(1); worker.request(0, 2000, 0, {}, {}, e.epoch());
    e.resync(); ASSERT_TRUE(install(worker, e));
    EXPECT_EQ(e.tailFrames(), 0u);
    std::vector<float> in(960, 0), out(960);
    e.process(in.data(), out.data(), in.size()); EXPECT_EQ(in, out);
}
TEST(PreparationWorker, LateResultCannotStartAfterPreparationTimeout) {
    bridge::BridgeEngine e(48000, 2); e.enable();
    bridge::PreparationWorker worker(48000, 2); history(worker, e.epoch());
    e.deferBoundary(1); worker.request(0, 2000, 0, {}, {}, e.epoch());
    std::vector<float> in(48000, .3f), out(48000);
    e.process(in.data(), out.data(), in.size());
    ASSERT_TRUE(install(worker, e)); EXPECT_EQ(e.tailFrames(), 0u);
    EXPECT_EQ(in, out);
}
