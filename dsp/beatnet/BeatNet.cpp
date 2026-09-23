/* SPDX-License-Identifier: Apache-2.0 */
#include "BeatNet.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

#include "beatnet/beatnet_blob.h"

namespace bridge {
namespace {
constexpr float kPi = 3.14159265358979323846f;
constexpr int kM = 4096; // Bluestein transform size (>= 2*1411-1)
constexpr float kLog10e = 0.4342944819032518f;
float sig(float x) { return 1.0f / (1.0f + std::exp(-x)); }
float dot(float sum, const float* a, const float* b, int n) {
    int i = 0;
#if defined(__aarch64__)
    float32x4_t v = vdupq_n_f32(0);
    for (; i + 4 <= n; i += 4) v = vfmaq_f32(v, vld1q_f32(a + i), vld1q_f32(b + i));
    sum += vaddvq_f32(v);
#endif
    for (; i < n; ++i) sum += a[i] * b[i];
    return sum;
}
} // namespace

bool BeatNet::init(const void* blob, size_t bytes) {
    const size_t floats = bytes / sizeof(float);
    if (floats < 498205) return false;
    mBlob.assign(static_cast<const float*>(blob),
                 static_cast<const float*>(blob) + floats);
    return setup(mBlob.data(), floats);
}

bool BeatNet::initStatic(const void* blob, size_t bytes) {
    const size_t floats = bytes / sizeof(float);
    if (floats < 498205) return false;
    mBlob.clear(); // borrow the caller's storage; it must outlive this instance
    return setup(static_cast<const float*>(blob), floats);
}

bool BeatNet::setup(const float* base, size_t floats) {
    if (floats < 498205) return false;
    size_t o = 0;
    auto take = [&](size_t n) { const float* p = base + o; o += n; return p; };
    mFilters = take(static_cast<size_t>(kBins) * kBands);
    mConvW = take(20); mConvB = take(2);
    mL0W = take(150 * 262); mL0B = take(150);
    for (int l = 0; l < 2; ++l) {
        mWih[l] = take(600 * 150); mWhh[l] = take(600 * 150);
        mbih[l] = take(600); mbhh[l] = take(600);
    }
    mLinW = take(3 * 150); mLinB = take(3);

    mWindow.resize(kWindow);
    for (int i = 0; i < kWindow; ++i)
        mWindow[i] = 0.5f * (1.0f - std::cos(2.0f * kPi * i / (kWindow - 1)));

    mChirpRe.resize(kWindow);
    mChirpIm.resize(kWindow);
    for (int n = 0; n < kWindow; ++n) {
        const double a = kPi * static_cast<double>(n) * n / kWindow;
        mChirpRe[n] = static_cast<float>(std::cos(a));
        mChirpIm[n] = static_cast<float>(-std::sin(a));
    }
    std::vector<float> kr(kM, 0), ki(kM, 0);
    kr[0] = 1.0f; // conj(w_0) = 1
    for (int n = 1; n < kWindow; ++n) {
        kr[n] = mChirpRe[n]; ki[n] = -mChirpIm[n];
        kr[kM - n] = mChirpRe[n]; ki[kM - n] = -mChirpIm[n];
    }
    fft(kr, ki);
    mKernelRe = kr; mKernelIm = ki;

    mPooled.resize(262);
    reset();
    return true;
}

bool BeatNet::initEmbedded() { return initStatic(kBeatNetBlob, kBeatNetBlobSize); }

void BeatNet::reset() {
    mBuffer.assign(705, 0.0f); // centered framing: 705 samples before t=0
    mBufferBase = 0;
    mNextFrame = 0;
    mFrames = 0;
    std::fill(mPrevLog, mPrevLog + 136, 0.0f);
    mH0.assign(kHidden, 0); mC0.assign(kHidden, 0);
    mH1.assign(kHidden, 0); mC1.assign(kHidden, 0);
    mFeatures.clear();
    mLogits.assign(3, 0.0f);
    mAllLogits.clear();
    mBeat.clear(); mDown.clear();
    mFeatureBase = mActBase = mLogitBase = 0;
}

void BeatNet::fft(std::vector<float>& re, std::vector<float>& im) const {
    const int n = static_cast<int>(re.size());
    for (int i = 1, j = 0; i < n; ++i) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) { std::swap(re[i], re[j]); std::swap(im[i], im[j]); }
    }
    for (int len = 2; len <= n; len <<= 1) {
        const float ang = -2.0f * kPi / len;
        const float wr = std::cos(ang), wi = std::sin(ang);
        for (int i = 0; i < n; i += len) {
            float cwr = 1.0f, cwi = 0.0f;
            for (int j = 0; j < len / 2; ++j) {
                const int a = i + j, b = a + len / 2;
                const float ur = re[a], ui = im[a];
                const float vr = re[b] * cwr - im[b] * cwi;
                const float vi = re[b] * cwi + im[b] * cwr;
                re[a] = ur + vr; im[a] = ui + vi;
                re[b] = ur - vr; im[b] = ui - vi;
                const float nwr = cwr * wr - cwi * wi;
                cwi = cwr * wi + cwi * wr; cwr = nwr;
            }
        }
    }
}

void BeatNet::bluestein(const std::vector<float>& signal, float* magOut) const {
    std::vector<float> are(kM, 0.0f), aim(kM, 0.0f);
    for (int n = 0; n < kWindow; ++n) {
        are[n] = signal[n] * mChirpRe[n];
        aim[n] = signal[n] * mChirpIm[n];
    }
    fft(are, aim);
    for (int k = 0; k < kM; ++k) {
        const float ar = are[k], ai = aim[k];
        are[k] = ar * mKernelRe[k] - ai * mKernelIm[k];
        aim[k] = ar * mKernelIm[k] + ai * mKernelRe[k];
    }
    for (int k = 0; k < kM; ++k) aim[k] = -aim[k]; // conjugate for inverse
    fft(are, aim);
    const float inv = 1.0f / kM;
    for (int k = 0; k < kBins; ++k) {
        const float cr = are[k] * inv;
        const float ci = -aim[k] * inv;
        const float xr = cr * mChirpRe[k] - ci * mChirpIm[k];
        const float xi = cr * mChirpIm[k] + ci * mChirpRe[k];
        magOut[k] = std::sqrt(xr * xr + xi * xi);
    }
}

void BeatNet::frameSpectrum(int startIndex, float* magOut) const {
    std::vector<float> sig(kWindow);
    const size_t off = static_cast<size_t>(startIndex) - mBufferBase;
    for (int i = 0; i < kWindow; ++i) sig[i] = mBuffer[off + i] * mWindow[i];
    bluestein(sig, magOut);
}

void BeatNet::emitFrame(int t) {
    std::vector<float> mag(kBins);
    frameSpectrum(t * kHop, mag.data());

    float feature[kFeatureDim];
    float logv[136];
    for (int b = 0; b < kBands; ++b) {
        float s = 0.0f;
        for (int k = 0; k < kBins; ++k) s += mag[k] * mFilters[k * kBands + b];
        logv[b] = std::log10(1.0f + std::max(0.0f, s));
        feature[b] = logv[b];
    }
    for (int b = 0; b < kBands; ++b) {
        const float d = (t == 0) ? 0.0f : std::max(0.0f, logv[b] - mPrevLog[b]);
        feature[kBands + b] = d;
        mPrevLog[b] = logv[b];
    }

    // conv1 (over the feature axis) + relu + maxpool(2) -> 262
    float conv[2 * 263];
    for (int c = 0; c < 2; ++c) {
        for (int j = 0; j < 263; ++j) {
            float s = mConvB[c];
            for (int k = 0; k < 10; ++k) s += mConvW[c * 10 + k] * feature[j + k];
            conv[c * 263 + j] = std::max(0.0f, s);
        }
        for (int m = 0; m < 131; ++m)
            mPooled[c * 131 + m] = std::max(conv[c * 263 + m * 2], conv[c * 263 + m * 2 + 1]);
    }
    // linear0 -> 150
    float x[kHidden];
    for (int o = 0; o < kHidden; ++o) {
        float s = mL0B[o];
        s = dot(s, mL0W + o * 262, mPooled.data(), 262);
        x[o] = s;
    }
    // lstm layers
    for (int layer = 0; layer < 2; ++layer) {
        std::vector<float>& h = layer ? mH1 : mH0;
        std::vector<float>& c = layer ? mC1 : mC0;
        float g[600];
        for (int r = 0; r < 600; ++r) {
            float s = mbih[layer][r] + mbhh[layer][r];
            s = dot(s, mWih[layer] + r * kHidden, x, kHidden);
            s = dot(s, mWhh[layer] + r * kHidden, h.data(), kHidden);
            g[r] = s;
        }
        float out[kHidden];
        for (int i = 0; i < kHidden; ++i) {
            const float ii = sig(g[i]);
            const float ff = sig(g[kHidden + i]);
            const float gg = std::tanh(g[2 * kHidden + i]);
            const float oo = sig(g[3 * kHidden + i]);
            c[i] = ff * c[i] + ii * gg;
            out[i] = oo * std::tanh(c[i]);
        }
        std::copy(out, out + kHidden, h.begin());
        std::copy(out, out + kHidden, x);
    }
    // linear -> 3 logits, then softmax across the three classes
    float logits[3];
    for (int j = 0; j < 3; ++j) {
        float s = mLinB[j];
        for (int i = 0; i < kHidden; ++i) s += mLinW[j * kHidden + i] * x[i];
        logits[j] = s;
    }
    const float mx = std::max(logits[0], std::max(logits[1], logits[2]));
    float e[3];
    double sum = 0.0;
    for (int j = 0; j < 3; ++j) { e[j] = std::exp(logits[j] - mx); sum += e[j]; }
    mLogits.assign(logits, logits + 3);
    appendBounded(mAllLogits, mLogitBase, kActivationHistory * 3, logits, 3);
    appendBounded(mFeatures, mFeatureBase, kFeatureHistory * kFeatureDim,
                  feature, kFeatureDim);
    const float beat = static_cast<float>(e[0] / sum);
    appendBounded(mBeat, mActBase, kActivationHistory, &beat, 1);
    {
        const float down = static_cast<float>(e[1] / sum);
        // Both histories discard the same frames; advance the shared base once.
        size_t downBase = 0;
        appendBounded(mDown, downBase, kActivationHistory, &down, 1);
    }
    ++mFrames;
}

void BeatNet::appendBounded(std::vector<float>& v, size_t& base, size_t cap,
                            const float* data, size_t n) {
    v.insert(v.end(), data, data + n);
    if (v.size() > cap) {
        const size_t drop = cap / 2;
        v.erase(v.begin(), v.begin() + static_cast<long>(drop));
        base += drop;
    }
}

void BeatNet::copyActivations(int fromFrame, std::vector<float>& beat,
                              std::vector<float>& down) const {
    beat.clear();
    down.clear();
    const size_t start = std::max<size_t>(std::max(0, fromFrame), mActBase);
    const size_t end = mActBase + mBeat.size();
    for (size_t f = start; f < end; ++f) {
        beat.push_back(mBeat[f - mActBase]);
        down.push_back(mDown[f - mActBase]);
    }
}

int BeatNet::process(const float* mono, int samples) {
    if (!mono || samples <= 0) return 0;
    mBuffer.insert(mBuffer.end(), mono, mono + samples);
    int produced = 0;
    while (mBuffer.size() + mBufferBase >=
           static_cast<size_t>(mNextFrame) * kHop + kWindow) {
        emitFrame(mNextFrame);
        ++mNextFrame;
        ++produced;
    }
    // Future frames only need input from mNextFrame * kHop onwards.
    const size_t keepFrom = static_cast<size_t>(mNextFrame) * kHop;
    if (keepFrom > mBufferBase) {
        mBuffer.erase(mBuffer.begin(),
                      mBuffer.begin() + static_cast<long>(keepFrom - mBufferBase));
        mBufferBase = keepFrom;
    }
    return produced;
}

} // namespace bridge
