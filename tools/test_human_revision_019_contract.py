#!/usr/bin/env python3
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / "src" / "main.cpp").read_text(encoding="utf-8-sig", errors="replace")
FOLDER = (ROOT / "src" / "folder_browse_runtime.h").read_text(encoding="utf-8-sig", errors="replace")


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def block(text, start, end):
    i = text.find(start)
    if i < 0:
        return ""
    j = text.find(end, i + len(start))
    return text[i:] if j < 0 else text[i:j]

# 019-01: accepted search debounce is 250ms; explicit commit stays shared.
require("kThumbnailSearchDebounceMs = 250u" in MAIN, "thumbnail search idle debounce must be 250ms")
require("CommitThumbnailSearchQuery();" in block(MAIN, "void ArmThumbnailSearchDebounce()", "void CommitThumbnailSearchQuery()"),
        "debounce fallback must use shared commit authority")

# 019-02: native EDIT fills the D2D search-field height and repaint includes the
# non-client centering strips in the same synchronous presentation update.
layout = block(MAIN, "void LayoutThumbnailSearchEdit()", "void PersistThumbnailFolderLists()")
require("SetWindowPos(thumbnailSearchEdit_, HWND_TOP, left, fieldTop, width, fieldHeight" in layout,
        "search edit must occupy full search-field height")
require("SWP_FRAMECHANGED" in layout, "search edit layout must refresh non-client centering geometry")
refresh = block(MAIN, "void RefreshThumbnailSearchVisuals()", "void ToggleThumbnailSearchSubfolders()")
require("RDW_ALLCHILDREN | RDW_UPDATENOW" in refresh and "RDW_FRAME | RDW_UPDATENOW" in refresh,
        "search D2D field and native EDIT/non-client padding must refresh in one presentation turn")

# 019-03: subfolder scope is a standalone switch to the right of the search box,
# not a text button inside the orange search surface.
shared_layout = block(MAIN, "NormalThumbnailBrowserChromeLayout BuildThumbnailBrowserChromeLayout(", "NormalThumbnailBrowserChromeLayout BuildNormalThumbnailBrowserChromeLayout() const")
normal_layout = block(MAIN, "NormalThumbnailBrowserChromeLayout BuildNormalThumbnailBrowserChromeLayout() const", "D2D1_RECT_F NormalThumbnailBrowserGridRect() const")
compare_layout = block(MAIN, "NormalThumbnailBrowserChromeLayout BuildCompareThumbnailBrowserChromeLayout(int pane) const", "D2D1_RECT_F CompareThumbnailBrowserGridRect")
require("searchRight" in shared_layout and "searchRecursiveToggle = D2D1::RectF(searchRight + searchScopeGap" in shared_layout,
        "shared subfolder switch must live outside searchField")
require("BuildThumbnailBrowserChromeLayout(" in normal_layout and "BuildThumbnailBrowserChromeLayout(" in compare_layout,
        "normal/compare chrome layouts must delegate to shared BuildThumbnailBrowserChromeLayout")
require("void DrawThumbnailSearchScopeSwitch(" in MAIN, "standalone switch renderer missing")
require('DrawThumbnailText(L"子目录",chrome.searchRecursiveToggle' not in MAIN,
        "old textual subfolder button must be retired")

# 019-04: toggling scope immediately re-searches an existing query.
toggle = block(MAIN, "void ToggleThumbnailSearchSubfolders()", "bool ThumbnailSearchApplied() const noexcept")
for token in (
    "thumbnailSearchIncludeSubfoldersDraft_ = !thumbnailSearchIncludeSubfoldersDraft_;",
    "CancelThumbnailSearchDebounce();",
    "CommitThumbnailSearchQuery();",
    "RefreshThumbnailSearchVisuals();",
):
    require(token in toggle, f"scope switch missing immediate re-search step: {token}")
shared_click = block(MAIN, "bool HandleThumbnailBrowserClick(", "bool HandleNormalThumbnailBrowserClick(")
normal_click = block(MAIN, "bool HandleNormalThumbnailBrowserClick(", "void ToggleViewportThumbnailBrowserAtCursor(")
compare_click = block(MAIN, "bool HitCompareEmptyPicker(", "bool HandleCompareEmptyPickerWheel(")
require("ToggleThumbnailSearchSubfolders();" in shared_click and "HandleThumbnailBrowserClick(-1," in normal_click and "HandleThumbnailBrowserClick(pane," in compare_click,
        "normal/compare scope switches must share immediate re-search authority")

# 019-05: partial root results are explicitly marked incomplete while recursive
# discovery is pending; failure/interruption returns to the existing result set.
require('L"正在搜索子目录…"' in MAIN, "recursive search pending feedback missing")
shared_grid = block(MAIN, "void DrawThumbnailBrowserGrid(", "void DrawNormalThumbnailBrowser()")
normal_grid = block(MAIN, "void DrawNormalThumbnailBrowser()", "void OpenNormalThumbnailSelectionInCompare()")
compare_grid = block(MAIN, "void DrawCompareEmptyPicker(", "std::optional<std::wstring> OpenCompareThumbnailBrowserItem(")
require("DrawThumbnailRecursiveSearchStatus(grid, progress);" in shared_grid and
        "DrawThumbnailBrowserGrid(" in normal_grid and "DrawThumbnailBrowserGrid(" in compare_grid,
        "pending feedback must cover normal and Compare thumbnail grids")
require('L"子目录搜索中断，当前显示已有结果"' in MAIN and
        'L"子目录搜索失败，当前显示已有结果"' in MAIN,
        "recursive search terminal feedback must not imply incomplete results are final")

# 019-06: short-lived in-memory recursive image index cache. It is worker-local,
# bounded by roots/bytes/TTL, and explicit refresh invalidates the current root.
for token in (
    "kThumbnailRecursiveSearchCacheMaxRoots = 3u",
    "kThumbnailRecursiveSearchCacheMaxBytes = 32u * 1024u * 1024u",
    "kThumbnailRecursiveSearchCacheTtlMs = 10u * 60u * 1000u",
    "struct ThumbnailRecursiveIndexCacheEntry",
    "std::vector<ThumbnailRecursiveIndexCacheEntry> thumbnailRecursiveIndexCache",
    "cached->imageFiles",
):
    require(token in MAIN, f"recursive search memory cache missing: {token}")
require("invalidateThumbnailRecursiveSearchCacheRoot" in FOLDER,
        "folder-scan request needs explicit refresh invalidation bit")
queue = block(MAIN, "void QueueThumbnailDirectoryScan(", "void QueueThumbnailRecursiveSearch()")
require("request.invalidateThumbnailRecursiveSearchCacheRoot = refresh;" in queue,
        "explicit directory refresh must invalidate that root's recursive index")

# Large roots may skip caching, but real search must keep its normal traversal path.
worker = block(MAIN, "void StartFolderScanWorker()", "void RequestFolderScanWorkerStop()")
require("cacheable = false;" in worker and "indexFiles.clear();" in worker and
        "std::filesystem::recursive_directory_iterator" in worker,
        "cache overflow must fall back to real recursive search rather than truncate for cache")

# Preserve the post-017 Local live interaction revision field.
require("fullResolutionViewInteractionRevision_ = 0u" in MAIN and
        "++fullResolutionViewInteractionRevision_" in MAIN,
        "019 must preserve the live full-resolution interaction revision authority")

print("PASS: Human Revision 019 search contract")
