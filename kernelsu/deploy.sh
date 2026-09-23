#!/usr/bin/env bash
# Push the current BridgeController APK + libbridgefx into a KernelSU module and
# reboot, so DSP/app changes can be tested without rebuilding the OTA.
#
# PREREQUISITE: the flashed system image must already contain the matching
# privapp-permissions allowlist for org.rab1d.bridge (otherwise the app's
# privileged permissions trigger a system_server bootloop). Do a full OTA flash
# once after changing permissions; use this only for APK/lib-only changes.
#
# Usage (from the repo root, e.g. /android):
#   m BridgeController libbridgefx
#   SERIAL=192.168.1.197:5555 hardware/bridge/kernelsu/deploy.sh
set -euo pipefail

ADB="${ADB:-adb}"
SERIAL="${SERIAL:-}"
OUT="${OUT:-out/target/product/macanc}"
MOD=/data/adb/modules/bridgeoverlay

adb_run() {
    if [ -n "$SERIAL" ]; then "$ADB" -s "$SERIAL" "$@"; else "$ADB" "$@"; fi
}

here="$(cd "$(dirname "$0")" && pwd)"

adb_run shell "rm -rf $MOD && mkdir -p $MOD/system/priv-app/BridgeController $MOD/system/vendor/lib64/soundfx"
adb_run push "$here/module.prop" "$MOD/module.prop"
adb_run push "$OUT/system/priv-app/BridgeController/BridgeController.apk" \
    "$MOD/system/priv-app/BridgeController/BridgeController.apk"
adb_run push "$OUT/vendor/lib64/soundfx/libbridgefx.so" \
    "$MOD/system/vendor/lib64/soundfx/libbridgefx.so"
adb_run shell "chcon u:object_r:system_file:s0 $MOD/system/priv-app/BridgeController/BridgeController.apk; \
chcon u:object_r:system_file:s0 $MOD/system/priv-app/BridgeController; \
chcon u:object_r:system_file:s0 $MOD/system/priv-app; \
chcon u:object_r:vendor_file:s0 $MOD/system/vendor/lib64/soundfx/libbridgefx.so; \
chcon u:object_r:vendor_file:s0 $MOD/system/vendor/lib64/soundfx; \
chcon u:object_r:vendor_file:s0 $MOD/system/vendor/lib64; \
chcon u:object_r:vendor_file:s0 $MOD/system/vendor; \
ls -Z $MOD/system/priv-app/BridgeController/BridgeController.apk $MOD/system/vendor/lib64/soundfx/libbridgefx.so"

echo "module synced to $MOD; rebooting"
adb_run reboot
