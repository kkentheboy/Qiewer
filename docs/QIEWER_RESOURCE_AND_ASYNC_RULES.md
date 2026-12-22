# Qiewer Resource and Async Rules

Current edit-save completions reconcile ordinary browsing and any existing
thumbnail snapshot for the same directory. The thumbnail projection inserts
the verified output path if needed and uses the committed file identity for
size and timestamps. A full render supplies output dimensions when available.
In-flight thumbnail dimension probes are invalidated before the next draw
recalculates candidates under the existing filter and sort settings.

The ordinary image information panel admits a shooting-metadata read only
when expanded for a JPEG or RAW file. ViewerApp allows one active read and
drains it through its existing owner-completion timer and auxiliary-thread
join. Closing the panel or window, a source version change or a new image
generation invalidates the result. The worker checks the captured identity
before and after metadata I/O. The UI checks the still-visible path, version
and load generation before presenting the result. First-frame decode,
prefetch and image caches never request shooting metadata.

The running-image panel reuses its existing worker/query and generation. Each
active peer row may retain at most 160x160 sRGB/display pixels and one small D2D
bitmap; replacement/clear destroys that row's resources. Query responses validate
version, exact byte size, request id, HWND/PID and bounded dimensions. The sender
only samples an already presented CPU image; no decoding, file read or full GPU
readback runs in the query. The receiver transforms on the existing worker;
WM_PAINT only uploads the small row bitmap. Device loss clears the GPU handles.
The UiPayloadMailbox retains panel payloads across failed posts; ordinary owner
messages drain them through the same generation/self checks. Closing stops
admission, joins producers and releases row resources before render-target/COM
teardown. All bitmap recreation paths release row GPU resources; profile changes
also discard old prepared row pixels. Equal bounded pixels reuse the prior bitmap.
The self card projects existing tiled presentation rather than its marker bitmap.
The completed first raster paint broadcasts readiness through the existing
window-change notification, avoiding the periodic refresh delay for new peers.

Normal and Compare picker opening read the active scan kind and deferred scan
generation from FolderBrowseRuntime. Same-directory ordinary scans keep their
authority for source indexing and prefix discovery. Ordinary success, failure
and terminal delivery can resume directory preparation for the still-current
picker target. A newer directory request uses the existing generation and
ticket to reject late results. The worker distinguishes a failed current-folder
enumeration from a successful empty folder, and reports partial results when
some entries are unreadable or a folder list exceeds 512 visible directories.

Paired RAW/JPEG startup resolution carries the existing initial-path ticket,
cancellation and captured session preference. It reuses FolderBrowseRuntime's
complete one-to-one projection and leaves ambiguous/failed/cancelled probes on
the requested source. Accepted full scans reconcile the preferred member only
with automatic direct-open selection enabled and outside dirty edits, using the
existing load authority. A RAW-to-JPG result carries notice eligibility through
the existing initial-path acceptance. The UI requests the notice after the
first paint, rechecks the presented source, and claims the acknowledgement via
the settings transaction before presenting it. The format button uses
normal operation admission and dirty-edit confirmation; a cancelled navigation
cannot publish a new preference. A successful switch affects later navigation
and opens in all attached hosts. Ordinary Recipe and detached/attached Session saves prepare a private
`BeginSubmission` reservation, then reserve queue nodes, source mappings and
post-action state under queue-then-state lock order before publishing a
shared generation token. Failed preparation or publication returns to the UI
without retiring the earlier save or its post action. Only admitted requests
may account terminal completions; an already-committing predecessor retains
its physical commit and backup settlement.

Ordinary raster-wheel zoom applies axis-specific centering through
`StepWheelZoomPanAndAnchor`. Shared unlocked pan bounds retain their prior
half-viewport margin for canvas dragging and other non-wheel input routes;
menu/keyboard, PDF, Compare, Sequence and gestures do not inherit the
ordinary wheel anchor strategy.

Browse-mode rotation now belongs to the quick DocumentSession and uses normal
dirty-edit confirmation and source identity checks before a RAW/JPEG member
switch. No separate rotation auto-save or deferred-navigation authority exists. This does not force
other windows off their current image. The shared mapping is non-inheritable
and released with its owner.

Explicit drop collections travel through the existing initial-path ticket and
generation. The resolver checks ordered paths and deduplicates logical keys;
explicit sources do not substitute RAW companions. Dirty cancellation or an
empty/failed resolution leaves the previous source installed. Installation
retires prior folder scan tickets and deferred order work, and directory scans
do not expand an active collection after file operations. Shutdown retains the
existing initial-path/folder cancellation and join ownership. Notification
history is a bounded display projection; loading leases and exact completion
currentness are unchanged.

Temporary-group JPEG/meta publication and validation share the existing named
mutex mechanism across instances. Metadata carries the existing physical file
identity fingerprint of the published JPEG as well as the source fingerprint;
an incomplete or mismatched pair is a cache miss. A complete pair remains a
fallback while its source is unavailable. Resolve validates under the mutex but
does not return a file-read lease, so later consumers still handle open/decode
failure normally. Cache state remains rebuildable and is not recovery evidence.

Toolbar glyph painting runs synchronously on the ViewerApp UI thread. It uses
native GDI with 4x supersampled premultiplied alpha DIBs, so image workers
using the existing GDI+ decoder fallback cannot serialize toolbar painting
through GDI+. ViewerApp owns bounded UI-thread presentation caches
(`qiewer::lucide::GlyphBitmapCache`, `qiewer::editorshell::RoundRectSurfaceCache`,
a single reusable owner-button scratch double buffer, and a fixed-capacity
open-addressing D2D solid-brush table) cleared on DPI change and window
teardown; these are pure UI presentation caches, not business, decode, or image
caches, and do not change decoder, budget or shutdown ownership. Toolbar and
common editor-rail glyphs use the checked-in Lucide SVGs compiled into
immutable native path commands. The presentation adapter rounds coordinates
after supersampling; the caller still owns DPI, button state and placement.
SVG compilation is an offline development operation, never paint-time I/O or
decoder work.

Settings creates and lays out its native shell while the top-level window is
hidden, then shows the initialized modal window and synchronously completes its
initial parent/visible-child paint before entering the modal loop. Showing only
the cards must not leave owner-drawn rows waiting behind other UI messages.
The Settings HWND uses Windows descendant double buffering so erasure and
owner-drawn tab/card/row updates do not expose an intermediate partial shell.
This is OS presentation backing, not another application cache or state owner.
Provider status is projected
from the existing asynchronous check; ordinary control population must not
repeat its registry/provider walk synchronously before first paint. Detection,
cancellation and dialog teardown remain with the existing Settings owner.

Ordinary toolbar state refresh projects visibility, enabled and checked state.
When an immediate hidden/shown projection is already settled, it does not repeat
native-child layout. Startup and actual mode/geometry transitions retain their
explicit layout paths; command eligibility and source-currentness checks still
run on each refresh. Verbose NavigationUiTrace samples distinguish toolbar,
bitmap commit and title work from background image execution.

Floating toolbar transitions project the destination controls and their geometry
before painting the snapshot. Snapshot preparation does not show those native
controls. The complete toolbar animates as one frame, including Advanced HDR,
model and material previews. Immediate reveals and the native-control handoff
keep the completed visual in an input-transparent owned frame until the native
children and parent panel have painted and reached the compositor. The frame
and its pixels are released at that handoff.
Live owner-drawn buttons compose their background and glyph in one local
buffer before copying pixels to the child window.
Toolbar and editor-rail layout own the help button's native visibility.
The help painter owns the popup content and geometry. Flat PreviewCore
browsing uses the ordinary help button and the existing parent-overlay region
to display its popup above the image.

Ordinary browse-wheel zoom is ViewerApp transform presentation. Inputs within
180 ms accumulate the existing target scale. A pause starts a new anchor, and
movement beyond 10 DIP resamples an ordinary raster wheel anchor from the
currently presented transform. A running animation keeps its QPC frame clock
through either anchor change. Pending wheel input retains the long-image scroll
preference of the input and tests it against the accepted target's initial view.
Navigation, workspace changes, pan,
resize, Fit/Actual and shutdown retire the group; PDF, Compare and other workspace
paths keep their existing input semantics. This state neither increments a
generation nor owns decoded pixels. Detail requests continue through the existing
70 ms debounce and load/runtime request-currentness checks; superseded, failed
and shutdown work remains retired by those owners.

Status: **Current**.

Model material preview intent belongs to AdvancedPreviewHost and uses its
existing worker thread with one latest-wins pending material slot. This slot
has a local request serial and carries the Host path/generation; it never
increments the model generation. Same-source supersession drains in-flight
IPC, while navigation/exit/shutdown invalidate the serial and cancel through
the existing model client. The bridge updates the acknowledged preset only
after validating the reply and current generation. Overrides change draw
constants and allocate no replacement scene, texture cache or export data.

FileCommitTransaction recovery discovery treats an absent optional Undo directory
as an empty record set. It preserves diagnostics for access/I/O failures, invalid
directory types, and malformed or genuine recovery artifacts. Viewer notification
still follows discovered records; absence alone must not manufacture a startup
recovery alert. Discovery remains read-only and cannot delete recovery evidence.
The existing 1024-entry budget counts recovery-artifact candidates, shared across
the entered directory and its direct Undo child, rather than ordinary photos.
Filtered journal/map enumeration retains the budget and diagnostics for a real
overflow; its search handles are closed with FindClose. Large photo folders alone
must neither manufacture a record nor hide recovery artifacts past a photo cutoff.

The persistent navigation metadata ribbon keeps its phase as ViewerApp-only
presentation state. It integrates monotonic elapsed time at the current travel
period instead of recomputing an epoch modulo a changing period. Cadence updates
first consume elapsed time at the old period; paint catch-up is capped at 250 ms.
Key release samples and freezes phase while the existing opacity/expansion fades;
a new motion epoch resets it. Discrete passes still progress once from 0 to 1.
Expiry and animation-off retirement clear the presentation phase/HUD width state
and request one complete retained-surface repaint. The last fixed HUD rectangle
cannot define cleanup coverage when the band has moved or changed width.
Window deactivation retires this ribbon presentation immediately because key-up
may go to another HWND; clearing the held key alone must not leave a persistent
ribbon with an unset release timestamp and unbounded opacity. Normal key-up
continues to use the existing release fade. Presentation retirement does not
clear the outstanding exact-target request or its awaiting-new-frame state.
An outstanding frame also cannot postpone visual expiry and its final repaint;
request completion and ribbon visibility have independent retirement conditions.
An active ribbon remains tick-eligible until explicit expiry retirement requests
the complete cleanup paint. A separate opacity sample cannot stop the ticker
between its finalizer and refresh and strand the last faint retained frame.
This state cannot change image generation, target identity or commit eligibility.
RAW embedded-preview timing uses the existing PerformanceMetrics for structured
lookup, head/tail/full scan, JPEG candidate parsing and copying. Those counters
observe execution only and do not decide cancellation, cache or quality policy.
Structured TIFF traversal and JPEG marker/entropy traversal share the caller's
cancellation predicate; entropy searches cover at most 64 KiB per cooperative
check and preview copying checks between 1 MiB chunks. Cancellation clears
partial bytes and output metadata. These are execution checkpoints, not hard
wall-clock bounds on demand paging, and do not lower final preview quality.
Verbose FAST_FEEDBACK_WORK observes generation/session, queue/execution time and
supersede-to-retirement time without affecting eligibility. Controlled production
case 27 exercises real Sony preview bytes/orientation, structured-candidate
cancellation, retry, and oriented WIC EXIF cropping. Its project-local adversarial
fixture complements the real source sample; the test does not assert monitor
visibility or reference colour acceptance.

Background thumbnail trimming reads current/retained-presentation protection
through `ImageCacheRuntime::ThumbnailSyncLease::IsPresentationProtected` while
holding the existing cache synchronization domain. UI setters publish those keys through the same mutex;
trim never reads ViewerApp's mutable displayed-source string or reacquires the
nonrecursive cache mutex. Navigation, clearing and shutdown keep their existing
UI and cache ownership and generation rules.

Structured PSD/AI phase diagnostics extend the existing `PerformanceMetrics`
and `ScopedPerformanceStage`. Their optional event sink is installed by the
application entry and uses the existing verbose diagnostic log; standalone
subsystem tests need no application logger. Events carry the caller's existing
session/request/page/layer/revision fields where available, QPC, PID and thread
id. These values observe execution, never participate in eligibility or retirement.
An `end` event measures return from a phase, including error/cancel paths; it
does not establish successful commit or physical screen visibility. AI base,
detail, overlay and BitBlt timings describe the existing GDI path separately.
Test entry cases 18/19 use the real Viewer PSD/AI entry points with project-local
sample copies; case 20 closes only the controlled process's structured workspace.
Case 21 uses the PSD owner's existing selection, text-input, confirm, cancel and
Undo/Redo handlers on a project-local sample copy and checks restoration of the
original text. It neither saves the source nor asserts screen-visible frames.
Missing real assets remain unexecuted acceptance items.

RAW/JPEG group browsing defaults on independently of the retained companion
preference. The complete physical scan remains in the existing folder owner;
group mode requests that scan without hiding the RAW member. Only one RAW and
one JPEG with the same directory/stem under the captured PathCasePolicy form a
group; ambiguous or unknown-policy items remain independent. The projection
stores indices only and never retains decoded pixels. Group order follows first
occurrence in the committed sequence; the representative follows the live
session preference (initially JPG). Explorer grouping needs both
members in its verified bounded window; an unknown window position is not a
global ordering claim. Prev/Next, replay and boundaries select physical targets
through the normal save/currentness/load path. Member switching cannot use the
companion alias/viewport-JPEG shortcut to masquerade as a RAW source. Mode changes
rescan through the existing authority and reconcile the preferred member without
discarding dirty edits.
Changing this setting in Sequence records only a derived folder-projection
refresh request; after returning to Normal, the existing folder owner rebuilds
that projection using the current setting (including the legacy companion
projection when the flag is OFF). It does not replace or change the
SequenceSession frame catalog/content.
In this grouped view, current-member operations require both
`HasFullScanIdentityAuthority()` and a matching `FullScan` fingerprint;
`Unverified` decode/prefetch and `ExplorerOrder` fingerprints cannot authorize
deletion. The existing old-mode paired confirmation and source-version review
remain. For large folders (>512 entries), a complete non-truncated
`ScanImageFolderNavigationList` result builds the browse-only RAW/JPEG group
projection immediately (excluding any injected missing current path) so
navigation does not block behind full `QueryFileIdentity` scanning, while
`CompleteFolderProjectionPolicy()` and deletion/write identity gates continue to
wait for the authoritative full scan. Grouped navigation continues to defer
pending steps until the group projection is ready (even when an Explorer order
window arrives first or times out), distinguishes `MergeConflict` from
`Truncated`, and replays or clears queued steps when the full scan terminates or
fails. `NextThumbnailScanGeneration` preserves the prior ordinary enumeration
state and projection policy. `ResolvePreferredRawJpegPath` narrows its
initial lookup to same-stem directory entries via `FindFirstFileExW` while
preserving exact `PathCasePolicy` stem matching and multi-RAW/multi-JPEG
ambiguity rules.

Opt-in `QIEWER_PROFILE_UI_RESOURCES` plus verbose UI timings observe brush acquisition, metadata HUD, Toast and the
shared Lucide draw call. These diagnostic scopes are absent when verbose logging
is disabled. They identify candidates for measurement and do not themselves
establish user-visible frame improvement or change resource ownership.

Thumbnail owner operations centralize the existing shared cache synchronization.
Lookup returns a shared payload/identity/provenance snapshot; identity mismatch
remains a miss. Production call sites acquire folder keys/identities before lookup.
Invalidation, replacement, trim and clear retain removed pixel references until
after unlocking. Identity snapshots are processed outside the cache lock; UI
bitmap/COM disposal also stays outside it. Asset-wide invalidation and guarded
fingerprint publication retain cache -> folder lock order. Thumbnail trim still
reads `ThumbnailSyncLease::IsPresentationProtected` under that same mutex, and
the independent thumbnail CPU/bitmap accounting and pressure callback remain
unchanged. The noncopyable, nonmovable lease holds that domain until scope exit
and exposes only presentation protection and prefetch epoch/stop currentness;
there is no public mutex handle, manual unlock or generic locked callback API.
UI protection setters still use the same private mutex, so protection publication
and thumbnail reclaim linearize together. Public `CacheMutex()` is removed from
production and controlled-test callers; C2 does not migrate thumbnail residency.

The ViewerApp heavy-operation consumers use `AcquireCancellableLock` over
condition-variable-backed `fasticc::CancellableMutex` instances decoupled into
an interactive lane (`RecipePreview`, `CompareDetail`, `OcrRegional`) and a
disk-write/encode lane (`RecipeSave`, `Compression`, `WebpPrepare`), so
background compression or saves cannot stall interactive preview or OCR. It
checks cancellation before attempts, during contention (waking promptly on
unlock or `NotifyCancel()`, with a bounded 50 ms fallback wait for non-notifying
predicates), and immediately after grant; a cancelled grant releases its RAII
lease. Callers retain running cancellation, final currentness, submitted
file-transaction responsibility, mailbox/terminal cleanup and shutdown join. Compression does not
initialize COM/WIC after failed admission. WebP external-editor preparation still
decodes before admission; OCR uses its existing regional lane for full-source
replay of either a region or a captured DocumentSession, including whole-image
recognition after an unsaved edit. Unedited whole-image input keeps its fast
path. Failed or cancelled Session replay never authorizes unedited pixels. The
controlled UI-message wait is separate and is not routed through this primitive.
Controlled production measurements may attach a request-scoped admission
observation (lane, thread id, wait duration, CPU time and cycle endpoints). The
ViewerApp adapter delegates directly to the same primitive when no observation
is installed. These records cannot cancel, grant, schedule, publish or retire
work; each original Runtime/Session remains the sole decision owner. OS context
switch samples, when available, are scheduling observations rather than exact
mutex wakeup counts.

## 1. ResourceBudgetCoordinator is a coordinator, not a cache

`ResourceBudgetCoordinator` may:

- register/unregister a resource owner;
- store/update a soft quota;
- sample/report observed bytes;
- identify owners over soft quota;
- invoke that owner's reclaim callback.

It must not:

- own PDF pages, Sequence frames, RAW workspaces, PSD layers, AI retained objects or 3D textures;
- choose an owner's eviction order;
- directly erase another owner's resource;
- become a Global CacheManager.

Reclaim callbacks are copied under the coordinator lock and invoked after unlocking so the owner may safely report/query/unregister. The owner remains responsible for the actual reclamation.

The current 3D integration can bind a composition-owned coordinator to `ModelWorkerPreviewBridge`; this does not imply that all Qiewer caches have been merged into one global cache.

## 2. Request identity

Use the narrowest identity already owned by the capability:

- generation/ticket for in-process runtime work;
- `ipc::RequestId` for process messages;
- path/page/object identity where the capability requires it;
- `GenerationTag` as transported currentness metadata.

A RequestId is not a generation. A GenerationTag is not a RequestId.

An in-process `UiAsyncGate` ticket must carry the exact cancellation state
issued by that gate's current Begin, not just a matching generation and source.
Independent lanes or gates may have identical generation/source values without
sharing commit authority. Delivery remains nonblocking with respect to Begin;
the receiver must revalidate the ticket before applying visible state.

The 3D client validates both values against the exact outstanding call under
its existing I/O mutex. A complete backend error retires the call, while a
malformed or incomplete response retires the channel and its worker resources.
The Host retains its path/generation and last complete presentation; transport
recovery cannot give an older result or lease commit authority.

## 2.1 Exact-ticket retirement for ordinary foreground work

Accepted navigation retires old Native/detail tickets and stable pending commits
before title/layout or target handoff can re-enter presentation. Queued folder-order
navigation intent also cancels that old upgrade through ImageLoadRuntime and
ViewerPipelineRuntime; no new generation owner is introduced. Stable replacement
cannot commit while navigation awaits a target, a browse key is held, a fast burst
is active or a folder-order navigation step remains pending. The retained old
bitmap keeps its Fit/zoom/pan until the target bitmap is uploadable; view reset is
finalized only at its atomic swap, including cooperative and progressive delivery.
Normal toolbar rotation and editor affordances project the existing
CanPresentEditControls policy while a complete old frame is retained. Their
handlers still require CanMutateImage/CanEnterEdit and matching current-source
pixels. This avoids native child enable/repaint churn on every navigation
preparation/commit without granting mutation authority to stale pixels. Settled
toolbar visibility refreshes do not repeat the same immediate native-child layout.
During held navigation, the existing coalesced UI feedback tick services an
already-invalid parent frame with UpdateWindow after advancing feedback. This
prevents low-priority WM_PAINT starvation under continuous key repeats. The
tick forces a paint only while the current input lacks its visual ACK or a
ready target lacks its target ACK. Once EndDraw consumes that ACK, ambient
ribbon ticks leave native input room to run. A queued key cannot indefinitely
defer the current target paint, and ticks without a new input/ready target do
not repeatedly force vsynced paints ahead of native input.
Target readiness uses the same actual raster/source identity predicate as the
EndDraw ACK; a permitted recent FastView sample for another logical target
cannot make ambient ticks repeatedly force that sample's paint.
With UI animation disabled, a held target awaiting its visual ACK still wakes
the same ticker for presentation, without enabling the ribbon.
existing tick interval/coalescing remains the pacing authority; navigation
handlers do not paint each input, and decoding/currentness checks are unchanged.
RAW bounded foreground requests use the actual Fit viewport decode edge. A fixed
2560 edge must not strand a 4K ARW below ViewportReady and thus prevent the shared
idle Native admission from ever reaching the existing isolated full decoder.


An identified bounded raster first frame may complete the foreground ticket
before Fit quality exists. `DecodedImage::firstFrameOnly` records that quality
boundary, independently of the intermediate JPEG progressive callback.
ViewerApp presents it through the ordinary identity-checked terminal path;
ImageCacheRuntime retains it in the existing bounded proxy slot and protects
larger resident Fit proxies against downgrade. It is not ViewportReady or Native.
The tap-settle callback retains this completed target instead of creating a new
generation or restarting foreground decode. After its first paint and idle input,
the existing upgrade timer/worker requests exact Fit dimensions; subsequent input
cancels that work through the existing generation, upgrade epoch and ticket.
An embedded PSD/PSB preview can finish first paint and the one-shot post-paint
housekeeping while a browse key is still held. Ordinary key release resumes
settled quality and neighbour warming only after the exact current source and
presentation serial have completed EndDraw and housekeeping, with no current
foreground decode, cooperative presentation or prefetch handoff. earlier key release leaves continuation to the existing post-paint message; rapid discrete taps retain their existing 95 ms settle timer. If that 95 ms settle timer expires with the held key already physically released (e.g. a lost second `WM_KEYUP` while the window remains active), the timer clears the held-key state and completes the discrete settle pass immediately instead of deferring back to itself. Focus-loss cleanup that consumes `WM_KEYUP` or cancels the active discrete-tap settle timer uses the same current-target gate to resume quality only, without background neighbour/GPU warming. If the 180 ms expanded-prefetch settle timer expires while current-target foreground decoding, cooperative presentation or stable full-resolution commit is still running, expanded prefetch and GPU hot-ring warming are deferred and resumed once that foreground work completes on the same settled target. No new generation, timer or worker owner is created.
Proxy edit/export operations retain their existing authoritative-source upgrade
requirements. Exact-path first-frame cache hits may show the retained proxy before
its Fit upgrade; source identity must still match the folder snapshot.

The existing folder hot ring may prepare a bounded TIFF/WebP first frame before
Fit work. `PrefetchRequest::firstFrameRequest` carries that quality intent under
the same ticket, epoch, path and in-flight map. It is browse-handoff eligible,
but cannot satisfy a Fit in-flight query. A Fit request can queue behind it;
the path cannot run two prefetch decodes concurrently. Only the existing nearest
N±1/N±2 candidates receive this intent, and a recent discrete navigation retains
the existing N±1 horizon. While input remains unsettled, an existing first frame
suppresses speculative Fit work; settled completion schedules ordinary Fit work
through the same queue. Exact-target handoff accepts the retained first frame and
then uses the existing post-paint upgrade continuation. Worker decoder quality
intent is separate from foreground/PSD-preview semantics.
An unstarted queued Fit yields its slot to an urgent first-frame request; queued
first-frame work cannot be displaced by repeated Fit scheduling. Its ready
continuation retries Fit. A smaller first-frame handoff cannot downgrade an
already presented, identity-matched target fallback; Fit continues on the
existing upgrade lane without resetting its view.
Small-first-frame intent also applies when the source itself fits the desktop
viewport; native Fit geometry is not a reason to skip that decoder path.
An already Fit-ready Native whose dimensions fit the actual viewport uses one
bounded upload, as a Fit proxy does. Oversized Native/detail keeps cooperative
staging; the controlled direct-Native upload test still exercises that path.

Same-source quality replacements of at least 32 MiB reuse that existing
ViewerApp cooperative slot. The retained result carries its original lane,
ticket, generation, content revision and upgrade epoch; no foreground busy
lease is acquired for this quality work. An ordinary stable detail upgrade
that exceeds the render-target texture limit uses the same slot regardless
of byte size. That slot stages guttered tiles with a 1024-pixel core and a
separate presentation marker. Each row copy or tile is bounded to 8 MiB.
A soft four-millisecond turn budget is checked between uploads, and input
is dispatched between turns. The marker and tiles are installed only after
the whole set is ready. Native CPU cache eligibility is unchanged and the
marker stays out of the single-bitmap GPU cache.
View changes retain reusable pixels and ordinarily restart the 400 ms stable-view
window; a fully uploaded bitmap still waits for that qualification. Wheel
input uses the shared 100 ms quiet deadline below even if damping has already
stopped. Other view changes retain the normal 400 ms window.
Quality replacement distinguishes three presentation tiers within `ViewerApp`:
(A) first effective display (`fastBrowseFeedback`, `progressiveDraft`,
`firstFrameOnly`, `psdEmbeddedResource`, or an unready bounded display proxy);
(B) normal viewport clarity replacing Stage A during settled static browsing;
and (C) Native/detail or high-resolution `RecipePreview` replacement. When
no user interaction (zoom, pan, resize, minimize, held-key/fast browse, or
tap-burst settle) is active and the current frame is Stage A, Stage B viewport
clarity proceeds into the safe atomic/cooperative presentation path immediately
without starting a redundant 400 ms settle wait (keeping 2 MiB cooperative
slicing for `>= 32 MiB` or tiled uploads), and skips duplicate equal-or-smaller
`psd-embedded` uploads once a clean first frame of equal or larger size is
already on screen. Stage C Native/detail and `RecipePreview` measure their
400 ms / 100 ms stable window from the last real user view/interaction change
rather than restarting from zero on every background decode arrival.
A bounded timer wakes retained quality work without a new input event.
Newly active interaction pauses quality GPU copies and the final
swap. After a stability wait the upload timer restores its short interval for
subsequent copies. First-frame presentation remains exempt. Every turn
and final publication rechecks currentness and the captured display context.
Cancellation, timer or upload failure, context invalidation, device loss and
shutdown release staged resources while preserving the previous complete frame.
Quality-upload failure does not retry a whole-image upload on the UI thread.
Optional browse-view diagnostics carry the existing interaction revision,
generation, path and physical image/target widths from wheel admission to a
successful full-viewport EndDraw. They observe the view owner and grant no
request or commit authority; EndDraw is not physical display scanout.

Optional codec adapters check cancellation between WebP input chunks or TIFF
strips and before publishing any complete pixels. A codec call within one chunk
or strip may remain noninterruptible. Adapter input/output/strip and libtiff
allocation ceilings are bounded, and normal failures decline to existing WIC/GDI
routes. These ceilings are safety bounds, not proof of a 150ms deadline or a
replacement for existing cache/resource pressure and shutdown responsibilities.

Controlled GUI timing diagnostics retain critical navigation lines in a bounded
per-thread queue when another thread briefly owns the existing log lock. They
flush on that thread's next successful append, preserving its event order without
blocking lock acquisition or changing crash-handler re-entry safety. Normal
diagnostics remain best-effort; missing/overflowed evidence is never a successful
measurement. A stale presentation's first repaint cannot consume a newer target's
navigation clock or target EndDraw acknowledgement.

For the ordinary image pipeline, image generation and request ticket are separate identities. Multiple foreground tickets may occur inside one image generation (for example proxy/decode followed by a later foreground presentation handoff). Therefore:

- success, cancellation and terminal paths retire foreground busy state only for the exact current ticket;
- matching only the image generation is never enough to clear a newer foreground request;
- `ViewerPipelineRuntime` remains the commit-eligibility authority; `ImageLoadRuntime` ticket bookkeeping only tracks load-lifecycle busy ownership and may not make a request current;
- cooperative foreground D2D upload uses exact-ticket busy retirement as well, while `ViewerApp` remains the presentation/bitmap authority.
- entering the edit workspace after the presented source identity is proven may cancel obsolete same-source browse/detail work. The edit request does not become current merely because such work was cancelled; `EditWorkspaceRuntime` still owns its own preparation/session lifecycle.

## 3. Generation vs GenerationTag

Compare navigation keeps the last committed pane visible on a failed
replacement. The session records the failed target for that role so the next
navigation step can move past it without moving the committed browse cursor.
Reversing back to the visible source clears that failed target. Successful
replacement and pane teardown clear it as well. Family followers remain serial
and failure advances the remaining followers. Superseding the in-flight follower
retires its family plan through the existing Compare load authority.

Generation is writable authority state. It belongs to the original Runtime/Session owner (`ImageLoadRuntime`, `PdfSessionRuntime`, `CompareSessionRuntime`, `AdvancedPreviewHost`, etc.).

`GenerationTag` is immutable data copied into a request/result/Surface/IPC header. Workers, transport, render nodes and adapters may carry or compare it. They may not increment it, reset it to create a new session, or use it to become the owner.

## 4. Required async lifecycle

EditWorkspaceRuntime may join its current preview producers while the owner is
still open. New admission is re-armed only after those producers retire. Closing
and destruction keep admission closed for both latest-preview and recipe work;
joining alone cannot reopen a closed owner or overlap old and new executors.

Every asynchronous path must map to this semantic lifecycle:

```text
Begin
  -> capture request identity + current generation/tag
  -> start/queue work
Cancel / supersede
  -> owner invalidates or cancels the request
Complete
  -> transport/worker returns data
CanCommit
  -> owner checks generation + capability-specific identity
Commit or discard
Shutdown
  -> owner stops accepting work, cancels/invalidates, joins/resets workers, releases resources
```

The names need not literally be `Begin/Cancel/CanCommit/Complete/Shutdown`, but the responsibilities must exist and have one owner.

### PSD QuickEdit unified preview operation

The existing exact preview worker can also prepare an immutable RGB layer
scene for supported text edits, integral layer translations and unrotated
ordinary raster scale. It shares
unedited pixel resources, independent pixel masks and Curves data by native
document instance. The current and previous completed sampling levels share a
128 MiB retained-source budget. A canceled candidate leaves both completed
levels available. The worker can deliver a scene while the exact preview runs.
The window admits both results using the same session, document, request,
revision and operation checks. A viewport result cannot complete the exact
request. Spatial refinements also carry the sampled region and step and a
viewport request number. New viewport requests cancel older refinements
without invalidating an in-flight exact raster. If the viewport changed while
the exact raster was rendering, the window admits the raster and requests the
current sampled scene. Canvas size and interpolation quality are resolved at
draw time from the scene's document coordinates.

Large viewports request a document-aligned region and sampling step on the
same job. Supported raw and PackBits RGB8 and RGB16 layer channels and RGB8
independent masks sample the requested rows without decoding the full layer.
Fit uses a bounded source density. At 1:1 and above, the worker reads native pixels around the
visible region and its filter margin. The canvas refuses a sampled scene
whose region or density is insufficient for the current view.

The PSD window's Direct2D context owns the derived textures and viewport effect
graphs. The compositor clips output to the visible physical canvas, divides
large viewports into tiles, and keeps unchanged tile graphs when a glyph's old
and new footprints permit it. When a tile needs rebuilding, it can reuse a
clipping-safe lower-layer prefix or an unchanged isolated group. Cached output
surfaces reserve at most 64 MiB at RGBA32F size. Uploaded bitmaps use a separate
192 MiB limit. Direct2D manages temporary execution surfaces. The worker warms
the original scene for eligible documents after initial preview readiness. Ordinary independent image
translation or scale can draw the same cached textures from the current gesture
bounds, including layers above the transformed image. Scaling uses an affine
placement and, for a fixed container, its clip. The union of the previous and
new footprints determines which visible tiles need rebuilding. Drag and GPU
scale coalesce pending input into the next paint. Releasing the pointer or
scale thumb applies the final position before the existing history commit.

Target recreation or detected device loss releases Direct2D resources and
retries the canvas on the UI thread. The session preserves the document and
history and pauses edits and writes during recovery until it presents a
current frame. The existing raster presentation covers stacks the shader
cannot render. Closing retires the worker's scene resources and the device
cache. Browse mode continues to use the original merged composite.

`PsdQuickEdit` remains the sole owner of the PSD document, edit history, preview generation and compositor cache. `PreviewOperation` is a value descriptor carried by the existing preview job; it is not a second document, Preview Manager or state owner. It classifies text edits, image replacement, image-content transform, image-container transform and mixed operations. Pure text translation uses the existing text operation kind and immutable snapshot, with a separate capability check from glyph raster changes. The existing thumbnail worker prepares bounded (maximum 1024-pixel edge) original background and glyph pixels only after proving the native original composite. The session admits the result by document/revision and selected target. Direct2D uses those two presentation bitmaps during the gesture and until the exact worker settles; GDI remains outline-only. A mismatch blocks translation before mutation, and exact save continues to fail closed. No new worker, document or history owner is introduced.

- The exact-preview worker receives an immutable document snapshot plus the operation descriptor. It does not read or mutate the live UI document.
- Image replacement, content transform, container transform and text edits enter the same latest-only exact-preview queue. Image edits are composed against the merged composite using the union of each layer's original and current bounds, so moving/resizing a layer restores its old footprint before drawing its new contribution.
- PSD batch drafts stay in the existing workspace session. The reusable inline Edit binds to a session-local layer key independently of selection; leaving a row finishes IME input into that key before rebinding. Filtering or scrolling out of view closes the editor without discarding its draft. OLE hover and file release share a live visible-row/capability hit test, with single-image input required; package drops retain the existing import path. The list drop target is revoked and its OLE initialization balanced on workspace destruction.
- Batch replacement decoding uses the existing latest-only preview worker, carrying every still-missing enabled image asset in the current draft snapshot. The worker returns decoded pixels and bounded row thumbnails without touching live drafts. The UI admits them only after session/document/revision/preview generation/draft sequence and layer-key/path checks, then queues exact trial composition. New input, cancel, document change and close retire obsolete work through the existing preview generation; no second worker, scheduler or cache authority is introduced. Compare/apply space is reserved before the first draft, and visible actions update on the draft transition without resizing or rebuilding the list. Batch jobs arm the existing delivery-recovery timer; a current batch failure ends trial busy state, records diagnostics, and keeps application disabled without degrading the untouched formal document. Completed empty original-thumbnail results occupy the existing generation/revision-bound thumbnail cache entry, preventing repaint-driven retries from starving the batch debounce timer.
- UI delivery validates session generation, document generation, request generation, document revision and operation kind. A stale or mismatched result is discarded; it cannot replace the current preview.
- Text draft scheduling retires the previous preview generation before queueing work. Pure text drafts queue immediately on the existing latest-only lane, and a supported text viewport can arrive before native image base preparation or exact fallback composition. Image and mixed drafts retain the settle interval. The exact worker derives overflow warning rectangles from its already-rendered text raster. The UI caches only the accepted warning bounds keyed by session/document/revision/generation. Paint and status refresh read that projection without copying a document or rasterizing text. History restoration preserves the accepted original composite and schedules edited text on the same worker.
- A layer change finishes any active gesture and paints the new outline before populating the inspector. Inspector labels share one layout on selection. The text inspector coalesces font coverage feedback outside of typing notifications. Save validates changed text against the active font before writing.
- A one-shot process-scope font catalog task enumerates DirectWrite faces in its own COM apartment, returns a private vector and captures no HWND or document. The workspace polls completion and publishes the immutable catalog/lookup indexes on the UI thread before admitting text-pixel mutations. Closing the workspace kills its polling timer; reopening reuses the pending or completed catalog; native execution shutdown waits for the task. Failure leaves text-pixel operations disabled with a reason, not a blocking selection dialog. Metadata-only rename remains available.
- The existing layer-thumbnail worker may prepare a bounded (maximum 1024-pixel edge) original-layer proxy for interactive D2D feedback. This proxy is presentation-only: it is excluded from Dirty comparison, Undo/Redo state and PSD serialization. Full-resolution source decoding and exact composition remain on the preview worker.
- Capability checks reject transform/replacement paths whose group membership, masks, effects, clipping, blend mode, adjustment structure or document color/depth cannot be represented safely by the merged-delta compositor. The same capability is rechecked by PSD save before writing any image replacement/content/container transform. Unsupported layers remain in the PSD and are exposed read-only with a reason; the preview must not silently approximate an unsupported edit.

- Gesture drafts keep the last admitted frame when the bounded GPU overlay is unsafe; committing/canceling or reverting to baseline retires obsolete preview generations. Mixed text/image edits settle on the existing exact worker. A detected approximation or composition failure is not an admitted exact preview and must not be exported or flattened for image editing.
- A current GPU scene can present a text draft while the native worker checks reconstructible damage against the saved merged composite. A provisional raster remains visible where available and leaves PSD save, raster export and flatten unavailable for that revision.
- The workspace reports when the canvas may still show an earlier version during exact rendering. PSD saves freeze an independent immutable document snapshot, render native-resolution output via `RenderViewportSceneFullResolution` (with legacy exact CPU fallback only when declined), enforce the S5-1 three-tier writeback capability matrix and refusal redlines (Tier 1 native writeback, Tier 2 preview/flattened-export-only for complex `fx`/16-bit RGB/negative layer count, Tier 3 visual write refused for CMYK/Lab/Indexed/locked/unmodeled `vmsk`/`vogk`/missing-font save), and validate the staged result before atomic publication through `PsdOutputStage` / `FileCommitTransaction`. Save Copy and raster export recheck workspace identity and write eligibility after destination dialogs.
- `BuildFastInteractionBackdrop` is retired; interactive drag/scale preview and real-Alpha hit-testing (`HitTestViewportScene`) run on the S3/S4 `ViewportCompositor` GPU path without extra texture reuploads during transforms.
- Queue publication requires the existing recovery timer to be armed. Scale frame timer failure applies the pending scale immediately. A canceled close request must retain preview and font recovery; only an accepted close invalidates them. A dirty degraded workspace may be explicitly discarded or retained, but cannot bypass the visual-write gate.

Recipe disk saves serialize cancellation and acquisition of commit ownership
inside `RecipeSaveRuntime`. Rendering and verified staging precede
`ReadyToCommit`; only `TryBeginCommit` may enter `Committing`. Cancellation
before that transition prevents publication. Cancellation or supersession
after it cannot compensate by deleting a published output: the transaction
settles as committed or failed, and completion retires the exact request once.
An already committed stale result still invalidates its disk caches and
transfers or retains its undo checkpoint, without executing a stale post action.
An attached in-place save adopts the committed identity returned by the file
transaction. Clipboard replacement keeps the old Session until decoded pixels
and their display resources are ready for adoption.
An attached completion may settle active Session and busy state only when the
exact commit ticket and the Session's stable source version match. A changed
published output retires that ticket and leaves its edits dirty. Detached failure
snapshots freeze `saveSettings`, `sessionRevision`, `sourceToken` and
`DocumentSessionSnapshot`. A retry receives a fresh execution generation. The
runtime retires the matching `failureId` after admission succeeds. Failures for
another foreground image show a non-modal notification. Detached history
restoration and pending-preview lookup both require a matching stable file identity.

Recipe, clipboard copy/paste, compression and external-editor preparation/probe
results use the existing `UiPayloadMailbox` for ownership until consumption.
Clipboard preparation captures its Session/source proof before reentrant UI
presentation, rechecks after presentation and validates that proof again at
delivery. Its worker only renders the immutable snapshot and never mutates the
Session; failed, stale, cancelled and closing requests retire their existing
clipboard request/lease without publishing pixels.
Split detection/export and editor detection use this same transport. Their
ViewerApp-owned operation ids are distinct from transport ids and must match
before retiring busy/overlay/launch intent; an old result with a matching
generation alone cannot retire a new operation. The next owner window message
drains retained results even when the original post failed. Shutdown invalidates
the owners and reclaims editor results; Split additionally drains after worker
join. Committed Split slices remain published files on failure,
stale completion or close. Export reserves output accounting before publication
and carries its source identity, load generation and content revision. The
post-dialog continuation rechecks the original operation context.
For retained completions, `ViewerApp` uses its single local `kOwnerCompletionTimerId` at
100 ms. Each tick only invokes the existing owner mailbox drains; it is
transport maintenance, not scheduling, currentness, or a second owner. The
timer stays active while any in-flight request, retained mailbox payload, or
unconsumed scalar terminal slot remains (including clipboard copy/paste,
compression, external-editor preparation/probe, delete/deleted-asset Undo
scalar terminals, Right Compare candidate,
temporary-group export, PDF export/Photoshop, AI Photoshop with RAII in-flight
retirement and exception boundary, running-image panel queries/actions/scalar
fallbacks, and Compare upgrade in-flight or delivery-failure tickets), and stops
when idle or on shutdown. Producer in-flight counts are observed before their
corresponding mailboxes and scalar terminal slots so a terminal publication
cannot be missed before stopping the timer. Settling a Compare upgrade delivery
failure also closes any pending Compare thumbnail wall on that pane and resumes
sequential Native warm-up for remaining panes. If arming fails, the owner does
not launch the corresponding worker. Owners that already claimed busy/overlay
state retire it through their existing launch-failure path; PDF pages, the five
N09 lanes, and Delete/Undo arm before claiming that state. The five N09 UI
entries (and outer normal paste) drain any undelivered mailbox payload or
matching scalar terminal first, then re-read fresh workspace/source/generation/
dirty/OperationGate state before continuing the current command or safely
refusing when the drained result changed the source or mode; `StartCompression`
captures and resets its one-shot `forceQuickCompressionJpeg_` intent before
draining. Delete and deleted-asset Undo workers wrap execution in exception
boundaries and publish scalar terminal failure generations plus owner-side
fallback recovery slots when worker execution throws or mailbox admission
returns `id == 0u`: pre-commit delete failures settle cleanly as unmodified,
while post-attempt/uncertain delete failures and pre-restore/partial-restore
Undo failures retain `NativeRecycle` and `Checkpoint` recovery records without
losing `NativeRecycle` Undo stack entries or leaving busy/lease/OperationGate
state wedged.
Transport ids do not grant currentness. A failed post retains its payload for
the next owner action; shutdown transfers pending payloads to owner cleanup
after stopping workers. Cleanup retires only the matching request generation,
releases its temporary file/lease and removes its queued or post-action state.
It must not clear a newer request's busy state. Recipe's undelivered queue is a
fallback when mailbox admission is unavailable, and shares the same exact
request accounting.

Overlay presentation may synchronously dispatch window messages. Save/close
lease cleanup clears the owner's stored token and retires action authority
before refreshing presentation. A newly created lease remains local until the
refresh returns and the owner confirms the request/drain is still active;
reentrant completion must not resurrect a retired lease or replace a newer one.

Disk-backed Undo now creates an independent physical copy under a source
read lease that denies concurrent writable/delete handles; it never uses a
hard link as a recovery checkpoint. On restoration from any volume, the
checkpoint is copied to a new sibling staging path, checked, and published
through the file-commit authority. Failure retains the original pathname
and the checkpoint; a missing committed source identity blocks restoration
into an existing destination.

Deleted-file Ctrl+Z uses independent, handle-copied checkpoints and publishes
each recovered member by a no-overwrite rename of its staged file object. It
never hardlinks a recovered file to its checkpoint or path-deletes already
restored members during a later failure. Partially restored members retain
their committed File IDs for in-process retry; if a result is stale or
undeliverable, remaining checkpoints are retained and paths logged. Conversion
Undo removes its generated output only through a DELETE handle matching the
captured committed identity. These guards do not constitute a crash-recoverable
journal: after process failure, recovery may still require manual identification.

Deleted-file Undo recovery records now retain an explicit unresolved state.
History eviction and stale UI cleanup log but do not delete unknown/partially
restored recovery copies; only a fully verified restoration can consume them.

PDF fallback initialization now runs outside its state mutex, while a
per-session condition-variable gate serializes successful initialization.
Same-thread recursive fallback initialization fails closed instead of
deadlocking. In-process PDF fallback is admitted only when the worker is
explicitly disabled (`QIEWER_PDF_WORKER=0`) or unavailable before launch
(`WorkerUnavailable`); post-launch worker crashes, timeouts, broken pipes, or
protocol corruption (`TransportFailed`) fail closed without falling back into
`Qiewer.exe`, and `ViewerApp` shutdown explicitly calls
`PdfWorkerClient::Shared().Shutdown()` after PDF caller threads join and before
COM/D3D teardown. Native concurrent and reentrant PDF tests remain required
before T09 is considered fully verified.

Startup worker/CLI dispatches in `wWinMain` execute before
`CaptureExplorerStartupSource()`, so short-lived workers do not take a
full-system `TH32CS_SNAPPROCESS` snapshot. `SynchronizeThumbnailProgramOverlaysWithWindowsDefaults`
runs off-thread on `ViewerApp`'s existing `auxiliaryThreads_` after first paint
(`kMessageDeferredStartup`) with cancellation checked against `shuttingDown_`
and joined during `~ViewerApp()`. UI motion clocks (`UiMotionRuntime`,
`AdvanceUiFeedbackFrame`, `AdvanceSmoothZoom`, and `EntryAnimatedRect`) sample
`QueryPerformanceCounter`-backed monotonic timestamps to avoid 15.6 ms
`GetTickCount64()` quantization on high-refresh-rate displays without changing
animation ownership, cancellation, or animation-disabled semantics.

Native recycle uses the approved original path under the user's 2026-10-25
standard Windows behavior choice. Manual deletion reviews changed or unknown
source versions before editing/OCR/save/checkpoint side effects; consent updates
only that local request. FileCommitTransaction checks the approved version before
Shell admission and in PreDeleteItem. These are not an atomic pathname binding.
Successful PostDeleteItem with a returned recycle item establishes the effect;
late cancellation or operation errors retain that effect and recovery obligations.
Controlled tests refuse real Shell execution, and simulations do not establish
real Recycle Bin Restore naming/location. The user-authorized Split removal uses
checkpoint-backed DeleteOwnedFile as described in the current file-commit rules
below. The shutdown watchdog does not forcibly terminate the host after its
diagnostic deadline: I/O that remains blocked may delay program exit. Before
arming the watchdog and before `~ViewerApp()` begins joining/clearing worker
`std::thread` containers (after `shuttingDown_` closes new worker admission),
the UI thread duplicates independent Win32 thread handles
(`THREAD_TERMINATE | SYNCHRONIZE`) into a shutdown-cancel handle snapshot;
the watchdog's 45s safety-budget branch retries `CancelSynchronousIo` solely
through that duplicated handle snapshot under a short lock that never spans
`join()`, and `~ViewerApp()` closes the duplicated handles after joining the
watchdog thread. Existing
commit admission and versioned journals do not establish real-system acceptance.

PSD Save Copy publishes only a new name and rejects existing targets (including
source aliases). PSD Ctrl+S now rejects adopting a post-publication pathname
whose File ID does not match the staged PSD. The current PSD in-place
ReplaceFileW/fallback publication still lacks an expected-File-ID CAS and needs
a separate recoverable publication protocol and production race tests.

Publication captures committed file identity from the owned staging file's
open handle, rather than adopting a later file at the destination path.
Recipe undo boundaries retain that identity. If another writer replaced the
committed output before completion, the checkpoint stays on disk for recovery
and the stale continuation retires. WebP output cleanup uses a DELETE handle
that denies shared deletion, compares its identity and marks that same file
object for deletion; a failed publication never owns the candidate filename.
Save-triggered deletion retains captured source/member versions and uses the same
native execution boundary without rescanning companions. Production Split removal uses the
explicit pre-export choice, the existing delete worker/checkpoint and
FileCommitTransaction::DeleteOwnedFile. Its DELETE handle denies shared
writes/deletes and validates the expected object/version; it does not submit an
original or staging pathname to Shell. RecycleSplitSource/RecycleSource callback
simulations remain isolated test evidence only. Unknown source identity,
cancellation and incomplete export never authorize source removal or a jump.
Successful acknowledged Split session Undo expires at normal close only under
the protected all-slices cleanup condition below, independently of native Restore.

Local OCR registers its owning worker record before launching a thread. Any
registration/launch failure cancels and joins a launched worker, retires the
request, and releases its temporary input. Completion exceptions also leave a
terminal, reapable worker; an old completion cannot clear a newer OCR request.
The Windows recognizer's per-call apartment scope outlives all local WinRT
wrappers on success, cancellation and exceptions. Cancellation requests native
Cancel without adding a synchronous wait for recognition to reach its terminal
state; the controller retains its existing worker/join ownership.
Whole-document PDF OCR snapshots the configured engine and executes each page
through OcrController. The existing OCR ticket, request/image generations and
shutdown probe own cancellation; the page controller cancels and joins its
executor before leaving the document task. A shared completion owns the page
promise and temporary-input cleanup even after cancellation. Per-page cache
entries remain per-page; the composed document result is presentation only.
The preparation worker and both recognition paths retain their results in the
Viewer's OCR mailboxes. The UI timer drains them through the same ticket,
image generation and edit snapshot checks as a posted wake. Allocation failure
retires only the current OCR generation. Stale or abandoned preparation
deletes its owned staged image, including when closing the mailbox after join.

Normal thumbnail completion and prefetch admission project validated cached
source dimensions into FolderBrowseRuntime metadata, invalidate derived
filter/sort candidates when they change, and admit the next visible candidates.
Similarity samples proxy pixels but uses the same source metadata. Unknown
Shell-only proxy dimensions stay provisional; payload width/height cannot
establish source dimensions. Cache identity/epoch and original request ownership
remain unchanged, with no extra decoder or metadata scheduler.

Visible Normal and Compare thumbnail requests take precedence over a queued
speculative rendition of the same path. One existing thumbnail-capable worker
can continue filling visible cells while foreground or detail work blocks
speculative decoding. A committed Normal raster handoff can uncover the image
through the thumbnail close transition while its scheduling fence is still
held. The first actual raster paint still retires that fence. An expired
thumbnail transition keeps its feedback tick until its endpoint is repainted.

Temporary-group persistence distinguishes loaded (including valid empty),
missing, busy, read-error, corrupt and unsupported stores. Only loaded or
missing results permit mutation. Failed reads preserve the UI's last valid
projection and may not authorize an empty overwrite. Editor detection's normal
and deferred completions share one intent retirement path: launch once only
when path, load generation, content revision and source identity still match.

## 5. Commit rules

- stale work is discarded; it cannot overwrite newer state;
- IPC `CanCommit()` only checks a nonzero equal GenerationTag; the host capability may additionally require current path/page/request/serial;
- worker success does not imply UI commit eligibility;
- first-frame navigation and later quality replacement are different contracts. The first target frame never waits for the stable-presentation gate. On a discrete cache miss, ViewerApp may query the existing fast-feedback worker for cache/Explorer/embedded-thumbnail pixels only, without entering held-key FastView or starting a duplicate bounded DecodePath. If no target pixels are cheaply available, the last complete presentation stays visible but non-editable while the logical target/generation has already advanced. DeferredPreview2D applies the same stale-while-revalidate rule to the PreviewCore child surface instead of clearing to blank; its successful Browse2D commit is also the explicit navigation first-frame retirement point. The reverse PreviewCore -> raster handoff keeps the old child physically visible (and its parent-overlay occlusion intact) until the target raster's full D2D EndDraw succeeds, then retires that stale child. This, clearing the await/miss watch and recording target-display latency just like the ordinary D2D commit. Normal HDR/EXR Browse2D also downscales the decoded half-float payload to a canvas-sized retained proxy before GPU preparation, preserving source dimensions for viewport-coverage checks; oversize Native/Advanced HDR data is not admitted as the browse-cache representation. Once the current ordinary 2D target already has a committed FastView/proxy/draft frame, every later same-target quality replacement uses one stable-presentation gate regardless of whether the pixels came from the Foreground lane, Upgrade lane, RAW full decode or high-resolution edit-recipe replay. A later replacement waits for the view to remain stable for the presentation settle window, then revalidates its original lane authority plus generation/path and any lane-specific epoch/revision before atomic presentation. Fit/100%, wheel zoom, pan and ordinary resize only restart that presentation window; they do not cancel/demote reusable native pixels or force a RAW re-decode. Retention does not mint a generation, ticket, cache or second pipeline authority;
- presentation resources are created/applied only after the owning Host/Runtime accepts the result;
- when an accepted ordinary 2D image exceeds the active D2D render target maximum bitmap dimension, `ViewerApp` may materialize the same CPU image as bounded D2D presentation tiles. This is a presentation-only resource split: no new decode request, generation, cache owner or quality authority is created. Tile GPU resources are released with the render target/current pane and rebuilt from the owner-retained `DecodedImage` after device loss. Normal and Compare drawing map logical full-image coordinates onto the tile set with the same pan/zoom/rotation/flip transform used by a single bitmap; linear-filtered tiles retain source-pixel gutters to avoid seams.
- cancelled or old requests cannot re-enter through a later callback.

Chroma completion carries the existing request generation, source pointer and
path into `HandleChromaReady`; only the current `DocumentSession` may capture a
commit as semantic mask operations. The Chroma worker keeps one completed
result under its existing preview mutex. Its wake and the UI timer share the
same drain. A new sample or shutdown releases the previous slot. A stale, failed or source-mismatched result
is discarded and cannot create a legacy recipe writer. The result alpha is
presentation data; the Session retains operation parameters for source-quality
replay and keeps any auxiliary manual alpha separate. Late recipe quality
callbacks validate generation, load generation, recipe revision and source
path before presentation, then derive `dirty_` from the current Session so a
clean or dirty state is unchanged by an accepted quality replacement.

Compare pane loads retain their payload until the existing role load ticket
accepts it. A failed mailbox admission records that ticket for owner-timer
retirement. Right-gesture pre-pairing uses its own existing generation and
retires only that request on failure. When Native upload fails, Compare clears
the role's ready Native and actual-size wait, keeps the committed proxy and
allows the thumbnail transition to finish.

Large static Compare Native replacements stage one role's GPU resources at a
time in ViewerApp. The existing Compare upgrade ticket admits each turn and the
complete swap. Cache reuse uses the same role upgrade authority as decoded
results. Upload turns share the ordinary row-copy and guttered tile preparation
and yield during Compare gestures. The committed proxy and the current pane
transform remain authoritative during staging. Replacing or promoting a role,
changing display context, losing the target or closing Compare retires staged
resources. A hidden role retains its decoded Native for later reuse.
The first file-backed RGB JPEG decode in a stacked Compare layout uses both
axes of its visible pane with the existing oversampling allowance. The curtain,
other layouts and unverified source types use the existing requests. A session
cache hit can reuse the rendition already available for the same file identity.
The existing Native scheduler retains its quality intent, memory admission
and sequential decode and presentation.

Compression compare stages large preview pairs with the shared D2D row and
tile operations. The compression request retains its generation and owns the
staged file while ViewerApp prepares both bitmaps. The pair becomes visible
together after checking the source and staged file identities. Cancellation,
display context changes and upload failure use the compression cleanup path.

AutoCompare arms completion recovery before asking another window to close.
The receiver acknowledges COMMIT only after queuing its close, and immediately
releases its lease on a failed close post. The sender preallocates committed
entry storage and retains the result until the UI checks the transfer
generation, including when the notification fails.

## 5.1 Viewer presentation leases

`ViewerApp` is the sole writer of the loading/status presentation. Each task
begins an `OverlayLease` with its existing request identity and a local sequence;
the sequence identifies presentation lifetime, never business generation.
The local priority policy selects close-drain, explicit user action, foreground
load, then background quality. Ending one lease cannot clear another lane.
Same-kind replacement invalidates the older exact lease. A stale recipe result
still releases its own lease before discard; cancellation without a posted result
and removal of a pending stable recipe commit also retire their presentation.
Foreground decode retirement first proves the existing exact pipeline ticket,
then completes the matching ForegroundLoad, SequenceBuffering or DirectNativeTest
request. Navigation invalidation retires these load presentations, while submitted
save/export transactions retain their independent lifetime. Shutdown closes lease
admission and clears entries before late results can update presentation.


## 6. PriorityClass

`PriorityClass` is capability scheduling metadata:

`VisibleViewport > ForegroundFull > ImmediateNeighbor > ShortRetention > Thumbnail > Background`.

It expresses relative urgency to an existing owner. It must not be used to introduce a repository-wide decode scheduler.

## 6.1 Ordinary browse quality-cache invariants

`ImageCacheRuntime` is the only ordinary browse cache authority. Its quality residency is intentionally layered rather than overwrite-based:

- CPU keeps the bounded interactive Proxy independently from a same-identity Native result. Fast navigation may present Proxy first; when the target settles, Native lookup is checked before arming another full decode. A Native hit is presentation work, not decode work, and uses the existing stable-presentation gate.
- When the final browse target already has a current bounded FastView decode, the settle timer gives that request a short remaining budget before falling back to foreground. It must not cancel and restart the same expensive decoder just because key release occurred. During this handoff, the window title remains paired with the displayed image and advances when the matching target frame commits.
- GPU keeps Proxy and Native-recent entries in separate quality slots and separate byte accounting. Native-recent uses a soft budget; normal browsing reserves a Proxy floor. If the protected current Native is itself larger than its soft share, total GPU residency may temporarily exceed the nominal cache target rather than evicting the Proxy base below that floor.
- GPU frame entries bind strictly to the live DecodedImage payload instance (`payloadBinding.lock()`) and rendition variant parameters (display proxy, dimensions, maximum decoded edge, preview source, ICC flags); expired or empty weak bindings fail closed without any raw-address fallback. Reusing cached D2D bitmaps requires matching live payload identity and variant metadata; dimension equality alone is insufficient. Detail replacement (such as PSD/PSB composite load completion) updates both CPU image cache and active GPU presentation cache to guarantee consistent write-back on fast return navigation.
- RAW preview reuse authority: RAW preview frames are only eligible for main-view caching and return reuse when stamped with validated authority (`RawPreviewAuthority::ValidatedEmbedded` for in-process container-extracted previews with container EXIF orientation and monitor color transform, or `RawPreviewAuthority::ValidatedLibRaw` for verified LibRaw color drafts). Shell thumbnail fallbacks (`LegacyShell`) or unvalidated previews (`Unknown`) are never authoritative for main viewing; any unvalidated or corrupt entry fails closed to fresh decode (`RAW_PREVIEW_REJECT`). Authority binds to the exact retained preview payload independently of the Native slot. Validated previews require matching `FileIdentityRecord`, complete source pixels plus either a complete transformed display buffer or an explicit identity-sRGB display descriptor, and sufficient initial preview quality. Failed monitor preparation and WIC fallback without proven container orientation remain Unknown. Accepted preview upgrades publish to both CPU and GPU caches (`RAW_PREVIEW_UPGRADE`); actual sensor development is observed separately (`RAW_FULL_UPGRADE`).
- Decode-peak admission is separate from residency. Source color-model provenance may raise the safety estimate (for example CMYK/YCCK), but it does not create a Direct-Native routing rule.
- The normal viewer can warm the current CMYK proof after the ordinary first
  paint and browse settle. Background preparation uses the existing decode
  memory admission and yields to navigation, and defers known pathological
  progressive CMYK JPEGs to an explicit click. ViewerApp retains one proof
  bounded by the render target and 4096 pixels per edge outside the browse
  caches. The button toggles its visibility and can join an in-flight request.
  A completion wake and the existing owner timer retire the exact pending
  request after generation, source identity, content revision and monitor
  checks. Source reads also verify the file version before and after decode.
  Stale context and shutdown cancel work.
- Zoom-detail in-flight state starts only after its existing upgrade lane accepts
  the request. Memory or worker-start admission failure leaves that demand
  retryable under the same image generation, without weakening the peak budget.
- An accepted Native request remains reusable while queued, decoding or awaiting
  its UI receipt. Reuse requires the same load generation, content revision,
  source path, monitor profile, decode flags and viewport/edge intent, plus the
  current upgrade epoch and pipeline ticket. Explicit demand can promote an idle
  request without restarting its source read, and checks completed Native CPU
  residency before dispatching another decode. Worker discard/failure to deliver
  and UI receipt retire only that exact snapshot; cancellation and shutdown clear
  it. The decoder's existing before/after source-identity checks remain required.
  Foreground Fit is not unconditionally cancelled or serialized behind Native.
  A same-version, same-display-context late foreground proxy cannot downgrade an
  already-presented complete Native raster, including at the atomic upload swap.
- HEIC/HEIF/AVIF and other existing bounded/specialized foreground routes remain on that route until format-specific Direct-Native A/B evidence validates a change. MP alone is not routing authority.
- These policies do not mint generation/tickets and do not create a Global CacheManager or Global Decode Scheduler.

## 6.2 Retained backbuffer presentation epochs

The normal HWND D2D target may retain prior contents for efficient local UI invalidation. A visible image identity change is different: the first paint of the new presentation epoch must cover the complete client presentation area before the epoch is considered fully presented. Partial `WM_PAINT` rectangles are allowed again only after that full first paint succeeds.

Navigation/first-draw telemetry must not mark a new image as displayed until the expected presentation epoch has completed that full paint. This prevents a retained old region plus a newly painted region from being treated as a valid committed frame.

When the thumbnail browser close animation finalizes from the UI ticker, the same state handoff must refresh native toolbar enablement. Invalidating the image viewport is optional for a caller that already schedules a paint; restoring the controls is not.
Successful atomic detail/native replacement also invokes that same readiness
handoff, so a selected RAW can finish closing while the animation ticker is
suspended for an inactive window. It does not bypass pending-target/upgrade checks.
For a same-source close, a drawable DocumentSession preview can supply the
selected canvas when the displayed and Session paths match the selection and
their file identities agree. The preview supplies the transition geometry and
pixels while the existing readiness checks still apply.
Ordinary browse history can also restore an in-memory edit after disk Undo,
and the editor can return a retained preview after its Session ends. These
can supply the same-source canvas when its displayed file identity is valid,
its displayed path matches the selection, and foreground navigation is idle.
A committed progressive draft can also supply its own selected canvas after
foreground and detail work settle. Its browse-only status remains unchanged.
A terminal selected-target upload failure retires the close without assigning
the retained canvas to the failed source. Deferred PreviewCore 2D uses its
own request's terminal state for the handoff, independent of the raster bitmap.

The grid-to-canvas closing transition may retain a selected thumbnail only when
its existing thumbnail provenance says the pixels are clean. Explorer-cache
pixels marked alreadyBadged stay valid for the grid, but neither the frozen
transition bitmap nor its live cache fallback may magnify them into the main
canvas. Without a clean selected proxy, the transition retains the previous
complete canvas (or the existing waiting background) until the normal target
decoder commits. A tiled canvas uses its existing tile resources and dimensions
in the transition. This does not strip/reconstruct image pixels, alter Provider
badge output, or confer RAW preview authority on a Shell thumbnail.

## 6.3 Diagnostic-only lifecycle/resource telemetry

Independent thumbnail hosts can set `QIEWER_THUMBNAIL_DIAGNOSTIC_DIR` to keep
provider diagnostics with their owned local artifacts. Without that process
override the installed provider retains its existing user log destination.
This changes diagnostic I/O only; pixel output, badge policy and registration
ownership are unchanged.

Raster scrub release records its own parameter-settled input timestamp and final
Session version after checkpointing. Timing analysis pairs that event with the
same document/context/state and a later queued request, separately from move
inputs, so canonical settled frames are not attributed to a different edit.

Structured PSD/AI phase events install their optional sink only when verbose
diagnostics are enabled. Numeric-context helpers skip formatting without a sink;
the timing scope takes a non-owning string view and catches its context-copy
failure internally, so diagnostic allocation cannot fail an editor operation.

Verbose diagnostics may sample request start/finish/discard latency, foreground/upgrade/prefetch and thumbnail queue/in-flight counts, logical live decoder-context count, UI/terminal/prefetch retirement counters, CPU/GPU/thumbnail cache bytes, current decoded bytes, process working set/private bytes, threads/handles, navigation serials, paint rectangles and presentation epochs. JPEG_TRACE may also sample wall and thread CPU time at whole-decode and decode-body boundaries; their difference includes scheduling and I/O waits and is not a disk-read measurement. These counters are observational only: they must not create a new scheduler, change request priority, evict owner resources, or become a commit gate. RAW diagnostics may record decode provenance and gross pixel/metadata statistics for corpus triage; visual/color correctness still requires an external/reference oracle before changing the RAW color pipeline. If a real-machine visual failure invalidates one format family, a bounded fallback to the already-retained LibRaw production route is allowed while that family is revalidated; it must not silently redefine RawCore math for all RAW formats.

## 6.4 PDF local page residency

`PdfSessionRuntime` owns the Host's 32-entry page LRU, recency serial and
committed-current-page snapshot under its existing cache mutex. Inserting a
33rd page evicts only the oldest page outside current/current +/- 1; if needed,
it falls back to the oldest non-current page. The committed current page is
never a capacity victim. The UI publishes its accepted page before storing a
foreground result; prefetch only stores pixels and never changes business page
state. Local bounded scanning is intentional, with no shared cache authority.
The owner commits its page index and protection snapshot in one locked update.
A cache-hit commit cancels the superseded page token/ticket, advances the
existing page-request generation and supplies a fresh token for new prefetch;
an already posted old render cannot retire the next foreground request.

Prefetch carries the existing document generation. The cache checks it against
the owner's snapshot inside the same lock as store and reservation retirement,
so a late old-document render cannot populate new pages or remove a new
reservation. Clear releases images/reservations and resets recency/protection;
open/close continue to invalidate generations and cancel existing tokens.
Lower-resolution speculative stores touch without downgrading an existing
raster. Lookup/prefetch eligibility shares the requested-edge and known-aspect
check. Active and inactive CPU pages additionally share the existing owner's assigned
byte budget, accounting for source and display buffers. Worker-local quotas remain separate.

When navigating away from a PDF session under normal browsing, `PdfSessionRuntime` moves
its page working set and view bookmark into an `InactiveDocumentRecord` bounded by LRU
(maximum 2 inactive documents, 30s idle TTL). The backend `PdfDocumentSession` is released
on exit; the final registered remote wrapper release closes the shared worker transport and backend.
Transport leases are execution-lifetime bookkeeping, not a second document generation.
Explicit opens obtain fresh metadata even for the same path; an older wrapper's late
release cannot close the newer open. COM/session release may finish on the existing
auxiliary thread so normal UI navigation does not wait for worker I/O.
Upon short-term return with matching verified `FileIdentityRecord`, the document is re-opened
for fresh structural metadata, but already-cached page rasters skip `RenderPreview`, allowing
instant return without redundant decoding.

High-zoom PDF viewport overlays (`PdfAsyncKind::PageRegion`) keep at most **one** active
`ViewerApp`-owned presentation tile (never admitted into `PdfSessionRuntime`'s 32-entry
full-page CPU LRU). Requests are debounced on zoom-end and pan/scroll settle only when the
displayed page edge exceeds 4096 px (single-page / continuous non-spread views), carry the
current document generation, page index, file identity, and cancellable region request
generation, and are immediately cancelled and discarded on zoom-out <=4096 px, Fit reset,
page change, document exit, or D2D device-resource loss.

### 6.4.1 PDF request and export cancellation

The in-process PDF document executor retains native work independently of the
facade wrapper once a cancelled/timed-out operation exceeds its drain deadline.
`PdfNativeRetirement` is execution-only state in that same executor: it owns the
async operation, completion event and a closure retaining the page/output stream.
The executor's shared Impl retains the input/document and its initialized MTA.
It rejects new requests and retires queued promises without executing their work;
those promises settle before their callers release borrowed results. Stop may
then detach this self-owned executor, allowing facade destruction to return.
The retirement closure has no caller output references, pathname publication,
Session state or generation and can never commit a late result. Both load and
render failure paths use it. Only terminal status plus the registered completion
notification permits Close and native-resource release; an unknown status or
failed event/notification registration is not completion. Without notification
proof the existing executor retains the native resources/MTA until process exit.
A permanently non-cooperative native operation intentionally
retains its resources/MTA until process exit instead of risking early teardown.
No second executor, scheduler or Session authority is introduced.

After native work drains, the same executor releases its PDF objects/factories
and asks COM to reclaim unused servers. The last initialized PDF owner retries
for the existing two-second grace. If the DLL is still referenced, Stop can
return while this executor keeps its MTA alive and continues COM reclamation;
RoUninitialize occurs only after retirement or another initialized PDF owner
has taken over the MTA lifetime. Module presence is observed without acquiring,
pinning or forcibly unloading a DLL. The owner count covers initialized execution
owners only, and owns no document/page/generation decisions. The existing facade
tests cover failed completion registration with terminal status, a non-cooperative
Started action, delayed completion notification,
close/reopen while resources remain retained, and real native document references
surviving beyond the grace. Fault simulation is reported separately from a real
Windows native hang. `PDF_NATIVE_RETIRE` at the grace deadline remains diagnostic
evidence rather than a successful retirement assertion.

OpenDocument uses the existing PDF completion mailbox for backend-bearing
results, including the interval between a successful PostMessage and dispatch.
After joining producers, ViewerApp closes that mailbox before retiring rendering
and COM. The controlled message-7 queued-open mode keeps the UI dispatcher
occupied until the real open result is queued, then synchronously runs WM_CLOSE;
the dropped notification cannot strand its session. Failed posts leave their
result in the mailbox for the UI timer. If admission or worker execution
fails, the UI retires the matching open generation. Ticket/generation checks
remain with PdfSessionRuntime.

Foreground page results remain in the existing PDF completion mailbox even when
PostMessage fails. The already-armed owner timer consumes them through the normal
ticket/document/page handler and continues any queued page. Mailbox allocation
failure or worker exception records the exact page-request generation for UI-owner
terminal retirement; a stale terminal cannot clear a newer busy request. Shutdown
stops the timer, cancels/joins producers and closes this same mailbox.

Gallery batches, PDF text extraction and search results use the same retained
mailbox and existing owner timer. A failed PostMessage leaves the full
`PdfAsyncResult` in that mailbox; if a successful notification is never
dispatched, the timer still takes the mailbox id and runs the normal handler.
That handler checks the original async ticket, document generation, exact path
and gallery/search operation generation before changing busy or result state.
If mailbox admission itself fails, the existing owner keeps the exact result in
its bounded gallery/text fallback slot; the ticket remains available for the
same final currentness check. Gallery's operation generation can span multiple
thumbnail batches, so the fallback retains the unique async ticket as well.
Gallery, extraction and search producers also hold an execution-only in-flight
count through result publication, keeping the owner timer active after
cancellation clears busy state until any late or stale result is consumed; this
count does not own request identity or generation.
Photoshop/export progress uses this mailbox too, with progress-only intent stored
in the result payload so message dispatch, timer draining and close draining all
preserve the distinction from a terminal result. After auxiliary producers join,
shutdown closes and drains the PDF mailbox through the UI owner before backend
and COM teardown. These transports do not own PDF request or generation state.

The in-process document executor checks an owning probe before enqueueing work.
An already-cancelled caller returns without competing with the document owner or
waiting for an unrelated queued operation. Once admitted, cancellation continues
through the existing local token and owner-task retirement before captured result
references are released. The facade lifecycle regression holds a real export
callback until pre-cancelled preview/export callers return, covering this admission
boundary without changing the existing cancellation latency limits.

The PDF worker façade and the Windows PDF in-process backend implement the same
request lifecycle. Thumbnail batches and the single-page preview used by the
OCR/image path receive an owning `PdfCancellationProbe`; the probe is copied
through the façade and is safe to observe from the transport or document
worker. Before a worker request is launched, quota handshake or payload write,
the client checks the probe. A queued request whose probe is already cancelled
is retired without starting backend work. During response polling, cancellation
terminates and resets the worker; response timeout, pipe break and crash also
reset it. The next accepted request can relaunch the worker, while a disabled or
transport-failed request follows the existing in-process fallback. Cancellation
is terminal for the original request and cannot become a new generation.

PNG export has an owner-local commit boundary. Each backend writes a sibling
through its `CREATE_NEW` creator handle, flushes it and passes the completed
handle identity to `FileCommitTransaction::PublishNew`. Both inner publication
and worker envelope publication refuse existing destinations. Ordinary failure
cleans only a held creator object; after worker termination the host retains
unknown siblings and records diagnostics. Request names are not deletion
authority. Export transport failures are not automatically retried or rerouted
through fallback, because a lost response can follow a successful publication.
User export selects a new candidate per page and records each committed output;
earlier pages remain after conflict/cancellation. The existing ViewerApp mailbox
and completion timer retain terminal user-export results across failed posts,
with PdfSessionRuntime ticket/generation checks at consumption.

The production gallery thumbnail and PDF-page OCR callers enter through the
same `ViewerApp` seams used by their asynchronous handlers. Those seams copy
the `PdfSessionRuntime` tokens into owning probes. The independent controlled
PDF caller entry (message 6) waits for a render-start event from the real
in-process or worker backend before cancelling each seam, and records elapsed
time plus the production caller references. It then exercises failed posts and
undispatched results for gallery, text extraction and search through the real
Viewer handlers and owner timer, including retry and stale ticket/path checks;
progress-only drain must leave Photoshop/export busy. It also delivers a
stale-ticket page result and checks that the current image pointer, page and
presentation epoch remain unchanged. The PNG Stage 3 entry has no PDF branch or
PDF skip. The existing controlled entry (message 7, mode 0) retains its active
work-then-close cancellation check. Its mode 2 queues an uncached, large-edge
gallery request and waits until the result is retained after successful posting
while the UI dispatcher is occupied, then allows the real Viewer window to
receive `WM_CLOSE`; the close path must join producers and drain the result.

`tools/pdf_worker_facade_test.cpp` exercises this lifecycle against both the
worker and in-process backends: thumbnail-batch cancellation, single-page
OCR preview cancellation, a queued export cancellation while another export is
active, final-file preservation, no-overwrite conflict and fresh publication, shutdown/recovery,
worker crash/reopen, and a shortened response-timeout/reset/reopen path. It
also cancels after the first request-owned PNG temporary file write is signalled,
then checks final-file preservation, creator-owned in-process cleanup and
unknown worker-stage retention. It records
cancellation return latency and host thread counts as evidence; those counters
remain diagnostic and are not a scheduling or validation gate.

## 6.5 DeferredPreview2D retained CPU working set

Foreground advanced preview activates only after PreviewCore admits the request
and the Viewer arms its completion timer. The Host holds one Advanced result
in its existing latest-work completion slot until the wake or timer consumes
it. Allocation failure uses the same slot with the original serial, generation,
mode and path. The Viewer clears the foreground and model-interaction waits on
terminal failure, keeping the static model or using the existing HDR 2D fallback.

Discrete and held-key navigation dispatch the selected DeferredPreview2D target
immediately on the existing latest-wins PreviewCore worker. Tap-settle may defer
raster quality work, but never this target's first frame; settling retains an
already-running Browse2D request without replacing its generation, including
key release. Cache-only
feedback may show a verified target thumbnail while PreviewCore prepares source
pixels, and never starts a second HDR/EXR/PIC decode. Radiance bounded and full
reads consume RLE tokens through a bounded sequential buffer, including skipped
rows; all byte counts, truncation checks and row cancellation remain enforced.
Cold EXR first frames use sampled scanlines and a single full-width row buffer
before the same PreviewCore request performs the viewport decode. Display/data
window placement, HALF/FLOAT RGB-layer selection and alpha are unchanged.
Compression blocks may still require wider decompression; bounded output does
not claim a native pyramid. The small frame is presentation-only and never a
Viewport Ready retained record.

The passive Browse2D renderer provides read-only image geometry for the
ViewerApp's ordinary gesture dispatcher. ViewerApp checks that the shown source
is the current target before using it for input. Right-drag Compare interpolates
the same destination rectangle for raster and Browse2D. PreviewCore applies the
temporary rectangle to the already uploaded image without changing its stored
zoom, pan or color output. The ordinary divider, trail and result hint painters
draw into an input-transparent overlay above the Browse2D surface. ViewerApp
releases that overlay on pointer reset and retires the temporary transform on
navigation or when the visual settles. The circle gesture's selection veil
clears immediately when its popup closes without an eligible UI animation
ticker, including with animations disabled. If external focus leaves during
the fade, ViewerApp clears the veil as part of deactivation. In HDR-family
Browse2D, ViewerApp owns the ordinary fit, cursor-anchored zoom, pan and
overscroll transform. The PreviewCore completion supplies source dimensions and its renderer consumes
the resulting destination rectangle. Right-drag, edge drop, direct Compare and
Compare with a selected source use the existing CompareSession Original-role
load, so request identity, cancellation and publication remain with that
session. Clipboard and OCR prepare a static rendition through their existing
identity-checked worker paths. Running-window cards may sample the identity-
matched retained HDR payload at card resolution without re-opening the source.

`AdvancedPreviewHost` maintains a dedicated bounded CPU working set (`Browse2DCpuPayload`) for recent 2D deferred preview formats (EXR, HDR, PIC, TGA, DDS):

- **Two-phase decouple**: The PreviewCore pipeline cleanly decouples CPU decoding (`DecodeBrowse2D`) from GPU presentation upload (`PrepareFromCpu`). CPU payloads contain immutable decoded pixel/texture buffers (`HdrImageData` or `TextureImageData`) independent of D3D11 device contexts.
- **Identity & key validation**: Retained records use B1 `LogicalPathKey` semantics and bind immutable CPU payloads to the source `FileIdentityRecord`. Background snapshots before and after decode/upload must agree; changed identities cannot retain or commit pixels. A valid record skips source decoding (`DEFERRED_2D_CPU_HIT`) and rebuilds GPU presentation. UI commit compares the completion identity with its existing folder snapshot without filesystem I/O.
- **Cache-miss & change invalidation**: Unknown identity is a clean miss (`DEFERRED_2D_MISS`), never a trusted retained hit. A successfully decoded cold frame is retained only with verified pre/post identity. Existing path invalidation also removes the retained record.
- **Directory policy ingestion**: The background identity query publishes its known `LogicalPathKey` directory case policy to the existing `FolderBrowseRuntime` before the host indexes a payload. The current protected key is refreshed only for the same navigation generation/path. Fast first decodes therefore use the same key as the later folder scan without introducing another key authority.
- **Bounded LRU & memory budget**: The retained working set is bounded by count (currently up to 2 non-current records, plus 1 active current record) and an owner-local share of the existing CPU cache budget. `TrimRetained2DLocked` evicts oldest non-current records (`DEFERRED_2D_EVICT`). A single oversized current payload can display without adding a retained record, and frees inactive records (`DEFERRED_2D_OVERSIZE`). Its transient CPU residual is reported separately from retained bytes. GPU preparation diagnostics report the actual texture descriptor and upload stage; process working set/private bytes are observed separately and are not claimed as exact driver allocation.
- **Navigation retention & teardown**: File switching via `OnCurrentFileChanged` retains the CPU working set across ordinary navigation, enabling near-instant backward/forward return without re-decoding. Complete destruction via `Shutdown()` or `ClearRetained2D()` releases all CPU payloads and resets byte accounting.

## 7. Worker ownership

Embedded-animation presentation starts at original-pixel 100 percent on open,
navigation and cache return, regardless of source size, auto-fit, remembered
static zoom. This applies to GIF and decoder-identified
animated PNG/WebP, including an identified first-frame proxy. ViewerApp remains
the presentation owner; proxy scale uses source width divided by decoded width.
Complete playback replaces that proxy at the same original-pixel default.
Manual viewport commands remain available until the next navigation. Static
images retain their existing preferences and navigation policy.

Embedded-animation browse cache separates frame coverage from playback completeness.
An identity-validated speculative first frame may satisfy a repeated prefetch and
serve the navigation handoff when its actual axes cover the existing Fit demand;
it remains non-terminal for static Viewport Ready and still requests foreground
playback after the first paint. Prefetch keeps that frame classified as a proxy
even when its dimensions equal the source canvas. A complete playable animation takes precedence
over a larger first-frame-only payload in the existing CPU slots. A late partial
frame cannot demote that playback result, while identity changes still invalidate
both slots. The stable quality commit retains the complete animation through
the existing CPU/GPU cache owner before retiring the foreground result.
Revisit reuses complete playback and its exact-payload GPU bitmap;
resize or insufficient actual dimensions retain the existing quality request.
The retained animation bitmap owns immutable frame zero. Playback receives a
separate bitmap through a GPU copy before any frame mutation; cache acquisition
never shares the object subsequently written by `CopyFromMemory`. The existing
cache owner accounts for the retained bitmap and applies its normal byte quota;
the current presentation owns the writable playback bitmap.
Compare uses the same ViewerApp playback ticker with a separate presentation
clock for each visible animated pane. Each clock follows the pane's writable
bitmap and tiles through swaps, and resets when those resources are replaced.
The existing Compare load and upgrade tickets still own payload admission.
A native-quality fallback that would remove playback leaves the playable pane
in place. Difference previews continue to compare the decoded first frames.
Complete WebP timing is read from the source RIFF ANMF durations before publication,
then normalized by the existing animation delay policy. GIF-specific WIC metadata
must not manufacture WebP frame timing. A malformed WebP timing stream or cancelled
read cannot publish a complete animation; a different content signature keeps its
own decoder metadata even when its filename ends in `.webp`.
No animation lookup bypasses file identity, prefetch epoch, generation, cancellation
or the owner's byte budget. Full-animation memory limits and static raster quality
requirements remain separate and unchanged.

Sequence quality demand is evaluated by the existing ImageCacheRuntime quality
policy at scheduling, worker reuse, CPU retention, GPU upload and display. A
lower-edge frame remains a playback fallback while a higher-edge request is
pending; its presence cannot suppress that upgrade. Actual decoded dimensions
prove proxy quality, while a complete native source is terminal even if smaller
than the viewport. Late smaller Sequence proxies cannot downgrade a better
resident frame for the same source version. GPU replacement preserves the
existing residency count, byte budget and device-loss rebuild lifecycle.

Worker process/thread responsibilities are deliberately narrow:

- execute parse/decode/render/text/heavy compute;
- maintain execution-local backend/cache/workspace state;
- return versioned results/resources;
- honor shutdown/release/transport failure.

Workers do not own current file, page, zoom, selection, tool, mode, document dirty state or session generation.

For 3D and 2D HDR/EXR/DDS browse isolation, `AdvancedPreviewHost` / `ViewerApp` remain path/generation/mode/presentation authorities (`QiewerModelWorker.exe` v1.8 is execution-only). The host checks the path and generation before accepting model surfaces. Navigation, leaving Advanced preview and shutdown retire pending work and cancel active model I/O. The worker releases scene resources on scene release, replacement or shutdown. Independent PBR texture exports retain host-owned staging, file identity checks and publication through `FileCommitTransaction`.

For ordinary PDF, `PdfSessionRuntime` remains page/zoom/selection/generation authority (`QiewerPdfWorker.exe` v1.4 executes WinRT full-page and `SourceRect` region renders). `QiewerMediaWorker.exe` (RAW + PNG quantization) and `QiewerRestoreWorker.exe` (OpenCV restore) execute isolated compute over shared memory without owning Viewer/Edit generations, caches, or shutdown decisions.

## 7.1 Restore artifact memory and cache-miss boundary

`ViewerApp` owns the `RestoreArtifactCache` instance. The cache is internally
thread-safe, counts luminance and color pixel buffers, and applies a bounded
LRU budget. It deep-copies static image payloads before storing immutable
artifact entries: storing the same semantic key returns the existing artifact
and never replaces its pixels. A same-key pixel fingerprint mismatch is logged
as `RESTORE_DETERMINISM_MISMATCH` while retaining the canonical entry. A `Find`
by artifact reference validates the artifact id and semantic source identity,
revision, engine, input color-contract version, and signature before returning
it.

Eviction is allowed to create a cache miss. The owning render path may then
recompute through the composition-owned `RestoreExecutionService`; the new
runtime id is not a history, dirty-state, or render-key input. This is a
bounded-RAM guarantee, not a claim that an evicted artifact is permanently
available for pixel-perfect replay.

The production cache key keeps the existing DocumentId and original-preview
ContextEpoch as separate source fields, together with engine/color versions.
Canonical SDK components use unit strengths; user strengths are composition
inputs. Only typed successful canonical-source results are stored. Cache hits
continue through the remaining Session render pipeline; baseline/chroma replay
uses its actual input and cannot consume canonical raw-source components.

Raster preview misses, including ordinary colour rendering and Restore artifact
composition, use one serial EditWorkspaceRuntime executor and one replaceable
latest pending closure. The separate recipe-upgrade worker registry retains its
existing lifecycle. Parameter scrubbing samples current Session state without
resetting its repeating timer on each input. The Runtime owns the interaction
epoch and exact work request: admitting a newer request cancels running older
pixels even within that gesture. Already completed source/document/context-qualified
snapshots may display in monotonically accepted request order, without entering
settled CPU/GPU or Restore artifact caches. Ending the gesture invalidates these
snapshots; its one checkpoint precedes the final settled request. Cache hits
retire older requests through the same Runtime's presentation barrier.
Annotation gesture snapshots share this executor and retain the Session
version captured on contact. ViewerApp coalesces pointer updates while a
frame is pending. A valid preview requires the current request, matching
source, document and context, and an active gesture. Invalid or cancelled
drafts retire the transient presentation and restore the settled image.
Transient previews bypass rendered and Restore artifact cache writes.
Empty results do not use that intermediate-frame allowance: only the exact
active request can report a failure. Cancelled colour renders and cancelled
empty worker completions retain typed Cancelled status and no error toast;
they cannot settle a newer request. Genuine current errors retain diagnostics
and the last complete image.
At mouse-down the same executor prewarms one immutable viewport/ROI Working
input retained by EditWorkspaceRuntime. Parameter replacement reuses its pixels;
preparation cancellation follows the gesture/source lifetime, while colour render
cancellation follows the exact request. View geometry changes replace the input;
mouse-up, source replacement, tool/context cancellation and close release it.
Non-Fit colour results upload only that ROI into a presentation resource, with
source-relative placement over the existing full-frame geometry; old alpha is
excluded beneath the replaced rectangle. Settled delivery retires the ROI.
Workers observe atomic cancellation identity and prepare monitor pixels with
their own COM/WIC factory. UI delivery validates source/document/context and the
captured monitor profile; settled results additionally require exact request,
preview generation and Session state version. UiPayloadMailbox retains failed
posts; edit preparation uses mailbox IDs rather than raw HWND payload pointers.
Shutdown transfers retained results to the Viewer owner, cancels and joins both
executors, then releases results and the composition-owned Restore service.
Degraded/unavailable results are neither
successful CPU/GPU preview entries nor artifacts, so a later explicit retry
can recover through the same service.

File-backed workers verify the source identity before and after rendering; UI
delivery compares the carried identity with the existing folder snapshot.
Edit-preview GPU residents bind the exact immutable CPU payload and its variant.
A replacement bitmap or complete tile set is prepared before installing the
new CPU/GPU pair. Failed preparation retains LastGood. Oversize tiled images
never enter the single-bitmap cache as their one-pixel presentation marker.
A current failed terminal without pixels may report an execution error even if
the final source query could not complete; it cannot commit pixels or artifacts.

Speculative CPU admission validates the existing prefetch epoch while holding
the same cache mutex as epoch retirement. RAW/JPG invalidation retires that
epoch before erasing the physical source and logical alias; a producer that
already passed identity checks cannot reinsert pixels after this boundary.
Ordinary foreground Store retains its existing authority. Handoff feedback
recovery remains necessary when retirement has no UI terminal notification;
the expanded-prefetch and held-key settle phases remain separate.
Prefetch in-flight ownership lasts through cache admission before notifying
the UI. The existing held-key settle timer preserves a physically pressed key
and recovers a missing release through the same owner end-of-hold transition.

When RAW viewport prefetch yields a preview that cannot satisfy viewport
coverage or RAW reuse, `ImageCacheRuntime` stops speculative retries for that
file identity, prefetch epoch, attempted companion route, and requested edge.
Both queue admission and worker start check this state under the cache mutex.
The marker can release idle Native work from waiting on a terminal neighbor.
Foreground navigation, GPU warming, and display reuse still require their
existing pixel, identity, quality, and provenance checks.

## 8. ResourceLease and handles

IPC surface transport uses explicit `ResourceId`/`LeaseId`, descriptor and transferred handle. Rules:

- the worker creates the resource and exports a valid mapping/DXGI handle;
- the client owns the transferred handle object it receives;
- release/reset/shutdown closes client transport lifetime and tells the worker to release its resource where the protocol supports it;
- a lease is not reusable after worker reset/crash unless explicitly re-created;
- handle values are process-specific transport data, not persistent document ids.

## 9. Crash/restart

Worker clients must treat broken transport/worker exit as failure for the current request, reset transport/process state and never commit a partial result. A later request may launch/relaunch the worker through the client. The business Session stays in the Host and survives/falls back according to that capability's existing behavior.

## 10. Shutdown

Shutdown owner is the component that owns the worker/runtime lifetime. It must:

1. stop new work;
2. cancel/invalidate pending requests;
3. send best-effort worker Shutdown where supported;
4. reset/close IPC handles/process/job objects;
5. join in-process threads;
6. release leased surfaces/resources;
7. prevent late callbacks from committing.

No background worker may outlive the owner whose state it could commit into.

FolderBrowseRuntime's initial-path and scan stop operations cancel their own
active authority tickets before clearing pending work and notifying waiters.
Its destructor stops and joins these executors as well as order/similarity work;
callers do not need to supply a separate ticket cancellation for safe destruction.
Cancellation remains cooperative and does not promise to interrupt arbitrary I/O.

### Progressive draft transport

Cold ordinary JPEG initial-path requests explicitly carry first-frame intent.
The existing resolver may return a geometry-verified embedded preview, after
normal monitor preparation and matching before/after file identities. Its
existing UI commit checks that captured identity again; a changed source goes
through LoadCurrent. Missing/ambiguous thumbnails, CMYK and preparation failures
retain DecodePath. The preview remains a proxy and the normal post-paint Fit
promotion continues; startup/loading deadlines and request authority are unchanged.

`ViewerApp` owns a narrow `UiPayloadMailbox<AsyncLoadResult>` for progressive
drafts. It retains each unique payload before nonblocking `PostMessageW` and
sends only a monotonic nonzero transport id. A rejected foreground ticket never
publishes; a failed/invalid-window post erases the pending payload. `Take` moves
ownership to the UI handler once, which retains its final foreground ticket,
image generation, content revision, path and already-presented-quality checks.
Transport acceptance never implies commit eligibility.

For an ordinary foreground progressive JPEG, ViewerApp can skip the draft
output when the discrete navigation fallback has already drawn its embedded
thumbnail through a successful full D2D paint. ViewerApp records that paint
for the accepted presentation serial, load generation, content revision and
file identity. The decoder checks this evidence after the first input scan,
using the source identity captured before foreground decode. Replacing the
presentation or invalidating its source revision clears the evidence. A miss,
failed paint or identity mismatch retains normal draft generation. CMYK keeps
its existing path. Skipping draft output still uses buffered input, consumes
the remaining scans with existing cancellation checks and returns complete
pixels through the original foreground ticket and quality commit path.

The successful full thumbnail paint also records the UI's Fit snapshot and
time when the view is idle. A complete foreground JPEG Fit proxy for that
same presentation and file version may use the paint as the start of the
170 ms window if the viewport, transform and interaction revision still
match. An active gesture, changed snapshot or replaced presentation falls
back to the applicable interaction timing. Early Fit output stages through the
existing cooperative slot using bounded row copies and keeps the visible thumbnail until the
replacement bitmap is complete. The in-flight upload holds its original
ticket, suppresses duplicate Fit promotion, and yields to navigation and view
interaction. The existing pending slot rechecks ticket, generation, revision,
current view and interaction before the atomic replacement.

For an ordinary static raster navigation still awaiting target pixels, ViewerApp
holds the wheel zoom delta and its first pointer position in the pending
view. The target thumbnail, draft or foreground commit applies it through
the normal wheel transform after establishing the target's initial view.
The intent survives retries for the same navigation and requires the same
navigation serial, content revision and target path at commit. A superseding
navigation or terminal decode failure drops it. Applying the transform
starts wheel protection from the target frame's commit.

For an ordinary raster quality result (including JPEG, PNG and RAW), the latest wheel zoom starts
a 100 ms quiet period bound to the same load generation and view-interaction
revision. A later pan, resize or other view interaction uses the usual 400 ms
timing. An active zoom animation or other direct interaction blocks the
upload and swap even after the wheel quiet period expires. An eligible result
that arrives after the view has settled can stage without a second quiet
period. Ordinary raster wheel quality uploads use bounded 2 MiB row slices and continue
through the existing cooperative presentation slot with the original ticket.

After close/save protection permits actual window shutdown, the mailbox closes
before requesting worker stop/window destruction. `WM_DESTROY` and the destructor
also close it idempotently: unreceived payloads are released, late publishes are
rejected and queued ids become harmless misses. Existing cancellation and worker
joins still complete before the `ViewerApp`/mailbox lifetime ends. The mailbox
does not own generation, session, cache or presentation state.

The Release `QiewerUiAsyncGateTests` exercise the production mailbox, including
destruction accounting, concurrent publish/close and real Win32 posting. The
bounded local `tools/test_progressive_draft_delivery.py` additionally runs the
Viewer Draft/detail route and compares the committed canvas after missing ids.
Its `QIEWER_TEST_SKIP_STARTUP_PREDECODE` and `QIEWER_TEST_FAIL_DRAFT_POST` seams
require `QIEWER_CONTROLLED_GUI_TEST`; ordinary runs retain the existing behavior.
`QIEWER_CONTROLLED_GUI_TEST_ROOT` isolates both settings and diagnostic logs in
the supplied project artifact directory. These are test controls, not commit
eligibility rules or evidence of user visual acceptance.

### Thumbnail search cancellation and PDF search input

Recursive thumbnail search retains the original `FolderBrowseRuntime` scan ticket,
token and generation. Esc/explicit query clear cancel that authority only when the
derived recursive-request generation still identifies the current scan; unrelated
folder refresh/navigation is preserved. The owner advances its scan generation so
late generation-only terminal messages are rejected along with ticketed batch and
complete messages. Cancellation may retain partial results for presentation, but
cannot grant those results new commit eligibility. The Edit debounce is separately
retired, including already queued timer messages.

PDF search input reuses `PdfSessionRuntime::CancelTextSearch`: its cancellation token
and search generation reject old completion, clear busy/panel/query/report state and
retain the active document. WndProc, search/page Edit subclasses and toolbar focus
forwarding use that operation after native IME and the actual inner PDF/OCR tool.

### Ordinary raster browse priorities and Explorer path windows

Directory-result commits leave thumbnail candidates lazy when there is no
selection to prune. Explorer/name thumbnail ordering reads sequence/path data
without metadata lookups, and restoring the visible source uses the freshly
committed FolderBrowseRuntime navigation index. Scan metadata reuses the captured
logical key rather than normalizing each path again. These paths retain the existing
logical-key, scan ticket and file-identity authorities.

The current image reaches Viewport Ready first. While accepted navigation is still
unsettled, Qiewer does not build a complete directional window for every passed
image; latest-wins current presentation remains P0 and stale distant work yields.
After the existing browse-settle authority fires, ordinary raster browsing builds
one hardware-adaptive sliding working set. With 64 GiB total RAM and healthy
available memory, the anchor is eight images ahead and four behind. The nearest
two usable neighbours on each side form the hot ring (N±1/N±2); they reach
Viewport Ready and receive stronger protection before the remaining warm window.
The working set slides incrementally and reuses resident overlap rather than
redecoding the whole window after each settled step.

Idle current Native is lower priority: it requires the current Viewport Ready
presentation, all existing hot-ring N±1/N±2 entries Viewport Ready, settled
navigation, no foreground/interaction conflict and resource admission. It does
not wait for the entire warm 8/4 window. Idle Native uses Background execution
and commits only to CPU detail residency when Fit already meets viewport demand. Explicit
100 percent/zoom/edit demand retains the existing preemption and stable commit
path. Navigation immediately supersedes old work using existing generations,
upgrade epochs, queue replacement, synchronous-I/O interruption and cooperative
cancellation; no input debounce is added. Cache hit requires identity and current
viewport quality, and accepted bounded upgrades are stored in the existing proxy
slot before future navigation reuse.

Ordinary Fit-ready CPU cache hits enter the existing foreground presentation path
directly. Missing GPU residency is handled by cooperative bitmap upload with the
existing foreground ticket/generation, bounded slices and cancellation; the previous
complete frame remains until atomic handoff. The native-cache feedback detour remains
available for specialized formats and non-Fit detail cases, not for already-ready Fit.
Browse settle recognizes a still-current foreground presentation owner and lets its
staging complete without replacing the generation or restarting the same upload.

The short discrete-tap settle timer also recognizes the exact current foreground
decode owner from `ImageLoadRuntime` and its active matching path/ticket in
`ViewerPipelineRuntime`, including a result already posted for UI consumption.
It preserves the current prefetch path/epoch and current first-frame feedback.
Ordinary tap cache misses do not defer foreground dispatch until this timer.
An unavailable cheap thumbnail is not failure of the in-flight source decode;
only its actual retirement/failure can trigger foreground fallback. These are
reuse/scheduling decisions, never a substitute for the result's final commit
checks, resource admission or shutdown cleanup.
Directional browse input arriving while `InitialPathResolvePending` is active
reuses `PendingNavigationIntent` bound to `CurrentInitialPathGeneration()`,
promotes onto the new `scanGeneration` in `OpenResolvedPath` (dispatching the
deferred folder scan immediately), and clears on startup failure, standalone
viewers, or single-file completion. When accepted navigation waits behind a
pending Explorer order probe, a bounded 150 ms grace timer retires the stalled
Explorer probe via `RetireExplorerOrderPending(true, false)` so late COM
responses are rejected by serial check and local-order replay proceeds promptly.
Settled GPU hot-ring warming allows native frames to retain the 5-item N±1/N±2
ring when byte budget permits and stops re-arming its timer immediately if byte
pressure evicts an earlier neighbour.

A verified Explorer source initially reads about 512 paths around the opened
item, filling unused head/tail quota on the other side. Approaching an edge queues
about 256 additional paths independently of the full local scan. Retained paths
stay bounded and use B1 keys to align with the local folder index. Total view size
alone never rejects the source. Extension rechecks source folder/focus/selection,
sort/group, item count and the previous current index/path, including after reads.
Failure, closed source or an exhausted known order boundary falls back explicitly
to local order; accepted navigation is preserved. These sizes are adjustable
policy values, not product invariants or numbers of images to predecode.
New navigation bursts also validate source metadata on the existing order executor;
unchanged sorting retains the window without rereading paths/identities. Changed
sort/group metadata reacquires a bounded window around the viewer current item.
Explicit internal Open follows the sole matching Explorer directory view. Locating
an unselected current item may stream view-order PIDLs in cancellable batches;
it retains neither a full-folder path snapshot nor COM objects. Startup provenance
still requires its captured source and selected/focused opened item.

Ordinary browse always requests FollowExplorer, with the existing natural-name
fallback when no verified view is available. The former right-click sort selector,
manual folder refresh, last-session jump and Normal view-lock commands are retired;
the old BrowseSortMode preference is ignored. Remembered static zoom and startup
last-session restore retain their existing settings. Thumbnail browsing keeps its
independent sort controls. Its Normal and Compare sidebars show pinned favorites
and recent folders under separate headings; recent rows use the existing runtime's
recency order and omit hidden folders and pinned duplicates.

`tools/test_raster_viewport_navigation.py` runs bounded project-local real-sample
checks with the existing controlled-GUI mode. That mode also excludes cross-window
image-panel polling, so a probe cannot read pictures from unrelated running
Viewers. Automated log assertions do not constitute human visual acceptance.

## 11. New async path checklist

Standalone batch conversion keeps one serial executor inside its compression
dialog session. A monotonic run id and stable row id identify inspection and
conversion events; the UI consumes a mutex-protected queue on its timer and
rejects events from other runs. Options and task membership are frozen during
execution. Cancellation retires remaining jobs; close defers destruction until
the executor finishes, and published outputs survive cancellation and close.
After cancellation, the same dialog owner suppresses timer-driven inspection
until an explicit new start or new input; cancelled rows cannot restart work.
The dialog explains that cancellation stops remaining tasks and retains outputs
already published, including a current transaction that finished committing.
The callbacks capture no ViewerApp or HWND and own no viewer generation/cache.
Per-row thumbnails belong to the dialog; full conversion pixels are transient.
Each encoder retry uses a fresh sibling stage. The prior stage is retired
through its captured file identity before another candidate is encoded.
File execution checks cancellation before publication, while a submitted
transaction settles and returns its success/uncertainty independently of later
cancel requests. Failed rows do not stop unrelated rows, and retry skips success.
Explorer PSD/PSB export uses this same owner/executor with fixed automatic
format/native-dimension options. It starts after the complete selection is
ingested; the full composite determines the output format independently of row
thumbnails. There is no additional export Session, generation or scheduler.

Before merge, document:

- state owner;
- request id/ticket;
- generation authority and carried GenerationTag;
- cancel authority;
- `CanCommit` condition;
- cache/resource owner;
- pressure/reclaim behavior;
- shutdown owner;
- process location;
- failure/fallback behavior.

PSD initial/exact preview jobs capture the existing host composite decode
execution callback and source path by value. Decoder source-identity checks and
caller cancellation precede result delivery; native PSD generation/session,
document and revision checks remain the only admission to preview state. The
callback has no ViewerApp capture and owns no UI, session, history, save, or
generation state.
The initial open runs at below-normal thread priority. Before publishing the
live parsed model to the UI, the worker creates an `ITextDocument::snapshot()`
and uses that private snapshot for the initial merged-preview read; the preview
worker never reads the mutable UI-owned document after publication. Once
parsing and layer indexing complete, `PsdWorkspaceReadiness` makes search,
layer-list browsing, tool selection and canvas selection available while the
initial preview is pending. Visual mutations, history changes and save remain
gated until the exact preview is admitted for the current document revision.
A degraded initial preview remains browse-only and does not authorize a visual
write. Failed `PostMessage` delivery and worker exceptions are retained in
failure slots owned by the existing PSD open/preview workers. The existing UI
recovery timer consumes them only when session, document, request/generation and
revision still match; open delivery failure transitions to `Failed`, while an
initial/exact preview delivery failure transitions to browse-only
`PreviewDegraded`. If a previously editable document still has a valid base
preview and an existing history/draft snapshot, Undo can restore a committed
baseline and Cancel (or Undo/Esc) can discard a failed unconfirmed text draft.
Recovery installs the snapshot before re-requesting its normal preview; a
subsequent failure again disables mutations and save. An initial preview
failure without such a baseline never enables editing. Exact-preview pending state is retired on current success,
current failure, supersession or close, so stale failures cannot leave the
recovery timer or workspace permanently pending. Host-ready notification first
uses the existing asynchronous message and a bounded synchronous fallback;
if both fail, the same timer retries the asynchronous notification without
blocking the UI thread. Closing transitions the same workspace owner to
`Closing`, invalidates pending work and prevents late results from re-enabling
controls or revealing the child again. The PSD host ready handler rejects an
already accepted close even while the child HWND remains alive for its reverse
animation. A queued ready notification cannot reveal or focus that closing
workspace again.

Folder viewport speculation and idle native promotion skip PSD/PSB files above
128 MiB when the folder snapshot has their size. The selected file is still
eligible for foreground work. The PSD embedded-thumbnail path reads the
Image Resources thumbnail and leaves a miss to the existing composite decode
route. Paper proof for PSD/PSB is prepared on explicit request.

Render-to-raster uses the ordinary deferred editor-entry intent. The existing
initial-path resolver pending state prevents old-frame housekeeping from
consuming it; accepted resolve failure or target-open rejection retires it.
Target presentation consumes it through the ordinary entry/eligibility checks.


### File publication, recovery and close responsibility (PR67)

Ordinary disk history and deleted-asset Undo remain owned by ViewerApp's existing
history records; raster Session/recipe/workspace, PSD and AI retain their existing
business owners. FileCommitTransaction performs physical execution only. The
creating codec carries the actual prepared object identity through verification
and publication. ReplaceOriginalFile, SaveImageToChosenPath and ConfirmCompression
must not authorize a fresh object by querying its mutable temporary pathname.
Failed preparation/cancellation cleans only a matching owned stage. Uncertain
publication preserves its recovery path and diagnostic, including a successful
publication whose recovery cleanup did not finish.

CreateUndoCheckpoint copies the same protected source handle to an independent
object and flushes a versioned mapping before returning success. Ordinary
EditSnapshot and DeletedAssetUndoRecord retain the checkpoint's creator identity.
Both Undo paths validate that version through the protected restore handle.
History eviction, navigation and close retain unfulfilled recovery objects rather
than deleting the last copy by pathname, age, process id or memory budget.
Inactive in-place Undo steps share the current window's history count, pixel
and backup byte limits. Disk Undo retires the superseded foreground and
upgrade work before presenting the verified pre-edit frame or requesting a
fresh browse load of the restored file under ImageLoadRuntime.
Normal-close disposal of successful ordinary in-place Undo is distinct: the
existing checkpoint map records a clean transaction-returned committed identity,
and the current delivered owner result explicitly accepts that publication.
Successive commits advance only matching path/version chains and revoke prior
acceptance until the new result is accepted. UI-history eviction does not erase
these facts. After all producers join, close releases only accepted copies whose
final output is still the captured version, held against writes/deletes while
the checkpoint and protected mapping are consumed. Missing/foreign maps, busy or
changed outputs, failed/stale/undelivered results and unresolved deletion recovery stay.
Ordinary deletion (normal browse, thumbnail wall, Compare and Save-then-DeleteSource)
creates zero physical checkpoint backups (`CreateUndoCheckpoint` is reserved for
edit/overwrite operations, Split source removal and legacy/checkpoint recovery).
When `PostDeleteItem` returns a stable Recycle Bin item path/PIDL/identity,
`DeletedAssetUndoRecord` records `DeletedAssetUndoSource::NativeRecycle` along
with `NativeRecycleUndoMember` and `DeletedBrowseRestoreContext`. Evicting UI
history or closing the window discards only the in-memory `NativeRecycle` record
and never touches Windows Recycle Bin items or `.qiewer_undo`. Target cache
invalidation on delete/undo bumps per-path invalidation revisions in
`ImageCacheRuntime` (`InvalidateCachedPaths(..., false)`) without advancing the
global `prefetchEpoch_`, keeping unrelated folder prefetch tasks alive.
The user-authorized successful Split removal keeps checkpoint-backed session-only Undo. Its exact
successful UI receipt accepts the captured slice versions in this same checkpoint
owner; the worker never creates cleanup authority. After all producers join,
normal close holds every slice against writes/deletes while consuming the owned
checkpoint and verified mapping. History eviction keeps that owner's close facts
and does not create false recovery notes. Successful retirement removes matching
live Undo references before clearing UI history, so cleanup cannot recreate notes.
Missing, changed or busy slices preserve the backup; unrelated directory contents
are never swept. Starting deleted-asset Undo revokes accepted close cleanup before
the restore worker starts, including cancellation/failed-post/closing cases.
The last owned copy/map removal also attempts nonrecursive empty-directory
removal of its `.qiewer_undo` parent; unrelated contents are never swept.
Failed Recipe completion may release a checkpoint only when the source still
matches its captured version. Deleted-asset record retirement releases its
checkpoints only after every restored target matches its committed identity,
apart from the explicitly accepted native-delete/Split normal-close paths above;
partial preparation, uncertain failure and history eviction retain the maps.
DeleteUndoCheckpoint requires the captured checkpoint identity and validates the
mapping through the same protected mapping handle.

Replace/recycle journals identify original, prepared and recovery objects and
transaction phases. Each phase appends and flushes a complete framed record;
discovery uses the last complete frame after an interrupted append and checks
the actual original/prepared/recovery objects before classifying the phase.
ReplaceSource refuses readonly originals, multiple hardlinks, unsupported ADS,
reparse objects, and owner/DACL differences before moving any original object.
The only supported named stream is `Zone.Identifier` (at most 1 MiB, ordinary
stream attributes only), retained
as opaque bytes in checkpoints, edited replacements and restored copies. The
existing transaction pins its source stream against writers, binds a located
stream handle to the protected base object's file id before I/O, and copies
through BackupRead/BackupWrite without security processing or elevated privileges.
It flushes the staged named stream and verifies exact bytes and stream presence
before publication; absent, empty and nonempty provenance remain distinct.
Unknown/mixed streams, oversized provenance, conflicting staged provenance and
unavailable stream protection fail closed. The staged identity is refreshed
after metadata preparation before journaling. A failed replacement returns the
same protected stage's updated identity for ordinary caller cleanup, without
adopting a fresh pathname occupant or deleting an uncertain recovery object.
No Session/History owner changes.
Independent checkpoint/recovery stages and checkpoint mappings are created with
the protected source handle's Owner/DACL descriptor before any content is written;
when Windows rejects a source Owner SID that the current effective token cannot
assign (`ERROR_INVALID_OWNER`), creation retries with the source DACL descriptor
so the created object still starts with the exact source DACL and the current
token's default `TokenOwner`. The actual copy's DACL must match the source.
Its Owner must match the source Owner, with the default `TokenOwner` allowed
only for a copy or mapping created by that successful retry. `ReplaceSource`
requires the exact source Owner even if a checkpoint used the fallback.
Unreadable descriptors, mismatched owners and incompatible DACL permissions
fail closed. No source ACL or privilege is changed. Ordinary
attributes, times and supported provenance are preserved on the owned copy.
Unsupported ADS, readonly sources, EFS and multiple links still refuse safely and
retain the source. This avoids presenting
a default-stream-only or less protected copy as a complete checkpoint. Native EFS
acceptance requires its own authorized environment and is not implied by these
refusal checks. Time-preserving publication refreshes the same staged handle's
version after SetFileTime so its journal describes the actual prepared object.
Checkpoint diagnostics carry the exact stage, native error and each sibling or
fallback attempt through the existing delete owner to the failed member in UI.
Logs omit source paths and security descriptor contents. A failed durable mapping
retains the published checkpoint and mapping receipt, cannot report success and
does not retry into a fallback that would replace that recovery responsibility.
Codec stream adapters borrow the exact creator handle for writes and native
pixel verification; they own no Session or publication decision.
PublishNew records the final destination as soon as its handle rename succeeds.
If subsequent identity confirmation fails, publicationUnknown remains distinct
from an uncommitted failure: the destination is inspection context, never cleanup
or recovery authority. Settings' existing store exposes this terminal diagnostic
to ViewerApp so its debounce loop does not replay an uncertain physical write.
WIC JPEG encoding releases output metadata interfaces as well as the output
frame/encoder/stream before exact-object ICC normalization reopens the stage.
Metadata aliases retain the frame stream and otherwise keep its deny-write share
alive. The creator identity handle remains pinned, normalization still fails
closed, and source publication/Undo checks retain their existing owner.
DiscoverRecovery is a bounded read-only scan of the entered
directory, its direct .qiewer_undo child and the existing fallback Undo location;
it follows no reparse directory and does not replay mutations. The current folder
scan ticket/generation controls presentation of these descriptions. ViewerApp's
existing operation menu exposes original location, recovery path and diagnostics.
Ordinary checkpoint maps, diagnostic-only/legacy/malformed records and occupied
targets remain silent on folder open, including after restart. Discovery still
populates the on-demand recovery menu and logs without deleting evidence.
Only a recognized non-legacy transaction journal in `OriginalMoved` state, with
stable journal/original/recovery identities and a background-confirmed missing
original path, may trigger a proactive notice. The notice names the affected file
and points to the existing explicit recovery action. Invalid identity or access
failure alone is not proof of absence. ViewerApp compares that actionable subset
against its existing projection before replacement, so unchanged active records
do not repeat. No persistent dismissal or second recovery owner is introduced.
The existing FileCommitActivity owner advances a per-Viewer publication revision
when admitting a commit. Recovery discovery snapshots that revision and requires
zero active commits before/after its read; UI consumption rejects a changed
revision or an active commit. An overlapping snapshot does not replace the
projection or mark a record as notified, so a later quiet scan can reconsider it.
This excludes live save transactions, including ones completed before UI delivery,
without holding the commit-admission mutex across directory I/O.
The UI's final currentness check, projection replacement and toast publication
share that admission mutex, so another commit cannot start between validation and
notification consumption. Diagnostic logging stays outside this short section.
Explicit review also permits verified checkpoint-map recovery, preserving on-demand access to
ordinary backups without proactively announcing them. Missing stable mapping,
source or checkpoint identities cannot offer a recovery confirmation. The executor
still revalidates all identities and the unoccupied target before any copy.
Explicit recovery uses the existing deleted-Undo executor and close domain;
RestoreRecoveredCheckpoint revalidates the exact protected record and object
version before copying to an absent destination without overwrite. Legacy,
malformed, unknown, mismatched or occupied records retain diagnostics and files.
This is application file-copy recovery, not Explorer native Restore.

FileCommitActivity registers dangerous raster save/compression/delete/Undo phases
under fileCommitAdmissionMutex_, the same synchronization domain that closes
admission. A registered operation retains its count until sensitive execution
finishes. Shutdown watchdog deadlines remain diagnostic and never authorize
termination of the host. Delete and deleted-Undo results use UiPayloadMailbox:
failed posts remain owned, stale results retain physical recovery obligations,
and CloseAndTake drains posted-but-undispatched payloads before owner teardown.
Late producers rejected by a closed mailbox preserve their durable recovery
records. No transport id creates request or generation authority.

The native recycle adapter uses the source-version review and standard Shell
semantics described above; it never falls back to permanent deletion. Ordinary,
thumbnail, Compare and conversion/compression callers retain their existing
checkpoint and result owners. Split's explicit pre-export removal choice uses
the existing Undo checkpoint plus identity-bound DeleteOwnedFile, independently
of native recycling. Close/Esc/cancel returns before worker/timer/request admission. Complete
nonempty current export is required before submitting its exact source to the
existing delete worker. Published slice identities are protected against writes
and replacement until source removal finishes. The existing file-commit admission,
delete generation/mailbox/close drain and durable Undo retention cover this work;
stale view completion may retain disk effects/Undo but cannot navigate another view.
For a complete current ordinary directory projection, the existing Split export
worker prepares local path order and Sequence candidates from captured paths and
the published outputs. The result carries the captured folder generation. The
UI accepts the change only for the same complete projection and compatible
companion stems. Keep retains the displayed source and adds the published
members. Remove commits the new list only after the existing delete completion
checks. The right-click command can navigate directly to an identity-matched
first output already in that list. Other sources use ordinary Open.
The folder owner retires older scan/order work, then reconciles local file
identity and Explorer order independently. A usable Explorer result may guide
the next input. Otherwise navigation uses the accepted local list while the
reconcile is pending. Reconcile matches the latest target path and preserves
newer edits, unrelated cache entries and accepted input. Removed and changed
paths follow normal invalidation. Output pixels enter ordinary decode and
prefetch only through the published files.

Normal thumbnail selection, including the first item in a selection sent to
Compare, navigates to the exact accepted member when the current source can
handoff directly. Compare waits for the requested first item's presentation.
On exit, Compare matches the retained Normal path and payload to detect a
return to the same view. An adopted Compare file with a matching directory
identity can reuse the existing browse projection and its prepared presentation.
Explicit ordered inputs preserve their membership and order for these handoffs.

Verified save, delete and Undo results can update the current complete
same-directory projection with the confirmed additions and removals. Existing
members retain their relative order until background reconciliation. A retained
source remains a member after publishing a copy. The existing file operation
owns identity checks, checkpoints, and recovery, and the folder owner controls
reconciliation. Uncertain versions or changed RAW companion stems continue
through the existing full scan and recovery paths.
OperationGate exposes that capability before DeletePhotoAsset handles editing,
OCR, checkpoints or task admission. Unavailable deletion changes presentation
only. Save post-actions carry the captured source/member versions; completion
never rescans or adopts a copy as the source. Only a trusted in-place transaction
identity may update the primary member. Before delete execution, the existing
post-action authority, submission token, originating view generation and member
versions must remain current. Stale or undelivered results retain committed
output/recovery obligations and cannot retire a newer action.
An accepted legacy in-place completion may carry its continuation across exactly
one owner-issued reload after verifying the prior generation, live source,
revision, active action and committed identity. Navigation or any additional
generation change still retires it. Synchronous saves use that same source token
and post-action authority, retiring on failure and binding thumbnail presentation
before physical save. Explicit controlled-test callbacks observe validated member
sets at the post-action boundary; they never enable the native Shell adapter.
Conversion and compression pass their checkpointed expected source versions to
the same native recycle adapter. In-place saves
still need source checkpoints; retained-source conversions use the existing
replacement-only Undo without preparing a pure-recycle checkpoint.
If a retained-source output is locked during replacement-only Undo, the existing
history keeps that output's identity and removal obligation for retry. Decoder
commit authority is cancelled before removal; a failed removal cannot consume
the snapshot or change the retained source. Each retry revalidates the same
committed output identity before deletion.
Empty or incomplete member lists also fail. Project-local callback simulations
exercise exact-object staging and partial/uncertain outcomes; they do not establish
native recycle naming/location/Restore behavior. Real-system acceptance remains
separate and requires the system-operation authorization prescribed in AGENTS.md.

PDF fallback initialization retains its existing per-session mutex/opener state.
Waiting callers check their own cancellation on bounded wakeups, invoking probes
outside the mutex so PageCount re-entry cannot deadlock. Open/render/progress work
remains outside the state lock; successful fallback/pageCount publication stays
synchronized and failure permits retry.

EditWorkspaceRuntime recounts retained rendered previews after display preparation
and before budget trimming, so a cache-resident payload's display-buffer growth is
included in its owner's accounting. It does not acquire browse-cache ownership.

Batch inspection cancellation is a typed completion state. Ready rows remain ready;
an interrupted inspection remains unfinished and can be explicitly retried. Cancel
never re-arms the automatic inspection timer. Valid option fields stay synchronized
when another field is temporarily invalid; conversion still validates the complete
controls before launch.

`RecipeSaveRuntime` completions are also serviced by ViewerApp's existing owner
completion timer (`OwnerCompletionTransportActive` / `MaintainOwnerCompletions`)
alongside `PostMessageW` delivery so detached background saves cannot stall pending
accounting or close drains if message delivery drops. Detached `EditSession` save
failures retain the complete `DocumentSessionSnapshot` (including Undo/Redo
history, node IDs, saved revision), frozen save settings and bounded preview inside
`FailedRecipeSaveSnapshot`; revisiting the source while queued presents its
identity-checked pending preview while holding `sourceSavePending`, and revisiting
or closing after failure restores the quick `DocumentSession` or retries through
`RetryFailedRecipeSaves`. Both legacy recipe and detached Session retries enter
`RecipeSaveRuntime::EnqueueFailedSessionRetry`, retiring the matching failure ID
only after admission and publishing the new generation token after fallible queue
and bookkeeping allocations succeed. Ordinary new submissions continue through
`BeginSubmission` / `EnqueueLatest`.

Prefetch target selection (`ResolveDirectionalImageCandidatePath`), hot-ring
warming (`WarmSettledBrowseGpuHotRing`), and idle Native gating
(`ImmediateRasterNeighboursReady`) share one directional resolution rule that
aligns with `Navigate()` circular wraparound only when folder scanning and
applicable Explorer ordering boundaries are confirmed (`CanWrapPrefetchAroundFolderBoundary`),
preserving RAW+JPG group representative selection without guessing across
incomplete boundaries. `CalculateAdaptiveCacheItemLimit` accounts for firmware
memory reservations (`>= 60 GiB` -> 48 items, `>= 28 GiB` -> 32 items, below
that -> 16 items) while retaining CPU byte soft quotas, pressure trimming, and
active/neighbour protection. Speculative decode output preserves producer
`displayProxy` classification (for example PDF-compatible/native AI renders).
Worker 2 (`workerIndex == 2u`) may assist Worker 1 strictly on non-heavy
(`!heavyRaster`, `< 16 MiB`, non-PSD/AI/TIFF), non-RAW ordinary raster
prefetch items during settled normal browsing (`extraRasterPrefetchAllowed_`,
`!IsForegroundActive()`, `!IsViewportPrefetchPaused()`, `>= 32` item limit,
`>= 4` hardware threads) at background priority without relaxing foreground
priority or stacking dual heavy decodes.
