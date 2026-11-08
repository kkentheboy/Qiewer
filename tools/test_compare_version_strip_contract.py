#!/usr/bin/env python3
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / "src/main.cpp").read_text(encoding="utf-8")
RUNTIME = (ROOT / "src/compare_session_runtime.h").read_text(encoding="utf-8")
SETTINGS = (ROOT / "src/settings.cpp").read_text(encoding="utf-8")
THUMBNAIL = (ROOT / "thumbnail/QiewerThumbnail.cpp").read_text(encoding="utf-8")

fail=[]
def need(ok,msg):
    if not ok: fail.append(msg)

for token in (
    "CompareVersionStrip", "CompareVersionItem", "VersionItems()", "VersionStripActive()",
    "QueueCompareVersionStripPrefetch", "RebuildCompareVersionStrip",
):
    need(token not in MAIN and token not in RUNTIME, f"retired automatic version-display authority remains: {token}")
for text in ("版本展示区", "智能原图组"):
    need(text not in SETTINGS, f"retired automatic version-group help remains: {text}")
need("std::wstring CompareRuleSuffixForFilename(const std::wstring& filename) const" in MAIN,
     "current-pane suffix label helper missing")
need("DescribeCompareFamilyPath(filename)" in MAIN,
     "pane suffix is not derived from the current filename itself")
need("PrefixRuleActive()" not in MAIN[MAIN.index("std::wstring CompareRuleSuffixForFilename"):MAIN.index("std::wstring BuildCompareFilenamePresentation")],
     "pane suffix still depends on a version-group activation state")
need("role = suffix.empty() ? paneLetter : paneLetter + L\"_\" + suffix;" in MAIN,
     "compare pane badge no longer exposes its own filename suffix")
need("ExtractShellSelection(dataObject, paths, 4u, true)" in THUMBNAIL and
     "paths.size() < maximumPaths" in (ROOT / "src/shell_integration/qiewer_shell_selection.cpp").read_text(encoding="utf-8"),
     "Explorer Compare no longer respects the four-pane bound")
for token in ("ComparePoolItem", "comparePoolItems_", "comparePoolSession_", "对比临时区"):
    need(token not in MAIN and token not in SETTINGS, f"retired hidden compare pool returned: {token}")

if fail:
    print("COMPARE VERSION RETIREMENT CONTRACT FAILED")
    for item in fail: print("-", item)
    sys.exit(1)
print("COMPARE VERSION RETIREMENT CONTRACT PASS")
