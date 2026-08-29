# Qiewer Architecture Standard

Version scope: Qiewer 4.5.167

This document is the long-lived architecture contract for the viewer core. It describes ownership, call direction, asynchronous invalidation, and the boundary between platform/UI code and business/runtime code. A refactor phase is not complete merely because code moved to another file; the rules below must remain true in source and tests.

## 1. Top-level ownership

`ViewerApp` is the Win32 composition root. It may own HWND/D2D presentation resources, translate Windows messages, route input, coordinate top-level modes, and perform platform-only operations that cannot live in portable runtimes.

Business/session state belongs to one dedicated owner. The current major owners are:

- `ViewerPipelineRuntime`: foreground/upgrade/prefetch request authority and stale-result validation for ordinary viewer loading.
- `ImageLoadRuntime`: ordinary image-load request state.
- `ImageCacheRuntime`: CPU/GPU browse-cache policy and prefetch accounting.
- `CompareSessionRuntime`: Compare pane/session state, Compare-specific pending work, generations, and worker bookkeeping.
- `PdfSessionRuntime`: PDF document/page/search/gallery operation state and PDF-specific cache/request authority.
- `SequenceSessionRuntime`: sequence playback/session state.
- `EditWorkspaceRuntime`: normal raster edit-workspace lifetime, prepared-proxy authority, save/recipe integration, and ownership of the active raster document/session pair.
- `QiewerDocument`: persistent editable document content for the active raster document: canvas, object identity/structure, transform, mask/resource references, visibility/compositing fields, and content snapshots. It does not own UI/session state, workers, Undo/Redo, dirty state, or request generations.
- `DocumentSession`: the one writable history/dirty/revision authority for the active raster document. PR07 evolves the previous `EditSession` authority in place; the temporary `EditSession` source alias is not a second owner or second storage copy.
- `RecipeSaveRuntime`: asynchronous recipe-save queue, worker, generations, pending accounting and failed-save snapshots.
- `FolderBrowseRuntime`: folder-scan/fingerprint state.
- `TemporaryGroupRuntime`: temporary-group state and thumbnail/fallback bookkeeping.

The same business state must not also exist as a second mutable copy in `ViewerApp` or another runtime. In particular, a document must not acquire a second writable history/dirty/revision authority beside `DocumentSession`.

## 2. Main viewer call direction

The normal browse/display chain is:

`Navigation -> ViewerPipelineRuntime / ImageLoadRuntime -> decoder -> ImageCacheRuntime -> display commit -> speculative prefetch`

Rules:

1. Navigation selects intent; it does not implement a private loader or cache.
2. A request receives one request identity/generation authority.
3. Decoding may run in a worker, but the result is not presentation-authoritative until the owning runtime accepts it as current.
4. Cache insertion and cache lookup belong to the cache owner; callers must not keep a parallel cache with the same semantic key.
5. Prefetch is speculative and must never become a second foreground navigation path.
6. Stale results are dropped before they mutate the visible state.

## 3. Common asynchronous lifecycle

Every important asynchronous path must be auditable as:

`Begin -> identify -> cancel/invalidate -> work -> validate current -> deliver/commit -> account completion -> shutdown/join`

Required properties:

- request identity is monotonic or otherwise unambiguous;
- cancellation and generation invalidation agree on which result is current;
- completion accounting cannot underflow or leave a permanent busy state;
- queued work can be discarded during shutdown;
- a late result cannot overwrite a newer request;
- worker lifetime has an explicit stop/join path;
- `CancelSynchronousIo` and similar Win32-only interruption remain platform operations even when the worker itself is runtime-owned.

`UiAsyncGate`, `ViewerPipelineRuntime`, Compare/PDF async runtimes and the save runtime are the shared patterns. New code should extend these patterns rather than create another independent request/cancel protocol.

## 4. Compare boundary

Compare owns Compare-specific state: pane assignment, active pane, layout, synchronization/follow flags, family navigation, pane transforms, Compare request generations and Compare worker bookkeeping.

Compare must not implement a second general-purpose image decoder/cache contract. It may orchestrate Compare-specific loads using the shared image-load source/proxy/decoder infrastructure. D2D presentation objects may remain in `ViewerApp` when their lifetime is tied to the render target.

## 5. PDF and Sequence boundary

PDF and Sequence are capabilities, not alternate copies of the ordinary viewer.

- PDF owns PDF document/page/search/gallery state and PDF-specific page caches.
- Sequence owns playback/frame/session state.
- Both reuse the common stale-result/lifecycle rules.
- PDF UI-only state may be surfaced through the PDF runtime, but request generations, cancellation tokens, queues and caches have one storage owner only.
- D2D/Win32 presentation lifetime stays in the platform/UI layer when it cannot be portable.

## 6. Edit boundary

`EditWorkspaceRuntime` owns the lifetime of the normal raster edit workspace. Persistent document content lives in `QiewerDocument`; editable action/history state has one writable history/dirty/revision authority, `DocumentSession`. PR07 intentionally evolves the previous `EditSession` in place rather than introducing a parallel session. Existing raster render/save helper names may remain during migration when they refer to the same state and behavior.

For the PR07 raster adapter, entering the normal raster workspace creates one raster-root `QiewerDocument` from the current source and keeps existing non-destructive raster edit behavior under `DocumentSession`. Leaving the workspace resets that document. Persistent document content must not absorb UI-only tool state, worker lifetime, busy flags, or asynchronous request ownership.

PSD Quick Edit and AI Element Edit remain separate editors in PR07. They are not attached to `QiewerDocument`/`DocumentSession` until their dedicated migration work; they share shell/theme/integration conventions where appropriate but are not routed through the normal raster session prematurely.

Recipe preview/save background work must have an explicit owner. Save queue/generation/failure accounting belongs to `RecipeSaveRuntime`; the Win32/WIC disk commit may stay in `ViewerApp` as a platform operation.

## 7. Presentation-state exception

The architecture rule is about semantic ownership, not mechanical line count. It is valid for `ViewerApp` to own:

- HWND/control handles;
- D2D brushes/bitmaps/render targets tied to the current render target;
- transient pointer/drag coordinates;
- top-level mode-transition animation state;
- platform cancellation calls that require native thread handles.

It is not valid for `ViewerApp` to regain a second copy of session/business state merely to simplify a call site.

## 8. Source hygiene and dead-code removal

A source/controller is removable only after all four checks are satisfied:

1. it is absent from production build inputs;
2. no production source includes it;
3. no production call site references its symbols;
4. replacement behavior is covered by a source contract, C++ test, or documented manual-only acceptance item.

Deleted `viewer_*_controller` files must not return as a parallel architecture.

## 9. Phase completion Gate

A modularization phase is complete only after:

1. ownership/call-chain audit;
2. source validation;
3. relevant C++/contract tests;
4. Windows MSVC Release build;
5. full CTest with no prior PASS becoming FAIL.

`Phase 10 / architecture complete` additionally requires the repository audit records to match the current source. GitHub-hosted CI and local Windows validation are reported separately; a runner that never starts is not a source failure and is not a passing Gate.

Real Explorer, installer, DPI/multi-display and visual behavior remain a separate final Windows acceptance layer and cannot be inferred from source/CTest alone.
