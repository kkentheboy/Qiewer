#!/usr/bin/env python3
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / 'src' / 'main.cpp').read_text(encoding='utf-8')


def section(start: str, end: str) -> str:
    first = MAIN.index(start)
    return MAIN[first:MAIN.index(end, first)]


key_d = section("if (!control && key == 'D'", '// Ignore WM_KEYDOWN auto-repeat')
assert "IsCompareVisualMode()" in key_d, 'D must be available in compression comparison'

heatmap = section('bool BeginCompareDifferencePreview()', 'void RefreshCompareInspectionStateAfterMutation')
assert '!IsCompareVisualMode()' in heatmap, 'heatmap generation must accept compression comparison'

draw = section('void DrawCompareView()', 'bool EnsureChromaCheckerBrush')
assert 'const bool showDifference = IsCompareVisualMode()' in draw, \
    'compression comparison must draw its generated heatmap bitmap'
assert 'waitForOriginalEnter' in draw and 'CompressionResultVisualSide(finalSide)' in draw, \
    'compression result must keep its reserved right-pane presentation state'
assert 'suppressCompressionRightChrome' in draw and 'if (!suppressCompressionRightChrome &&' in draw and 'DrawComparePaneInfo(pane, side);' in draw, \
    'reserved compression result pane must remain fully blank before result commit'

compare_side = section('D2D1_RECT_F CurrentCompareVisualSide', 'float CompareEnterVisualOpacity')
result_side = section('D2D1_RECT_F CompressionResultVisualSide', 'float CompressionResultVisualOpacity')
assert 'return finalSide;' in compare_side and 'LerpRect(' not in compare_side.split('CompareEnterOriginalDestination', 1)[0], \
    'compare entry must use final pane geometry from its first frame'
assert 'return finalSide;' in result_side and 'LerpRect(' not in result_side, \
    'compression result reveal must not move the result between semantic positions'

quick_start = section('void StartCompression()', 'void HandleCompressionReady')
custom_start = section('void StartCustomCompressionFromCrop(', 'void StartCompression()')
assert 'BeginCompressionCompareTransition(sourcePath, currentImage_, sourceBytes, true);' in quick_start, \
    'quick compression must start the left-pane transition before any format prompt'
assert quick_start.index('BeginCompressionCompareTransition(sourcePath, currentImage_, sourceBytes, true);') < \
       quick_start.index('ConfirmCompressionPrompt(hwnd_, prompt)'), \
    'quick compression transition must already be visible while conversion is confirmed'
assert 'BeginCompressionCompareTransition(sourcePath, currentImage_, sourceBytes, false);' in custom_start, \
    'custom compression must start the left-pane transition after confirmation'

ready = section('void HandleCompressionReady(', 'void CancelCompression()')
assert 'if (!compareEnterVisualActive_) StartCompressionResultRevealAnimation();' in ready, \
    'a completed result must enter only after the original transition is complete'
assert 'ExitCompressionCompareTransition();' in ready, \
    'no-savings and error paths must leave the staged compression comparison cleanly'

cancel = section('void CancelCompression()', 'void ConfirmCompression()')
assert 'ExitCompressionCompareTransition();' in cancel, \
    'cancellation must clear staged compression transition animation state'

custom_dialog = section('void StartCustomCompression()', 'void StartCustomCompressionFromCrop(')
assert custom_dialog.index('BeginCompressionCompareTransition(sourcePath, currentImage_, sourceIdentity.fileSize, true);') < \
       custom_dialog.index('ShowCustomCompressionDialog'), \
    'custom compression must reserve the original-left/result-right layout before its settings dialog opens'

guidance = section('std::wstring BuildModeGuidanceText() const', 'void DrawModeGuidanceOverlay()')
compression_start = guidance.index('} else if (workspaceMode_ == WorkspaceMode::CompressionCompare) {')
compression_end = guidance.index('} else if (IsCompareVisualMode())', compression_start)
compression_hint = guidance[compression_start:compression_end]
assert 'title = L"压缩对比";' in compression_hint and \
       'hint = L"键盘：按住 D 查看差异热力图";' in compression_hint, \
    'compression hint must retain only D'
assert 'I — 同步取色' not in compression_hint, \
    'compression hint must not offer compare-only sampler guidance'

pan = section('void HandleLeftButtonDown', 'void HandleMouseMove')
assert 'DemoteCompareDetailToInteractiveProxiesForGesture();' in pan, \
    'compare drag must switch full-detail panes to interactive proxies'

print('PASS: compression heatmap + compare drag inspection contract')
