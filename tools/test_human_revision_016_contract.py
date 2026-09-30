from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / "src" / "main.cpp").read_text(encoding="utf-8")
SETTINGS = (ROOT / "src" / "settings.cpp").read_text(encoding="utf-8")
COMPRESSION = (ROOT / "src" / "custom_compression_ui.cpp").read_text(encoding="utf-8")

failures = []

def require(condition, message):
    if not condition:
        failures.append(message)

# Product authority: every Qiewer-owned tooltip hover path waits at least 500 ms.
require('constexpr UINT kTooltipHoverDelayMs = 500u;' in MAIN,
        'shared tooltip hover threshold must be 500 ms')
require('TTM_SETDELAYTIME, TTDT_INITIAL, kTooltipHoverDelayMs' in MAIN and
        'TTM_SETDELAYTIME, TTDT_RESHOW, kTooltipHoverDelayMs' in MAIN,
        'main toolbar/native tooltips must use >=500 ms for initial and reshow')
require('TTM_SETDELAYTIME, TTDT_INITIAL, 500' in SETTINGS and
        'TTM_SETDELAYTIME, TTDT_RESHOW, 500' in SETTINGS,
        'settings tooltips must use >=500 ms for initial and reshow')
require('TTM_SETDELAYTIME, TTDT_INITIAL, 500' in COMPRESSION and
        'TTM_SETDELAYTIME, TTDT_RESHOW, 500' in COMPRESSION,
        'custom compression tooltips must use >=500 ms for initial and reshow')

# TTF_TRACK bypasses common-control hover delays, so thumbnail/running-window tips
# need an explicit 500 ms timer and cancellation on every clear/mode boundary.
require('kTrackedTooltipHoverTimerId = 133' in MAIN and
        'SetTimer(hwnd_, kTrackedTooltipHoverTimerId, kTooltipHoverDelayMs' in MAIN,
        'tracked tooltip must be armed through the shared 500 ms delay')
clear_start = MAIN.find('void ClearThumbnailFilenameTooltip()')
clear_end = MAIN.find('void PositionThumbnailFilenameTooltipAtCursor()', clear_start)
clear_body = MAIN[clear_start:clear_end]
require('KillTimer(hwnd_, kTrackedTooltipHoverTimerId)' in clear_body and
        'thumbnailFilenameTooltipPendingText_.clear()' in clear_body,
        'clearing thumbnail tooltip must also cancel pending delayed activation')
activate_start = MAIN.find('void ActivatePendingTrackedTooltip()')
activate_end = MAIN.find('void SetThumbnailFilenameTooltip(', activate_start)
activate_body = MAIN[activate_start:activate_end]
require('ViewportThumbnailBrowserActive()' in activate_body and
        'RunningImagePanelEligible()' in activate_body and
        'TTM_TRACKACTIVATE, TRUE' in activate_body,
        'tracked tooltip must revalidate owning hover surface before activation')
require('ClearThumbnailFilenameTooltip();\n            NavigateThumbnailBrowserToFolder' in MAIN and
        'ClearThumbnailFilenameTooltip();\n        const std::wstring selectedPath' in MAIN,
        'thumbnail navigation/open must cancel pending tooltip before leaving grid')
require('ClearCrossWorkspaceHoverState();' in MAIN,
        'workspace boundary must retain shared hover/tooltip cleanup')

# Operation-menu help used TTM_POPUP immediately; it now has its own 500 ms debounce.
require('kOperationTooltipHoverTimerId = 134' in MAIN and
        'SetTimer(hwnd_, kOperationTooltipHoverTimerId, kTooltipHoverDelayMs' in MAIN,
        'operation tooltip must be delayed by 500 ms')
hide_start = MAIN.find('void HideOperationReasonTooltip()')
hide_end = MAIN.find('void ActivatePendingOperationReasonTooltip()', hide_start)
hide_body = MAIN[hide_start:hide_end]
require('KillTimer(hwnd_, kOperationTooltipHoverTimerId)' in hide_body and
        'pendingOperationTooltipText_.clear()' in hide_body,
        'operation tooltip hide must cancel delayed popup')
show_start = MAIN.find('void ShowOperationReasonTooltip(')
show_end = MAIN.find('const wchar_t* OperationHelpText', show_start)
show_body = MAIN[show_start:show_end]
require('TTM_POPUP' not in show_body,
        'operation hover must not popup synchronously before the delay')

# Reject known old sub-500 configuration literals.
for label, text in [('main', MAIN), ('settings', SETTINGS), ('compression', COMPRESSION)]:
    require('TTDT_INITIAL, 280' not in text and 'TTDT_INITIAL, 350' not in text and
            'TTDT_RESHOW, 80' not in text,
            f'{label} still contains an old sub-500 tooltip delay')

if failures:
    for failure in failures:
        print('FAIL:', failure)
    raise SystemExit(1)
print('PASS: human revision 016 tooltip hover-delay and lifecycle contract')
