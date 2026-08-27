# Modularization V3 - Phase 6: Image Load / CPU Cache Behavior API

## Goal

V2 moved mutable state ownership out of `ViewerApp`, but the window still manipulated many runtime internals by reference. Phase 6 starts behavior/API modularization: the owner must also own the state transitions, not merely the storage.

## ImageLoadRuntime changes

`ViewerApp` no longer directly mutates:
- foreground generation / active atomic;
- foreground queue, mutex or condition variable;
- foreground stop flag;
- full-upgrade queue, mutex, condition variable or stop flag;
- upgrade epoch;
- pending full-upgrade fields;
- pending RAW-navigation fields.

The runtime now exposes intent operations such as:
- `CurrentGeneration` / `AdvanceGeneration`;
- `IsForegroundActive` / `SetForegroundActive`;
- `QueueLatestForeground` / `WaitTakeForeground`;
- `AdvanceUpgradeEpoch` / `QueueLatestUpgrade` / `WaitTakeLatestUpgrade`;
- `SchedulePendingFullUpgrade` / `TakePendingFullUpgrade`;
- `SetPendingRawNavigation` / `TakePendingRawNavigation`;
- explicit worker prepare/stop operations.

Thread handles remain available for Win32 lifecycle operations (`join`, `native_handle`, `CancelSynchronousIo`). This is deliberate platform orchestration, not business-state ownership.

## ImageCacheRuntime changes

CPU cache behavior moved behind intent APIs:
- validated CPU cache lookup and stale-entry eviction: `LookupCpuImage`;
- cache commit / quality-preserving replacement: `StoreCpuImage`;
- LRU/budget eviction: `TrimCpuCache`;
- byte recount: `RecalculateCpuBytes`;
- viewport-prefetch pause state and prefetch epoch use intent methods.

`ViewerApp::GetCachedImage`, `StoreCachedImage` and `TrimCacheLocked` now supply application policy/context and delegate cache mutation to the runtime.

## Explicitly deferred

Phase 6 does **not** claim full `ImageCacheRuntime` encapsulation. Prefetch worker scheduling/failure bookkeeping and GPU frame cache still have worker-oriented state access from `ViewerApp`. Those are the next behavior/API phase.

## Gate in this environment

- `tools/validate_source.py`: PASS, 151 source files.
- new Phase 6 behavior/API contract: PASS.
- timer-id uniqueness: 19 unique, PASS.
- common async authority: PASS.
- shared async lifecycle: PASS.
- async navigation, state/timing and zoom latest-wins contracts: PASS after migrating checks to the new APIs without weakening the guarded behavior.
- 21 portable C++ tests compiled with `-Wall -Wextra -Wpedantic -Werror` and executed: 21/21 PASS.
- 64 Python contracts registered in the Phase 5 baseline were compared. Every current FAIL was also FAIL in Phase 5; two tests that timed out under parallel load passed when rerun alone. The PBR fixture timed out in both baselines. Phase 5 PASS -> Phase 6 FAIL: 0.

Windows/MSVC/GUI behavior remains deferred to the final Windows validation document.
