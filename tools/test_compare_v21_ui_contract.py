from pathlib import Path
import re

from viewer_app_source import read_viewer_app_main_body

ROOT = Path(__file__).resolve().parents[1]
MAIN = read_viewer_app_main_body(ROOT)
SESSION = (ROOT / "src" / "compare_session_runtime.h").read_text(encoding="utf-8")


def require(condition: bool, reason: str) -> None:
    if not condition:
        raise AssertionError(reason)


def block(source: str, start: str, end: str) -> str:
    a = source.find(start)
    if a < 0:
        raise AssertionError(f"missing block start: {start!r}")
    b = source.find(end, a + len(start))
    if b < 0:
        raise AssertionError(f"missing block end: {end!r}")
    return source[a:b]


# 06 — toolbar animation snapshot, tool rail and exit reveal use one visual/input authority.
rail = block(MAIN, "void LayoutEditorToolRailForVisualTick(", "void PrimeEditorToolRailForEntryAnimation(")
require("std::array<RECT, 5> targets" in rail and "std::array<bool, 5> fits" in rail,
        "tool rail must calculate all target rectangles and fits before changing HWNDs")
require(rail.index("for (std::size_t i = 0; i < railControls.size(); ++i) {") <
        rail.index("if (!fits[i]) SetControlVisibleIfChanged") <
        rail.index("MoveControlIfChanged(railControls[i]"),
        "tool rail must retire non-fitting children before positioning and showing fitting children")
require("for (HWND control : railControls) SetControlVisibleIfChanged(control, false)" not in rail,
        "tool rail must not hide/re-show all controls on every animation tick")
snapshot = block(MAIN, "void CaptureToolbarAnimationSnapshot(", "void MoveToolbarControlsForAnimation(")
require("CreateToolbarSnapshotBitmap(base, controls)" in snapshot and "snapshotControls.erase" not in snapshot,
        "toolbar transition snapshot must retain the pencil in the same control projection")
require("autoOptimizeButton_" in block(MAIN, "void LayoutToolbarButtons()", "void UpdateToolbarState()"),
        "pencil button must remain a normal visible owner-drawn toolbar control")
cursor = block(MAIN, "void UpdateToolbarAutoHideFromCursor()", "void CaptureToolbarControlsForAnimation(")
require("genuinelyMoved" in cursor and "toolbarRevealWaitsForMovement_" in cursor,
        "toolbar reveal must require genuine pointer movement after editor exit")
exit_reveal = block(MAIN, "void ArmToolbarRevealAfterEditorExit()", "void HideToolbarForViewportTransform()")
require("toolbarIdleHideCursor_ = cursor" in exit_reveal and
        "toolbarRevealBlockedUntilZoneExit_" in exit_reveal and
        "toolbarRevealBlockedUntilZoneExit_ = true" not in exit_reveal and
        "toolbarRevealMovementTolerancePx_ = 0" in exit_reveal,
        "editor exit must reuse the existing motion baseline without arming a new zone-exit block")


# 07 — all five layouts retain role mapping, active-pane feedback, operations and image semantics.
layout_enum = re.search(r"enum class CompareLayout\s*\{([^}]*)\}", SESSION, re.S)
require(layout_enum is not None, "CompareSessionRuntime layout enum is missing")
for name in ("SingleFlip", "TwoVertical", "TwoHorizontal", "ThreeColumns", "FourGrid"):
    require(name in layout_enum.group(1), f"Compare layout {name} is missing")
role_layout = block(MAIN, "std::array<CompareRole, 4> BuildCompareLayoutRoles(", "CompareRole CompareRoleAtPane(")
for token in ("CompareLayout::SingleFlip", "CompareLayout::TwoVertical", "CompareLayout::TwoHorizontal",
              "CompareLayout::ThreeColumns", "CompareLayout::FourGrid", "CompareRole::Original",
              "CompareRole::Compare1", "CompareRole::Compare2", "CompareRole::Compare3"):
    require(token in role_layout, f"layout role projection lost {token}")
pane_count = block(MAIN, "int ComparePaneCount() const", "std::array<CompareRole, 4> CompareLayoutRoles() const")
for token in ("CompareLayout::SingleFlip: return 1", "CompareLayout::ThreeColumns: return 3",
              "CompareLayout::FourGrid: return 4", "CompareLayout::TwoVertical:",
              "CompareLayout::TwoHorizontal: return 2"):
    require(token in pane_count, f"Compare visible pane count mapping missing {token}")
rect_layout = block(MAIN, "std::array<D2D1_RECT_F, 4> ComparePaneRectsForLayout(",
                    "std::array<D2D1_RECT_F, 4> ComparePaneRects() const")
for token in ("CompareLayout::SingleFlip", "CompareLayout::ThreeColumns", "CompareLayout::FourGrid",
              "CompareLayout::TwoHorizontal", "CompareLayout::TwoVertical"):
    require(token in rect_layout, f"pane geometry missing {token}")
require("UpdateCompareActivePaneFromPointer" in MAIN and "compareSession_.SetActivePane(pane)" in MAIN,
        "pointer targeting must update only the session-owned active pane")
key_dispatch = block(MAIN, "void HandleKey(WPARAM key)", "void StartClearCachesAsync(HWND requester)")
require("UpdateCompareActivePaneFromPointer(pointer.x, pointer.y)" in key_dispatch and
        "ResolveKeyRoute(BuildCurrentKeyRouteContext()" in MAIN,
        "pane-local shortcuts must resolve against the pointer-targeted active pane")
curtain_drag = block(MAIN, "bool CompareCurtainDividerHit(int x, int y) const", "bool DrawCompareCurtainView(")
require("UiF(12.0f)" in curtain_drag and "UpdateCompareCurtainPosition(int x, int y)" in curtain_drag,
        "Compare curtain divider hit target and drag position must remain DPI-scaled")
require("BeginPointerInteraction(fasticc::PointerInteractionOwner::CompareCurtain)" in MAIN,
        "Compare curtain divider drag must retain its pointer capture owner")
compare_paint = block(MAIN, "void DrawCompareView()", "bool EnsureChromaCheckerBrush()")
for token in ("CompareRoleImageLabel(visualRole)", "activeComparePane", "kBrandLightFill",
              "maximumRoleWidth", "kPrimarySubmit", "DrawComparePaneInfo(pane, side, roleBox)", "divider"):
    require(token in compare_paint, f"Compare pane paint is missing {token}")
require("case CompareRole::Original: return L\"原图\";" in MAIN and
        all(f'case CompareRole::{role}: return L"对比{index}";' in MAIN
            for role, index in (("Compare1", 1), ("Compare2", 2), ("Compare3", 3))),
        "persistent pane tags must identify 原图 and each of the three comparison roles")
compare_commands = block(MAIN, "bool HandleCompareCommand(UINT id", "bool HandleSequenceCommand(")
require("compareSession_.SetSyncOperations(!compareSession_.SyncOperations())" in compare_commands and
        "compareSession_.SetFollowNavigation(!compareSession_.FollowNavigation())" in compare_commands,
        "Compare sync and follow controls must remain wired to CompareSessionRuntime")
difference_key = block(MAIN, "// DifferencePreview hold gesture", "if (routeOwner == fasticc::KeyRouteOwner::CompressionCompareMode) return;")
require("ShortcutMatches(settings_.shortcutDifferencePreview, key)" in difference_key and
        "BeginCompareDifferencePreview()" in difference_key,
        "difference heatmap shortcut must remain routed through the existing preview owner")
pane_info = block(MAIN, "void DrawComparePaneInfo(", "void DrawCompareView()")
for token in ("CanSwitchCompareFormat(index)", "CompareCmykProofVisible(index)",
              "CompareRawJpegCounterpart(index)", "DisplayFormatName(path)", "DrawFileInfoCard",
              "BuildCompareFilenamePresentation", "minimumFilenameLane", "nameLimit"):
    require(token in pane_info, f"Compare source card lost {token}")
pane_hit = block(MAIN, "int ComparePaneAtPoint(int x, int y) const", "bool CompareCurtainDividerHit(")
require("ToolbarPanelContainsPoint(x, y)" in pane_hit and "CompareCandidateStripContainsPoint(x, y)" in pane_hit,
        "pane hit testing must keep floating toolbar and candidate strip as higher-priority owners")


# 08 — each pane picker has a named target, dismiss/reopen semantics and shared browser chrome.
chrome_layout = block(MAIN, "struct NormalThumbnailBrowserChromeLayout", "float ThumbnailSidebarVisibilityProgress()")
require("pickerHeader" in chrome_layout and "pickerCloseButton" in chrome_layout and "pickerTitle" in chrome_layout,
        "Compare pane picker needs a dedicated target header and close hit rectangle")
build_chrome = block(MAIN, "NormalThumbnailBrowserChromeLayout BuildThumbnailBrowserChromeLayout(",
                     "NormalThumbnailBrowserChromeLayout BuildNormalThumbnailBrowserChromeLayout() const")
require("CompareRoleImageLabel(CompareRoleAtPane(comparePane))" in build_chrome and
        "L\" · 选择图片\"" in build_chrome and "chromeTop" in build_chrome,
        "picker title must name the target role and keep the normal path/search rows below it")
paint_chrome = block(MAIN, "void DrawThumbnailBrowserChrome(", "void DrawNormalThumbnailBrowserChrome(")
require("chrome.pickerTitle" in paint_chrome and "chrome.pickerCloseButton" in paint_chrome and
        "DrawThumbnailSearchClearIcon(chrome.pickerCloseButton, muted)" in paint_chrome,
        "Compare picker header and close affordance must be painted")
click_chrome = block(MAIN, "bool HandleThumbnailBrowserClick(int comparePane", "bool HandleNormalThumbnailBrowserClick(")
require("hitChrome(chrome.pickerCloseButton)" in click_chrome and
        "CloseCompareThumbnailBrowser(comparePane, false)" in click_chrome and
        "suppressViewportDoubleClickUntil_" in click_chrome,
        "picker close button must route to the target pane and suppress the second click of a double-click")
state = block(MAIN, "struct ThumbnailBrowserState", "NormalThumbnailBrowserChromeLayout BuildNormalThumbnailBrowserChromeLayout() const")
require("suppressAutomaticEmptyPicker" in state and "suppressAutomaticEmptyPicker = false" in state,
        "per-pane state must remember explicit dismissal of an automatically shown empty picker")
shows = block(MAIN, "bool ComparePaneShowsThumbnailBrowser(int pane)", "int OtherComparePaneForDisplayedPath(")
require("suppressAutomaticEmptyPicker" in shows and "ComparePaneIsEmptyReplaceable(pane)" in shows,
        "an explicitly dismissed empty pane must not immediately reopen its automatic picker")
close_picker = block(MAIN, "void CloseCompareThumbnailBrowser(int pane", "bool NormalThumbnailBrowserTransitionAnimating()")
require("state.suppressAutomaticEmptyPicker = true" in close_picker and
        "BeginCompareThumbnailBrowserTransition(pane, true)" in close_picker,
        "automatic and explicit picker close paths must converge on the existing transition lifecycle")
input_owner = block(MAIN, "int ThumbnailInputComparePane() const", "void CloseThumbnailInputOwner()")
require("Automatically displayed empty-pane pickers" in input_owner and
        "for (int pane = 0; pane < ComparePaneCount(); ++pane)" in input_owner,
        "Escape keyboard ownership must include an automatic picker before search focus/hover")
escape = block(MAIN, "bool HandleThumbnailSearchEscape()", "std::vector<std::wstring> ThumbnailInputCandidates()")
require("CloseThumbnailInputOwner()" in escape and
        escape.index("contextPopupWindow_") < escape.index("normalThumbnailSortExpanded_") <
        escape.index("thumbnailQuickFilterPopup_") < escape.index("normalThumbnailFilterExpanded_") <
        escape.index("ThumbnailEscapeDecision") < escape.index("CloseThumbnailInputOwner()"),
        "Escape must preserve popup, sort, quick-filter, filter and search priority before closing the picker")
close_owner = block(MAIN, "void CloseThumbnailInputOwner()", "bool HandleThumbnailSearchEscape()")
require("CloseCompareThumbnailBrowser(pane)" in close_owner and "ExitCompareWorkspace()" not in close_owner,
        "Escape on a pane picker must close that picker instead of exiting Compare")
click_empty = block(MAIN, "void HandleLeftButtonDown(", "bool UpdateEditorHistoryHover(")
require("!ComparePaneShowsThumbnailBrowser(pane)" in click_empty and "ToggleCompareThumbnailBrowser(pane)" in click_empty and
        "suppressViewportDoubleClickUntil_" in click_empty,
        "a dismissed empty pane must be clickable to reopen its picker without the second double-click selecting a card")
loading = block(MAIN, "void DrawThumbnailLoadingPlaceholder(", "void DrawThumbnailMissingPlaceholder(")
require("加载中…" in loading and "FillEllipse" in loading,
        "thumbnail loading state needs an explicit visual distinct from empty/error")
grid = block(MAIN, "void DrawThumbnailBrowserGrid(", "void DrawNormalThumbnailBrowser(")
for token in ("DrawThumbnailMissingPlaceholder", "DrawThumbnailLoadFailurePlaceholder",
              "DrawThumbnailLoadingPlaceholder", "ThumbnailPrefetchFailedForCurrentEpoch"):
    require(token in grid, f"thumbnail card state projection missing {token}")
require("CompareEmptyPickerCandidateIndices(int pane)" in MAIN and
        "ThumbnailBrowserChildFolders()" in MAIN and "CompareRoleImageLabel(CompareRoleAtPane(otherPane))" in MAIN,
        "Compare picker must reuse FolderBrowseRuntime candidates/folders and consistent role badges")
require("DrawThumbnailCardLabel(cell, ThumbnailFilename(path), browserTextBrush)" in grid and
        "SetThumbnailFilenameTooltip(tooltipPath" in MAIN and
        "UpdateCompareThumbnailBrowserHover(int x, int y)" in MAIN,
        "long thumbnail names must ellipsize on-card and retain full-path hover tooltips")
require("normalThumbnailMarqueeActive_" in grid and "NormalThumbnailSelectionContains(path)" in grid and
        "currentOutline" in grid,
        "thumbnail card must distinguish drag selection, selected and current-target states")
require("fasticc::FolderBrowseRuntime folderBrowse_" in MAIN and
        "layout.addressBar" in build_chrome and "layout.searchField" in build_chrome and
        "layout.filterButton" in build_chrome and "layout.sortButton" in build_chrome and
        "layout.resultCountLabel" in build_chrome and "layout.size" in build_chrome,
        "Compare picker must reuse normal-browser path, search, filter, sort, count and thumbnail-size controls")
require("DrawThumbnailSidebarFolderIcon" in paint_chrome and "DrawThumbnailSidebarChevron" in paint_chrome and
        "ThumbnailSidebarHitAtPointInLayout" in MAIN,
        "Compare picker must retain the shared folder sidebar/tree")
drop = block(MAIN, "void HandleDroppedImagePath(", "void HandleDroppedImagePaths(")
require("ResolveCompareDropTarget(point, allowEdgeExpand)" in drop and
        "CompareDropTargetKind::ReplacePane" in drop and "StartCompareLoad(selected, target.replacePane" in drop,
        "external drops must still target the pane under the pointer")
menu = block(MAIN, "bool ShowThumbnailBrowserContextMenu(", "void UpdateNormalThumbnailBrowserHover(")
require("if (compact)" in menu and "CompareThumbnailBrowserItemAtPoint(comparePane" in menu and
        "CompareThumbnailContextMenu" in menu and "NormalThumbnailContextMenu" in menu,
        "Compare thumbnail context actions must keep their pane target and export provenance separate from normal browsing")
require("ShowNormalThumbnailBrowserContextMenu(" in MAIN and
        "ShowCompareThumbnailBrowserContextMenu(" in MAIN and
        "ShowComparePaneContextMenu(" in MAIN,
        "normal thumbnail, Compare thumbnail and pane context-menu routes must remain separate")

print("PASS: Qiewer UI v2.1 tasks 06–08 Compare/toolbar contract")
