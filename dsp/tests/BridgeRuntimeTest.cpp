/* SPDX-License-Identifier: Apache-2.0 */
#include <gtest/gtest.h>
#include <cmath>
#include <vector>
#include <thread>
#include <chrono>
#include "BridgeRuntime.h"
namespace {
void fill(bridge::BridgeRuntime& r, uint64_t client, float value, int blocks = 100) {
    std::vector<float> in(960, value), out(960);
    for (int i = 0; i < blocks; ++i) {
        r.process(client, in.data(), out.data(), in.size());
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}
}
TEST(BridgeRuntime, HandoffRetainsHistoryAndOldStopCannotEraseIt) {
    auto a = bridge::BridgeRuntime::acquire(123, 48000, 2);
    a->activate(1); fill(*a, 1, .2f);
    auto b = bridge::BridgeRuntime::acquire(123, 48000, 2);
    ASSERT_EQ(a, b); b->activate(2); a->disable(1);
    int32_t age = 0; b->control(2, 12, &age, 1);
    std::vector<float> in(960, 0), out(960);
    b->process(2, in.data(), out.data(), in.size());
    for (int i = 0; i < 20; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        b->process(2, in.data(), out.data(), in.size());
        if (out.back() > .05f) break;
    }
    EXPECT_GT(out.back(), .05f);
    int32_t d[11] = {}; b->query(13, d, 11); EXPECT_EQ(d[1], 11);
}
TEST(BridgeRuntime, OtherOwnersAndFormatsNeverInheritAudio) {
    auto a = bridge::BridgeRuntime::acquire(234, 48000, 2); a->activate(1); fill(*a, 1, .2f);
    for (auto b : {bridge::BridgeRuntime::acquire(235, 48000, 2),
                   bridge::BridgeRuntime::acquire(234, 44100, 2)}) {
        EXPECT_NE(a, b); b->activate(2);
        int32_t d[11] = {}; b->query(13, d, 11); EXPECT_EQ(d[3], 0);
    }
}
TEST(BridgeRuntime, OldContextNoLongerConsumesSharedTail) {
    auto a = bridge::BridgeRuntime::acquire(345, 48000, 2); a->activate(1); fill(*a, 1, .2f);
    a->activate(2);
    int32_t before[11] = {}, after[11] = {}; a->query(13, before, 11);
    fill(*a, 1, .5f); a->query(13, after, 11);
    EXPECT_EQ(before[5], after[5]); EXPECT_EQ(before[7], after[7]);
}
TEST(BridgeRuntime, DisableClearsAudioBeforeResume) {
    auto a = bridge::BridgeRuntime::acquire(456, 48000, 2); a->activate(1); fill(*a, 1, .2f);
    a->disable(1); a->activate(1);
    int32_t d[11] = {}; a->query(13, d, 11); EXPECT_EQ(d[3], 0);
}
TEST(BridgeRuntime, ConfirmedBoundaryRetryIsIdempotentAcrossHandoff) {
    auto a = bridge::BridgeRuntime::acquire(567, 48000, 2);
    a->activate(1); fill(*a, 1, .2f);
    int32_t event[] = {0, 10}; a->control(1, 12, event, 2); fill(*a, 1, .3f);
    auto b = bridge::BridgeRuntime::acquire(567, 48000, 2); b->activate(2);
    int32_t before[7] = {}, after[7] = {}; b->query(13, before, 7);
    b->control(2, 12, event, 2); fill(*b, 2, .3f); b->query(13, after, 7);
    EXPECT_EQ(before[2], after[2]); EXPECT_EQ(before[6], after[6]);
}
TEST(BridgeRuntime, CancellationDiscardsQueuedBoundary) {
    auto a = bridge::BridgeRuntime::acquire(678, 48000, 2);
    a->activate(1); fill(*a, 1, .2f);
    int32_t event[] = {0, 1}; a->control(1, 12, event, 2);
    a->control(1, 8, nullptr, 0); fill(*a, 1, 0);
    a->control(1, 12, event, 2); fill(*a, 1, .3f);
    int32_t d[7] = {}; a->query(13, d, 7); EXPECT_EQ(d[2], 0);
}
