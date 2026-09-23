#!/usr/bin/env python3
"""Generated-audio smoke comparison, not evidence of general music quality.

Args: upstream directory, analyze-pcm binary. Downloads are separate; never runs
inside BridgeFX. BeatNet author sources/weights: https://github.com/mjhydri/BeatNet
(CC-BY-4.0). Uses its documented 272-bin feature settings and author PF decoder.
"""
import collections
import collections.abc
import importlib.util
import json
import os
import pathlib
import subprocess
import sys
import tempfile
import time
import numpy as np
import torch
# Compatibility aliases for host-only madmom 0.16.1 / author PF on NumPy 2.x.
collections.MutableSequence = collections.abc.MutableSequence
np.float, np.int, np.complex, np.in1d = float, int, complex, np.isin
os.environ['MPLBACKEND'] = 'Agg'
from madmom.audio.signal import FramedSignalProcessor, Signal
from madmom.audio.stft import ShortTimeFourierTransformProcessor
from madmom.audio.spectrogram import (FilteredSpectrogramProcessor,
    LogarithmicSpectrogramProcessor, SpectrogramDifferenceProcessor)
from madmom.processors import SequentialProcessor

def load(path):
    spec = importlib.util.spec_from_file_location(path.stem, path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod

root = pathlib.Path(sys.argv[1])
net, pf = load(root / 'model.py'), load(root / 'particle_filtering_cascade.py')
torch.set_num_threads(1)
rate, duration = 22050, 20
results = []
for bpm, music in [(90, False), (120, False), (100, True), (150, True)]:
    rng = np.random.default_rng(123)
    t = np.arange(rate * duration) / rate
    audio = np.zeros(len(t), np.float32)
    beats = np.arange(.5, duration, 60 / bpm)
    for j, onset in enumerate(beats):
        start = int(onset * rate)
        n = min(int(rate * .18), len(audio) - start)
        local = np.arange(n) / rate
        # Alternating synthesized kick/snare with a known beat grid.
        hit = .35 * np.exp(-local * 30) * np.sin(2 * np.pi * (60 * local + 2 * (1-np.exp(-30*local))))
        if j % 2: hit += .18 * rng.standard_normal(n) * np.exp(-local * 35)
        audio[start:start+n] += hit.astype(np.float32)
    if music:
        for hz in [220, 277.18, 329.63]:
            audio += (.025 * np.sin(2*np.pi*hz*t)).astype(np.float32)
        for onset in np.arange(.5, duration, 30 / bpm):
            start = int(onset * rate); n = min(int(.04 * rate), len(audio)-start)
            audio[start:start+n] += (.05 * rng.standard_normal(n) * np.exp(-np.arange(n)/rate*100)).astype(np.float32)
    with tempfile.NamedTemporaryFile(suffix='.f32') as f:
        audio.tofile(f); f.flush()
        baseline = json.loads(subprocess.check_output([sys.argv[2], str(rate), f.name]))
    features = SequentialProcessor([
        FramedSignalProcessor(frame_size=int(.064*rate), hop_size=441),
        ShortTimeFourierTransformProcessor(),
        FilteredSpectrogramProcessor(num_bands=24, fmin=30, fmax=17000, norm_filters=True),
        LogarithmicSpectrogramProcessor(mul=1, add=1),
        SpectrogramDifferenceProcessor(diff_ratio=.5, positive_diffs=True, stack_diffs=np.hstack)])
    start = time.perf_counter()
    x = features(Signal(audio, sample_rate=rate)).astype(np.float32)
    feature_seconds = time.perf_counter() - start
    assert x.shape[1] == 272, x.shape
    model = net.BDA(272, 150, 2, 'cpu').eval()
    model.load_state_dict(torch.load(root/'model_1_weights.pt', map_location='cpu', weights_only=True))
    start = time.perf_counter()
    with torch.inference_mode():
        prediction = torch.softmax(model(torch.from_numpy(x).unsqueeze(0))[0], dim=0)[:2].T.numpy()
    network_seconds = time.perf_counter() - start
    np.random.seed(123); pf.rng = np.random.default_rng(123)
    decoder = pf.particle_filter_cascade(beats_per_bar=[], fps=50, plot=[], mode='online')
    start = time.perf_counter()
    decoded = decoder.process(prediction)
    decoder_seconds = time.perf_counter() - start
    times = np.asarray(decoded)[:, 0] if len(decoded) else np.array([])
    times = times[times >= 4]
    refs = beats[beats >= 4]
    unmatched = list(refs); matches = 0
    for event in times:
        if unmatched:
            nearest = min(range(len(unmatched)), key=lambda i: abs(unmatched[i] - event))
            if abs(unmatched[nearest] - event) <= .07:
                matches += 1; unmatched.pop(nearest)
    f1 = 2 * matches / max(1, len(times) + len(refs))
    estimated = float(60 / np.median(np.diff(times))) if len(times) > 1 else 0
    results.append(dict(reference_bpm=bpm, generated_music=music, baseline=baseline,
        beatnet_bpm=estimated, beatnet_f1_70ms_after_4s=f1,
        feature_seconds=feature_seconds, network_seconds=network_seconds,
        particle_filter_seconds=decoder_seconds, audio_seconds=duration))
print(json.dumps({'scope':'generated smoke tests only; no target-device or listening claims',
                  'results':results}, indent=2))
