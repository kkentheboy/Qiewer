# Qiewer 4.5.180 - Final Windows Real-Machine Acceptance

This is the final manual/system-integration Gate. It is deliberately separate from MSVC Build, Source Validation and CTest.

Status: **PENDING REAL-MACHINE EXECUTION**

Automated baseline: **4.5.180 Candidate pending local Windows validation**. This document covers host-state, installed-shell and visual/manual behavior that automation does not replace.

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

## B. RAW / HDR / EXR

- Open representative real RAW files.
- Open real HDR and EXR samples.
- Verify preview, color, fit/zoom and navigation behavior.
- Verify leaving the file or closing the app does not leave background work/processes alive.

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
- Hold `H` in Edit: show the black-to-red difference heatmap and restore the rendered edit on key-up.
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
- Validate ordinary startup when another Qiewer instance exists if that path is supported.

## J. Explorer thumbnail / association integration

Only after installation through the intended package/integration path:

- Verify representative raster, PSD/PSB/AI, PDF, animated, EXR/HDR and model thumbnails as applicable.
- Verify format badge scale/aspect behavior at multiple Explorer icon sizes.
- Verify program overlay behavior follows the actual Windows default application and does not treat `OpenWithProgids` as the default.
- Verify Qiewer does not overwrite a non-empty third-party `TypeOverlay`.
- Verify install/upgrade/uninstall restoration rules on Qiewer-owned values.

## K. 4K / DPI / multi-display

- 100%, 125%, 150%, 175% and 200% DPI where practical.
- Move the window between monitors with different DPI.
- Check toolbar/layout, context panels, editor child windows, PDF gallery, Compare panes and D2D rendering.
- Verify no control clipping, stale coordinates, unexpected scaling or blank surfaces.

## L. Animation / state cleanup

- F/thumbnail-browser transition if enabled by the current product behavior.
- edit enter/exit transitions.
- PDF selection/page transitions.
- Compare mode transitions.
- Rapidly interrupt transitions with navigation, resize and mode changes; verify no residual overlays/controls.

## M. Shutdown / process cleanup

- Close during ordinary idle state.
- Close during image decode/prefetch.
- Close during Compare load/upgrade.
- Close during PDF page/search/export/Photoshop work.
- Close during edit recipe preview/save.
- Confirm Qiewer process exits and no Qiewer-owned worker/process remains unexpectedly alive.

## Acceptance record

For each section record `PASS`, `FAIL`, or `NOT RUN`. A section is not PASS because a source contract or CTest passed. The final real-machine Gate is PASS only when all required sections are executed successfully on the intended Windows installation.
