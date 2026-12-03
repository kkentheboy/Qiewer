# Qiewer Development Rules

Fresh CMake configurations default BUILD_TESTING to ON while preserving an
explicit OFF. Local VS Code tests delegate to tools/run_validation.ps1 Full;
the validation policy and entry point retain build/test selection authority.

Status: **Current hard rules for future AI/developers**. Read `QIEWER_ARCHITECTURE_STANDARD.md` first.

1. **No second writable authority.** Find the current owner before adding state.
2. **No Global Decode Scheduler.** Existing Viewer/capability runtimes keep scheduling and commit authority.
3. **No Global CacheManager.** `ResourceBudgetCoordinator` coordinates pressure/quota only; each owner keeps its eviction policy.
4. **Worker != Session Owner.** Moving parse/decode/render to a process never moves current file/page/zoom/selection/mode/generation by implication.
5. **Generation is owner-only.** Only the original Runtime/Session increments/invalidates it. Surface/IPC/render nodes carry immutable `GenerationTag` only.
6. **No DocumentSession/EditSession double write.** `EditSession` is a compatibility alias of `DocumentSession`, not a second model.
7. **QiewerDocument is persistent content only.** No selection/tool/Undo cursor/dirty/busy/thread/worker state in it.
8. **Protect ordinary fast paths.** JPG/PNG and established ordinary browse paths are not forced through Document/OIIO/IPC/heavy structured backends for uniformity.
9. **Truthful capabilities only.** Region/NativePyramid is advertised only when the backend performs real source partial/native-pyramid decode.
10. **One color contract.** Source -> Input Transform -> Working -> Display Transform -> DisplayPrepared -> Monitor/HDR; no renderer guessing and no double transform.
11. **Large caches register pressure deliberately.** Registration does not transfer cache ownership to ResourceBudget.
12. **Every new async path declares Owner / RequestId-or-ticket / Cancel / Generation / CanCommit / Shutdown.** Missing one is an architecture failure.
   - **Exact-ticket retirement:** terminal/success cleanup must prove the exact request ticket; generation-only cleanup is invalid when the same generation can issue a newer ticket. A new visible image presentation epoch must receive one complete first paint before first-draw/navigation telemetry completes.
13. **High-risk replacement uses Adapter -> Shadow -> Gate -> Switch -> Fallback -> Delete old.** Do not combine all stages into one irreversible replacement.
14. **Conditional third party stays conditional until Gate.** Unmerged/ungated dependencies cannot become hard build/runtime requirements.
15. **PSD backend changes go through `IPsdBackend`.** Import parity and Save Authority are separate Gates. PhotoshopAPI is not current Final HEAD production backend.
16. **AI reuses existing identity/worker/PDFium/native recovery.** Do not create another VectorDocument, AI worker, or general PDF parser.
17. **Ordinary PDF remains distinct from AI PDFium.** Current ordinary backend is WinRT `Windows.Data.Pdf` behind the PDF worker façade.
18. **3D Host remains authority.** `AdvancedPreviewHost` decides current path/generation/mode/presentation; model worker only executes heavy work.

Model preview routes middle-button pan and Ctrl-wheel focal length through the
existing preview host. The renderer owns the lens angle and resets it with the
view. Regular wheel still changes camera distance. Photo information visibility
and thumbnail folder-sidebar expansion use their own existing Viewing preferences.
Model material choices remain Host presentation intent. Menus project acknowledged
model metadata, while renderer overrides leave source/optimization/export material
data intact. Retired shared frames cannot carry a keyed-mutex dependency into the
next scene's lease.
19. **RawCore color boundary stays Working.** CUDA is optional acceleration with CPU fallback; neither path owns monitor ICC/UI state.
20. **Interface change => whole-repo old-reference search.** Include `src`, `external`, tests/contracts, CMake/workflow, audits and generators.
21. **Do targeted validation before the full Gate.** Do not use self-hosted CI as a one-error-at-a-time syntax debugger.
22. **Do not weaken Gates to get green.** Thresholds, baselines, samples, statistics and acceptance semantics are immutable unless the validation tool itself is proven wrong.
23. **Architecture code and docs move together.** An architecture-changing PR updates the affected current docs and doc contract.
24. **Historical docs are not current standards.** `PHASE0_10_*` is evidence only when marked Historical/Superseded.
25. **Shell/Thumbnail safety remains independent.** Root `AGENTS.md` Shell/Thumbnail rules cannot be overridden by architecture cleanup.

Standalone batch conversion is located with the existing compression UI. Its
dialog session may own its independent task list and executor but must not
acquire viewer/edit/history/cache authority. Execution callbacks reuse the
existing codec and physical transaction layer, retain disk sources and publish
new copies without overwrite. Shell selection transport is not task ownership.

26. **Prefer extension over parallel frameworks.** New work extends the existing Runtime / Session / Service / Policy owner unless a dedicated architecture Gate proves the current owner cannot carry the responsibility.
27. **One policy, one authority.** Format lists, badge participation, release-validation targets, installer effective sources and Restore authority identifiers must not be independently duplicated. Derived lists are generated or contract-checked against the authority.
28. **Helpers never become state owners by convenience.** A helper/service/adapter may execute, convert, cache or transport, but may not acquire UI/session/history/generation/persistent ownership merely because the call path is convenient.
29. **Repository root stays entry-only.** Shared formal fixtures live under `tools/test_assets/`; subsystem-only fixtures may live in that subsystem's `tests/fixtures/`; runtime/test outputs live in ignored output directories. Patches, logs, screenshots and ad-hoc comparison images are not source-root assets.
30. **New subsystem files require an owner and a home.** Before adding more than a few production files, identify the existing owner and subsystem directory; do not grow a second flat framework in root, `src/main.cpp`, or `tools/`.
31. **Completed plans stop being current authority.** Finished migration/audit/plan documents are marked Historical/Superseded; only current architecture/contract documents may define ongoing behavior.

## Input context and shortcuts

Raster QuickOverlay retains the active Edit input context even though its Full
panels and toolbar are absent. Browser/global commands cannot fall through.
Full Editor and QuickOverlay also retain source ownership at the shared
OperationGate: wheel navigation, direct jumps and source replacement cannot
detach the live Session. Only the existing accepted workspace exit returns
these capabilities to ordinary browse.
The editor canvas keeps wheel zoom; ordinary browse wheel navigation/scroll
preferences do not redirect an active editor's wheel to another source.
C still uses the configured shortcut policy and original operation admission.
Saving consumes mutation commands and Escape without cancelling a commit;
transaction-owned Ctrl+Z keeps its existing deferred disk Undo semantics.
Full Inspector controls preserve the existing parameter scrub/checkpoint logic.
Full Editor chrome has fixed left/right docks and a full-height central image
opening. Session actions sit at the bottom of the icon rail, with native command
submenus. Inspector/history split, collapse and scroll remain presentation state;
the existing document histories are authoritative. O has no fixed quick-auto
fallback. Entry and accepted exit use the existing presentation animation path with cubic ease-out.
Native owner-draw buttons track mouse enter/leave and use shared glyph metrics.
Left-rail glyph artwork uses the shared 80% drawing scale in Raster, PSD/PSB and AI;
the button bounds and native input targets keep their existing dimensions.
Split row/column and Crop width/height notifications retain native EDIT focus, and toolbar snapshots
recapture controls after the base layout reveals them. Compare hover updates
only CompareSessionRuntime active pane; captured gestures retain their owner.
Pointer interaction does not reacquire capture already held by its own HWND;
the resulting capture-change notification must not cancel a newly accepted gesture.
Hidden or scrolled-out child controls give focus back to their owner window.
Fit reads the shared safe rectangle; 100% and custom zoom/pan retain the full
client transform. No panel helper writes Session, camera or generation state.

Normal thumbnail walls and Compare pane pickers use the same stateless visible
path collection, item hit testing, selection gestures and chrome action mapping.
FolderBrowseRuntime still owns candidate/filter/sort/history state; Normal keeps
its navigation and transition, and Compare keeps pane-specific replacement and
outline/transition ownership. The helpers cannot queue work or mint generations.
Reopening an explicit Compare wall targets its pane's source directory, or the
original pane's directory when the active pane is empty. The navigation target
can differ from the displayed address while the scan is pending. A failed
scan keeps the displayed snapshot and Refresh retries the navigation target.
`tools/test_stage3_production.py` executes both production prefetch and selection
call sites plus ViewerApp result handlers in the existing controlled-window mode.
Its prefetch sink captures paths at the execution boundary; it does not substitute
another candidate provider or browser. These automated state assertions are
distinct from human visual acceptance.

- `ViewerApp` routes native text/IME, popups and active tools before workspace
  commands. Thumbnail input is derived from the existing Normal wall or active
  Compare pane/picker; an applicable wall consumes unlisted browse/edit commands.
  `R`, paste, save, Undo/Redo, invert, fit/actual and zoom cannot affect its backing
  image. In an automatic Compare picker, F opens the explicit pane wall. Esc
  exits Compare after the existing popup, search and filter actions are exhausted.
  With an explicit wall open, Esc closes that pane's wall.
  Embedded PSD/AI child Esc also leaves an expanded native ComboBox (including
  its inner Edit) to native dropdown cancellation before workspace close routing.
  After native IME/dropdown cancellation, AI color inputs cancel an uncommitted debounced color edit in the existing
  workspace: restore its controls, add no history, and keep it open. A retired
  timer cannot commit that input. Transform capture cancellation retains priority;
  a subsequent Esc without pending color uses the existing close/unsaved policy.
- Thumbnail Esc closes the current popup first. A pending recursive search is
  cancelled by `FolderBrowseRuntime` while retaining its applied query and partial
  results; the next Esc clears that query, and a subsequent Esc closes the wall.
  An unsubmitted draft is reverted in the native Edit and its debounce is retired.
  With no search, owned preset filters use their existing reset before closing.
  Custom/global filter expressions are not reset by this search operation.
- Normal wall Delete resolves one explicit selection still present in its filtered
  candidate order only after the existing configured-shortcut policy has had the
  key. A configured action unavailable in Thumbnail consumes its binding without
  falling through to the destructive default.
  Hover, transition paths, multiple selections and stale paths
  are ineligible. The existing `OperationGate` and reversible `DeletePhotoAsset`
  path remain authoritative. Successful deletion chooses the next candidate, or
  the previous one at the end, only while the originating directory/candidate
  revision remains current; otherwise the selection is cleared.
  A configured binding on Delete is resolved first by the shared thumbnail input
  route; an unsafe binding is consumed rather than falling through to deletion.
- `settings.h` owns shortcut binding validation, action/context scope bitmasks
  (`ShortcutScopeMask`), conflict lookup (`FindConflictingShortcutIndex`) and fixed
  fallback aliases. Settings UI, INI decoding, Mode Guidance and context dispatch use
  that policy (`kShortcutDefinitions` covers all 37 customizable actions). Effective
  invalid/duplicate groups revert together to the verified default group with
  diagnostics; loading does not rewrite the original INI. `Esc`, `Enter`, `Tab` and
  `Alt+F4` remain reserved; `F11` is a valid default. Disjoint-scope actions (such as
  Normal `Reload = R` and 3D `ModelRollHold = R`) may share a key without conflict,
  while overlapping-scope duplicates are prompted live inside Settings (`Swap` /
  `Replace & Clear optional` / `Cancel`). Normal/context configured bindings precede
  fixed aliases, and modal owners retain their local safety keys. Shortcut saves
  use the same definition table and preserve an invalid original group on unrelated
  saves; an explicit group edit replaces the group atomically.
- PDF search Esc from the search Edit, page Edit, page canvas or toolbar uses the
  existing `CancelTextSearch` operation and keeps the document open. OCR/page
  selection and native IME retain their inner input ownership.
- `tools/test_input_routing.py` runs the real WndProc, control subclasses and focus
  forwarding in a bounded controlled Viewer. Its command-entry sinks capture
  destructive/navigation/clipboard actions, and a native Edit packet seam avoids
  changing the machine clipboard. It uses project-local fixtures/settings and
  closes its own process. This automated evidence does not replace visual review.

Manual mode help remains one discardable ViewerApp presentation backed by
`BuildModeGuidanceSpec()` / `BuildModeGuidanceText()` and rendered in dual-column
action + keycap rows synchronized live with `AppSettings` shortcuts. Its native
button uses the existing command path for keyboard activation; popup clicks,
double-clicks, right-button gestures/context menus and wheels are consumed before
image/editor owners, with matching releases and capture-loss cleanup. Existing
pointer capture, IME and native text cancellation retain priority. A focused PDF
search/page Edit cancels its search before help; canvas/button Escape closes help
before cancelling the workspace. Closing animation retains the popup input
surface until it finishes. Help text reads effective bindings and local tool
routes; measured overflow scrolls inside the existing popup and cannot execute
commands or write Session/history/settings state.

Quick editing, AdvancedPreview and OCR split have a read-only ModeHelp (`F1`
default / fallback) on their parent canvas when no text/IME, configured binding,
popup or pointer capture owns the key. Native PSD/AI canvas F1 uses each existing
window's local help; native text controls retain key ownership. Recent notifications
remain bounded display records accessible from the operations/context menu and cannot
authorize recovery or replay a file action. Compression's committed summary
reads the existing result's actual path, byte counts, dimensions and source
retention outcome; unknown dimensions/format are displayed as unknown.

Settings reflow uses its existing window owner and measured viewport, targeting a
wide default client size (`>= 900 DIP`) at launch. Native combo dropdowns close before
controls move or hide; focus leaves fully hidden content for the active section
navigation. Shortcuts group into four dual-column (`label — hotkey`) cards, and
OCR `SecretId`/`SecretKey` rows collapse when Windows Local OCR (`0`) is active.
Help body content dynamically reflects edited OCR engine and shortcut bindings.
SettingsWindowState retains only derived layout descriptors and immutable help
heading offsets; resize/DPI remeasures geometry, while scrolling moves the active
page via batched `BeginDeferWindowPos` moves and cached `SetWindowRgn` viewport
clipping (`SetSettingsChildClip`) without popping out partially scrolled children.
Fixed backdrops stay above scrolling HWNDs. Native scrollbar geometry and
hit testing remain USER32-owned; nonclient drawing reads that geometry for a
visible trough/thumb. Owner-draw hover is transient SettingsWindowState data,
retired on leave/layout/destruction. The GUI capture path flushes production
invalidation without forcing a whole-dialog erase, so header remnants remain
observable in regression evidence.
The mode-help utility shares the toolbar's button surface and size, immediately
precedes Settings in browse/Sequence, and participates in centering the actual
visible row. Overlay painting reads the native trigger rectangle instead of
independently moving that toolbar control. Native toolbar and shared editor-rail
icons use the bundled Lucide geometry, centered in the caller's button rectangle
with the same two-unit stroke and supersampled GDI path. Text labels, live values,
color swatches and sliders remain native presentation rather than icon data.

Ordinary browse-wheel input within 180 ms of the preceding event continues one
gesture: cursor movement within 10 DIP keeps the group's anchor, while movement
beyond 10 DIP resamples the anchor from the live zoom/pan without jumping the
current frame. Starting a new smooth wheel zoom advances its initial nominal
frame immediately; retargeting an active group retains the animation frame clock
and uses the existing detail debounce. Each axis centers (`pan = 0`) when its
scaled extent is within the viewport and clamps to `[-maxPan, maxPan]` when
overflowing, recomputing the clamped axis's image anchor. Navigation, pan, resize
and view/mode changes retire gesture state. Other workspaces keep their own
existing input policies.

## Validation timing

Auto includes committed changes, index/working-tree changes and non-ignored
untracked files; ChangedFiles can additionally identify explicit candidate paths.
Both endpoints of a rename and deleted paths remain inputs. Mixed scopes execute
their union, and an unknown path cannot hide beside a recognized production edit.
Tool behavior commands are selected by validation_policy.json; an unmapped tool
or unknown scope reports NOT_RUN as failure. Full builds both Qiewer and the
existing validation aggregate before non-soak CTest. Installer scope invokes
the effective-source checks and actual formal Inno compilation; missing compiler
or package inputs cannot be reported as completed validation.

Native recycle capability is projected from OperationGate into delete commands
and settings, preserving the persisted preference. Manual deletion reviews changed
or unknown source versions before dirty/tool/OCR/save/task effects. Execution uses
standard original-path Shell semantics with version preflight and PreDeleteItem,
without claiming atomic physical-object binding. Split keeps its separately
authorized checkpoint-backed removal. Source retention and successful output
publication are reported independently; real-system acceptance is separate from
controlled tests and requires AGENTS.md system-operation authorization.

`tools/validation_policy.json` remains the machine authority for validation
classification and soak scope; `tools/run_validation.ps1` is the execution entry.
During development and local commits, `Auto` runs G0 once and selects production
build/test consumers from a refreshed CMake File API codemodel and the configured
CTest inventory. `tools/validation_scope.py` is a read-only selection helper for
the existing entry point, not another validation authority. Current literal
includes (including generated headers) and reverse link/dependency edges cover
shared consumers without relying on stale object depfiles. The main application
is still incrementally built, together with the selected test targets.

Literal Python source readers follow their read/import dependencies. Audited
computed readers can declare their inputs in the policy's source_check_inputs;
other computed source checks are retained conservatively and named in the output.
Broad build/resource inputs, unresolved active macro includes, uncovered candidate
files or production without an identifiable native test consumer explain a Full
fallback. Do not infer independence from filenames or report a targeted PASS as
a complete-suite PASS. Test selection uses exact names, excludes soak and rejects
zero tests. Submitting a local commit alone does not require Full; explicit Full,
the existing complete PR CI and formal release requirements remain in force.
Review and reuse already confirmed results only while their source, dependency,
configuration and test inputs remain unchanged; this adds no persistent PASS
cache, hash, baseline or gate.

Auto reports affected soak scope for later acceptance; it never starts the long
test, including when `-ForceSoak` is supplied. `Full` continues to exclude `soak`.

Once the relevant implementation is complete and its build/fast tests pass,
acceptance or formal release invokes `-Mode Soak -BuildDir <candidate-build>`.
A matching PASS is reused; changed scope or missing valid evidence requires the
full long test. Explicit long-running diagnosis uses `-Mode Soak`; add
`-ForceSoak` to rerun despite matching evidence. The release build retains this
check before packaging, unless its caller defers it to the final acceptance step.

Scope follows worker, rendering, loading, transport and shared resource
dependencies plus the soak test itself, rather than the whole AdvancedPreview
directory. Unrelated tests, demos and documentation do not invalidate evidence.
Shared HDR/2D loaders remain covered because the 3D worker also uses them for
textures and environments; a filename cannot prove a change is 2D-only.
The existing 15-minute duration and resource-growth assertions are unchanged.

Shared execution helpers such as `AcquireCancellableLock` carry no business
state. A cancelled acquisition skips new business work but must not bypass the
caller's terminal, lease, mailbox or file-transaction cleanup. Bounded retry
centralization does not establish a scheduler or demonstrate reduced CPU wakeups.
Thumbnail synchronization remains a typed ViewerApp owner boundary with the
transitional same-lock protection rules in the resource/ownership authorities.

## Dependency status

PDFium preparation and local-cache import validate the upstream archive digest
and the extracted DLL digest recorded by that verified installation in the
existing REVISION.txt. This derived DLL value addresses the reproduced case
where DLL bytes changed while the version marker remained intact; Git and a
version string cannot identify those runtime bytes. Invalid/legacy cache
evidence fails explicitly rather than being silently blessed or overwritten.
OpenCV preparation always passes the existing pinned archive check before
extraction; both Windows workflows reuse that preparation rather than accepting
a tree solely because OpenCVConfig.cmake exists. These checks add no dependency
version authority or automatic upgrade.

Settings search is a read-only projection of existing native captions, nearby
labels, sections, tooltips and shortcut definitions. It never indexes live
credential/path inputs or writes settings while typing. Match selection uses
the existing page, scroll and focus paths. Clearing search retires results
without resetting configuration; default restoration retains the existing
shortcut-group operation and its single default definition.

Adopted/current:

- existing LibRaw/OpenCV/libjpeg/TinyEXR and module dependencies already in the product;
- WinRT `Windows.Data.Pdf` for ordinary PDF;
- PDFium runtime only inside AI Element Edit semantics;
- optional CUDA RawCore production accelerator with CPU fallback.

Not current hard production architecture unless a later independent Gate changes it:

- OpenImageIO LargeRaster backend;
- PhotoshopAPI PSD backend;
- Clipper2;
- OpenColorIO as Qiewer color authority;
- Poppler/Skia/lib2geom/Vello/HarfBuzz/FreeType as default replacements.

## Before modifying Runtime / Cache / Surface / Document / Color / Worker

Read the corresponding current document first, identify the row in `QIEWER_OWNERSHIP_MATRIX.md`, and state in the PR which existing owner remains authoritative. If you cannot do that without inventing another owner, stop the design and resolve the architecture first.

Save mode selection accepts only the explicit Copy or eligible Overwrite action.
System cancellation, unknown results and dialog failure cancel before save work
and never persist the default-overwrite checkbox. The compression comparison
button and summary show whether confirmation replaces the original, saves a
new file with the original retained, or saves a new file and then recycles the
original. The summary names the target of that action. Normal source retention
is a successful outcome. Publication, identity and recovery failures retain
their existing warnings.

Split success uses one nonmodal result notice with count, skipped blanks and
output directory; the existing Viewer context menu opens the last first slice
only on explicit selection through normal navigation protection. Notification
close/expiry never writes files, navigates or disposes of the source. Native PSD
export success uses its existing workspace status control; save-copy success
uses the existing host notification. Pre-execution effect/overwrite warnings
and failure/recovery messages remain with the native PSD owner.
