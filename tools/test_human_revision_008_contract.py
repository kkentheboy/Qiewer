#!/usr/bin/env python3
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / 'src' / 'main.cpp').read_text(encoding='utf-8-sig')
SETTINGS = (ROOT / 'src' / 'settings.h').read_text(encoding='utf-8-sig')
PERSIST = (ROOT / 'src' / 'settings_persistence.cpp').read_text(encoding='utf-8-sig')
EDIT_INC = (ROOT / 'src' / 'viewer_app_edit.inc').read_text(encoding='utf-8-sig')


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def block(text, start, end):
    i = text.find(start)
    if i < 0:
        return ''
    j = text.find(end, i + len(start))
    return text[i:] if j < 0 else text[i:j]


# 1. Folder order is stable and navigation does not promote/re-rank clicked siblings.
thumbnail_worker = block(MAIN, 'if (request.thumbnailOnly && !request.thumbnailRecursiveSearch) {', '// Build companion index')
require('std::stable_sort(folders.begin(), folders.end()' in thumbnail_worker,
        'thumbnail folder rows need stable sorting')
require('StrCmpLogicalW(leftName.c_str(), rightName.c_str())' in thumbnail_worker,
        'folder row sorting must use stable Explorer-like natural names')
navigate = block(MAIN, 'void NavigateThumbnailBrowserToFolder(', 'void QueueFolderScan(')
require('QueueThumbnailDirectoryScan(directory, false);' in navigate,
        'folder click must navigate without changing sibling ranking')
require('sort' not in navigate.lower() and 'frequent' not in navigate.lower(),
        'folder click must not re-rank siblings using visit/frequent state')

# 2. Explorer-style expandable folder tree, including explicit collapse of current ancestors.
require('bool ThumbnailSidebarPathExpanded(' in MAIN, 'sidebar expansion authority missing')
require('thumbnailSidebarCollapsedFolders_' in MAIN, 'current branch needs an explicit collapsed override')
require('ToggleThumbnailSidebarTreeExpansion' in MAIN and 'hit->chevron' in MAIN,
        'chevron click must own expand/collapse rather than folder navigation')
require('QueueThumbnailSidebarProbe(path)' in MAIN, 'expansion must hydrate child folders asynchronously')
probe = block(MAIN, 'void QueueThumbnailSidebarProbe(', 'void HandleThumbnailSidebarProbeReady(')
require('GlobalThreadPool().Submit([owner, generation, path]()' in probe,
        'sidebar child probe must not capture ViewerApp lifetime on a global worker')
require('PostMessageW(owner, kMessageThumbnailSidebarProbeReady' in probe,
        'sidebar child probe needs main-thread commit delivery')
require('SyncThumbnailSidebarToDirectory(directory' in navigate,
        'navigating to a folder must synchronise/reveal its ancestor branch')

# 3. Explorer-style top address/search; sidebar no longer owns the current-path line.
require('D2D1_RECT_F addressBar{};' in MAIN and 'D2D1_RECT_F searchField{};' in MAIN,
        'top chrome needs address and search fields')
require('DrawThumbnailAddressText(ThumbnailCommittedDirectory(), D2D1::RectF(' in MAIN,
        'current folder path must render in top address bar')
require('EM_SETCUEBANNER' in MAIN and '搜索当前文件夹' in MAIN,
        'top search needs a current-folder cue')
require('D2D1_RECT_F searchButton{};' in MAIN and 'layout.searchButton = D2D1::RectF' in MAIN,
        'search must remain in the top chrome with an explicit submit target')

# 4. Marquee/multi-select + Compare only when >= 2 and context action mirrors it.
for token in ('BeginNormalThumbnailMarquee(', 'UpdateNormalThumbnailMarqueeSelection(',
              'ExtendNormalThumbnailSelection(', 'ToggleNormalThumbnailSelection(',
              'OpenNormalThumbnailSelectionInCompare()'):
    require(token in MAIN, f'multi-select/marquee path missing: {token}')
require('normalThumbnailSelection_.size() >= 2u' in MAIN,
        'Compare action must be gated on at least two selected images')
require('kThumbnailContextCompareSelection' in MAIN and '打开到对比模式' in MAIN and '追加到对比模式' in MAIN,
        'right-click Compare open/append action missing')
require('pendingThumbnailComparePaths_' in MAIN and 'TryResumePendingThumbnailCompareOpen()' in MAIN,
        'normal-mode multi-selection needs deferred Compare entry after selected source commit')

# 5. Pinned Favorites and a separate recent-folder section, with persistent pins.
require('std::wstring thumbnailFavoriteFolders;' in SETTINGS, 'favorite folders setting missing')
require('ThumbnailFavoriteFolders' in PERSIST, 'favorite folders persistence missing')
require('SetThumbnailFolderFavorite(' in MAIN and '固定到常用文件夹' in MAIN and '从常用文件夹取消固定' in MAIN,
        'sidebar pin/unpin actions missing')
favorites = block(MAIN, 'std::vector<std::wstring> ThumbnailSidebarFavoriteRows(', 'std::wstring ThumbnailCommittedDirectory()')
require('thumbnailFavoriteFolders_' in favorites and 'ThumbnailFrequentFolders()' not in favorites,
        'favorites list must contain only manually pinned folders')
recent = block(MAIN, 'std::vector<std::wstring> ThumbnailSidebarRecentRows(', 'std::wstring ThumbnailCommittedDirectory()')
require('for (const auto& path : folderBrowse_.ThumbnailRecentFolders())' in recent,
        'recent rows must preserve the runtime recent-folder order')
require('ThumbnailSidebarFolderVisible(path)' in recent and 'ThumbnailFolderIsFavorite(path)' in recent,
        'recent rows must filter hidden and already-pinned folders')
require('SamePath(existing, path)' in recent,
        'recent rows must de-duplicate equivalent paths')
if 'std::stable_sort' in recent:
    raise AssertionError('recent rows must preserve owner order rather than being re-sorted')
require('L"常用文件夹"' in MAIN and 'L"最近文件夹"' in MAIN,
        'favorites and recent folders must have separate sidebar headings')

# 6. Hidden directories are excluded from worker, expansion probes and favorite/recent rows.
visible_helper = block(MAIN, 'bool ThumbnailSidebarFolderVisible(', 'std::vector<std::wstring> ThumbnailSidebarFavoriteRows(')
require('FILE_ATTRIBUTE_HIDDEN' in visible_helper and 'ThumbnailSidebarFolderVisible(path)' in favorites and
        'ThumbnailSidebarFolderVisible(path)' in recent,
        'favorite/recent rows need Windows hidden-folder filtering')
require(thumbnail_worker.count('FILE_ATTRIBUTE_HIDDEN') >= 1,
        'thumbnail folder enumeration must filter hidden directories')
require('FILE_ATTRIBUTE_HIDDEN' in probe,
        'expanded child probes must filter hidden directories')

# 7. Filter/sort popup owns pointer input; underlying cards cannot hover/click/wheel through it.
require('IsPointInsideRect(thumbnailChrome.popupPanel' in MAIN and 'normalThumbnailBrowserState_.hoverItem.reset();' in MAIN and
        'compareThumbnailBrowserStates_[roleIndex].hoverItem.reset();' in MAIN,
        'popup hover must suppress thumbnail hover beneath it')
shared_click = block(MAIN, 'bool HandleThumbnailBrowserClick(', 'bool HandleNormalThumbnailBrowserClick(')
normal_click = block(MAIN, 'bool HandleNormalThumbnailBrowserClick(', 'void ToggleViewportThumbnailBrowserAtCursor(')
require('normalThumbnailFilterExpanded_ && hitChrome(chrome.popupPanel)' in shared_click and
        'normalThumbnailSortExpanded_ && hitChrome(chrome.popupPanel)' in shared_click,
        'popup click must be consumed before grid hit testing')
require('HandleThumbnailBrowserClick(-1,' in normal_click,
        'normal click must delegate to shared thumbnail click authority')
shared_wheel = block(MAIN, 'bool HandleThumbnailBrowserWheel(', 'bool HandleNormalThumbnailBrowserWheel(')
normal_wheel = block(MAIN, 'bool HandleNormalThumbnailBrowserWheel(', 'bool HandleThumbnailBrowserClick(')
require('IsPointInsideRect(chrome.popupPanel' in shared_wheel and 'return true;' in shared_wheel,
        'popup wheel must not scroll the thumbnail grid underneath')
require('HandleThumbnailBrowserWheel(-1,' in normal_wheel,
        'normal wheel must delegate to shared thumbnail wheel authority')

# 8. Edit entry/exit chrome uses one prepared layout + shared transition clock, no delayed rail holes.
enter = block(MAIN, 'bool EnterEditWorkspace(bool quickOverlay = false)', 'void ExitEditWorkspace')
require('EnsureEditorWorkspaceControls();' in enter and 'LayoutToolbarButtons();' in enter and 'UpdateToolbarState();' in enter,
        'edit controls must be created and laid out before entry animation')
entry_clock = enter.find('CommitEditWorkspacePresentationBarrier();')
require(entry_clock >= 0 and enter.find('LayoutToolbarButtons();') < entry_clock and enter.find('UpdateToolbarState();') < entry_clock,
        'entry animation clock must start after final control layout/state preparation')
exit_anim = block(MAIN, 'void BeginEditWorkspaceExitAnimation()', 'void RequestExitEditWorkspace()')
require(exit_anim.find('editWorkspaceExitVisualStartedAt_') < exit_anim.find('DeactivateEditorTool('),
        'exit visual retract must start before tool cleanup')
require('toolbarAutoHideStartedAt_ = editTransitionStart;' in exit_anim,
        'bottom toolbar exit transition must retain the shared edit exit clock')
require('if (editWorkspaceExitVisualActive_) return D2D1::RectF();' in EDIT_INC and
        'return EditorToolRailRect();' in EDIT_INC,
        'live-HWND left rail must appear atomically and hide immediately on exit')
require('if (editWorkspaceExitVisualActive_)' in block(MAIN, 'void HandleEditWorkspaceKeyRoute(WPARAM key, bool control)', '// Reuse the shared difference module in Edit') or
        'if (editWorkspaceExitVisualActive_)' in block(MAIN, 'void HandleKey(WPARAM key)', '// D is a true hold preview in Compare'),
        'late edit keys must be swallowed while exit retract is active')

# 9. Direct-C initializes crop UI before first edit frame; visible multiplier removed; clear confirm/cancel + chevron.
quick_c = block(MAIN, 'void EnterQuickCrop()', 'bool CurrentAutoOptimizeEligible(')
require('EnterEditWorkspace(true)' in quick_c and 'EnsureEditorWorkspaceControls();' not in quick_c and 'EnsureCustomCropControls();' not in quick_c,
        'Quick C must enter without creating Full editor/crop controls')
require('cropAspectButton_ = CreateOwnerButton(L"自由"' in MAIN and
        'case kButtonCropAspectMenu: icon = Icon::ChevronDown;' in MAIN and
        'DrawToolbarGlyph(item->hDC, id, arrowRect, text, pressed);' in MAIN,
        'free-aspect control must visibly advertise dropdown interaction')
toolbar = block(MAIN, 'void LayoutToolbarButtons()', 'void UpdateToolbarState()')
quick_start = 'if (toolbarMode == fasticc::ToolbarLayoutMode::Crop)' if 'if (toolbarMode == fasticc::ToolbarLayoutMode::Crop)' in toolbar else 'if (effectiveMode == WorkspaceMode::Crop)'
quick_layout = block(toolbar, quick_start, 'finishLayout();' if 'if (toolbarMode == fasticc::ToolbarLayoutMode::Crop)' in toolbar else 'if (compareWorkspace)')
require('place(customCropCancelButton_' in quick_layout and 'place(customCropConfirmButton_' in quick_layout,
        'direct crop needs explicit cancel/confirm buttons')
require(all(token not in quick_layout for token in ('cropScaleLabelButton_', 'cropScaleEdit_', 'cropScaleUnitButton_')),
        'output multiplier must be absent from visible direct-C toolbar')
edit_crop = block(toolbar, '} else if (editActiveTool_ == fasticc::EditTool::CropTransform)', '} else if (editActiveTool_ == fasticc::EditTool::Mask)')
require(all(token not in edit_crop for token in ('cropScaleLabelButton_', 'cropScaleEdit_', 'cropScaleUnitButton_')),
        'output multiplier must be absent from visible edit-crop toolbar')
require('case fasticc::EditTool::CropTransform: return 540.0f;' in EDIT_INC,
        'crop edit option panel should shrink after multiplier removal')

# 10. Quick-C confirm -> immediate Ctrl+Z uses the common disk commit transaction.
require('fasticc::EditCommitCoordinator editCommitCoordinator_{};' in MAIN,
        'central edit commit coordinator missing from ViewerApp')
quick_save = block(MAIN, 'bool QueueQuickEditSaveAndExit(', 'bool EditCommitMatches(')
require('QueueEditCommit(fasticc::EditCommitRequest::OneShotOverwrite())' in quick_save,
        'quick crop must use the common commit request')
handle_key = block(MAIN, 'void HandleEditWorkspaceKeyRoute(WPARAM key, bool control)', '// Reuse the shared difference module in Edit') if 'void HandleEditWorkspaceKeyRoute(' in MAIN else block(MAIN, 'void HandleKey(WPARAM key)', 'void StartClearCachesAsync')
require('editCommitCoordinator_.RequestUndoAfterCommit();' in handle_key,
        'Ctrl+Z during commit SaveBusy must be queued by the coordinator')
save_ready = block(MAIN, 'void HandleRecipeSaveReady(', 'void QueueEditorWorkspacePreparation')
require('InstallDiskCommitUndoBoundary(' in save_ready,
        'Qiewer-owned edit commit must establish a disk undo boundary')
require('editCommitCoordinator_.MarkDiskUndoBoundaryInstalled();' in save_ready,
        'disk boundary ownership must be recorded by the coordinator')
leave = block(MAIN, 'void LeaveEditWorkspaceNow()', 'void BeginEditWorkspaceExitAnimation()')
require('UndoLastEdit();' in leave and 'editBrowseReloadAfterExit_ = false;' in leave,
        'queued post-save undo must restore disk/presentation and suppress stale cropped reload')
require('EditCommitMatches(*result)' in save_ready,
        'save completion must be bound to the exact commit id/generation/revision/path')

print('PASS: Human Revision 008 contract')
