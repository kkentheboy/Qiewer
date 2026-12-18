from pathlib import Path
import re

from viewer_app_source import read_viewer_app_source

ROOT = Path(__file__).resolve().parents[1]
MAIN = read_viewer_app_source(ROOT)

matches = re.findall(
    r'constexpr\s+UINT_PTR\s+(\w*TimerId)\s*=\s*(0x[0-9A-Fa-f]+|\d+)u?\s*;',
    MAIN,
)
assert matches, 'no UINT_PTR timer ids found'

by_value = {}
for name, literal in matches:
    value = int(literal, 0)
    by_value.setdefault(value, []).append(name)

duplicates = {value: names for value, names in by_value.items() if len(names) > 1}
assert not duplicates, f'duplicate Win32 timer ids: {duplicates}'

assert 'kEditorParameterPreviewTimerId' in {name for name, _ in matches}
assert 'kBrowseSettleTimerId' in {name for name, _ in matches}
print(f'PASS: {len(matches)} Win32 timer ids are unique')
