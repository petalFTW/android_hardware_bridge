/*
 * BeatNet — streaming beat/downbeat activation front-end + CRNN.
 * SPDX-License-Identifier: Apache-2.0
 *
 * Port of the author's model 1 (https://github.com/mjhydri/BeatNet, CC-BY-4.0):
 * a 136-band log-filterbank spectrogram plus its positive 1-frame difference
 * (272 features at 20 ms) feeding a conv/linear/2-layer-LSTM/linear network.
 * Weights and the filterbank are supplied as a packed float blob; no external
 * ML runtime is required. This reproduces the author's feature and activation
 * maths, verified against madmom/PyTorch goldens on the host.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace bridge {

class BeatNet {
  public:
    static constexpr int kSampleRate = 22050;
    static constexpr int kWindow = 1411;   // 64 ms
    static constexpr int kHop = 441;       // 20 ms
    static constexpr int kBins = 705;      // 1411-point real FFT, Nyquist dropped
    static constexpr int kBands = 136;
    static constexpr int kFeatureDim = 272; // 136 log bands + 136 positive diffs
    static constexpr int kHidden = 150;

    // `blob` packs float32 constants in the fixed order produced by
    // dsp/tools/pack-beatnet.py. Returns false on a truncated blob.
    bool init(const void* blob, size_t bytes);
    // Same, but borrows the caller's storage (must outlive this instance);
    // used for the build-time embedded blob so it is not copied.
    bool initStatic(const void* blob, size_t bytes);
    // Load the model packed into the library at build time (beatnet.bin).
    bool initEmbedded();
    void reset();

    // Mono audio at 22050 Hz. Returns the number of frames emitted by this call.
    int process(const float* mono, int samples);

    int frameCount() const { return mFrames; }
    const std::vector<float>& beatActivation() const { return mBeat; }
    const std::vector<float>& downbeatActivation() const { return mDown; }
    const std::vector<float>& features() const { return mFeatures; }
    const std::vector<float>& logits() const { return mAllLogits; }
    // Copy activations for frames [fromFrame, frameCount()) (bounded history).
    void copyActivations(int fromFrame, std::vector<float>& beat,
                         std::vector<float>& down) const;

    // Latest frame (for diagnostics/tests).
    const float* lastFeature() const {
        return mFeatures.empty() ? nullptr : mFeatures.data() + mFeatures.size() - kFeatureDim;
    }
    const float* lastLogits() const { return mLogits.data(); }

  private:
    bool setup(const float* base, size_t floats);
    void emitFrame(int t);
    void appendBounded(std::vector<float>& v, size_t& base, size_t cap,
                       const float* data, size_t n);
    void frameSpectrum(int startIndex, float* magOut) const;
    // Radix-2 complex FFT (size power of two), and Bluestein for 1411.
    void fft(std::vector<float>& re, std::vector<float>& im) const;
    void bluestein(const std::vector<float>& signal, float* magOut) const;

    std::vector<float> mBlob;
    const float* mFilters = nullptr;  // 705 * 136
    const float* mConvW = nullptr;    // 2 * 10
    const float* mConvB = nullptr;    // 2
    const float* mL0W = nullptr;      // 150 * 262
    const float* mL0B = nullptr;      // 150
    const float* mWih[2] = {nullptr, nullptr};
    const float* mWhh[2] = {nullptr, nullptr};
    const float* mbih[2] = {nullptr, nullptr};
    const float* mbhh[2] = {nullptr, nullptr};
    const float* mLinW = nullptr;     // 3 * 150
    const float* mLinB = nullptr;     // 3

    std::vector<float> mWindow;       // Hann(1411)
    // Bluestein constants (M = 4096)
    std::vector<float> mChirpRe, mChirpIm;   // w[n] = exp(-i pi n^2 / N)
    std::vector<float> mKernelRe, mKernelIm; // FFT(B)

    std::vector<float> mBuffer;       // 705 zero-pad prefix + pending input
    size_t mBufferBase = 0;           // buffer index of the mNextFrame*hop origin
    int mNextFrame = 0;
    int mFrames = 0;
    float mPrevLog[136] = {0};

    std::vector<float> mPooled;       // 262 scratch
    std::vector<float> mH0, mC0, mH1, mC1;
    std::vector<float> mFeatures;     // bounded per-frame 272 (test/diagnostics)
    std::vector<float> mLogits;       // latest 3
    std::vector<float> mAllLogits;    // bounded per-frame 3 (test/diagnostics)
    std::vector<float> mBeat, mDown;  // bounded activation history
    size_t mFeatureBase = 0, mActBase = 0, mLogitBase = 0;
    static constexpr size_t kFeatureHistory = 1024;
    static constexpr size_t kActivationHistory = 4096;
};

} // namespace bridge
