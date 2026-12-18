#!/usr/bin/env python3
from pathlib import Path
import re

from viewer_app_source import read_viewer_app_main_body

ROOT = Path(__file__).resolve().parents[1]
MAIN = read_viewer_app_main_body(ROOT)


def section(start: str, end: str) -> str:
    first = MAIN.index(start)
    return MAIN[first:MAIN.index(end, first)]


key_d = section('if (IsCompareVisualMode() && ShortcutMatches(settings_.shortcutDifferencePreview, key))',
                '// Ignore WM_KEYDOWN auto-repeat')
assert "IsCompareVisualMode()" in key_d, 'DifferencePreview must be available in compression comparison'

heatmap = section('bool BeginCompareDifferencePreview()', 'void RefreshCompareInspectionStateAfterMutation')
assert '!IsCompareVisualMode()' in heatmap, 'heatmap generation must accept compression comparison'

draw = section('void DrawCompareView()', 'bool EnsureChromaCheckerBrush')
assert 'const bool showDifference = IsCompareVisualMode()' in draw, \
    'compression comparison must draw its generated heatmap bitmap'
assert 'waitForOriginalEnter' in draw and 'CompressionResultVisualSide(finalSide)' in draw, \
    'compression result must keep its reserved right-pane presentation state'
assert 'suppressCompressionRightChrome' in draw and 'if (!suppressCompressionRightChrome &&' in draw and 'DrawComparePaneInfo(pane, side, roleBox);' in draw, \
    'reserved compression result pane must remain fully blank before result commit'

summary = section('void DrawCompressionSummary()', 'struct CompareEmptyPickerLayout')
assert all(token in summary for token in (
    'compression_.sourceBytes', 'compression_.candidateBytes',
    'compression_.outputWidth', 'compression_.outputHeight',
    'targetPath.extension()', 'targetPath.filename().wstring()',
    'compression_.jpegQuality', 'compression_.pngQuality',
    'CurrentCompressionSavePresentation().detail', 'L"输出 "')), \
    'compression summary must report actual size, format, quality, dimensions, target name and save disposition'
assert 'const auto paneRects = ComparePaneRects();' in summary and \
       'CompressionResultVisualSide(paneRects[1])' in summary, \
    'compression output summary must be anchored to the result pane, not the whole canvas'
assert 'KeepMetadataHudClearOfPersistentOverlays(' in summary and \
       '), resultPane, true, roleBox)' in summary, \
    'compression output summary must use the existing overlay avoidance helper within the result pane'

# Derive the separation check from the geometry expressions that the renderer
# actually uses. Do not duplicate the UI offsets as independent test constants.
def ui_offset(region: str, pattern: str, label: str) -> float:
    match = re.search(pattern, region, re.DOTALL)
    assert match, f'{label} geometry expression is missing'
    return float(match.group(1))


role_top_offset = ui_offset(
    draw,
    r'const float roleTop\s*=\s*side\.top\s*\+\s*UiF\(([-+]?\d+(?:\.\d+)?)f\)',
    'compare role badge top')
role_height = ui_offset(
    draw,
    r'const D2D1_RECT_F roleBox.*?roleTop\s*\+\s*UiF\(([-+]?\d+(?:\.\d+)?)f\)',
    'compare role badge height')
summary_top_offset = ui_offset(
    summary,
    r'const float top\s*=\s*resultPane\.top\s*\+\s*UiF\(([-+]?\d+(?:\.\d+)?)f\)',
    'compression summary top')
assert summary_top_offset >= role_top_offset + role_height, \
    'compression summary must start below the role badge footprint'
assert 'const float left = resultPane.left + UiF(10.0f);' in summary and \
       'resultPane.right - resultPane.left - UiF(20.0f)' in summary and \
       'const D2D1_RECT_F roleBox' in summary, \
    'compression summary must remain within the result pane width and align to its left inset'
assert 'DrawCompressionSummary();' in draw, \
    'compression summary must remain part of the CompressionCompare paint pass'

compression_layout = section('if (compression) {', 'if (split) {')
assert compression_layout.index('place(compressionSaveButton_') < \
       compression_layout.index('place(compressionCopyButton_') < \
       compression_layout.index('place(compressionCancelButton_'), \
    'compression action row must order primary Save, secondary Create Copy, then Cancel'
assert 'compressionSecondaryAction' in MAIN and \
       'id == kButtonCompressionSave && workspaceMode_ == WorkspaceMode::CompressionCompare' in MAIN and \
       '((id == kButtonCompressionSave || id == kButtonCompressionCopy)' not in MAIN, \
    'compression Save must be primary while Create Copy stays secondary'

compare_side = section('D2D1_RECT_F CurrentCompareVisualSide', 'float CompareEnterVisualOpacity')
result_side = section('D2D1_RECT_F CompressionResultVisualSide', 'float CompressionResultVisualOpacity')
assert 'return finalSide;' in compare_side and 'LerpRect(' not in compare_side.split('CompareEnterOriginalDestination', 1)[0], \
    'compare entry must use final pane geometry from its first frame'
assert 'return finalSide;' in result_side and 'LerpRect(' not in result_side, \
    'compression result reveal must not move the result between semantic positions'

quick_start = section('void StartCompression()', 'void HandleCompressionReady')
assert 'BeginCompressionCompareTransition(sourcePath, currentImage_, sourceBytes, true);' in quick_start, \
    'quick compression must start the left-pane transition before any format prompt'
assert quick_start.index('BeginCompressionCompareTransition(sourcePath, currentImage_, sourceBytes, true);') < \
       quick_start.index('ConfirmCompressionPrompt(hwnd_, prompt)'), \
    'quick compression transition must already be visible while conversion is confirmed'
assert 'result->outputWidth = sourceDimensions.first;' in quick_start and \
       'result->outputHeight = sourceDimensions.second;' in quick_start, \
    'quick compression must publish the source output dimensions for the summary'

ready = section('void HandleCompressionReady(', 'void CancelCompression()')
finished_preview = section('void FinishCompressionPreview(', 'void StepCompressionPreviewUpload()')
assert 'if (!compareEnterVisualActive_) StartCompressionResultRevealAnimation();' in finished_preview, \
    'a completed result must enter only after the original transition is complete'
assert 'ExitCompressionCompareTransition();' in ready, \
    'no-savings and error paths must leave the staged compression comparison cleanly'
assert 'compression_.outputWidth = result->outputWidth;' in ready and \
       'compression_.outputHeight = result->outputHeight;' in ready, \
    'committed compression output dimensions must reach the summary state'

cancel = section('void CancelCompression()', 'void ConfirmCompression()')
assert 'ExitCompressionCompareTransition();' in cancel, \
    'cancellation must clear staged compression transition animation state'

guidance = section('ModeGuidanceSpec BuildModeGuidanceSpec() const', 'void DrawModeGuidanceOverlay()')
compression_start = guidance.index('} else if (workspaceMode_ == WorkspaceMode::CompressionCompare) {')
compression_end = guidance.index('} else if (IsCompareVisualMode())', compression_start)
compression_hint = guidance[compression_start:compression_end]
assert 'spec.title = L"压缩对比";' in compression_hint and \
       'fasticc::ShortcutAction::DifferencePreview' in compression_hint, \
    'compression hint must retain DifferencePreview only'
assert 'ColorSampler' not in compression_hint and '同步取色' not in compression_hint, \
    'compression hint must not offer compare-only sampler guidance'

pan = section('void HandleLeftButtonDown', 'void HandleMouseMove')
assert 'DemoteCompareDetailToInteractiveProxiesForGesture();' in pan, \
    'compare drag must switch full-detail panes to interactive proxies'

print('PASS: compression heatmap + compare drag inspection contract')
