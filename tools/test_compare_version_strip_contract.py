#!/usr/bin/env python3
from pathlib import Path
import sys

from viewer_app_source import read_viewer_app_main_body

ROOT = Path(__file__).resolve().parents[1]
MAIN = read_viewer_app_main_body(ROOT)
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
need("role = suffix.empty() ? paneName : paneName + L\"_\" + suffix;" in MAIN,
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

# Task 09: CompareCandidateStrip is a lightweight presentation over the existing
# CompareSessionRuntime candidate pool; it must not introduce a second owner.
strip_layout = MAIN[MAIN.index("CompareCandidateStripLayout BuildCompareCandidateStripLayout()"):
                    MAIN.index("void InvalidateCompareCandidateStripVisuals()")]
strip_prefetch = MAIN[MAIN.index("void QueueCompareCandidateStripPrefetch()"):
                      MAIN.index("void AutoSyncCompareCandidateStripOnEntry()")]
collage_draw = MAIN[MAIN.index("void DrawCompareCandidateStripCollageButton("):
                     MAIN.index("void DrawCompareCandidateStripDropHighlight(")]
strip_draw = MAIN[MAIN.index("void DrawCompareCandidateStrip()"):
                  MAIN.index("void DrawCompareView()")]
strip_mouse_up = MAIN[MAIN.index("void HandleCompareCandidateStripLeftButtonUp("):
                      MAIN.index("bool HandleCompareCandidateStripDoubleClick(")]
strip_wheel = MAIN[MAIN.index("bool HandleCompareCandidateStripWheel("):
                   MAIN.index("bool ShowCompareCandidateStripContextMenu(")]
strip_menu = MAIN[MAIN.index("bool ShowCompareCandidateStripContextMenu("):
                  MAIN.index("ID2D1Bitmap* CompareCandidateStripBitmapForPath(")]
need("const float cellSize = UiF(62.0f)" in strip_layout and "const float height = UiF(78.0f)" in strip_layout,
     "task 09 must preserve the 62-DIP candidate cell and 78-DIP dock geometry baseline")
need("std::min<std::size_t>(24u, candidates.size())" in strip_prefetch and "start + 24u" in strip_prefetch and
     "const auto layout = BuildCompareCandidateStripLayout()" in strip_prefetch and
     "layout.firstIndex" in strip_prefetch,
     "candidate strip must prefetch the clamped visible 24-path window, not decode all 64 candidates")
need("compareSession_.VisibleCandidates()" in strip_layout and "compareSession_.VisibleCandidates()" in strip_draw,
     "candidate strip must project the existing CompareSessionRuntime pool directly")
need("layout.totalCount" in strip_layout and "layout.firstIndex" in strip_layout and
     "std::min<std::size_t>(24u, std::max<std::size_t>" in strip_layout,
     "candidate strip layout must support 0/1/64 candidates while keeping the visible window within the 24-item prefetch budget")
need("HandleCompareCandidateStripWheel" in MAIN and "compareCandidateStripScrollIndex_" in strip_wheel and
     "QueueCompareCandidateStripPrefetch()" in strip_wheel,
     "horizontal candidate navigation must advance the scroll window and prefetch only that window")
need("SwapCompareCandidateStripCells" in strip_mouse_up and "CompareDropTargetKind::ReplacePane" in strip_mouse_up and
     "CompareDropTargetKind::ExpandEdge" in strip_mouse_up,
     "candidate strip must preserve drag reorder, pane replacement and edge expansion")
need("HandleCompareCandidateStripDoubleClick" in MAIN and "CompareLayout::SingleFlip" in strip_mouse_up,
     "double-click and SingleFlip candidate selection must retain their existing routes")
need("kCompareCandidateStripFillActive" in strip_menu and "kCompareCandidateStripReveal" in strip_menu and
     "kCompareCandidateStripRemove" in strip_menu,
     "candidate context menu must retain fill-active, reveal-source and remove actions")
need("DrawCompareCandidateStripCollageButton" in strip_draw and
     "qiewer::lucide::Icon::Grid2x2" in collage_draw and "L\"拼合\"" in collage_draw,
     "Compare candidate strip Collage action must be icon-first with its concise existing label")
need("DrawThumbnailMissingPlaceholder(cell" in strip_draw and "DrawThumbnailMissingBadge(cell" in strip_draw and
     "DrawThumbnailLoadFailurePlaceholder(cell" in strip_draw and "DrawThumbnailLoadingPlaceholder(cell" in strip_draw,
     "candidate cells must distinguish missing, failed and in-flight thumbnail states")
need("layout.expandChevron" in strip_layout and "qiewer::lucide::Icon::ChevronUp" in strip_draw,
     "collapsed count pill must use a vector chevron rather than a font-dependent triangle glyph")
clear_compare = MAIN[MAIN.index("void ClearComparePanes()"):
                     MAIN.index("void RefreshCompareLayoutButtonVisuals()")]
need("ClearCompareCandidateStripState()" in clear_compare and "compareSession_.ClearCandidatePool()" in clear_compare,
     "Compare exit must continue to clear candidate strip UI state and the session-owned candidate pool")
append_candidate = RUNTIME[RUNTIME.index("bool AppendCandidate("):
                           RUNTIME.index("bool ExcludeCandidate(")]
need(append_candidate.index("for (const auto& existing") < append_candidate.index("candidatePool_.size() >= kCandidatePoolLimit"),
     "duplicate candidate restoration must remain idempotent when the 64-path pool is full")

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
