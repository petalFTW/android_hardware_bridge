/*
 * BridgeFX — delay-line crossfade AIDL effect — IEffect implementation.
 * SPDX-License-Identifier: Apache-2.0
 *
 * A thin AIDL effect that AHAL_EffectFactoryQti loads via createEffect().
 * DSP runs in a shared, owner-scoped BridgeRuntime over the selected music
 * session. A retained tail overlaps incoming PCM without a playback delay. The controller app
 * (BridgeController) drives it through the legacy AudioEffect vendor-extension
 * parameter path, the same transport the Dolby app uses for DAP.
 */
#define LOG_TAG "AHAL_Effect_BridgeQti"

#include "BridgeFX.h"

#include <cstring>
#include <optional>

#include <aidl/android/hardware/audio/effect/DefaultExtension.h>
#include <aidl/android/hardware/audio/effect/VendorExtension.h>
#include <android-base/logging.h>

using aidl::android::hardware::audio::effect::DefaultExtension;
using aidl::android::hardware::audio::effect::Descriptor;
using aidl::android::hardware::audio::effect::IEffect;
using aidl::android::hardware::audio::effect::Parameter;
using aidl::android::hardware::audio::effect::State;
using aidl::android::hardware::audio::effect::VendorExtension;
using aidl::android::media::audio::common::AudioUuid;
using aidl::qti::effects::BridgeFX;
using aidl::qti::effects::kBridgeFXUUID;

static bool isUuidSupported(const AudioUuid* uuid) {
    return uuid != nullptr && *uuid == kBridgeFXUUID;
}

extern "C" binder_exception_t createEffect(const AudioUuid* uuid,
                                           std::shared_ptr<IEffect>* instanceSpp) {
    if (!isUuidSupported(uuid)) {
        LOG(ERROR) << __func__ << " uuid not supported";
        return EX_ILLEGAL_ARGUMENT;
    }
    if (!instanceSpp) {
        LOG(ERROR) << __func__ << " null instance pointer";
        return EX_ILLEGAL_ARGUMENT;
    }
    *instanceSpp = ndk::SharedRefBase::make<BridgeFX>(*uuid);
    LOG(INFO) << __func__ << " instance " << instanceSpp->get() << " created";
    return EX_NONE;
}

extern "C" binder_exception_t queryEffect(const AudioUuid* uuid, Descriptor* _aidl_return) {
    if (!isUuidSupported(uuid)) {
        LOG(ERROR) << __func__ << " uuid not supported";
        return EX_ILLEGAL_ARGUMENT;
    }
    *_aidl_return = aidl::qti::effects::kBridgeFXDesc;
    return EX_NONE;
}

namespace aidl::qti::effects {

BridgeFX::BridgeFX(const AudioUuid& uuid) {
    LOG(VERBOSE) << __func__ << toString(uuid);
    mDescriptor = &kBridgeFXDesc;
    mEffectName = &kBridgeFXEffectName;
}

ndk::ScopedAStatus BridgeFX::getDescriptor(Descriptor* _aidl_return) {
    *_aidl_return = kBridgeFXDesc;
    return ndk::ScopedAStatus::ok();
}

std::shared_ptr<EffectContext> BridgeFX::createContext(const Parameter::Common& common,
                                                       bool processData) {
    if (mContext) {
        LOG(DEBUG) << __func__ << " context already exists";
    } else {
        mContext = std::make_shared<BridgeFXContext>(common, processData);
    }
    return mContext;
}

RetCode BridgeFX::releaseContext() {
    if (mContext) {
        mContext->disable();
        mContext.reset();
    }
    return RetCode::SUCCESS;
}

ndk::ScopedAStatus BridgeFX::commandImpl(CommandId command) {
    RETURN_IF(!mContext, EX_NULL_POINTER, "nullContext");
    LOG(VERBOSE) << __func__ << toString(command);
    switch (command) {
        case CommandId::START:
            mContext->enable();
            break;
        case CommandId::STOP:
            mContext->disable();
            break;
        case CommandId::RESET:
            mContext->reset();
            break;
        default:
            LOG(ERROR) << __func__ << " commandId " << toString(command) << " not supported";
            return ndk::ScopedAStatus::fromExceptionCodeWithMessage(EX_ILLEGAL_ARGUMENT,
                                                                    "commandIdNotSupported");
    }
    return ndk::ScopedAStatus::ok();
}

namespace {

// effect_param_t (system/audio_effect.h) layout, little-endian:
//   [int32 status][uint32 psize][uint32 vsize][psize-byte key, padded to 4][vsize-byte value]
// The controller always sends a single int32 key (psize == 4), so the key sits at
// offset 12 and the value starts at offset 16.
constexpr size_t kParamHdr = 12;   // status + psize + vsize
constexpr size_t kValueOff = 16;   // kParamHdr + padded psize(4)

// Bridge parameter channel base ('BRID'). SET uses the base key with the op as
// the first value int; GET packs the op into the key (kBase + op) — the same
// convention the Dolby app uses for its CPDP channel.
constexpr int32_t kBase = 0x42524944;

// v2 extends the original operations with boundary=12, diagnostics=13,
// owner token=14 and incoming profile=15. Sizes are checked before decoding.
inline int32_t rdI32(const uint8_t* p, size_t off) {
    int32_t v;
    std::memcpy(&v, p + off, sizeof(v));
    return v;
}
inline void wrI32(std::vector<uint8_t>& b, size_t off, int32_t v) {
    std::memcpy(b.data() + off, &v, sizeof(v));
}

} // namespace

// Controller drives everything through the AIDL vendor-extension passthrough:
// its legacy AudioEffect.setParameter() blob arrives as a DefaultExtension
// (raw effect_param_t bytes) under Parameter::Specific::vendorEffect. Unknown
// ops are accepted + ignored so the controller can never error the HAL.
ndk::ScopedAStatus BridgeFX::setParameterSpecific(const Parameter::Specific& specific) {
    if (specific.getTag() != Parameter::Specific::vendorEffect) {
        return ndk::ScopedAStatus::ok();
    }
    const auto& vendor = specific.get<Parameter::Specific::vendorEffect>();
    std::optional<DefaultExtension> ext;
    if (vendor.extension.getParcelable(&ext) != STATUS_OK || !ext.has_value()) {
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    }
    const auto* b = reinterpret_cast<const uint8_t*>(ext->bytes.data());
    const size_t n = ext->bytes.size();
    if (n < kValueOff + 4 || rdI32(b, 4) != 4 || rdI32(b, kParamHdr) != kBase) {
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    }
    const int32_t bytes = rdI32(b, 8);
    if (bytes < 4 || bytes > 64 || bytes % 4 || static_cast<size_t>(bytes) > n - kValueOff) {
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    }
    const int op = rdI32(b, kValueOff);
    const size_t count = bytes / 4 - 1;
    int32_t values[15] = {};
    for (size_t i = 0; i < count; ++i) values[i] = rdI32(b, kValueOff + 4 + i * 4);
    const size_t required = op == 14 ? 2 : op == 15 ? 7 :
            (op == 1 || op == 2 || op == 9 || op == 12) ? 1 : 0;
    if (count < required) return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    if (mContext) {
        if (op == 14) {
            const uint64_t owner = static_cast<uint32_t>(values[0]) |
                    (static_cast<uint64_t>(static_cast<uint32_t>(values[1])) << 32);
            mContext->setOwner(owner);
        } else {
            mContext->control(op, values, count);
        }
    }
    return ndk::ScopedAStatus::ok();
}

// Decode one legacy GET request (key = kBase + op) and answer from live context
// state, zero-padded to the size the controller asked for.
ndk::ScopedAStatus BridgeFX::getParameterSpecific(const Parameter::Id& id,
                                                  Parameter::Specific* specific) {
    if (id.getTag() != Parameter::Id::vendorEffectTag) {
        return ndk::ScopedAStatus::fromExceptionCodeWithMessage(EX_ILLEGAL_ARGUMENT,
                                                                "unsupportedParamId");
    }
    const auto& ext = id.get<Parameter::Id::vendorEffectTag>();
    std::optional<DefaultExtension> req;
    if (ext.extension.getParcelable(&req) != STATUS_OK || !req.has_value()) {
        return ndk::ScopedAStatus::fromExceptionCodeWithMessage(EX_ILLEGAL_ARGUMENT,
                                                                "badVendorId");
    }
    const auto* b = reinterpret_cast<const uint8_t*>(req->bytes.data());
    const size_t n = req->bytes.size();
    if (n < kParamHdr + 4 || rdI32(b, 4) != 4) {
        return ndk::ScopedAStatus::fromExceptionCodeWithMessage(EX_ILLEGAL_ARGUMENT,
                                                                "badGetParam");
    }
    const int32_t vsize = rdI32(b, 8);
    if (vsize < 4 || vsize > 64 || vsize % 4) {
        return ndk::ScopedAStatus::fromExceptionCodeWithMessage(EX_ILLEGAL_ARGUMENT,
                                                                "badGetParam");
    }
    const int32_t key = rdI32(b, kParamHdr);
    if ((key & 0xFFFF0000) != (kBase & 0xFFFF0000) || key < kBase || key - kBase > 0xFF) {
        return ndk::ScopedAStatus::fromExceptionCodeWithMessage(EX_ILLEGAL_ARGUMENT,
                                                                "badGetParam");
    }

    std::vector<int32_t> vals(static_cast<size_t>(vsize) / 4, 0);
    if (mContext) mContext->query(key - kBase, vals.data(), static_cast<int>(vals.size()));

    std::vector<uint8_t> out;
    out.assign(kValueOff + static_cast<size_t>(vsize), 0);
    wrI32(out, 0, 0);              // status = OK
    wrI32(out, 4, 4);              // psize
    wrI32(out, 8, vsize);          // vsize (echo the controller's buffer size)
    wrI32(out, kParamHdr, key);    // key
    const size_t maxInts = static_cast<size_t>(vsize) / 4;
    for (size_t i = 0; i < vals.size() && i < maxInts; ++i) {
        wrI32(out, kValueOff + i * 4, vals[i]);
    }

    DefaultExtension resp;
    resp.bytes = std::move(out);
    VendorExtension vext;
    vext.extension.setParcelable(resp);
    specific->set<Parameter::Specific::vendorEffect>(vext);
    return ndk::ScopedAStatus::ok();
}

IEffect::Status BridgeFX::effectProcessImpl(float* in, float* out, int samples) {
    IEffect::Status s;
    s.status = STATUS_OK;
    s.fmqConsumed = samples;
    if (!mContext) {
        s.fmqProduced = samples;
        if (in != out) memcpy(out, in, samples * sizeof(float));
        return s;
    }
    s.fmqProduced = mContext->process(in, out, samples);
    return s;
}

} // namespace aidl::qti::effects
