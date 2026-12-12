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
need("ExtractShellSelection(dataObject, paths, 64u, true)" in THUMBNAIL and
     "paths.size() < maximumPaths" in (ROOT / "src/shell_integration/qiewer_shell_selection.cpp").read_text(encoding="utf-8"),
     "Explorer Compare no longer accepts up to 64 candidate images")
for token in ("ComparePoolItem", "comparePoolItems_", "comparePoolSession_"):
    need(token not in MAIN and token not in SETTINGS, f"retired legacy compare pool runtime returned: {token}")
need("void DrawCompareCandidateStrip()" in MAIN and "compareSession_.VisibleCandidates()" in MAIN,
     "visible compare temporary candidate strip must read directly from CompareSessionRuntime")
need("compareCollageButton_" not in MAIN and "kButtonCompareCollage" not in MAIN,
     "Compare-to-Collage button must live in the Compare candidate strip, not the Compare toolbar")
need("D2D1_RECT_F collageButton{};" in MAIN and
     "layout.collageButton" in MAIN[MAIN.index("void DrawCompareCandidateStrip()"):MAIN.index("void DrawCompareView()")],
     "Compare candidate strip must expose and render the Compare-to-Collage action button")

# 02A: narrow compare panes must keep a meaningful variant suffix and expose the full name on hover.
filename_compaction = MAIN[MAIN.index("std::wstring CompactCompareFilenameToWidth"):MAIN.index("std::wstring BuildCompareFilenamePresentation")]
need("preferredStemTail.substr(preferredStemTail.size() - keep)" in filename_compaction,
     "narrow compare filename fallback must preserve the version suffix tail")
need("minimumFilenameLane" in MAIN and "variantTailWidth" in MAIN,
     "creation-time pill must yield space to the distinguishing filename suffix")
need("UpdateCompareHudFilenameHover" in MAIN and "compareHudFilenameFullNames_[index] = displayName" in MAIN,
     "compare filename hover must expose the full, untruncated name")
need("compareHudFilenameHoveredPane_" in MAIN and "compareHudFilenameRects_[index] = nameBox" in MAIN,
     "compare filename hover must be tied to the pane's live label rectangle")

if fail:
    print("COMPARE VERSION RETIREMENT CONTRACT FAILED")
    for item in fail: print("-", item)
    sys.exit(1)
print("COMPARE VERSION RETIREMENT CONTRACT PASS")
