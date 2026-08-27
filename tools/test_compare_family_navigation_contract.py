#!/usr/bin/env python3
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / 'src/main.cpp').read_text(encoding='utf-8')
FAMILY = (ROOT / 'src/compare_family.cpp').read_text(encoding='utf-8')
SETTINGS = (ROOT / 'src/settings.cpp').read_text(encoding='utf-8')
fail=[]

def need(ok,msg):
    if not ok: fail.append(msg)

need('#include "compare_family.h"' in MAIN, 'main does not use the shared compare-family parser')
need('return fasticc::DescribeCompareFamilyPath(path).familyKey;' in MAIN,
     'legacy compare-prefix parser still owns family grouping')
need('rfind(L"__")' in FAMILY and 'ParseStrongIndexed' in FAMILY,
     'strong __00_original/__01_variant family rule missing')
need('ordinalEnd' in FAMILY and 'ParseOrdinal(tail.substr(0u, ordinalEnd))' in FAMILY and
     'variantOffset' in FAMILY,
     'indexed variant ordinal/role extraction missing')
need('find_last_of(L"_-")' in FAMILY and 'IsKnownVariantToken' in FAMILY,
     'generic a_1/a_final fallback missing')
need("stem.find(L'_')" not in MAIN and "stem.find(L'-')" not in MAIN,
     'old first separator family split survived')
need('currentCompareDescriptor' in MAIN and 'partnerBelongsToCurrentFamily' in MAIN and
     'currentCompareDescriptor, true' in MAIN,
     'Ctrl+arrow does not preserve the current comparison variant role')
need('currentOriginalDescriptor' in MAIN and 'FindAdjacentCompareFamilyBasePath' in MAIN,
     'adjacent family navigation does not preserve the Original pane role')
arrow_start = MAIN.index("if (workspaceMode_ == WorkspaceMode::Compare &&\n            (key == VK_LEFT || key == VK_RIGHT))")
arrow_end = MAIN.index("if (workspaceMode_ == WorkspaceMode::Compare && key == VK_ESCAPE)", arrow_start)
arrow_branch = MAIN[arrow_start:arrow_end]
need('if (control) {' in arrow_branch and
     'NavigateCompareFamily(key == VK_LEFT ? -1 : 1);' in arrow_branch and
     'NavigateSingleComparePane(key == VK_LEFT ? -1 : 1);' in arrow_branch,
     'plain arrows must navigate one pane while Ctrl+arrows navigate an original family')
single_start = MAIN.index('void NavigateSingleComparePane(int direction)')
single_end = MAIN.index('bool DetectSequenceForCurrent', single_start)
single_navigation = MAIN[single_start:single_end]
need('workspaceMode_ != WorkspaceMode::Compare' in single_navigation and
     'NavigateCompareFamily(direction);' not in single_navigation,
     'single-pane navigation must not promote ordinary arrows to a family transition')
need('variantLabel' in FAMILY and 'VariantDisplayLabel' in FAMILY and 'PreviousMeaningfulField' in FAMILY,
     'compare version display-label extraction is missing')
need('CompareVersionDisplayLabel(' in MAIN and 'familyDescriptor' in MAIN and
     'paneLetter + L"_" + version' in MAIN,
     'compare top-left role badge does not switch to detected version suffix')
need('上一张原图组 / 下一张原图组' in MAIN and '上一张原图组 / 下一张原图组' in SETTINGS,
     'compare-mode guidance does not describe source-family navigation')
need('文件名首段' not in SETTINGS and '__00_original / __01_v72' in SETTINGS,
     'help still documents the obsolete first-separator grouping rule')

if fail:
    print('COMPARE FAMILY NAVIGATION CONTRACT FAILED')
    for item in fail: print('-', item)
    sys.exit(1)
print('COMPARE FAMILY NAVIGATION CONTRACT PASS')
