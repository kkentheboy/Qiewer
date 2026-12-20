# Qiewer Ownership Matrix

Status: **Current**. This matrix expands `QIEWER_ARCHITECTURE_STANDARD.md`. A row identifies the writable authority; transport/adapters/workers do not inherit that authority merely because they execute work.

Ordinary cache and folder indexes use the typed `LogicalPathKey` defined by
`path_utils` (path semantics are specified in `QIEWER_DATA_AND_COLOR_CONTRACT.md`).
`FolderBrowseRuntime` owns the folder policy attributes and trusted fingerprint
snapshots received from background scan/load work; `ImageCacheRuntime` owns
CPU/GPU quality residency, prefetch/in-flight and protection keyed by that value.
Neither owner manufactures another physical identity or generation. UI lookup
reads the folder snapshot only. Invalidation clears matching queued/failure
bookkeeping but retains active prefetch ownership until the worker unwinds.

ImageLoadRuntime also retains its latest accepted Upgrade request snapshot,
including explicit priority promotion, until exact-ticket failure/discard or UI
receipt. ViewerApp checks the existing Upgrade pipeline authority before reusing
equivalent Native work. The snapshot owns no pixels, file identity, new generation
or scheduler; pending presentation remains with its existing UI owner.

| State / resource | Current owner | Writer | Readers | Generation authority | Cancel authority | Cache authority | Shutdown owner | Process location |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Viewer composition / Win32 presentation | `ViewerApp` | `ViewerApp` presentation code | capability runtimes/render path | current browse generation is delegated to the owning load/runtime path | ViewerApp coordinates owner shutdown | active D2D presentation resources only, including max-texture tile sets rebuilt from owner-retained CPU pixels; never a business/decode cache | `ViewerApp` | Host |
| ordinary browse wheel-group anchor / target / animation clock / wheel interaction leeway | existing `ViewerApp` view transform | production wheel and transform handlers | existing zoom animation / quality request path | carries the existing generation and interaction revision for JPEG quality timing | ViewerApp navigation, mode/view changes, pan, resize and close | none | `ViewerApp` | Host |
| Loading/status presentation leases | `ViewerApp` local `OverlayLeaseManager` | ViewerApp begin/update/exact completion | title/viewport projection | carries existing request id; local sequence owns presentation lifetime only | originating task cancellation through ViewerApp | none | ViewerApp closes admission and clears leases | Host |
| ordinary foreground/upgrade/prefetch eligibility | `ViewerPipelineRuntime` | `ViewerPipelineRuntime` | load/decode/presentation integration | existing viewer pipeline/load authority | pipeline/load runtime | none | owning ViewerApp/runtime | Host |
| ordinary image load lifecycle | `ImageLoadRuntime` | `ImageLoadRuntime` methods | ViewerApp/pipeline | `ImageLoadRuntime` | `ImageLoadRuntime` | no separate cache | owning ViewerApp/runtime | Host |
| ordinary browse CPU/GPU cache | `ImageCacheRuntime` | `ImageCacheRuntime` | viewer pipeline/presentation | carries request generation; does not mint a second generation | owner-specific in-flight cancellation | `ImageCacheRuntime`: CPU Proxy + Native dual residency; GPU Proxy base + bounded Native-recent residency with Proxy floor | owning ViewerApp/runtime | Host |
| Compare panes/layout/current items/candidate strip | `CompareSessionRuntime` | `CompareSessionRuntime` | ViewerApp/Compare render | `CompareSessionRuntime` generation/ticket state | Compare runtime/async owner | Compare-local session Proxy cache + visible/recent Native working set + path-only `candidatePool_` (`<= 64`, strip renders via thumbnail cache without decoding hidden full images); no global cache authority | Compare runtime/ViewerApp | Host |
| Collage workspace items/style/layout/Undo | `CollageSession` | `CollageSession` (called by `ViewerApp` / `collage_ui.inc`) | `ViewerApp` Collage workspace | `ViewerApp` `collageGeneration_` | `ViewerApp` increments `collageGeneration_` & drains mailboxes on mode exit/export/close | bounded 1024px preview proxies local to `ViewerApp` (`collagePreviewImages_` / `collagePreviewBitmaps_`); never `ImageCacheRuntime` | `ViewerApp` (`DrainCollageCompletions` / `ClearCollageSessionResources`) | Host |
| Sequence playback/resident frames | `SequenceSessionRuntime` | `SequenceSessionRuntime` | ViewerApp/sequence render | `SequenceSessionRuntime` | Sequence runtime | Sequence-local frame/GPU policy | Sequence runtime/ViewerApp | Host |
| PDF document/page/search/gallery/zoom/fit/spread/selection | `PdfSessionRuntime` | `PdfSessionRuntime` behavior methods | ViewerApp/PDF async façade | `PdfSessionRuntime` (`generation_`, page/search/gallery/export generations) | `PdfSessionRuntime` tokens | Host PDF session cache plus worker-local backend cache, each owned locally | `PdfSessionRuntime`/ViewerApp; worker client shutdown for process | Host authority + worker execution |
| ordinary PDF parse/render/text backend work | PDF worker using `PdfDocumentSession` | worker backend state only | `PdfWorkerClient` | **none**; request carries Host generation | Host request/token; transport reset on failure | worker-local render cache/quota | `PdfWorkerClient` | Worker |
| raster edit workspace lifecycle | `EditWorkspaceRuntime` | `EditWorkspaceRuntime` | ViewerApp/edit UI | workspace/runtime generation as defined by existing path | `EditWorkspaceRuntime` | preview resources owned by workspace/runtime | `EditWorkspaceRuntime` | Host |
| document selection/history/Undo/Redo/dirty/revision | `DocumentSession` | `DocumentSession` | edit UI/render/save | session revision/generation semantics | workspace/session owner | history owned by `DocumentSession` | `EditWorkspaceRuntime` | Host |
| Restore SDK execution context | `RestoreExecutionService` owned by `ViewerApp` | `RestoreExecutionService` | Auto Optimize adapter | request generation remains with the caller | owning ViewerApp/workspace path | `RestoreArtifactCache` owned by ViewerApp; SDK context has no business cache | `ViewerApp` after caller workers join | Host |
| standalone batch conversion jobs | compression UI `DialogState` | UI thread applies task/option/result transitions | batch dialog controls | local run id and stable row id; no viewer generation | dialog cancel flag, frozen options while running | dialog-owned small thumbnails and bounded transient conversion images | dialog cancels, drains results and joins its bounded worker pool before destruction | Host |
| persistent document canvas/object tree/resources/metadata | `QiewerDocument` | document import/adaptation/content mutation only | DocumentSession/render adapters | `contentRevision`; not async generation | none | referenced resources stay with their resource owner | containing document/workspace | Host |
| recipe save queue/pending/failure snapshots | `RecipeSaveRuntime` | `RecipeSaveRuntime` | edit UI/lifecycle | `RecipeSaveRuntime` | `RecipeSaveRuntime` | save queue only (including pending browse preview & detached `EditSession` failure snapshots) | `RecipeSaveRuntime` | Host |
| folder scan/fingerprint state | `FolderBrowseRuntime` | `FolderBrowseRuntime` | ViewerApp | owner-local generation/ticket | owner | owner-local scan state | `FolderBrowseRuntime` | Host |
| temporary group/fallback/thumbnail bookkeeping | `TemporaryGroupRuntime` | `TemporaryGroupRuntime` | ViewerApp | owner-local generation/ticket | owner | owner-local | `TemporaryGroupRuntime` | Host |
| OCR request/overlay lifecycle | existing OCR controller/runtime | OCR owner | ViewerApp/overlay | OCR owner | OCR owner | OCR-local | OCR owner/ViewerApp | Host |
| PSD production edit/model/save state | existing PsdQuickEdit model/UI | existing PSD capability | PsdQuickEdit UI (`PsdWorkspaceReadiness`; browse readiness is separate from edit readiness) | existing PSD capability | existing PSD capability | existing PSD resources | PSD capability host | Host |
| PSD normalized structure | `IPsdBackend` implementation (`CurrentBackend`) result | backend creates immutable snapshot | PSD adapter/tests | none | caller | none | caller | Host |
| PSD `QiewerDocument` adaptation | read-only adapter result | `ToQiewerDocument` during adaptation | diagnostics/future shared document consumers | none | caller | resource references only | caller | Host |
| AI production object identity/edit state | existing AiElementEdit system / `AiElementDocument` | existing AI capability | AI UI/render | existing AI worker/session authority | existing AI capability | existing AI resources | existing AI host/worker lifecycle | Host + existing AI worker where applicable |
| AI neutral geometry/text/style/provenance | neutral normalizer output | importer/normalizer | retained scene/document shadow | none; carries provenance | caller | neutral content owner | caller | Host |
| AI retained visibility/spatial/dirty rendering state | `AiRetainedScene` inside existing AI capability | existing AI render/edit bridge | retained renderer | does not create a second session generation | existing AI capability | retained-scene local structures | AI capability | Host |
| RAW full decode execution | existing RAW worker | RAW worker | host RAW load path | Host request/generation remains authority | Host/worker lifecycle | RAW worker/core workspace | RAW worker parent/client | RAW worker process |
| RawCore camera/raw-domain -> Working math | RawCore call within RAW worker | RawCore | RAW legacy-surface/display adapter | none | caller | transient CPU/CUDA workspace | caller/RAW worker | RAW worker process |
| CUDA RawCore workspace | CUDA backend | CUDA driver for current request | RawCore | none | caller/fault fallback | CUDA backend workspace/budget | RawCore/worker teardown | RAW worker process/GPU |
| AdvancedPreview current path/mode/generation/presentation/material preset | `AdvancedPreviewHost` | `AdvancedPreviewHost` | ViewerApp/bridge | `AdvancedPreviewHost` reuses Qiewer current path+generation | `AdvancedPreviewHost` (`OnCurrentFileChanged`, `LeaveAdvanced`) | host/bridge-owned presentation references | `AdvancedPreviewHost` | Host |
| heavy 3D scene/render execution | model worker through `ModelWorkerPreviewBridge` | model worker scene and render resources | bridge/host | **none**; receives Host generation | Host resets/releases worker or signals `CancelActiveModelIo`; transport reset | worker scene/texture resources (cleared on `ReleaseScene`/reload) | `ModelWorkerClient` / `AdvancedPreviewHost` | Worker |
| shared IPC surface and handle lease | creating worker + receiving client lease wrapper | worker creates resource; client owns transferred handle lifetime | host presentation bridge | carried generation only | request owner | resource lease is not a business cache | client releases/reset; worker releases resource | Both |
| resource pressure coordination | `ResourceBudgetCoordinator` instance bound by composition owner | coordinator updates quota/usage and invokes callback | registered resource owners | none | none | **not a cache owner** | composition owner | Host |

`RecipeSaveRuntime` also owns the request transition that arbitrates cancel
versus file commit, exact terminal accounting and undelivered fallback results.
Its logical source keys carry the ingested CasePolicy. A reservation that fails
before queue admission is cancelled without decrementing another request's
pending count. Queue admission claims pending ownership only after storage succeeds;
dropping queued generations clears only their own source bookkeeping. A request
already Committing retains its transaction and eventual terminal responsibility.
Folder similarity queue/dedup registration carries the owning generation under
one mutex; an older completion cannot erase a newer generation's registration.
Compare role swaps retire old tickets while preserving the content's quality and
pending actual-size intent. Failed upgrade delivery records the exact ticket in
the existing async owner; only UI-owner consumption settles the pane state.
Compare wheel input received during a pane replacement is retained per role with
the current load generation and pending source. The accepted result must still
match both before the input is consumed. A Sync-off commit starts the new pane at
Fit, then replays the captured wheel events on that pane only. With Sync on,
events already applied to a committed pane are not repeated; events received
while the target was empty are replayed on the accepted pane without propagating
to peers again. Explicit Fit/Actual clears this pending input, and supersede,
failure, role swap or shutdown retires it with the load.

Clipboard copy transports a captured DocumentSession rendition: Session
state/source currentness stays with EditWorkspaceRuntime, while ViewerApp owns
its copy request/mailbox. PDF page failed-post results and scalar terminals are
consumed by ViewerApp's existing completion timer; only its UI thread invokes
PdfSessionRuntime page completion and queued-page continuation.
File-backed HDR clipboard and OCR jobs use those same request and identity
owners. They request a static rendition and leave the browse pixels with
`AdvancedPreviewHost`. ViewerApp's ordinary viewport owns fit, zoom and pan
for static HDR, and PreviewCore receives the destination rectangle for display.

Full Editor and QuickOverlay keep the same EditWorkspaceRuntime source and
DocumentSession until the existing workspace exit completes. OperationGate
refuses browse navigation and source replacement while that workspace is active,
including clean, saving and exiting states. It does not reset or discard history
as a side effect of a wheel, direct jump, Open, drop or paste request.

The running-image panel's existing row projection owns its small peer rendition
and active D2D bitmap as presentation resources only. Queries carry the existing
request id, source HWND/PID and file identity; panel generation/current-self
checks admit results. Pixels never enter the ordinary thumbnail/source caches,
so unsaved peer pixels cannot replace the disk-image authority. Device loss
releases peer GPU resources and reconstructs them from the retained row pixels.
An HDR self card also keeps a bounded row rendition sampled from the
identity-matched PreviewCore payload.

ViewerApp performs rendering/transactions and owns transport mailboxes; neither
the mailbox nor `FileCommitTransaction` becomes a generation or save authority.
PSD's existing native owner allocates monotonic history node identities and
retains the accepted opened-source version. AI UI and PBR Host capture output
authorization; their workers only encode and execute it through the shared
physical transaction. Ordinary deletion Undo remains in ViewerApp's existing
record/stack. Undelivered or uncertain disk effects retain private recovery
copies and descriptive notes without creating a new Session or startup writer.
Settings disk writes derive owned keys from the existing encoded settings
document; persistence merge and DPAPI protection retain their existing owners.
An undecodable OCR secret remains stored as its original ciphertext on unrelated
saves; only an explicit secret-key edit can clear/replace it through DPAPI.
Temporary-group store load status controls admission to mutation, while its
runtime remains the sole owner of the UI projection. Editor detection and its
pending launch intent remain in the existing ViewerApp integration.

Temporary-group export remains a serialized ViewerApp request, separate from
the TemporaryGroupRuntime collection state. Its executor uses CopyFileEx with
COPY_FILE_FAIL_IF_EXISTS and PROGRESS_CANCEL. Copy failure/close never grants
permission to delete the destination pathname. Completed copies stay published;
the result partitions requested items into completed, failed and cancelled.
The existing UiPayloadMailbox and owner-completion timer retain failed-post
results until consumption; shutdown joins the producer before closing the mailbox.

AI export authorization stays with the existing AiElementEdit UI/session.
Existing-target confirmation captures a protected object identity before asking
the user; the worker carries that expected version to ReplaceSource. New outputs
use PublishNew. The document rejects a source-object alias independently of UI.
Its existing render generation cancels work before commit; a submitted transaction
settles without compensating deletion of the published output. PDF/AI Photoshop
terminal transport uses the existing ViewerApp mailbox/timer; retained temporary
directories and committed outputs survive stale results, failed posts and close.

AtomicFileWriter's OwnedTemporaryFile is an execution adapter: CREATE_NEW,
creator-handle I/O, handle-bound cleanup and explicit replace/no-replace rename.
SettingsPersistenceStore retains its process/named locks, disk merge, unknown
keys, migration and DPAPI rules. Its profile-API adapter pins a CREATE_NEW object
without DELETE access while profile APIs write; after capturing the final handle
identity it closes and hands publication/cleanup to FileCommitTransaction.
No settings commit is blindly retried after physical submission becomes uncertain.

Explorer order clarification:

- FolderBrowseRuntime also owns the accepted explicit ordered input source for
  multi-file drops. InitialPathResolveRequest transports the uncommitted paths;
  ViewerApp confirms dirty edits before installation and copies the committed
  owner source into its existing navigation projection. Installation cancels
  old scan tickets, deferred scans and order work. Ordinary Open clears the
  explicit source only when its replacement commits. File-result refresh keeps
  the collection instead of expanding it into a directory.

- `FolderBrowseRuntime` retains the transient bounded path/key/index window,
  derived local navigation index and independent order executor. The executor
  carries the existing folder scan ticket/generation; it creates no FolderModel
  or generation authority. The full local scan continues independently.
- The startup caller captures a possible Explorer HWND only when the foreground
  process is its Explorer parent. The background reader verifies the exact live
  view, folder, focused/selected opened file, sort/group signature and item count.
  Explicit internal Open may bind a single matching live directory view without
  requiring the dialog file to be Explorer-selected; two matching views remain
  ambiguous. Subsequent bursts validate metadata off the UI thread and reacquire
  around the current image after sort/group changes. Missing or ambiguous
  provenance uses local sorting. COM interfaces are released
  before delivery, including cancellation/failure paths.
- `ViewerApp` owns order-result transport in the existing `UiPayloadMailbox` and
  commits only under the folder ticket/generation. Shutdown closes transport,
  cancels the folder authority and stops/joins the executor before member teardown.
  Invalid or closed sources stop extension without rolling back accepted presentation.

RAW/JPEG browse-group membership, physical-index mapping and representatives are
rebuildable FolderBrowseRuntime projections of the complete directory list.
The list can come from a committed full scan, a complete non-truncated
large-folder navigation enumeration (with any injected missing current path
excluded from pairing so deleted entries cannot form a group), or that scan
plus a current Split publication, save, delete or restore with known paths and
identities and unchanged RAW companion stems. ViewerApp adapts that projection
to existing navigation and bounded Explorer order; it does not own a second
directory list. Navigation enumeration alone never sets `CompleteFolderProjectionPolicy()` or
fabricates `FileIdentityRecord` fingerprints; `FolderFileFingerprint` defaults
to `Unverified`, Explorer order writes `ExplorerOrder`, and only verified
full-folder scanning sets `FullScan` and `IdentityVerified`. Ordinary decode/prefetch
preserves an existing `FullScan` provenance only when the physical identity still
matches, and revokes it on mismatch. Partial/provisional, merge-conflicted,
truncated or expanded unknown inputs invalidate eligibility until complete scan
evidence is committed again; thumbnail/recursive scan generation advances preserve
the committed ordinary enumeration state without upgrading unverified scans.
Settings persistence owns grouping enablement (default on, migrated through the
existing defaults revision), the independent direct-open preference, and the
one-time RAW-to-JPG notice acknowledgement. The settings transaction claims the
notice across hosts. ViewerApp presents it only for the current painted result.
FolderBrowseRuntime owns paired-member choice:
JPG by default, or RAW after an accepted format-button switch. Its
RawJpegBrowsePreference adapter transports that preference through a per-user,
Windows-session named memory mapping held only by viewer hosts. Representatives
read it live; the last host exit releases it, so the next host starts with JPG.
No format preference is written to disk. Initial-path work carries a captured
choice and reuses the same one-to-one projection; complete scan acceptance
reconciles the choice without replacing dirty edits. Navigation/source
generation, file-operation identity and save/recovery ownership stay unchanged.

Thumbnail synchronization clarification:

- ViewerApp owns `thumbnailImageCache_` and its typed operations. UI bitmap
  ownership and `viewer.thumbnail-cache` CPU/bitmap accounting stay independent
  of ImageCacheRuntime's ordinary quality residency. A returned shared snapshot
  retains pixels only; it cannot authorize later publication.
- `StoreThumbnailImageIfCurrent` rechecks the original prefetch epoch, ticket
  cancellation, shutdown and captured monitor profile under the shared cache
  mutex before thumbnail/fingerprint publication and trim. FolderBrowseRuntime
  still writes its own fingerprint through `UpsertFolderFingerprint`.
- Invalidation advances the existing epoch before erasing folder identities and
  thumbnails. Thus a previously admitted writer is erased, or a later old-epoch
  writer is rejected; it cannot restore the invalidated thumbnail fingerprint.
- The retained lock order is cache mutex -> folder fingerprint mutex; folder
  methods do not call back into the cache. No generic locked callback is exposed.
  The same-lock active/current protection check is carried by ImageCacheRuntime's
  noncopyable `ThumbnailSyncLease`; it exposes presentation protection and prefetch
  epoch/stop predicates, without a mutex handle or generic callback API. All
  production and controlled-test callers use it; public `CacheMutex()` is removed.
  CPU thumbnail residency has not migrated to another owner.
- Seven heavy-operation lanes share only cancellable RAII acquisition. OCR,
  RecipeSaveRuntime, Compare, compression, external-editor preparation and recipe
  preview retain their original cancellation, currentness, terminal and join
  responsibilities. The helper neither schedules work nor creates generations.

## Async lifecycle execution detail

This table is part of the same ownership Authority. It expands executor/request lifecycle details without creating a second ownership matrix.

| Async area | Begin / request owner | Cancel / supersede owner | Currentness / commit authority | Worker/executor | Shutdown owner |
| --- | --- | --- | --- | --- | --- |
| ordinary foreground/upgrade/prefetch | `ImageLoadRuntime` + `ViewerPipelineRuntime` | load/pipeline runtime | `ViewerPipelineRuntime`/current load generation | existing decode lanes | ViewerApp/runtime lifecycle |
| rapid-navigation sampled feedback | `ViewerApp` browse-key hold/session | `ViewerApp` invalidates `fastBrowseFeedbackSession_` on settle/leave/shutdown | feedback session + logical target generation/path checked before atomic presentation | dedicated Win32 NORMAL feedback worker; shared-pool work at `Interactive` | `ViewerApp` |
| Compare pane loads / sequential Native warm-up | `CompareSessionRuntime` / Compare async runtime | Compare runtime | Compare generation/ticket + pane identity; quality intent remains separate from queued/decoding state | shared decode infrastructure, one admitted Native upgrade at a time | Compare runtime/ViewerApp |

ViewerApp stages the GPU resources for one large Compare Native replacement at
a time. CompareSessionRuntime retains the accepted CPU result and its role
upgrade ticket until the atomic presentation swap.
| Sequence load/playback | `SequenceSessionRuntime` | Sequence runtime | Sequence session generation/current frame state | sequence decode/playback workers | Sequence runtime/ViewerApp |
| PDF document open/page | `PdfSessionRuntime` | `PdfSessionRuntime` tokens/generations | `PdfSessionRuntime` page/document generations + requested page | PDF worker façade / existing async wrapper | PdfSessionRuntime + `PdfWorkerClient` |
| PDF high-zoom `SourceRect` region tile | `ViewerApp` presentation overlay + `PdfSessionRuntime` session/generation | `PdfSessionRuntime` document generation + `ViewerApp` region request generation/cancel token | matching document generation, page index, region generation, and file identity (`PdfAsyncKind::PageRegion`) | `QiewerPdfWorker.exe` v1.4 (`foregroundChannel_`) / in-process fallback only when unavailable | `ViewerApp` (`ClearPdfRegionTile` / `ReleaseCurrentImagePresentation`) + `PdfWorkerClient` |
| PDF text/search/gallery/export | `PdfSessionRuntime` | corresponding PdfSession generation/token | matching PdfSession generation and UI state | PDF worker/backend async | PdfSessionRuntime + worker client |
| raster edit preview | `EditWorkspaceRuntime` | workspace runtime | exact settled request/state or same-gesture intermediate epoch and monotonic presentation request; source/document/context always match | one serial preview executor plus one latest pending; exact-request cancellation; one retained gesture/view Working input; recipe-upgrade workers remain separate | `EditWorkspaceRuntime`, then Viewer retires mailbox payloads after join |
| OpenCV image restore | `ViewerApp` (`RestoreExecutionService` / `RestoreArtifactCache`) + `EditWorkspaceRuntime` | edit workspace request/generation | exact request generation + source/document/context epoch (`CanCommit`) | `QiewerRestoreWorker.exe` (protocol 1.0, execution-only) with guarded in-process fallback only when unavailable | `ViewerApp` / `RestoreWorkerClient` |
| recipe save | `RecipeSaveRuntime` | save runtime | save generation/request bookkeeping | save worker | `RecipeSaveRuntime` |
| Collage preview & full-res export | `ViewerApp` (`collage_ui.inc`) | `ViewerApp` (`collageGeneration_`) | `collageGeneration_` match + `IsCollageMode()` (for previews) | WIC decode + `ScaleImageToDimensions` + `SaveImageToChosenPath` on auxiliary worker | `ViewerApp` increments `collageGeneration_`, drains mailboxes, joins auxiliary threads |
| folder scan | `FolderBrowseRuntime` | folder owner | folder generation/fingerprint | scan worker | `FolderBrowseRuntime` |
| temporary group thumbnails | `TemporaryGroupRuntime` | temporary-group owner | group generation/current item | thumbnail/decode worker | `TemporaryGroupRuntime` |
| OCR | existing OCR owner | OCR owner | OCR request/current source | OCR worker | OCR owner/ViewerApp |
| RAW decode & PNG quantize | Host RAW load owner / compression owner + `MediaWorkerClient` | Host/worker process cancellation/lifetime | Host image-load/current-source generation or compression job owner | `QiewerMediaWorker.exe` (protocol 1.0, LibRaw/RawCore + PNG shared memory) with guarded legacy fallback | Host owner / `MediaWorkerClient` |
| 3D model / 2D HDR-EXR-DDS preview | `AdvancedPreviewHost` / `ViewerApp` browse owner | host queue/cancel/reset/navigation (`OnCurrentFileChanged`, `LeaveAdvanced`) | `AdvancedPreviewHost::CompletionStillCurrent` / path+generation | `QiewerModelWorker.exe` v1.8 (`--browse2d-only` for 2D HDR/EXR/DDS) through `ModelWorkerPreviewBridge` | `AdvancedPreviewHost` / `ModelWorkerClient` |
| AI import/render | existing AiElementEdit capability | existing AI owner | existing AI document/session/current request | existing AI backend/worker + retained renderer + D2D1/GDI-interop canvas (`WorkspaceState` owns D2D resources) | existing AI capability (`WM_DESTROY` / `ShutdownNativeExecution`) |
| PSD structure, D2D1 preview & full-res writeback | PsdQuickEdit document/session | PsdQuickEdit session | PsdQuickEdit validates session/document/request generation, revision and `PreviewOperationKind`; worker snapshot, optional viewport scene and `RenderViewportSceneFullResolution` output are read-only | existing latest-only PSD preview worker caches source resources; PsdQuickEdit's `ID2D1DeviceContext` owns derived textures and visible tile graphs; S5-1 full-res writeback stages/commits through `PsdOutputStage`/`FileCommitTransaction` with no second writable authority or global cache manager | PsdQuickEdit (`StopPreviewWorker` / `ReleasePreviewD2DTarget` / `ShutdownNativeExecution`) |

Async lifecycle invariants:

- Begin captures the existing owner's request identity/generation.
- Cancellation belongs to that owner; a worker cannot mint a replacement generation.
- Worker completion is data, not authority.
- Commit validates generation plus capability-specific path/page/pane/object identity.
- Shutdown invalidates/cancels before resources/threads/processes disappear.
- Shared `GenerationTag` and IPC `RequestId` are transported metadata, not new state owners.
- `ResourceBudgetCoordinator` reclaim callbacks may cause an owner to evict resources, but the coordinator does not become that async/cache owner.
- Synchronous submitted batches, including shared-pool ICC row conversion, join every accepted future before releasing callback captures or backing resources. Submission and task failures are rethrown only after the accepted work drains.

Ordinary-image async clarification:

- `ViewerPipelineRuntime` remains the only request-eligibility/commit gate for foreground, upgrade and prefetch tickets.
- `ImageLoadRuntime` may retain the exact active foreground ticket generation only as load-lifecycle busy/retirement bookkeeping. That bookkeeping does not mint a generation and cannot make a stale result committable.
- Cooperative D2D upload remains `ViewerApp` presentation work. When it keeps foreground work busy, `ImageLoadRuntime` may mirror its exact ticket for busy retirement only; the visible bitmap/presentation serial remains owned by `ViewerApp`.
  Large same-source quality replacements reuse that same cooperative slot with
  their original foreground/upgrade ticket and epoch; they acquire no new
  foreground busy lease or generation. The complete previous frame stays visible
  until all rows or tiles and the existing stable-view qualification are ready.
  Staged tiles and their presentation marker stay with ViewerApp through the
  final atomic swap or cancellation. The marker is not a GPU cache entry.
- A terminal/success callback may retire busy state only for the exact still-current ticket. Image generation equality alone is insufficient when a later ticket exists in the same image generation.
- Edit entry is gated by the proven presented-source identity, not by a blanket “any foreground work exists” rule. Once the current presented bitmap is proven to belong to the logical source, `ViewerApp` may retire same-source browse/detail promotion before entering `EditWorkspaceRuntime`; this cancellation does not transfer generation authority.
- Lifecycle/resource counters and presentation/navigation serials are diagnostics only. They observe existing owners and may not participate in commit eligibility or cache eviction policy.
- `ViewerApp` owns progressive-draft pending payloads through `UiPayloadMailbox`; message ids are transport-only. Posting failure or mailbox close releases pending ownership, and UI `Take` transfers it once to the existing final commit checks. Close occurs on actual shutdown before worker stop/window destruction; the existing worker joins still precede member destruction.

Restore-specific lifecycle clarification:

- `ViewerApp` owns the `RestoreExecutionService` and `RestoreArtifactCache`
  instances; neither is process-global and the adapter never constructs a
  fallback service.
- The workspace/request owner owns request id, generation invalidation,
  cancellation, and `CanCommit`; a completed SDK call is discarded when that
  check fails.
- `RestoreArtifactCache` owns its immutable, deep-copied static-image entries,
  LRU reclaim, byte accounting, and cache-miss boundary. Reclaim removes old
  entries only; it cannot change the pixels represented by an artifact id that
  still exists, including after a same-key determinism mismatch.
- `ViewerApp` shuts down the Restore service after caller workers have joined.
  A cache miss may fall back to a fresh Restore computation, which may receive
  a new runtime artifact id without changing semantic history or render
  identity.

A cancelled/timed-out in-process PDF native operation remains owned by its
existing self-retaining document executor after the facade closes. Its retirement
state retains only native operation/page/stream/document/input/MTA resources,
rejects further work and cannot commit caller results. Queued callers settle
before their borrowed outputs are released. Final MTA retirement stays on that
same executor; details and the non-cooperative case are in the resource/async
rules. PdfSessionRuntime still owns all page/generation/cancellation decisions.

PDF short-return CPU pages and bookmarks remain `PdfSessionRuntime` state and share
its active-page byte budget. The opened file identity is immutable for those pages;
background reopen verifies it before the UI restores them. `PdfWorkerClient` owns
transport lifetime only. Deferred 2D retained pixels remain `AdvancedPreviewHost`
resources; its actual current navigation target determines eviction protection.
Neither retained cache introduces a new navigation or generation owner.

Resource-pressure clarification:

- `ImageCacheRuntime` keeps CPU Proxy/Native bytes in one owner-local
  accounting map.  A shared `DecodedImage` payload is counted once within
  this owner even when quality slots or logical aliases retain the same
  allocation.  Cross-owner accounting remains explicit per registered owner;
  the Compare owner samples its session cache through an owner-local payload
  query and excludes a payload already resident in `ImageCacheRuntime`.  The
  coordinator only observes those owner snapshots and never claims a global
  exact process total or selects a victim.  Thumbnail bitmap bytes remain a
  separate bitmap domain and are not subtracted from CPU payload bytes.
- The Viewer publishes the effective CPU share (derived from the existing
  configured ceiling and the current available-memory snapshot) to both
  `ResourceBudgetCoordinator` and Native admission.  Periodic observation
  refreshes that quota before sampling usage, so a stationary view can trigger
  reclaim after available memory falls.
- Soft reclaim drops Native first, then unprotected and distant/warm-window
  prefetch paths, and releases non-current hot-ring Viewport Ready neighbours
  (current ordinary-raster policy: existing N+/-1 and N+/-2) only after those
  lower-value candidates are exhausted. Hard reclaim follows the same safe
  ordering without treating hot-ring neighbours as a permanent floor. Current
  cache and active-presentation paths remain protected in either mode.  A current
  oversized payload is preserved and reports `TrimOutcome.stillOverBytes`.
- During cooperative foreground upload, `ViewerApp` marks the complete bitmap
  still on screen as the active-presentation path before advancing the logical
  cache target.  The mark is cleared when that bitmap is released or the new
  presentation commits.

## Rules

OperationGate is the single read-only native-recycle capability policy, including
its unavailable reason. It owns no mutable request or Session state. ViewerApp
projects it into settings and command presentation. The explicit Split export
choice is captured before launching its existing worker; cancel admits no task.
After complete, nonempty, current publication, the same delete worker/mailbox and
deleted-asset Undo owner execute the user-authorized checkpoint-backed source
removal. CanRemoveSplitSource shares deletion's readiness checks without claiming
native recycle capability. Its exact member set contains only the captured source;
slice identity leases protect the published results during removal. No new state
owner or delete executor is introduced. The same existing checkpoint identity map
owns successful Split normal-close acceptance and all captured slice versions,
including after UI-history eviction. The delete result only transports versions;
UI receipt accepts them. Close protects all slices before consuming its own
checkpoint/map; deleted-Undo admission revokes that acceptance before restoration.
Uncertain results remain recovery data. EditCommitPostAction
carries the requested source member set and originating view generation; it is
transport within the existing save/post-action owners, not a second authority.
Copy publication never replaces those source identities; in-place publication
transfers only the transaction-returned primary identity. All members are checked
again before the existing delete preparation, without rescanning companions.

Ordinary native deletion retains these same `ViewerApp` worker, `UiPayloadMailbox`,
and `DeletedAssetUndoRecord` owners while separating `DeletedAssetUndoSource::NativeRecycle`
from checkpoint-backed operations (`Checkpoint`). Zero `.qiewer_undo` physical
backup copy is created for ordinary browse, thumbnail, Compare or `DeleteSource`
recycle. Baseline open/scan identities and pairing policy are captured on UI
without synchronous disk stats and verified on the delete worker before Shell
admission; changed-source consent updates only that request's captured member
versions. `FileCommitTransaction::RecycleNativeSource` and
`FileCommitTransaction::RestoreNativeRecycledSource` execute Shell recycle and
explicit Recycle Bin `undelete` restoration (refusing occupied slots, missing
parent folders, missing Recycle Bin items, and identity mismatches), while
`DeletedAssetUndoRecord` retains `NativeRecycleUndoMember` and
`DeletedBrowseRestoreContext` without creating a second Undo manager. Target cache
invalidation advances per-path invalidation revisions in `ImageCacheRuntime`
without resetting the global `prefetchEpoch_`.

Edit overwrites, Split removal, and legacy/interrupted recovery continue to use
the `Checkpoint` source in `DeletedAssetUndoRecord` and the existing checkpoint
identity map for close-time cleanup and recovery retention.

1. Only the Current owner/writer may mutate the state in its row.
2. A Worker owns execution-local parser/render/cache state only; it never becomes the Session owner.
3. `GenerationTag` is data. It does not grant permission to increment/invalidate a generation.
4. ResourceBudget reclaim calls the registered owner. The coordinator never directly erases business objects.
5. Adapters and shadow documents are read-only seams until a later Gate explicitly transfers authority.
6. If a new state cannot be placed unambiguously in this table, architecture review is required before implementation.


Physical file recovery clarification (PR67): ViewerApp's existing ordinary disk
and deleted-asset histories retain checkpoint identities and recovery obligation.
Ordinary in-place Undo moves between the current stack and inactive source
entries in this same window. An explicit Undo reattaches only a version matching
both the displayed source and the file on disk. Neither navigation nor history eviction authorizes
checkpoint cleanup or writes to a different image.
The owner-local checkpoint identity map transports creator identity from existing
save workers into those records; it does not mint a Session or generation.
The same map records clean in-place publication facts and explicit owner
acceptance for normal-close Undo cleanup. A subsequent publication advances
only matching path/version chains and clears acceptance until its own result
is accepted. After producers join, close retires accepted copies under a
protected final-output handle; unresolved and externally changed entries stay.
FileCommitTransaction creates/copies/publishes and inspects bounded durable
records only. Folder scan workers return read-only recovery descriptions tagged
with the existing folder ticket. ViewerApp projects them and explicit recovery
runs on the existing deleted-Undo worker. Delete/deleted-Undo UiPayloadMailbox
owns undelivered result transport until exact owner consumption or close drain;
physical recovery files survive unknown, stale, failed-post and closing results.
Recovery discovery keeps ordinary backups and diagnostics in the existing
on-demand projection without an open-time toast. Only a recognized interrupted
journal with verified identities and a background-confirmed missing original
can notify; unchanged actionable records remain deduplicated within that projection.
This introduces no persistent acknowledgement store or new recovery writer.
FileCommitActivity alone advances the Viewer publication revision; folder-scan
transport carries a read-only snapshot. Active or revision-stale recovery scans
cannot mutate the UI recovery projection or consume notification deduplication.
The final UI check, projection and toast publication share commit admission's
mutex; directory discovery and diagnostic I/O remain outside that short section.

Paired delete clarification: full-scan `PhotoAsset` identities derive from that
snapshot's existing fingerprints, while provisional assets remain presentation
only. ViewerApp captures paired members without UI-thread disk stats (`CaptureOrdinaryDeletePlan`)
and passes them to the existing delete worker for off-thread identity and
folder case-policy verification (`RecycleNativeSource` for ordinary deletion,
`CreateUndoCheckpoint` only for checkpoint-backed Split removal).
This transport neither becomes a second browse owner nor re-adopts a current
RAW pathname after an old snapshot or request has been invalidated.

In-app auto-export menus (`ShowImageContextMenu`, `ShowComparePaneContextMenu`,
`ShowNormalThumbnailBrowserContextMenu`, `ShowCompareThumbnailBrowserContextMenu`)
are pure request adapters governed by `OperationGate::CanStartAutoImageExport`
(`CanStartBatchConversion` for `kOperationBatchConvert`). They capture the clicked
item/pane path and `AutoImageExportRequestContext` into local/`pendingContextExport_`
transport only for that popup invocation and forward to `StartAutoImageExport` ->
`RunAutoImageExportDialog` (`ShowBatchConversionDialog` + `FileCommitTransaction`),
without creating a second export runtime or mutating `CompareSessionRuntime`,
navigation, or `EditWorkspaceSession` ownership.
