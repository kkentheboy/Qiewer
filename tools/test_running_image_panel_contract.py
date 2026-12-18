#!/usr/bin/env python3
from pathlib import Path

from viewer_app_source import read_viewer_app_main_body
ROOT = Path(__file__).resolve().parents[1]
MAIN = read_viewer_app_main_body(ROOT)
CMAKE = (ROOT/'CMakeLists.txt').read_text(encoding='utf-8-sig')
SUITE = (ROOT/'tools/run_contract_suite.py').read_text(encoding='utf-8-sig')
required = [
    'struct RunningImageWindowSnapshot', 'RunningImageWindowsChangedMessage()',
    'QueryRunningImageWindowStateFromWorker(', 'ScheduleRunningImagePanelRefresh()',
    'DrawRunningImagePanel()', 'HandleRunningImagePanelWheel(', 'HandleRunningImagePanelLeftButtonDown(',
    'StartRunningImagePanelAction(RunningImagePanelRequestKind::CloseOthers)',
    'StartRunningImagePanelAction(RunningImagePanelRequestKind::Compare)',
    'PostMessageW(result->windows[i].hwnd, WM_CLOSE, 0, 0)',
    'BeginAutoCompareFromOtherWindows(&result->windows)',
    'distinctPaths.size() <= kCompareCandidatePoolMaximumItems',
    'ThumbnailBitmapForPath(item.path)', 'EnqueuePrefetchCandidates(paths, false, kThumbnailPreviewEdge, false, true)',
    'RegisterWindowMessageW(L"Qiewer.RunningImageWindowsChanged.v1")',
    'runningImageHostPublishedPath_', 'StabilizeRunningImagePanelOrder(',
    'UpdateRunningImagePanelHover(', 'SetRunningImagePanelTooltip(',
    'RunningImagePanelCompareSnapshotEligible(', 'RunningImagePanelSelfSnapshotMatchesCurrent(',
    'RunningImagePanelRequestKind::CloseReconcile', 'kRunningImagePanelCloseReconcileTimerId',
    'runningImagePanelCloseReconcilePending_', 'UpdateRunningImagePanelRefreshTimer(runningImageHost)',
    'displayedSourceIdentityPath_', '!ocrOverlay_.UsesSplitWorkspace()',
    'runningImagePanelActionGeneration_', 'window.pinned', 'window.expectedIdentity'
]
for token in required:
    assert token in MAIN, token
for retired in ('thumbnailStripVisible_', 'thumbnailStripPanning_', 'BeginThumbnailStripPan', 'UpdateThumbnailStripPan'):
    assert retired not in MAIN, retired
panel = MAIN[MAIN.index('bool RunningImagePanelEligible()'):MAIN.index('bool ToolbarPanelContainsPoint', MAIN.index('bool RunningImagePanelEligible()'))]
assert 'TerminateProcess(' not in panel
assert 'CurrentSourcePath().empty()' not in panel[:panel.index('struct RunningImagePanelLayout')]
assert 'PostMessageW(result->windows[i].hwnd, WM_CLOSE' not in panel[panel.index('void StartRunningImagePanelRequest'):panel.index('void ApplyRunningImagePanelResult')]
assert 'std::none_of(distinctPaths.begin(), distinctPaths.end()' in panel
assert 'distinctPaths.size() >= 2u' in panel
card_click = panel[panel.index('bool HandleRunningImagePanelLeftButtonDown('):panel.index('std::vector<HWND> EnumerateRunningImagePanelCandidates()')]
assert 'SetForegroundWindow(target.hwnd)' in card_click
assert 'GetWindowThreadProcessId(target.hwnd, &currentPid)' in card_click
assert 'StartInitialPathResolve(' not in card_click
assert 'cardContent + UiF(8.0f) + railWidth' in panel
assert 'baseWidth * 1.10f' in panel
assert 'ClearRunningImagePanelTransientState(true);' in panel
# The panel is overlay chrome, never canvas geometry.
start = MAIN.index('RECT ImageCanvasRect()')
end = MAIN.index('\n    }', start) + 6
assert 'RunningImagePanel' not in MAIN[start:end]
# All mouse/gesture paths that could operate the image must isolate the panel.
main_mouse_start = MAIN.index('case WM_MOUSEHWHEEL:')
for case in ('case WM_MOUSEHWHEEL:', 'case WM_RBUTTONDOWN:', 'case WM_RBUTTONUP:', 'case WM_LBUTTONDBLCLK:', 'case WM_GESTURE:'):
    pos = MAIN.index(case, main_mouse_start)
    block = MAIN[pos:pos+4200]
    assert 'RunningImagePanelContainsPoint' in block, case
context = MAIN[MAIN.index('case WM_CONTEXTMENU:'):MAIN.index('case WM_MENUSELECT:')]
assert 'RunningImagePanelContainsPoint' in context
# Action execution uses the exact fresh snapshot and revalidates identity in the transfer worker.
begin = MAIN[MAIN.index('void BeginAutoCompareFromOtherWindows('):MAIN.index('void RollbackInitialCompareSession()', MAIN.index('void BeginAutoCompareFromOtherWindows('))]
assert 'const std::vector<RunningImageWindowSnapshot>* validatedWindows' in begin
assert 'snapshot.pid != window.expectedPid' in begin
assert 'SameFileIdentity(snapshot.identity, window.expectedIdentity)' in begin
apply = MAIN[MAIN.index('void ApplyRunningImagePanelResult('):MAIN.index('bool ToolbarPanelContainsPoint', MAIN.index('void ApplyRunningImagePanelResult('))]
assert 'result->generation != runningImagePanelActionGeneration_.load()' in apply
assert 'RunningImagePanelSelfSnapshotMatchesCurrent(result->windows)' in apply
query = MAIN[MAIN.index('bool HandleCompareCopyData('):MAIN.index('if (data->dwData == kCompareAppendPathCopyData')]
assert 'FullPath(displayedSourceIdentityPath_)' in query
assert 'kRunningPreviewQueryCopyData' in query and 'kRunningPreviewStateCopyData' in query
assert 'RunningImagePanelEligible() && !firstDrawPending_' in query
assert 'currentImage_->srgbPixels' in query and 'kRunningPreviewEdge' in query
assert 'rasterSelf ? bitmap_ : item.previewBitmap.get()' in panel
assert 'RetainedHdrPixels(selfPath, selfIdentity)' in panel
assert 'RetainedHdrPixels(path, displayedSourceIdentity_)' in query
assert '!item.self && !item.preview && !item.path.empty()' in apply
assert 'payload.width > kRunningPreviewEdge' in MAIN and 'payload.height > kRunningPreviewEdge' in MAIN
assert 'payload.state.requestId != state->pendingRequestId' in MAIN
assert 'payload.state.sourcePid != sourcePid' in MAIN
assert 'ShowToast(L"部分窗口未关闭")' in apply
assert 'autoCompareReportEmpty_ = true;' in apply
assert 'autoCompareRollbackEmptySession_ = true;' in apply
assert 'if (!autoCompareTransferActive_)' in apply
assert 'QiewerViewerAndUiContracts' in CMAKE and 'test_running_image_panel_contract.py' in SUITE
print('PASS: running image panel contract')
