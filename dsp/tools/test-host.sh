#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
set -euo pipefail
bridge_root=$(cd -- "$(dirname -- "$0")/../.." && pwd)
android_root=$(cd -- "$bridge_root/../.." && pwd)
bridge_out=${1:-/tmp/bridgefx-host-v2}
mkdir -p "$bridge_out"
gtest="$android_root/external/googletest/googletest"
bridge_flags=(-O2)
if [[ ${BRIDGE_SANITIZE:-0} == 1 ]]; then
    bridge_flags=(-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer)
fi
cc "${bridge_flags[@]}" -c "$bridge_root/dsp/third_party/sonic/sonic.c" -o "$bridge_out/sonic.o"
c++ -std=c++17 "${bridge_flags[@]}" -Wall -Wextra -pthread \
    -I"$bridge_root/dsp" -I"$bridge_root/dsp/third_party/sonic" \
    -I"$gtest/include" -I"$gtest" \
    "$bridge_root"/dsp/*.cpp \
    "$bridge_root"/dsp/beatnet/BeatNet.cpp \
    "$bridge_root"/dsp/beatnet/BeatDecoder.cpp \
    "$bridge_root"/dsp/beatnet/Resampler.cpp \
    "$bridge_root"/dsp/beatnet/beatnet_blob.cpp \
    "$bridge_root"/dsp/tests/*.cpp \
    "$gtest/src/gtest-all.cc" "$gtest/src/gtest_main.cc" "$bridge_out/sonic.o" \
    -o "$bridge_out/bridge-tests"
"$bridge_out/bridge-tests" --gtest_output="xml:$bridge_out/results.xml" \
    --gtest_filter="${BRIDGE_TEST_FILTER:-*}"
