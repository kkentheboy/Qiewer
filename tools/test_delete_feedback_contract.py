#!/usr/bin/env python3
from pathlib import Path

from viewer_app_source import read_viewer_app_main_body
ROOT=Path(__file__).resolve().parents[1]
m=read_viewer_app_main_body(ROOT)
cm=(ROOT/'CMakeLists.txt').read_text(encoding='utf-8-sig')
suite=(ROOT/'tools/run_contract_suite.py').read_text(encoding='utf-8-sig')
for token in ('enum class DeleteVisualState', 'AcceptedPulse', 'AwaitingDeleteResult', 'AwaitingReplacement',
              'NoReplacement', 'ExitAnimating', 'Completed', 'struct UiFlightMotion', 'Progress(', 'CurrentRect(',
              'CurrentScale(', 'CurrentOpacity(', 'Finished(', 'BeginDeleteAcceptedPulse(displayPath);',
              'BeginDeleteReplacement(result.displayPath', 'StartDeleteExitAnimation(', 'DrawDeleteFeedbackOverlay();'):
    assert token in m, token
assert 'deleteVisualActive_' not in m
assert 'void ClearDeleteVisualStateResources() noexcept' in m
reset_block = m[m.index('void ResetDeleteVisualState()'):m.index('void BeginDeleteAcceptedPulse(')]
assert 'ClearDeleteVisualStateResources();' in reset_block
discard_block = m[m.index('void DiscardDeviceResources(bool forTeardown)'):m.index('HRESULT EnsureFlipModelSwapChain(')]
assert 'ClearDeleteVisualStateResources();' in discard_block
assert 'DiscardDeviceResources(true);' in m and m.count('DiscardDeviceResources(false);') >= 2
f=m[m.index('bool DeletePhotoAsset('):m.index('void HandleDeletePhotoReady(')]
assert f.index('ShowCenteredMessageBox') < f.index('BeginDeleteAcceptedPulse(displayPath);')
assert f.index('auxiliaryThreads_.emplace_back') < f.index('BeginDeleteAcceptedPulse(displayPath);')
ready=m[m.index('void HandleDeletePhotoReady('):m.index('bool MovePathToRecycleBin(')]
assert 'ResetDeleteVisualState();' in ready
assert 'RefreshFolderAfterImageDeletion(*result);' in ready
start=m.index('if (result->snapshot.files.empty() || (replacingDeletedPhoto && !deleteReplacementIndex))')
empty = m[start:m.index('files_ = std::move(result->snapshot.files);', start)]
assert 'DeleteVisualState::NoReplacement' in empty
assert 'StartDeleteExitAnimation(true)' in empty
draw=m[m.index('void DrawDeleteFeedbackOverlay()'):m.index('void InvalidateUiFeedbackVisuals()',m.index('void DrawDeleteFeedbackOverlay()'))]
assert 'deleteVisualMotion_.CurrentRect(' in draw and 'deleteVisualMotion_.CurrentOpacity(' in draw
frame=m[m.index('void AdvanceUiFeedbackFrame('):m.index('FinalizeExpiredNavigationFeedback()',m.index('void AdvanceUiFeedbackFrame('))]
assert 'deleteVisualMotion_.Finished(feedbackNow)' in frame
assert 'DeleteVisualState::Completed' in frame
assert 'QiewerViewerAndUiContracts' in cm and 'test_delete_feedback_contract.py' in suite
print('PASS: delete feedback contract')
