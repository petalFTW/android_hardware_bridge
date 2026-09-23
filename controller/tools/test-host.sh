#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
set -euo pipefail
bridge_root=$(cd -- "$(dirname -- "$0")/../.." && pwd)
android_root=$(cd -- "$bridge_root/../.." && pwd)
bridge_out=${1:-/tmp/bridgefx-controller-host}
mkdir -p "$bridge_out"
"$android_root/external/kotlinc/bin/kotlinc" \
    "$bridge_root/controller/src/org/rab1d/bridge/BridgeTiming.kt" \
    "$bridge_root/controller/tests/BridgeTimingTest.kt" \
    -include-runtime -d "$bridge_out/timing-tests.jar"
java -jar "$bridge_out/timing-tests.jar"
