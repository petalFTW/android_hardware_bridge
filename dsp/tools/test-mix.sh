#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# Build the offline transition harness and A/B the three transition characters
# on a synthetic pair. For real tracks, pass raw float32 PCM to mix-transition.
set -euo pipefail
here=$(cd -- "$(dirname -- "$0")" && pwd)
dsp=$(cd -- "$here/.." && pwd)
out=${1:-/tmp/bridgefx-mix}
mkdir -p "$out"
c++ -std=c++17 -O2 -Wall -Wextra -I"$dsp" \
    "$dsp/BridgeEngine.cpp" "$dsp/Planner.cpp" "$dsp/Analyzer.cpp" \
    "$here/mix-transition.cpp" -o "$out/mix-transition"
for style in 0 1 2; do
    echo "=== style $style (0 Clean, 1 Reverb, 2 Stutter) ==="
    "$out/mix-transition" --demo 48000 2 "$out/out-$style.f32" "$style" 8000 120
done
echo "outputs in $out"
