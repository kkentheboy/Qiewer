# Modularization V3 Phase 8 — GPU/D2D cache behavior API

## Scope
Phase 8 moves rendered-frame cache **bookkeeping and mutation behavior** into `ImageCacheRuntime` while preserving Direct2D resource lifetime in the Win32/UI layer.

`ImageCacheRuntime` now owns:
- ready/existence lookup for GPU frames;
- LRU touch/use-counter updates;
- store/replace bookkeeping and byte accounting;
- single-path and predicate-based invalidation;
- full clear bookkeeping;
- normal/sequence-aware LRU trimming;
- entry-count/byte-count snapshots.

`ViewerApp` still owns platform/render behavior:
- `ID2D1Bitmap` creation from decoded pixels;
- COM `AddRef` / `Release` responsibility;
- render-target lifetime and recreation;
- sequence UI counters/state updates after the cache reports what was evicted.

This split is intentional: the cache owns **what is stored and evicted**; the UI owns **how a Direct2D bitmap is created and released**.

## Gate result: PASS
- Phase 6 and Phase 7 behavior contracts remain PASS.
- Phase 8 GPU-cache behavior contract PASS.
- no raw `GpuFrames/GpuCacheBytes/GpuUseCounter` mutable access remains in `ViewerApp`.
- `validate_source.py`: PASS, 151 source files checked.
- portable strict C++ build/run: 21/21 PASS with `-Wall -Wextra -Wpedantic -Werror`.
- 66 registered Python contracts shared with Phase 7: Phase 8 result 40 PASS / 26 FAIL; all 26 FAIL results also fail in the Phase 7 package, so Phase 7 PASS -> Phase 8 FAIL = 0.
- new Phase 8 registered contract: PASS. Total registered Python result: 41 PASS / 26 historical FAIL.
- Windows/MSVC/D2D real rendering stays in final-machine validation.
