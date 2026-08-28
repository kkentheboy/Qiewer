# Qiewer Phase 0-10 Migration Ledger

Scope: Qiewer 4.5.167

This ledger records the original modularization plan against the current source tree. It is evidence for deletion/ownership review; it is not a substitute for Build/CTest or real Windows acceptance.

## Retired controller layer

The following former controller stems are intentionally absent from `src/` and are guarded by `tools/test_architecture_ownership_contract.py`:

| Retired stem | Replacement ownership |
| --- | --- |
| `viewer_cache_controller` | `ImageCacheRuntime` + viewer pipeline/cache integration |
| `viewer_compare_controller` | `CompareSessionRuntime` + `CompareAsyncRuntime` |
| `viewer_edit_controller` | `EditWorkspaceRuntime` / `EditSession` / `RecipeSaveRuntime` |
| `viewer_navigation_controller` | browse/navigation state + `ViewerPipelineRuntime` / `ImageLoadRuntime` |
| `viewer_ocr_controller` | `src/ocr/OcrController` and overlay implementation |
| `viewer_pdf_controller` | `PdfSessionRuntime` + `PdfAsyncRuntime` + `PdfDocumentSession` |
| `viewer_sequence_controller` | `SequenceSessionRuntime` + sequence/animation runtimes |
| `window_trace` | diagnostics/runtime-specific tracing; no production parallel controller |

A retired stem is not permitted to return as a second production path.

## Current principal owners

| Area | State owner | Notes |
| --- | --- | --- |
| ordinary foreground/upgrade/prefetch request authority | `ViewerPipelineRuntime` | shared request identity and stale-result gate |
| ordinary load state | `ImageLoadRuntime` | source/load lifecycle |
| CPU/GPU browse cache and prefetch accounting | `ImageCacheRuntime` | one cache policy owner |
| Compare pane/session state | `CompareSessionRuntime` | pane/layout/sync/follow/family navigation and Compare-specific async bookkeeping |
| PDF document/page/search/gallery state | `PdfSessionRuntime` | PDF-specific state/cache; D2D render-target resources remain presentation concerns |
| sequence playback/session | `SequenceSessionRuntime` | playback, resident frames and sequence state |
| raster edit workspace | `EditWorkspaceRuntime` containing `EditSession` | PSD/AI editors remain separate |
| async recipe save | `RecipeSaveRuntime` | queue, worker, generation, pending count, failed-save snapshots |
| folder browse/fingerprint | `FolderBrowseRuntime` | folder scan/fingerprint state |
| temporary group | `TemporaryGroupRuntime` | group/fallback/thumbnail bookkeeping |

## Phase-by-phase mapping

### Phase 0 - architecture standard

Canonical contract: `docs/QIEWER_ARCHITECTURE_STANDARD.md`.

### Phase 1 - dead-file audit

The retired controller stems above are absent and the ownership contract asserts they remain absent. Production CMake inputs use the runtime modules instead. Future deletions must retain the four-part evidence rule from the architecture standard.

### Phase 2 - ID/timer collision guard

`tools/test_timer_id_uniqueness_contract.py` protects timer identity uniqueness. Existing UI/source contracts continue to protect command/message routing that was previously audited.

### Phase 3 - common behavior standards

Shared request/cancel/current-result patterns are represented by `UiAsyncGate`, `ViewerPipelineRuntime`, Compare/PDF async runtimes and dedicated session runtimes. New asynchronous code must reuse these patterns or document why a capability-specific owner is necessary.

### Phase 4 - Navigation -> Loader -> Cache -> Prefetch -> Display

Ordinary viewing uses the viewer pipeline/load/cache runtimes. Prefetch remains speculative and must not become a second foreground path. Tests include image-load/cache ownership and common async authority contracts.

### Phase 5 - Compare

Compare owns Compare-specific pane/session and request bookkeeping. General image source/proxy/decode infrastructure remains shared. Contracts cover Compare session ownership and behavior.

### Phase 6 - PDF / Sequence

PDF and Sequence retain capability-specific session state while using the common stale-result/lifecycle rules. C++ runtime tests cover both session runtimes.

### Phase 7 - EditWorkspace

The normal raster workspace lifecycle is owned by `EditWorkspaceRuntime`; domain edit state/history is owned by its `EditSession`. PSD Quick Edit and AI Element Edit are separate capability implementations.

### Phase 8 - background lifecycle

Async owners are enumerated in `docs/ASYNC_OWNERSHIP_MATRIX.md`. Request generation/cancel/deliver/shutdown responsibilities must be explicit.

### Phase 9 - ViewerApp semantic slimming

The Gate is semantic, not a line-count target. `ViewerApp` is the composition/platform layer. Business/session storage listed in the principal-owner table must not be duplicated back into `ViewerApp`. Win32/D2D presentation resources and platform-only interruption remain allowed there.

### Phase 10 - final audit

Phase 10 requires source validation, full Windows MSVC Release build and full CTest plus the ownership/dead-code review above. Real Explorer/installer/visual acceptance remains separate.

## Validation evidence at the pushed baseline before this documentation commit

The Windows local validation report for `ea5f35e46ed4d7343b6c984e7344a8c1f38d9c7b` recorded:

- MSVC Release all-target build: PASS
- Source Validation: PASS (151 source files)
- CTest: PASS (98/98)
- independent Thumbnail Provider probe: PASS
- Git working tree: clean

The GitHub-hosted Windows job for the same baseline failed before any workflow step received a runner (`steps=[]`, no assigned runner). That event is tracked as an infrastructure-side Gate blocker, not as proof of a source failure or a passing remote Gate.
