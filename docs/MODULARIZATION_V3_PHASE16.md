# Modularization V3 Phase 16 — FolderBrowse behavior ownership

## Scope

Phase 16 closes the remaining FolderBrowse ownership leak found by the final architecture audit. The runtime already owned the state, but `ViewerApp` could still directly mutate gates, generations, worker queues, locks, thread objects, folder fingerprints and RAW companion maps.

Moved behind `FolderBrowseRuntime` behavior APIs:

- folder scan generation and `UiAsyncGate` authority;
- initial-path generation and `UiAsyncGate` authority;
- deferred folder-scan path/generation/message bookkeeping;
- folder refresh / scan-pending / pending-path state;
- initial-path request queue and worker stop/resume lifecycle;
- folder scan request queue and worker stop/resume lifecycle;
- RAW raster companion index;
- folder file fingerprint lookup/replace/update.

The UI layer retains only the Windows-specific decision to call `CancelSynchronousIo` using a read-only native thread handle. It no longer receives mutable `std::thread&`, mutexes, condition variables, queues or maps from `FolderBrowseRuntime`.

## Behavior API result

`ViewerApp` direct accesses to the old FolderBrowse internals are now zero for:

- `ScanGeneration` / `InitialPathGeneration` atomics;
- both raw async gates;
- scan and initial-path queues;
- scan and initial-path mutexes / condition variables;
- scan and initial-path `std::thread&` access;
- stop flags;
- folder fingerprint map/mutex;
- RAW companion set / stem map.

The folder worker body and UI interpretation of scan results remain in `ViewerApp`; this phase only moves scheduling/accounting ownership, not file-scan algorithms or UI semantics.

## Gate

- `tools/validate_source.py`: **PASS** (151 source files);
- strict portable C++ suite (`-Wall -Wextra -Wpedantic -Werror`): **22 / 22 PASS**;
- Phase 15 final registered-Python baseline: **74 = 48 PASS / 26 existing FAIL**;
- Phase 16: **75 = 49 PASS / 26 existing FAIL**;
- Phase 15 PASS -> Phase 16 FAIL: **0**;
- new Phase 16 FolderBrowse ownership contract: **PASS**;
- `test_state_timing_race_contract.py`: **PASS** after migrating the same busy-state assertion to the owner API;
- `WM_APP` message IDs: **61 unique, PASS**;
- Win32 timer IDs: **19 unique, PASS**;
- architecture ownership / common async authority / async lifecycle contracts: **PASS**.

The 26 failing registered Python contracts are unchanged historical failures from the Phase 15 baseline.

## Not claimed

No Windows/MSVC full build or interactive folder-browse validation is claimed in this phase; those remain in the final Windows validation stage.
