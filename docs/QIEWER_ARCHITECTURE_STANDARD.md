# Qiewer Architecture Standard

Status: **Current / Final Architecture Standard**  
Authority: this is the highest repository-wide architecture standard. Subsystem documents may add detail but must not contradict it.

## 1. Core rule: one writable authority per state

Qiewer keeps existing business owners and composes them through one `ViewerApp`. A new abstraction may transport, adapt, render, cache, or execute work, but it does not become the writable owner of state already owned by a Runtime/Session.

`ViewerApp` is the sole application composition root. It owns Win32/D2D presentation integration and coordinates capability runtimes. It is not a second store for business state already owned by those runtimes.

The in-app running-image panel extends its existing per-window IPC query with
a bounded sRGB rendition from each host's accepted CPU image. Its own card uses
the current bitmap or existing presentation tiles directly. Peer cards retain only the queried row's small
pixels and D2D resource, outside the browse/source caches; no second image/session
authority is introduced. Legacy peers retain the existing disk-thumbnail fallback.

Split's source disposition is chosen before export admission; cancel produces no
files. Its explicit checkpoint-backed removal extends the existing delete worker,
mailbox and deleted-asset Undo owner after complete current publication. The
transaction deletes only the captured source object while published slice objects
are protected. This user-authorized Split behavior does not enable native recycle
or introduce another execution/history owner.
Successful acknowledged Split checkpoints share the existing normal-close owner
with ordinary session Undo. Every captured slice is protected and verified before
cleanup; history eviction does not create a second cleanup authority, and starting
Undo revokes the prior close acceptance. Unknown recovery data is never swept.

On a complete current ordinary directory projection, Split also transports the
published path identities and prepares local order and Sequence candidates on
its existing export worker. The current folder authority admits that update
and reconciles it on the existing scan and Explorer order workers. Ordinary
navigation can use the accepted directory projection while they run.
The same folder authority admits verified same-directory save, delete and
restore changes. Thumbnail selection and Compare adoption can select an
existing member of the committed navigation source with its order intact.

Principal production owners are:

- ordinary request eligibility: `ViewerPipelineRuntime`;
- ordinary load/generation lifecycle: `ImageLoadRuntime`;
- ordinary browse CPU/GPU cache policy: `ImageCacheRuntime`;
- Compare session/panes: `CompareSessionRuntime`;
- multi-image Collage composition (`WorkspaceMode::Collage`): `CollageSession` (`src/collage_session.*`, layout/composite helpers in `src/collage_layout.*`);
- Sequence playback/session: `SequenceSessionRuntime`;
- PDF page/search/gallery/zoom/selection/generation: `PdfSessionRuntime`;
- raster workspace lifecycle: `EditWorkspaceRuntime`;
- selection/history/Undo/Redo/dirty/revision semantics: `DocumentSession` (the evolved `EditSession`; the old name is only a type alias);
- persistent document content: `QiewerDocument`;
- recipe-save queue/lifecycle: `RecipeSaveRuntime`;
- folder browse/fingerprint state and session-only paired RAW/JPEG member choice: `FolderBrowseRuntime`;
- temporary group state: `TemporaryGroupRuntime`;
- 3D/AdvancedPreview host state and final commit eligibility: `AdvancedPreviewHost`;
- PSD production UI/edit/save state: the existing PsdQuickEdit model; `IPsdBackend`/`QiewerDocument` adapters are read-only normalization seams;
- AI production object/session identity: the existing AiElementEdit system; neutral/retained structures extend rendering without creating another session owner.

The full writer/reader/cancel/cache/shutdown table is in `docs/QIEWER_OWNERSHIP_MATRIX.md`.

## 2. Allowed dependency direction

`src/raster_decode/` contains execution-only bounded raster codec adapters.
They reuse the pinned offline OpenCV dependency's libwebp/libtiff sources;
they do not become a load, generation, cache or scheduling owner. WIC frame
metadata, existing orientation and RGB/CMYK input transforms, and the shared
sRGB-to-monitor path still prepare their source samples for presentation.
An optional small first-frame result terminates the existing foreground request;
settled Fit work runs on the existing ImageLoadRuntime upgrade worker. It must
not continue a slow full decode on the sole raster foreground worker.
The existing ordinary hot-ring prefetch may request this bounded first-frame
quality before Fit; it shares ImageCacheRuntime's queue, in-flight path and epoch.
Its result is eligible for exact-target browse handoff without becoming Fit-ready.

Normal direction is:

```text
Win32/UI intent
  -> existing Runtime/Session authority
  -> capability service / decoder / backend / worker client
  -> neutral data, ImageRendition or worker result
  -> authority CanCommit/current-result check
  -> ViewerApp presentation
```

Adapters point from existing production models toward shared contracts. Shared contracts do not reach upward and mutate Session/UI state.

Forbidden architecture shapes include:

- a second writable authority for the same state;
- a Global Decode Scheduler above `ViewerPipelineRuntime`/capability runtimes;
- a Global CacheManager that owns module eviction policy;
- Worker processes that own current file/page/zoom/selection/mode/generation;
- a renderer that guesses source color space or increments generation;
- a parallel `EditSession` beside `DocumentSession`;
- ordinary JPG/PNG forced through Document, IPC, OIIO, or another heavy backend only for architectural uniformity.

## 3. ViewerApp physical shape

`ViewerApp` remains one class and one composition root. Its private implementation is physically split into fragments such as `viewer_app_chrome.inc`, `viewer_app_edit.inc`, `viewer_app_pdf.inc`, `viewer_app_sequence.inc`, `split_ui.inc`, and `collage_ui.inc`. Those files are not independent controllers and must not acquire duplicated state.

Collage Mode (`WorkspaceMode::Collage`) keeps `CollageSession` as its sole writable authority (items, style, Smart slice-tree variants, divider weight overrides, per-item crop pan, selection, and Undo). Compare-to-Collage handoff snapshots visible Compare panes plus non-excluded `CompareSessionRuntime::CandidatePool()` entries before `ExitCompareWorkspace()` clears Compare state. Collage UI renders bounded 1024px preview proxies retained locally inside `ViewerApp` (`collagePreviewImages_` / `collagePreviewBitmaps_`) rather than writing into `ImageCacheRuntime`, and final export decodes full sources on a `collageGeneration_`-gated worker through `SaveImageToChosenPath` / `FileCommitTransaction`.

Raster Full Editor and QuickOverlay retain their source through the active
EditWorkspaceRuntime. The existing OperationGate rejects ordinary navigation
and source replacement until that owner completes its exit; sharing the Normal
workspace presentation enum does not authorize a different browse source.

Physical file size is not the architecture metric. Ownership and dependency direction are.

Two-dimensional browser chrome reserves the existing floating toolbar's base
footprint in both shown and hidden states, so thumbnail grids and ordinary source cards
do not move during toolbar auto-hide. Compare folder sidebars extend to their pane's
bottom edge independently of the grid's toolbar reservation; only a sidebar that
actually intersects that footprint reserves space for its tree and source card.
Short Compare panes use a compact source
card; address ellipsis, empty-picker guidance and compression dimensions are
presentation projections only. Normal and Compare picker opening reuse
FolderBrowseRuntime's navigation and bounded scan. A same-directory ordinary
scan keeps its generation for source indexing and prefix discovery, including
when opening a picker dispatches a deferred request. Its completion can
request a directory snapshot for the current picker target. A ready snapshot
or in-flight directory request is reused for the matching directory. A
superseded request cannot publish over the current target. Directory changes
retain the committed address and directory rows until the current scan succeeds.
Entering Compare or opening its thumbnail picker expands the existing shared
folder sidebar by default, even when it was previously collapsed. The existing
sidebar toggle remains available within that view.
Compression role badges and the output summary occupy separate rows; source
identity, cancellation and publication authority remain unchanged.

Compare puts the bold source name beside its role badge and keeps metadata and
format on one row. The format button reuses the folder's existing RAW/JPEG
projection for the selected pane, without changing the ordinary browse
preference. A Compare CMYK proof uses that role's existing load ticket and
source identity. ViewerApp presents the proof with the pane's transform and
keeps it separate from the pane's decoded source and session cache.

The ordinary image information HUD keeps its width, bottom edge and format
badge anchored. Expansion replaces the compact summary with aligned field and
value columns for dimensions, size, aspect ratio and local filesystem dates.
ViewerApp consumes the click sequence over this HUD before image gestures.
Creation time is display metadata captured alongside the existing file identity.
After ordinary image deletion, replacement selection uses the same Image2D
classification as Left/Right navigation, including when the preferred neighbor
disappears before the existing folder refresh commits. An explicit input list
selects a surviving image in its existing order. Without another eligible image,
the view becomes empty. The delete selection context travels with the current
folder scan ticket, so Undo can retire the animation while that scan is pending.
Explicit opens still route PDF and 3D independently.
PDF text search reserves its visible top panel and gutter in the existing Fit
viewport. Closing search restores that geometry; custom zoom/pan keep the full
client canvas. Page, search match and zoom state remain PdfSessionRuntime state.
PDF's top page rail and page badge are ViewerApp presentation: pointer movement
or page navigation reveals them, two seconds of idle hides them completely,
and hover directly over the rail or captured scrubbing holds them visible.
The page badge and the larger press target do not extend the hover hold area.
Animation-disabled mode keeps the same idle behavior without a fade. While
captured, the thumb follows the pointer independently of page render requests,
and button-up samples the final pointer position. Rail clicks, dragging and wheel
navigation use the existing PdfSessionRuntime page request/currentness path;
hover alone never changes a page. The existing feedback ticker stops once this
presentation settles, including while the pointer rests over the rail.

PDF reading uses the current page's Fit as the zoom floor. Fit wheel input
advances the page index by one. The optional two-page layout displays the
current page and its successor, with the last pair ending at the last page.
Zoom selects the page under the pointer, leaves the spread, and positions that
page using the pointer's normalized page coordinates. Above Fit, wheel input
scrolls in viewport pixels with a zoom-dependent step and shows neighboring
pages through the existing PDF cache. The visible seam stays in place on page
handoff and each page retains the same multiplier relative to its own Fit.
PdfSessionRuntime owns spread selection and carries placement with the existing
page request. ViewerApp owns viewport geometry and up to two neighboring GPU
textures. A page commit still requires a prepared texture and a current
document/page request. Cached navigation with no active foreground request
keeps neighbor prefetch running. A canceled reservation wakes the reading view
so it can request any missing visible neighbor with the current page token.

## 4. Shared data contracts

The public raster contract is:

- `ImageSurface`: immutable pixel/resource backing plus pixel/color descriptor;
- `ImageRendition`: source/output dimensions, quality/provenance, generation and working/display surfaces;
- `SurfaceView`: bounded view into a surface;
- `RegionRequest`: source/rect/resolution/halo/quality plus immutable `GenerationTag`;
- `GenerationTag`: transported read-only generation identity.

`DecodedImage` remains a compatibility model where existing paths still need it. Adapter retention is intentional; it is not a second Surface authority. Do not delete legacy adapters without measured capability/performance benefit and a dedicated Gate.

See `docs/QIEWER_DATA_AND_COLOR_CONTRACT.md`.

## 5. Resource and async model

`ResourceBudgetCoordinator` coordinates owner registration, soft quota, observed pressure and owner reclaim callbacks. It does **not** own PDF pages, Sequence frames, RAW workspaces, PSD resources, AI retained data or 3D textures, and it does not decide their eviction policy.

Async paths must have an explicit owner, RequestId/ticket where applicable, cancel authority, generation authority, commit check and shutdown owner. Only the owning Runtime/Session may increment or invalidate its generation. Surfaces, IPC headers, render nodes and workers may only carry `GenerationTag`/the supplied generation value.

Bounded parallel execution drains every accepted future before captured local
state leaves scope, including submission and execution exceptions. ICC conversion
retains its WIC transformers until that drain finishes; the execution helper
owns neither color policy nor request state.

Loading/status text is a ViewerApp presentation projection of local request
leases. Cache pressure observation refreshes effective quotas before sampling;
each registered owner performs its own reclaim and reports unavoidable residual
usage. Neither integration introduces a status controller or a global content
cache. Detailed lifecycle and accounting rules remain in the resource document.

ViewerApp's thumbnail-image owner exposes typed lookup, usage/identity snapshots,
profile synchronization, invalidation and current-prefetch store operations.
Its CPU thumbnails and UI bitmaps retain their separate budget registration;
ImageCacheRuntime still owns ordinary CPU/GPU residency. Its opaque, noncopyable
`ThumbnailSyncLease` retains the existing atomic synchronization domain for
thumbnail trim, active-presentation protection and prefetch currentness. The
public mutex accessor is removed; the lease exposes only those two predicates,
without a mutex handle or generic callback API. Heavy execution admission uses the local `AcquireCancellableLock` RAII
primitive over condition-variable-backed `CancellableMutex` lanes (interactive
preview/compare/OCR decoupled from background disk-write/encode);
request/generation/terminal owners stay with their original lanes.

See `docs/QIEWER_RESOURCE_AND_ASYNC_RULES.md`.

## 6. Document model

`QiewerDocument` stores persistent content only: canvas, object/layer tree, resource references, metadata and content revision. It does not store selection, tool state, Undo/Redo cursor, dirty state, busy state or worker lifetime.

Native PSD still owns its history and opened source version; new branches use
nonreusable node revisions. Save/export callers authorize a specific existing
target or a new target. `FileCommitTransaction` binds physical objects during
publication/recovery, while ordinary deletion retains partial/undelivered Undo
responsibility in its existing owner. These execution and recovery rules are
specified in `QIEWER_DOCUMENT_MODEL.md`; no helper becomes a save/session owner.

Normal close retires ordinary in-place Undo copies and Split source-removal checkpoints only after the existing
owner accepted a clean physical publication. Its existing checkpoint identity
map carries that acceptance across UI-history eviction. FileCommitTransaction
protects and verifies the committed output while retiring the owned copy/map;
failed, stale, undelivered, changed or otherwise unresolved recovery survives.
Ordinary deletion (normal browse, thumbnail wall, Compare and Save-then-DeleteSource)
no longer creates independent physical checkpoints or `.qiewer_undo` backups:
`FileCommitTransaction::RecycleNativeSource` moves the approved source to the
Windows Recycle Bin, `DeletedAssetUndoRecord` records `DeletedAssetUndoSource::NativeRecycle`
with the returned Recycle Bin object identity/PIDL and browse-restore context,
and Ctrl+Z executes `FileCommitTransaction::RestoreNativeRecycledSource` without
overwriting any occupied slot. Evicting history or closing the window leaves
Recycle Bin items intact and owns no `.qiewer_undo` cleanup.
Ordinary retained backups and diagnostics from edit overwrites, Split removal and
interrupted legacy transactions remain available on demand without an
open-time notification. Proactive recovery notices require a recognized
interrupted transaction, verified recovery identities and a confirmed missing
original, and name the affected file with its explicit recovery entry point.
Recovery snapshots overlapping a live publication are rejected using the existing
FileCommitActivity count and its per-Viewer admission revision, also at UI delivery.

`DocumentSession` is the unique action/history authority evolved in place from `EditSession`. `EditWorkspaceRuntime` owns enter/exit, preparation, preview async and save/exit lifecycle around it.

Full-size clipboard preparation consumes that same immutable Session snapshot;
its source and currentness rules remain in the document/resource contracts.
PDF page completion also uses the existing Viewer completion transport, without
moving page busy/generation authority out of PdfSessionRuntime.

Unsaved quick raster edits use that same session without requiring a visible
workspace transition. Promotion to the edit workspace preserves source, action
history and saved-state comparison. Ordinary browse transactions that write the
source directly retain their existing file-transaction authority.
Their checkpoint/recovery records remain with existing ordinary/deleted Undo
owners; FileCommitTransaction executes and discovers durable physical evidence.
Explicit recovery reuses the existing deleted-Undo executor, without a global
recovery Manager or a second writable Session/history authority. Recipe/preview
pixels are projections and cannot establish a second dirty/history authority.

Export and persistence staging extend the existing file-execution layer.
Creator handles establish temporary-object ownership; publication and cleanup
consume that evidence rather than trusting a generated pathname. AI keeps its
existing export authorization, PDF keeps its session export token, and settings
keeps its locked merge/DPAPI owner. None of these adapters becomes a Session,
generation or global transaction owner.

Restore SDK execution is owned by an explicit `RestoreExecutionService` held by
the Viewer composition root. The service may serialize SDK calls internally,
but it must not be a process-global hidden singleton or a second edit/session
authority.

Raster C uses a lightweight ViewerApp presentation over the existing active
EditWorkspaceRuntime. Full editor promotion changes only presentation and
preserves the same Session; it cannot bypass commit ownership. Full rail,
Inspector, History and Fit-safe geometry are pure presentation projections.
The raster Inspector derives its card and row geometry, native control slots,
header hit areas and scroll range from one layout. Card actions use stable IDs
and the existing edit session and operation admission.
Inspector card painting runs in a separate presentation unit. ViewerApp
supplies the layout, render target, text format and existing brush cache.
Full Editor uses fixed left/right docks with a full-height central image opening.
Its shared icon rail contains bottom-aligned Undo/Redo/menu/exit; secondary file
and view actions use native submenus. Inspector history stays at the bottom with
collapse and a draggable split; these are UI projections of the existing histories.
The right side remains reserved when tool content changes. The image transform
retains the complete client coordinate system, while Fit and UI overlays use
the central opening. PSD/AI reflow their
existing child HWND controls and retain their capability-specific owners. The
ready child owns its rail and close command; ViewerApp projects a cancel
command only while the hidden PSD workspace prepares its structured layer list.
The revealed PSD editor can display the retained Viewer frame while the first
exact preview runs. Native PSD blocks editing and saving during that preview.
Close confirmation and pending edit cleanup remain with the native editor. Accepted exit
reverses the image entry animation while blocking further edits. Native PSD
initial/exact preview jobs may execute the host existing composite decoder
through a read-only callback; native session currentness and save ownership
remain unchanged. Compare hover changes its existing active-pane authority
without a click, while captured gestures retain their original pane.

PSD and AI adapters can populate normalized `QiewerDocument` shadow/content representations without taking edit/session/save authority. Unsupported objects keep provenance/fallback rather than being silently flattened into a second model.

The native OCR popup owns its card painting and four input-transparent
corner surfaces. It creates and positions them with the card and releases
them when the popup is hidden or destroyed. The native text and search
controls handle focus and interaction.

See `docs/QIEWER_DOCUMENT_MODEL.md`.

## 7. Process boundary

Native recycle availability is a read-only capability of the existing
OperationGate policy. Manual Delete compares the accepted image/pane or folder
snapshot with the current file versions before dirty/tool/OCR, save, checkpoint
or worker side effects. A changed or unknown reference requires explicit review
of the disk's current files; cancellation leaves the existing owners unchanged.
Only that request's local member versions change after consent. The user's updated deletion model uses standard Windows original-path recycle
with worker-thread identity preflight and PreDeleteItem checks, without extra
full-file backup copies on ordinary deletion, and restores exact Recycle Bin
objects via `FileCommitTransaction::RestoreNativeRecycledSource`. Single-file
delete and undo invalidate only target paths (and RAW/JPG aliases) using per-path
invalidation revisions rather than advancing the global prefetch epoch, preserving
unrelated neighbour decodes and warming the deletion neighbour during Shell work.
Split removal, edit overwrites, compression/conversion overwrites and legacy
discovered journals keep existing physical checkpoint ownership in `FileCommitTransaction`
and `DeletedAssetUndoRecord` (`Checkpoint` source). DeleteSource transports
the originally captured member identities in EditCommitPostAction; only a trusted
in-place transaction result may replace the primary source identity. RecipeSaveRuntime
and the existing post-action authority retain request/currentness ownership.
Conversion, compression and Split report successful outputs independently from
source retention; existing disk Undo and recovery obligations remain intact.

Process isolation is an execution boundary, not a business-state boundary.

- normal 2D browse presentation: every accepted user navigation advances the same image generation, but a discrete step/thumbnail jump/Home/End stays on the normal first-frame path and may present an already-prefetched viewport/GPU frame immediately. The bounded FastView lane is entered only after Windows reports a real held-key `WM_KEYDOWN` autorepeat; separate manual taps never synthesize fast mode. `WM_KEYUP` is the authoritative end of a held-key burst and immediately retires transient FastView and resolves/promotes the exact final target instead of adding the 340 ms browse-settle delay. The longer settle timer remains only a fallback/recovery authority where no reliable release edge exists. The first current-target frame has first-presentation authority. A discrete cache miss may run a cache/Explorer/embedded-thumbnail-only first-frame fallback without entering held-key FastView; if no target pixels are cheaply available, the last complete presentation remains visible and non-editable until the target frame commits. The awaiting-first-frame state is semantic and remains active even when UI animation is disabled; the first successful parent paint after target acceptance is logged as the navigation visual acknowledgement. DeferredPreview2D uses the same stale-while-revalidate rule across the D2D/D3D presentation-owner boundary, so navigation never clears to blank merely because HDR/EXR work is still preparing. The reverse owner handoff is symmetric: when leaving PreviewCore for an ordinary raster, the old PreviewCore child remains physically visible until the new raster has completed a full successful D2D EndDraw; only then is the stale child hidden. Its normal Browse2D HDR/EXR payload is constrained to the current canvas (with bounded oversample and the retained-owner soft quota) before GPU upload/cache retention; full-resolution HDR data belongs to explicit Advanced/detail work rather than the browse working set. Once that first target frame exists, Foreground/Upgrade/native quality results are data-only until the shared stable-presentation gate accepts the still-current lane ticket/generation/path and preserves the current view transform. `ImageCacheRuntime` retains bounded Proxy and Native CPU quality independently; same-identity Native reuse stays behind that quality-replacement gate. GPU Proxy residency retains a protected budget floor, and the settled N±1/N±2 ordinary-raster hot ring may be prewarmed on GPU so a discrete navigation can reduce to GPU hit + paint. The navigation HUD is presentation-only: discrete taps produce one-shot passes, while persistent looping is entered only from a real held-key autorepeat. There is no RAW-only navigation debounce or second preview authority. Speculative folder prefetch keeps the current target at P0 and does not build a full directional window while held-key navigation is active. After navigation settles, ordinary raster browsing builds the bounded hardware-adaptive directional working set from F3.1 (64 GiB healthy-memory anchor: ahead 8 / behind 4); the nearest two usable neighbours on each side are the hot ring and reach Viewport Ready before warm-window work. Idle current Native requires a Viewport Ready target and waits for useful work on the hot ring to finish. Large PSD/PSB neighbors may be skipped, and RAW neighbors may finish their speculative attempt without producing a reusable viewport frame. All background work yields to new navigation.
- D2D max-texture presentation: a decoded ordinary 2D image whose width or height exceeds `ID2D1RenderTarget::GetMaximumBitmapSize()` keeps one full CPU `DecodedImage` quality authority. `ViewerApp` may represent that already-accepted image with a set of D2D presentation tiles plus a tiny marker bitmap used only to preserve the existing presentation plumbing. Tiles are active presentation resources only: they are not an `ImageCacheRuntime` entry, do not own decode/generation/session state, and do not create a second cache/manager/scheduler. Normal view and Compare use the same tile layout and transform semantics; device-target loss destroys only tile GPU resources and rebuilds them from the still-owned CPU image. Linear-filtered tiles carry source gutters so tile boundaries do not introduce transparent-edge seams.
  A stable same-source detail upgrade above the texture limit prepares its tiles over successive turns in the existing cooperative upload slot. It installs the complete tile set and marker together with the accepted CPU rendition. The previous complete presentation remains visible during staging, and only the CPU rendition is eligible for Native cache retention.
  Large static Compare Native replacements reuse those GPU preparation steps
  under the existing Compare role upgrade ticket and interaction settle rules.
  The pane swaps only when all of its GPU resources are ready.
- RAW: the existing RAW worker owns decode execution; after LibRaw unpack, supported Bayer files in the Full profile use production RawCore, with guarded legacy fallback. Sony ARW currently stays on the mature LibRaw production path after real-machine ARW visual acceptance exposed model-dependent colour corruption in RawCore; re-enabling RawCore for ARW requires an ARW-specific visual/reference corpus. RawCore bitmap orientation comes from LibRaw `sizes.flip`; `dcraw_make_mem_image` output is already oriented and must not be rotated a second time. CUDA acceleration is optional, with the frozen CPU math retained as fallback.
- Main 2D presentation (`ViewerApp`): uses Direct2D 1.1 `ID2D1DeviceContext` over a DXGI Flip-Model swap chain (`DXGI_SWAP_EFFECT_FLIP_DISCARD`) with high-quality cubic / nearest-neighbor (>=3x) / interactive linear interpolation and opt-in 10/16-bit FP16 HDR output (`QIEWER_HDR_SWAPCHAIN=1`). Setting `QIEWER_LEGACY_D2D_HWND_RT=1` forces the legacy `ID2D1HwndRenderTarget` rollback path.
- Media & Restore workers (`QiewerMediaWorker.exe`, `QiewerRestoreWorker.exe`): execution-only child processes isolating LibRaw/RAW decode + PNG quantization (`QiewerMediaWorker`) and OpenCV image restoration (`QiewerRestoreWorker`) over overlapped named pipes and shared memory without taking over `ViewerApp`, `ImageLoadRuntime`, or `EditWorkspaceRuntime` ownership.
- 3D and 2D HDR/EXR/DDS: `AdvancedPreviewHost` owns current path/generation/mode/presentation decisions; `ModelWorkerPreviewBridge`/`QiewerModelWorker.exe` (protocol 1.6, including `--browse2d-only` 2D HDR/EXR/DDS isolation and Model3D mesh cleanup, adaptive retopology, untextured UV/bake fast-path skip, unlit texture transfer, non-destructive variant switching, and multi-format export) execute heavy model/HDR decode, optimization and render work and return leased shared surfaces.
- ordinary PDF: `PdfSessionRuntime` owns current page/zoom/selection/generation; `QiewerPdfWorker.exe` (protocol 1.4) executes the existing `PdfDocumentSession` WinRT `Windows.Data.Pdf` backend work, including `SourceRect` high-zoom viewport region rendering (`RenderPreviewRegion`) when displayed page edges exceed 4096 px while retaining the full-page base bitmap.
- AI / PSD editors: `AiElementEdit` retains PDFium/native recovery as its object import/edit backend (never the ordinary PDF backend) and accelerates its edit canvas via Direct2D 1.1 (`ID2D1HwndRenderTarget` + `ID2D1DeviceContext` + `ID2D1GdiInteropRenderTarget` with GDI fallback); `PsdQuickEdit` upgrades its existing Direct2D preview target to `ID2D1DeviceContext` with high-quality cubic / nearest / linear interpolation and 1:1 pixel alignment.

Floating toolbar visibility and workspace changes share ViewerApp's completed
frame presentation. Fixed editor rails keep their native preparation and
command ownership.

HDR opens as flat Browse2D with the normal canvas color. Entering observation
can replace that presentation with a spherical view. Leaving observation
restores the same source's flat frame through the existing PreviewCore session
and host, using the Browse2D load path when a previous frame is unavailable.

The model loading placeholder covers the complete client canvas behind the
floating toolbar. Model3D uses the existing toolbar idle, hide and reveal
behavior and restores native controls when reveal ends. During orbit, ViewerApp accumulates pointer
deltas and keeps them when the model transport is busy. The existing
presentation ticker uses the display cadence while motion or a frame is pending.
PreviewCore generates per-triangle flat normals for glTF/GLB primitives without
authored normals, within its existing bounded asset preparation. Node transforms,
handedness and per-corner texture coordinates stay in that import path.
The current preview host owns camera execution and frame presentation. Navigation
and a failed activation discard pending motion.
Model3D Ctrl+wheel changes the virtual focal length and compensates camera
distance by the same ratio. The orbit target stays fixed, its depth plane
retains its scale, and foreground and background depths change their relative
scale. The model projection and HDR environment background share the resulting
field of view. Plain wheel controls camera distance alone.
The bottom-right model HUD uses the existing image metadata layout and
visibility preference. The H shortcut toggles that preference in the model
viewer. When visible, the HUD shows source triangles, quads and polygons with
five or more corners, source file bytes and the focal length projected from
accepted lens commands. The preview triangulates internally for rendering.
Model3D opens its shading menu on a right click and orbits on a right drag.
Model orbit and viewport roll use 0.0056 radians per input pixel (70 percent
of the former speed); HDR panorama and light-rig rotation retain their own
sensitivity. Camera execution stays in the existing preview renderer.
Model3D also exposes an optimize/retopology entry on its bottom floating toolbar
that opens a right-centered owned floating presentation panel (`ModelOptimizePanel`).
The panel is pure Win32 presentation over `ViewerApp` and owns no mesh, session,
generation or export authority: it groups Mesh Cleanup, Retopology (Triangles or
Quad-Dominant, target face budget, optional X/Y/Z symmetry, sharp-edge/border locks)
and Texture Baking (automatically grayed out and skipped in the pipeline when
`hasAnyTexture == 0`; when textured, supports xatlas UV rebuild + unlit PBR texture
transfer with edge padding and anti-bleed normal filtering). All optimization,
Original/Optimized camera-preserving variant switches, and explicit `.glb`/`.obj`/`.stl`
exports flow through `AdvancedPreviewHost` -> `ModelWorkerPreviewBridge` ->
`QiewerModelWorker.exe` and publish disk outputs only through host-authorized
`FileCommitTransaction` staging without silently overwriting the source file.

Model material presets are presentation intent owned by `AdvancedPreviewHost`.
The bottom toolbar's material menu sends Gray, White, Original, Gold, Silver,
Skin or Clay through that same model worker path. Overrides affect renderer
constants only; source materials, optimization input and exported material data
remain unchanged. A new source restores its texture-dependent default, while
Original/Optimized variant changes retain the chosen preview where available.

Mesh preparation also has an opt-in, task-local source-correspondence path in
the existing optimize helpers. WorkingMesh owns its per-triangle corner references
and shares an immutable snapshot of the original vertices, triangle order and
material assignments. Source face IDs refer to the original index stream, not
cleanup order. Tracked preparation retains the input connectivity and reports
skipped position-based welding rather than guessing sheet identity. Its validator
checks preprocessing subtriangles of one original face; retopo faces spanning
multiple source faces require a later piecewise correspondence. Supported
filtering, winding and symmetry-plane clipping transport
the corner barycentrics; artificial faces and operations without a valid source
mapping remain explicitly synthetic or unmapped and fail strict validation.
This preparation path does not select a new remesher or change the Host/worker
ownership boundary. The legacy production remesher remains selected below;
its replacement geometry cannot retain a stale source correspondence.

The optional `QIEWER_PREVIEW_ENABLE_QUADWILD` numerical core extends this same
execution layer in `preview/src/optimize/quadwild/`. Its task-local helpers build
indexed halfedge topology and constrained cross-fields, solve shared arc integer
counts, and construct conforming polygon templates. The numerical packages are
prepared explicitly with `prepare_deps.ps1 -QuadWild`; ordinary builds keep the
option off. These helpers introduce no Session, worker, generation or cache owner.
They are foundations for later streamline layout and surface mapping, and do not
select a replacement algorithm in the production dispatch.

The retopology execution stays inside the existing optimize pipeline and its
SurfaceContraction geometry owner. Cleanup first merges exact position/UV
matches (canonicalizing signed zero); an already closed mesh skips proximity
welding. Open-boundary proximity candidates must reduce the boundary without
adding bad edges or collapsed-index faces and must reject opposing sheets.
Topology eligibility, independent of the thin-surface heuristic, selects source
contraction for consistently wound manifold edge/vertex fans, including genuine
open boundaries when border preservation is enabled. Source contact fans are
separated through unambiguous opposite halfedges, without deleting surfaces.

Each contraction checks the full simplicial link, original normal cone, signed
orientation against immutable source face references, source-local projection
and current-surface triangle-interior collisions. Connected plane patches use
double-precision fits and conservative geometric/support checks. Hard-edge and
boundary chains retain source membership; intersections remain pinned. Only
verified, planar, high-confidence near-circular closed chains receive circle
constraints. Ellipses, irregular chains and open arcs retain their polylines.
With retopology and border preservation, the same stateless circle fit protects
verified circular holes from small-hole filling; it does not protect arbitrary
non-circular damage from the existing fill option.

Local coarsening, tangential quality moves and two-face edge flips all retain
the source-fit, orientation and collision admission. Flips preserve feature
edges, require an absent replacement diagonal and improve the pair's minimum
angle or its valence without reducing that angle. Each new facet independently
queries unchanged faces; only the two replaced face IDs are excluded. Original
member vertices and incident source-face centroids check coverage within
0.05 rho; proposed facets check centroids, midpoints and quarter-interior samples
against the source with the same allowance and orientation checks. These finite
samples are an approximation check, not a global Hausdorff guarantee. Admission
completes before connectivity, incidence and spatial cells are updated; canceled
execution cannot publish a partially optimized result through the Host.

The face budget is a soft target: preserving features and thin walls can retain
additional faces, included in actual output counts. Both 6-Sy triangles and
4-Sy Quad-Dominant use this source route. Pairing retains triangles where a quad
would damage a feature; source output does not use pure-quad quarter-resolution
subdivision. After symmetry, planar and crease shading fans are rebuilt without
moving triangle corners. Explicit render-to-topology representatives survive
normal seams and xatlas references; coincident source contacts are never merged
by position for this mapping. Curved unsplit fans retain source-interpolated
normals. The existing AdvancedPreviewHost request, generation, cancellation,
staging and final export authority remain unchanged.

Expanding the ordinary image metadata HUD requests the current JPEG or RAW
source's shooting parameters. ViewerApp owns the visible result and binds it
to the displayed file version and image load generation. The request starts
at the HUD click and runs independently of the first-frame decode and caches.

The ordinary PDF in-process fallback extends its existing document executor's
native lifetime when cancellation exceeds its drain grace. Facade shutdown can
return while that executor retains and retires unfinished native resources and
its MTA; retirement cannot execute new work or publish caller results. It does
not introduce another Session, scheduler or generation authority. The precise
retirement and permanent-native-hang rules live in the resource/async document.

IPC uses versioned headers, RequestId, carried generation, resource ids and `ResourceLease`. Worker crash/reset invalidates transport state; a worker result still requires host-authority currentness before presentation.

Rapid discrete raster taps dispatch a missing target's foreground first-frame
work immediately. The short tap-settle callback retains an exact current
foreground ticket, prefetch handoff or cooperative upload rather than advancing
the image generation and starting that target again. A cheap-thumbnail miss
cannot retire an in-flight source decode; explicit failure/retirement uses the
existing foreground fallback. Held-key autorepeat and the existing measured
pathological progressive-CMYK JPEG deferral remain separate policies.
A painted, identity-verified embedded thumbnail may satisfy first-frame
feedback for the same foreground progressive RGB JPEG request. The buffered
decoder can then omit its draft output pass while retaining cooperative scan
cancellation and the normal complete Fit result. For the same verified
thumbnail presentation, a foreground JPEG Fit proxy may count the unchanged
view time since the thumbnail's first full paint toward a 170 ms
stable-presentation window and use the existing cooperative upload slot.
View interaction uses the normal 400 ms timing, with a 100 ms quiet period
from the last wheel zoom for ordinary raster quality replacement (including JPEG, PNG and RAW).
Active manipulation still blocks upload turns and the swap. The same
authority and atomic presentation checks govern the swap.
During ordinary JPEG navigation, wheel zoom accepted before the selected
raster commits belongs to that navigation serial and target path. The first
target raster applies the pending wheel delta from its own initial view.

See `docs/QIEWER_PROCESS_BOUNDARY.md`.

RAW/JPEG group browsing defaults on and is a projection owned by FolderBrowseRuntime.
It changes target selection in the existing ordinary navigation path, not file,
generation, cache, edit or transaction ownership. The old companion preference
and its default remain independent when grouping is explicitly disabled. Complete scan evidence establishes group
eligibility; a bounded Explorer view can group only members whose order is known
within that view. Member selection opens the real source through the existing
load path. The single-line format HUD is a switch button only for a proven pair.
The HUD, menu and configured browse shortcut use the same member-switch command.
The independent direct-open preference defaults on. Turning it off preserves
the explicitly opened RAW or JPG through initial resolution and scan acceptance
while leaving grouped navigation and its format switch available. On the first
direct RAW open that paints the paired JPG, ViewerApp offers a shortcut to the
exact toggle. The settings store persists the one-time acknowledgement.
When a quick-edit preview still belongs to the displayed source, switching uses
the ordinary navigation confirmation. Cancel keeps the edit and the session choice.
JPG is the initial representative and an accepted switch shares the RAW/JPG
choice across live viewer hosts until their last handle closes. Current-member
operations retain source identity and transaction/
recovery checks, including manual-delete change review and native-recycle evidence.

## 8. Color authority and fast-path protection

Cold ordinary JPEG startup can publish a geometry-verified embedded preview
through its existing initial-path result before the normal Fit rendition.
The resolver carries its verified file identity into the existing UI commit;
CMYK, unavailable/ambiguous previews and failed preparation use the normal decoder.
The same load and cache owners retain subsequent quality promotion.

ImageLoadRuntime retains the latest accepted Native-upgrade request through
worker execution and UI handoff. An equivalent explicit zoom demand reuses
that request and promotes its task priority instead of cancelling and decoding
the source again. Foreground Fit work remains independent so useful clarity
is not delayed behind Native. A late same-version, same-display-context Fit
cannot replace an already-presented complete Native raster.

External multi-file drops in Normal mode combine the current compare-eligible 2D
image (if any) with the deduplicated dropped 2D images (counting the current
image once if it is also in the dropped selection) and enter `CompareSessionRuntime`
via `EnterExplicitMultiFileCompare` (mapping count to layout and populating the
session candidate pool/strip when >4 items, or queuing startup multi-file
compare on a blank window). In Compare, ViewerApp resolves the drag preview
and drop from the same canvas and strip hit tests. A single eligible image can
expand a fully occupied layout at an outer edge when another pane can be added.
Pane drops replace the target, and strip drops use candidate admission.
The existing CompareSessionRuntime owns pane roles, layout and candidates.
`FolderBrowseRuntime` retains its explicit
ordered input primitive (`InstallExplicitInputSource`) as an internal browse
projection when explicitly invoked by resolver/file-operation callers, without
creating a second load generation or expanding into the containing directory.
Recent notifications are bounded, window-local display records only; transaction
recovery, Undo and save currentness retain their existing authorities.

The only allowed color direction is:

```text
Source metadata/camera data
  -> Input Transform
  -> Working
  -> Display Transform
  -> DisplayPrepared
  -> Monitor/HDR output
```

A stage that receives Working or DisplayPrepared pixels must not repeat an earlier transform. RAW Core owns camera/raw-domain to working math, not monitor ICC. Renderers do not infer color identity from pixels.

Ordinary JPEG/PNG and other established fast paths remain direct unless a measured feature requires otherwise. Shared abstractions must be zero/near-zero overhead adapters on those paths.

The format badge can request a CMYK paper proof of the current source. ViewerApp
owns this optional presentation and reuses the ordinary source decoders for ink
samples. After the first ordinary frame is painted, settled browsing can prepare
one proof of the current source and retain its bitmap across toggles. The proof
uses the existing view transform without replacing the accepted browse image or
changing its load generation.

## 9. Format-specific current state

Batch format conversion is an independent job session in the existing compression
UI area (`batch_conversion_ui.*`). Its dialog owns only its task rows, options,
cancel flag and bounded parallel executor (up to 4 workers with per-worker COM/WIC
context reuse); it cannot mutate the viewer's browse, edit,
history or generation authority. `viewer_app_batch_conversion.inc` is a
ViewerApp implementation fragment containing self-contained execution callbacks
over the established decoder, resize, encoder (including in-memory JPEG quality
bisection with single-write verification) and FileCommitTransaction APIs.
The Shell adapter transports selection; a single quick-compress input keeps the
existing direct path, while multiple inputs and the Tools menu open this dialog.

- LargeRaster capability flags are truthful: legacy full-frame sources report no region/native-pyramid support until a backend actually performs partial source decode.
- PSD `CurrentBackend` exposes normalized read-only structure; PhotoshopAPI was not adopted into Final HEAD and is not a hard dependency.
- AI has renderer-neutral geometry/text/style/provenance plus retained spatial/dirty structures, while existing object identity/PDFium/native recovery remain authoritative import/edit machinery.
- CUDA RawCore is an optional production accelerator. CPU fallback remains mandatory.
- OpenImageIO LargeRaster, PhotoshopAPI backend, Clipper2, OpenColorIO-as-authority, Poppler, Skia and other unmerged candidates are not current architecture.

## 10. Migration and deletion rule

High-risk replacement follows:

`Adapter -> Shadow -> Gate -> Switch -> Fallback -> Delete old`.

Old production code may be deleted only when the replacement owns the intended authority, fallback/unsupported behavior is understood, targeted + full Gate pass, and relevant real Windows acceptance has passed. A conditional dependency cannot become a hard dependency before its own compatibility/performance/quality Gate.

## 11. Documentation rule

Architecture-changing code must update these documents in the same PR:

- `QIEWER_ARCHITECTURE_STANDARD.md`
- `QIEWER_OWNERSHIP_MATRIX.md`
- `QIEWER_DATA_AND_COLOR_CONTRACT.md`
- `QIEWER_RESOURCE_AND_ASYNC_RULES.md`
- `QIEWER_DOCUMENT_MODEL.md`
- `QIEWER_PROCESS_BOUNDARY.md`
- `QIEWER_DEVELOPMENT_RULES.md`

Historical phase documents are evidence only and must be visibly marked Historical/Superseded. Code and current docs disagreeing is an architecture Gate failure.
