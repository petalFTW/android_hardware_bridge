#!/usr/bin/env python3
"""Generate an independent 48 kHz pipeline reference.

Usage: generate-beatnet-48k.py UPSTREAM_DIR FIXTURE_DIR
Requires NumPy, SciPy, torch, madmom and the upstream BeatNet Python package.
Reads golden_audio_48k.bin; writes golden_acts_48k.bin. No C++ output is used.
"""
import collections
import collections.abc
import importlib.util
from pathlib import Path
import sys

import numpy as np
import torch
from scipy.signal import firwin, resample_poly

# Compatibility with the pinned upstream madmom version.
collections.MutableSequence = collections.abc.MutableSequence
np.float = float
np.int = int
np.complex = complex


def main():
    upstream, fixtures = map(Path, sys.argv[1:])
    torch.set_num_threads(1)

    def module(name):
        spec = importlib.util.spec_from_file_location(name, upstream / f"{name}.py")
        result = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(result)
        return result

    audio = np.fromfile(fixtures / "golden_audio_48k.bin", dtype="<f4")
    # 128 input-rate taps, cutoff at output Nyquist. SciPy constructs and runs
    # the high-rate FIR independently of the C++ phase-table implementation.
    kernel = firwin(2 * 64 * 147 + 1, 1 / 320, window="blackman")
    mono = resample_poly(audio.astype(np.float64), 147, 320, window=kernel)
    frontend = module("log_spect").LOG_SPECT(
        sample_rate=22050, win_length=1411, hop_size=441, n_bands=[24], mode="online")
    features = np.ascontiguousarray(frontend.process_audio(mono.astype(np.float32)).T)
    net = module("model").BDA(272, 150, 2, "cpu").eval()
    net.load_state_dict(torch.load(upstream / "model_1_weights.pt",
                                   map_location="cpu", weights_only=True))
    with torch.inference_mode():
        logits = net(torch.from_numpy(features).unsqueeze(0))[0].T.numpy()
    logits.astype("<f4").tofile(fixtures / "golden_acts_48k.bin")
    print(f"48k reference: {len(logits)} frames")


if __name__ == "__main__":
    main()
