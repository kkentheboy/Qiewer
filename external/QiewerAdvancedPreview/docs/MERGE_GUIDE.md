# Merge guide

## 1. Vendor the module

Place this directory at `Qiewer/external/QiewerAdvancedPreview` (or another stable location). Run `external/QiewerAdvancedPreview/tools/prepare_deps.ps1` once in the same VS developer environment used by Qiewer.

Add the subdirectory and link `Qiewer::PreviewBridge`. Do not copy loader/renderer implementation into `src/main.cpp`.

## 2. Extend browse enumeration first

Use the extension-only route helper. Verify normal JPG/RAW folder behavior remains unchanged before wiring rendering.

Then filter Qiewer's prefetch queues so newly browseable 3D/HDR files cannot fall into the ordinary raster decoder.

## 3. Add the button/probe

Create the Advanced Preview button after Sequence. On current-file change:

- apply `OnCurrentFileChanged(path,generation)` synchronously (no I/O);
- queue `ProbeCurrentLightweight()` on an existing Qiewer background lane;
- commit probe only if path/generation still match;
- update button enabled state + tooltip.

## 4. Add Preview2D routing

For EXR/HDR/PIC/TGA/DDS normal browsing, use `DecideBrowseRoute()`.
During fast navigation show a placeholder/previous frame and use the existing settle mechanism. Once settled, queue `PrepareBrowse2D()` and UI-commit it. Route Qiewer wheel/pan gestures to `Zoom()` / `Pan()` while this Preview2D surface is visible; this path has its own fit-based 2D zoom/pan and does not require `DecodedImage`.

## 5. Add Advanced mode

Clicking the button queues `PrepareAdvanced(preferredMode)`. Show the preview child HWND after successful commit. Switch toolbar to `ToolbarActions()` for that profile.

For Model/PBR, queue `PrepareEnvironment()` only **after** the model is visible. Environment failure must not fail the model itself.

## 6. Input and navigation

Route pointer/wheel/key events to Bridge only while Advanced mode is active. `PreviewCommandEffect` deliberately returns Open/Previous/Next/Exit as host intents; Qiewer performs those actions so file navigation stays single-source.

## 7. Regression gate

Before accepting the merge, test ordinary Qiewer behavior plus: model placeholder in rapid browse, model entry/exit, HDR 2D and 360, PBR entry, TGA/DDS, repeated fast switching, and immediate application close during a heavy prepare.

`QIEWER_4.5.91_REFERENCE.patch` shows the 4.5.91 symbols/placement. It intentionally leaves the runtime bridge hook marked instead of pretending to be the final patch for a moving mainline.
