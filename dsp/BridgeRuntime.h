/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <atomic>
#include <memory>
#include <mutex>
#include "AnalysisWorker.h"
#include "BridgeEngine.h"
#include "PreparationWorker.h"
namespace bridge {
// State survives effect replacement only within an explicit controller owner
// token and format. At most one context may render the shared state.
class BridgeRuntime {
 public:
    static std::shared_ptr<BridgeRuntime> acquire(uint64_t owner, int rate, int channels);
    BridgeRuntime(int rate, int channels);
    void activate(uint64_t client);
    void disable(uint64_t client);
    void control(uint64_t client, int op, const int32_t* values, size_t count);
    void query(int op, int32_t* out, int count);
    int process(uint64_t client, float* in, float* out, int samples);
 private:
    std::mutex mMutex;
    BridgeEngine mEngine;
    AnalysisWorker mWorker;
    PreparationWorker mPreparation;
    uint32_t mTailRequestedEpoch = 0;
    uint64_t mActive = 0;
    int mPendingBoundary = -1;
    uint32_t mPendingTransitionId = 0;
    uint32_t mLatestTransitionId = 0;
    uint32_t mCallbacks = 0;
    std::atomic<uint32_t> mBypasses{0};
    int64_t mLastCallbackUs = 0, mMaxGapUs = 0, mMaxProcessUs = 0;
};
} // namespace bridge
