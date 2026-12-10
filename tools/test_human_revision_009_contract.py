#!/usr/bin/env python3
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / 'src' / 'main.cpp').read_text(encoding='utf-8-sig')
FOLDER = (ROOT / 'src' / 'folder_browse_runtime.h').read_text(encoding='utf-8-sig')
PERSIST = (ROOT / 'src' / 'settings_persistence.cpp').read_text(encoding='utf-8-sig')
EDIT = (ROOT / 'src' / 'viewer_app_edit.inc').read_text(encoding='utf-8-sig')


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def block(text, start, end):
    i = text.find(start)
    if i < 0:
        return ''
    j = text.find(end, i + len(start))
    return text[i:] if j < 0 else text[i:j]

# 1/7/8. Sidebar owns a complete tree and a scroll window; current image/folder navigation synchronise the branch.
require('VisibleThumbnailSidebarTreeRows' in MAIN and 'const auto allRows = BuildThumbnailSidebarTreeRows();' in MAIN,
        'sidebar must build a complete tree before clipping to visible rows')
require('thumbnailSidebarTreeScrollRow_' in MAIN and 'ScrollThumbnailSidebarTree' in MAIN,
        'expanded trees need independent sidebar scrolling rather than dropping later drive roots')
shared_wheel = block(MAIN, 'bool HandleThumbnailBrowserWheel(', 'bool HandleNormalThumbnailBrowserWheel(')
normal_wheel = block(MAIN, 'bool HandleNormalThumbnailBrowserWheel(', 'bool HandleThumbnailBrowserClick(')
compare_wheel = block(MAIN, 'bool HandleCompareEmptyPickerWheel(', 'void DrawCompareView()')
require('CurrentThumbnailSidebarTreeRowCapacity()' in shared_wheel,
        'shared sidebar wheel must use the actual pixel-derived tree capacity')
require('HandleThumbnailBrowserWheel(-1,' in normal_wheel,
        'normal sidebar wheel must delegate to shared sidebar wheel')
require('HandleThumbnailBrowserWheel(pane,' in compare_wheel,
        'compare sidebar wheel must delegate to shared sidebar wheel')
require('void SyncThumbnailSidebarToDirectory(' in MAIN and 'RevealThumbnailSidebarBranch(directory);' in MAIN,
        'sidebar needs one two-way path synchronisation helper')
require(MAIN.count('SyncThumbnailSidebarToDirectory(') >= 5,
        'current/opened/navigated folder paths must feed the sidebar, not only sidebar clicks feeding navigation')
require('EnsureThumbnailSidebarCurrentVisible' in MAIN and 'HandleThumbnailSidebarProbeReady' in MAIN,
        'async child hydration must keep the selected/current branch visible')

# 2. Left edit tool rail is atomic: no moving child-HWND rail shell/slot animation.
rail = block(EDIT, 'D2D1_RECT_F EditorToolRailAnimatedRect()', '// PR01_MOVED: EditorOptionDesiredWidthDip')
require('if (editWorkspaceExitVisualActive_) return D2D1::RectF();' in rail,
        'Esc must hide the live left rail immediately')
require('return EditorToolRailRect();' in rail and 'travel' not in rail and 'EaseOutCubic' not in rail,
        'entry must place the live left rail at final geometry instead of sliding blank HWND slots')
layout_rail = block(MAIN, 'void LayoutEditorToolRailForVisualTick()', 'void PrimeEditorToolRailForEntryAnimation()')
require('!editWorkspaceExitVisualActive_' in layout_rail,
        'child controls must be hidden during exit from the first visual tick')

# 3. Filter panel is larger and has a real custom expression path.
require('kThumbnailCustomFilterEdit' in MAIN and 'EnsureThumbnailCustomFilterEdit()' in MAIN and
        'EnsureThumbnailFilterPanelEdits()' in MAIN,
        'filter panel needs native editable controls')
require('ApplyThumbnailCustomFilterExpression' in MAIN and 'ApplyThumbnailCustomFilterFromControl' in MAIN,
        'custom filter expression must be parsed/applied')
for token in ('宽>=2560', '大小>=5MB', '修改<=14天'):
    require(token in MAIN, f'custom filter cue/example missing: {token}')
require('UiF(690.0f)' in MAIN or 'UiF(620.0f)' in MAIN,
        'filter surface must be materially larger than the old compact menu')
require('customFilterApplyButton' in MAIN and ('L"应用筛选"' in MAIN or 'L"应用"' in MAIN),
        'filter panel needs an explicit apply action')

# 4. Sort criterion is compact; ascending/descending are two external mutually-exclusive controls.
require('D2D1_RECT_F sortAscendingButton{};' in MAIN and 'D2D1_RECT_F sortDescendingButton{};' in MAIN and
        'SetThumbnailSortDirection(bool descending)' in MAIN,
        'sort direction must be split into two external top-chrome controls')
require('ExtensionDescending' in FOLDER and 'AspectRatioAscending' in FOLDER and 'std::clamp(settings_.thumbnailSortMode, 0, 18)' in MAIN,
        'file-type and aspect-ratio sorting must support both directions and persist the new enum range')
require('ClampInt(document, L"Viewing", L"ThumbnailSortMode", 0, 0, 18)' in PERSIST,
        'sort persistence must accept the new descending extension and aspect-ratio modes')
sort_panel = block(MAIN, 'void DrawThumbnailSortPanel(', 'bool HandleThumbnailSortPanelClick(')
require('L"↑"' not in sort_panel and 'L"↓"' not in sort_panel,
        'sort popup rows must no longer carry per-row direction arrows')
require('UiF(220.0f)' in MAIN and 'UiF(210.0f)' in MAIN,
        'normal/compare sort popups should use the compact widths')

# 5. Search is a real focusable edit with an integrated magnifier submit target.
search_create = block(MAIN, 'void EnsureThumbnailSearchEdit()', 'void EnsureThumbnailCustomFilterEdit()')
require('WS_TABSTOP | ES_AUTOHSCROLL' in search_create and 'EnableWindow(thumbnailSearchEdit_, TRUE)' in search_create,
        'search edit must be focusable and enabled')
require('ThumbnailSearchEditSubclassProc' in MAIN and 'wParam == VK_RETURN' in MAIN and
        'app->CommitThumbnailSearchQuery();' in MAIN,
        'Enter in the search edit must execute the current search')
search_layout = block(MAIN, 'void LayoutThumbnailSearchEdit()', 'void PersistThumbnailFolderLists()')
require('fieldHeight' in search_layout and
        'SetWindowPos(thumbnailSearchEdit_, HWND_TOP, left, fieldTop, width, fieldHeight' in search_layout and
        'SWP_FRAMECHANGED' in search_layout,
        'search edit must fill the search field while the centered-edit subclass owns text padding')
require('layout.searchButton = D2D1::RectF' in MAIN and 'DrawThumbnailSearchIcon(chrome.searchButton' in MAIN,
        'search submit target must be an icon integrated into the search field')
shared_click = block(MAIN, 'bool HandleThumbnailBrowserClick(', 'bool HandleNormalThumbnailBrowserClick(')
normal_click = block(MAIN, 'bool HandleNormalThumbnailBrowserClick(', 'void ToggleViewportThumbnailBrowserAtCursor(')
require('hitChrome(chrome.searchButton)' in shared_click and 'CommitThumbnailSearchQuery();' in shared_click,
        'Search button must execute/apply the current query')
require('HandleThumbnailBrowserClick(-1,' in normal_click,
        'Normal click must delegate to shared thumbnail click authority')

# 9. Frequent folders are ranked by actual image opens from first open; no >=3 gate or alphabetical reorder.
frequent = block(FOLDER, 'std::vector<std::wstring> ThumbnailFrequentFolders()', 'void RecordThumbnailFolderFileOpen(')
require('entry.second > 0' in frequent and 'entry.second >= 3' not in frequent,
        'frequent folders must participate from the first actual image open')
require('a.second != b.second' in frequent and 'a.second > b.second' in frequent,
        'frequent folders must rank by open count descending')
favorites = block(MAIN, 'std::vector<std::wstring> ThumbnailSidebarFavoriteRows(', 'std::wstring ThumbnailCommittedDirectory()')
require('std::stable_sort(frequent.begin(), frequent.end()' not in favorites,
        'favorite merger must preserve runtime frequency ranking instead of alphabetically re-sorting it')
record = block(FOLDER, 'void RecordThumbnailFolderFileOpen(', 'void InitializeThumbnailNavigation(')
require('thumbnailFrequentCounts_[key] = 1' in record and '++found->second' in record,
        'actual opened-image folder count must be incremented')
require('thumbnailVisitCountedSession_ == thumbnailVisitSession_' not in record,
        'frequent ranking must count every image open rather than only one open per folder visit')

# The Local root-hidden exception is intentionally not re-authored here: current Local owns it.
# 009 must avoid replacing the helper so Local can preserve drive-root visibility while normal hidden children stay filtered.
visible = block(MAIN, 'bool ThumbnailSidebarFolderVisible(', 'std::vector<std::wstring> ThumbnailSidebarFavoriteRows(')
require('FILE_ATTRIBUTE_HIDDEN' in visible,
        'Web baseline still carries hidden-folder filtering; Local must preserve its root exception when stacking 009')

print('PASS: Human Revision 009 contract')
