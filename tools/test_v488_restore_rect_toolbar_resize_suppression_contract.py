#!/usr/bin/env python3
from pathlib import Path
root=Path(__file__).resolve().parents[1]
main=(root/'src/main.cpp').read_text(encoding='utf-8')
cmake=(root/'CMakeLists.txt').read_text(encoding='utf-8')
version=(root/'version.iss').read_text(encoding='utf-8-sig')
run=main[main.index('startupControlsVisible_ = true;'):main.index('RedrawWindow(hwnd_', main.index('startupControlsVisible_ = true;'))]
assert 'ShowWindow(hwnd_, settings_.startMaximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);' in run
assert 'SetWindowPlacement' not in run
syscmd=main[main.index('case WM_SYSCOMMAND:'):main.index('case WM_ENTERSIZEMOVE:', main.index('case WM_SYSCOMMAND:'))]
assert 'SC_RESTORE' not in syscmd and 'SetWindowPlacement' not in syscmd
assert 'CaptureNormalWindowPlacement(true);' in syscmd
enter=main[main.index('case WM_ENTERSIZEMOVE:'):main.index('case WM_SIZE:', main.index('case WM_ENTERSIZEMOVE:'))]
assert 'CaptureToolbarLiveResizeSnapshot();' not in enter
assert 'ReleaseToolbarLiveResizeSnapshot();' in enter
assert 'toolbarSuppressedForLiveWindowResize_ = true;' in enter and 'toolbarRevealBlockedUntilZoneExit_ = true;' in enter
assert 'advancedPreviewHost_.SurfaceWindow()' in enter

paint=main[main.index('void Paint()'):main.index('void DrawSharedPanelChrome(', main.index('void Paint()'))]
assert 'DrawToolbarLiveResizeSnapshot();' not in paint
live=main[main.index('if (liveWindowGesture) {', main.index('case WM_SIZE:')):main.index('CancelPendingFullUpgrade();', main.index('if (liveWindowGesture) {', main.index('case WM_SIZE:')))]
assert 'advancedPreviewHost_.Resize(ImageViewportRect(), false);' in live
posted=main[main.index('case kMessageFinishWindowMoveSize:'):main.index('case kMessageQueryStartupInitialImage:', main.index('case kMessageFinishWindowMoveSize:'))]
assert 'ReleaseToolbarLiveResizeSnapshot();' in posted
assert 'UpdateWindow(hwnd_);' in posted

update=main[main.index('void UpdateToolbarAutoHideFromCursor()'):main.index('struct ToolbarAnimationControl', main.index('void UpdateToolbarAutoHideFromCursor()'))]
assert 'toolbarRevealBlockedUntilZoneExit_' in update and 'ToolbarRevealZoneContainsPoint(blockedPoint.x, blockedPoint.y)' in update
print('PASS: native restore + hidden-toolbar live resize + 3D surface continuity')
