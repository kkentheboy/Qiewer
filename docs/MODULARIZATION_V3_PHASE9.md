# Modularization V3 Phase 9 — CPU cache behavior API

## Scope
Phase 9 removes the final raw CPU-cache container/counter access from `ViewerApp`.

`ImageCacheRuntime` now owns behavior for:
- equivalent-path CPU image lookup;
- cached file-identity snapshots;
- bulk CPU-cache invalidation across image/identity/LRU/protection/current-path bookkeeping;
- sequence-proxy CPU-copy release after GPU residency;
- gesture-safe interactive-proxy lookup with LRU touch;
- CPU byte recount and current-cache-path clearing.

`CacheMutex()` remains temporarily visible only because `thumbnailImageCache_` and monitor-ICC state still use that historical synchronization boundary in `ViewerApp`. It no longer exposes CPU cache containers.

## Gate — PASS
- Phase 6/7/8 behavior contracts remain PASS.
- Phase 9 CPU-cache behavior contract PASS.
- no raw CPU cache map/identity/LRU/byte/protection/current-path access remains in `ViewerApp`.
- `validate_source.py`: PASS, 151 source files.
- portable strict C++ tests: 21/21 compile and run PASS with `-Wall -Wextra -Wpedantic -Werror`.
- registered Python contracts: 42 PASS / 26 historical FAIL / 0 TIMEOUT.
- contracts shared with Phase 8: Phase 8 PASS -> Phase 9 FAIL = 0.
- Win32 timer IDs: 19 unique.
- `WM_APP` message IDs: 61 unique.
- Windows/MSVC and real UI behavior remain final-machine validation only.
