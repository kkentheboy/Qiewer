# Modularization V3 — Phase 13: Compare Core Behavior API

## Scope

This phase moves Compare's core pane/load/view/follow behavior behind `CompareSessionRuntime` while keeping Win32/D2D UI ownership in `ViewerApp`.

Owned behavior now includes:

- committed pane content/state snapshots and pane file preview commit;
- foreground Compare load request begin/take/commit/delivery authority;
- detail/high-resolution upgrade begin/cancel/commit/delivery authority;
- pane transform reset, pan, zoom and fit/actual-size state changes;
- family-follow navigation transaction begin/next/complete/reset;
- Compare exit access to the committed Original pane through a session snapshot.

D2D pane bitmaps, Win32 worker handles, gesture capture and layout/drawing remain in the UI layer. Those are deliberately not moved into the cross-platform session runtime.

## Preserved behavior

- failed replacement still commits only after decode and GPU bitmap creation both succeed;
- synchronized pane replacement preserves the existing normalized pan/actual-size behavior;
- family followers remain serialized background synchronization rather than parallel uncontrolled loads;
- Compare load/detail async validity still delegates to the shared `UiAsyncGate` authority;
- exit still restores from the committed Original pane rather than a pending or stale request.

## Gate results in this environment

- `tools/validate_source.py`: PASS, 151 source files.
- Phase 13 Compare behavior contract: PASS.
- shared async authority: PASS.
- Compare replacement/sync contract: PASS.
- async navigation contract: PASS.
- timer IDs: 19 unique, PASS.
- WM_APP IDs: 61 unique, PASS.
- portable strict C++ build/run: 22/22 PASS using `-std=c++17 -Wall -Wextra -Wpedantic -Werror`.
- Phase 12 registered Python contracts: 71 shared contracts; baseline 45 PASS / 26 existing FAIL.
- Phase 13 result for those same 71: 45 PASS / 26 existing FAIL.
- Phase 12 PASS -> Phase 13 FAIL: 0.
- new Phase 13 Compare behavior contract: PASS.
- total Phase 13 registered Python contracts after adding the new guard: 72, with 46 PASS / 26 existing FAIL.

Windows/MSVC/full GUI behavior is not claimed by this phase and remains for final Windows validation.

## Remaining Compare boundary

The business-state/behavior ownership is now substantially inside `CompareSessionRuntime`, but UI-side D2D bitmap lifetime, Win32 thread objects, pointer/gesture capture and pane layout/rendering still belong to `ViewerApp`. Those should remain UI-owned unless a later platform-layer extraction can preserve COM/D2D and message-loop lifetime exactly.
