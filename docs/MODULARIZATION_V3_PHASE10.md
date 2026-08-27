# Modularization V3 — Phase 10: Sequence Behavior API

## Scope

This phase only closes the Sequence behavior boundary. PDF, Compare and Edit behavior are intentionally deferred to later independent phases.

`SequenceSessionRuntime` now owns the core state transitions for:

- request/warm-up playback;
- buffered playback start;
- stop playback;
- playback-health / underrun transition;
- buffer-UI latch application/reset;
- FPS retarget begin/decision;
- playback-mode reconciliation;
- timeline scrub begin/update/end;
- timer-start failure truth state;
- playback-session reset.

`ViewerApp` still owns Win32/QPC timer scheduling, D2D presentation, decoding/prefetch orchestration and UI invalidation. It supplies facts to the Sequence session and reacts to returned state changes instead of assembling playback state combinations itself.

## Direct-state boundary

The following core fields are no longer exposed to `ViewerApp` as mutable reference accessors:

- playing;
- playback requested;
- buffering;
- FPS-retarget pending/resume;
- started-once;
- scrubbing;
- raw `SequenceRuntimeState`.

The remaining mutable accessors are data/session ownership that has not been targeted by this behavior phase (frame list, cursor, FPS value, resident counters, etc.).

## Compile-shape fixes found by the audit

The Phase 9 source package contained two Sequence compile-shape defects that were not covered by the portable tests:

1. `UpdateSequenceBufferUiState()` called `ResolveSequenceBufferUiState` without supplying the previous UI state required by its signature.
2. `StepSequence()` used `target` without a local declaration.

Phase 10 removes the first direct call by routing through `SequenceSessionRuntime::UpdateBufferUi()` and declares the step target locally. Const overloads were also added to Sequence session data accessors used by `const ViewerApp` helpers.

## Gate results in this environment

- `tools/validate_source.py`: PASS, 151 source files.
- Phase 6/7/8/9 modularization contracts: PASS.
- new Phase 10 Sequence behavior contract: PASS.
- Sequence/Edit session ownership contract: PASS.
- shared async lifecycle/common async authority: PASS.
- timer IDs: 19 unique, PASS.
- app-message collision contract: PASS (69 IDs).
- portable strict C++ build/run: 22/22 PASS using `-std=c++17 -Wall -Wextra -Wpedantic -Werror`.
- Phase 9 registered Python contracts compared: 68 shared contracts = 42 PASS / 26 existing FAIL; Phase 9 PASS -> Phase 10 FAIL = 0.
- new Phase 10 registered Python contract: PASS.

Windows/MSVC/full GUI behavior is not claimed by this phase and remains for the final Windows validation.

## Next phase

Phase 11 should close the ordinary Edit Workspace behavior API. PSD and AI editors remain separate and out of that consolidation except for the already-defined shared outer workspace lifecycle.
