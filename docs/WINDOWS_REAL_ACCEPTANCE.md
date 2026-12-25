# Qiewer Final Windows Real-Machine Acceptance

This is the final manual/system-integration Gate. It is deliberately separate from MSVC Build, Source Validation and CTest.

Status: **Current manual/system-integration acceptance contract**

This document is the current real-machine acceptance contract for host-state, installed-shell and visual/manual behavior that automation does not replace.

## Safety boundary

- Run ordinary application tests from the normal built/installed package.
- Do not treat a development DLL loaded by an isolated probe as Explorer acceptance.
- Do not restart or kill `explorer.exe` as part of validation.
- Do not run `regsvr32`, `DllRegisterServer` or `DllUnregisterServer` against development outputs.
- Registry / HKCR / HKLM / Program Files integration is performed only through the intended installer/application path and only with explicit authorization.
- Record failures with source file, exact user action, visible result and whether the issue reproduces after a clean relaunch.

## Local test inputs

Use `%USERPROFILE%\Desktop\testfile` for reusable local samples. Keep one
source copy there and add a new input when the corpus lacks a required case.
The format-loading, RAW/JPEG and local user-corpus tools resolve their
named real samples there. The manual PSD/PSB export probe uses its Desktop
fixtures when no explicit paths are given. The in-app export probe accepts
`--real-psd`, `--real-psb`, `--real-ai`, `--real-raw` and
`--real-cmyk-psd` without a path to select the corresponding local sample.

Tools that exercise saves or need an isolated viewer directory stage their
inputs in the project's ignored output directories. Clean up those run
copies after retaining any needed result. Required clean-checkout regression
fixtures remain tracked in `tools/test_assets/` or the owning module.

## A. Core viewer

- Open JPEG/PNG/WebP/TIFF and other ordinary supported raster images.
- Opening/reopening a folder containing old Undo copies, unknown diagnostics or an occupied original must stay quiet while retaining the recovery-menu entries. A verified interrupted journal with a missing original may name that file and offer the explicit recovery entry point; unchanged records must not repeat during refresh.
- Previous/next navigation at normal speed and rapid repeated switching.
- Fit, 100%, wheel zoom, pan, rotate/flip and save paths.
- Verify no old image flashes over a newer navigation result.
- Verify no stuck loading/busy state after rapid switching.
- Hold Left/Right continuously: the last complete frame must remain until a replacement is ready; no temporary shrink/black field is allowed.
- During the held-key burst, visible image/thumbnail frames must continue changing; releasing the key must promote the final target to its normal settled quality.
- Direct 2D jumps from the F thumbnail browser and Home/End must use the same current-target FastView authority as Previous/Next; they must not bypass into a separate foreground-only navigation path.
- Once a current target FastView/proxy/draft is visible, every later same-target quality replacement (foreground promotion, native/detail upgrade, RAW full result) must wait for 400 ms of stable zoom/pan/viewport state before atomic replacement. Wheel messages extend a separate 400 ms interaction leeway even after animation stops; test detents 250 ms apart and pause/resume during GPU staging. During the replacement only clarity may change; scale, visual center and pan anchor must not jump.
- With a RAW full/native decode in flight or already ready-but-pending, exercise Fit, 100%, wheel zoom, pan and ordinary resize. These view-only actions must not restart RAW decoding or demote an already-native frame; they only reset the 400 ms presentation window.
- Rapid `A -> BIG -> C` input must never leave BIG's obsolete decode in control of C's first presentation. A stale BIG result cannot commit, and C must not wait behind an obsolete target indefinitely.
- Warm-cache mixed-frame probe: leave an ordinary image idle long enough for adjacent prefetch/detail work to settle, then issue one Previous/Next action. Repeat the bounded 120-iteration task probe and confirm no frame contains retained pixels from the old source in one region and the new source in another.
- When verbose diagnostics are enabled, correlate `NAV_INPUT` → `NAV_REQUEST`/`NAV_CACHE` → `NAV_COMMIT` → full `NAV_PRESENT`; the first present of a new presentation epoch must be full-client.

## B. RAW / HDR / EXR

- Open representative real RAW files.
- Open real HDR and EXR samples.
- Verify preview, color, fit/zoom and navigation behavior.
- Verify leaving the file or closing the app does not leave background work/processes alive.
- Execute the exact corpus contract in `docs/RAW_VISUAL_CORPUS.md`: embedded-preview CR2, full-developed CR2, a second camera model, abnormal/truncated-metadata CR2, Bayer DNG, Linear DNG, Adobe DNG Converter output, DNG matrix/profile variety, RAF main-canvas provenance, and ARW colour/orientation reference coverage.
- Capture `RAW_VISUAL` and `RAW_METADATA` diagnostics for the accepted samples. A non-black/chromatic statistic is only triage evidence; visually compare content/color to a trusted Camera Raw/LibRaw reference before closing a color-correctness issue.
- RAF main-canvas provenance: verify no Shell/Explorer format badge appears at any normal-view zoom; Explorer/F-mode badge behavior is evaluated separately.
- The handoff controller writes `RAW_VISUAL_ORACLE_REQUEST.json`; `RAW_VISUAL_ORACLE_RESULT.json` must satisfy that exact Candidate-bound request before `MACHINE_PASS` is allowed.

## C. Animated / sequence

- GIF/APNG playback.
- Sequence entry/exit, play/pause, frame navigation, FPS control and loop behavior.
- Rapidly leave/re-enter a sequence and verify stale frames do not overwrite the current view.

## D. Compare

- Enter/exit Compare with 2, 3 and 4 panes.
- Drop/open/replace pane content.
- Active pane, sync operations, follow-navigation, pan/zoom and fit/actual-size.
- Rapid pane replacement while detail upgrade is running.
- Verify no stale pane result, duplicated load path or stuck worker/busy state.

## E. PDF

- Open multi-page PDF and page navigation.
- Wheel behavior and Ctrl+wheel zoom where applicable.
- Page-selection/gallery entry/exit, selection operations and scrolling.
- PDF text search/OCR integration.
- Export selected/all pages and Photoshop send paths.
- Rapid page changes/search close/gallery close while background work is active; verify stale results are ignored.
- Finish a page-rail scrub, lose capture/focus, and leave PDF while scrubbing; verify the pointer owner retires and subsequent mouse movement cannot continue the old scrub. Keep the normal minimum-window constraint when testing narrow/DPI layouts.

## F. Normal raster edit workspace

- Enter/exit edit workspace repeatedly.
- Auto optimize, color adjustment, crop/scale, mask and annotation tools.
- Undo/redo/history navigation.
- Save, save copy and exit-after-save behavior.
- Trigger a new recipe preview before a previous preview completes; verify only the current result commits.
- Close the app during preview/save and verify worker cleanup.
- Enter and exit Edit repeatedly with UI animations enabled: artwork interpolates between its retained browse rectangle and editor Fit with cubic ease-out. Exit reverses entry; no late preparation may replace the exit frame. Rail buttons appear with their panel.
- Move over each visible Compare pane without clicking: pane-local shortcuts target the hovered pane; captured drag keeps its existing owner, and synchronized operations retain their explicit policy.
- In Split mode, type multi-digit row/column counts, collapse/reveal the toolbar, and Delete a hovered cut boundary. Native text Delete remains text editing and revealed inputs retain an opaque background.
- Hold `D` in Edit or Compare: show the black-to-white difference heatmap and restore the image on key-up.
- Press `H` in browse or compare to hide or restore the format label and file information. Enter thumbnails, toggle the folder sidebar with its edge arrow, then return to the photo. Reopen Qiewer and check that both choices were saved independently.
- Press `C` while browsing a raster image: enter lightweight crop without Full rail, Inspector, History or bottom toolbar; preserve the browse camera and create no initial crop box. Enter without a selection does not save. Confirm retains 1x crop and the existing OneShot commit.
- In Full Editor, lock the crop to 1:1 on a landscape image and type a width larger than the image height. The crop stays square and both fields show the fitted size. Repeat with a portrait image and an oversized height.
- From normal browse with unsaved edits, open the disk conversion dialog and verify the source notice explains that it reads the saved file. In compression comparison, verify the confirmation label and destination match the three original-file outcomes.
- Enter Quick C with same-source dirty edits, then Escape: unconfirmed crop is cancelled, and save/discard/cancel confirmation protects the existing Session. Cancelling exit must preserve its prior edits/history and Quick presentation.
- Press `O` while browsing JPEG/PNG: it must not launch optimization or create a quick-edit session. Full editor Auto Optimize retains its existing admission, analysis, preview and save behavior.
- Open Full explicitly or promote Quick: preserve source/history, lazily create Full controls, reject promotion during save/commit, and test Ctrl+Z during OneShot. No second commit or Session Undo may consume the same key.
- Exercise the continuous fixed frame (56 DIP left rail, 320 DIP right Inspector, no footer) at 100/150/200% DPI, narrow and low windows. The two full-height sides touch the client edges; the central image opening remains stable across tool/content changes. Fit uses that opening; 100%/custom zoom/pan must not jump. Scrolled-out controls must not retain focus or input; History/original/difference and every original tool option remain reachable.
- Press `Ctrl+H`: toggle all edit effects off for original inspection; press again to restore the exact edited preview without changing history/dirty state.

## G. PSD Quick Edit / AI Element Edit

- Open real PSD/PSB samples in PSD Quick Edit.
- Open real AI samples in AI Element Edit.
- Verify editor chrome/layout consistency, actual button hover, shared icon scale, fit/content actions, render visibility and animated return to viewer. The CMYK PSB editor must display the real merged composite instead of its embedded thumbnail.
- Verify raster/PSD/PSB/AI entry shrinks the retained browse rectangle into editor Fit with ease-out; animation-disabled entry settles immediately.
- Verify the fixed left icon rail and right Inspector leave a full-height central opening, with no bottom footer; grouped native menus retain file/edit/view commands.
- Verify history is initially present at the Inspector bottom, divider dragging changes its height, and header collapse preserves document/history state.
- With committed edits and with focus inside native fields/buttons, verify Esc/close warns about unsaved work and Cancel retains the workspace; IME composition retains its own Esc handling.
- Exercise AI's pending-color Esc sequence from `QIEWER_DEVELOPMENT_RULES.md` through the parent, color Edit and native Combo dropdown/list. Verify restoration without a history step or workspace close, including after the debounce interval; then verify subsequent Esc uses the existing close policy. Test a real IME candidate window separately from synthetic composition messages.
- Verify PSD Layers/properties upper/lower Inspector, pending text confirmation, image name/instance information and property scrolling. Compact menus must retain render-as-image-and-edit and container actions alongside original/copy save and export.
- Verify AI page navigation, Single Color/Color Cluster, scrollable properties and 1x/2x/4x export scale remain reachable. Indexing/count text observes the current page's adopted snapshot and cannot claim complete indexing from selection count.
- Repeat enter/exit and resize/DPI changes; check for blank canvas, stale child windows, residual controls or crashes.

### PSD Quick Edit repair plan v1.1 — phase 7 acceptance matrix

Run the existing Windows validation entry in Auto mode for the affected PSD inputs; run `QiewerPsdQuickEditTests --core` and the registered PSD GUI test (`QiewerPsdQuickEditTests --gui`) on an interactive Windows desktop. Static checks are not substitutes for these runs. Record build/configuration, sample name and hash, OS/DPI/GPU/driver, exact steps, expected/actual result, log/screenshot and PASS/FAIL/NOT RUN for each row.

| Samples / action | Required observation |
| --- | --- |
| Ordinary RGB 8-bit PSD; slow or failed initial preview; close/reopen | Browse while model-ready; visual edits gated; only current session/revision admitted; failure and cancel never leave a permanent wait. |
| Ordinary image layers, overlapping layers and transparent edges | Drag, no-op click, Esc, lost capture, keyboard, slider, wheel, reset to original; one history entry per real operation, correct Dirty and no stale frame. During drag, wheel, keyboard nudge and scale-trackbar changes, verify the D2D overlay pauses before crossing a visible upper image/text layer, never paints over it, resumes after leaving its bounds, and retains the guard until exact settle; complex groups/effects/masks remain on the exact-worker path. |
| Mixed text and image edits; rapid Undo/Redo and repeated changes | Last accepted frame remains until exact result; new revision wins; no approximation silently published. |
| Dirty workspace with failed exact preview; cancel or discard close | Cancel retains workspace and outstanding work; explicit discard closes; failed preview cannot authorize save/export. |
| Chinese/English text, missing font, complex/vertical/warped text | Nonblocking font catalog, overflow after accepted result, protected text unchanged, reason visible. Verify text positioning in the restricted ordinary two-layer fixture; complex/Txt2 documents must explain the restriction. |
| 100+ layers, deep groups, duplicate names, locked layers | Quick/all filter, alias/search/canvas selection agree; filtering never alters source layer visibility or history. Reopen the same file version and confirm aliases/manual targets survive; after externally replacing the file verify old raw-index preferences are not applied. Confirm the app's own Save Original carries preferences to the confirmed new version and a configuration write failure does not alter PSD Dirty/history. |
| PSD/PSB, RGB/CMYK, differing depth, smart object, clipping, masks, effects | Compare export and saved/reopened layer data, merged composite and embedded thumbnail in Qiewer and Photoshop; unsupported operations must fail safely. |

Source review: QuickEdit visual saves supply native composite pixels to the serializer, which replaces merged RGB data and refreshes the embedded thumbnail before stage creation. Add raw/RLE RGB fixtures with auxiliary channels, a failed thumbnail encoder, and a negative layer count/transparent result refusal. Compare reopened native merged pixels with the accepted preview; decode the real WIC JPEG thumbnail and compare the appropriately downsampled composite within JPEG tolerance. Verify text translation independently with no-op click, Esc, capture loss, grouped arrows (including Shift), Undo/Redo, original glyph pixels, TySh tx/ty and reopened RGB equality. The worker-verified bounded text proxy enables Direct2D glyph feedback; measure actual pixels during drag, exact settle, device-loss/GDI fallback, and fail-closed original-composite mismatch. Verify the same core Document can retry after an encoder or occupied-stage failure and save a second translation without cumulative metadata or merged-plane drift. Real Photoshop visual parity and broader positioning support remain open; do not accept release readiness before real acceptance. Template mapping is the separate phase 5 milestone. Windows compilation, GPU measurements, real PSD/Photoshop comparison and the above GUI acceptance are NOT RUN in the source-only phase 6 review.

## H. OCR

- OCR on ordinary raster content.
- OCR workspace open/close/cancel.
- PDF OCR interaction where supported.
- Switch files while OCR is active and verify a late OCR result cannot update the new file.

## I. External Windows interaction

- Open files by Explorer double-click/association through the installed application.
- Drag files from Explorer into Qiewer.
- Launch with file path arguments and with a folder/browse context.

## J. Required local user-corpus browse acceptance

- Before reporting a local installed-package `MACHINE_PASS`, run `tools/test_installed_user_corpus_browse.py` against the installed `Qiewer.exe`.
- The required local corpora are defined by `tools/test_user_corpus_browse.py` (`REQUIRED_CORPORA`); every required corpus must be available and pass. Absolute machine paths are runner implementation/configuration detail and are not duplicated as Authority in this document.
- This is a local-machine acceptance step and must not be added to CI, ordinary builds, or Release scripts.
- `testfile` is a bounded six-format browse acceptance: raster, RAW, layered document, PDF, HDR/EXR, and one 3D model. The five browseable cases use a short browse sequence paced by the active Windows typematic settings; the 3D case uses toolbar-reveal observation and a foreground model-orbit drag, never arrow navigation. `皖南` is a two-case representative browse acceptance, not a repeated stress route.
- On cold model open with the toolbar visible, sample the canvas above and beside the toolbar before the first 3D frame. The loading background extends to the client edge. With the same model and window size, measure a sustained orbit input sequence and confirm the view continues to update during the drag and reaches its final position on release.
- Its evidence is foreground-window keyboard input where the current desktop permits it, otherwise explicitly labelled controlled key down/up input to the exact Qiewer window. It records a non-ML client-frame timeline, title-to-first-visible-frame latency, settle time, stale-prior-frame duration, client geometry, toolbar-band structure, process memory/handles/OS-thread count, and clean close. It does not claim semantic toolbar correctness, colour correctness, or preview/full-resolution decode-thread roles without an approved UI/runtime trace contract.
- Validate ordinary startup when another Qiewer instance exists if that path is supported.

## Isolated AI thumbnail evidence before Shell acceptance

Reuse the existing `QiewerThumbnailProviderProbe --isolated-render` host with the
current sibling `QiewerThumbnail.dll`. It loads `DllGetClassObject` directly and
must not register the development DLL or load it into Explorer. Build the probe
and Provider from the same candidate first. Supply a project-local authorized
real Illustrator sample and an output path inside `test_artifacts/`, for example:

```powershell
# Caller sets these to its candidate build and authorized local input/output.
& "$candidateBuild/QiewerThumbnailProviderProbe.exe" --isolated-render $aiSample $thumbnailOutput
```

Capture stdout with DLL path, stage HRESULTs (stream/class/initializer/thumbnail),
bitmap dimensions/BPP, WTS_ALPHATYPE and alpha/content statistics, plus the actual
BMP. Statistics only diagnose output; compare the image with a trusted source
reference to verify actual content and absence of a baked Ai label. Without a
trusted reference, record rendering as observed and visual correctness NOT RUN.
Missing input is NOT RUN, never a synthetic PASS. Record PDF-compatible and
native/non-PDF Illustrator inputs separately; ordinary PDF success cannot establish
native AI coverage. A private sample need not be checked in; provenance and local
use authorization do not imply redistribution permission.

`QIEWER_AI_EXPORT_SAMPLE` (editor selftest) and `QIEWER_AI_EXPORT_FIXTURE` (export
commit test) exercise separate export paths. Their synthetic/skip/observed results
are not Provider evidence. Synthetic isolated stress, real-sample isolated
rendering and the installed-package Explorer check below are distinct results.

## K. Explorer thumbnail / association integration

Only after installation through the intended package/integration path:

- Verify representative raster, PSD/PSB/AI, PDF, animated, EXR/HDR and model thumbnails as applicable.
- Verify format badge scale/aspect behavior at multiple Explorer icon sizes.
- Verify program overlay behavior follows the actual Windows default application and does not treat `OpenWithProgids` as the default.
- Verify Qiewer does not overwrite a non-empty third-party `TypeOverlay`.
- With Photoshop installed, verify a PSB whose real default is `Photoshop.PSBFile` receives an HKCU `SystemFileAssociations\\.psb\\TypeOverlay` when the value is missing/empty, the PSB command is missing, and the PSD real-default command resolves, after environment expansion and Windows command-line parsing, to an existing absolute non-directory `Photoshop.exe`; the value must equal that path plus `,1`.
- Verify malformed, ambiguous, missing, directory, or other-application commands do not derive a Photoshop PSB overlay; verify non-empty direct, SystemFileAssociations, and ProgID overlays remain unchanged.
- Change the PSB real default, disable thumbnail takeover, upgrade, and uninstall. Verify the derived value is restored only while it still equals Qiewer's saved `DerivedValue`, with the original value and registry type restored otherwise; a later external replacement remains untouched.
- The installed shell audit must explicitly report effective direct/SystemFileAssociations routes for `.hdr`, `.gif`, `.fbx`, `.glb`, `.gltf`, `.obj`, `.stl`, and the real-default-program `.pdf` TypeOverlay policy. Provider evidence includes the effective CLSID and installed versioned/hash filename identity.
- Verify install/upgrade/uninstall restoration rules on Qiewer-owned values.
- Default-app post-install GUI acceptance is **NOT RUN** for the current change;
  compiler, read-only CLI and simulated-selection tests do not substitute for it.
  Install selecting only EXR, then a mixed subset, and confirm the Finish page
  lists only formats not yet bound to the installed `Qiewer.exe` (via
  `ExecAsOriginalUser` + `--check-default-apps --write-pending`) and offers
  `ms-settings:defaultapps?registeredAppMachine=Qiewer` only when pending or
  failed formats remain (no standalone floating window or UI Automation runs).
  Repeat with all checked formats already bound (checkbox hidden, "all ready"
  summary shown), with no checkbox selected, and with silent install: the
  Settings launch option must not appear or run, and no unrelated format or
  other account's default may change. Verify `--check-default-apps` returns
  0/1/2/3 accurately and writes only `PENDING=`/`FAILED=` lines with
  `--write-pending` (stale ProgID/command or OpenWith alone must not count as
  ready).
- Through the installed selection verbs, verify an oversized complete selection returns promptly with the independent, non-activating 1.6-second toast (shared Viewer style, no caption or buttons) and starts no partial Viewer/conversion task. Verify normal multi-selection still arrives intact; an isolated DropTarget probe alone does not satisfy this installed-Explorer check.

## L. 4K / DPI / multi-display

- 100%, 125%, 150%, 175% and 200% DPI where practical.
- Move the window between monitors with different DPI.
- Check toolbar/layout, context panels, editor child windows, PDF gallery, Compare panes and D2D rendering.
- Verify no control clipping, stale coordinates, unexpected scaling or blank surfaces.

## M. Animation / state cleanup

- F/thumbnail-browser transition if enabled by the current product behavior.
- edit enter/exit transitions.
- PDF selection/page transitions.
- Compare mode transitions.
- Rapidly interrupt transitions with navigation, resize and mode changes; verify no residual overlays/controls.

## N. Shutdown / process cleanup

- Close during ordinary idle state.
- Close during image decode/prefetch.
- Close during Compare load/upgrade.
- Close during PDF page/search/export/Photoshop work.
- Close during edit recipe preview/save.
- Confirm Qiewer process exits and no Qiewer-owned worker/process remains unexpectedly alive.
- After rapid browse/edit/F activity stops, verbose `PIPELINE_STATE` snapshots must show queues/in-flight counts retiring toward their idle baseline; record foreground/upgrade/prefetch plus thumbnail queued/in-flight counts, logical decoder-context live count, UI/terminal/prefetch retired counters, working set, private bytes, process threads/handles and cache byte counters rather than calling growth a leak without correlated lifecycle evidence.

## Acceptance record

For each section record `PASS`, `FAIL`, or `NOT RUN`. A section is not PASS because a source contract or CTest passed. The final real-machine Gate is PASS only when all required sections are executed successfully on the intended Windows installation.
