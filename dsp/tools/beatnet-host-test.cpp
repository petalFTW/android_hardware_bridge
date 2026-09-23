/* SPDX-License-Identifier: Apache-2.0
 * Host parity + chain checks for the C++ BeatNet port.
 * Usage: beatnet-host-test <dir>   (dir contains beatnet.bin + golden_*.bin)
 */
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <fstream>
#include <vector>

#include "beatnet/BeatDecoder.h"
#include "beatnet/BeatNet.h"
#include "beatnet/Resampler.h"
#include "beatnet/InputLevel.h"

static std::vector<float> load(const std::string& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) { std::fprintf(stderr, "cannot open %s\n", path.c_str()); std::exit(2); }
    const size_t bytes = static_cast<size_t>(f.tellg());
    if (bytes == 0 || bytes % sizeof(float) != 0) {
        std::fprintf(stderr, "invalid float fixture %s\n", path.c_str());
        std::exit(2);
    }
    f.seekg(0);
    std::vector<float> v(bytes / sizeof(float));
    f.read(reinterpret_cast<char*>(v.data()), static_cast<std::streamsize>(bytes));
    if (!f) { std::fprintf(stderr, "short read %s\n", path.c_str()); std::exit(2); }
    return v;
}

static void padToFrames(bridge::BeatNet& bn, int want) {
    std::vector<float> zeros(441, 0.0f);
    while (bn.frameCount() < want) bn.process(zeros.data(), static_cast<int>(zeros.size()));
}

int main(int argc, char** argv) {
    if (argc != 2) { std::fprintf(stderr, "usage: %s <dir>\n", argv[0]); return 2; }
    const std::string dir = argv[1];
    auto blob = load(dir + "/beatnet.bin");
    auto refFeat = load(dir + "/golden_features.bin");
    auto refActs = load(dir + "/golden_acts.bin");

    // --- 1. Direct 22050 Hz parity -------------------------------------
    auto audio = load(dir + "/golden_audio.bin");
    bridge::BeatNet bn;
    if (!bn.initEmbedded()) { std::fprintf(stderr, "embedded init failed\n"); return 1; }
    bn.process(audio.data(), static_cast<int>(audio.size()));
    const int want = static_cast<int>(refFeat.size()) / bridge::BeatNet::kFeatureDim;
    if (want <= 0 || want > 1024 || refFeat.size() != static_cast<size_t>(want) *
        bridge::BeatNet::kFeatureDim || refActs.size() != static_cast<size_t>(want) * 3)
        return 2;
    padToFrames(bn, want);
    if (bn.features().size() != refFeat.size() || bn.logits().size() != refActs.size())
        return 1;
    double fmax = 0, amax = 0;
    for (size_t i = 0; i < refFeat.size(); ++i) fmax = std::max(fmax, static_cast<double>(std::fabs(bn.features()[i] - refFeat[i])));
    for (size_t i = 0; i < refActs.size(); ++i) amax = std::max(amax, static_cast<double>(std::fabs(bn.logits()[i] - refActs[i])));
    std::printf("22k parity: frames=%d feature_max_abs=%.3e logits_max_abs=%.3e\n", bn.frameCount(), fmax, amax);

    // --- 2. 48 kHz -> 22050 resampled parity ---------------------------
    // Independent SciPy resample_poly + madmom/PyTorch reference using the
    // same 128-tap Blackman filter specification (generate-beatnet-48k.py).
    auto audio48 = load(dir + "/golden_audio_48k.bin");
    auto ref48 = load(dir + "/golden_acts_48k.bin");
    if (ref48.size() != refActs.size()) return 2;
    bridge::BeatNet bn2;
    if (!bn2.init(blob.data(), blob.size() * sizeof(float))) return 1;
    bridge::Resampler rs;
    rs.init(48000, bridge::BeatNet::kSampleRate);
    std::vector<float> mono;
    for (size_t o = 0; o < audio48.size(); o += 1000) {
        mono.clear();
        rs.process(audio48.data() + o, static_cast<int>(std::min<size_t>(1000, audio48.size() - o)), mono);
        bn2.process(mono.data(), static_cast<int>(mono.size()));
    }
    // Supply right-hand context in the input timeline before padding the model.
    // Padding only after resampling discards the filter's pending audio tail.
    const float tail[64] = {};
    mono.clear();
    rs.process(tail, 64, mono);
    bn2.process(mono.data(), static_cast<int>(mono.size()));
    padToFrames(bn2, want);
    if (bn2.beatActivation().size() != static_cast<size_t>(want) ||
        bn2.downbeatActivation().size() != static_cast<size_t>(want)) return 1;
    double pmax = 0, psum = 0;
    {
        const auto& beat = bn2.beatActivation();
        const auto& down = bn2.downbeatActivation();
        for (int f = 0; f < want; ++f) {
            const float l0 = ref48[3 * f], l1 = ref48[3 * f + 1], l2 = ref48[3 * f + 2];
            const float mx = std::max(l0, std::max(l1, l2));
            const float e0 = std::exp(l0 - mx), e1 = std::exp(l1 - mx), e2 = std::exp(l2 - mx);
            const float s = e0 + e1 + e2;
            const double db = std::fabs(beat[f] - e0 / s);
            const double dd = std::fabs(down[f] - e1 / s);
            pmax = std::max(pmax, std::max(db, dd));
            psum += db + dd;
        }
    }
    std::printf("48k parity: frames=%d prob_max_abs=%.3e prob_mean=%.3e\n",
                bn2.frameCount(), pmax, psum / (2.0 * want));

    // --- 3. Full chain on a 120 BPM drum loop (resample + model + decoder)
    auto drums = load(dir + "/golden_drums_48k.bin");
    bridge::BeatNet bn3;
    if (!bn3.init(blob.data(), blob.size() * sizeof(float))) return 1;
    bridge::Resampler rs2;
    rs2.init(48000, bridge::BeatNet::kSampleRate);
    bridge::BeatDecoder dec;
    int decoded = 0;
    std::vector<float> beat, down, out;
    for (size_t o = 0; o < drums.size(); o += 1000) {
        out.clear();
        rs2.process(drums.data() + o, static_cast<int>(std::min<size_t>(1000, drums.size() - o)), out);
        bn3.process(out.data(), static_cast<int>(out.size()));
        bn3.copyActivations(decoded, beat, down);
        for (size_t i = 0; i < beat.size(); ++i) dec.push(beat[i], down[i], 48000);
        decoded = bn3.frameCount();
    }
    std::printf("drums: frames=%d decoder bpm=%d conf=%.2f nextBeat=%d nextDown=%d bar=%d\n",
                bn3.frameCount(), dec.bpm(), dec.confidence(),
                dec.samplesToNextBeat(), dec.samplesToNextDownbeat(), dec.beatsPerBar());

    bool ok = fmax < 5e-4 && amax < 5e-3;
    ok = ok && bn.frameCount() == want;
    ok = ok && pmax < 0.005 && psum / (2.0 * want) < 0.001;
    // The peak-aware decoder must lock to this known grid.
    ok = ok &&
         (std::abs(dec.bpm() - 60) <= 2 || std::abs(dec.bpm() - 120) <= 2) &&
         dec.samplesToNextBeat() > 0;
    ok = ok && dec.confident() && dec.beatsPerBar() == 4;

    // Replay at the post-volume level observed on the phone. Only the model's
    // copy is normalized; this does not modify the audible mixer path.
    bn3.reset(); rs2.reset(); dec.reset(); decoded = 0;
    bridge::InputLevel level;
    std::vector<float> normalized;
    for (auto& sample : drums) sample *= 0.01f;
    for (size_t o = 0; o < drums.size(); o += 1000) {
        const int n = static_cast<int>(std::min<size_t>(1000, drums.size() - o));
        level.process(drums.data() + o, n, 48000, normalized);
        out.clear(); rs2.process(normalized.data(), n, out);
        bn3.process(out.data(), static_cast<int>(out.size()));
        bn3.copyActivations(decoded, beat, down);
        for (size_t i = 0; i < beat.size(); ++i) dec.push(beat[i], down[i], 48000);
        decoded = bn3.frameCount();
    }
    std::printf("quiet drums: bpm=%d conf=%.2f gain=%.1f nextBeat=%d\n",
                dec.bpm(), dec.confidence(), level.gain(), dec.samplesToNextBeat());
    ok = ok && dec.confident() && std::abs(dec.bpm() - 120) <= 2 &&
         dec.samplesToNextBeat() > 0;
    std::printf("%s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
