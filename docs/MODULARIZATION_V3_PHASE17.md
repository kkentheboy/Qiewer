# Modularization V3 Phase 17 — TemporaryGroup behavior ownership

## Scope

Phase 17 closes the TemporaryGroup ownership leak found by the final architecture audit. `TemporaryGroupRuntime` already stored the data, but `ViewerApp` could still directly manipulate worker gates/generations, queue/lock/thread state, fallback images, source fingerprints, dirty thumbnail lists and the two thumbnail-cache writer lanes.

Moved behind `TemporaryGroupRuntime` behavior APIs:

- persistent `TemporaryGroupState` commit and file-identity replacement;
- availability generation and `UiAsyncGate` authority;
- latest-only availability request queue and worker stop/join lifecycle;
- fallback decoded-image lookup/commit/prune/clear;
- source fingerprint lookup/commit/prune/clear;
- dirty thumbnail-cache path deduplication and removal;
- thumbnail-cache write lane reservation, duplicate suppression, two-writer capacity, authority, completion/cancel release and in-flight count.

The UI/platform layer still performs the actual WIC/JPEG encoding and owns D2D fallback bitmaps. Windows `CancelSynchronousIo` remains outside the runtime and receives only a native worker handle.

## Concurrency invariants locked by tests

The portable TemporaryGroup runtime test now verifies:

- availability requests are latest-only;
- duplicate thumbnail writes do not consume a second lane;
- at most two unique thumbnail writers may be in-flight;
- cancellation releases a lane for reuse;
- successful completion releases all lanes;
- stopped availability workers do not consume pending work;
- dead-window async authority rejects late availability/cache-write commits.

## Behavior API result

`ViewerApp` no longer receives mutable references to:

- `TemporaryGroupState` or file-identity vector;
- availability generation/gate/thread/mutex/condition/pending request/stop flag;
- fallback image map;
- source fingerprint map;
- dirty thumbnail path vector;
- thumbnail writer mutex/in-flight vector/gates/lane-in-use array.

The two-writer capacity is now owned by `TemporaryGroupRuntime`, not duplicated in `main.cpp`.

## Gate

- `tools/validate_source.py`: **PASS** (151 source files);
- strict portable C++ suite (`-Wall -Wextra -Wpedantic -Werror`): **22 / 22 PASS**;
- Phase 16 final registered-Python baseline: **75 = 49 PASS / 26 existing FAIL**;
- Phase 17: **76 = 50 PASS / 26 existing FAIL**;
- Phase 16 PASS -> Phase 17 FAIL: **0**;
- new Phase 17 TemporaryGroup behavior contract: **PASS**;
- Win32 timer IDs: **19 unique, PASS**;
- `WM_APP` message IDs: **61 unique, PASS**;
- architecture/common async/lifecycle contracts: **PASS**.

The 26 failing registered Python contracts are unchanged historical failures from the Phase 16 baseline.

## Not claimed

No Windows/MSVC full build or interactive TemporaryGroup/cache stress validation is claimed in this phase. Actual filesystem cancellation, WIC/JPEG encode timing, Explorer interaction and high-frequency UI stress remain in the final Windows validation stage.
