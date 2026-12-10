#!/usr/bin/env python3
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / 'src' / 'main.cpp').read_text(encoding='utf-8-sig')
EDIT = (ROOT / 'src' / 'viewer_app_edit.inc').read_text(encoding='utf-8-sig')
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


# 1. Search has separate draft/applied authority. Typing never mutates the candidate set.
search_command = block(MAIN, 'case kThumbnailSearchEdit:', 'case kPdfPreviousPage:')
require('thumbnailSearchDraftQuery_ = std::move(query);' in search_command,
        'search EN_CHANGE must update draft text')
require('ApplyThumbnailFilterMutation();' not in search_command,
        'search EN_CHANGE must not execute/live-filter')
search_commit = block(MAIN, 'void CommitThumbnailSearchQuery()', 'void EnsureThumbnailCustomFilterEdit()')
require('folderBrowse_.ThumbnailFilter().filenameQuery = thumbnailSearchDraftQuery_;' in search_commit and
        'ApplyThumbnailFilterMutation();' in search_commit,
        'Enter/magnifier must atomically promote draft -> applied query')
search_subclass = block(MAIN, 'static LRESULT CALLBACK ThumbnailSearchEditSubclassProc(',
                        'static LRESULT CALLBACK ToolbarButtonWndProc(')
require('wParam == VK_RETURN' in search_subclass and 'app->CommitThumbnailSearchQuery();' in search_subclass,
        'Enter must execute the draft query')
shared_click = block(MAIN, 'bool HandleThumbnailBrowserClick(', 'bool HandleNormalThumbnailBrowserClick(')
normal_click = block(MAIN, 'bool HandleNormalThumbnailBrowserClick(', 'void ToggleViewportThumbnailBrowserAtCursor(')
compare_click = block(MAIN, 'bool HitCompareEmptyPicker(', 'bool HandleCompareEmptyPickerWheel(')
require('hitChrome(chrome.searchButton)' in shared_click and 'CommitThumbnailSearchQuery();' in shared_click,
        'shared magnifier must execute search')
require('HandleThumbnailBrowserClick(-1,' in normal_click and 'HandleThumbnailBrowserClick(pane,' in compare_click,
        'normal and compare click handlers must delegate to shared click authority')

# Applied filename query is visually highlighted in both grid-card and info-card text layouts.
card_label = block(MAIN, 'void DrawThumbnailCardLabel(', 'void ClearThumbnailFilenameTooltip()')
info_label = block(MAIN, 'void DrawThumbnailInfoFilename(', 'void DrawThumbnailSearchIcon(')
for where, name in ((card_label, 'grid filename'), (info_label, 'info-card filename')):
    require('folderBrowse_.ThumbnailFilter().filenameQuery' in where and 'HitTestTextRange' in where and
            'FillRoundedRectangle' in where and 'SetDrawingEffect(searchHighlight' not in where,
            f'{name} must highlight the applied search match with background geometry, not recolor glyphs')
require('EnsureThumbnailSearchMatchVisible' in MAIN and
        'displayLabel = EnsureThumbnailSearchMatchVisible(' in card_label,
        'three-line filename compaction must keep an applied search hit visible instead of eliding it')

# 2. Sidebar logical model is viewport-independent and manual collapse is authoritative.
build_tree = block(MAIN, 'std::vector<ThumbnailSidebarTreeRow> BuildThumbnailSidebarTreeRows() const',
                   'std::vector<ThumbnailSidebarTreeRow> VisibleThumbnailSidebarTreeRows(')
require('maximumVisibleRows' not in build_tree and '2048u' not in build_tree,
        'sidebar tree construction must not contain a viewport/model row cap')
require('for (const auto& drive : driveRoots) appendPath(drive, 0u);' in build_tree,
        'all drive roots must remain in the logical tree')
reveal = block(MAIN, 'void RevealThumbnailSidebarBranch(', 'void QueueThumbnailSidebarProbe(')
require('thumbnailSidebarCollapsedFolders_.erase' not in reveal and
        'thumbnailSidebarCollapsedFolders_.find(key) == thumbnailSidebarCollapsedFolders_.end()' in reveal and
        'std::filesystem::path(directory).parent_path()' in reveal,
        'automatic path reveal must expand ancestors only and never erase an explicit user collapse')
sync = block(MAIN, 'void SyncThumbnailSidebarToDirectory(', 'float ThumbnailSidebarInfoCardHeightForLayout(')
require('CurrentThumbnailSidebarTreeRowCapacity()' in sync and '7u' not in sync and '12u' not in sync,
        'sidebar current-path synchronization must use actual pixel capacity')
capacity = block(MAIN, 'std::size_t ThumbnailSidebarTreeRowCapacityForLayout(',
                 'std::size_t ThumbnailSidebarListRowLimit()')
require('chrome.sidebarContent.bottom - chrome.sidebarContent.top' in capacity and 'available /' in capacity,
        'tree capacity must be derived from actual remaining sidebar pixels')

# Refresh invalidates the current expanded-row child snapshot instead of leaving stale probe data visible.
scan = block(MAIN, 'void QueueThumbnailDirectoryScan(', 'void BeginFolderScan(')
require('if (refresh)' in scan and 'thumbnailSidebarChildrenCache_.erase(key);' in scan and
        'thumbnailSidebarProbePending_.erase(key);' in scan,
        'Refresh must invalidate the current sidebar child-probe snapshot')

# 3. Frequent folders depend on actual open count, with deterministic non-Recent tie break.
frequent = block(FOLDER, 'std::vector<std::wstring> ThumbnailFrequentFolders() const',
                 'bool NavigateThumbnailDirectory(')
require('a.second > b.second' in frequent and 'thumbnailRecentFolders_' not in frequent and
        'StrCmpLogicalW' in frequent,
        'equal-count frequent rows must not be re-ranked by ordinary Recent/navigation touches')

# 4. Original-info card measures wrapped filename content and feeds the same dynamic height to tree layout.
info_height = block(MAIN, 'float ThumbnailSidebarInfoCardHeightForLayout(',
                    'std::size_t ThumbnailSidebarFavoriteRowLimitForLayout(')
require('MeasureThumbnailLabelLineCount(filename, textWidth, fontSize)' in info_height and
        'filenameHeight' in info_height and 'sidebarHeight' in info_height,
        'info-card height must be based on actual wrapped filename/content')
require('five-line' in info_height and 'std::clamp(desired, minimum, maximum)' in info_height,
        'info-card height may be bounded only by real sidebar space, not a fixed card constant')
shared_chrome_draw = block(MAIN, 'void DrawThumbnailBrowserChrome(', 'void DrawNormalThumbnailBrowserChrome(')
normal_draw = block(MAIN, 'void DrawNormalThumbnailBrowserChrome(', 'void OpenNormalThumbnailBrowserItem(')
compare_draw = block(MAIN, 'void DrawCompareThumbnailBrowserChrome(', 'std::vector<std::size_t> CompareEmptyPickerCandidateIndices(')
require('const float cardHeight = infoCardHeight;' in shared_chrome_draw and 'DrawThumbnailInfoFilename' in shared_chrome_draw,
        'shared info card must use measured height and wrapped/highlightable filename drawing')
require('DrawThumbnailBrowserChrome(' in normal_draw and 'DrawThumbnailBrowserChrome(' in compare_draw,
        'normal and compare chrome painters must delegate to shared DrawThumbnailBrowserChrome')

# 5. C and normal Save share one EditCommitCoordinator authority.
require('class EditCommitCoordinator' in (ROOT / 'src/edit_commit_coordinator.h').read_text(encoding='utf-8'),
        'central edit commit coordinator missing')
queue_quick = block(MAIN, 'bool QueueQuickEditSaveAndExit(', 'bool EditCommitMatches(')
require('QueueEditCommit(fasticc::EditCommitRequest::OneShotOverwrite())' in queue_quick,
        'quick C must submit the common one-shot commit preset')
require('QueueQuickEditSaveAndExit(QuickEditAction::Crop)' in MAIN and
        'QuickEditAction::AutoOptimize' not in MAIN,
        'quick crop must retain the common commit entry without retired Quick-O mode')
quick_match = block(MAIN, 'bool EditCommitMatches(', 'void TryResumePendingEditWorkspaceRequest()')
require('editCommitCoordinator_.Matches(' in quick_match,
        'edit completion must match the coordinator ticket/source authority')

# Ctrl+Z transaction ownership must precede the generic exit-visual key swallow.
handle_key = block(MAIN, 'void HandleEditWorkspaceKeyRoute(WPARAM key, bool control)', '// Reuse the shared difference module in Edit') if 'void HandleEditWorkspaceKeyRoute(' in MAIN else block(MAIN, 'void HandleKey(WPARAM key)', 'void StartClearCachesAsync')
claimed = handle_key.find('ShortcutMatchesWithControl(settings_.shortcutUndo, key, control)')
swallow = handle_key.find('if (editWorkspaceExitVisualActive_)')
require(claimed >= 0 and swallow >= 0 and claimed < swallow and
        'editCommitCoordinator_.RequestUndoAfterCommit();' in handle_key,
        'commit-owned Ctrl+Z intent must never be lost behind exit-visual input swallowing')

# Disk undo must invalidate any post-save foreground reload before restoring presentation.
undo = block(MAIN, 'void UndoLastEdit()', 'void RedoLastEdit()')
invalidator = block(MAIN, 'void InvalidateForegroundCommitAuthorityForDiskUndo()',
                    'bool QueueQuickEditSaveAndExit(')
require('InvalidateForegroundCommitAuthorityForDiskUndo();' in undo and
        'imageLoad_.InvalidateForeground();' in invalidator and
        'CancelPendingFullResolutionCommit();' in invalidator,
        'disk undo must invalidate stale foreground/full-resolution commits before restoring the snapshot')
require('displayedSourceIdentity_ = restoredIdentity;' in undo and 'RefreshCurrentImageFileInfo();' in undo,
        'disk undo must restore source identity/file-info authority with the restored file')

# 6. Interactive Crop remains proxy-first, but final save reopens full source and crop scale is exactly 1x.
ready = block(MAIN, 'bool IsCurrentImageReadyForEditing() const', 'bool SequenceBufferingInteractionLocked()')
require('displayProxy' in ready and 'Requiring !displayProxy here would' in ready,
        'editing must remain available on the already-present same-source proxy')
save_payload = block(MAIN, 'bool RenderRecipeSavePayload(',
                     'if (result.error.empty() && renderSource)')
save_worker = block(MAIN, 'void StartRecipeSaveWorker()',
                    'void RequestRecipeSaveWorkerStop()')
require('RenderRecipeSavePayload(' in save_worker and
        'DecodePath(' in save_payload and '0u, false, false' in save_payload and
        'fullSource->displayProxy' in save_payload,
        'final EditSession save must independently reopen the immutable full-resolution source')
confirm_crop = block(MAIN, 'bool ConfirmEditorCrop()', 'void CancelEditorCrop()')
crop_proposal = block(MAIN, 'fasticc::CropTransformState EditorCropOverlayProposal()',
                      'fasticc::RecipeDimensions CropSelectionLogicalDimensions()')
require('next.scale = 1.0;' in crop_proposal and 'EditorCropOverlayProposal()' in confirm_crop and
        'ProjectCanvasCropDraft' in confirm_crop and 'ReadCropScaleFactor' not in confirm_crop,
        'Direct/Edit Crop must be fixed 1x after Output Scale was removed from the UI')

# Crop top-row first frame: explicit actions, dropdown affordance, panel-coloured native edits, stable z-order.
require('cropAspectButton_ = CreateOwnerButton(L"自由"' in MAIN and
        'case kButtonCropAspectMenu: icon = Icon::ChevronDown;' in MAIN and
        'DrawToolbarGlyph(item->hDC, id, arrowRect, text, pressed);' in MAIN,
        'Free crop aspect needs a dropdown affordance')
require('editorCropConfirmButton_ = CreateOwnerButton(L"确认"' in MAIN and
        'editorCropCancelButton_ = CreateOwnerButton(L"取消"' in MAIN,
        'Edit Crop requires explicit Confirm/Cancel')
toolbar = block(MAIN, 'void LayoutToolbarButtons()', 'void UpdateToolbarState()')
inspector = block(toolbar, 'if (toolbarMode == fasticc::ToolbarLayoutMode::Edit)', 'finishLayout();')
action_controls = block(EDIT, 'HWND EditorControlForInspectorAction(', 'bool ResetEditorCardParameters(')
require('EditorControlForInspectorAction(action.id)' in inspector and
        'EditorInspectorActionId::CropCancel: return editorCropCancelButton_' in action_controls and
        'EditorInspectorActionId::CropConfirm: return editorCropConfirmButton_' in action_controls and
        all(token not in inspector + action_controls
            for token in ('cropScaleLabelButton_', 'cropScaleEdit_', 'cropScaleUnitButton_')),
        'crop option row must show Cancel/Confirm and no Output Scale controls')
require('finishLayout();' in toolbar and 'SetWindowPos(control, HWND_TOP' in toolbar,
        'crop row must commit final placement/visibility before z-order repaint')
edit_color = block(MAIN, 'case WM_CTLCOLOREDIT:', 'case WM_MEASUREITEM:')
require('control == cropPixelWidthEdit_ || control == cropPixelHeightEdit_' in edit_color and
        'SetBkColor(dc, RGB(255, 255, 255));' in edit_color and 'editControlBrush_' in edit_color,
        'crop native edit boxes must keep the accepted white edit surface')

# 7. Compare close-transition must wait for staged Native upgrade ownership, matching Normal settle semantics.
compare_ready = block(MAIN, 'bool CompareThumbnailBrowserSelectedContentReady(int pane) const',
                      'void FinalizeCompareThumbnailBrowserCloseIfReady(')
require('CompareUpgradeState::Queued' in compare_ready and 'CompareUpgradeState::Decoding' in compare_ready and
        'ReadyNativeImage()[roleIndex]' in compare_ready,
        'Compare thumbnail close must not expose a proxy immediately before an owned Native upgrade swap')

print('PASS: Human Revision 011 requirement-closure contract')
