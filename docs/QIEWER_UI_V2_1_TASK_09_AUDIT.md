# Qiewer UI v2.1 — Task 09 implementation record

**Plan:** `Qiewer_UI_Execution_Spec_v2.1`, page 11, `09｜对比临时区：独立底部候选条` (`CT-01…14`).

**Baseline:** the 4.5.201 source audit with cumulative tasks 01–08, rebased onto main at `89d975796ebec5262aa534913a4aedc69a25d4ee`. This record covers task 09 only; the final cumulative non-PSD candidate separately changes AI implementation and tests. PSD/PSB-specific changes are excluded.

## Scope retained from the existing implementation

- `CompareSessionRuntime` remains the sole owner of the candidate pool. The strip reads `VisibleCandidates()`; no second pool/runtime or persistence layer was added.
- The pool remains capped at 64 paths. Hidden candidates remain lightweight paths and are not decoded just because they are in the pool.
- The dock keeps its 78-DIP height and 62-DIP candidate cells. The visible window is capped at 24 entries to match the existing 24-path prefetch batch.
- Existing horizontal wheel navigation, candidate reordering, drag-to-pane replacement, edge expansion, double-click-to-active-pane, SingleFlip selection, context-menu actions, Collage snapshot handoff, hide behavior, and Compare-exit cleanup remain on their existing routes.

## Changes in this task

1. The Collage action in this dock now uses a Lucide `Grid2x2` glyph with the concise `拼合` label. It has a dedicated renderer so the separate RunningImagePanel action is not changed.
2. The collapsed count pill now uses concise `候选 N` text and a vector `ChevronUp` glyph rather than a font-dependent triangle character. The expanded dock uses vector `ChevronDown` and `X` controls.
3. Candidate cells now reuse the existing thumbnail state renderers for missing files, decode failures, and in-flight loading. If a previously cached preview remains visible after its source disappears, the cell receives the existing missing badge rather than silently looking healthy.
4. `CompareSessionRuntime::AppendCandidate` now checks for an existing path before checking the 64-item capacity. Restoring an already-present pane path at capacity is idempotent and no longer reports a false “64 images reached” result.
5. The Compare runtime test covers 64 unique paths, duplicate restoration at capacity, rejection of a 65th unique path, and clearing the pool. The controlled Viewer input test adds 0/1/64 strip-layout, final-scroll-window, collapse-count, and hide-versus-exit-cleanup assertions.

## Source and behavior boundaries

- No change to Compare role ownership, async generation, thumbnail cache ownership, decode policy, or Collage export/commit behavior.
- The rightmost `X` retains its existing hide behavior; it does not introduce a new destructive clear-all command. The session candidate pool is cleared by the existing Compare-exit cleanup path.
- Per-item removal remains the existing context-menu command.

## Checks run

- `python tools/run_contract_suite.py --suite compare_split` — PASS (7 scripts).
- `python tools/test_editor_shell_shared_contract.py` — PASS.
- `python tools/test_ui_interaction_contract.py` — PASS.
- `python tools/test_ui_state_cleanup_regression_contract.py` — PASS.
- `python tools/test_toolbar_mode_census_contract.py` — PASS.
- `QiewerCompareSessionRuntimeTests` source compiled and ran in the Linux host environment using a temporary host-only `SameFileIdentity` stub; the repository's Win32 `file_identity.cpp` itself was not compiled in that host-only check.
- Windows/MSVC application build was not run in this environment.

## Rollback

Apply the Task 09 incremental patch after the cumulative tasks 01–08 patch. Reverse only this task with `git apply -R Qiewer_UI_v2.1_4.5.201_task09.patch`.
