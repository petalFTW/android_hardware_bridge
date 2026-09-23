#!/usr/bin/env python3
"""Pack BeatNet model 1 weights + filterbank into a flat float32 blob and write
host parity goldens. Run against a separately downloaded upstream checkout and
venv (torch, numpy, madmom); neither the weights nor madmom are shipped.

Usage:
  pack-beatnet.py <upstream_dir> <out_dir>
    upstream_dir: contains model.py, model_1_weights.pt, log_spect.py
    out_dir:      dsp/beatnet (writes beatnet.bin + golden_*.bin)

Author model: https://github.com/mjhydri/BeatNet (CC-BY-4.0).
Blob layout (float32, in order):
  filters[705*136], conv1.weight[2*10], conv1.bias[2],
  linear0.weight[150*262], linear0.bias[150],
  {lstm.weight_ih,weight_hh,bias_ih,bias_hh}[600*150,600*150,600,600] x2,
  linear.weight[3*150], linear.bias[3]
"""
import collections
import collections.abc
import importlib.util
import sys

import numpy as np
import torch

collections.MutableSequence = collections.abc.MutableSequence
np.float = float
np.int = int  # noqa: A001
np.complex = complex


def main() -> int:
    upstream, out_dir = sys.argv[1], sys.argv[2]
    sys.path.insert(0, upstream)
    torch.set_num_threads(1)

    spec = importlib.util.spec_from_file_location("m", f"{upstream}/model.py")
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    net = m.BDA(272, 150, 2, "cpu").eval()
    sd = torch.load(f"{upstream}/model_1_weights.pt", map_location="cpu", weights_only=True)
    net.load_state_dict(sd)

    # deterministic 22050 Hz test signal and madmom features
    sr, n = 22050, 22050 * 4
    rng = np.random.default_rng(1234)
    t = np.arange(n) / sr
    audio = (0.2 * np.sin(2 * np.pi * 110 * t) + 0.15 * np.sin(2 * np.pi * 220 * t)
             + 0.1 * np.sin(2 * np.pi * 440 * t)
             + 0.05 * np.sin(2 * np.pi * (300 + 200 * t) * t)
             + 0.02 * rng.standard_normal(n)).astype(np.float32)

    ls_spec = importlib.util.spec_from_file_location("log_spect", f"{upstream}/log_spect.py")
    ls = importlib.util.module_from_spec(ls_spec)
    ls_spec.loader.exec_module(ls)
    proc = ls.LOG_SPECT(sample_rate=sr, win_length=1411, hop_size=441, n_bands=[24], mode="online")
    feats = np.ascontiguousarray(proc.process_audio(audio).T).astype(np.float32)

    from madmom.audio.signal import SignalProcessor, FramedSignalProcessor
    from madmom.audio.stft import ShortTimeFourierTransformProcessor
    from madmom.audio.spectrogram import FilteredSpectrogramProcessor
    sig = SignalProcessor(num_channels=1, win_length=1411, sample_rate=sr)(audio)
    frames = FramedSignalProcessor(frame_size=1411, hop_size=441)(sig)
    stft = ShortTimeFourierTransformProcessor()(frames)
    fb = FilteredSpectrogramProcessor(num_bands=24, fmin=30, fmax=17000, norm_filters=True)(stft)
    filters = np.asarray(fb.filterbank).astype(np.float32)

    with torch.inference_mode():
        acts = net(torch.from_numpy(feats).unsqueeze(0))[0].transpose(0, 1).numpy().astype(np.float32)

    order = ["conv1.weight", "conv1.bias", "linear0.weight", "linear0.bias",
             "lstm.weight_ih_l0", "lstm.weight_hh_l0", "lstm.bias_ih_l0", "lstm.bias_hh_l0",
             "lstm.weight_ih_l1", "lstm.weight_hh_l1", "lstm.bias_ih_l1", "lstm.bias_hh_l1",
             "linear.weight", "linear.bias"]
    parts = [filters.ravel()] + [sd[k].numpy().astype(np.float32).ravel() for k in order]
    blob = np.concatenate(parts).astype("<f4")
    blob.tofile(f"{out_dir}/beatnet.bin")
    audio.astype("<f4").tofile(f"{out_dir}/golden_audio.bin")
    feats.astype("<f4").tofile(f"{out_dir}/golden_features.bin")
    acts.astype("<f4").tofile(f"{out_dir}/golden_acts.bin")
    print(f"blob floats={blob.size} frames={feats.shape[0]}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
