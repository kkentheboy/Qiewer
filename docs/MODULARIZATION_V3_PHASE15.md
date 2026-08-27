# Modularization V3 Phase 15 — Compare auxiliary ownership

## Scope

Phase 15 closes the remaining Compare **business bookkeeping** that was still directly mutable from `ViewerApp` after Phase 13.

Moved behind `CompareSessionRuntime` behavior APIs:

- layout / role order / comparison-role MRU bookkeeping;
- version-strip item set and active-state bookkeeping;
- prefix-family rule and pending-after-folder-scan state;
- Direct Recall snapshot ownership and restore metadata;
- interactive proxy `DecodedImage` ownership and swap/capture/clear actions.

Intentionally kept in the UI / Windows layer:

- `ID2D1Bitmap*` arrays and `AddRef` / `Release` lifetime;
- D2D drawing, pointer/drag geometry and version-strip visual indices;
- Win32/UI coordination and paint invalidation.

This phase does not change Compare image math, decode policy, D2D resource timing, UI layout visuals, gestures, or file-selection semantics.

## Behavior API added / tightened

`CompareSessionRuntime` now exposes explicit actions instead of mutable references for the Phase 15 state:

- `ConfigureLayout`, `ApplyLayout`, `PromoteRoleMru`, `SwapRoleOrderSlots`;
- `CommitVersionItems`, `ClearVersionItems`;
- `SetPrefixRule`, `ClearPrefixRule`, pending-prefix mark/clear;
- `CommitDirectRecall`, `SnapshotDirectRecall`, `ClearDirectRecall`;
- interactive proxy set/clear/swap/capture actions.

The corresponding collections and flags are read-only to `ViewerApp`.

## Ownership result

Static scan after the migration:

- direct `Layout()` assignment from `ViewerApp`: **0**;
- direct `RoleMru()` assignment: **0**;
- direct `RoleOrder()` assignment: **0**;
- direct version-item mutation through the raw vector: **0**;
- raw Direct Recall field access: **0**;
- direct prefix-rule assignment: **0**;
- direct pending-prefix assignment: **0**;
- direct interactive-proxy image assignment: **0**.

`src/main.cpp` is 49,286 lines in this phase. The purpose of this phase is ownership/API correctness rather than mechanical line-count reduction.

## Gate

Current-environment checks completed:

- `tools/validate_source.py`: **PASS** (151 source files checked);
- strict portable C++ suite (`-Wall -Wextra -Wpedantic -Werror`): **22 / 22 PASS**;
- Phase 14 final registered-Python baseline: **73 tests = 47 PASS / 26 existing FAIL**;
- Phase 15: **74 tests = 48 PASS / 26 existing FAIL**;
- Phase 14 PASS -> Phase 15 FAIL: **0**;
- new `test_modularization_v3_phase15_compare_aux_ownership_contract.py`: **PASS**;
- `test_window_message_id_uniqueness_contract.py`: **PASS**, 61 `WM_APP` IDs unique;
- `test_timer_id_uniqueness_contract.py`: **PASS**, 19 timer IDs unique;
- architecture ownership / common async authority / async lifecycle contracts: **PASS**.

The 26 failing registered Python contracts are the same pre-existing historical failures from the prior final baseline; none were introduced by Phase 15.

## Not claimed here

This phase does **not** claim Windows/MSVC full-build or interactive UI validation. Those remain in the final Windows validation stage.
