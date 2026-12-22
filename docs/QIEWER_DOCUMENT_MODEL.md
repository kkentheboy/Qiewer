# Qiewer Document Model

Temporary-group user path state remains in its existing locked merge store.
Successful publication now requests the existing AtomicFileWriter flush and
write-through options. Busy/read-error/corrupt/unsupported admission and old
version reading are unchanged. Process tests and flush requests do not establish
a measured power-loss guarantee for the filesystem or storage hardware.

Status: **Current**.

Collage exports capture target authorization when the save dialog returns.
An existing target must have a stable identity and cannot be any file input
or its physical alias. The executor carries that snapshot into the existing
FileCommitTransaction path; it cannot authorize a later replacement by querying
the target again. New targets retain PublishNew collision handling. Every
layout cell must decode and scale from complete sRGB source pixels before
publication; preview proxies, display-prepared pixels and missing cells cannot
be silently exported as a successful composition.

The existing native PSD image-edit synchronizer preserves content-transform-only
changes (scale, offset and rotation) in its image-layer dirty projection. Reading
controls before export or Save Copy cannot erase that pending transform. Export
uses the same retained document; Save Copy leaves the source session dirty until
an explicit original save or Undo, and never checkpoints the original implicitly.

Standalone batch format conversion exports retained-source copies. It does not
create or change a DocumentSession, dirty state or Undo history, and does not
silently export unsaved viewer edits. The selected disk source is the input.

The Explorer PSD/PSB Export Image route extends this same dialog/executor with
fixed automatic PNG/JPEG options and starts after ingesting the selection. It
exports the on-disk native composite, keeps the original and publishes to its
directory through the existing identity-bound stage/verification/PublishNew
transaction. Existing names are retained and numbered alternatives are tried;
cancellation, uncertain publication and close use the same batch ownership rules.
The Viewer Tools entry seeds the current ordinary disk image into the existing
batch dialog. Empty command-line launches and explicit multi-file inputs keep
their existing meanings; seeding does not start conversion or save viewer edits.
Its callbacks retain source identity, encode into a creator-owned sibling stage,
verify the encoded result and use FileCommitTransaction::PublishNew. Existing
destinations are never replaced; collisions receive a numbered destination.
Cancellation may clean only the owned uncommitted stage. Published or uncertain
outputs remain visible in the task result and are never compensated by deletion.

## 1. QiewerDocument = persistent content

`QiewerDocument` contains persistent/structural content only:

- `DocumentId`;
- canvas dimensions;
- `QiewerLayerTree` / document objects;
- resource references;
- metadata;
- `contentRevision`.

It explicitly does **not** own selection, active tool, Undo/Redo cursors, dirty state, busy flags, async queues or worker lifetime.

`BeginRaster()` creates a persistent raster root. `BeginStructured()` imports normalized structured roots and preserves/normalizes object ids. `Snapshot()` is persistent content data, not a Session snapshot.

## 2. DocumentSession = unique action/history authority

Full-size clipboard copy replays the captured DocumentSession state through its
existing renderer, including annotations and masks; the legacy Recipe alone
cannot represent current Session edits. File-backed copies decode against the
captured source identity. Memory-backed copies retain the original pixels or
encoded input. Delivery checks the captured document, source context and state
version before replacing clipboard contents. Copy preparation creates no history
entry, dirty transition or save authority.

Single-image raster OCR follows the same immutable-input rule when a
`DocumentSession` is active: it captures the existing recipe and Session state,
using read-only Session access so capture does not advance the state version,
verifies a file-backed source identity around full-source decode, then replays
the recipe and `RenderEditSession` before region cropping or OCR encoding.
Session-backed OCR cannot use the small-image original-path shortcut or fall
back to unedited pixels when replay fails. Its completion checks the captured
document, source context, preview generation, Session state version and recipe
revision; full-image cache identity includes those Session revisions so a later
redaction or edit cannot reuse prior text. The OCR owner keeps request,
cancellation and overlay lifecycle; OCR does not mutate Session history, dirty
state or revision. When only the legacy recipe adapter is active, OCR replays
that recipe from the captured source and keys cached text by its recipe
revision; the original-path shortcut is reserved for inputs with no pending
Session or recipe edits.

If closing denies file-commit admission after encoding, the save caller retires
only its identity-proven uncommitted stage. A replacement object at that pathname
is retained; the closed admission never permits publication or source overwrite.

`DocumentSession` is the existing raster `EditSession` evolved in place. `using EditSession = DocumentSession` exists only for source compatibility; it is the same type/storage and is not a second authority.

It owns:

- active raster edit state;
- selection/edit state represented by the existing raster payload;
- checkpoints/history;
- Undo/Redo;
- revision and saved revision;
- dirty/unsaved comparison.

History deduplication and dirty comparison have separate semantic seams
(`HistoryEquivalent` and `PersistentEquivalent`). Restore SDK analysis,
diagnostics, timing, and provenance are runtime metadata rather than edit or
saved-recipe authority, so they do not by themselves create an Undo entry or
make a document dirty.

Render reuse has a third seam: `AutoOptimizeRenderKey` combines the owning
source revision with user/render inputs and engine identity. It deliberately
excludes Restore diagnostics and must not be inferred from history or dirty
equality.

Auto Optimize now exposes explicit migration boundaries for `AutoOptimizeIntent`,
`RestoreArtifactRef`, and `RestoreDiagnostics`. The old `AutoOptimizePlan`
fields remain as a compatibility view for legacy/parity callers, but Restore
diagnostics are sidecar metadata and the artifact reference is the deterministic
Undo/Redo identity. Its semantic fields are source identity/revision, engine,
input color-contract version, and Restore render signature; its runtime artifact
id is excluded from semantic equality. `RestoreArtifactCache` canonicalizes
strength inputs before storing component images, so a history revisit can reuse
the same artifact without treating a new SDK analysis as the authority.

Production raster preview misses execute off the UI thread with a captured
immutable source and Session state. The existing `EditWorkspaceRuntime` owns
request/generation retirement and validates the document id, source preview
`ContextEpoch`, file identity, preview generation and state version on UI
delivery. Replacing the original preview retires work and clears its runtime
artifact metadata across Session history; recipe edits do not define the
original source epoch. Render-only reads use the const Session interface.
During a parameter gesture, the same Runtime may accept an intermediate
snapshot under its active interaction epoch and monotonic request order;
these pixels do not establish history or settled cache authority. Mouse-up
ends that epoch, checkpoints the actual mutation once, then requests the exact
settled state. Selecting the already active parameter value does not manufacture
a Session mutation. A prepared same-source work proxy is eligible while the
default colour tool is selected and the Session is still unchanged; tool
selection alone is not an edit. Preparation cannot adopt a different source
version or rewrite source identity.
Only complete pixel snapshots use the same-gesture intermediate-frame allowance.
An empty preview result must belong to the exact active request before reporting
a failure; cancelled work remains typed Cancelled and produces no error toast.
Parameter history labels identify the actual control and its committed value
across scrubbing, wheel steps, numeric input and reset; labels do not create a
second history or change checkpoint grouping.

Raster crop selection is presentation state until confirmation. A normal click
on the displayed image selects its exact working-pixel extent, clears crop-angle
rotation and selects the original aspect. Motion beyond the Windows drag
threshold retains creation, movement and handle resizing. Capture loss never
performs this click action. Quick C and Full Editor share this route.
The shared editor history
title allocates 60% more height than its original 32 DIP, rounded to a logical
pixel, while each editor retains its own history owner.
An accepted Open handoff explicitly leaves the prior Full workspace through
that same owner before installing the new source. Legacy quick-state reset
cannot leave an old active Session behind a newly accepted browse image.

After a successful canonical-source render, `ViewerApp` stores immutable SDK
components and attaches the resulting reference through
`AttachRestoreRuntimeMetadata()`. Matching current/history/saved states are
updated together without changing state version, revision, history length or
dirty status. Strength changes compose those components, and the ordinary
color, mask, annotation and crop pipeline still runs. Baseline/chroma replay
inputs cannot reuse an artifact for the unmodified source.

Quick Chroma entry also prepares its exact current Session snapshot on that
preview executor; the retained displayed LastGood cannot authorize its sampling
input. The existing Chroma tool keeps sampling unavailable until the normal
request/source/context/state checks accept and present the bounded Working
result. This tool rendition is excluded from canonical rendered-preview caches;
save still replays the source and semantic operations. Failure and exit leave
no sampling input and retain the previous complete presentation.

Entering workspace Mask prepares its pre-crop/pre-annotation baseline and working
input through the same owner-qualified preview worker when Restore is requested.
Those inputs travel with the existing preview token and are adopted only after
the normal source, document, state and generation checks. Switching tools retires
that work; no preview pixels become document authority. Workspace Annotation
commits directly through this active Session, independently of the legacy quick
Redact entry flag. Parameter-card reset keeps the UI scalars and render intent in
agreement and obeys the existing mutation admission policy.
Parameter-title disclosure is a delayed ViewerApp presentation intent: a stationary
single click toggles only after the Windows double-click interval; double-click
cancels that intent and resets the parameter without changing disclosure. Drag
expands immediately, and tool retirement/close cancels pending title clicks.
Neither disclosure nor its timer creates Session history or revision.

SDK `Success`, `Unavailable`, `Failed` and `Cancelled` remain typed through
rendering and saving. An explicit degraded preview may preserve source pixels,
but cannot populate successful artifacts or rendered-preview caches. Both
Session and legacy recipe saves reject non-successful Restore execution before
any optimized output is written. Recovery and eviction cause a new owner-qualified
miss on the next edit/retry, rather than a background retry authority.

Do not reintroduce a parallel Session with its own Undo/Dirty/Revision.

When a `DocumentSession` save detaches on navigation, `QueueEditCommit()` captures an immutable `DocumentSession::DocumentSessionSnapshot` via `CaptureSnapshot()` (retaining the active `currentState`, `savedState`, `undo`/`redo` history entries, node IDs, revisions, and `stateVersion`). On background failure and return to the same file, `TryRestoreFailedDetachedEditSession()` restores the full history via `RestoreSnapshot()` only after `MatchesStableFileIdentity()` confirms a valid, stable file identity; partial or invalid history restoration fails closed cleanly and preserves the failed snapshot without substituting a single synthesized `Checkpoint()`.

## 3. EditWorkspaceRuntime

`EditWorkspaceRuntime` is the workspace lifecycle owner around the session. It owns enter/exit, prepare, preview asynchronous work and save/exit coordination. It may expose the unique `DocumentSession` to domain editing code, but worker/thread implementation details remain encapsulated.

Clean, source-backed raster quick edits enter the same runtime through
`EnsureRasterEditSession()`. `ViewerApp` does not create a quick-edit history or
dirty flag of its own: Flip/Invert write the existing crop/color state, while
Redact and Chroma write Annotation/Mask state and checkpoint through this
session. A later `EnterEditWorkspace()` reuses the same source/path session, so
the preview, Undo/Redo cursor and unsaved state survive the surface transition.
The runtime may still retain the legacy recipe adapter for already-active
legacy transactions, but ordinary browse rotation enters the same
`DocumentSession` as other quick edits. `RotateCurrent()` no longer contains
an immediate disk-save/legacy recipe fallback; the immutable save request
and its Undo ownership are established by `QueueEditCommit()`.
Leaving a browse image with an already-admitted save for the exact current
Session revision detaches the existing request. A quick in-place save settled
on the source installs the disk Undo boundary and reloads the committed raster.
The next quick Session starts with that raster as its input. Save-as-copy
keeps the current Session and its in-memory history. Interactive Save Copy
prompts via `ShowSaveCopyOptionsDialog` for an optional custom copy filename
(never overwriting the source or existing files; empty/unchanged keeps default
naming), output format (`JPEG`/`PNG`/`GIF`/`TIFF`/`BMP`),
JPEG quality, optional `CMYK` vs `RGB` color space (for CMYK sources), and an
optional Edit Mode default-format preference (`AppSettings::editDefaultSaveFormat`),
transporting the chosen `SaveCopyOptions` inside `EditCommitRequest` without
creating a second save or session authority. Pure JPEG rotation verifies
the staged image's oriented dimensions before publication. Indexed JPEGs without
an orientation tag use the full-quality fallback because GDI+ can silently ignore
the requested transform on those inputs.

Raster `MaskState` keeps Chroma commits as semantic `chromaOperations` in this
same Session. The start of a Chroma entry captures an immutable prior
`EditSessionState` as `renderBaseState`, preserving the sampled input's color,
crop and annotations without promoting preview pixels. Workspace Mask input
keeps its existing policy of applying live crop and annotations after Chroma.
Contiguous Chroma operations share the entry baseline, so Add/Subtract restore
remains relative to that input. Full-quality rendering replays each prior state
and the semantic operations through the existing recipe adapter, including RGB
edge decontamination. Later edits apply to the group output. `MaskState::alpha`
is an auxiliary manual mask applied once after semantic replay. Clearing masks
recursively removes mask operations while preserving other edits; removing the
only output operation restores the exact prior state and its saved comparison.

`EditSessionState::matte` (`MatteBackgroundState`) is the single owner of the
Mask background. Disabled keeps transparency (export stays transparent); enabled
flattens the top-level render over `rgb` after Mask replay and before
annotations/crop, so preview, history, dirty comparison, clipboard copy and
export all use the same state. Both Full-editor Mask (`MaskRefinement` card) and
Quick Chroma present two side-by-side peer choice buttons (`透明` on the left,
`颜色` on the right); clicking `颜色` opens Qiewer's self-drawn HSL picker
(`src/ui/hsl_color_picker_popup.h/.cpp`) with transient canvas preview that
commits a single checkpoint only on Apply and leaves Session untouched on
Cancel. `matte` is never stored inside a Chroma `renderBaseState`, and Mask
working/baseline inputs (including Quick Chroma re-entry) are rendered with it
cleared so sampling always sees transparent pixels.

The split is:

```text
QiewerDocument      persistent content
DocumentSession     active action/history/dirty semantics
EditWorkspaceRuntime workspace lifecycle + async preview/save coordination
ViewerApp           UI composition/presentation
```

Raster C enters this same active workspace with a lightweight `QuickOverlay`
presentation, without a separate top-right Full Editor promotion button. Quick
crop shows a small, backed `快速裁切中` hint at the top of the safe viewport;
the hint derives only from the active Quick crop presentation and retires on exit.
The hint also projects the pending aspect preset. Ctrl+wheel in Quick crop uses
the existing preset/selection overlay owner: a free or off-preset selection first
snaps to the closest numeric preset (including the original image ratio), using
log-ratio distance. Further detents move from portrait to landscape when scrolling
up and back when scrolling down, stopping at the ends and skipping duplicate
ratios. Without a selection the first detent starts at the original image ratio.
The existing ratio setter preserves center/area subject to image and rotation
bounds. Fractional wheel deltas accumulate only within the Ctrl gesture; active
drag, preparation, save and exit cannot change the ratio. These pending changes
do not checkpoint, save, zoom or create another Session/history authority.
Quick crop retains the existing commit, cancel and exit handlers. Full editor controls are created only by explicit Full entry or
promotion. `ViewerApp` owns this discardable presentation choice, Inspector
scroll and History visibility; none of them replaces Session dirty/history or
the runtime/save ticket. Promotion reuses the same source, Session and history
and is rejected while a commit owns the workspace. File-backed promotion requires
matching captured source identities. Missing or changed identity refuses the
transition while retaining edits/history; a pathname cannot authenticate old pixels.

When Quick Crop's replacement is refused during metadata validation before the
source is moved, the existing Session and its history remain intact. The user can
choose to keep editing or save a new copy. Choosing the copy opens the existing
Full Editor presentation and uses the normal copy options and non-replacing
publication path. Cancelling either choice leaves the crop in the same Session.
The source identity and Session revision are checked again after the prompt.

Full raster Inspector parameter titles retain the existing relative drag path.
Interacting with a standard color/effects or Auto Optimize parameter expands its
horizontal trackbar beneath that row. Each expansion is ViewerApp presentation
state and remains after dragging or other parameter interactions. A subsequent
title click without a drag, or its unfilled left chevron, collapses only that row.
Trackbars have a white card surface, no gray backing block, and show both range
endpoints. Editor icon actions use color feedback without filled button surfaces.
Card paint, hit testing and scroll extent use the same expansion heights.
Right-side native EDIT fields accept finite numeric
drafts: Enter or blur commits through the existing parameter bounds and one
DocumentSession checkpoint; Escape or invalid input restores the current value.
Trackbar dragging reuses the existing latest-preview interaction and creates one
checkpoint on release, including capture loss. Widgets project Session values
after Undo/Redo and remain subject to existing busy/save/exit mutation admission.
The upper Inspector and lower History retain their independent ViewerApp scroll
offsets and use native scrollbar controls only as input/presentation projections.
Both panes always reserve the 20-DIP right scrollbar gutter from initial layout
(cards and history list right edge anchored at `viewportRight - 20 DIP`, leaving a
4-DIP gap before the 12-DIP scrollbar slot `[viewportRight - 16 DIP, viewportRight - 4 DIP]`)
so appearing or disappearing scrollbars never cause horizontal reflow.
The Inspector range uses the actual viewport remaining above History and
the same content clamp as EditorShellLayout; all tool heights include actual card
headers, rows, gaps, actions and expanded sliders. Divider movement and History
collapse recompute both ranges; scrolling never changes Session history.
Full raster parent paints promote both the Win32 update region and D2D clip to the
complete editor frame, preserving image/chrome pixels around native child updates.
Fresh production quick-edit admission also requires an accepted source identity. The retired O shortcut and
automatic one-shot optimization flow are absent; the Full Auto Optimize tool
keeps its JPEG/PNG eligibility and common Session/save ownership.

Full Editor presents fixed left/right docks around a full-height central image
opening. The left rail uses shared icon-only buttons, with Undo/Redo/menu/exit
anchored at its bottom; file and view actions retain their original command
handlers in native submenus. There is no full-width footer. The right Inspector remains part of the frame before selection;
tool selection replaces parameter content rather than changing the opening.
Controls have internal padding; the docked surfaces have no floating gaps.
PSD/AI use the same visual frame while retaining their existing state owners.
History is always present at the bottom of the right dock, including the initial
state. Its header collapses the list; a captured horizontal divider changes only
Inspector/history viewport heights. Raster history remains DocumentSession;
PSD history projects its existing undo/redo snapshots and AI its existing command
history/cursor. Scroll, collapse, split height and entry animation are discardable
UI state. Raster History marks the row at `DocumentSession::CurrentHistoryIndex()`
and follows a newly appended tail node to the bottom. Jumping to an older row keeps
the current scroll position; a subsequent edit uses the existing Session branch
semantics and the new branch tail is followed. Right Inspector parameter values
and their History labels display rounded integers. This presentation does not
quantize the Session's floating-point values or narrow the rendering range.
Each title-scrub pointer movement synchronizes and redraws its rounded field and
title value; the underlying floating-point Session value follows every movement,
while the existing throttled preview and single checkpoint on release remain in
place.
Numeric EDIT fields retain finite decimal drafts, and focusing or leaving a field
without changing its draft cannot write a rounded display value back to the Session.
In Edit mode, `H` (`shortcutFileDetails`) toggles an independent bottom-right file-info
HUD (`editFileDetailsVisible_`, defaulting to hidden on fresh edit entry and never
mutating browse-mode `fileDetailsHidden_`), anchored inside `safeCanvas` with interactive
format switching disabled.
Session-backed whole-image quarter turns use `CropTransformState::quarterTurns`
(normalized to 0–3) and the existing Rotate90 recipe, independently of the crop's
fine `rotationDegrees` correction. A turn remaps normalized crop bounds and swaps
the horizontal/vertical flip axes. While the Crop tool is open, its preview hides only the pending crop and
fine-angle correction while presenting accepted whole-image quarter turns and
horizontal/vertical flips live; toggling flip in the Crop tool mirrors any
pending crop selection across the flip axis, and confirming the crop maps that
selection back so the committed output matches the live preview.
Crop dimension projection and pixel replay share the same source-pixel edge
rounding. At a whole-pixel boundary they absorb the error introduced by normalized
floating-point coordinates. Fractional leading and trailing edges still round
outward to include the selection.
`CropTransformState` also owns non-destructive canvas scaling (`resizeEnabled`,
`resizeWidthPx`, `resizeHeightPx`, `resizeFitMode` (`Contain` vs `Cover`),
`resizeBackgroundEnabled`, `resizeBackgroundRgb`), additive canvas expansion (`expandEnabled`,
`expandLeftPx`/`expandTopPx`/`expandRightPx`/`expandBottomPx`, `expandBackgroundEnabled`,
`expandBackgroundRgb`), and output density (`outputDpi`, defaulting to `72` DPI when
the source lacks physical resolution metadata), applied cumulatively in order
`Rotate90/Crop/Flip -> Resize (Contain fit-inside with background or Cover centered long-edge crop) -> Expand`.
`CanvasResizeNeedsFitChoice` is the single shared aspect-fit authority for both
`ApplyCanvasResizeTransform` and the `FixedSize` inspector layout.
Legacy EditRecipe Redact brush replay retains the historical integer stamp
radius (rounded, minimum two pixels), single-precision row-span rounding and
sampling interval, including clipped strokes. The Annotation adapter explicitly
requests fractional-radius stamps with double-precision row spans, preserving
single-pixel brush dots and the shared Annotation eraser geometry.
The Annotation eraser subtracts covered pixel spans from each touched object,
not entire objects. Erasure paths and two radii live in the object's normalized
bounding frame in AnnotationState; movement and resize carry the cutouts with the
object, and the same visible-row geometry is used for preview, export and eraser
hit testing. Empty/no-op sweeps do not create history. A fully erased object is
removed, and a completed gesture produces one Session checkpoint. Click and drag
subtract coverage from all touched annotation layers. Live eraser previews compose
a value snapshot using the same subtraction helper on the existing preview lane;
they do not modify Session, enter history or populate rendered/Restore caches.
Pointer cancellation retires the temporary request and restores canonical preview.
The same temporary preview lane composes rectangle/lasso and source-sampled
mosaic/blur drawing gestures with the object-construction helper shared by
final Session application. Solid brush feedback uses its selected color;
temporary frames are never saved or cached as canonical state.
Both annotation surfaces share in-window drawing preferences. The numeric
brush field projects the current radius to the source pixels of the active
render group. Pen history is replayed oldest first within the available
buffer. Cancelling a stroke or navigating history during drawing discards
the temporary gesture before any committed history action.
Annotation resize-handle geometry rejects non-finite coordinates, invalid or
opposing directions and invalid hit radii; separated handles preserve their
direction and reject a layout if float screen-coordinate rounding collapses
the required separation. One-axis layouts only require space on the active axis.
The resize renderer and annotation coordinate projection share the same
logical aspect-fit decision and rounded contain/cover frame geometry, not
a rounded proxy's pixel ratio. Annotation hit testing replays preceding
render groups and derives full-resolution eligibility from the group's
logical output dimensions and proxy status. Resize and expansion reject logical output
sizes beyond `CanScaleImageToDimensions` before proxy reduction; expansion
uses widened addition and does not saturate a rejected logical dimension.
The composed resize/expand chain is checked before allocating a rendered
intermediate. `ResolveCropOutputDimensions` uses the same logical budget and
returns empty dimensions for a rejected transformed output (the Inspector
displays a dash instead of an impossible size). Untransformed source dimensions
are not limited by this output-allocation check.
A previous full-resolution transform's output dimensions, rather than its
original source provenance, determine full-resolution replay eligibility.
The crop card's double-click header reset discards the draft without advancing
the Session state version or history. The bottom row keeps Cancel and Confirm. Resize and
expansion cards likewise use header double-click reset and expose the existing
TransformApply action as bottom confirmation. Crop and expansion do not expose
the standalone unit/DPI card; crop remains pixel-only and expansion inherits
the current effective input density. Only the resize workflow exposes unit and output-DPI controls. The image-parameter output DPI for crop and expansion follows the current effective input DPI; only the resize workflow exposes controls that change output DPI.
The CropTransform inspector exposes three top-level workflow tabs (`裁剪`, `缩放变换`,
`扩展画布`). All three Full Editor variants share a read-only image-parameter card
with distinct original and projected-output pixel/DPI rows. The ViewerApp derives the
projection from the logical input of the live render group and the existing
crop overlay or transform controls through `ResolveCropOutputDimensions`.
The original row continues to report disk-source dimensions.
`ResolveRenderGroupInputDimensions` replays immutable preceding groups without
rendering pixels. The ViewerApp resize and expansion input base dimension helpers
use `EditorTransformGroupSourceDimensions` as well, so their calculations account
for preceding render groups instead of reusing the original disk-source dimensions.
`DocumentSession::CommitCanvasTransformDraft` rejects stale,
identical or resource-invalid proposals before touching the writable state.
It also rejects confirmation while another uncheckpointed mutation is live,
validates finite ordered normalized crop bounds, resize parameters, DPI and
intermediate legacy scale allocation, and advances the state version only
through the successful checkpoint. `BeginCanvasTransformDraft` returns a
discardable value carrying the settled crop, logical group input (derived from
the Session's source dimensions), owner identity and state version. Begin,
Reset and snapshot restoration invalidate the ephemeral identity without
changing serialized history/version semantics. A draft from another Session
or a prior incarnation cannot commit even when numeric versions match. The shared logical base dimension resolver
rejects non-finite crop geometry and over-budget legacy scale before preview
or export allocation. The ViewerApp resize/expand confirmation path now uses
that draft commit API. Resize and expansion
projection and crop selection use value-only `ProjectCanvasResizeDraft`,
`ProjectCanvasExpandDraft` and `ProjectCanvasCropDraft` in the Inspector:
they preserve the other committed transform stages, share the commit
validator, reject an invalid composed output, and never write the Session. The expansion
proposal inherits the committed output density. `ResolveCenteredCanvasMargins`
provides checked, deterministic leading/trailing margin splitting for odd totals.
`ResolveCenteredCanvasExpandMargins` projects a requested final canvas width and
height back to four margins using a stable center allocation (left/top receive
the floor half; right/bottom receive the remainder). It validates the complete
target pixel budget and leaves the previous margins untouched on rejection.
The ViewerApp resize and expansion text, nudge and numeric-scrub paths now
validate finite bounded input before integer conversion and project the composed
output through the shared proposal functions before changing the UI values.
Final width/height input uses `ResolveCenteredCanvasMargins` on the changed axis,
preserving asymmetric margins on the other axis. Resize presets, orientation
exchange, ratio-lock changes and numeric resets use the same resource-checked resize proposal.
Crop and expansion always present pixel inputs; leaving resize clears the hidden
physical unit. An orientation exchange or restored nonmatching resize cannot
retain a conflicting original-aspect lock. Focused numeric inputs dispatch
confirmation and cancellation through the existing tool routes after native
focus-loss notifications have settled, so Escape cannot recreate a discarded
proposal through an input blur.
The resize/expand Inspector uses `ProjectCurrentEditorCanvasTransform` and takes
DPI directly from that validated proposal. Crop Inspector and confirmation use
`EditorCropOverlayProposal` to normalize the same overlay including flips; crop
numeric inputs map the accepted frame's logical output pixels to its proxy
coordinates. Integer edge choices are inset within the corresponding pixel
interval so float normalization does not introduce an extra output pixel.
Physical-unit DPI text, nudge, reset and drag use one checked resize path;
drag uses its captured start dimensions and DPI instead of rescaling rounded
intermediate results. Pixel-unit DPI leaves dimensions unchanged. The old
hidden reset HWND, duplicate output-hint painter and preview history labels
are removed; reserved Inspector action IDs remain for absence assertions.
Numeric scrubbing stages every validated proposal through the existing draft
owner. When the last complete frame is bound to the current context/version
and its pixels can represent the proposal without recovering discarded content,
ViewerApp projects the existing D2D bitmap/tiles directly: logical canvas size,
contain/cover geometry and background are presentation only, with linear sampling
and no per-sample render request. The projection never replaces the accepted
CPU/GPU pair, enters a cache or writes the Session. Incompatible source frames
(e.g. an earlier Cover discarded pixels needed by the new ratio, or a previous
opaque expansion) retain the existing coalesced async preview path. Release
submits the final bounded draft, cancellation discards the projection, and
confirmation/save retain the exact existing replay. Failure or a new accepted
frame retires the transient projection. Preview and apply validate a shared
projected crop before use; expansion inherits the committed density. The resize/expand transaction is described below.
Crop flips now stage in the existing canvas draft; the ordinary browse flip command retains its separate immediate semantics.

**Canvas resize/expand transaction:** ViewerApp holds a discardable value issued
by `BeginCanvasTransformDraft`; control changes, debounce, presets and scrub
updates project into it, never the live Session. The async preview worker takes
an immutable Session copy with the proposed crop substituted. Draft results
use the existing source/context/request/generation checks, bypass the settled
CPU/GPU caches and cannot publish Restore runtime metadata. Draft-only resize
frames are capped at 2560 pixels on the longer edge; expansion uses the
existing bounded-proxy allocation path even for a full-resolution input.
The logical dimensions, settled render and export replay stay unchanged.
Cancel, tool/tab
switch and history navigation retire the request and discard the draft; reset
restores the last confirmed parameters. Confirm (button or Enter) validates
owner/epoch/version via `CommitCanvasTransformDraft`, creates one history node
only for a changed proposal, and renders the settled state. Save rejects a
pending draft; explicit workspace exit discards it before handling already
confirmed changes. Crop confirmation also uses the same validated commit API;
crop flips use the same owner-qualified draft and uncacheable orientation preview.
The crop overlay is mirrored with the proposed orientation, preserved in normalized
coordinates across preview replacement, and mapped back to pre-flip space only
at confirmation. The crop reset restores settled parameters without a checkpoint;
confirmation commits crop and flips together. Escape, history navigation, and
tool exit discard the unconfirmed draft. Native GUI verification remains pending.
**Quick resize:** the Normal-scope configurable S shortcut enters the existing
QuickOverlay and selects FixedSize. Its Inspector uses the same controls and
draft/confirm transaction without Full Editor rail, history or mode tabs.
A click in either dimension field selects its entire value. Enter in that field
applies the value to the draft preview and keeps input focus there. It neither
advances history nor requests a save. Confirmation from outside those fields
still uses the one-shot action. Entry
requires a clean baseline; unchanged confirmation exits without saving, and a
changed confirmation queues the existing one-shot safe save/exit transaction.
Save failure retains the marker and confirmed parameters for retry; Escape
discards only this one-shot workflow and returns to browsing. SaveBusy blocks
mutation and repeated confirmation. Resize and expansion use the accepted
frame's logical output dimensions for viewport geometry. FixedSize starts at
80% of Fit and keeps the observation scale across parameter changes, even
when the result exceeds the viewport. ExpandMargins keeps the complete canvas
in Fit, including after preview replacement and zoom commands.
A hit or captured annotation resize handle uses an unconstrained affine inverse
for pointer deltas, so handles separated into padding remain draggable. Eraser
and ordinary hit testing retain the strict visible-source mapping; resize bounds
remain constrained by the existing geometry helpers.
The Inspector layout owns
only row geometry and immutable strings; the generic Inspector painter renders the
modified value with a bold text run. Legacy current/output hint slots are absent
from the layout, so they cannot duplicate the parameter card. Unit selection (`px` / `cm` / `mm`) is presentation-only UI state
converted via effective DPI, and opaque sources default padding backgrounds to white
while alpha-capable sources default to transparent. `FixedSize` defaults to ratio-locked,
hides the fit-mode and fill-background controls whenever target dimensions naturally fill
the source aspect ratio (even when unlocked), and reveals fit-mode/background controls only
when `CanvasResizeNeedsFitChoice` is true. Debounced text input previews the
draft. Only confirmation commits the change. The ExpandMargins inspector places the four
margin input fields on a three-row cross with equal field sizes and an empty
center, retains the final canvas width/height and background controls below,
and uses the existing draft/session input routes. Crop hover cursors update only while
`CropOverlayInteractive()` is true.
The Save Copy dialog (`ShowSaveCopyOptionsDialog`) prompts for explicit confirmation before
closing whenever `hasMeaningfulAlpha` is true and the chosen output format or color space
drops alpha (`SaveCopySelectionLosesAlpha`: JPEG, BMP, or CMYK).
The rotation visual starts only after an accepted preview for the current source.
The image interpolates from its retained browse rectangle to editor Fit
with cubic ease-out over 280 ms; native children honor the host animation setting.
Dirty exit uses the existing raster/PSD save, discard and cancel paths. AI exposes
selection export rather than source-document save, so Esc/close explains that
unexported editing operations will be lost and defaults to continuing editing.
AI PNG export encodes through a CREATE_NEW creator-handle stream and verifies
that same staged object before publication. New outputs cannot overwrite an
occupant. Explicit replacement carries the target identity captured before user
confirmation into the existing FileCommitTransaction metadata/recovery protocol;
the current AI source object and its aliases are never replacement targets.
Successful items stay published on a later error/cancellation, and retained
stage/recovery paths remain diagnostics of the existing AI owner.
An unconfirmed PSD text draft is retained when Esc opens its close warning.
When the existing PSD/PSB decoder uses the embedded-thumbnail fallback, the
Inspector discloses its limited resolution. This is preview provenance, not
native composite support or an edited/saved document state.

An unconfirmed Quick crop is never checkpointed by Escape. The one-shot Quick crop
exit action takes precedence over its pending selection; the Full Editor retains
selection-first Escape behavior. A neutral full-frame crop compares equal even
when a resize, expansion or output density has already been committed. Clean cancellation
exits normally; an already-dirty Session uses the existing save/discard/cancel
exit confirmation. Cancelling that exit retains the Quick workspace and prior
edits. OneShot admission or completion failure retains the same dirty Session
and Quick presentation, with explicit Full/save/copy/exit recovery commands.
The transaction-owned Ctrl+Z intent still outranks the mutation gate and may
install disk Undo after successful publication or fall back once on failure.

Ordinary navigation retains acknowledged in-place save boundaries within the
window's existing Undo budget. When a source is presented again, only its
matching path and stable committed version can resume that boundary. In-memory
steps, Redo and conversion actions do not transfer between pictures. A disk
Undo still checks the current file, fingerprint and owned checkpoint before
restoring. When the disk baseline is a small first frame, OneShot Undo prefers
the verified viewport-ready browse frame captured before editing. With no
adequate frame, the existing browse loader reads the restored original.

## 4. Raster adapter
Raster edit remains the reference Session behavior. Legacy `DecodedImage`/edit recipe rendering can remain behind adapters while persistent content is represented by `QiewerDocument`. Session-backed quick edits render from the immutable `OriginalPreview` through `RenderEditSession`; a save submits one immutable Session snapshot to the existing full-quality save worker. Do not force ordinary browsing through Document just because edit mode can adapt it.

Recipe cancellation is decided by the existing save runtime before acquiring
file-commit ownership. A superseded snapshot that already acquired ownership
must finish its transaction and retain any committed undo checkpoint; it may
not discard the disk effect or delete the published file as cancellation
cleanup. A matching live Session may accept the checkpoint through its existing
disk boundary. Otherwise the checkpoint stays on disk with an explicit
diagnostic path for recovery, while stale navigation/editor post actions retire.
SplitSession exclusively owns the explicit selected boundary as well as its
geometry/history. Both initial/forced detection and `SplitSession::Normalize`
resolve `SplitLayoutKind` from the effective split lines on each axis:
horizontal + vertical lines resolve to `Grid`, horizontal-only lines to
`LongImage`, and vertical-only lines to `WideImage`; when zero effective lines
remain, an explicit single-axis `LongImage` / `WideImage` fallback is retained,
while `1×1` or collapsed `Grid` layouts fall back to `WideImage` for
`sourceWidth > sourceHeight` and `LongImage` otherwise. Click selects a line;
blank clicks, numeric-field focus, reset and redetection clear it. Normalization
remaps the selected visual line after editing; Undo uses exact identity and
clears a selection absent from the restored snapshot. Delete resolves a current
hovered line first, then the valid selected line; mouse leave, moving onto the
toolbar or child controls, and focus loss retire hover, candidate-line, and
magnifying-lens feedback. Both actions mutate through SplitSession and never
fall through to deleting the file. Numeric fields hold drafts: keyboard `Tab`
selects the field draft for replacement and switches between the row and column
fields. Mouse click places the caret
(`start == end`), drag selects a character range (`start != end`), and
double-click selects the token natively; clicking toolbar blank space or the `×`
label preserves active numeric-field focus, and focused row/column fields draw
an ~2 DIP frame. Enter strictly accepts one digit 1–8 in both fields and calls
existing redetection (or re-runs the current layout's automatic detector when
both fields are empty), while Esc restores the committed values without leaving
Split. Native text/IME input retains priority. Boundary movement begins after
the Windows drag threshold, so click jitter does not create a history entry
before double-click deletion.
After initial detection completes, the row and column fields project the accepted
detection's actual values for Grid, Long Image and Wide Image modes. The source
choice places “不保留原图并切割” on the left and “保留原图并切割” on the right,
with keep as the default; removal remains the existing fully-successful-export
path and
retains the existing identity-bound deleted-asset Undo and close safety above.

Split export and current-animation-frame export use the same verified sibling
staging and file transaction helpers: new outputs publish without replacement;
explicit overwrite captures and revalidates the selected target identity.
Export automatically skips rectangles whose actual inset pixels are uniformly
opaque exact RGB white (255) or black (0), before creating or publishing a file.
Near-white/black, mixed pixels and transparency remain content. Skipped blanks
are counted separately from published outputs; if all are blank the source and
Split session remain intact, without a recycle/jump prompt.
Partial split success retains published outputs and reports the failing slice;
source deletion/navigation actions require the complete successful batch.
Conversion and Export applies the requested file-size cap before publishing.
Each encoding retry retires its previous stage by creator identity. The final
stage must satisfy the cap and pass format, dimension and alpha verification
before the existing no-overwrite publication transaction.

Compression Compare exposes separate Save, Create Copy and Cancel actions. Save
is the existing explicit `ConfirmCompression` action and uses the existing
source-write path: same-format output goes through the existing
replacement transaction and its identity-bound Undo checkpoint; a format-changing
Save publishes the new-format file and follows the existing source-replacement
preference and native-recycle availability. Create Copy publishes a unique
`_compressed` destination with `FileCommitTransaction::PublishNew`, always keeps
the captured source and does not add source-removal Undo. Cancel retires only the
owned unpublished stage.
## 5. PSD backend boundary

Delete requests first consult OperationGate's native-recycle capability and
ordinary busy/close admission. Before any dirty/tool/OCR, save, checkpoint or
worker side effect, manual deletion compares the accepted displayed/pane version
and captured companions with current disk versions. A modification, replacement
or unknown open-time reference requires a warning even when ordinary delete
confirmation is disabled. Cancellation changes neither the Session nor those
captured member versions. Consent authorizes the current disk versions only in
this local request; another change while the warning is open cancels it. The
display/folder authorities keep their accepted versions. Changed-source consent
never writes the old unsaved image over the new disk object.
A saved copy cannot become DeleteSource's target:
the request carries its original source/member versions. In-place continuation
uses only the trusted transaction's committed primary identity; companion
versions remain unchanged. Save completion settles output/checkpoint obligations
before retiring a stale continuation. Conversion/compression retain legitimate
disk Undo checkpoints; a retained source needs replacement-only Undo and no
pure-recycle backup. Split asks before task admission: keep the source and export,
remove the source and export, or cancel. Closing/Esc/cancel publishes nothing and
keeps the Split session. The removal choice applies only after complete successful
nonempty publication: the existing delete worker protects the captured slice
objects, creates the existing independent durable Undo checkpoint, then removes
the exact captured source through FileCommitTransaction::DeleteOwnedFile. It
does not expand RAW/JPEG companions or use Windows Recycle Bin. The existing
deleted-asset Undo restores the original without consuming slices. Successful,
acknowledged Split removal has session-only Undo: normal close may consume its
owned checkpoint/map only while every captured slice remains the accepted version
under protected handles. Empty `.qiewer_undo` directories are removed nonrecursively.
History eviction retains this checkpoint under the existing close owner, without
creating a false recovery note. Starting Undo revokes close-consumption authority;
unknown, failed, stale, interrupted or externally changed results remain recovery
data. Only the
originating current view opens the identity-checked first slice after removal.
Load generation, content revision and displayed source identity must still match,
and the source-replacement policy must allow navigation. Newer edits or another
workspace retain their UI state rather than being cleared by a late completion.
When the current ordinary directory projection can accept the published
members, Keep adds them without replacing the displayed source, and Remove
selects the first slice through the ordinary load owner with the remaining
directory context. The explicit first-slice command can use the current
directory list when the published identity still matches.
Verified same-directory deletion and restoration can update the existing
browse list before the folder scan completes. The accepted Undo result retains
its existing display target, checkpoint and recovery semantics.
Failure/empty/partial/stale completion retains the source. This explicit user
choice remains the Split-specific behavior; ordinary deletion now follows the
standard native policy described above. The native-recycle setting is enabled
and retains its persisted preference.

The PSD boundary projects the native parser's layer records through
`IPsdBackend::OpenStructure()`. The resulting `DocumentSnapshot` shares a
const parser snapshot for lazy original pixels and additional blocks.
`ToQiewerDocument()` uses the projected stable layer IDs, group parent
indices, and stack order to build its read-only tree. The native PSD workspace
uses the same record relations for its tree and movement dependencies.
PSD operation checks and projections read the native document. PsdQuickEdit
owns selection, staged edits, preview work, history, and save.

Unique Photoshop layer IDs are preserved as provenance and mapped to
document-local object IDs. Missing or duplicate Photoshop IDs use the
unchanged record order within the native document's fallback range. Section
end records stay structural. Clipping references the next lower unclipped
sibling in the same group. Group moves cover real descendants. Linked moves
carry the clipping dependency set under the existing gesture snapshot and
recheck coverage before applying updates. Shared embedded Smart Object source
edits cover its instances. A container move belongs to the selected instance.

The native operation matrix exposes preview, in-memory edit, PSD save, and
flattened export permissions with a reason for each denied outcome. Visual
admission also uses the workspace's existing preview and save prerequisites.
Text geometry scaling stays disabled pending native write-back verification.
Empty ordinary pixel layers can be renamed. Import uses the existing image
replacement and undo path for visible, unlocked, unmasked normal topmost
layers outside groups with compatible merged RGB data. Import creates RGB
and Alpha channels and makes subsequent transforms available. The original
zero-area layer contributes nothing to the merged preview.

The native PSD workspace derives its Quick (default), Complete and typed layer
views from the same complete `UnifiedLayerRef` index. Quick classification is
conservative and uses existing image capabilities and text feature metadata;
visibility of a row is not edit permission. Search matches current text, layer
names and aliases and bypasses tree collapse. Canvas hit testing uses the
complete index and temporarily reveals a filtered hit in the current view. The
session's layer aliases, manual include/exclude overrides, collapse state and
explicit reveal are presentation-only, never serialized to PSD, and excluded
from Undo/Redo and Dirty. Aliases and manual overrides are persisted in bounded
per-file-version configuration under LocalAppData/Qiewer/PsdQuickEditLayerViews.
The record requires the exact stable file identity/content version and raw
layer count; externally modified/replaced files or unverifiable identities
never inherit raw-index preferences. The workspace loads the record before
filtering, saves it at classification change, alias focus loss or session close,
and transfers preferences to a newly confirmed in-place PSD publication.
Configuration publication uses the existing FileCommitTransaction authority;
failure leaves the current presentation state intact and does not affect PSD
save status. Collapse and explicit reveal reset on open. Controlled GUI tests
do not write actual user-profile configuration. A pending text transaction
retains its selected row while filters change. Empty search results clear the
active inspector instead of leaving a hidden mutation target. No second
writable PSD model or history is introduced. Cross-version template mapping
remains a separate future configuration feature.

Fast image transform feedback (pointer drag, keyboard nudge and scale
trackbar) uses a bounded D2D overlay only for a single ordinary target with
supported upper raster/text layers. Their visible bounds are tracked after each
transform frame: the overlay is paused while the moving target intersects an
upper layer and resumes only after it leaves; the last accepted composite stays
visible during the pause and while the exact result settles after release. Groups,
adjustment/fill layers, unsupported blends, masks, effects, clipping and shared
Smart Object instances remain on the exact-preview worker path. The incremental
fast backdrop always starts from the original accepted `g_imageBasePreview` and
keeps that same raster as its merged-truth source; it never consumes the already
composited preview as the next gesture base. Image-only fast composition is not
used while committed text edits exist. This is a
conservative presentation fallback, not an approximation of Photoshop
occlusion.


PsdQuickEdit restores text cancellation and Undo/Redo from its existing document
snapshots. Image pointer drag, keyboard nudge, scale-trackbar and property
input use one baseline/commit boundary owned by the same native session. A real
change creates one history node and advances the existing revision; returning to
the baseline creates no node, does not clear Redo and does not change Dirty. The
image gesture commits on pointer release, while Escape/`WM_CANCELMODE`
restores its baseline. Capture loss (`WM_CAPTURECHANGED`), Escape,
`WM_CANCELMODE`, disable, hide and destroy cancel an unfinished draft without a
history node; pointer release and valid numeric confirmation/Enter commit it.
The shared `numeric_scrub_edit.h` lifecycle owns numeric scrubbing, bounded
steps, cancel-on-disable/hide/capture-loss and Enter handoff for PSD numeric
properties; each accepted gesture still enters the PSD owner's single baseline
and commit path. A click without a drag enters text editing; double-click
selects the value, never resets it. Alt+click requests the existing owner reset.
Outside clicks release numeric input focus before the next operation and use
the owner's existing validation/commit. Escape restores the text-edit baseline
before leaving the field; it does not close the workspace. A card-level reset
affordance is explicitly clickable and retains its own scoped reset authority. Tool/layer changes, Undo/Redo, save and export finish an
active image gesture before operating on the document. During snapshot
restoration, native text/image form collection is suppressed: reselecting and
repopulating controls must not write the old form values into the restored
document. Restoration uses the existing unified-layer selection path so the
list highlight and Inspector refer to the same layer. Normal user edits resume
after rehydration.

The PSD canvas area owns a presentation-only `g_canvasZoom` factor (wheel zoom
only); it is reset on open and never enters document state, Dirty, history,
preview snapshots or PSD serialization. `WM_MOUSEWHEEL` over Inspector or
History keeps scrolling those panes. Canvas-wheel input no longer edits layer
scale; layer scale comes from property numeric fields, the scale trackbar or
transform controls. The layer panel defaults to the complete stacked tree while
keeping Quick edit as an explicit filter. Rows show type, visibility, protection,
fx/mask indicators, clip target and shared row/thumbnail presentation; the
selected row keeps its 42-DIP height, while the inspector exposes capability-gated
actions through the same PSD command and transaction owners. Clip-related rows
share a secondary highlight. Batch rows use their separate 40-DIP inline layout.
Text layers keep vector geometry scale and W/H disabled/read-only with a
`textGeometryScale` reason until native non-destructive write-back is validated
(Part 2); translation and text-content edits remain separate.

Clipping children keep independent coordinates by default. Selecting a clipping
base exposes session-only 独立移动/关联移动/取消 controls; linked movement is an
explicit opt-in. Linked movement validates every attached child's transform
capability before changing the base and computes children from the gesture
baseline plus total floating displacement (one final rounding), not from
per-frame rounded deltas. One base/child movement gesture produces one history
node. Real layer groups (Pass-Through and Isolated) share the same
baseline/commit boundary in one transaction with a single Undo node; group scale
is allowed for image-only groups while groups containing text or unmodeled
`vmsk`/`vogk` vector shape children fail closed with an explicit reason rather
than being silently skipped. Linked and independent pixel/vector masks preserve
relative/absolute coordinate semantics and `0`/`255` out-of-bounds defaults.
Curves LUT adjustment layers, verified `Normal`/`Multiply`/`Screen`/`Overlay`
blend modes, embedded Smart Object source replacement (separated from instance
transform), and empty-layer `ImportContent` at any stack depth (including below
visible layers) are supported under S3/S4 full-stack recomposition.

`BuildFastInteractionBackdrop` is retired from production paths; interactive
preview and real-Alpha hit-testing (`HitTestViewportScene`) run on the S3/S4
`ViewportCompositor` GPU path. A transparent text-box gap first selects the
topmost eligible text layer; another click at the same point cycles to the
eligible layer underneath. Dragging the selected text's gap moves that text.

PSD save composite verification is edit-domain aware. Text-only visual edits
recompute the complete `editedTextCompositePreview` and reject a mismatching
`refreshedComposite` before any file is created; an isolated translation keeps
its stronger exact proof. When image edits are also present, the UI owner first
validates the text composite with `validateTextCompositeForSave` before image
composition, then passes that prevalidated text baseline together with the final
image+text composite to `saveAs`. The final mixed raster is never compared with
a single translated text layer; missing prevalidated text evidence fails closed.

The existing latest-only PSD preview lane carries a `PreviewOperation` value
describing text, image replacement, image-content transform, image-container
transform or mixed work. It does not introduce a second preview owner. The
immutable worker snapshot and operation descriptor are committed only when the
existing session/document/request generations, document revision and operation
kind still match. Image composition restores the union of the original and
current layer bounds before applying the transformed contribution. A bounded
worker-prepared source proxy (maximum 1024-pixel edge, up to eight overlapping
layers plus the selected layer) may feed interactive D2D feedback only when a
single edited image layer is topmost in the visible PSD stack. Upper-layer
occlusion or multiple edited image layers keeps the last settled frame during the
gesture and queues one exact worker result after release. The proxy is
presentation cache only and is excluded from history, Dirty comparison
and PSD serialization. Unsupported group/mask/effect/clipping/blend/depth structures remain
read-only with an explicit capability reason rather than receiving an
inaccurate preview, and the same capability is rechecked before PSD save.

PSD history nodes use the native session's monotonic `g_revisionSequence`.
Undo/Redo restore the selected node's revision but never rewind this allocator;
a branch after a saved node therefore gets a different dirty/thumbnail/preview
identity. Saving binds `g_savedRevision` to the successfully committed node;
revision differences are not displayed as an operation count.

PhotoshopAPI is not present as an adopted Final HEAD backend. A future backend must enter through `IPsdBackend`, run Shadow/Parity Gate, and switch Save Authority separately.

Unsupported PSD features keep metadata/fallback evidence; they are not silently rewritten into a lossy new authority.

Text visual edits use a shared `HasVisualTextChange` predicate for text, font, size, fill color and justification. Text-only metadata rename is not a visual edit. `TextVisualEditCapability` is shared by the inspector, search/replace, batch, preview and PSD save. The current text composite implementation accepts visible, unlocked, ordinary 8-bit RGB text without unsupported layout, effects, masks, clipping, blend or opacity; other text is viewable and its visual properties are read-only with a reason. Layer renaming remains a metadata-only path. 16-bit RGB text pixel edits are not exposed because the current exact text composite implementation is 8-bit only. The font catalog must be ready before visual mutation; installed font and glyph checks remain required before saving. Real PSD/Photoshop visual equivalence and Windows behavior require the final acceptance phase.

QuickEdit visual PSD Save/Save Copy freezes an immutable document snapshot and
renders a native-resolution composite through `RenderViewportSceneFullResolution`
(falling back to the legacy CPU exact compositor only when the unified renderer
declines a case). `Document::saveAs` accepts that raster explicitly, replaces
the original RGB merged planes, refreshes the embedded JPEG thumbnail from the
same raster before write, retains unknown additional blocks byte-for-byte
(including padding bytes), and stages/commits atomically through
`PsdOutputStage` / `FileCommitTransaction` with external-modification conflict
protection. Positive-count auxiliary channels retain their exact bytes (raw or
RLE). The S5-1 three-tier writeback capability matrix is enforced before commit:
- **Tier 1 (Native PSD writeback)**: 8-bit RGB, positive layer count, verified
  `Normal`/`Multiply`/`Screen`/`Overlay` blend modes, Curves LUT, linked and
  independent pixel masks, clipped layers, embedded Smart Object source updates,
  empty-layer import, and unlocked metadata renames. Composite or thumbnail
  encoding failures abort publication and leave the original file untouched.
- **Tier 2 (Preview & flattened export only, `canSavePSD = false`)**: enabled
  unmodeled complex layer effects (`lrFX`/`lfx2`/`lmfx`/`lfxs` such as
  glow/bevel/shadow), 16-bit RGB visual/text edits, and negative layer count
  (merged transparency) documents. `canExportFlattened` stays enabled with an
  explicit reason explaining why native PSD writeback is blocked.
- **Tier 3 (Read-only / visual write refused)**: CMYK/Lab/Indexed color modes,
  locked layers (full/position/content/transparency per operation), unmodeled
  `vmsk`/`vogk` vector shape geometry reshaping, and missing-font text
  rasterization save. Unlocked metadata-only `Rename` remains permitted.

Metadata-only saves retain original composite/resources. Dirty/history authority
remains solely inside `PsdQuickEdit`.

## 6. AI import and neutral content

Current AI architecture reuses the existing AiElementEdit identity/PDFium/native-recovery path and adds a normalizing seam:

```text
PDFium objects + Illustrator native recovery
  -> AI Import Normalizer
  -> AiNeutralDocument (geometry/text/style/image/provenance/fallback)
  -> retained scene / spatial index / dirty-region renderer
  -> optional QiewerDocument shadow adaptation
```

`BuildQiewerDocumentShadow()` is explicitly shadow adaptation. It does not create a new AI session, worker, Undo/dirty owner or PDF parser authority.

Neutral nodes preserve provenance (`backendObjectId`, paint order, contributing/collapsed ids) and mark unsupported/local raster fallback explicitly. Retained render state tracks visibility/spatial/dirty rendering inside the existing AI capability; it is not a second DocumentSession.

## 7. Resources

Document objects refer to resources; they do not require every raster/vector resource to be copied into document-owned memory. Actual pixel resources use the `ImageSurface`/resource-owner contract. External/shared/GPU lifetime remains with the producing owner/lease.

Ordinary PDF page images belong to the existing `PdfSessionRuntime`, separate
from persistent content and the worker backend. Its local cache retains at most
32 pages. Cache hits and same-page updates refresh recency; an update cannot
discard other pages or replace a larger raster with a smaller preview. A hit is
complete only when its dimensions satisfy the requested edge and known page
aspect ratio. Zoom-detail requests may reuse an adequate retained raster while
preserving the existing view transform. A miss still uses the existing PDF
render route; retention does not guarantee that an evicted page avoids rendering.

The committed page remains the session owner's state. Only document open and
accepted page commits publish the cache's mutex-protected current-page snapshot;
speculative worker targets cannot change it. Opening another document, failing
an open or exiting releases local pages and reservations. Old document results
remain subject to the owner's generation and receiver currentness checks.

When navigating away from an active PDF document (B5 short-return policy), `PdfSessionRuntime`
preserves a bounded `InactiveDocumentRecord` (capped at 2 inactive documents, 30s TTL).
The record retains the verified `LogicalPathKey`, opened `FileIdentityRecord`, page count and last-viewed `pageIndex`,
view bookmark (`zoom`, `fit`, `pan`), and the decoded CPU page working set. The active backend
session is fully closed and released upon exit, avoiding false retention of worker sessions.
Exit cannot restamp old pages with a newer file identity. Active and inactive page buffers
share an owner-local byte budget, including both source and display pixels; inactive LRU
documents are reclaimed before active non-current pages. Only the committed current page
may exceed the budget, and becomes reclaimable on exit. Existing maintenance prunes idle TTL.
Returning to the same PDF re-opens the document through the backend to obtain authoritative
metadata (increasing open count), but skips rendering when the cached page meets requested quality
(render count stays constant), restoring the page index and view bookmarks immediately.
Background identity snapshots must agree before and after open/render and with the retained
record. Changed page count, insufficient page quality or rejected restore uses the cold route;
the receiver cannot display a rejected cached candidate. UI entry/exit/commit uses only
the existing folder identity snapshot. A render upgrade preserves the bookmarked zoom's
document scale instead of interpreting it at a different raster width.
Active page navigation also rejects a known changed opened identity before a UI cache hit,
and validates background render identity before committing a page. Overdue or rejected open
results retire their backend on the existing auxiliary thread path, as does normal navigation
exit; shutdown retains its existing synchronous owner teardown.
Inactive lookup and invalidation resolve paths through the existing folder index policy.
The background PDF identity query ingests the known directory policy before indexing a
return record; case-sensitive directories keep distinct keys.

PDF export is an execution transaction owned by the active PDF/session caller,
not persistent document content. The backend writes each page to a
request-specific, creator-owned sibling and publishes the final PNG without
replacement only after the complete stream is flushed. A competing final file
is preserved. A successful remote export may return the physical identity of
the final transaction's committed object; changing the final pathname before
response delivery cannot substitute another object in that result. Failure or
an unconfirmed response returns no identity, never a fresh pathname query.
Cancellation, timeout, worker reset or shutdown retains committed files and
unknown worker siblings; only proven owned temporary objects may be cleaned.
An export whose publication is unconfirmed is not automatically replayed.
Export cancellation therefore cannot create a partial persistent document or
change page/history/dirty authority.

A Document may contain raster, group, text, smart-object-like/provenance/fallback structures as supported by the importing adapter. Lack of a normalized representation must produce an explicit unsupported/fallback path rather than inventing fidelity.

## 8. Save authority

Save Authority is capability-specific and cannot move implicitly with an importer or renderer.

`FileCommitTransaction` executes source replacement without acquiring Session
or save decisions. The caller supplies the expected stable physical version.
The helper denies concurrent source writes/deletes, checks that held object,
and renames it by handle to a private recovery sibling. It publishes the held
stage by handle without replacement; a newly claimed destination is never
overwritten. Recovery also renames without replacement, retaining the old
object and reporting its recovery path if the original name is occupied.
There is a bounded interval in which the original name is absent; this protocol
does not promise a filesystem compare-and-swap or atomic visibility of the
entire two-rename transition. Publication results carry committed identity and
any retained recovery/staging path. Successful publication cannot be undone by
late cancellation or pathname cleanup. Undo checkpoints are independent copies,
so a writer retaining the old file object cannot mutate checkpoint bytes.

Replacement preserves ordinary DOS attributes, the original DACL (including its
inheritance protection), and creation time, and preserves all
three file times when requested. It fails closed for missing/unstable source
identity, cross-volume stages, live writable/delete handles, readonly,
reparse-point, compressed/encrypted objects, mismatched owners/ACL bytes, and
named data streams whose merge semantics are not implemented. The existing
handle-based Zone.Identifier preservation remains supported; DACL inheritance
protection is copied only after the existing owner/ACL admission succeeds. These refusals preserve the source and report
the unsupported condition; they are not silent metadata loss or a path-based
replacement fallback. `PublishNew` likewise holds and renames the stage object
without overwriting a competing destination.

Native PSD captures a stable source version around background document parsing
and accepts it with the current open result. Original-save commits against that
version, updating source identity and the saved history node only on success.
PSD preview/copy export determines the real final path before explicit overwrite
confirmation. The existing native caller, AI UI and PBR Host capture an existing
target identity or a new-target declaration, while execution writes only its
exclusive sibling stage. Source aliases are ineligible export targets. Encoder
failure and stale/undelivered completion never delete a final output. Stage
guards protect pathname ownership during encoding; publication compares the
completed stage identity after transferring its handle protection.

Ordinary image deletion captures folder pairing case policy and open/scan
member identities without synchronous UI-thread disk I/O (`CaptureOrdinaryDeletePlan`),
verifies current disk versions on the existing delete worker (requesting explicit
review before dirty-save or Recycle Bin side effects if versions changed), and
calls `RecycleNativeSource` on the original path **without creating any full-file
physical checkpoint backup**. Unknown or changed namespace/case policies cannot
silently select different companions. No permanent-deletion or private-trash
fallback is introduced: Windows must report successful `PostDeleteItem` and a
nonnull recycle item before a member counts as recycled; disappearance alone is
insufficient. Known effects remain recorded even when cancellation or an
operation-level error arrives afterward. If `PostDeleteItem` yields a recyclable
item without a recoverable filesystem identity or PIDL, UI surfaces that honestly
without a false Ctrl+Z Undo hint.

`DeletedAssetUndoRecord` explicitly separates `DeletedAssetUndoSource::NativeRecycle`
(ordinary deletions, holding `NativeRecycleUndoMember` + `DeletedBrowseRestoreContext`
for incremental browse order and thumbnail restoration) from
`DeletedAssetUndoSource::Checkpoint` (Split source removal and discovered legacy
backups, preserving `.qiewer_undo` / `.map` / `.recovery.txt` guarantees).
Bounded history eviction and window close leave Windows Recycle Bin objects
untouched and create zero physical recovery files for `NativeRecycle`.

Ctrl+Z executes `FileCommitTransaction::RestoreNativeRecycledSource` for
`NativeRecycle` records: it binds the identity-verified recycle path through
`FOLDERID_RecycleBinFolder`, verifies `SIGDN_FILESYSPATH` and `SIGDN_NORMALDISPLAY`
against `originalPath`, invokes Shell `undelete`, strictly refuses occupied
destinations (`ERROR_ALREADY_EXISTS`), missing parent folders (`ERROR_PATH_NOT_FOUND`),
missing/purged Recycle Bin items (`ERROR_FILE_NOT_FOUND`) or identity mismatches,
and never overwrites third-party files. Partial batch restoration tracks per-member
`restored` and `permanentlyUnavailable` states so retries never repeat already
restored members and permanently unavailable entries are retired cleanly without
wedging history. When still in the same replaceable folder (including empty-after-last-delete
folders, explicit input sources, RAW/RAW+JPG companions and Explorer sort orders),
`ApplyVerifiedBrowseChange` incrementally updates browse projection and selects/loads
the restored image; if the user switched folders or is in a non-replaceable mode,
disk restoration completes without yanking the active view.

Checkpoint-backed operations (in-place edits, compression/format-conversion
overwrites, Split source removal and restarted/discovered `.qiewer_undo` backups)
retain their full `Checkpoint` restore, close acceptance and `.recovery.txt`
obligations in `FileCommitTransaction` and `DeletedAssetUndoRecord`.

- raster save remains the existing edit/save chain (`DocumentSession` state + workspace/recipe save lifecycle). Both a quick Session and the full workspace submit the same state snapshot; completion marks the exact submitted state saved, so a later S2 edit remains dirty after an S1 completion;
- PSD save remains existing PsdQuickEdit until separately gated;
- AI export/save remains existing AI capability rules;
- a read-only `QiewerDocument` adapter is never sufficient evidence to switch round-trip save.

The existing `OperationGate` still blocks new image mutations while a source
save is pending. An immutable S1 copy save can complete after the live quick
Session history moves to S2 through its existing Undo handler; completion must
mark S1 saved without resetting S2. Quality results and stale source/native
requests cannot establish dirty state or replace the Session projection.

In Full-editor Mask, the first Undo/Redo/history-selection action while a sample
is pending cancels that sample only, invalidating the existing Chroma generation
without moving DocumentSession history. A later committed history navigation
retires Mask's working, baseline and distance/preview inputs; the existing
owner-qualified preview worker prepares them again for the accepted Session
state. The selected tool/polarity remain presentation state, and late work cannot
restore the discarded sample or old working pixels. Undo remains available to
cancel a pending sample even when the Session has no earlier checkpoint.

## 9. Unsupported/fallback rule

Auto Optimize exposes immutable typed component results. The mutable bool
component API is retired. OpenCV builds use the Restore adapter for rendering;
the compatibility analyzer remains for intent/provenance. Non-OpenCV builds
retain their compatibility pixel renderer but report SDK unavailability and
cannot create successful Restore artifacts.
Importers must prefer:

1. normalized native representation when supported;
2. provenance-preserving local fallback for unsupported objects;
3. existing production backend fallback when parity is not proven.

They must not flatten an entire document merely to make the new model appear complete.

## 10. Review rule

Any new structured format must answer separately:

- persistent content owner;
- Session/action-history owner;
- workspace owner;
- renderer;
- resource owner;
- import provenance;
- unsupported fallback;
- save authority.

If two components can both write selection/Undo/dirty/revision, the design fails architecture review.

Accepted raster exit cancels the existing preparation ticket before restoring
the retained browse frame and animating its image rectangle. The workspace
owns the session until that presentation finishes. Native PSD/AI close retains
its dirty/busy decision, then performs the reverse entry animation with edits
blocked; application shutdown can request a synchronous confirmed close.

PSD composite preview execution may use a read-only callback to the host
existing DecodePsdComposite for modes unsupported by the native RGB decoder.
Initial and exact native jobs capture the callback/path and keep their existing
generation checks. Preview refresh reuses accepted source pixels; this does not
change PSD text support, save authority, or silently flatten unsupported edits.
Explicit render/export uses the native-output helper: visual text mutations
require the edited document composite, and an unchanged source may use the
host composite decoder. Embedded thumbnails are not eligible native outputs.

PSD render-to-raster transfers its explicit Full-editor intent to the existing
pending workspace entry before asynchronous OpenPath resolution. Existing
resolver pending state prevents entry against the old source. The ordinary
presentation housekeeping resumes it once current-source pixels are ready,
including progressive and cached first-frame paths; there is no PSD-specific
second pending edit authority.


### PSD original-save physical publication (PR67, 2026-10-13)

PsdQuickEdit remains the sole PSD document/session/edit/history owner. Its original-save route adapts the previously captured PSD open-version into the shared low-level FileIdentityRecord, validates the saved staging object, and delegates original publication to FileCommitTransaction::ReplaceSource. The transaction verifies the actual original and staged objects through protected handles, creates a flushed sibling recovery-intent record before displacement, and publishes without overwriting a third-party pathname occupant. Committed PSD version metadata derives from the actual committed object handle, never from reopening the mutable source pathname. A refused or uncertain publication preserves current edits/dirty state. Save Copy delegates to no-overwrite PublishNew. Directory-entered recovery discovery and explicit no-overwrite recovery use the existing file transaction and deleted-Undo executor, as specified in the Resource/Async Authority. Native Explorer Restore and isolated installer acceptance remain separate boundaries.


### PSD stage cleanup after errors (PR67, 2026-10-13)

PsdQuickEdit serializes with CREATE_NEW and obtains the staged PSD identity from the codec creator handle, carrying that identity through verification rather than re-adopting the pathname. Preparation failures may only delete a matching staged object via `FileCommitTransaction::DeleteOwnedFile`. A publication failure or uncertain result preserves the stage and recovery evidence; exception cleanup no longer deletes a temporary filename that may belong to a third party. PSD/PSB production round-trip evidence is recorded separately from static/low-level tests; failed saves preserve memory edits, dirty state and history.


### Ambiguous multi-RAW browse pairing (PR67)

FolderBrowseRuntime continues to own the scan snapshot and CasePolicy. Both provisional and full folder scans treat multiple RAW files with the same normalized stem as an ambiguous companion set: no RAW is selected from enumeration order, both RAWs remain visible when companion preference is enabled, and the raster asset has no automatic rawPath. Full-scan PhotoAsset member identities derive from the already captured fingerprints. Provisional assets without those identities cannot authorize paired deletion. PhotoAssetPaths refuses changed policy or either changed member version; DeletePhotoAsset transports these captured identities into the existing checkpoint preparation, which verifies each expected object through its protected source handle. An old scan therefore cannot adopt a replaced RAW between selection and preparation. Controlled production tests use project-local real JPG/RAW copies; unknown filesystem policy and native Explorer Restore are reported separately from logical-policy and refused-delete evidence.


Ordinary disk EditSnapshot and deleted-asset Undo records carry the captured
checkpoint identity/version. The low-level copy protects that expected object;
a replaced or rewritten checkpoint cannot be restored or cleaned by its name.
Discarding UI history does not silently delete a surviving unique recovery object.
On normal application close, accepted clean ordinary in-place commits may retire
their session Undo copies. The existing checkpoint owner retains publication and
acceptance facts after UI-history eviction; physical cleanup protects and verifies
the final committed output and the owned checkpoint/map. Unaccepted, uncertain,
externally changed and unresolved deleted-file recovery remains available across
close. The explicitly accepted session-only Split Undo follows the all-slices
close condition above; it does not grant permission to sweep old recovery folders.
The current application recovery menu projects read-only discovered mappings onto
the existing Undo executor after explicit user intent. It is not a second Session,
history or persistent-document owner.

PSD/PSB 属性控件的格式化显示不能回写成用户未请求的编辑：原始字号
显示未变化时保留文档完整精度，实际输入变化才进入原文字编辑路径。
CMYK 文字像素编辑继续安全拒绝；仅层名编辑使用原层数据保存。

PSD 纯文字平移扩展现有工作区手势快照和 Revision，不引入新历史。
整数文档像素偏移同时进入 Dirty 比较、Undo/Redo、精确预览和保存。
当前仅开放一个普通前景文字层加一个全画布普通不透明像素背景的可验证结构；
含 Txt2、分组、未知图层块、保护位置、复杂混合或合成不一致时拒绝。
原文字通道字节与局部文字描述保留，写盘只平移 TySh 的 tx/ty 及主图层矩形；
必须同步写入与重建结果一致的合并 RGB 及缩略图，不依赖重新栅格化或字体枚举。
纯平移不能与其他尚未保存重开的视觉操作混用，防止近似合成覆盖精确结果。
文字移动的原始合成验证和最大 1024 像素边长背景/字形代理由既有缩略图 worker 准备；
验证失败时禁止平移。Direct2D 使用已验证的有界代理提供拖动反馈，提交后仍以精确
worker 的结果为准。代理仅属于工作区表现缓存，不进入 PSD、文档快照或历史。
Core 序列化在私有副本上执行，缩略图编码和写盘失败不改变调用者原有编辑；
成功时用已序列化字节预解析的文档更新内存基线，避免同一对象重试时重复平移。

Recovery classification distinguishes durable prepared intent whose original still
matches at its source from an original moved into recovery. Missing staging alone
cannot imply source loss. When discovery merges a map and journal, explicit restore
protects, reads and validates both captured artifacts before publishing without
overwrite, then cleans only those owned mapping/journal objects. Recovery pixels
remain available for explicit identity-bound cleanup. A successful rollback attempts
to remove its own journal and reports any cleanup failure.

AI adjustment/isolation/export visibility includes every ancestor. Missing, cyclic
or out-of-range parent chains fail closed; a hidden group cannot schedule isolated
rendering for a visible-marked child. Index adoption remains before editable-element
admission in the existing UI, without a second action history.

### Ordinary browse rotation via quick DocumentSession (Plan A / F-26)

Ordinary browse-mode rotation (`RotateCurrent`) enters the existing quick
`DocumentSession` (`EnsureQuickRasterEditSession`) instead of writing directly to
disk on the UI thread. Rotation mutates `CropTransformState::quarterTurns` and
creates a Session checkpoint (`hasUnsavedChanges`), keeping the source file untouched
until explicit Save, close confirmation, or navigation confirmation. Navigating away
after confirming save submits an immutable `EditSessionState` snapshot to
`RecipeSaveRuntime` and resets/detaches the UI workspace (`EditWorkspaceRuntime`
and `EditCommitCoordinator`) so subsequent images are never blocked by the in-flight
background save. Pure quarter-turn JPEG saves stage losslessly via
`RotateJpegLosslesslyQuarterTurns` (falling back to full decode/render + encode with
a user warning only if lossless staging fails before commit).
