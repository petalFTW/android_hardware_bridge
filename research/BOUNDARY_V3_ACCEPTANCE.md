# Boundary v3 device acceptance

Prepared 2026-09-15; not yet executed. Host evidence is in `BOUNDARY_V3_HOST_RESULTS.xml`. Source fingerprints are in `BOUNDARY_V3_SOURCE_SHA256.txt` (verify from `/android` with `sha256sum -c`). See `../HANDOVER.md` for build status.

## Preconditions

- Matching controller versionCode 3 and BridgeFX diagnostic version 3 installed together.
- Selected source app UID resolves correctly; no `source UID unresolved` warning.
- Bridge enabled and the source app approved through the existing UI.
- Record output route, sample rate, source app/version, installed artifact hashes and controller settings. Synthetic tones establish plumbing, not musical quality.

## Existing fixture

The `BridgeTransitionTest` module supplies `org.rab1d.bridge.test/.BridgeTestActivity`. It accepts integer extras `reuse` (0/1), `gap` (0–3000 ms), and `count` (2–20). It plays five-second, low-amplitude generated tones, alternating 440/880 Hz, through real MediaSessions and AudioTracks. It changes metadata then publishes position zero; the separate callback ordering is relevant to this milestone.

For each supported local output route, run both reused and replaced sessions with 20 tracks and gap values 0 and 500 ms. A completed run without extra playback events should generate exactly 19 unique confirmed boundaries. A new runtime after a format change resets its diagnostic counter, so correlate controller IDs with per-runtime counts rather than summing repeated snapshots. The final pause must remove the carrier and leave no retained playback.

Do not claim that v3 covers the entire pre-metadata gap: countdown expiry now leaves output unchanged. Gap coverage begins only after a confirmed boundary. This trades speculative gap filling for protection against outgoing-as-incoming false transitions.

## Real-player cases

1. Natural next track: one confirmed ID; outgoing and incoming overlap audibly; no duplicate epoch/transition restart after metadata settles.
2. Incorrect/early duration: old song continues unchanged past the prediction; confirmation begins the transition only when the next origin is reported.
3. Metadata before position reset: wait for the new origin without freezing an arbitrary earlier tail. If a recoverable origin never arrives, log a bypass and adopt the new track cleanly.
4. Position reset before metadata: treat the two callbacks as one event; apply the eventual incoming profile without another transition.
5. Two rapid distinct skips: the second ID replaces the first mix; audio from the track before the first skip must not reappear.
6. Pause/seek during overlap, then resume: no stale tail and no replay of a cancelled ID.
7. Another app starts media: Bridge must stay scoped to the selected app UID. When UID resolution fails, verify bypass instead of attachment to the other app.
8. Decoder disappears: the old attached carrier must not defeat the bounded missing-source timeout.

Record audible results, controller logs, runtime diagnostics, callback gaps/bypasses and installed artifact identity. Report bypasses separately from successful overlaps. Measure isolated phone CPU/battery and beat/phase quality in later milestones; host pass counts and HAL-wide CPU snapshots cannot establish those results.
