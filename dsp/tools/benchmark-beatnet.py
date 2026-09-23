#!/usr/bin/env python3
"""Benchmark a separately downloaded BeatNet model. Does not fetch or ship weights.

Run with: python benchmark-beatnet.py /path/to/upstream/model.py /path/to/model_1_weights.pt
Requires host-only torch/numpy. This measures the activation network, NOT musical
accuracy or the cost of its feature extractor/particle filter/Android runtime.
Author model: https://github.com/mjhydri/BeatNet (CC-BY-4.0).
"""
import hashlib
import importlib.util
import json
import pathlib
import statistics
import sys
import time
import torch

torch.set_num_threads(1)
model_path, weights = map(pathlib.Path, sys.argv[1:3])
spec = importlib.util.spec_from_file_location('beatnet_upstream', model_path)
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)
model = module.BDA(272, 150, 2, 'cpu').eval()
model.load_state_dict(torch.load(weights, map_location='cpu', weights_only=True))
samples = []
with torch.inference_mode():
    x = torch.zeros(1, 1, 272)
    for i in range(2200):
        start = time.perf_counter_ns()
        y = model(x)
        if i >= 200:
            samples.append((time.perf_counter_ns() - start) / 1000)
    assert torch.isfinite(y).all()
print(json.dumps({
    'weights_sha256': hashlib.sha256(weights.read_bytes()).hexdigest(),
    'weights_bytes': weights.stat().st_size,
    'parameters': sum(p.numel() for p in model.parameters()),
    'host_single_thread_activation_us': {
        'median': statistics.median(samples),
        'p95': sorted(samples)[int(len(samples) * .95)],
        'p99': sorted(samples)[int(len(samples) * .99)],
        'max': max(samples)},
    'feature_step_ms': 20,
    'includes_feature_extractor': False,
    'includes_particle_filter': False,
    'android_benchmark': False,
    'quality_benchmark': False
}, indent=2))
