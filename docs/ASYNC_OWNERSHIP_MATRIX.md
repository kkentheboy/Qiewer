# Qiewer Async Ownership Matrix

Status: **Current specialist detail**. The global writable-authority table is `QIEWER_OWNERSHIP_MATRIX.md`; this file only expands asynchronous lifecycles and must not contradict it.

| Async area | Begin / request owner | Cancel / supersede owner | Currentness / commit authority | Worker/executor | Shutdown owner |
| --- | --- | --- | --- | --- | --- |
| ordinary foreground/upgrade/prefetch | `ImageLoadRuntime` + `ViewerPipelineRuntime` | load/pipeline runtime | `ViewerPipelineRuntime`/current load generation | existing decode lanes | ViewerApp/runtime lifecycle |
| rapid-navigation sampled feedback | `ViewerApp` browse-key hold/session | `ViewerApp` invalidates `fastBrowseFeedbackSession_` on settle/leave/shutdown | feedback session + logical target generation/path checked before atomic presentation | dedicated below-normal feedback worker; shared-pool work at `Normal` | `ViewerApp` |
| Compare pane loads / sequential Native warm-up | `CompareSessionRuntime` / Compare async runtime | Compare runtime | Compare generation/ticket + pane identity; quality intent remains separate from queued/decoding state | shared decode infrastructure, one admitted Native upgrade at a time | Compare runtime/ViewerApp |
| Sequence load/playback | `SequenceSessionRuntime` | Sequence runtime | Sequence session generation/current frame state | sequence decode/playback workers | Sequence runtime/ViewerApp |
| PDF document open/page | `PdfSessionRuntime` | `PdfSessionRuntime` tokens/generations | `PdfSessionRuntime` page/document generations + requested page | PDF worker façade / existing async wrapper | PdfSessionRuntime + `PdfWorkerClient` |
| PDF text/search/gallery/export | `PdfSessionRuntime` | corresponding PdfSession generation/token | matching PdfSession generation and UI state | PDF worker/backend async | PdfSessionRuntime + worker client |
| raster edit preview | `EditWorkspaceRuntime` | workspace runtime | workspace/session current revision/request | recipe preview workers | `EditWorkspaceRuntime` |
| recipe save | `RecipeSaveRuntime` | save runtime | save generation/request bookkeeping | save worker | `RecipeSaveRuntime` |
| folder scan | `FolderBrowseRuntime` | folder owner | folder generation/fingerprint | scan worker | `FolderBrowseRuntime` |
| temporary group thumbnails | `TemporaryGroupRuntime` | temporary-group owner | group generation/current item | thumbnail/decode worker | `TemporaryGroupRuntime` |
| OCR | existing OCR owner | OCR owner | OCR request/current source | OCR worker | OCR owner/ViewerApp |
| RAW full decode | Host RAW load owner + RAW worker client | Host/worker process cancellation/lifetime | Host image-load/current-source generation | RAW worker; LibRaw unpack + RawCore/legacy fallback | Host RAW owner/client process lifecycle |
| 3D model/environment work | `AdvancedPreviewHost` | host queue/reset/navigation | `AdvancedPreviewHost::CompletionStillCurrent` / path+generation | `QiewerModelWorker` through `ModelWorkerPreviewBridge` | `AdvancedPreviewHost` / `ModelWorkerClient` |
| AI import/render | existing AiElementEdit capability | existing AI owner | existing AI document/session/current request | existing AI backend/worker + retained renderer | existing AI capability |
| PSD structure shadow | caller/PSD capability | caller | caller; snapshot is read-only | `CurrentBackend` | caller |

## Required invariants

- Begin captures the existing owner's request identity/generation.
- Cancellation belongs to that owner; a worker cannot mint a replacement generation.
- Worker completion is data, not authority.
- Commit validates generation plus capability-specific path/page/pane/object identity.
- Shutdown invalidates/cancels before resources/threads/processes disappear.
- Shared `GenerationTag` and IPC `RequestId` are transported metadata, not new state owners.
- `ResourceBudgetCoordinator` reclaim callbacks may cause an owner to evict resources, but the coordinator does not become that async/cache owner.