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

## A. Core viewer

- Open JPEG/PNG/WebP/TIFF and other ordinary supported raster images.
- Previous/next navigation at normal speed and rapid repeated switching.
- Fit, 100%, wheel zoom, pan, rotate/flip and save paths.
- Verify no old image flashes over a newer navigation result.
- Verify no stuck loading/busy state after rapid switching.
- Hold Left/Right continuously: the last complete frame must remain until a replacement is ready; no temporary shrink/black field is allowed.
- During the held-key burst, visible image/thumbnail frames must continue changing; releasing the key must promote the final target to its normal settled quality.
- Direct 2D jumps from the F thumbnail browser and Home/End must use the same current-target FastView authority as Previous/Next; they must not bypass into a separate foreground-only navigation path.
- Once a current target FastView/proxy/draft is visible, every later same-target quality replacement (foreground promotion, native/detail upgrade, RAW full result) must wait for 200 ms of stable zoom/pan/viewport state before atomic replacement. During the replacement only clarity may change; scale, visual center and pan anchor must not jump.
- With a RAW full/native decode in flight or already ready-but-pending, exercise Fit, 100%, wheel zoom, pan and ordinary resize. These view-only actions must not restart RAW decoding or demote an already-native frame; they only reset the 200 ms presentation window.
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

## F. Normal raster edit workspace

- Enter/exit edit workspace repeatedly.
- Auto optimize, color adjustment, crop/scale, mask and annotation tools.
- Undo/redo/history navigation.
- Save, save copy and exit-after-save behavior.
- Trigger a new recipe preview before a previous preview completes; verify only the current result commits.
- Close the app during preview/save and verify worker cleanup.
- Enter Edit repeatedly with UI animations enabled: the left rail background and its five buttons must move as one visual; button text/icons must never precede the panel or pop in late.
- Hold `D` in Edit or Compare: show the black-to-white difference heatmap and restore the image on key-up.
- Press `H` in browse or compare: hide or restore the format label and file information; close and reopen Qiewer to confirm the last hidden state remains. Thumbnail browser labels, badges and tooltips remain unchanged.
- Press `C` while browsing a raster image: enter Edit crop/scale; confirming and saving, or exiting, returns to browsing.
- Press `Ctrl+H`: toggle all edit effects off for original inspection; press again to restore the exact edited preview without changing history/dirty state.

## G. PSD Quick Edit / AI Element Edit

- Open real PSD/PSB samples in PSD Quick Edit.
- Open real AI samples in AI Element Edit.
- Verify editor chrome/layout consistency, fit/content actions, render visibility and return to viewer.
- Repeat enter/exit and resize/DPI changes; check for blank canvas, stale child windows, residual controls or crashes.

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
- Its evidence is foreground-window keyboard input where the current desktop permits it, otherwise explicitly labelled controlled key down/up input to the exact Qiewer window. It records a non-ML client-frame timeline, title-to-first-visible-frame latency, settle time, stale-prior-frame duration, client geometry, toolbar-band structure, process memory/handles/OS-thread count, and clean close. It does not claim semantic toolbar correctness, colour correctness, or preview/full-resolution decode-thread roles without an approved UI/runtime trace contract.
- Validate ordinary startup when another Qiewer instance exists if that path is supported.

## K. Explorer thumbnail / association integration

Only after installation through the intended package/integration path:

- Verify representative raster, PSD/PSB/AI, PDF, animated, EXR/HDR and model thumbnails as applicable.
- Verify format badge scale/aspect behavior at multiple Explorer icon sizes.
- Verify program overlay behavior follows the actual Windows default application and does not treat `OpenWithProgids` as the default.
- Verify Qiewer does not overwrite a non-empty third-party `TypeOverlay`.
- The installed shell audit must explicitly report effective direct/SystemFileAssociations routes for `.hdr`, `.gif`, `.fbx`, `.glb`, `.gltf`, `.obj`, `.stl`, and the real-default-program `.pdf` TypeOverlay policy. Provider evidence includes the effective CLSID and installed versioned/hash filename identity.
- Verify install/upgrade/uninstall restoration rules on Qiewer-owned values.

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
