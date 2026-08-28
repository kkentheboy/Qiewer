# Qiewer Asynchronous Ownership Matrix

Scope: Qiewer 4.5.167

Every asynchronous path must have one semantic owner and an explicit invalidation/commit/shutdown story. Platform-only interruption (`CancelSynchronousIo`, native handle waiting, HWND posting) may remain in `ViewerApp`; that does not transfer semantic ownership of the job state back to `ViewerApp`.

| Capability | Semantic owner | Request identity / generation | Cancel / invalid condition | Commit validation | Shutdown / completion |
| --- | --- | --- | --- | --- | --- |
| ordinary foreground image load | `ViewerPipelineRuntime` + `ImageLoadRuntime` | pipeline/load ticket and generation | navigation replacement, close, mode/source change | current ticket/source before display commit | owning worker/path is joined/accounted during viewer shutdown |
| ordinary full-detail upgrade | `ViewerPipelineRuntime` | upgrade lane ticket/generation | newer foreground/upgrade request, close, source change | current ticket before replacing visible detail | cancelled/invalidated then joined/accounted |
| ordinary speculative prefetch | `ViewerPipelineRuntime` + `ImageCacheRuntime` | prefetch ticket/batch reservation | foreground change, cache invalidation, close | current reservation/ticket before cache insertion | reservation completion clears in-flight accounting |
| Compare pane load | `CompareSessionRuntime` + `CompareAsyncRuntime` | per-pane load generation/ticket | pane replacement, Compare exit, newer load | `CanCommitLoad` / `DeliverLoadIfCurrent` | runtime queue/threads invalidated and joined; platform may interrupt native I/O |
| Compare detail upgrade | `CompareSessionRuntime` + `CompareAsyncRuntime` | per-pane upgrade generation/ticket | new load/upgrade, Compare exit, close | `CanCommitUpgrade` / `DeliverUpgradeIfCurrent` | runtime-owned bookkeeping; platform performs native I/O interruption when needed |
| PDF open document | `PdfSessionRuntime` + `PdfAsyncRuntime` | PDF session generation/ticket | PDF exit, newer open, close | current async ticket/session generation | PDF exit cancels tokens and invalidates generations |
| PDF page preview | `PdfSessionRuntime` + `PdfAsyncRuntime` | page request generation/ticket | newer page request, PDF exit, close | page generation/ticket and expected page | completion clears page busy/pending state; exit invalidates |
| PDF text extraction/search | `PdfSessionRuntime` + `PdfAsyncRuntime` | search generation/ticket | close search, PDF exit, newer extraction | current search generation/ticket | completion clears busy; cancellation invalidates generation |
| PDF gallery thumbnails | `PdfSessionRuntime` + `PdfAsyncRuntime` | gallery generation/ticket | gallery exit, newer batch, PDF exit | current gallery generation/ticket | batch busy/prefetch accounting cleared; tokens cancelled on exit |
| PDF Photoshop send | `PdfSessionRuntime` + `PdfAsyncRuntime` | Photoshop operation generation/ticket | cancel/exit/new operation | operation generation/ticket | progress/busy completion accounted; token cancelled on exit |
| PDF export | `PdfSessionRuntime` + `PdfAsyncRuntime` | export operation generation/ticket | cancel/exit/new export | operation generation/ticket | progress/busy completion accounted; token cancelled on exit |
| Sequence decode/playback | `SequenceSessionRuntime` and sequence/animation runtime | sequence/session generation/state | file/mode change, playback stop, close | session/frame identity before presentation | playback/decode ownership is stopped and session state reset |
| edit prepared proxy | `EditWorkspaceRuntime` / `UiAsyncGate` | prepare generation/ticket | workspace reset/close/new prepare | `CanCommitPrepare` / `DeliverPrepareIfCurrent` | workspace close invalidates; worker is joined/accounted by owner/platform integration |
| edit recipe preview | `EditWorkspaceRuntime` owns generation and worker collection | recipe preview generation | newer recipe preview, workspace reset, close | generation/revision/source identity before commit | runtime-owned worker collection is reaped/joined; Win32 synchronous I/O interruption is platform-side |
| recipe disk save | `RecipeSaveRuntime` | save generation + per-source generation token + recipe revision | newer save for source, cancel/drop queued, close | per-source latest generation/revision on completion | runtime owns queue, worker, pending count and failed snapshots; worker stop/join explicit |
| folder scan/fingerprint | `FolderBrowseRuntime` | browse/fingerprint state generation as applicable | folder/navigation replacement, close | current folder/fingerprint before publishing | runtime state cleared and worker/path shutdown coordinated |
| temporary-group thumbnail/fallback work | `TemporaryGroupRuntime` | group/item identity and runtime bookkeeping | group replacement/removal/close | current group/item before publish | runtime accounting cleared; workers joined through application shutdown coordination |
| OCR request | `OcrController` / OCR client path | OCR request/session identity | cancel/close/source change | current OCR request before overlay update | controller/client cancellation and overlay teardown |
| advanced preview background work | `AdvancedPreviewHost` / AdvancedPreview runtime | preview asset/session identity | preview exit/source replacement/close | current preview asset/session | host/runtime shutdown; D3D/D2D/platform resources released in owner layer |

## Rules enforced by final audit

- No second mutable generation/token/queue/cache with the same semantic meaning may exist in `ViewerApp`.
- Capability-specific queues are allowed only when the capability has genuinely distinct work semantics (for example PDF page rendering or Compare pane assignment).
- Late worker results must be rejected before visible/session state mutation.
- Native thread handles may be surfaced only for platform interruption/join integration; the semantic job state remains runtime-owned.
- A new background path must be added to this matrix and to an automated contract or documented manual-only Gate before it is considered complete.
