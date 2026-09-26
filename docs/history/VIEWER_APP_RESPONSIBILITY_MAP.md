# ViewerApp Responsibility Map — PR01

Status: **Historical / Superseded**. This file records the PR01 physical split and is not Current Authority.

PR01 is a pure physical split. `ViewerApp` remains the single Win32 composition root; runtime/session owners and all mutable state remain where they were.

- Baseline `src/main.cpp`: 48534 lines
- Split `src/main.cpp`: 48041 lines
- Moved inline methods: 39
- Responsibility fragments: 4

The `.inc` files are intentionally private implementation fragments included inside `class ViewerApp`. They are marked `HEADER_FILE_ONLY` in CMake and do not create a second translation-unit owner, controller, cache, scheduler, document, or runtime authority.

## chrome

`src/viewer_app_chrome.inc`

- `ContextPopupItemRect`
- `ContextPopupContentHeight`
- `CloseContextPopup`
- `RecreateTimelineTextFormat`
- `UpdateTooltipText`
- `ToolbarPanelRect`
- `ToolbarAutoHideEasedProgress`
- `ToolbarVisuallyRevealed`
- `ToolbarAutoHideEligible`

## edit

`src/viewer_app_edit.inc`

- `UpdateRedactControlText`
- `ShowRedactFillMenu`
- `RedactBrushRadiusFromSlider`
- `SetRedactBrushDiameterPercent`
- `RedactBrushPercentFromSliderX`
- `SetRedactTool`
- `EnsureRedactBrushPreviewPoint`
- `BeginRedactBrushSizeScrub`
- `UpdateRedactBrushSizeScrub`
- `EndRedactBrushSizeScrub`
- `EnsureRedactControls`
- `EditorToolRailRect`
- `EditorToolRailAnimatedRect`
- `EditorOptionDesiredWidthDip`
- `EditorOptionPanelRect`
- `EditorHistoryPanelRect`
- `EditHistoryMaximumScroll`
- `HandleEditHistoryClick`
- `HandleEditHistoryWheel`
- `EditorChromeContainsPoint`

## pdf

`src/viewer_app_pdf.inc`

- `CommitPdfPageEdit`
- `RevertPdfPageEdit`
- `EnsurePdfControls`
- `PdfSelectionOptionPanelRect`
- `PdfSearchPanelRect`
- `DrawPdfWorkspaceChrome`
- `PdfToolbarUsesTwoRows`

## sequence

`src/viewer_app_sequence.inc`

- `SequencePlaying`
- `EmbeddedAnimationFrameStartMs`
- `SameSequenceFrames`

## Deliberately not moved

Methods directly named by existing source/static contracts were left in `main.cpp` in this PR to keep the diff structural and avoid rewriting unrelated contracts merely for file location. They can be revisited only if a later architecture task explicitly requires it.

Contract-referenced candidates left in place: 33.
