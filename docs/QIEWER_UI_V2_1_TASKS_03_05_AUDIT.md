# Qiewer UI v2.1 — Tasks 03–05 source audit

**Basis:** `Qiewer_UI_Execution_Spec_v2.1`, the original 4.5.201 source audit, and the non-PSD cumulative UI patch rebased onto `main` at `89d975796ebec5262aa534913a4aedc69a25d4ee`. This record covers tasks 03–05 only. The final cumulative non-PSD candidate also modifies `external/AiElementEdit` implementation and tests (task 24); PSD/PSB-specific changes are excluded. Source PASS here does not establish GUI acceptance.

**Scope:** Task 03 (ordinary viewing / thumbnail wall / file browsing), Task 04 (toolbar matrix A), Task 05 (toolbar matrix B). This audit checks the real command owners and their current capability gates. The concept images are treated as visual references, not as permission to invent commands.

## 03 — Ordinary viewing, thumbnail wall, and file browsing

| Requirement | Implementation inspected | Result |
|---|---|---|
| Image remains the dominant canvas; toolbar is a floating surface and does not reserve a permanent strip of image pixels | `ImageCanvasRect`, `DrawToolbarBackground`, `ImageFitViewportRect`, `ImagePresentationInvalidationRect` | PASS |
| Preserve normal-view metadata HUD, format badge, and zoom-lock anchor | `DrawCurrentImageInfo`, `DrawFileInfoCard`, `DrawNormalViewLockPill` | PASS |
| Metadata HUD and zoom-lock pill do not overlap in narrow windows | `DrawFileInfoCard` now calls `KeepMetadataHudClearOfPersistentOverlays(..., true)` after the lock pill has published its current rectangle | PASS — collision correction included |
| Folder tree, favorites, recent folders, path/breadcrumb, search, filter, sort, item count, size display, and scrolling share the existing browser chrome | `BuildNormalThumbnailBrowserChromeLayout`, `DrawThumbnailBrowserChrome`, `HandleThumbnailBrowserClick`, `HandleThumbnailBrowserWheel`, `FolderBrowseRuntime` | PASS |
| Empty-folder and empty-filter states remain explicit and recoverable | `DrawThumbnailBrowserGrid`, `ThumbnailEmptyFilterOrSearchActive`, empty-state clear hit target | PASS |
| Card default/hover/current/multi-select/focus states | `DrawThumbnailBrowserGrid`, `normalThumbnailSelection_`, `normalThumbnailFocusedItem_`, `hoverItem` | PASS |
| Drag state | Normal browser uses the existing marquee-selection drag; Compare candidate strip has a real drag-source state | PASS — existing behavior retained |
| Drop-target state | `CompareCandidateStrip` renders `isDropTarget` / target cell and pane feedback; normal folder cards are not file-drop destinations and no new drop action was invented | PASS — target state remains on its existing owner |
| Missing-source state | Existing prefetch owner now tracks path/epoch-scoped missing state. The existing thumbnail metadata worker checks file attributes off the paint path, including when a cached thumbnail would otherwise bypass decode; the grid renders a missing placeholder or a small missing badge over a cached preview | PASS — missing is distinct from decode failure |
| Loading and decode-failure states | Shared placeholder path and `DrawThumbnailLoadFailurePlaceholder`; missing is checked before generic failure | PASS |
| Failed thumbnail retry remains bounded and recoverable | `ImageCacheRuntime::RecordPrefetchFailure`, retry policy, `ResetThumbnailPrefetchFailuresForNewBrowserSession` | PASS — retry ownership unchanged |
| H key hides/shows image details and survives restart | `settings_.fileDetailsHidden`, `CurrentFileDetailsHidden`, settings load/save path | PASS |
| Sidebar expand/collapse has its own saved preference and does not reuse H | `settings_.thumbnailSidebarExpanded`, `SetThumbnailSidebarExpanded` | PASS |
| Fit / actual-size / zoom / pan behavior remains on the existing viewport path | `ToggleFitAndActual`, `StartSmoothZoom`, `ApplyWheelZoomPanAndAnchor`, viewer interaction contracts | PASS |
| Directory navigation, filter/sort, empty folder, Explorer drag/drop, and browser reopen/retry retain existing owners | `QueueThumbnailDirectoryScan`, `FolderBrowseRuntime`, `HandleOleDrop`, `HandleDropFiles`, existing browse/input contracts | PASS |
| Small thumbnail aspect ratio is preserved; image pixels are not tinted to communicate card state | `DrawThumbnailBrowserGrid` scale-to-fit path; state is drawn on the card chrome/badge only | PASS |

The new missing marker is presentation metadata inside the existing image-cache/prefetch authority. Filesystem probing is done by workers; the paint path only reads the already-published marker.

## 04 — Toolbar matrix A: eight common layouts

The matrix was checked against both `BuildToolbarPresentationSpec()` (command visibility/enabled/checked projection) and `LayoutToolbarButtons()` (actual HWND placement). Existing command IDs and command handlers were retained.

| Mode | Existing command set / state owner checked | Result |
|---|---|---|
| Normal | Settings, Sequence, Advanced Preview, Previous/Next, Rotate Left/Right, Thumbnail List, Save, Operations, Auto Optimize. Navigation/mutation/commit/busy gates remain separate. | PASS |
| Compare | Exit, five layout choices, Sync, Follow, Thumbnail List, Candidate Strip. Layout/picker controls are disabled during automatic transfer. | PASS — fixed missing `kButtonThumbnailList` projection; it was visible in Compare layout but previously inherited stale enabled/checked state from the prior workspace |
| PDF Reading | Previous/Next, Spread, Search, OCR, Export; page edit, page total, zoom ratio, and search sub-controls retain their native field/control owner. | PASS |
| PDF Page Selection | Select All/None/Invert, Cancel, Export All/Selected, Send to Photoshop, Send Selected; status and upper selection panel remain separate from the bottom action row. | PASS |
| Advanced Preview | Model, PBR, and HDR360 use distinct existing command sets. Model remains standalone; PBR/HDR retain their own Exit/Open and profile controls. | PASS |
| Sequence | Settings, Sequence, Open, Previous, Play, Next, Loop; frame/FPS fields remain native controls and navigation stays frame-count/busy gated. | PASS |
| Chroma | Exit, Global/Local, Add/Subtract, Cancel/Apply Sample, Parameters, background choice, Finish; pending sample and busy gates preserved. | PASS |
| Full Editor | Tool rail, Exit/Save/Save Copy/Undo/Redo/Inspector/History/Fit and active-tool-specific inspector actions; mutation/commit gates preserved. | PASS |

## 05 — Toolbar matrix B: eight lightweight/task layouts

| Mode | Existing command set / state owner checked | Result |
|---|---|---|
| QuickOverlay | No main toolbar row or Full Editor promotion; one-shot overlay/session owns its cancel/save semantics. | PASS |
| QuickEdit | External editor owns its footer when present; host Exit appears only when the external editor does not own that footer. | PASS |
| OCR | Main toolbar is suppressed; OCR split owns its copy/search/close-or-cancel command strip and progress/result presentation. | PASS |
| Compression | Cancel, Copy, Save; all three remain disabled while compression is busy. Quality remains the existing task control, not a fabricated toolbar command. | PASS |
| Split | Long/Wide/Grid, Undo, conditional Redetect, Cancel, Confirm; row/column fields and export geometry gates retained. | PASS |
| Collage | Smart/Grid/Long/Wide, Grid Ratio, conditional Variant, Reorder, Auto Size, Add, Gap, Background, Undo, Cancel, Export; output dimensions and item-count gates retained. | PASS |
| Redact | Quick Redact retains Exit, Fill, Rectangle, Lasso, Brush, Confirm. Eraser/Move/Delete remain Full Editor annotation actions and are only enabled under the existing selected-object/point-mapping gate; they were not incorrectly enabled in Quick Redact. | PASS |
| Crop | Open, aspect menu/lock, width/height fields, Cancel, Confirm; the existing quick-crop command set is preserved. No unsupported flip command was invented from the concept image. | PASS |

`PdfPageSelection` is intentionally not treated as the narrow two-row PDF Reading toolbar: its upper selection controls live in `PdfSelectionOptionPanelRect`, while the bottom action row uses the ordinary toolbar panel. `PdfToolbarUsesTwoRows()` only expands PDF Reading on narrow clients.

## Changes made while completing 03–05

1. Added Compare's visible Thumbnail List button to its own toolbar capability projection, including its transfer lock and checked state.
2. Added a distinct missing-file card state using the existing prefetch/cache owner and the existing asynchronous thumbnail metadata probe. It handles both uncached and cached-thumbnail cases without filesystem I/O in paint.
3. Made the normal image metadata HUD avoid the zoom-lock pill when the viewport is too narrow for both anchors.
4. Expanded `test_toolbar_layout.cpp` to include all 16 `ToolbarLayoutMode` values, four client widths (360/480/640/1280 DIP), and five DPI scales (100/125/150/175/200%). Added per-mode row-height/width profile assertions, including collapsed/expanded PDF Reading.
5. Added `test_toolbar_mode_census_contract.py` and wired it into the `viewer_ui` contract suite and validation policy. It checks all 16 mode projections, separate OCR/QuickEdit owners, the Compare picker projection, and geometry-test coverage.
6. Added `QiewerImageCacheMissingMarkerTests` as a focused C++ lifecycle test and registered it in CMake/validation policy. This makes missing-versus-decode-failure and epoch retirement independently testable without invoking the Windows-only full cache test executable.

## Verification record

### Passed in this Linux environment

- `tools/test_thumbnail_browser_ui_revision_contract.py`
- `tools/test_toolbar_mode_census_contract.py`
- `tools/test_ui_interaction_contract.py`
- `tools/test_ui_state_cleanup_regression_contract.py`
- `tools/test_standalone_viewer_navigation_contract.py`
- `tools/test_thumbnail_toolbar_model_isolation_contract.py`
- `tools/test_thumbnail_badge_aspect_ratio_contract.py`
- `tools/test_thumbnail_type_overlay_suppression_contract.py`
- `tools/test_open_explorer_thumbnail_refresh_contract.py`
- `tools/test_cmyk_thumbnail_fix_contract.py`
- `tools/run_contract_suite.py --suite compare_split` — 6 scripts passed
- `tools/run_contract_suite.py --suite pdf_ai` — 9 scripts passed
- `tools/tests/test_image_cache_missing_marker.cpp` compiled with g++ C++17 (`-Wall -Wextra -Wpedantic -Werror`) and executed — passed
- `tools/test_release_validation_target_coverage.py` — passed (Windows-only cleanup behaviors explicitly skipped)
- `git diff --check` with `core.whitespace=cr-at-eol` — passed
- `tools/validation_policy.json` JSON parse — passed

### Environment-limited / not a pass

- `viewer_ui` suite: 15/16 scripts passed. `test_async_navigation_contract.py` cannot pass on this Linux host because its Win32 `INPUT` ABI self-test observes 56 bytes instead of the Windows x64 40-byte layout. This is a host ABI limitation, not a Qiewer runtime test result.
- `thumbnail` suite: 11/12 scripts passed. `test_all_supported_thumbnail_takeover_contract.py` requires PowerShell for its fake-registry Shell behavior test; PowerShell is not installed here.
- `validate_source_contract_impl.py` stops in its installer upgrade guard because it reads the wrapper `installer/Qiewer.iss` as though it contained the body from `installer/Qiewer_core.iss`. That guard is stale relative to the current wrapper/core installer split and is outside Tasks 03–05.
- Native MSVC Release build, Win32 C++ test executables, actual window interaction, Explorer drag/drop, and real 100–200% DPI screenshot acceptance were not run in this Linux environment.

**Conclusion:** Tasks 03–05 have been completed and source/contract checked in the available environment. Windows-native build and live GUI acceptance remain explicitly unverified; no PASS is claimed for those steps.

## Executable command inventory (rechecked against the current source)

The lists below are the actual `add(commandId, enabled, checked)` projection in `BuildToolbarPresentationSpec()`. They are not inferred from the concept labels. `LayoutToolbarButtons()` is separately checked for the visual placement order; native edit fields and owner-owned sub-panels are called out where they are not command IDs.

| Mode | Projected command IDs / conditional branches |
|---|---|
| Normal | `kButtonSettings`, `kButtonSequence`, `kButtonAdvancedPreview`, `kButtonPrevious`, `kButtonNext`, `kButtonRotateLeft`, `kButtonRotateRight`, `kButtonThumbnailList`, `kButtonSave`, `kButtonOperations`, `kButtonAutoOptimize`. |
| Compare | `kButtonCompareExit`, `kCompareLayoutSingleFlip`, `kCompareLayoutTwoVertical`, `kCompareLayoutTwoHorizontal`, `kCompareLayoutThreeColumns`, `kCompareLayoutFourGrid`, `kButtonCompareSync`, `kButtonCompareFollow`, `kButtonThumbnailList`, `kButtonCompareCandidateStrip`. |
| PDF Reading | `kPdfPreviousPage`, `kPdfNextPage`, `kPdfSpread`, `kPdfSearch`, `kPdfOcr`, `kPdfExport`. Native page edit/total and zoom-ratio controls stay in the same row or the existing two-row responsive layout; search edit/go/close remain a separate search panel. |
| PDF Page Selection | `kPdfSelectAll`, `kPdfSelectNone`, `kPdfSelectInvert`, `kPdfSelectionCancel`, `kPdfExportAll`, `kPdfExportCustom`, `kPdfSendPhotoshop`, `kPdfSelectionSend`. Selection status and the top selection controls remain in `PdfSelectionOptionPanelRect()`. |
| Advanced Preview — Model | `kButtonPreviewFit`, `kButtonPreviewReset`, `kButtonPreviewEnvironment`, `kButtonPreviewWireframe`, `kButtonPreviewMaterial`. Model is a standalone viewer, so no invented Exit/Open commands. |
| Advanced Preview — PBR | `kButtonPreviewExit`, `kButtonPreviewOpen`, `kButtonPreviewSphere`, `kButtonPreviewPlane`, `kButtonPreviewCube`, `kButtonPreviewCylinder`, `kButtonPreviewPbrControls`, `kButtonPreviewFit`, `kButtonPreviewReset`, `kButtonPreviewEnvironment`. |
| Advanced Preview — HDR360 | `kButtonPreviewExit`, `kButtonPreviewOpen`, `kButtonPreviewToggle360`, `kButtonPreviewReset`. |
| Sequence | `kButtonSettings`, `kButtonSequence`, `kButtonOpen`, `kButtonPrevious`, `kButtonSequencePlay`, `kButtonNext`, `kButtonSequenceLoop`. Frame/FPS edits, totals and labels are native controls. |
| Chroma | `kButtonChromaExit`, `kButtonChromaGlobal`, `kButtonChromaLocal`, `kButtonChromaAdd`, `kButtonChromaSubtract`, `kButtonChromaCancelSample`, `kButtonChromaApplySample`, `kButtonChromaParameters`, `kButtonChromaBackgroundTransparent`, `kButtonChromaBackgroundColor`, `kButtonChromaFinish`. Parameter scrub labels/edits and swatch remain native controls. |
| Full Editor — common | `kEditorToolAutoOptimize`, `kEditorToolColor`, `kEditorToolCrop`, `kEditorToolMask`, `kEditorToolAnnotation`, `kEditorExit`, `kEditorSave`, `kEditorSaveCopy`, `kEditorUndo`, `kEditorRedo`, `kEditorInspector`, `kEditorHistory`, `kEditorFit`. |
| Full Editor — Auto Optimize | `kEditorAutoToggle`, `kEditorAutoReset` only while Auto Optimize is the active tool; reset additionally requires the enabled/eligible state. |
| Full Editor — Color | `kEditorColorInvert`, `kEditorColorReset` only while Color Adjustment is the active tool. |
| Full Editor — Crop/Transform | Crop/Fixed Size/Expand tabs; aspect menu/lock; horizontal/vertical flip; crop reset/clear/cancel/confirm; unit/preset/swap; resize lock and fit modes; expand background choices; Apply. All remain gated by the current mutation/session owner. |
| Full Editor — Mask | `kButtonChromaGlobal`, `kButtonChromaLocal`, `kButtonChromaAdd`, `kButtonChromaSubtract`, transparent/color background, and `kEditorMaskReset`; busy and restore gates remain in place. |
| Full Editor — Annotation | `kButtonRedactBrush`, `kButtonRedactRect`, `kButtonRedactLasso`, `kEditorAnnotationEraser`, `kEditorAnnotationMove`, `kEditorAnnotationDeleteLast`, `kButtonRedactFill`; eraser/move/delete are gated by existing erasable-object and point-mapping checks. |
| QuickOverlay | No main-toolbar command IDs. Quick Crop keeps its existing one-shot hint, aspect/size feedback and edit-session cancel/save owner. |
| QuickEdit | `kEditorExit` only when the external editor does not own the footer. |
| OCR | No duplicate main-toolbar command IDs. Copy/search/close-or-cancel remain owned by `OcrOverlay`. |
| Compression | `kButtonCompressionCancel`, `kButtonCompressionCopy`, `kButtonCompressionSave`; all disabled while compression is busy. |
| Split | `kButtonSplitLong`, `kButtonSplitWide`, `kButtonSplitGrid`, `kButtonSplitUndo`, conditional `kButtonSplitRedetect`, `kButtonSplitCancel`, `kButtonSplitConfirm`. Row/column edits are native controls. |
| Collage | `kButtonCollageSmart`, `kButtonCollageGrid`, `kButtonCollageLong`, `kButtonCollageWide`, `kButtonCollageGridRatio`, conditional `kButtonCollageVariant`, `kButtonCollageReorder`, `kButtonCollageSizeAuto`, `kButtonCollageAdd`, `kButtonCollageGap`, `kButtonCollageBackground`, `kButtonCollageUndo`, `kButtonCollageCancel`, `kButtonCollageExport`. Output dimensions and grid rows/columns are native edits. |
| Quick Redact | `kButtonRedactExit`, `kButtonRedactFill`, `kButtonRedactRect`, `kButtonRedactLasso`, `kButtonRedactBrush`, `kButtonRedactConfirm`. Brush-size slider/edit appear only in Brush mode. The shared eraser HWND is a Full Editor annotation action, not an enabled Quick Redact command. |
| Quick Crop | `kButtonOpen`, `kButtonCropAspectMenu`, `kButtonCropAspectLock`, `kButtonCustomCropCancel`, `kButtonCustomCropConfirm`. Width/height are native edits; Confirm remains selection-gated. |

### Toolbar rendering and interaction census

- All 135 unique command IDs projected across the 16 modes were rechecked against the `DrawOwnerButton()` recognized-ID set (including its numeric ID ranges) and against a real command-handler `case`/equality route. No projected ID is missing either route.
- All Lucide icon names used by `DrawToolbarGlyph()` resolve in the checked-in `third_party/lucide_icons/paths.inc` source package. The main toolbar remains 22 DIP with 1.8 stroke, a 4x raster backing surface, a 128-entry bounded cache, and cache release on the existing DPI/theme lifecycle.
- The owner-draw path still distinguishes disabled, pressed, hover, checked/active, and keyboard-focus states. Ordinary Normal glyphs have no permanent individual border at rest; active/hover/press paint the surface.
- Baseline comparison: all 15 unchanged mode projections match the original 4.5.201 source; Compare has one deliberate addition, `kButtonThumbnailList`, because the button was already placed/visible there but its enabled/checked state was not included in the Compare projection. No original command ID was removed. The diff contains no removed `place()`/`show()` calls.
- Actual placement order is checked independently from state projection: Normal, Compare, PDF Reading/Page Selection, Advanced Preview, Sequence, Chroma, Full Editor, Compression, Split, Collage, Redact, and Crop rows retain the source `place()`/row-vector order. OCR/QuickEdit/QuickOverlay remain under their separate native owners.

## Final recheck delta

In addition to the earlier source changes, the thumbnail availability worker now keeps the last accepted missing/present marker until a new worker result is committed. If `ThreadPool::Submit` rejects a batch during shutdown, the UI in-flight latch and queued path keys are rolled back so the paths are not permanently stuck. The thumbnail contract now asserts both behaviors.

The toolbar census contract now also checks all 135 projected IDs against owner-draw recognition and command routing, verifies that mapped Lucide names exist in the checked-in SVG-derived path package, and asserts actual layout order across Normal, Compare, PDF, Advanced Preview, Sequence, Chroma, Full Editor, Compression, Split, Collage, Redact and Crop. This closes the earlier gap where the old census test only checked that mode names and selected command tokens were present.
