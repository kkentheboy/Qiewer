#!/usr/bin/env python3
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / 'src' / 'main.cpp').read_text(encoding='utf-8-sig')
FOLDER = (ROOT / 'src' / 'folder_browse_runtime.h').read_text(encoding='utf-8-sig')


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def block(text, start, end):
    i = text.find(start)
    if i < 0:
        return ''
    j = text.find(end, i + len(start))
    return text[i:] if j < 0 else text[i:j]

# 012-01: Search is explicit (not live), result highlighting is a background mark,
# folders are excluded, and recursive scope is an explicit draft/applied option.
search_command = block(MAIN, 'case kThumbnailSearchEdit:', 'case kPdfPreviousPage:')
require('thumbnailSearchDraftQuery_ = std::move(query);' in search_command and
        'ApplyThumbnailFilterMutation();' not in search_command,
        'typing in search must remain draft-only')
commit = block(MAIN, 'void CommitThumbnailSearchQuery()', 'void EnsureThumbnailCustomFilterEdit()')
require('thumbnailSearchIncludeSubfoldersApplied_ = thumbnailSearchIncludeSubfoldersDraft_;' in commit and
        'QueueThumbnailRecursiveSearch();' in commit,
        'Enter/magnifier must atomically commit query + subfolder scope')
for start, end, label in (
    ('void DrawThumbnailCardLabel(', 'void ClearThumbnailFilenameTooltip()', 'grid filename'),
    ('void DrawThumbnailInfoFilename(', 'void DrawThumbnailSearchIcon(', 'info filename'),
):
    where = block(MAIN, start, end)
    require('HitTestTextRange' in where and 'FillRoundedRectangle' in where and
            'SetDrawingEffect(searchHighlight' not in where,
            f'{label} search hit must use a background highlight, not text recoloring')
children = block(MAIN, 'const std::vector<std::wstring>& ThumbnailBrowserChildFolders()',
                 'std::size_t NormalThumbnailBrowserDisplayItemCount()')
require('filenameQuery.empty()' in children and 'kNoSearchFolders' in children,
        'folders must never participate in filename search results')
chrome = block(MAIN, 'struct NormalThumbnailBrowserChromeLayout', 'float ThumbnailSidebarVisibilityProgress()')
require('searchRecursiveToggle' in chrome, 'search field needs an include-subfolders toggle')
shared_click = block(MAIN, 'bool HandleThumbnailBrowserClick(', 'bool HandleNormalThumbnailBrowserClick(')
normal_click = block(MAIN, 'bool HandleNormalThumbnailBrowserClick(', 'void ToggleViewportThumbnailBrowserAtCursor(')
compare_click = block(MAIN, 'bool HitCompareEmptyPicker(', 'bool HandleCompareEmptyPickerWheel(')
require('hitChrome(chrome.searchRecursiveToggle)' in shared_click and
        'ToggleThumbnailSearchSubfolders();' in shared_click,
        'shared search scope switch must use the shared immediate re-search authority')
require('HandleThumbnailBrowserClick(-1,' in normal_click and 'HandleThumbnailBrowserClick(pane,' in compare_click,
        'normal and compare click handlers must delegate to HandleThumbnailBrowserClick')
scope_toggle = block(MAIN, 'void ToggleThumbnailSearchSubfolders()', 'bool ThumbnailSearchApplied() const noexcept')
require('thumbnailSearchIncludeSubfoldersDraft_ = !thumbnailSearchIncludeSubfoldersDraft_;' in scope_toggle and
        'CancelThumbnailSearchDebounce();' in scope_toggle and
        'CommitThumbnailSearchQuery();' in scope_toggle,
        'changing subfolder scope with an existing query must immediately recommit/re-search')

# Recursive filename discovery must reuse the existing folder-scan worker rather than UI recursion.
request = block(FOLDER, 'struct FolderScanRequest', 'struct InitialPathResolveRequest')
require('thumbnailRecursiveSearch' in request and 'thumbnailSearchQuery' in request,
        'recursive search must be expressed as an existing scan-worker request')
queue_recursive = block(MAIN, 'void QueueThumbnailRecursiveSearch()', 'bool NavigateThumbnailBrowserHistory(')
require('folderBrowse_.QueueLatestScan(std::move(request));' in queue_recursive and
        'request.thumbnailRecursiveSearch = true;' in queue_recursive,
        'recursive search must queue through FolderBrowseRuntime scan authority')
worker = block(MAIN, 'void StartFolderScanWorker()', 'void RequestFolderScanWorkerStop()')
require('std::filesystem::recursive_directory_iterator' in worker and
        'request.thumbnailRecursiveSearch' in worker and
        'FILE_ATTRIBUTE_HIDDEN' in worker and 'IsImageExtension(candidate)' in worker,
        'recursive search must run off the UI thread, skip hidden branches and return image files only')
ready = block(MAIN, 'void HandleFolderScanReady(', 'void HandleFolderNavigationReady(')
require('if (result->thumbnailRecursiveSearch)' in ready and
        'normalThumbnailRecursiveSearchSeen_.insert' in ready and
        'normalThumbnailRecursiveSearchFiles_.push_back(path);' in ready,
        'recursive search result needs its own merge/commit path without replacing the directory tree')
require('normalThumbnailRecursiveSearchFiles_ = std::move(result->snapshot.files);' not in ready,
        'recursive search completion must preserve progressive batches instead of replacing the live result list')

# Opening a non-current thumbnail must keep an owned transition bitmap even after OpenPath clears caches.
state = block(MAIN, 'struct ThumbnailBrowserState', 'CompareEmptyPickerLayout BuildThumbnailGridLayout(')
require('ID2D1Bitmap* frozenTransitionBitmap' in state and 'SafeRelease(frozenTransitionBitmap);' in state,
        'thumbnail close transaction must own/release a frozen bitmap reference')
open_item = block(MAIN, 'void OpenNormalThumbnailBrowserItem(', 'void OpenNormalThumbnailSelectionInCompare()')
require('selectedProxy->AddRef();' in open_item and
        'normalThumbnailBrowserState_.frozenTransitionBitmap = selectedProxy;' in open_item and
        'OpenPath(selectedPath);' in open_item,
        'different-image open must retain the selected proxy before OpenPath clears caches')
draw_transition = block(MAIN, 'void DrawNormalThumbnailBrowserTransitionOverlay(',
                        'struct NormalThumbnailBrowserChromeLayout')
require('normalThumbnailBrowserState_.frozenTransitionBitmap' in draw_transition,
        'transition drawing must prefer the frozen selected proxy')
finalize = block(MAIN, 'bool FinalizeNormalThumbnailBrowserCloseIfReady(',
                 'void BeginNormalThumbnailBrowserTransition(')
require('SafeRelease(normalThumbnailBrowserState_.frozenTransitionBitmap);' in finalize,
        'frozen transition bitmap must be released only when the close transaction finalizes')

# Back/forward must use one real history path that updates sync/history scan in Normal and Compare.
history = block(MAIN, 'bool NavigateThumbnailBrowserHistory(bool forward)',
                'void NavigateThumbnailBrowserToFolder(')
for token in ('ThumbnailForwardFolder()', 'ThumbnailBackFolder()', 'SyncThumbnailSidebarToDirectory(*target);',
              'PersistThumbnailFolderLists();', 'QueueThumbnailDirectoryScan(*target, false, true);'):
    require(token in history, f'navigation history path missing: {token}')
require('NavigateThumbnailBrowserHistory(false);' in shared_click and
        'NavigateThumbnailBrowserHistory(true);' in shared_click and
        'HandleThumbnailBrowserClick(-1,' in normal_click and
        'HandleThumbnailBrowserClick(pane,' in compare_click,
        'Normal and Compare back/forward buttons must use the same real history authority')

# Crop top-bar failure from the screenshot: Confirm/Cancel IDs must actually enter owner drawing,
# use semantic action styling, and child HWNDs must be placed before they are shown.
draw_button = block(MAIN, 'bool DrawOwnerButton(DRAWITEMSTRUCT* item)', 'void DrawChromaBackgroundButton(')
require('(id >= kEditorToolAutoOptimize && id <= kEditorInspectorDown)' in draw_button,
        'Edit Crop Confirm/Cancel IDs must be included in owner-draw routing')
require('id == kEditorCropCancel' in draw_button and 'id == kEditorCropConfirm' in draw_button,
        'Edit Crop Cancel/Confirm must use cancel/confirm action styling')
toolbar = block(MAIN, 'void LayoutToolbarButtons()', 'void UpdateToolbarState()')
inspector = block(toolbar, 'if (toolbarMode == fasticc::ToolbarLayoutMode::Edit)', 'finishLayout();')
place_inspector_control = block(inspector, 'const auto placeInspectorControl =', 'if (editorInspectorVisible_')
require(0 <= place_inspector_control.find('place(control,') <
        place_inspector_control.find('show(control, presentationReady && visible);') and
        'placeInspectorControl(EditorControlForInspectorAction(action.id), action.bounds, action.visible)' in inspector,
        'native crop controls must be placed at final geometry before presentation barrier reveals them')
require('editorCropCancelButton_' in toolbar and 'editorCropConfirmButton_' in toolbar,
        'crop row must contain visible Cancel and Confirm controls')

# Opening a nested recursive-search hit should still count the actual containing folder.
record = block(FOLDER, 'void RecordThumbnailFolderFileOpen(', 'std::wstring EncodeThumbnailRecentFolders()')
require('FolderKey(directory) != FolderKey(thumbnailDirectory_)' not in record,
        'frequent-folder accounting must count the actual folder of a recursively found opened image')

print('PASS: Human Revision 012 contract')
