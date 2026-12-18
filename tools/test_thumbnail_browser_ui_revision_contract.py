from pathlib import Path

from viewer_app_source import read_viewer_app_main_body

ROOT = Path(__file__).resolve().parents[1]
MAIN = read_viewer_app_main_body(ROOT)
FOLDER = (ROOT / 'src' / 'folder_browse_runtime.h').read_text(encoding='utf-8')
CACHE = (ROOT / 'src' / 'image_cache_runtime.h').read_text(encoding='utf-8')


def require(token: str, reason: str, source: str = MAIN) -> None:
    if token not in source:
        raise AssertionError(f'{reason}: missing {token!r}')


# Top controls expand/collapse in-place. Native popup menus are deliberately retired.
def fn_slice(start: str, end: str) -> str:
    i = MAIN.index(start)
    return MAIN[i:MAIN.index(end, i + len(start))]


shared_click = fn_slice('bool HandleThumbnailBrowserClick(', 'bool HandleNormalThumbnailBrowserClick(')
normal_click = fn_slice('bool HandleNormalThumbnailBrowserClick(', 'void ToggleViewportThumbnailBrowserAtCursor(')
compare_click = fn_slice('bool HitCompareEmptyPicker(', 'bool HandleCompareEmptyPickerWheel(')
shared_chrome_draw = fn_slice('void DrawThumbnailBrowserChrome(', 'void DrawNormalThumbnailBrowserChrome(')
normal_chrome_draw = fn_slice('void DrawNormalThumbnailBrowserChrome(', 'void InvalidateNormalThumbnailBrowserCandidateCache()')
compare_chrome_draw = fn_slice('void DrawCompareThumbnailBrowserChrome(', 'const std::vector<std::size_t>& CompareEmptyPickerCandidateIndices(')
shared_grid_draw = fn_slice('void DrawThumbnailBrowserGrid(', 'void DrawNormalThumbnailBrowser()')
normal_grid_draw = fn_slice('void DrawNormalThumbnailBrowser()', 'bool HandleThumbnailBrowserWheel(')
compare_grid_draw = fn_slice('void DrawCompareEmptyPicker(', 'std::optional<std::wstring> OpenCompareThumbnailBrowserItem(')
require('const bool opening = !normalThumbnailFilterExpanded_ || (compact && previousActivePane != comparePane);', 'filter button must toggle its inline panel through centralized popup lifecycle', shared_click)
require('const bool opening = !normalThumbnailSortExpanded_ || (compact && previousActivePane != comparePane);', 'sort button must toggle its inline panel through centralized popup lifecycle', shared_click)
require('HandleThumbnailBrowserClick(-1,', 'normal click handler must delegate to shared click authority', normal_click)
require('HandleThumbnailBrowserClick(pane,', 'compare click handler must delegate to shared click authority', compare_click)
require('CloseThumbnailPopupPanels(false);', 'filter/sort toggle must centrally retire native popup controls')
require('D2D1_RECT_F searchButton{};', 'Explorer-style top search needs a dedicated submit target')
require('layout.searchButton = D2D1::RectF', 'search button must be separate from the native search edit')
require('LayoutThumbnailSearchEdit();', 'native top search edit must be laid out with the thumbnail chrome')
if 'ShowThumbnailFilterMenu(' in MAIN or 'ShowThumbnailSortMenu(' in MAIN:
    raise AssertionError('thumbnail filter/sort must not fall back to native popup-menu helpers')
require('DrawThumbnailFilterPanel(chrome, progress);', 'inline filter panel must be painted', shared_chrome_draw)
require('DrawThumbnailSortPanel(chrome, progress);', 'inline sort panel must be painted', shared_chrome_draw)

# Photo metadata and the folder sidebar keep separate saved preferences.
require('SetThumbnailSidebarExpanded(!settings_.thumbnailSidebarExpanded);', 'sidebar arrow must use its own saved preference')
require('settings_.fileDetailsHidden = fileDetailsHidden_;', 'H must save photo metadata visibility')
info_click = fn_slice('bool HandleCurrentImageInfoClick(', 'bool NormalViewLockPillContainsPoint(')
require('currentImageInfoExpanded_ = !currentImageInfoExpanded_;',
        'clicking the metadata HUD must toggle its compact/expanded state', info_click)
require('currentImageInfoExpandedPath_ = CurrentImageInfoExpansionKey();',
        'expanded metadata must remain bound to the current source path', info_click)
info_draw = fn_slice('void DrawCurrentImageInfo(const D2D1_RECT_F&)', 'void Paint()')
require('cardSpec.expansionProgress = CurrentImageInfoExpansionProgress();',
        'metadata HUD painter must consume the compact/expanded transition progress', info_draw)
require('AppendFileInfoDetailRow(cardSpec, L"宽高比"',
        'expanded metadata HUD must reveal detail rows instead of changing the compact summary', info_draw)
if 'settings_.thumbnailSidebarExpanded = !fileDetailsHidden_' in MAIN:
    raise AssertionError('photo metadata visibility must not overwrite the folder sidebar')
require('kThumbnailSidebarTransitionDurationMs = 150', 'sidebar slide must stay short/simple')
require('EaseOutCubic(t)', 'sidebar slide must use eased progress')
require('(layout.canvas.bottom - contentTop - toggleHeight) * 0.5f', 'normal sidebar handle must be vertically centered')
require('(layout.canvas.bottom - contentTop - toggleHeight) * 0.5f', 'compare sidebar handle must use the same centered formula')

# Hierarchy and pinned original-information card.
require('D2D1_RECT_F addressBar{};', 'thumbnail chrome must expose an Explorer-style address bar')
require('DrawThumbnailAddressText(', 'current path must move to the top address bar', shared_chrome_draw)
require('ThumbnailCommittedDirectory()', 'top address bar must read committed directory', shared_chrome_draw)
require('chrome.addressBar', 'top address bar rect must be used', shared_chrome_draw)
require('BuildThumbnailSidebarTreeRows', 'sidebar must build Explorer-like hierarchy rows')
require('thumbnailTreeLevels', 'thumbnail worker must provide sibling levels for the active path')
require('L"最近文件夹"', 'recent-folder heading is missing')
require('L"常用文件夹"', 'favorites heading is missing')
require('ThumbnailSidebarFavoriteRows', 'favorites rows are missing')
require('ThumbnailSidebarRecentRows', 'recent-folder rows are missing')
require('ThumbnailRecentFolders()', 'recent-folder rows must use the runtime recent-folder source')
favorite_rows = MAIN[MAIN.index('std::vector<std::wstring> ThumbnailSidebarFavoriteRows('):
                      MAIN.index('std::vector<std::wstring> ThumbnailSidebarRecentRows(')]
if 'ThumbnailFrequentFolders()' in favorite_rows:
    raise AssertionError('frequent folders must not be merged into the Favorites section')
require('DrawThumbnailText(L"最近文件夹"', 'shared chrome must render recent-folder heading', shared_chrome_draw)
require('DrawThumbnailBrowserChrome(', 'normal chrome must delegate to shared chrome painter', normal_chrome_draw)
require('DrawThumbnailBrowserChrome(', 'compare chrome must delegate to shared chrome painter', compare_chrome_draw)
require('GetLogicalDriveStringsW', 'sidebar root level must enumerate sibling Windows drive roots')
require('ThumbnailLogicalDriveRoots()', 'sidebar tree must use the logical-drive root list')
require('chrome.sidebarContent.bottom - cardHeight - cardMargin',
        'normal/compare original-info card must stay pinned to the toolbar-safe sidebar bottom-left', shared_chrome_draw)
require('L"原图信息"', 'pinned original-image information title is missing')

# Removed add-file tile. The browser now mixes real child folders and real image candidates.
if 'DrawThumbnailCardLabel(cell, L"添加文件"' in MAIN:
    raise AssertionError('removed add-file tile returned')
require('std::vector<std::wstring> thumbnailDirectories;', 'thumbnail-only folder scan must return child directories')
require('const std::vector<std::wstring>& ThumbnailBrowserChildFolders() const noexcept',
        'thumbnail browser needs one child-folder source for sidebar and grid')
require('DrawThumbnailFolderGlyph(imageRect, progress);', 'normal thumbnail grid must render folder cells')
require('NavigateThumbnailBrowserToFolder(folders[item], true);', 'normal thumbnail folder cell must be navigable')
require('const std::size_t totalItems = folders.size() + candidates.size();',
        'grid geometry must include child folders as real items')

# Breadcrumbs must not duplicate a drive/root entry, and current-image information must use already-loaded dimensions.
require('if (parent.empty() || parent == current) break;', 'breadcrumb ascent must stop before duplicating a filesystem root')
require('result.erase(std::unique(result.begin(), result.end()', 'breadcrumb list must de-duplicate equivalent paths')
require('ThumbnailReferenceDimensions(infoPath, preferredImage)', 'normal/compare info cards must share loaded/source dimension helper', shared_chrome_draw)
require('compareSession_.PaneImage()', 'compare info card must use loaded pane image dimensions', shared_chrome_draw)
if '分辨率读取中' in MAIN:
    raise AssertionError('visible info card must not show a misleading resolution-reading placeholder for an already loaded image')

# Folder changes are presentation-atomic: keep the old tree/grid until the new worker result commits.
require('normalThumbnailBrowseCommittedDirectory_', 'sidebar needs a committed directory separate from pending navigation')
require('normalThumbnailBrowseTreeLevels_ = std::move(result->thumbnailTreeLevels);',
        'folder tree must swap atomically with the scan result')
if 'normalThumbnailBrowseFolders_.clear();\n            InvalidateNormalThumbnailBrowserCandidateCache();' in MAIN:
    raise AssertionError('folder navigation must not clear sidebar/grid before async scan commit')

# Thumbnail -> large-image transition must not switch from thumbnail to full bitmap mid-animation.
require('transitionUsesCommittedBitmap', 'thumbnail close transition needs a frozen bitmap-source choice')
require('transitionInitialPathGeneration', 'thumbnail close must stay bound to the selected async path request')
require('folderBrowse_.InitialPathResolvePending()', 'thumbnail close must hold the selected proxy while the selected path is still resolving')
require('normalThumbnailBrowserState_.transitionUsesCommittedBitmap &&',
        'normal thumbnail transition must freeze the selected presentation source')
require('compareThumbnailBrowserStates_[roleIndex].transitionUsesCommittedBitmap &&',
        'compare thumbnail transition must freeze the selected presentation source')

# Hover feedback is required across chrome, popup choices, folder rows and grid cards.
require('bool ThumbnailChromeHovered(const D2D1_RECT_F& rect) const', 'shared thumbnail hover authority is missing')
require('ThumbnailPopupHovered(r)', 'filter/sort popup choices need popup-owned hover feedback')
require('!state.closing && state.hoverItem && *state.hoverItem == item', 'normal/compare thumbnail cards must share hover feedback', shared_grid_draw)
if not ('NormalThumbnailSelectionContains(path)' in shared_grid_draw and
        'SamePath(path, CurrentSourcePath())' in shared_grid_draw and
        'normalThumbnailFocusedItem_' in shared_grid_draw and
        'normalThumbnailMarqueeActive_' in shared_grid_draw):
    raise AssertionError('thumbnail cards must distinguish multiselection, current image, keyboard focus and drag-marquee states')
if not ('kBrandAccent.Rf()' in shared_grid_draw and
        'DrawRoundedRectangle(D2D1::RoundedRect(cell, cardRadius, cardRadius), accent, UiF(1.5f))' in shared_grid_draw and
        'DrawRoundedRectangle(D2D1::RoundedRect(cell, cardRadius, cardRadius), currentOutline, UiF(1.5f))' in shared_grid_draw):
    raise AssertionError('current/selected cards must share the thin 1.5-DIP brand-orange outline')
if not ('placeholderFill' in shared_grid_draw and 'ThumbnailPrefetchFailedForCurrentEpoch(path)' in shared_grid_draw and
        'DrawThumbnailLoadFailurePlaceholder(imageRect, progress)' in shared_grid_draw):
    raise AssertionError('thumbnail cards must distinguish pending placeholders from terminal decode failures')
if not ('ThumbnailPrefetchMissingForCurrentEpoch(path)' in shared_grid_draw and
        'DrawThumbnailMissingPlaceholder(imageRect, progress)' in shared_grid_draw and
        'DrawThumbnailMissingBadge(imageRect, progress)' in shared_grid_draw):
    raise AssertionError('thumbnail cards must distinguish a missing source from a decode failure, including a cached preview')
require('IsPrefetchMissingForEpoch', 'cache runtime must expose a path/epoch-scoped missing-source state', CACHE)
require('prefetchMissingEpoch_', 'missing-source markers must remain inside existing prefetch ownership', CACHE)
require('IsMissingThumbnailSourcePath(request.path)', 'missing files must be classified on the prefetch worker, not probed from paint', MAIN)
require('GetFileAttributesW(request.path.c_str())',
        'the existing thumbnail metadata worker must also detect missing sources when a cached thumbnail avoids decoding')
if any(token in shared_grid_draw for token in ('GetFileAttributesW(', 'IsMissingThumbnailSourcePath(', 'ProbeImageHeaderDimensions(')):
    raise AssertionError('thumbnail paint must only read published cache metadata; filesystem/WIC probes stay on workers')
require('imageCache_.SetPrefetchMissingForEpoch(key, epoch, entry.sourceMissing)',
        'the metadata probe must publish/clear missing state through the existing cache owner')
require('result->prefetchEpoch = prefetchEpoch',
        'asynchronous missing-state results must retain the prefetch epoch they were created under')
require('thumbnailDimensionProbeEpoch_ != prefetchEpoch',
        'probe de-duplication must reset when the cache epoch changes')
require('result->prefetchEpoch != imageCache_.CurrentPrefetchEpoch()',
        'an old-epoch completion must be retired before metadata publication')
require('CancelThumbnailDimensionProbes();',
        'folder changes and a new browser session must retire stale availability probes')
probe_queue = fn_slice('void QueueMissingThumbnailDimensionsProbe()',
                       'void HandleThumbnailDimensionProbeBatchReady(')
require('std::vector<LogicalPathKey> queuedKeys;',
        'availability probe queue must retain rollback keys before moving the batch', probe_queue)
require('try {\n            (void)fasticc::GlobalThreadPool().Submit(',
        'thread-pool shutdown must not let availability probe submission throw through the UI route', probe_queue)
require('catch (...) {\n            // ThreadPool::Submit throws after shutdown begins.',
        'rejected availability probe submission must retire its in-flight latch', probe_queue)
require('thumbnailDimensionProbeInFlight_ = false;',
        'rejected availability probe submission must clear the in-flight latch', probe_queue)
require('thumbnailDimensionProbeQueued_.erase(key);',
        'rejected availability probe submission must allow those paths to be retried', probe_queue)
if 'SetPrefetchMissingForEpoch(key, prefetchEpoch, false)' in probe_queue:
    raise AssertionError('a queued but unaccepted probe must not clear the last accepted missing-source state')
probe_commit = fn_slice('void HandleThumbnailDimensionProbeBatchReady(',
                        'void ToggleThumbnailSidebarTreeExpansion(')
require('result->generation != thumbnailDimensionProbeGeneration_.load',
        'availability probe completion must reject stale folder/session generations', probe_commit)
require('imageCache_.SetPrefetchMissingForEpoch(key, epoch, entry.sourceMissing)',
        'only accepted worker results may replace the missing-source state', probe_commit)
require('KeepMetadataHudClearOfPersistentOverlays(occupied, spec.bounds, true)',
        'normal image metadata must avoid the already-painted zoom-lock pill in narrow windows')
if not ('const float scale = std::min(aw / std::max<UINT>(1u, size.width), ah / std::max<UINT>(1u, size.height));' in shared_grid_draw and
        'DrawBitmapScaled(thumb, D2D1::RectF(cx - dw * 0.5f, cy - dh * 0.5f, cx + dw * 0.5f, cy + dh * 0.5f)' in shared_grid_draw):
    raise AssertionError('real thumbnail pixels must retain source aspect ratio without an overlay tint')
prefetch_failure = fn_slice('bool ThumbnailPrefetchFailedForCurrentEpoch(', 'void ResetThumbnailPrefetchFailuresForNewBrowserSession()')
if prefetch_failure.count('IsPrefetchFailedForEpoch') != 1:
    raise AssertionError('terminal thumbnail prefetch failure must be queried once for the current epoch')
compare_strip = fn_slice('void DrawCompareCandidateStrip()', 'void DrawCompareView()')
if not ('isDragSource' in compare_strip and 'isDropTarget' in compare_strip and
        'dropFill' in compare_strip and 'compareCandidateStripDropCellIndex_' in compare_strip):
    raise AssertionError('compare candidate strip must visibly distinguish drag source and drop target')
require('DrawThumbnailBrowserGrid(', 'normal thumbnail grid must delegate to shared grid painter', normal_grid_draw)
require('DrawThumbnailBrowserGrid(', 'compare thumbnail grid must delegate to shared grid painter', compare_grid_draw)

# Compare thumbnail browsers use the same chrome and only one pane owns an expanded popup/search surface.
require('BuildCompareThumbnailBrowserChromeLayout(int pane)', 'compare thumbnail mode needs matching chrome')
require('DrawCompareThumbnailBrowserChrome(int pane, float progress)', 'compare thumbnail chrome painter is missing')
require('thumbnailChromeActiveComparePane_', 'compare popup/search ownership is missing')
require('const bool ownsExpandedChrome = !compact || thumbnailChromeActiveComparePane_ == comparePane;',
        'compare popup/search must belong to one pane instead of duplicating in every pane', shared_chrome_draw)
require('const auto& folders = ThumbnailBrowserChildFolders();', 'compare thumbnail grid/sidebar must share child-folder data')
require('NavigateThumbnailBrowserToFolder(folders[item], true);', 'compare thumbnail folder cells must be navigable')
require('PrepareThumbnailBrowserForSource(panePath.empty()', 'opening a Compare picker must prepare its pane source directory')
require('EnsureThumbnailDirectorySnapshot(directory);', 'pane directory preparation must reuse the existing snapshot path')
require('if (!hasSnapshot || (pending && !samePendingDirectory)) QueueThumbnailDirectoryScan(directory);',
        'directory preparation must reuse matching snapshots and supersede unrelated pending scans')

# Similarity must be reference-dependent and richer than dHash-only ordering.
require('std::array<std::uint8_t, 64> luminanceGrid{};', 'similarity signature needs coarse luminance geometry', FOLDER)
require('std::array<std::uint16_t, 18> colorHistogram{};', 'similarity signature needs coarse colour histogram', FOLDER)
require('hashScore * 35ull + luminanceScore * 35ull + colorScore * 20ull + aspectScore * 10ull',
        'similarity rank must blend independent image features')
require('if (folderBrowse_.ThumbnailFilter().similarityEnabled) QueueVisibleThumbnailSimilarityWork();',
        'opening/re-prefetching a browser with similarity enabled must queue the current reference')
require('referenceImage = compareSession_.PaneImage()[storageIndex];',
        'compare similarity should prefer the actual pane image as its reference')

print('PASS: thumbnail browser Human Direction UI/similarity revision contract')

# UI-polish pass: top chrome is Explorer-like: stable address + always-visible borderless search.
require('D2D1_RECT_F searchField{};', 'thumbnail chrome needs a dedicated search-field rect')
require('D2D1_RECT_F addressBar{};', 'thumbnail chrome needs a dedicated address-bar rect')
require('CreateWindowExW(0, L"EDIT"', 'search edit must not use the legacy WS_EX_CLIENTEDGE frame')
require('EM_SETCUEBANNER', 'search edit needs a current-folder cue banner')

# Sidebar animation should not recompute grid columns every animation frame.
require('const float gridVisibility = thumbnailSidebarAnimationActive_', 'sidebar slide needs a stable grid-layout authority')
require('thumbnailSidebarAnimationFrom_ >= 0.5f ? 1.0f : 0.0f', 'grid must hold one layout during the sidebar slide')

# Explorer-like tree rows use dedicated chevron/folder glyphs and neutral hover; accent is selection-only.
require('void DrawThumbnailSidebarChevron', 'sidebar tree needs a real chevron glyph helper')
require('void DrawThumbnailSidebarFolderIcon', 'sidebar tree needs a real folder glyph helper')
require('D2D1::ColorF(0.91f,0.92f,0.93f,0.92f*progress)', 'hover feedback must be neutral rather than orange')
if 'const std::wstring prefix=treeRow.expanded?L"⌄  ":L"›  ";' in MAIN:
    raise AssertionError('text-character folder tree arrows must be retired')

# The pinned file-info card is deliberately compact, and similarity progress is a thin progress bar.
require('ThumbnailSidebarInfoCardHeightForLayout', 'original-info card height must be content-aware')
require('const float cardHeight = infoCardHeight;', 'normal/compare original-info cards must use the measured dynamic height', shared_chrome_draw)
require('const float ratio = source.empty() ? 0.0f', 'normal/compare similarity progress needs a compact progress-bar ratio', shared_chrome_draw)
require('QueueCompareThumbnailSimilarityWork(pane)', 'compare similarity progress must remain asynchronously hydrated')

# Folder navigation remembers per-directory scroll position rather than always throwing the user to row zero.
require('RememberThumbnailDirectoryScrollPosition()', 'folder navigation must save the outgoing scroll position')
require('RestoredThumbnailScrollRow(normalThumbnailBrowseCommittedDirectory_)', 'normal folder return must restore scroll position')
require('compareThumbnailScrollByDirectory_', 'compare folder return must keep per-role scroll position')

# Progressive similarity results are batched to prevent cards continuously reshuffling under the pointer.
require('kThumbnailSimilarityRerankIntervalMs = 120', 'similarity rerank must be throttled')
require('void CommitThumbnailSimilarityRerank()', 'similarity rerank needs one batched commit path')
require('normalThumbnailSimilarityLastRerankAt_', 'similarity rerank must track its last visual commit')

# Sort UI is expressed as criterion + direction instead of a 16-button wall.
require('kThumbnailSortVisualChoices', 'sort panel needs compact criterion/direction choices')
require('ThumbnailSortVisualState()', 'sort panel needs one visual state mapper')
if 'std::array<const wchar_t*,16> labels' in MAIN:
    raise AssertionError('legacy 16-choice sort wall must be retired')

# Long directory paths must remain a single, bounded address line. The shared
# address renderer keeps the final path component through DWrite trimming.
address_start = MAIN.index('void DrawThumbnailAddressText(')
address_end = MAIN.index('void DrawThumbnailInfoFilename(', address_start)
address = MAIN[address_start:address_end]
require('DWRITE_WORD_WRAPPING_NO_WRAP', 'long addresses must not wrap into clipped rows', address)
require('SetTrimming(', 'long addresses must retain a visible ellipsis', address)
require('D2D1_DRAW_TEXT_OPTIONS_CLIP', 'address painting must stay inside its field', address)
require('ThumbnailBrowserContentBottom(layout.canvas)', 'browser content must reserve the stable toolbar footprint')
require('暂无可比较图片', 'empty Compare picker must explain the next action')

# 02A confirmed UI regressions: close ownership, save reconciliation and selected-item details.
normal_hover = fn_slice('void UpdateNormalThumbnailBrowserHover(', 'void DrawThumbnailFolderGlyph(')
require('normalThumbnailBrowserState_.closing', 'normal thumbnail hover must clear while its wall is closing', normal_hover)
compare_hover = fn_slice('void UpdateCompareThumbnailBrowserHover(', 'void DrawCompareEmptyPicker(')
require('!compareThumbnailBrowserStates_[roleIndex].closing', 'compare thumbnail hover must not survive a closing pane', compare_hover)
require('!tooltipUpdated && compareHudFilenameHoveredPane_ < 0',
    'empty-picker hover cleanup must preserve a hovered pane filename tooltip', compare_hover)
tracked_tip = fn_slice('void ActivatePendingTrackedTooltip()', 'void SetThumbnailFilenameTooltip(')
require('!normalThumbnailBrowserState_.closing', 'pending tooltip must be rejected after normal wall close', tracked_tip)
require('!state.closing && state.hoverItem', 'pending tooltip must be owned by a live compare wall', tracked_tip)
save_start = MAIN.index('if (result->editSessionSave) {')
save_end = MAIN.index('result->rendered.reset();', save_start)
require('ApplyVerifiedBrowseChange(', 'successful save must update the live folder projection', MAIN[save_start:save_end])
require('ApplyVerifiedThumbnailSave(output, result->committedIdentity, result->rendered.get())',
    'the same accepted save must update an already-opened thumbnail directory snapshot', MAIN[save_start:save_end])
save_snapshot = fn_slice('void ApplyVerifiedThumbnailSave(', 'void PrepareThumbnailBrowserForSource(')
require('normalThumbnailBrowseFiles_.insert(position, path);', 'thumbnail directory saves include new copies', save_snapshot)
require('metadata.fileSize = identity.fileSize;', 'thumbnail size comes from the committed file identity', save_snapshot)
require('L"已选 " + std::to_wstring(selectedCount)', 'normal multi-select count must be explicit', MAIN)
require('当前显示 ', 'compact compare picker must disclose visible candidate count', MAIN)
sidebar_path = fn_slice('std::wstring ThumbnailBrowserSidebarInfoPath(', 'std::size_t ThumbnailSidebarListRowLimit()')
require('normalThumbnailSelection_.size() == 1u', 'sidebar details must follow the single selected candidate', sidebar_path)
require('normalThumbnailSelection_.front()', 'selected candidate path must be the sidebar detail source', sidebar_path)
require('已选项目', 'selected candidate card must be identified separately from the browse source', shared_chrome_draw)
require('浏览源图：', 'selected candidate card must identify the current browsing source', shared_chrome_draw)



# 02A #6: leaving the thumbnail wall or changing its active file retires the
# previous card's filename tooltip even when the pointer does not move.
require('ClearThumbnailFilenameTooltip();\n        const std::wstring selectedPath = *path;',
    'opening a thumbnail clears the previous card tooltip before switching files', MAIN)
require('normalThumbnailFocusedItem_ = next;\n                ClearThumbnailFilenameTooltip();',
    'keyboard navigation clears the previous thumbnail tooltip', MAIN)

# 02A #10: keep a recognized comparison-family suffix visible when the filename
# lane is narrow, and expose the full name through the hover tooltip.
compare_filename = fn_slice('std::wstring CompactCompareFilenameToWidth(',
    'std::wstring BuildCompareFilenamePresentation(')
require('CompareRuleSuffixForFilename(filename)',
    'comparison filename compaction detects the variant suffix', MAIN)
require('preferredStemTail',
    'comparison filename compaction reserves the preferred variant tail', compare_filename)
require('const std::wstring tail = preferredStemTail + suffix;',
    'comparison filename compaction appends the file suffix to the variant tail', compare_filename)
require('return tail;',
    'comparison filename compaction returns the preserved variant tail when it fits', compare_filename)
require('SetThumbnailFilenameTooltip(\n                compareHudFilenameFullNames_[nextIndex], compareHudFilenameRects_[nextIndex])',
    'comparison filename hover exposes the full filename', MAIN)
