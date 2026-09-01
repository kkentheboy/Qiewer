#!/usr/bin/env python3
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / 'src/main.cpp').read_text(encoding='utf-8-sig')
SPLIT = (ROOT / 'src/split_ui.inc').read_text(encoding='utf-8-sig')
VALIDATE = (
    (ROOT / 'tools/validate_source.py').read_text(encoding='utf-8-sig') +
    (ROOT / 'tools/validate_source_contract_impl.py').read_text(encoding='utf-8-sig')
)

joined = MAIN + SPLIT
for dead in ('thumbnailStripVisible_', 'splitPreviousThumbnailVisible_'):
    assert dead not in joined, f'retired thumbnail-strip state survived: {dead}'

start = MAIN.index('void StartNavigationProcessFeedback(')
end = MAIN.index('void StartRotationVisualAnimation', start)
nav = MAIN[start:end]
assert '(void)fromIndex;' in nav and '(void)toIndex;' in nav, 'MSVC /WX C4100 guard missing for retired thumbnail-animation indices'

for live in ('ToggleViewportThumbnailBrowserAtCursor', 'DrawNormalThumbnailBrowser',
             'QueueNormalThumbnailBrowserPrefetch', 'ToggleCompareThumbnailBrowser'):
    assert live in MAIN, f'canonical viewport thumbnail browser missing: {live}'

assert 'retired bottom thumbnail-strip state still survives' in VALIDATE
assert 'ToggleThumbnailStrip", "DrawThumbnailStrip' not in VALIDATE
print('PASS: v4.5.99 retired thumbnail-strip compile cleanup contract')
