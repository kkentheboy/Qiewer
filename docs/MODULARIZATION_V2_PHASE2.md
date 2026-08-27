# Modularization V2 — Phase 2

## Scope
Move normal decoded-image cache, speculative prefetch ownership and rendered-frame cache out of `ViewerApp`.

## Completed
- Added `src/image_cache_runtime.h`.
- Moved `PrefetchRequest`, `PrefetchInFlightState` and `GpuFrameEntry` protocols out of `main.cpp`.
- Moved decoded image cache, identity/LRU/byte accounting.
- Moved prefetch queue, in-flight ownership, failure epoch/retry state, cancellation epoch/ticket, notifications, mutex/condition and worker threads.
- Moved rendered GPU frame cache, byte/LRU accounting and cache budget state.
- `ViewerApp` now owns one `ImageCacheRuntime` rather than the individual cache/prefetch/GPU fields.
- Added portable strict C++ unit test and ownership contract.
- Made `file_identity.h` definitions portable for non-Windows source/unit validation without changing Windows implementation.

## Source Gate
- `tools/validate_source.py`: PASS (144 source files).
- Phase 1 ownership and navigation/timing contracts: PASS.
- image-cache ownership contract: PASS.
- v4.5.119 async visibility contract: PASS after equivalent ownership-token migration.
- strict C++ ImageLoadRuntime/ImageCacheRuntime/ViewerPipeline/BrowseNavigation tests: PASS.
- 59 registered Python contracts: 35 PASS / 24 existing FAIL.
- baseline PASS -> new FAIL: 0.

## Deferred
Windows/MSVC full compile and UI/runtime behavior remain final Windows validation only.
