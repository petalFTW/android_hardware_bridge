/* SPDX-License-Identifier: Apache-2.0 */
#include "BridgeRuntime.h"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <cmath>
#include <map>
#include <tuple>
namespace bridge {
std::shared_ptr<BridgeRuntime> BridgeRuntime::acquire(uint64_t owner, int rate, int channels) {
    static std::mutex mutex;
    static std::map<std::tuple<uint64_t, int, int>, std::weak_ptr<BridgeRuntime>> sessions;
    std::lock_guard lock(mutex);
    for (auto i = sessions.begin(); i != sessions.end();)
        if (i->second.expired()) i = sessions.erase(i); else ++i;
    const auto key = std::make_tuple(owner, rate, channels);
    if (owner != 0) if (auto existing = sessions[key].lock()) return existing;
    auto runtime = std::make_shared<BridgeRuntime>(rate, channels);
    if (owner != 0) sessions[key] = runtime;
    return runtime;
}
BridgeRuntime::BridgeRuntime(int rate, int channels)
    : mEngine(rate, channels), mWorker(mEngine.sampleRate(), mEngine.channelCount()),
      mPreparation(mEngine.sampleRate(), mEngine.channelCount()) {}
void BridgeRuntime::activate(uint64_t client) {
    std::lock_guard lock(mMutex);
    mActive = client;
    mEngine.enable();
}
void BridgeRuntime::disable(uint64_t client) {
    std::lock_guard lock(mMutex);
    if (client == mActive) { mEngine.disable(); mPendingBoundary = -1; }
}
void BridgeRuntime::control(uint64_t client, int op, const int32_t* v, size_t n) {
    std::lock_guard lock(mMutex);
    if (client != mActive) return;
    switch (op) {
        case 1: if (n) mEngine.setFadeMs(v[0]); break;
        case 2: if (n) mEngine.armTransition(v[0]); break;
        case 3: case 8:
            mPendingBoundary = -1; mEngine.resync(); break;
        case 9: if (n) mEngine.setStyle(v[0]); break;
        case 12:
            if (n) {
                const uint32_t id = n > 1 && v[1] > 0 ? static_cast<uint32_t>(v[1]) : 0;
                if (id != 0) {
                    // Record acceptance before rendering, so cancellation of a
                    // queued event also invalidates later retries of that event.
                    if (id <= mLatestTransitionId) break;
                    mLatestTransitionId = id;
                }
                if (mPendingBoundary < 0 || id >= mPendingTransitionId) {
                    mPendingBoundary = std::clamp(v[0], 0, 1000);
                    mPendingTransitionId = id;
                }
            }
            break;
        case 15:
            if (n >= 7) {
                MusicalAnalysis a;
                a.bpm = std::clamp(v[0], 0, 200);
                a.loudnessRms = std::clamp(v[1] / 1e6f, 0.0f, 1.0f);
                a.tempoConfidence = std::clamp(v[2] / 1000.0f, 0.0f, 1.0f);
                a.keyPitchClass = std::clamp(v[3], -1, 11);
                a.keyConfidence = std::clamp(v[4] / 1000.0f, 0.0f, 1.0f);
                a.camelot = std::clamp(v[5], 0, 12);
                a.camelotMinor = v[6] == 1;
                if (n > 7) a.sustainedMidrange = std::clamp(v[7] / 1000.0f, -1.0f, 1.0f);
                mEngine.setIncomingProfile(a);
            }
            break;
        default: break;
    }
}
void BridgeRuntime::query(int op, int32_t* out, int n) {
    std::lock_guard lock(mMutex);
    std::fill_n(out, n, 0);
    if (!n) return;
    switch (op) {
        case 1: out[0] = mEngine.fadeMs(); break;
        case 4: out[0] = 0; break;
        case 5: out[0] = mEngine.stateId(); break;
        case 11: mEngine.setAnalysis(mWorker.latest(mEngine.epoch()));
            mEngine.getAnalysis(out, n); break;
        case 13:
            mEngine.getDiagnostics(out, n);
            if (n > 7) out[7] = mCallbacks;
            if (n > 8) out[8] = mBypasses.load();
            if (n > 9) out[9] = mWorker.dropped();
            if (n > 10) out[10] = static_cast<int32_t>(std::min<int64_t>(mMaxGapUs, INT32_MAX));
            break;
        case 16: mWorker.beatDiagnostics(out, n); break;
        case 17:
            out[0] = static_cast<int32_t>(std::min<int64_t>(mMaxProcessUs, INT32_MAX));
            if (n > 1) out[1] = mPreparation.dropped();
            if (n > 2) out[2] = static_cast<int32_t>(mEngine.plan().character);
            if (n > 3) out[3] = static_cast<int32_t>(mEngine.plan().speedA * 1000);
            break;
        default: break;
    }
}
int BridgeRuntime::process(uint64_t client, float* in, float* out, int samples) {
    if (samples <= 0 || !in || !out) return 0;
    std::unique_lock lock(mMutex, std::try_to_lock);
    if (!lock.owns_lock() || client != mActive) {
        if (!lock.owns_lock()) mBypasses.fetch_add(1);
        if (in != out) std::memcpy(out, in, samples * sizeof(float));
        return samples;
    }
    const auto now = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    if (mLastCallbackUs) mMaxGapUs = std::max<int64_t>(mMaxGapUs, now - mLastCallbackUs);
    mLastCallbackUs = now;
    ++mCallbacks;
    const auto analysis = mWorker.latest(mEngine.epoch());
    mEngine.setAnalysis(analysis);
    mEngine.updateIncomingAnalysis(analysis);
    if (mPendingBoundary >= 0) {
        if (mEngine.deferBoundary(mPendingTransitionId)) {
            mPreparation.request(mPendingBoundary, mEngine.fadeMs(), mEngine.styleId(),
                    mEngine.outgoing(), mEngine.incoming(), mEngine.epoch());
        }
        mPendingBoundary = -1;
    }
    if (mPreparation.install(mEngine) && mEngine.tailFrames() &&
        std::abs(mEngine.plan().speedA - 1) > .005f) {
        mTailRequestedEpoch = mEngine.epoch();
    }
    mWorker.push(in, samples, mEngine.epoch());
    mPreparation.push(in, samples, mEngine.epoch());
    const int written = mEngine.process(in, out, samples);
    if (mTailRequestedEpoch != mEngine.epoch() && mEngine.tailFrames() &&
        mEngine.plan().valid && std::abs(mEngine.plan().speedA - 1.0f) > .005f &&
        mPreparation.requestStretch(mEngine.plan().speedA, mEngine.epoch()))
        mTailRequestedEpoch = mEngine.epoch();
    const auto finished = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    mMaxProcessUs = std::max<int64_t>(mMaxProcessUs, finished - now);
    return written;
}
} // namespace bridge
