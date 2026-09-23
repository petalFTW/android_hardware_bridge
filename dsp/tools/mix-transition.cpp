/* SPDX-License-Identifier: Apache-2.0
 * Offline transition harness. Renders one BridgeEngine transition between two
 * tracks and reports per-band output levels over time, so EQ-mix changes can be
 * compared (and A/B'd across characters) before they reach the phone.
 *
 * Inputs are raw little-endian float32 interleaved PCM. Pass `--demo` to use a
 * built-in synthetic pair instead of files.
 *
 * Usage:
 *   mix-transition <outgoing.f32> <incoming.f32> <rate> <channels> <out.f32>
 *                  [style] [fade_ms] [bpm] [outgoing_seconds]
 *   mix-transition --demo <rate> <channels> <out.f32> [style] [fade_ms] [bpm]
 *
 * style: 0 Clean/Blend, 1 Reverb/EchoOut, 2 Stutter/BassSwap
 */
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "Analyzer.h"
#include "BridgeEngine.h"

namespace {
std::vector<float> loadRaw(const char* path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) { std::fprintf(stderr, "cannot open %s\n", path); std::exit(2); }
    const size_t bytes = static_cast<size_t>(f.tellg());
    f.seekg(0);
    std::vector<float> v(bytes / sizeof(float));
    f.read(reinterpret_cast<char*>(v.data()), static_cast<std::streamsize>(bytes));
    return v;
}
void writeRaw(const char* path, const std::vector<float>& v) {
    std::ofstream f(path, std::ios::binary);
    f.write(reinterpret_cast<const char*>(v.data()),
            static_cast<std::streamsize>(v.size() * sizeof(float)));
}
// Synthetic pair: outgoing is a low + mid, incoming a different low + high, so
// the sub swap and the high trade are visible in the band levels.
std::vector<float> demo(int rate, int channels, bool incoming, int seconds) {
    std::vector<float> v(static_cast<size_t>(rate) * seconds * channels);
    const double f1 = incoming ? 330.0 : 220.0;
    const double f2 = incoming ? 6000.0 : 3000.0;
    const double f3 = incoming ? 60.0 : 50.0;
    for (int i = 0; i < rate * seconds; ++i) {
        const double t = static_cast<double>(i) / rate;
        const float s = static_cast<float>(0.20 * std::sin(2 * M_PI * f1 * t)
                                         + 0.15 * std::sin(2 * M_PI * f2 * t)
                                         + 0.25 * std::sin(2 * M_PI * f3 * t));
        for (int c = 0; c < channels; ++c) v[static_cast<size_t>(i) * channels + c] = s;
    }
    return v;
}
bridge::MusicalAnalysis analyse(const std::vector<float>& pcm, int rate, int channels,
                                int forcedBpm) {
    bridge::Analyzer an(rate, channels);
    an.process(pcm.data(), static_cast<int>(pcm.size()));
    bridge::MusicalAnalysis a = an.analysis();
    if (forcedBpm > 0) {
        a.bpm = forcedBpm;
        a.tempoConfidence = 0.9f;
        a.beatPeriodSamples = rate * 60 / forcedBpm;
        a.samplesToNextBeat = a.beatPeriodSamples;
        a.samplesToNextDownbeat = a.beatPeriodSamples * 4;
    }
    return a;
}
} // namespace

int main(int argc, char** argv) {
    const bool demoMode = argc > 1 && std::strcmp(argv[1], "--demo") == 0;
    if ((!demoMode && argc < 6) || (demoMode && argc < 5)) {
        std::fprintf(stderr, "usage: %s <out.f32> <in.f32> <rate> <ch> <out.f32>"
                             " [style] [fade_ms] [bpm] [seconds]\n"
                             "       %s --demo <rate> <ch> <out.f32>"
                             " [style] [fade_ms] [bpm]\n", argv[0], argv[0]);
        return 2;
    }
    const int argi = demoMode ? 5 : 6;
    const int rate = std::atoi(argv[demoMode ? 2 : 3]);
    const int channels = std::atoi(argv[demoMode ? 3 : 4]);
    const char* outPath = argv[demoMode ? 4 : 5];
    const int style = argc > argi ? std::atoi(argv[argi]) : 0;
    const int fadeMs = argc > argi + 1 ? std::atoi(argv[argi + 1]) : 8000;
    const int bpm = argc > argi + 2 ? std::atoi(argv[argi + 2]) : 120;
    const int seconds = argc > argi + 3 ? std::atoi(argv[argi + 3]) : 4;

    std::vector<float> outgoing, incoming;
    if (demoMode) {
        outgoing = demo(rate, channels, false, seconds);
        incoming = demo(rate, channels, true, seconds);
    } else {
        outgoing = loadRaw(argv[1]);
        incoming = loadRaw(argv[2]);
    }

    bridge::BridgeEngine engine(rate, channels);
    engine.enable();
    engine.setStyle(style);
    engine.setFadeMs(fadeMs);
    engine.setAnalysis(analyse(outgoing, rate, channels, bpm));
    engine.setIncomingProfile(analyse(incoming, rate, channels, bpm));

    std::vector<float> input, output, rendered;
    long long processed = 0;
    auto pump = [&](const std::vector<float>& pcm) {
        const int chunk = 480 * channels;
        for (size_t i = 0; i < pcm.size(); i += chunk) {
            const int n = static_cast<int>(std::min<size_t>(chunk, pcm.size() - i));
            input.assign(pcm.begin() + i, pcm.begin() + i + n);
            output.assign(n, 0.0f);
            engine.process(input.data(), output.data(), n);
            rendered.insert(rendered.end(), output.begin(), output.end());
            processed += n / channels;
        }
    };

    std::printf("style=%d fade_ms=%d bpm=%d\n", style, fadeMs, bpm);
    std::printf("t,sub,low,mid,high,state,fallback\n");
    auto report = [&]() {
        int32_t d[16] = {};
        engine.getDiagnostics(d, 16);
        std::printf("%lld,%d,%d,%d,%d,%d,%d\n",
                    processed, d[12] / 10, d[13] / 10, d[14] / 10, d[15] / 10,
                    d[1], d[4]);
    };

    // Split the outgoing half a second before its end so the transition has
    // something to loop, then hand the rest of the file to the incoming track.
    const size_t split = outgoing.size() > static_cast<size_t>(rate) * channels
            ? outgoing.size() - static_cast<size_t>(rate) * channels : outgoing.size() / 2;
    std::vector<float> first(outgoing.begin(), outgoing.begin() + split);
    std::vector<float> tailPart(outgoing.begin() + split, outgoing.end());
    pump(first);
    engine.boundary(0);
    report();
    pump(tailPart);
    report();
    pump(incoming);
    report();
    writeRaw(outPath, rendered);
    std::fprintf(stderr, "wrote %s (%lld frames)\n", outPath, processed);
    return 0;
}
