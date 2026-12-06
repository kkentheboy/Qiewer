#!/usr/bin/env python3
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / 'src' / 'main.cpp').read_text(encoding='utf-8-sig')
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

# 1. Sidebar tree height is derived from real remaining pixels; no 12/7 row display cap.
capacity = block(MAIN, 'std::size_t ThumbnailSidebarTreeRowCapacityForLayout(', 'std::size_t ThumbnailSidebarListRowLimit()')
require('chrome.sidebarContent.bottom - chrome.sidebarContent.top' in capacity and 'available /' in capacity,
        'sidebar tree capacity must be pixel-derived from the actual sidebar height')
shared_wheel = block(MAIN, 'bool HandleThumbnailBrowserWheel(', 'bool HandleNormalThumbnailBrowserWheel(')
normal_wheel = block(MAIN, 'bool HandleNormalThumbnailBrowserWheel(', 'bool HandleThumbnailBrowserClick(')
compare_wheel = block(MAIN, 'bool HandleCompareEmptyPickerWheel(', 'void DrawCompareView()')
require('CurrentThumbnailSidebarTreeRowCapacity()' in shared_wheel and '12u' not in shared_wheel and '7u' not in shared_wheel,
        'shared sidebar wheel must use the pixel-derived tree limit without legacy 12/7 caps')
require('HandleThumbnailBrowserWheel(-1,' in normal_wheel and 'HandleThumbnailBrowserWheel(pane,' in compare_wheel,
        'normal and compare sidebar wheels must delegate to shared wheel authority')

# 2. Search is one integrated control, stays focused while typing, and native HWND is retired on browser exit.
search_create = block(MAIN, 'void EnsureThumbnailSearchEdit()', 'void EnsureThumbnailCustomFilterEdit()')
require('WS_TABSTOP | ES_AUTOHSCROLL' in search_create and 'EM_SETCUEBANNER' in search_create,
        'search edit must remain a native focusable text control')
require('DrawThumbnailSearchIcon(chrome.searchButton' in MAIN and 'drawButton(chrome.searchButton,L"搜索"' not in MAIN,
        'search action must be a magnifier icon inside the search field, not a separate text button')
command_tail = block(MAIN, 'case kThumbnailSearchEdit:', 'static ImageLoadSource FileImageLoadSource')
require('id != kThumbnailSearchEdit && id != kThumbnailCustomFilterEdit' in command_tail,
        'typing search/custom filter must not immediately return focus to the viewer HWND')
search_layout = block(MAIN, 'void LayoutThumbnailSearchEdit()', 'void PersistThumbnailFolderLists()')
require('SetWindowPos(thumbnailSearchEdit_, HWND_TOP, left, fieldTop, width, fieldHeight' in search_layout and
        'SWP_FRAMECHANGED' in search_layout,
        'native search edit must fill the shell while the centered-edit subclass owns vertical text padding')
require('CloseThumbnailPopupPanels(false);' in MAIN and 'HideThumbnailSearchEdit();' in MAIN,
        'switching out of thumbnail browsing must synchronously retire native search/popup controls')

# 3. Current/original image uses a blue outline; multi-selection may retain the accent colour.
shared_draw = block(MAIN, 'void DrawThumbnailBrowserGrid(', 'void DrawNormalThumbnailBrowser()')
normal_draw = block(MAIN, 'void DrawNormalThumbnailBrowser()', 'void OpenNormalThumbnailSelectionInCompare()')
compare_draw = block(MAIN, 'void DrawCompareEmptyPicker(', 'std::optional<std::wstring> OpenCompareThumbnailBrowserItem')
require('currentOutline' in shared_draw and '0.45f, 0.72f, 0.95f' in shared_draw,
        'shared current-source outline must be light blue')
require('DrawThumbnailBrowserGrid(' in normal_draw and 'DrawThumbnailBrowserGrid(' in compare_draw,
        'normal and compare grid painters must share DrawThumbnailBrowserGrid')

# 4. Grid folders navigate only through the existing double-click Open* path.
shared_click = block(MAIN, 'bool HandleThumbnailBrowserClick(', 'bool HandleNormalThumbnailBrowserClick(')
normal_click = block(MAIN, 'bool HandleNormalThumbnailBrowserClick(', 'void ToggleViewportThumbnailBrowserAtCursor(')
folder_click = block(shared_click, 'if (item < folders.size()) {', 'ClearThumbnailFilenameTooltip();')
require('NavigateThumbnailBrowserToFolder' not in folder_click,
        'grid single-click must not enter a folder')
normal_open = block(MAIN, 'void OpenNormalThumbnailBrowserItem(', 'void OpenNormalThumbnailSelectionInCompare()')
require('if (item < folders.size())' in normal_open and 'NavigateThumbnailBrowserToFolder(folders[item], true);' in normal_open,
        'normal grid double-click path must still enter folders')
compare_click = block(MAIN, 'bool HitCompareEmptyPicker(', 'bool HandleCompareEmptyPickerWheel(')
require('HandleThumbnailBrowserClick(-1,' in normal_click and 'HandleThumbnailBrowserClick(pane,' in compare_click,
        'normal and compare click paths must share HandleThumbnailBrowserClick')
compare_open = block(MAIN, 'std::optional<std::wstring> OpenCompareThumbnailBrowserItem(', 'bool HitCompareEmptyPicker(')
require('NavigateThumbnailBrowserToFolder(folders[item], true);' in compare_open,
        'compare grid double-click path must still enter folders')

# 5. Desktop is a default favourite.
favorites_load = block(MAIN, 'void LoadThumbnailFavoriteFoldersFromSettings()', 'void PersistThumbnailFavoriteFolders()')
require('SHGetKnownFolderPath(FOLDERID_Desktop' in favorites_load,
        'Favorites must contain the Windows Desktop by default')

# 6. Thumbnail close transition stays covered through selected-source quality settling.
ready = block(MAIN, 'bool NormalThumbnailBrowserSelectedContentReady() const', 'bool FinalizeNormalThumbnailBrowserCloseIfReady(')
for token in ('UpgradeInFlightCount()', 'PendingUpgradeQueueCount()', 'HasPendingFullUpgrade()', 'HasPendingStableFullResolutionCommit()'):
    require(token in ready, f'thumbnail close must wait for quality-settle authority: {token}')

# 7. Blank/folder background context requests are consumed inside thumbnail mode.
shared_context = block(MAIN, 'bool ShowThumbnailBrowserContextMenu(', 'bool ShowNormalThumbnailBrowserContextMenu(')
normal_context = block(MAIN, 'bool ShowNormalThumbnailBrowserContextMenu(', 'void UpdateNormalThumbnailBrowserHover(')
compare_context = block(MAIN, 'bool ShowCompareThumbnailBrowserContextMenu(', 'void UpdateCompareThumbnailBrowserHover(')
require('if (!item) return true;' in shared_context and shared_context.rstrip().endswith('return true;\n    }'),
        'thumbnail blank/folder context must not fall through to image menu')
require('ShowThumbnailBrowserContextMenu(-1,' in normal_context and 'ShowThumbnailBrowserContextMenu(pane,' in compare_context,
        'normal and compare context menus must delegate to shared context authority')

# 8/11. Expanded popup owns hover, and closing it hides the native custom-filter edit.
require('bool ThumbnailPointerInsideExpandedPopup() const' in MAIN and
        'if (ThumbnailPointerInsideExpandedPopup()) return false;' in MAIN and 'ThumbnailPopupHovered' in MAIN,
        'popup hover must occlude underlying sidebar/grid hover')
close_popup = block(MAIN, 'void CloseThumbnailPopupPanels(', 'void LayoutThumbnailSearchEdit()')
require('HideThumbnailCustomFilterEdit();' in close_popup,
        'closing a filter/sort popup must hide its native edit and prevent residue')
require(('normalThumbnailFilterExpanded_ || normalThumbnailSortExpanded_') in shared_click and
        'CloseThumbnailPopupPanels(true);' in shared_click,
        'clicking outside the popup must close it before underlying actions')

# 9/10. Quick filter dropdowns & sort criterion clicks apply immediately; two-column filter panel commits draft on Apply; direction is two mutually-exclusive buttons and disabled for Explorer order.
filter_click = block(MAIN, 'bool HandleThumbnailFilterPanelClick(', 'struct ThumbnailQuickFilterOption')
quick_filter_click = block(MAIN, 'bool HandleThumbnailQuickFilterPanelClick(', 'struct ThumbnailSortVisualChoice')
sort_click = block(MAIN, 'bool HandleThumbnailSortPanelClick(', 'void DrawNormalThumbnailBrowserChrome(')
require('CommitThumbnailFilterDraft();' in filter_click and 'ApplyThumbnailFilterCommandToState(' in filter_click and 'ApplyThumbnailFilterMutation();' in MAIN,
        'two-column filter panel must mutate draft and commit via Apply')
require('ApplyThumbnailFilterCommand(' in quick_filter_click and 'CloseThumbnailPopupPanels(true);' in quick_filter_click,
        'quick filter dropdown clicks must apply immediately and close dropdown')
require('SetThumbnailSortModeAndRefresh' in sort_click,
        'sort criterion clicks must apply immediately')
require('D2D1_RECT_F sortAscendingButton{};' in MAIN and 'D2D1_RECT_F sortDescendingButton{};' in MAIN,
        'sort direction must be two separate controls')
require('ThumbnailSortSupportsDirection()' in MAIN and 'if (!choice.supportsDirection) return;' in MAIN,
        'Explorer folder order must disable direction controls')

# 12. Edit left rail never becomes visible at stale/empty geometry on entry or exit.
visual_tick = block(MAIN, 'void LayoutEditorToolRailForVisualTick()', 'void PrimeEditorToolRailForEntryAnimation()')
require('for (HWND control : railControls) SetControlVisibleIfChanged(control, false);' in visual_tick and
        'if (visible)' in visual_tick and 'SetControlVisibleIfChanged(control, fits);' in visual_tick and 'railY + buttonSize <=' in visual_tick,
        'visual tick must hide all rail HWNDs before placing/showing them at final geometry')
toolbar = block(MAIN, 'void LayoutToolbarButtons()', 'void UpdateToolbarState()')
edit_start = 'if (toolbarMode == fasticc::ToolbarLayoutMode::Edit) {' if 'if (toolbarMode == fasticc::ToolbarLayoutMode::Edit) {' in toolbar else 'if (editWorkspaceRuntime_.Active()) {'
edit_branch = block(toolbar, edit_start, 'const float panelLeft' if 'const float panelLeft' in toolbar else 'finishLayout();')
require('const bool presentationReady = editWorkspacePresentationReady_;' in edit_branch and
        'const bool railVisible = presentationReady && !editWorkspaceExitVisualActive_' in edit_branch and
        'for (HWND control : railControls) show(control, false);' in edit_branch and 'if (railVisible)' in edit_branch,
        'toolbar layout must never force the left rail visible during the exit empty-rect state')
require('if (editWorkspaceExitVisualActive_) return D2D1::RectF();' in EDIT,
        'edit rail geometry must still become empty immediately on exit')

print('PASS: Human Revision 010 contract')
