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
require('chrome.sidebar.bottom - chrome.sidebar.top' in capacity and 'available /' in capacity,
        'sidebar tree capacity must be pixel-derived from the actual sidebar height')
normal_wheel = block(MAIN, 'bool HandleNormalThumbnailBrowserWheel(', 'bool HandleNormalThumbnailBrowserClick(')
compare_wheel = block(MAIN, 'bool HandleCompareEmptyPickerWheel(', 'void DrawCompareView()')
require('CurrentThumbnailSidebarTreeRowCapacity()' in normal_wheel and '12u' not in normal_wheel,
        'normal sidebar wheel must not use the legacy 12-row limit')
require('CurrentThumbnailSidebarTreeRowCapacity()' in compare_wheel and '7u' not in compare_wheel,
        'compare sidebar wheel must not use the legacy 7-row limit')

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
normal_draw = block(MAIN, 'void DrawNormalThumbnailBrowser()', 'void OpenNormalThumbnailSelectionInCompare()')
require('currentOutline' in normal_draw and '0.45f, 0.72f, 0.95f' in normal_draw,
        'normal current-source outline must be light blue')
compare_draw = block(MAIN, 'void DrawCompareEmptyPicker(', 'std::optional<std::wstring> OpenCompareThumbnailBrowserItem')
require('currentOutline' in compare_draw and '0.45f,0.72f,0.95f' in compare_draw,
        'compare current-source outline must be light blue')

# 4. Grid folders navigate only through the existing double-click Open* path.
normal_click = block(MAIN, 'bool HandleNormalThumbnailBrowserClick(', 'void ToggleViewportThumbnailBrowserAtCursor(')
folder_click = block(normal_click, 'if (item < folders.size()) {', 'ClearThumbnailFilenameTooltip();')
require('NavigateThumbnailBrowserToFolder' not in folder_click,
        'normal grid single-click must not enter a folder')
normal_open = block(MAIN, 'void OpenNormalThumbnailBrowserItem(', 'void OpenNormalThumbnailSelectionInCompare()')
require('if (item < folders.size())' in normal_open and 'NavigateThumbnailBrowserToFolder(folders[item], true);' in normal_open,
        'normal grid double-click path must still enter folders')
compare_click = block(MAIN, 'bool HitCompareEmptyPicker(', 'bool HandleCompareEmptyPickerWheel(')
require('if(*item<folders.size()) { ClearThumbnailFilenameTooltip(); return true; }' in compare_click,
        'compare grid single-click must not enter folders')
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
normal_context = block(MAIN, 'bool ShowNormalThumbnailBrowserContextMenu(', 'void UpdateNormalThumbnailBrowserHover(')
compare_context = block(MAIN, 'bool ShowCompareThumbnailBrowserContextMenu(', 'void UpdateCompareThumbnailBrowserHover(')
require('if (!item) return true;' in normal_context and normal_context.rstrip().endswith('return true;\n    }'),
        'normal thumbnail blank/folder context must not fall through to image menu')
require('if(!item) return true;' in compare_context and compare_context.rstrip().endswith('return true;\n    }'),
        'compare thumbnail blank/folder context must not fall through to image menu')

# 8/11. Expanded popup owns hover, and closing it hides the native custom-filter edit.
require('bool ThumbnailPointerInsideExpandedPopup() const' in MAIN and
        'if (ThumbnailPointerInsideExpandedPopup()) return false;' in MAIN and 'ThumbnailPopupHovered' in MAIN,
        'popup hover must occlude underlying sidebar/grid hover')
close_popup = block(MAIN, 'void CloseThumbnailPopupPanels(', 'void LayoutThumbnailSearchEdit()')
require('HideThumbnailCustomFilterEdit();' in close_popup,
        'closing a filter/sort popup must hide its native edit and prevent residue')
require('if (normalThumbnailFilterExpanded_ || normalThumbnailSortExpanded_)' in normal_click and
        'CloseThumbnailPopupPanels(true);' in normal_click,
        'clicking outside the normal popup must close it before underlying actions')
require('if (normalThumbnailFilterExpanded_ || normalThumbnailSortExpanded_)' in compare_click and
        'CloseThumbnailPopupPanels(true);' in compare_click,
        'clicking outside the compare popup must close it before underlying actions')

# 9/10. Preset filter/sort clicks apply immediately; direction is two mutually-exclusive buttons and disabled for Explorer order.
filter_click = block(MAIN, 'bool HandleThumbnailFilterPanelClick(', 'struct ThumbnailSortVisualChoice')
sort_click = block(MAIN, 'bool HandleThumbnailSortPanelClick(', 'void DrawNormalThumbnailBrowserChrome(')
require('if(command) ApplyThumbnailFilterCommand(command);' in filter_click and 'ApplyThumbnailFilterMutation();' in MAIN,
        'preset filter clicks must apply immediately')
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
