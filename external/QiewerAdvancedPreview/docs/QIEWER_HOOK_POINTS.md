# Qiewer 4.5.91 hook map

This map was prepared against `Qiewer_4.5.91_last_normal_rect_fix`. Symbols matter more than line numbers when rebasing later.

## `src/file_scan.cpp`

- `IsImage()` / `ScanImageFolder()` enumeration: extend browse inclusion with `qiewer::integration::ShouldIncludeInBrowse()`.
- sequence-candidate pre-index loop: call `ShouldRunSequenceDetection()` before grouping numeric filenames.
- Do not perform `ProbeFileLightweight()` here; folder scans must stay extension-only.

## `src/main.cpp`

### Toolbar
- command ID block near `kButtonSequence`: reserve a new non-conflicting ID. 4.5.91 already uses 1007 for `kEditSequenceFps`; the reference patch uses **1071**.
- `CreateToolbarButtons()`: create Advanced button immediately after Sequence.
- `CreateToolbarTooltips()`: register a dynamic tooltip.
- `LayoutToolbarButtons()`: insert it between Sequence and Open only in normal browsing. Advanced mode gets its own toolbar profile, not `WorkspaceMode::Sequence` reuse.
- `UpdateToolbarState()`: enabled state comes from `QiewerPreviewBridge::ButtonState()` after the current lightweight probe commits.
- command switch near `case kButtonSequence`: enter `ButtonState().preferredMode`.

### File change / generation
- `Navigate()` / `NavigateTo()` eventually call `LoadCurrent()`: notify bridge of `CurrentSourcePath + loadGeneration_` before scheduling preview-owned work.
- reuse existing fast-navigation/browse-settle mechanism for `DeferredPreview2D` instead of adding another timer family.
- current-file lightweight probe should run off UI thread and be generation/path checked on commit.

### Prefetch
- `QueueAdjacentPrefetch()`, `QueueThumbnailStripPrefetch()` and generic `EnqueuePrefetchCandidates()` must filter PreviewCore-only items through `DecideBrowseRoute()`. Do not send models/EXR/HDR/TGA/DDS into the ordinary raster decoder merely because they now appear in `files_`.

### Rendering
- create one host-owned child preview HWND covering the image viewport.
- attach it once with `QiewerPreviewBridge::AttachSurface()`.
- show it for PreviewCore-owned 2D or active Advanced mode; otherwise hide it and let existing D2D render normally.
- resize it with the image viewport, not the full top-level window/toolbars.

## `CMakeLists.txt`

Recommended first integration: vendor this package under `external/QiewerAdvancedPreview`, set `QIEWER_PREVIEW_BUILD_HARNESS=OFF`, `add_subdirectory()`, and link `Qiewer::PreviewBridge`.
