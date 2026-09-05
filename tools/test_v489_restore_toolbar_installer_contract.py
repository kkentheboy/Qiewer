#!/usr/bin/env python3
from pathlib import Path
from contract_effective_sources import read_effective_installer

root=Path(__file__).resolve().parents[1]
main=(root/'src/main.cpp').read_text(encoding='utf-8')
installer=read_effective_installer(root)
cmake=(root/'CMakeLists.txt').read_text(encoding='utf-8')
version=(root/'version.iss').read_text(encoding='utf-8-sig')
setup=installer[installer.index('function InitializeSetup(): Boolean;'):installer.index('procedure InitializeWizard;')]
assert 'Result := True;' in setup
assert 'InstalledVersion' not in setup and '无需更新' not in setup and 'Result := False;' not in setup
syscmd=main[main.index('case WM_SYSCOMMAND:'):main.index('case WM_ENTERSIZEMOVE:', main.index('case WM_SYSCOMMAND:'))]
assert 'SC_RESTORE' not in syscmd and 'SetWindowPlacement' not in syscmd
assert 'CaptureNormalWindowPlacement(true);' in syscmd
enter=main[main.index('case WM_ENTERSIZEMOVE:'):main.index('case WM_SIZE:', main.index('case WM_ENTERSIZEMOVE:'))]
assert 'toolbarSuppressedForLiveWindowResize_ = true;' in enter and 'SWP_HIDEWINDOW' in enter
exit_block=main[main.index('case WM_EXITSIZEMOVE:'):main.index('case kMessageFinishWindowMoveSize:', main.index('case WM_EXITSIZEMOVE:'))]
assert 'toolbarSuppressedForLiveWindowResize_ = false;' not in exit_block
posted=main[main.index('case kMessageFinishWindowMoveSize:'):main.index('case kMessageQueryStartupInitialImage:', main.index('case kMessageFinishWindowMoveSize:'))]
assert 'toolbarSuppressedForLiveWindowResize_ = false;' in posted and 'toolbarRevealBlockedUntilZoneExit_' in posted
print('PASS: last-normal restore + hard toolbar suppression + same-version reinstall allowed')
