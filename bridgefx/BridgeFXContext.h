/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <cstdint>
#include "effect-impl/EffectContext.h"
#include "BridgeRuntime.h"
namespace aidl::qti::effects {
class BridgeFXContext final : public EffectContext {
 public:
    BridgeFXContext(const Parameter::Common& common, bool processData);
    RetCode enable();
    RetCode disable();
    RetCode reset();
    int process(float* in, float* out, int samples);
    void setOwner(uint64_t owner);
    void control(int op, const int32_t* values, size_t count);
    void query(int op, int32_t* out, int count);
 private:
    const int mRate, mChannels;
    const uint64_t mClient;
    bool mEnabled = false;
    std::shared_ptr<bridge::BridgeRuntime> mRuntime;
};
} // namespace aidl::qti::effects
