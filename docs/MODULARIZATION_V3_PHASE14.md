# Modularization V3 — Phase 14: Sequence Session Ownership Completion

## Scope

Phase 10 moved Sequence playback/buffering/scrub behavior into `SequenceSessionRuntime`. Phase 14 completes the remaining Sequence business/session ownership that the final architecture audit found still being mutated directly from `ViewerApp`.

Session-owned behavior now additionally includes:

- source/session reset and retained frame-catalog clearing;
- embedded-animation source/timeline/frame-catalog commit;
- numbered-sequence detection result commit;
- folder-scan sequence-candidate commit/validation;
- GPU residency/budget accounting and eviction adjustment;
- direct frame-load begin and displayed-frame commit;
- FPS value changes through the session API;
- one-second marker cache identity/reset/append behavior.

Win32 playback timers, QPC scheduling, control text updates and D2D presentation remain in the UI/platform layer.

## Preserved behavior

- embedded GIF/WebP/APNG sequence mode still reuses already-decoded frames and source timing;
- numbered-sequence re-entry still retains compatible GPU frames and only resets budget/cache on identity change;
- folder-scan candidate flags still gate availability without forcing another full scan;
- GPU eviction still decrements ready-frame accounting and marks residency incomplete;
- direct frame loading still stops playback and promotes the selected frame through the existing foreground decode path;
- timeline second markers keep the same source/FPS/embedded cache identity semantics.

## Gate results in this environment

- `tools/validate_source.py`: PASS, 151 source files.
- Phase 6–14 modularization contracts: PASS.
- Sequence playback/state timing/shared async contracts: PASS.
- ViewerApp direct mutation scan for Sequence core session state: 0.
- timer IDs: 19 unique, PASS.
- WM_APP IDs: 61 unique, PASS.
- portable strict C++ build/run: 22/22 PASS using `-std=c++17 -Wall -Wextra -Wpedantic -Werror`.
- final Phase 13 ZIP registered Python baseline rerun: 72 contracts, 46 PASS / 26 existing FAIL.
- Phase 14 result for the same 72 contracts: 46 PASS / 26 existing FAIL.
- Phase 13 PASS -> Phase 14 FAIL: 0.
- new Phase 14 Sequence ownership contract: PASS.
- Phase 14 registered Python total after the new guard: 73 contracts, 47 PASS / 26 existing FAIL.

Windows/MSVC/full GUI behavior is not claimed here and remains for final Windows validation.

## Remaining architecture work

The audit still found Compare auxiliary business state (version-strip/prefix/direct-recall and related session bookkeeping) exposed through mutable accessors. D2D pane bitmaps and Win32/UI layout resources are intentionally not part of that finding. They are handled in the next phase before the final architecture audit is rerun.
