/*
 * BridgeFX — delay-line crossfade AIDL effect — IEffect implementation.
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include <cstdint>

#include <aidl/android/hardware/audio/effect/BnEffect.h>

#include "BridgeFXContext.h"
#include "effect-impl/EffectImpl.h"
#include "effect-impl/EffectUUID.h"

namespace aidl::qti::effects {

// BridgeFX effect UUID (type == impl; registered with typeSameAsUuid).
// c105f001-b2d5-4a19-8e77-1c5f0b31a5d5
static const ::aidl::android::media::audio::common::AudioUuid kBridgeFXUUID = {
        static_cast<int32_t>(0xc105f001),
        0xb2d5,
        0x4a19,
        0x8e77,
        {0x1c, 0x5f, 0x0b, 0x31, 0xa5, 0xd5}};

static const std::string kBridgeFXEffectName = "BridgeFX";

// Insert::FIRST — head of the session-0 chain, ahead of DAP (Insert::LAST).
static const Flags kBridgeFXFlags = {
        .type = Flags::Type::INSERT,
        .insert = Flags::Insert::FIRST,
        .volume = Flags::Volume::NONE,
};

static const Descriptor kBridgeFXDesc = {
        .common = {.id = {.type = kBridgeFXUUID, .uuid = kBridgeFXUUID, .proxy = std::nullopt},
                   .flags = kBridgeFXFlags,
                   .name = kBridgeFXEffectName,
                   .implementor = "rab1d (bridge)"}};

class BridgeFX final : public EffectImpl {
  public:
    explicit BridgeFX(const ::aidl::android::media::audio::common::AudioUuid& uuid);
    ~BridgeFX() override = default;

    ndk::ScopedAStatus getDescriptor(Descriptor* _aidl_return) override;
    ndk::ScopedAStatus setParameterSpecific(const Parameter::Specific& specific) override;
    ndk::ScopedAStatus getParameterSpecific(const Parameter::Id& id,
                                            Parameter::Specific* specific) override;

    std::shared_ptr<EffectContext> createContext(const Parameter::Common& common,
                                                 bool processData) override;
    RetCode releaseContext() override;

    std::string getEffectName() override { return kBridgeFXEffectName; }

    IEffect::Status effectProcessImpl(float* in, float* out, int samples) override;

  protected:
    ndk::ScopedAStatus commandImpl(CommandId id) override;

  private:
    std::shared_ptr<BridgeFXContext> mContext;
};

} // namespace aidl::qti::effects
