# Modularization V3 — Phase 11: Edit Workspace Behavior API

## Scope

This phase closes the ordinary raster Edit Workspace behavior boundary. PSD/PSB Quick Edit and AI Element Edit remain separate editors and are not merged into this runtime.

`EditWorkspaceRuntime` now owns the state transitions for:

- enter/reset of the ordinary edit workspace lifecycle;
- optional prepared-proxy busy/generation ownership and completion;
- save busy / save failed / save-complete state;
- save-then-exit request and one-shot consumption;
- source identity and retained pre-overwrite backup ownership;
- Recipe append/replace/clear/truncate operations;
- Recipe source-image replacement/clear;
- Recipe preview generation ownership.

`ViewerApp` still owns Win32 UI controls, D2D bitmap creation, toolbar/animation presentation, file deletion of the returned backup path, and the actual background save worker. `EditSession` remains its own behavior object for Undo/Redo/checkpoint/state editing.

## Compile-shape repair found by the audit

The Phase 10 source package inherited a truncated line in `QueueEditSessionSave()` that had lost the declaration of `FileIdentityRecord identity`. That would fail a full Windows application compilation even though portable runtime tests did not compile `main.cpp`.

Phase 11 restores the original source-identity fallback:

- use the session's captured identity when valid;
- otherwise query the current source path;
- reject saving when identity cannot be established;
- bind the verified identity into the asynchronous save result.

The new Phase 11 source contract permanently checks this declaration and binding.

## Gate results in this environment

- `tools/validate_source.py`: PASS, 151 source files.
- Phase 6/7/8/9/10 modularization contracts: PASS.
- new Phase 11 Edit behavior contract: PASS.
- Sequence/Edit ownership contract: PASS.
- common async authority + shared async lifecycle: PASS.
- timer IDs: 19 unique, PASS.
- app-message collision contract: PASS (69 IDs).
- portable strict C++ build/run: 22/22 PASS using `-std=c++17 -Wall -Wextra -Wpedantic -Werror`.
- Phase 10 registered Python contracts compared: 69 shared contracts; Phase 10 PASS -> Phase 11 FAIL = 0.
- current registered Python contract count after adding Phase 11: 70.

Windows/MSVC/full GUI behavior is not claimed by this phase and remains for final Windows validation.

## Remaining boundary

Recipe preview thread container management is still exposed to `ViewerApp`; this phase owns preview generation but intentionally does not move Win32/UI handoff or worker-join orchestration. PDF and Compare behavior encapsulation remain separate later phases.
