from pathlib import Path
import re, sys
root=Path(__file__).resolve().parents[1]
text=(root/'installer'/'Qiewer.iss').read_text(encoding='utf-8-sig')
lines=[ln for ln in text.splitlines() if r'\shell\QiewerCompare\DropTarget"' in ln and 'Root: HKLM;' in ln]
if not lines:
    print('FAIL: no QiewerCompare DropTarget registry entries')
    sys.exit(1)
bad=[ln for ln in lines if 'ValueName: "Clsid"' not in ln or 'CompareDropClsidInno' not in ln]
if bad:
    print('FAIL: DropTarget entries must use named Clsid value:')
    print('\n'.join(bad[:10]))
    sys.exit(1)
if 'function VerifyCompareVerbBindings: Boolean;' not in text:
    print('FAIL: installer runtime Compare verb verification missing')
    sys.exit(1)
print(f'COMPARE SHELL REGISTRATION CONTRACT PASS ({len(lines)} DropTarget entries use Clsid)')
