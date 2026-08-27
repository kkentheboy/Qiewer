# Modularization V2 — Phase 1

## Scope
Move real foreground image-load and full-upgrade ownership out of `ViewerApp`.

## Completed
- Added `src/image_load_runtime.h`.
- `DecodeRequest` protocol now belongs to the image-load module instead of `main.cpp`.
- Moved foreground generation/active state, foreground queue, mutex/condition, worker threads, stop flag.
- Moved full-upgrade queue, mutex/condition, worker thread, stop flag and viewport upgrade epoch.
- Moved pending full-upgrade and RAW navigation/actual-size bookkeeping.
- `ViewerApp` now owns one `ImageLoadRuntime` rather than the individual fields above.
- Added portable strict C++ unit test and source ownership contract.

## Source Gate
- `tools/validate_source.py`: PASS.
- async navigation contract: PASS.
- state/timing race contract: PASS after architecture-name migration with equivalent assertions.
- image-load ownership contract: PASS.
- strict C++: UiAsyncGate, ViewerPipeline, BrowseNavigation, ImageLoadRuntime: PASS.
- registered Python contract comparison: no confirmed baseline PASS -> new FAIL; PBR fixture timeout under parallel runner passes standalone.

## Deferred
Full Windows/MSVC compile and GUI behavior remain final Windows validation only.
