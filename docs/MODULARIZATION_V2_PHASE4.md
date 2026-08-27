# Modularization V2 - Phase 4: Sequence / Edit Workspace Ownership

## Sequence
`SequenceSessionRuntime` now owns the sequence/embedded-animation business state: availability, frame list/numbers, animation source/timeline, playback/buffering state, cursor/FPS, GPU residency budget state, sequence detection flags, and timeline marker cache.

Win32 timer/ticker and QPC clock values intentionally remain in `ViewerApp`; they are platform scheduling/presentation integration, not sequence business ownership.

## Edit workspace
`EditWorkspaceRuntime` now owns normal raster edit session state: active/prepare state, `EditSession`, immutable original preview/source identity/path, save-exit state, recipe source/recipe, recipe save/preview generations, per-source generation tokens, and preview worker threads.

PSD and AI editor windows/generations remain separate. The Recipe disk-save queue/worker remains in `ViewerApp` for this phase because its queue element/result types are still private orchestration types in `main.cpp`; moving it safely requires extracting the disk-save protocol first and is intentionally deferred to Phase 5 audit rather than weakening type boundaries.

## Gate
- `validate_source.py`: PASS.
- Phase 1-4 ownership contracts: PASS.
- Sequence/Edit portable state tests compile with strict warnings-as-errors and run successfully.
- Existing Sequence/Edit runtime tests still pass.
- Registered Python contracts: baseline PASS -> Phase 4 FAIL = 0.
- Windows/MSVC/GUI behavior remains deferred to final Windows validation.

> Phase 5 follow-up: the deferred Recipe disk-save generation/tokens/queue/worker/failure state was subsequently extracted into `RecipeSaveRuntime`; the Phase 4 description above is retained as the historical Phase 4 boundary.
