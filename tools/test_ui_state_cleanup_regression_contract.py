#!/usr/bin/env python3
from pathlib import Path
import re

from viewer_app_source import read_viewer_app_main_body

ROOT = Path(__file__).resolve().parents[1]
MAIN = read_viewer_app_main_body(ROOT)
SPLIT = (ROOT / 'src/split_ui.inc').read_text(encoding='utf-8')


def block(text: str, start: str, end: str) -> str:
    a = text.index(start)
    b = text.index(end, a + len(start))
    return text[a:b]

checks = {}

# Fixed, DPI-scaled minimum rather than a toolbar-derived moving target.
minmax = block(MAIN, 'case WM_GETMINMAXINFO:', 'case WM_DPICHANGED:')
checks['fixed 640x480 DIP minimum'] = (
    'kMinimumWindowWidthDip = 640' in MAIN and
    'kMinimumWindowHeightDip = 480' in MAIN and
    'Ui(kMinimumWindowWidthDip)' in minmax and
    'Ui(kMinimumWindowHeightDip)' in minmax and
    'toolbarMinimumWindowWidth_' not in minmax
)
checks['startup honors same minimum'] = (
    'startupWidth = std::max(kMinimumWindowWidthDip, settings_.normalWindowWidth);' in MAIN and
    'startupHeight = std::max(kMinimumWindowHeightDip, settings_.normalWindowHeight);' in MAIN and
    'int scaledWidth = std::max(kMinimumWindowWidthDip,' in MAIN and
    'int scaledHeight = std::max(kMinimumWindowHeightDip,' in MAIN
)

# Crop is the only normal one-row toolbar wider than 640-DIP panel geometry.
crop_start = 'if (toolbarMode == fasticc::ToolbarLayoutMode::Crop) {' if 'if (toolbarMode == fasticc::ToolbarLayoutMode::Crop) {' in MAIN else 'if (effectiveMode == WorkspaceMode::Crop) {'
crop_end = 'finishLayout();' if 'if (toolbarMode == fasticc::ToolbarLayoutMode::Crop) {' in MAIN else 'if (compareWorkspace) {'
crop = block(MAIN, crop_start, crop_end)
checks['crop toolbar compresses inside panel'] = all(token in crop for token in (
    'const int availableWidth', 'desiredWidth > availableWidth',
    'availableForControls', 'static_cast<float>(availableForControls)',
    'std::max(Ui(34)', 'panel.right - panel.left'
))

# PDF row offset must be clamped against current visible rows after resize/DPI change.
pdf_layout = block(MAIN, 'std::vector<PdfGalleryItemLayout> PdfGalleryLayout', 'void ClearPdfThumbnailCache()')
checks['pdf scroll re-clamps after geometry change'] = (
    'const int maxFirstRow = std::max(0, totalRows - m.visibleRows);' in pdf_layout and
    'std::clamp(pdfRuntime_.GalleryScrollRow(), 0, maxFirstRow)' in pdf_layout
)
checks['pdf scroll state persists clamped geometry'] = (
    'void ClampPdfGalleryScrollRowToCurrentMetrics()' in MAIN and
    MAIN.count('if (pdfRuntime_.PageSelectionActive()) ClampPdfGalleryScrollRowToCurrentMetrics();') >= 2 and
    'ClampPdfGalleryScrollRowToCurrentMetrics();\n        BeginToolbarContentTransition();\n        pdfRuntime_.SetPageSelectionActive(true);' in MAIN
)

# Paint path may draw cached resources only; it must not launch page work or upload bitmaps.
pdf_draw = block(MAIN, 'void DrawPdfPageSelection()', 'bool PdfSelectionTopPanelContainsPoint')
checks['pdf paint is presentation-only'] = not any(token in pdf_draw for token in (
    'QueuePdfThumbnailBatch(', 'PreparePdfGalleryVisibleRange(', 'PromotePdfThumbnailBitmaps(',
    'CreateBitmapForImage(', 'auxiliaryThreads_.emplace_back'
))

# One workspace write gate: included UI modules are not allowed to bypass it.
assign_pattern = re.compile(r'\bworkspaceMode_\s*=\s*WorkspaceMode::')
checks['split uses workspace setter'] = not assign_pattern.search(SPLIT)
setter = block(MAIN, 'void SetWorkspaceMode(WorkspaceMode nextMode)', 'WorkspaceSurface ActiveWorkspaceSurface()')
checks['workspace boundary clears pointer/hover'] = (
    'if (GetCapture() == hwnd_) ReleaseCapture();' in setter and
    'ClearCrossWorkspaceHoverState();' in setter and
    'normalThumbnailBrowserState_.Reset(true);' in setter and
    'for (auto& state : compareThumbnailBrowserStates_) state.Reset(true);' in setter
)

mouseleave = block(MAIN, 'case WM_MOUSELEAVE: {', 'case WM_LBUTTONUP:')
hover_clear = block(MAIN, 'void ClearCrossWorkspaceHoverState()', 'void SetWorkspaceMode(WorkspaceMode nextMode)')
checks['mouse leave uses shared hover cleanup'] = 'ClearCrossWorkspaceHoverState();' in mouseleave
for token, label in (
    ('normalThumbnailBrowserState_.hoverItem.reset()', 'normal F hover'),
    ('state.hoverItem.reset()', 'compare F hover'),
    ('temporaryGroupHoverIndex_.reset()', 'temporary group hover'),
    ('temporaryGroupHoverControl_ = TemporaryGroupControl::None', 'temporary group control hover'),
    ('ClearSplitHoverFeedback(false)', 'split hover'),
):
    checks[f'clears {label}'] = token in hover_clear
checks['workspace boundary clears guidance popup'] = (
    'modeGuidanceStartedAt_ = 0u;' in setter and
    'modeGuidancePopupOpen_ = false;' in setter and
    'modeGuidanceTriggerRect_ = D2D1::RectF();' in setter
)

capture = block(MAIN, 'case WM_CAPTURECHANGED: {', 'case WM_CLOSE:') + block(MAIN, 'void CancelPointerInteraction() noexcept', 'bool DispatchPointerInteractionMove(')
checks['retired strength drag capture path is absent'] = 'EndStrengthSliderDrag();' not in capture
checks['capture loss finalizes sequence seek'] = (
    'SeekSequenceFromTimeline(sequenceSession_.LastScrubX(), true);' in capture and
    'RefreshSequencePlaybackMode();' in capture
)
checks['capture loss cancels annotation move'] = (
    'CancelEditorAnnotationMove();' in capture and
    'ConfirmEditorAnnotationMove();' not in capture
)
checks['capture loss clears active temp/split drag state'] = all(token in capture for token in (
    'ResetTemporaryGroupPointerState(false);', 'splitHoverBoundary_.reset();',
    'HandleSplitCaptureChanged();'
))

# Edit workspace async result must be latest-ticket only and be cancelled by navigation.
enter_edit = block(MAIN, 'bool EnterEditWorkspace(bool quickOverlay = false)', 'void HandleEditWorkspacePrepared')
handle_edit = block(MAIN, 'void HandleEditWorkspacePrepared', 'void LeaveEditWorkspaceNow')
open_path = block(MAIN, 'void OpenPath(const std::wstring& requestedPath', 'void QueueFolderScan')
load_current = block(MAIN, 'void LoadCurrent(', 'void Navigate(int direction)')
checks['edit prep assigns async ticket'] = 'result->ticket = ticket;' in enter_edit
checks['edit prep latest-wins commit'] = (
    'editWorkspaceRuntime_.CanCommitPrepare(result->ticket)' in handle_edit and
    'SamePath(result->path, editWorkspaceRuntime_.SourcePath())' in handle_edit
)
checks['navigation cancels edit prep'] = (
    'CancelEditWorkspacePreparation();' in open_path and
    'CancelEditWorkspacePreparation();' in load_current
)

# Each dirty D2D region is painted from a known background before workspace layers.
paint = block(MAIN, 'void Paint()', 'void DrawSharedPanelChrome(')
background_pos = paint.find('renderTarget_->FillRectangle(paintRect')
first_workspace_pos = min(p for p in (
    paint.find('DrawCompareView();'),
    paint.find('DrawPdfPageSelection();'), paint.find('DrawNormalThumbnailBrowser();')
) if p >= 0)
checks['paint clears dirty rect before content'] = background_pos >= 0 and background_pos < first_workspace_pos

failed = [name for name, ok in checks.items() if not ok]
for name, ok in checks.items():
    print(('PASS' if ok else 'FAIL') + ': ' + name)
if failed:
    raise SystemExit('FAILED=' + str(len(failed)) + ' -> ' + ', '.join(failed))
print('UI STATE CLEANUP REGRESSION CONTRACT PASS')
