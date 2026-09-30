# Qiewer Phase 0-10 Migration Ledger

> **Status: Historical / Superseded.** This ledger describes the earlier 4.5.167 modularization baseline. It is retained for traceability only and is not a current ownership standard. Use `docs/QIEWER_ARCHITECTURE_STANDARD.md` and `docs/QIEWER_OWNERSHIP_MATRIX.md` for Final HEAD.

Scope: Qiewer 4.5.167 historical baseline

This ledger records the original modularization plan against the source tree of that phase. It is evidence for deletion/ownership review; it is not a substitute for current Build/CTest, current architecture docs or real Windows acceptance.

## Retired controller layer at that phase

The following former controller stems were intentionally absent from `src/` and guarded by `tools/test_architecture_ownership_contract.py`:

| Retired stem | Historical replacement ownership |
| --- | --- |
| `viewer_cache_controller` | `ImageCacheRuntime` + viewer pipeline/cache integration |
| `viewer_compare_controller` | `CompareSessionRuntime` + `CompareAsyncRuntime` |
| `viewer_edit_controller` | `EditWorkspaceRuntime` / then-`EditSession` / `RecipeSaveRuntime` |
| `viewer_navigation_controller` | browse/navigation state + `ViewerPipelineRuntime` / `ImageLoadRuntime` |
| `viewer_ocr_controller` | `src/ocr/OcrController` and overlay implementation |
| `viewer_pdf_controller` | `PdfSessionRuntime` + `PdfAsyncRuntime` + `PdfDocumentSession` |
| `viewer_sequence_controller` | `SequenceSessionRuntime` + sequence/animation runtimes |
| `window_trace` | diagnostics/runtime-specific tracing; no production parallel controller |

A retired stem was not permitted to return as a second production path.

## Historical principal owners

| Area | State owner at this phase | Notes |
| --- | --- | --- |
| ordinary foreground/upgrade/prefetch request authority | `ViewerPipelineRuntime` | shared request identity and stale-result gate |
| ordinary load state | `ImageLoadRuntime` | source/load lifecycle |
| CPU/GPU browse cache and prefetch accounting | `ImageCacheRuntime` | one cache policy owner |
| Compare pane/session state | `CompareSessionRuntime` | Compare-specific state/async bookkeeping |
| PDF document/page/search/gallery state | `PdfSessionRuntime` | PDF-specific state/cache |
| sequence playback/session | `SequenceSessionRuntime` | playback, resident frames and sequence state |
| raster edit workspace | `EditWorkspaceRuntime` containing then-`EditSession` | later evolved in place to `DocumentSession` |
| async recipe save | `RecipeSaveRuntime` | queue, worker, generation, pending count, failed-save snapshots |
| folder browse/fingerprint | `FolderBrowseRuntime` | folder scan/fingerprint state |
| temporary group | `TemporaryGroupRuntime` | group/fallback/thumbnail bookkeeping |

## Phase mapping

This phase established the initial Viewer/runtime ownership, dead-controller guard, timer/id contracts, Compare/PDF/Sequence/Edit runtime boundaries and async lifecycle evidence. It pre-dates the final ImageSurface/Color/Resource/Document/PSD/AI/Process/worker/RawCore architecture delivered by PR03-PR13 and PR06B.

## Historical validation evidence

The local Windows report for `ea5f35e46ed4d7343b6c984e7344a8c1f38d9c7b` recorded:

- MSVC Release all-target build: PASS
- Source Validation: PASS (151 source files)
- CTest: PASS (98/98)
- independent Thumbnail Provider probe: PASS
- Git working tree: clean

The then-hosted Windows attempt did not receive a runner. PR00A later superseded that execution model with the current self-hosted Gate.

## Do not use as current architecture

Final HEAD added or changed major contracts after this ledger: `ImageSurface`/`ImageRendition`/`GenerationTag`, resource pressure coordination, `QiewerDocument`/`DocumentSession`, PSD backend normalization, AI neutral/retained structures, shared IPC, 3D worker isolation, ordinary PDF worker façade, production RawCore and optional CUDA. Those are documented only in the PR14 current-document set.
