# Beat tracking evaluation — 2026-09-14

Decision: keep deterministic analysis as the production default for this iteration. BeatNet is a credible optional next experiment, but these results do not justify shipping its Python inference pipeline or claiming universally better transitions.

Evaluated the author's BeatNet model 1 at revision `81cedd4beeb7235262db80969a0c9ce9a48a0ed4`, using its pretrained weights, documented feature settings and particle-filter decoder. The network has 402,325 parameters; the downloaded weights are 1,612,179 bytes. SHA-256 and host measurements are in `beatnet-network-host.json`.

Single-thread host, one 20-ms feature frame per network call: median 663 microseconds; p99 807 microseconds. This excludes feature extraction, decoding, runtime memory and Android conversion. It is not a phone benchmark. A separate batch smoke evaluation includes feature extraction and the author's particle filter; the latter took approximately 2.9–7.2 seconds per 20 seconds of generated audio on this host while the Android build was running.

Four deterministic, synthesized 20-second examples were used; no streaming-service audio was downloaded or used for training. Two contain alternating kick/snare synthesis and two add chords and eighth-note noise hats. They have known beat grids. Network state resets per example. Beat F1 uses one-to-one matches within 70 ms after a four-second warmup. BeatNet's original online feature settings were used; batch processing of features/network does not establish end-to-end causal latency.

| Reference BPM | Existing analyzer BPM | BeatNet median detected BPM | BeatNet beat F1 |
| --- | --- | --- | --- |
| 90, percussion | 89 | 44.8 | 0.737 |
| 120, percussion | 60 | 120 | 1.000 |
| 100, chords + percussion | 99 | 100 | 1.000 |
| 150, chords + percussion | 76 | 75 | 0.545 |

The comparison demonstrates tempo-octave ambiguity in both systems and a useful improvement on one fixture. Existing analyzer confidence is a correlation score, not a calibrated probability. The four synthetic fixtures are not a genre benchmark or a listening study. Full results are in `beatnet-generated-smoke.json`.

No model or new inference dependency is included in the Android product. The next ML gate is a rights-cleared, varied music corpus; on-phone full-pipeline latency/CPU/battery measurements; and blinded listening comparisons. Export and quantization must preserve recurrent state and preprocessing behavior. A lighter decoder may matter more than reducing the already-small network.

Reproduction tools: `dsp/tools/benchmark-beatnet.py`, `dsp/tools/evaluate-beatnet.py`, and `dsp/tools/analyze-pcm.cpp`. These accept a separately downloaded/pinned upstream checkout and weights. The host-only environment used torch, numpy, scipy, madmom, matplotlib and compatibility aliases for old madmom APIs; it is not a deployable mobile stack.

Sources: [BeatNet author repository](https://github.com/mjhydri/BeatNet), [model at evaluated revision](https://github.com/mjhydri/BeatNet/blob/81cedd4beeb7235262db80969a0c9ce9a48a0ed4/src/BeatNet/model.py), [repository license (CC BY 4.0)](https://github.com/mjhydri/BeatNet/blob/81cedd4beeb7235262db80969a0c9ce9a48a0ed4/LICENSE), [BeatNet paper](https://arxiv.org/abs/2108.03576).

DJtransGAN remains the next research topic requested by the user, after this implementation. Its two-track/cue-point inference requirement remains distinct from live, one-stream universal playback. [Author implementation](https://github.com/ChenPaulYu/DJtransGAN).
