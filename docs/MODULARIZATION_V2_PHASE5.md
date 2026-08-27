# Modularization V2 - Phase 5: Ownership Deep Audit

## Scope

Phase 5 is the final ownership pass of Modularization V2. It does not change visible UI/interaction rules or image algorithms. The goal is to remove business-state groups that still leaked into `ViewerApp`, verify Phase 1-4 ownership, and identify what remains outside the ownership scope.

## Ownership moved in Phase 5

### Folder browsing / startup path resolution
New `FolderBrowseRuntime` owns:
- folder scan generation and async authority;
- initial-path resolution generation and async authority;
- initial-path worker request/thread/mutex/condition state;
- folder scan queue/thread/mutex/condition state;
- pending/deferred folder scan state;
- refresh-in-progress / scan-pending state;
- folder file fingerprint index;
- RAW/raster companion indexes.

`ViewerApp` still interprets a completed scan for the current UI and keeps the high-level visible file list/current selection.

### Edit recipe disk-save protocol
New `RecipeSaveRuntime` owns:
- save generation and per-source generation tokens;
- pending-save count;
- queued recipe revisions;
- latest generation per source;
- failed-save snapshots;
- save queue, mutex, condition, worker thread and stop state.

The WIC/Win32 disk-commit procedure and UI completion handling remain coordinated by `ViewerApp` because they depend on application services and Windows APIs. The mutable save protocol state no longer belongs to the window.

### Temporary group background maintenance
New `TemporaryGroupRuntime` owns:
- persistent `TemporaryGroupState` and file identities;
- availability generation/gate/worker/request state;
- fallback decoded images and source fingerprints;
- thumbnail-cache dirty/in-flight bookkeeping;
- two thumbnail cache write async gates.

Gesture hit testing, Direct2D bitmap handles and transition geometry remain presentation state in `ViewerApp`.

### Compare prefix rule
The compare prefix-navigation rule and the pending-after-folder-scan flag now belong to `CompareSessionRuntime` instead of `ViewerApp`.

## Phase 1-4 ownership re-audit

The following state groups remain outside `ViewerApp` and are protected by contracts:
- foreground image load / full upgrade: `ImageLoadRuntime`;
- CPU/GPU cache + speculative prefetch: `ImageCacheRuntime`;
- Compare pane/session business state: `CompareSessionRuntime`;
- PDF document/page/cache/search/prefetch state: `PdfSessionRuntime`;
- Sequence frame/playback/buffering/detection state: `SequenceSessionRuntime`;
- normal raster Edit session/recipe/preview state: `EditWorkspaceRuntime`;
- recipe disk-save protocol: `RecipeSaveRuntime`;
- folder scan / initial path resolution: `FolderBrowseRuntime`;
- temporary-group persistent/background maintenance: `TemporaryGroupRuntime`.

## Gate results in this environment

- `tools/validate_source.py`: PASS, 151 source files checked.
- Phase 1-5 ownership contracts: PASS.
- Shared async lifecycle contract: PASS.
- state/timing race contract: PASS.
- timer IDs: 19 unique, PASS.
- WM_APP message IDs: 61 unique, PASS.
- 21 portable C++ tests compiled with `-Wall -Wextra -Wpedantic -Werror` and executed: 21/21 PASS.
- The 59 pre-Phase-5 registered Python contracts were rerun against the Phase 4 baseline: 33 PASS / 26 existing FAIL, identical to Phase 4.
- Phase 4 PASS -> Phase 5 FAIL: 0.
- New Phase 5 ownership contract: PASS.

Windows/MSVC/GUI behavior is not claimed here and remains in `FINAL_WINDOWS_VALIDATION.md`.

## Size / structure observation

From the delivered Phase 4 ZIP to Phase 5:
- `main.cpp`: 50,475 -> 50,371 lines.
- `ViewerApp` class body: 43,898 -> 43,846 lines.

Line count is not the Gate. Most moved state is replaced by runtime access, so behavior orchestration still remains in `ViewerApp`.

## Important remaining architecture debt

Modularization V2 completes **business-state ownership**, not full behavior/API encapsulation. `ViewerApp` remains large because many feature procedures still live as window methods and several runtimes expose mutable state through reference accessors.

The next architecture layer, if pursued, should be a separate **Behavior/API Modularization** effort:
1. replace raw mutable reference accessors with intent-level methods;
2. move pure business procedures into the owning runtime/session;
3. keep Win32 message routing, HWND/D2D presentation geometry and cross-module coordination in `ViewerApp`;
4. separately modularize currently out-of-scope domains such as Auto Optimize, Chroma, Split, OCR, thumbnail-browser presentation/cache, monitor-color refresh, compression and disk Undo.

This remaining debt is not hidden as a Phase 5 PASS item. Phase 5 PASS means the V2 ownership Gate is satisfied; it does not mean `ViewerApp` has become a small dispatcher.
