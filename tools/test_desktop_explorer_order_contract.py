#!/usr/bin/env python3
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
m=(ROOT/'src/file_scan.cpp').read_text(encoding='utf-8-sig')
cm=(ROOT/'CMakeLists.txt').read_text(encoding='utf-8-sig')
suite=(ROOT/'tools/run_contract_suite.py').read_text(encoding='utf-8-sig')
for token in ('AcquireTopLevelShellView(', 'IsDesktopPhysicalDirectory(', 'FOLDERID_Desktop', 'FOLDERID_PublicDesktop',
 'ReadDesktopViewVisualOrder(', 'SWC_DESKTOP', 'SWFO_NEEDDISPATCH', 'GetItemPosition(',
 'positionValid = SUCCEEDED(', 'allPositionsValid', 'if (!allPositionsValid)',
 'ApplyExplorerLiveOrder(', 'kMaximumExplorerLiveOrderItems', 'shouldCancel'):
    assert token in m, token
assert 'C:\\Users\\' not in m
view=m[m.index('bool SortImagePathsByExplorerView('):m.index('void SortImagePathsByMode(',m.index('bool SortImagePathsByExplorerView('))]
assert view.index('ReadDesktopViewVisualOrder') < view.index('ReadExplorerViewItemOrder')
assert 'SortImagePathsNaturally' not in view
assert 'QiewerThumbnailAndShellContracts' in cm and 'test_desktop_explorer_order_contract.py' in suite
print('PASS: desktop Explorer visual-order contract')
