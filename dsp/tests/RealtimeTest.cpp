/* SPDX-License-Identifier: Apache-2.0 */
#include <gtest/gtest.h>
#include "BridgeRuntime.h"
#include <chrono>
#include <cstdlib>
#include <new>
#include <thread>
#include <vector>
// A sanitizer ships its own intercepting allocator; replacing the global
// operators on top of it only produces alloc/dealloc-mismatch reports, so the
// allocation counter is compiled out and the callback path is still exercised.
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define BRIDGE_TRACK_ALLOCATIONS 0
#elif defined(__has_feature)
#  if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#    define BRIDGE_TRACK_ALLOCATIONS 0
#  else
#    define BRIDGE_TRACK_ALLOCATIONS 1
#  endif
#else
#  define BRIDGE_TRACK_ALLOCATIONS 1
#endif
namespace {
thread_local bool watchAllocations = false;
thread_local size_t allocations = 0;
}
#if BRIDGE_TRACK_ALLOCATIONS
void* operator new(std::size_t bytes) {
    if (watchAllocations) ++allocations;
    if (void* p = std::malloc(bytes ? bytes : 1)) return p;
    std::abort();
}
void* operator new[](std::size_t bytes) { return ::operator new(bytes); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }
#endif
TEST(Realtime, CallbackDoesNotAllocateAcrossPreparationMixAndCancellation) {
    auto r = bridge::BridgeRuntime::acquire(99881, 48000, 2); r->activate(1);
    std::vector<float> in(960, .2f), out(960);
    allocations = 0;
    bool mixed = false;
    for (int i = 0; i < 220; ++i) {
        if (i == 100 || i == 170) {
            int32_t event[] = {0, i}; r->control(1, 12, event, 2);
        }
        if (i == 150) r->control(1, 8, nullptr, 0);
        watchAllocations = true;
        r->process(1, in.data(), out.data(), in.size());
        watchAllocations = false;
        int32_t state; r->query(5, &state, 1);
        mixed |= state == static_cast<int>(bridge::State::Mixing);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    EXPECT_TRUE(mixed);
    EXPECT_EQ(allocations, 0u);
    int32_t d[4] = {}; r->query(17, d, 4);
    std::printf("host callback maximum: %d us per 10-ms block; preparation drops: %d\n", d[0], d[1]);
}
