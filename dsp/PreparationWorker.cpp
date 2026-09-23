/* SPDX-License-Identifier: Apache-2.0 */
#include "PreparationWorker.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace bridge {
PreparationWorker::PreparationWorker(int rate, int channels)
    : mRate(rate), mChannels(channels), mHistory(rate, channels), mStretch(rate, channels),
      mOriginal(static_cast<size_t>(rate) * channels * 4),
      mStretched((static_cast<size_t>(rate) * 4300 / 1000 + 64) * channels),
      mThread(&PreparationWorker::run, this) {}
PreparationWorker::~PreparationWorker() { mStop.store(true); mThread.join(); }
PreparationWorker::Packet* PreparationWorker::writable() {
    const size_t w = mWrite.load(std::memory_order_relaxed);
    if (w - mRead.load(std::memory_order_acquire) >= kPackets) {
        mDropped.fetch_add(1); return nullptr;
    }
    return &mQueue[w % kPackets];
}
void PreparationWorker::publish() { mWrite.fetch_add(1, std::memory_order_release); }
void PreparationWorker::push(const float* in, int samples, uint32_t epoch) {
    const int64_t first = mInputFrame;
    mInputFrame += samples / mChannels;
    for (int f = 0; f < samples / mChannels;) {
        auto* p = writable(); if (!p) return;
        p->kind = 0; p->epoch = epoch; p->firstFrame = first + f;
        p->frames = std::min<int>(kFrames, samples / mChannels - f);
        std::memcpy(p->data.data(), in + f * mChannels, p->frames * mChannels * sizeof(float));
        f += p->frames; publish();
    }
}
bool PreparationWorker::request(int age, int fade, int style, MusicalAnalysis a,
                                MusicalAnalysis b, uint32_t epoch) {
    auto* p = writable(); if (!p) return false;
    p->kind = 1; p->epoch = epoch; p->firstFrame = mInputFrame;
    p->age = age; p->fade = fade; p->style = style; p->outgoing = a; p->incoming = b;
    publish(); return true;
}
bool PreparationWorker::requestStretch(float speed, uint32_t epoch) {
    auto* p = writable(); if (!p) return false;
    p->kind = 2; p->epoch = epoch; p->speed = speed; publish(); return true;
}
bool PreparationWorker::install(BridgeEngine& engine) {
    const int ready = mReady.load(std::memory_order_acquire);
    if (!ready) return false;
    if (ready == 1) engine.adoptPrepared(mHistory, mResultEpoch);
    if (mStretchedFrames) engine.adoptStretched(mStretched, mStretchedFrames, mResultEpoch);
    mReady.store(0, std::memory_order_release);
    return true;
}
void PreparationWorker::stretch(float speed) {
    mStretch.reset(); mStretch.setPitch(1); mStretch.setSpeed(std::clamp(speed, .94f, 1.06f));
    mStretchedFrames = 0;
    const size_t capacity = mStretched.size() / mChannels;
    for (size_t f = 0; f < mOriginalFrames;) {
        const size_t n = std::min<size_t>(2048, mOriginalFrames - f);
        mStretch.write(mOriginal.data() + f * mChannels, n); f += n;
        mStretchedFrames += mStretch.read(mStretched.data() + mStretchedFrames * mChannels,
                capacity - mStretchedFrames);
    }
    mStretch.flush();
    mStretchedFrames += mStretch.read(mStretched.data() + mStretchedFrames * mChannels,
            capacity - mStretchedFrames);
}
void PreparationWorker::run() {
    mHistory.enable();
    int64_t expectedFrame = 0;
    uint32_t historyEpoch = 0;
    while (!mStop.load()) {
        const size_t r = mRead.load(std::memory_order_relaxed);
        if (mReady.load(std::memory_order_acquire) || r == mWrite.load(std::memory_order_acquire)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2)); continue;
        }
        const auto& p = mQueue[r % kPackets];
        int ready = 0;
        if (p.kind == 0) {
            if (p.firstFrame != expectedFrame || p.epoch != historyEpoch) mHistory.resync();
            historyEpoch = p.epoch; expectedFrame = p.firstFrame + p.frames;
            mHistory.record(p.data.data(), p.frames * mChannels);
        } else if (p.kind == 1) {
            if (expectedFrame != p.firstFrame) mHistory.resync();
            expectedFrame = p.firstFrame; historyEpoch = p.epoch;
            mHistory.setAnalysis(p.outgoing); mHistory.setIncomingProfile(p.incoming);
            mHistory.setFadeMs(p.fade); mHistory.setStyle(p.style);
            mHistory.boundary(p.age, p.epoch);
            mOriginalFrames = std::min(mHistory.tailFrames(), mOriginal.size() / mChannels);
            std::memcpy(mOriginal.data(), mHistory.tail(), mOriginalFrames * mChannels * sizeof(float));
            mResultEpoch = p.epoch; mStretchedFrames = 0;
            if (mOriginalFrames && std::abs(mHistory.plan().speedA - 1) > .005f)
                stretch(mHistory.plan().speedA);
            ready = 1;
        } else if (p.epoch == mResultEpoch && mOriginalFrames) {
            stretch(p.speed); ready = 2;
        }
        mRead.store(r + 1, std::memory_order_release);
        if (ready) mReady.store(ready, std::memory_order_release);
    }
}
} // namespace bridge
