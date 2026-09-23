#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# Compile the host BeatNet parity + chain tests and run them against the
# packaged goldens (resampler 48k->22.05k, model parity, decoder lock).
set -euo pipefail
here=$(cd -- "$(dirname -- "$0")" && pwd)
dsp=$(cd -- "$here/.." && pwd)
out=${1:-/tmp/bridgefx-beatnet-host}
mkdir -p "$out"
c++ -std=c++17 -O2 -Wall -Wextra -I"$dsp" \
    "$dsp/beatnet/BeatNet.cpp" "$dsp/beatnet/BeatDecoder.cpp" \
    "$dsp/beatnet/Resampler.cpp" "$dsp/beatnet/beatnet_blob.cpp" \
    "$here/beatnet-host-test.cpp" -o "$out/beatnet-host-test"
exec "$out/beatnet-host-test" "$dsp/beatnet"

