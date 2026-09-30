from pathlib import Path
import re, sys
from contract_effective_sources import read_effective_installer

root=Path(__file__).resolve().parents[1]
text=read_effective_installer(root)
lines=[ln for ln in text.splitlines() if r'\shell\QiewerOpen\DropTarget"' in ln and 'Root: HKLM;' in ln]
if not lines:
    print('FAIL: no QiewerOpen DropTarget registry entries')
    sys.exit(1)
bad=[ln for ln in lines if 'ValueName: "Clsid"' not in ln or 'CompareDropClsidInno' not in ln]
if bad:
    print('FAIL: QiewerOpen DropTarget entries must use named Clsid value:')
    print('\n'.join(bad[:10]))
    sys.exit(1)
legacy_static=[ln for ln in text.splitlines()
               if r'\shell\QiewerCompare"' in ln and 'Root: HKLM;' in ln]
if legacy_static:
    print('FAIL: legacy QiewerCompare static verb is still registered')
    sys.exit(1)
if '使用 Qiewer 对比' in text:
    print('FAIL: legacy Compare menu label is still present')
    sys.exit(1)
if 'function VerifyOpenVerbBindings: Boolean;' not in text:
    print('FAIL: installer runtime Open verb verification missing')
    sys.exit(1)
if 'function RemoveLegacyCompareVerbs: Boolean;' not in text:
    print('FAIL: installer upgrade cleanup for legacy Compare verbs is missing')
    sys.exit(1)
open_verbs=set(re.findall(r'SystemFileAssociations\\(\.[A-Za-z0-9]+)\\shell\\QiewerOpen"', text, re.I))
drop_verbs=set(re.findall(r'SystemFileAssociations\\(\.[A-Za-z0-9]+)\\shell\\QiewerOpen\\DropTarget"', text, re.I))
missing=sorted(open_verbs - drop_verbs)
if missing:
    print('FAIL: QiewerOpen formats without unified selection routing: ' + ', '.join(missing))
    sys.exit(1)
provider=(root / 'thumbnail' / 'QiewerThumbnail.cpp').read_text(encoding='utf-8')
if 'bool LaunchQiewerForShellSelection' not in provider or 'if (paths.size() == 1u)' not in provider:
    print('FAIL: QiewerOpen DropTarget does not route one file to normal open')
    sys.exit(1)
if 'command += L" --compare-files";' not in provider:
    print('FAIL: QiewerOpen DropTarget does not route multiple files to Compare')
    sys.exit(1)
if 'bool IsUnifiedOpenShellPathSupported' not in provider or 'std::array<std::wstring_view, 64>' not in provider:
    print('FAIL: QiewerOpen DropTarget does not recognize every registered QiewerOpen format')
    sys.exit(1)
print(f'UNIFIED SHELL OPEN CONTRACT PASS ({len(lines)} QiewerOpen DropTarget entries)')
