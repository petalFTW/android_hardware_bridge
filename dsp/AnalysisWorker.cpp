/* SPDX-License-Identifier: Apache-2.0 */
#include "AnalysisWorker.h"
#include "AnalysisTiming.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>
#include "beatnet/BeatDecoder.h"
#include "beatnet/BeatNet.h"
#include "beatnet/Resampler.h"
#include "beatnet/InputLevel.h"
namespace bridge {
AnalysisWorker::AnalysisWorker(int rate, int channels)
    : mRate(rate), mChannels(channels), mThread(&AnalysisWorker::run, this) {}
AnalysisWorker::~AnalysisWorker() { mStop.store(true); mThread.join(); }
void AnalysisWorker::push(const float* in, int samples, uint32_t epoch) {
    const int64_t firstFrame = mInputFrame.fetch_add(samples / mChannels);
    for (int f = 0; f < samples / mChannels;) {
        const size_t w = mWrite.load(std::memory_order_relaxed);
        if (w - mRead.load(std::memory_order_acquire) >= kPackets) {
            mDropped.fetch_add(1); return;
        }
        auto& p = mQueue[w % kPackets];
        p.frames = std::min(static_cast<int>(kFrames), samples / mChannels - f);
        p.epoch = epoch;
        p.firstFrame = firstFrame + f;
        for (int j = 0; j < p.frames; ++j) {
            float s = 0;
            for (int c = 0; c < mChannels; ++c) {
                const float v = in[(f + j) * mChannels + c];
                if (std::isfinite(v)) s += std::clamp(v, -8.0f, 8.0f);
            }
            p.data[j] = s / mChannels;
        }
        f += p.frames;
        mWrite.store(w + 1, std::memory_order_release);
    }
}
MusicalAnalysis AnalysisWorker::latest(uint32_t epoch) const {
    MusicalAnalysis a;
    const auto seq = mSequence.load(std::memory_order_acquire);
    if ((seq & 1) || mResultEpoch.load() != epoch) return a;
    a.bpm = mResult[0].load();
    a.loudnessRms = mResult[1].load() / 1e6f;
    a.tempoConfidence = mResult[2].load() / 1000.0f;
    a.keyPitchClass = mResult[3].load();
    a.keyConfidence = mResult[4].load() / 1000.0f;
    a.camelot = mResult[5].load();
    a.camelotMinor = mResult[6].load();
    a.beatPeriodSamples = mResult[7].load();
    a.samplesToNextBeat = mResult[8].load();
    a.downbeatEveryBeats = mResult[9].load();
    a.samplesToNextDownbeat = mResult[10].load();
    a.beatConfidence = mResult[11].load() / 1000.0f;
    a.sustainedMidrange = mResult[12].load() / 1000.0f;
    const int64_t frame = mResultFrame.load();
    if (mSequence.load(std::memory_order_acquire) != seq) return MusicalAnalysis{};
    return advanceAnalysis(a, frame, mInputFrame.load(), mRate);
}
void AnalysisWorker::run() {
    Analyzer analyzer(mRate, 1);
    BeatNet beatnet;
    Resampler resampler;
    BeatDecoder decoder;
    InputLevel inputLevel;
    std::vector<float> resampled, newBeat, newDown, normalized;
    const bool beatnetReady = beatnet.initEmbedded();
    resampler.init(mRate, BeatNet::kSampleRate);
    int decodedFrames = 0;
    uint32_t epoch = 0;
    int64_t originFrame = 0, expectedFrame = -1;
    while (!mStop.load()) {
        const size_t r = mRead.load(std::memory_order_relaxed);
        if (r == mWrite.load(std::memory_order_acquire)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }
        const auto& p = mQueue[r % kPackets];
        if (p.epoch != epoch || p.firstFrame != expectedFrame) {
            analyzer.reset(); epoch = p.epoch;
            beatnet.reset(); resampler.reset(); decoder.reset(); decodedFrames = 0;
            inputLevel.reset();
            originFrame = p.firstFrame;
        }
        expectedFrame = p.firstFrame + p.frames;
        analyzer.process(p.data.data(), p.frames);
        if (beatnetReady) {
            resampled.clear();
            inputLevel.process(p.data.data(), p.frames, mRate, normalized);
            resampler.process(normalized.data(), p.frames, resampled);
            beatnet.process(resampled.data(), static_cast<int>(resampled.size()));
            beatnet.copyActivations(decodedFrames, newBeat, newDown);
            for (size_t i = 0; i < newBeat.size(); ++i)
                decoder.push(newBeat[i], newDown[i], mRate);
            decodedFrames = beatnet.frameCount();
        }
        const auto& a = analyzer.analysis();
        // BeatNet supplies the beat grid when it is confident; the Analyzer's
        // autocorrelation tempo remains the fallback.
        int bpm = a.bpm;
        int period = a.beatPeriodSamples;
        int nextBeat = a.samplesToNextBeat;
        float confidence = std::clamp(a.tempoConfidence, 0.0f, 1.0f);
        if (decoder.confident()) {
            bpm = decoder.bpm();
            period = decoder.beatPeriodSamples();
            nextBeat = decoder.samplesToNextBeat();
            confidence = decoder.confidence();
        }
        mSequence.fetch_add(1);
        mResultEpoch.store(epoch);
        // Decoder phases refer to the last activation's frontend time. Mapping
        // that time into the original PCM timeline accounts for resampler
        // buffering, partial feature frames and the worker's queued input.
        const int64_t referenceFrame = decoder.confident()
                ? originFrame + static_cast<int64_t>(std::llround(
                    (decodedFrames - 1 + BeatDecoder::kLookaheadFrames) *
                    BeatDecoder::kFrameSeconds * mRate))
                : expectedFrame;
        mResultFrame.store(referenceFrame);
        const int32_t v[] = {bpm, static_cast<int32_t>(a.loudnessRms * 1e6f),
            static_cast<int32_t>(confidence * 1000),
            a.keyPitchClass, static_cast<int32_t>(a.keyConfidence * 1000), a.camelot,
            a.camelotMinor, period, nextBeat,
            decoder.confident() ? decoder.beatsPerBar() : 0,
            decoder.confident() ? decoder.samplesToNextDownbeat() : 0,
            decoder.confident() ? static_cast<int32_t>(decoder.confidence() * 1000) : 0,
            static_cast<int32_t>(a.sustainedMidrange * 1000)};
        for (size_t i = 0; i < mResult.size(); ++i) mResult[i].store(v[i]);
        const int32_t diag[] = {beatnetReady, decodedFrames, decoder.bpm(),
            static_cast<int32_t>(decoder.confidence() * 1000), decoder.beatCount(),
            decoder.beatsPerBar(), static_cast<int32_t>(inputLevel.gain() * 1000),
            decoder.confident()};
        for (size_t i = 0; i < mBeatDiagnostics.size(); ++i) mBeatDiagnostics[i].store(diag[i]);
        mSequence.fetch_add(1, std::memory_order_release);
        mRead.store(r + 1, std::memory_order_release);
    }
}
void AnalysisWorker::beatDiagnostics(int32_t* out, int count) const {
    for (int i = 0; i < std::min(count, static_cast<int>(mBeatDiagnostics.size())); ++i)
        out[i] = mBeatDiagnostics[i].load();
}
} // namespace bridge
