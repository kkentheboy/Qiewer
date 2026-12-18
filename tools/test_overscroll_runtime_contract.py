#!/usr/bin/env python3
from pathlib import Path

from viewer_app_source import read_viewer_app_main_body
ROOT=Path(__file__).resolve().parents[1]
m=read_viewer_app_main_body(ROOT)
cm=(ROOT/'CMakeLists.txt').read_text(encoding='utf-8-sig')
suite=(ROOT/'tools/run_contract_suite.py').read_text(encoding='utf-8-sig')
for token in ('enum class OverscrollState', 'Locked', 'Arming', 'Unlocked', 'Rearming',
 'ComputeNormalPanBounds()', 'ComputeUnlockedPanBounds()', 'UpdateOverscrollRuntime(float dx, float dy',
 'now - overscrollArmingStartedAt_ >= 300u', 'now - overscrollRearmStartedAt_ >= 1000u',
 'CurrentScale() > FitScale() + 0.0005f', 'ClampPan(true);', 'FinishOverscrollDirectGesture();'):
    assert token in m, token
clamp=m[m.index('void ClampPan(bool allowUnlocked'):m.index('void StartViewTransformAnimation',m.index('void ClampPan(bool allowUnlocked'))]
assert 'panning_ || gesturePanActive_' not in clamp
assert 'viewportWidth * 0.40f' not in clamp
unlocked=m[m.index('PanBounds ComputeUnlockedPanBounds() const'):m.index('void ClampPanToBounds',m.index('PanBounds ComputeUnlockedPanBounds() const'))]
assert 'kUnlockedOverscrollViewportFraction = 0.50f' in unlocked
assert '* 0.40f' not in unlocked
up_start = 'bool DispatchPointerInteractionUp(' if 'bool DispatchPointerInteractionUp(' in m else 'void HandleLeftButtonUp('
up=m[m.index(up_start):m.index('double ActiveCropAspect',m.index(up_start))]
assert 'FinishOverscrollDirectGesture();' in up
frame=m[m.index('void AdvanceUiFeedbackFrame('):m.index('FinalizeExpiredNavigationFeedback()',m.index('void AdvanceUiFeedbackFrame('))]
assert 'AdvanceOverscrollRuntime(feedbackNow);' in frame
workspace=m[m.index('void SetWorkspaceMode('):m.index('WorkspaceSurface ActiveWorkspaceSurface', m.index('void SetWorkspaceMode('))]
assert 'ResetOverscrollRuntime(false);' in workspace
nav=m[m.index('void ResetViewForNewImage('):m.index('void DisplayLoadedImage(',m.index('void ResetViewForNewImage('))]
assert 'ResetOverscrollRuntime(false);' in nav
size=m[m.index('case WM_SIZE:'):m.index('case WM_MOVE:',m.index('case WM_SIZE:'))]
assert 'ResetOverscrollRuntime(false);' in size
finish=m[m.index('case kMessageFinishWindowMoveSize:'):m.index('case kMessageQueryStartupInitialImage:',m.index('case kMessageFinishWindowMoveSize:'))]
assert 'ResetOverscrollRuntime(false);' in finish
assert 'QiewerViewerAndUiContracts' in cm and 'test_overscroll_runtime_contract.py' in suite
print('PASS: overscroll runtime contract')
