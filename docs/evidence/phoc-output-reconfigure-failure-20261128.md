<!-- SPDX-License-Identifier: CC-BY-4.0 -->
# Phoc scale and orientation reconfiguration limitation — 2026-11-28

Scale and orientation changes applied intermittently on the live system. Captured attempts show Phoc reporting an atomic `DSI-1` commit failure with `EBUSY`, while the e3q linear-alpha bridge rejected the request in its page-flip lifetime check. The bridge error appeared with more than one pending-flip state, so a single-frame wait did not resolve the failure.

Source analysis found that the Phoc 0.59.0 output-state builder could request reconfiguration even when the enabled state and mode were unchanged. Later local patches attempted to avoid redundant modesets and retry transient errors, but those candidates were not built and physically verified as a working set. They are excluded from the release source tree; only the separately verified Phoc 0.59.0-4 thumbnail allocator patch is included.

The default output scale is 250%. Orientation and scale changes sometimes work, but the bridge failure remains unresolved. The unstable scale and orientation changes remain outside the alpha 2 release.
