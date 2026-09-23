# BridgeFX implementation handover

Updated: 2026-09-15. User authorized starting the investigation plan and documenting progress continuously.

## Resume here

USER STEERING: Do not run further Android/ROM builds or deploy. Implement and host-test all remaining work; user will build `petal_macanc-bp4a-user`. The previous eng Android build was interrupted on user instruction (SIGINT sent to its Soong/Ninja processes). Existing outputs are retained, not deleted. Host compiler/test commands remain authorized.

CURRENT WORK (after that steering): analysis sample timestamps and stale-grid rejection, separate beat confidence, period-preserving loop seams/downbeat selection, off-callback `PreparationWorker` with ordered PCM/control queue and buffer-swap installation, fresh incoming level/early tempo refinement, dry-exit smoothing, Adaptive mode, and optional preservation of consecutive album tracks are implemented and host-validated as of the checkpoint below. Do not use the earlier v3 checksum manifest as a fingerprint of these newer edits; current fingerprints are in `research/TIMING_HOST_SOURCE_SHA256.txt`. Current DSP test log: `/tmp/bridgefx-timing-host.log`; output directory `/tmp/bridgefx-timing-host`. New sources/tests have been added to Android.bp, but Android builds remain deferred to the user.

Active milestone: reliable confirmed boundaries, followed by focused renderer and musical-timing fixes. Read this file first after interruption. Source is under `/android/hardware/bridge`; this directory is not currently a Git checkout. Do not infer deployment from a successful host build.

Baseline verified in the preceding investigation: 50 DSP host tests pass; BeatNet parity and synthetic drum tests pass (120 BPM, confidence approximately 0.76). Historical September 14 live TIDAL validation failed; newer deduplication/decoder changes have not been verified on device in this session.

## Intended sequence

1. Separate boundary prediction from confirmation; make confirmed events idempotent across controller/runtime; test late metadata, duplicate confirmation, cancellation and rapid skips.
2. Preserve style on replanning, enforce maximum fade duration, respect detected meter and correct analysis age/loop timing.
3. Move expensive boundary preparation out of the callback; smooth effect exit and validate callback budgets.
4. Develop incoming-track analysis and adaptive selection with explicit confidence/fallback behaviour.
5. Validate installed UID/session ownership and real-music transitions across local routes, measure phone CPU and listening quality.

Universal mode has one live PCM stream plus retained outgoing audio. Full advance two-track planning requires an integrated player. Do not claim universal advance PCM access or Spotify-equivalent quality.

## Work log

- 2026-09-20: Override activation gap found and fixed. PetalMusic already attached its own BridgeFX context, claimed the runtime (op 14) and declared itself via the `org.rab1d.bridge.action.OWNER` broadcast, but `BridgeController` only handled that action inside `BridgeControllerService.onStartCommand` and the service is `android:exported="false"`, so the declaration never arrived. With `petal_bridge_automix_pkg` unset both the controller and the app attached to the same session, i.e. two authorities. `BridgeAutomixReceiver` now also handles `ACTION_OWNER` (manifest intent-filter added) and forwards to the service; the claim is gated on the caller being platform-signed so an arbitrary app cannot hijack the system effect. Device-verified down the manual `settings put system petal_bridge_automix_pkg` path: controller steps aside ("deferring" path, no further attach/diagnostics), the app sends op 12 and op 17 reports a rendered transition with zero preparation drops. Note the app-side direct `Settings.System` write fallback cannot work while PetalMusic is `privileged: false`, and a non-public System key is rejected with "You cannot keep your settings in the secure settings"; the receiver path is the supported route. Android build/deploy of the controller remains deferred to the user.
- Investigation completed; source and existing tests inspected. No implementation changes yet.
- Design decision for milestone 1: a countdown is a prediction, not proof of new audio. Keep passing through and retaining outgoing PCM until a controller confirmation. This may delay gap coverage until metadata/position confirmation, but prevents mixing an outgoing song with itself merely because its estimated duration expired. PCM activity alone cannot identify a new song.
- Implemented (validation running): `armTransition` no longer auto-mixes at expiry. Controller always sends confirmation, including after a predicted deadline; operation 12 now optionally carries a positive transition ID after age. Engine rejects duplicate/older IDs even after completion or cancellation and accepts a genuinely new rapid skip during a mix. Runtime preserves IDs through owner handoff. Legacy unnumbered confirmations retain their previous debounce semantics.
- Protocol diagnostic version is now 3 and controller requires version 3. Deploy controller and DSP together; old countdown-only controllers are not compatible with confirmation-only prediction semantics.
- Implemented (validation running): late profile replanning retains selected style; fade duration cannot exceed configured maximum; bar duration respects a supplied 2–8 beat meter, with a bounded one-beat capture when a bar exceeds tail capacity.
- Added engine/runtime regressions for prediction pass-through, confirmed-ID retries, rapid skips, queued cancellation, short maximum duration, three-beat meter, long-meter capacity, and late-profile style.
- Host compile/test started in `/tmp/bridgefx-implementation-host`. Do not treat these changes as verified until results are recorded below.
- First host validation passed: 59/59 DSP tests. Further controller/profile changes below still need the final check.
- Controller now distinguishes a split reset/metadata event from two genuinely distinct rapid metadata changes. Metadata carrying a position outside the supported 0–1000 ms recovery range waits up to one second for a corrected origin, then bypasses that transition and clears history. Added timing-helper checks and a reproducible controller host script.
- Unresolved package UID now bypasses Bridge instead of attaching to another app's newest media session. Missing source playback configurations now start the bounded gap timeout even when a silent carrier keeps the old session attached. Installed package visibility/UID resolution must be verified before deployment acceptance.
- Incoming profiles are retained when a new confirmed skip interrupts an active mix; metadata following a reset can update the profile without triggering another boundary.
- Controller helper validation passed: 21 checks, using `controller/tools/test-host.sh`. These exercise pure timing decisions; they are not an Android MediaSession integration test.
- Android target build started with `source build/envsetup.sh && lunch petal_macanc-bp4a-eng && m libbridgefx BridgeController -j8`; log: `/tmp/bridgefx-implementation-android-build.log`. Pending completion.
- Read-only `adb devices` found no connected device. Nothing deployed.
- Final review caught queued-event cancellation/retry: runtime now records the highest accepted ID before PCM processing, so a cancelled pending event cannot revive when retried. Cancellation regression extended. Final host rebuild required after this change.
- The in-flight host compile had already compiled the old runtime before that fix and picked up the extended cancellation test: 59/60 passed, cancellation retry failed as expected on that binary. A clean invocation of the host script against the final source is now running, logging to `/tmp/bridgefx-implementation-host.log`. Do not use the earlier 59/60 binary as final validation.
- Final DSP rebuild against the settled source PASSED all 60 tests (approximately 7.8 seconds test execution). Durable result: `research/BOUNDARY_V3_HOST_RESULTS.xml`; full host log: `/tmp/bridgefx-implementation-host.log`. Controller helper suite passed all 21 checks. Android target build is the remaining verification for this checkpoint.
- Android generation completed and Ninja scheduled 3,673 dependency/build actions for the two requested targets. This is a wider incremental dependency rebuild, not a full ROM build request. Let the existing build finish; do not start a second concurrent Android build. Process status/log above identify it if this session disconnects.
- Android `libbridgefx.so` compile/link/install completed successfully. Controller APK and framework dependencies still building. Device acceptance checklist saved as `research/BOUNDARY_V3_ACCEPTANCE.md`; source fingerprints saved as `research/BOUNDARY_V3_SOURCE_SHA256.txt`.
- Interrupted milestone resumed: the tail-end refactor that extracted bass-handover alignment into `BridgeEngine::alignBass()` had been applied half-way, leaving the inline body orphaned and the function undefined (the tree did not compile). Completed the extraction, keeping the guard that leaves the planner's default sub window when the computed downbeat lands on the fade endpoints. This was the fix for the failing `BridgeEngine.BassSwapDelaysIncomingLow` (early low was 0.158 versus the 0.151 threshold). Root cause of the earlier failure: the pre-guard code forced `bands[0]` to a start==end window at the fade end whenever the next downbeat was one full bar away, which the guard now avoids.
- Host DSP suite now passes 75/75 (`/tmp/bridgefx-timing-host.log`, results `/tmp/bridgefx-timing-host/results.xml`). Controller timing helpers pass 25/25 (`bash controller/tools/test-host.sh`). BeatNet parity/chain still PASS (`dsp/tools/test-beatnet.sh`). Added `BridgeEngine.OutputIsIndependentOfCallbackSize`, which confirms the renderer is bit-identical across 120/256/480/960-frame callbacks.
- Added a `BRIDGE_SANITIZE` pass (ASan+UBSan). It exposed only a test-harness alloc/dealloc mismatch from `RealtimeTest`'s global `operator new`/`delete` overrides; the overrides are now compiled out under sanitizers while the callback path is still exercised. Sanitized suite passes 75/75 (`/tmp/bridgefx-sanitize-host.log`). Non-sanitized run still asserts zero callback allocations, maximum 473 us per 10-ms block, 0 preparation drops.
- Fresh source fingerprints for this milestone: `research/TIMING_HOST_SOURCE_SHA256.txt` (verify from `/android` with `sha256sum -c`). Android/ROM build and device validation remain deferred to the user.

## Changed files in this milestone

- `dsp/BridgeEngine.{h,cpp}`: confirmation semantics, ID replay protection, rapid skip, style retention, fade cap, meter/capture bounds, confirmed-boundary `deferBoundary` guard for unnumbered events, and extracted `alignBass()` used after the worker advances the outgoing grid.
- `dsp/BridgeRuntime.{h,cpp}`: transport ID handling, pending-event ordering and cancellation replay protection, off-callback preparation wiring, render diagnostics (query 17: max callback microseconds, drops, character, speed).
- `dsp/AnalysisTiming.h`: PCM-referenced phase advance, stale/backlog grid rejection.
- `dsp/AnalysisWorker.{h,cpp}`: absolute input-frame timestamps, BeatNet lookahead-referenced grid, epoch-mismatch rejection, sustained-midrange result column.
- `dsp/Analyzer.{h,cpp}`: separate `beatConfidence`, `sustainedMidrange` repetition-risk feature.
- `dsp/PreparationWorker.{h,cpp}`: ordered PCM/control queue, off-callback tail capture and tempo stretch, buffer-swap installation.
- `dsp/Loop.h`: period-preserving loop seam (endpoint correction instead of skipped head).
- `dsp/Planner.{h,cpp}`: Adaptive (style 3) selection with explicit confidence/fallback behaviour.
- `controller/src/org/rab1d/bridge/BridgeControllerService.kt`: confirmation IDs, split-event handling, metadata recovery window, exact source UID requirement, gap timeout, protocol check, album continuity preservation, timestamped intro/outro profiles.
- `controller/src/org/rab1d/bridge/BridgeAutomixReceiver.kt`: also receives `ACTION_OWNER` (platform-signature-checked) and forwards the automix-owner claim to the service; `controller/AndroidManifest.xml` advertises both actions.
- `controller/src/org/rab1d/bridge/BridgeTiming.kt`: testable duplicate/recovery and consecutive-album decisions.
- `controller/AndroidManifest.xml`: app version 0.3/code 3; permissions unchanged.
- `vendor/petal/apps/PetalHub/*`: Adaptive style option, default fade 2000 ms, preserve-album preference.
- `dsp/tests/*`, `controller/tests/*`: regressions listed above.
- `controller/tools/test-host.sh`, `dsp/tools/test-host.sh`: reproducible helper checks; DSP script supports `BRIDGE_SANITIZE=1` and `BRIDGE_TEST_FILTER`.

## Validation commands

```sh
hardware/bridge/dsp/tools/test-host.sh /tmp/bridgefx-timing-host
BRIDGE_SANITIZE=1 hardware/bridge/dsp/tools/test-host.sh /tmp/bridgefx-sanitize-host
hardware/bridge/dsp/tools/test-beatnet.sh /tmp/bridgefx-beatnet-host
bash hardware/bridge/controller/tools/test-host.sh /tmp/bridgefx-controller-host
```

## Remaining / limitations

Milestones 1–3 and the focused parts of milestone 2 are host-validated; milestone 4 has explicit confidence/fallback behaviour but no acoustic validation. No phone changes, deployment or fresh acoustic validation performed. Update this section and the work log after each completed change and verification.

Analysis phase is now PCM-referenced rather than worker-completion-referenced, tempo confidence and beat-phase/meter confidence are separate, loop seams preserve the period, tail capture/stretch runs on `PreparationWorker`, and the outgoing grid is re-advanced before bass alignment after a swap. What remains unproven is musical quality on real music: first-play incoming level/tempo relies on fresh analysis and can still be wrong before a confident grid exists, adaptive selection is a conservative heuristic rather than a trained model, and the callback budget figure (473 us per 10-ms block) is a host measurement, not a device measurement. Half/double-time ambiguity is not resolved: a tempo outside 60–200 BPM is treated as non-rhythmic (short blend) rather than remapped onto the true beat, so a wrongly octaved tracker falls back instead of mixing. Android/ROM builds and device acceptance are deferred to the user.

The `sustainedMidrange` repetition-risk feature is a coarse spectral heuristic, not source separation or vocal detection; it only biases Adaptive mode toward a short blend. Do not describe it as identifying vocals or preventing all repeated-fragment transitions.

For device acceptance, verify the installed controller and library both speak version 3 and that `uid` resolves to the selected app. The previous live notes recorded `uid=-1`; this version intentionally bypasses in that condition, so merely overlaying the new APK may not resolve an old PackageManager visibility scan. Check package permissions and installed metadata before attempting any reboot/deployment. Use `research/BOUNDARY_V3_ACCEPTANCE.md` for the procedure and `research/TIMING_HOST_SOURCE_SHA256.txt` for the host-validated source identity.

## Timing implementation status

1. DONE (host-validated): analysis packets carry an absolute input-frame position; `AnalysisWorker` references the grid to the last BeatNet activation including frontend lookahead and `advanceAnalysis` moves phase to the engine's current input frame. `latest()` rejects epoch/sequence mismatches and `advanceAnalysis` rejects backlog beyond its window.
2. DONE (host-validated): `beatConfidence` (phase/meter trust) is separate from `tempoConfidence`; a BPM estimate alone no longer creates a rhythmic render or an invented downbeat.
3. DONE (host-validated): the outgoing loop is captured from history-relative positions; `Loop.h` smooths the seam with an endpoint correction that preserves the exact period (no skipped head), and `AnalysisTimingTest` pins transient spacing across twenty repeats.
4. PARTIAL: three-beat meter, worker backlog/stale grids, late boundary age, repeated loop seams, and callback-size invariance (120/256/480/960) are covered by tests. Half/double-time ambiguity is deliberately left as a conservative non-rhythmic fallback; incoming phase alignment and bass exchange inherit the validated grid.

Before substantial further DSP changes, keep a passing host checkpoint and update this file. Musical first-play/adaptive work should build on this timeline rather than treating a cached whole-track BPM as an intro phase.
