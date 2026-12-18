#!/usr/bin/env python3
from pathlib import Path
import sys

from viewer_app_source import read_viewer_app_main_body

ROOT = Path(__file__).resolve().parents[1]
MAIN = read_viewer_app_main_body(ROOT)
FAMILY = (ROOT / 'src/compare_family.cpp').read_text(encoding='utf-8')
SETTINGS = (ROOT / 'src/settings.cpp').read_text(encoding='utf-8')
fail=[]
def need(ok,msg):
    if not ok: fail.append(msg)

# Explicit Ctrl+arrow navigation remains an on-demand Compare action. It must not own a persistent version strip.
need('NavigateCompareFamily(key == VK_LEFT ? -1 : 1);' in MAIN,
     'explicit Ctrl+arrow grouped navigation was unintentionally removed')
need('void NavigateSingleComparePane(int direction)' in MAIN,
     'ordinary single-pane navigation missing')
need('CompareVersionStrip' not in MAIN and 'VersionItems()' not in MAIN,
     'explicit navigation is still coupled to retired version-display state')
need('DescribeCompareFamilyPath(filename)' in MAIN,
     'pane filename suffix is not derived locally from the current pane filename')
need('PrefixRuleActive()' not in MAIN[MAIN.index('std::wstring CompareRuleSuffixForFilename'):MAIN.index('std::wstring BuildCompareFilenamePresentation')],
     'pane label still requires family activation')
need('不建立或保存版本集合' in SETTINGS,
     'help does not state that explicit grouped navigation creates no persistent version collection')

if fail:
    print('COMPARE FAMILY NAVIGATION CONTRACT FAILED')
    for item in fail: print('-', item)
    sys.exit(1)
print('COMPARE FAMILY NAVIGATION CONTRACT PASS')
