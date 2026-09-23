/* SPDX-License-Identifier: Apache-2.0 */
#define LOG_TAG "AHAL_Effect_BridgeQti"
#include "BridgeFXContext.h"
#include <atomic>
#include <android-base/logging.h>
namespace aidl::qti::effects {
namespace { std::atomic<uint64_t> nextClient{1}; }
BridgeFXContext::BridgeFXContext(const Parameter::Common& common, bool processData)
    : EffectContext(common, processData),
      mRate(static_cast<int>(common.input.base.sampleRate)),
      mChannels(static_cast<int>(getChannelCount(common.input.base.channelMask))),
      mClient(nextClient.fetch_add(1)), mRuntime(bridge::BridgeRuntime::acquire(0, mRate, mChannels)) {
    LOG(INFO) << "bridge v2 context " << mClient << " rate=" << mRate << " channels=" << mChannels;
}
RetCode BridgeFXContext::enable() {
    mEnabled = true; mRuntime->activate(mClient); return RetCode::SUCCESS;
}
RetCode BridgeFXContext::disable() {
    mEnabled = false; mRuntime->disable(mClient); return RetCode::SUCCESS;
}
RetCode BridgeFXContext::reset() {
    mRuntime->control(mClient, 8, nullptr, 0); return RetCode::SUCCESS;
}
void BridgeFXContext::setOwner(uint64_t owner) {
    if (!owner) return;
    auto runtime = bridge::BridgeRuntime::acquire(owner, mRate, mChannels);
    if (runtime == mRuntime) { mRuntime->activate(mClient); return; }
    mRuntime->disable(mClient);
    mRuntime = std::move(runtime);
    mRuntime->activate(mClient); // reserve before an asynchronous START/old STOP
    LOG(INFO) << "bridge v2 owner handoff client=" << mClient;
}
void BridgeFXContext::control(int op, const int32_t* values, size_t count) {
    mRuntime->control(mClient, op, values, count);
}
void BridgeFXContext::query(int op, int32_t* out, int count) { mRuntime->query(op, out, count); }
int BridgeFXContext::process(float* in, float* out, int samples) {
    return mRuntime->process(mClient, in, out, samples);
}
} // namespace aidl::qti::effects
