from pathlib import Path
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from viewer_app_source import read_psd_quick_edit_source, read_source_with_includes, read_viewer_app_main_body

ROOT = Path(__file__).resolve().parents[2]
errors = []

def read(rel):
    return (ROOT / rel).read_text(encoding='utf-8', errors='replace')

def check(cond, msg):
    if not cond:
        errors.append(msg)

main = read_viewer_app_main_body(ROOT)
settings = read('src/settings.cpp')
edit = read('src/edit_session.cpp')
split_ui = read('src/split_ui.inc')
split_session = read('src/split_session.cpp')
theme = read('src/editor_shell_theme.h')
ai_ui = read_source_with_includes('external/AiElementEdit/src/ai_element_edit_window.cpp', ROOT)
psd_ui = read_psd_quick_edit_source(ROOT)
probe = read('external/QiewerAdvancedPreview/preview/src/preview_probe.cpp')
session = read('external/QiewerAdvancedPreview/preview/src/preview_session.cpp')

# Selection/similar-photo product was explicitly removed, not hidden.
selection_forbidden = [
    'selectionWorkspaceActive_', 'selectionGeneration_', 'TooltipId::Selection',
    '选图模式', '相似照片扫描', '两两择优'
]
joined = '\n'.join([main, settings])
for token in selection_forbidden:
    check(token not in joined, f'removed selection workspace residue remains: {token}')

# User-facing terminology is Favorites; internal persistence names may remain TemporaryGroup.
for token in ['临时分组', '临时组', 'Temporary Group']:
    check(token not in joined, f'old user-facing favorites name remains: {token}')
check('L"选片篮"' in settings and 'L"清空选片篮"' in settings and 'L"松开：加入选片篮"' in main,
      'Favorites UI naming is incomplete')

# Ordinary edit history uses the single history source requested by the product.
check('HistoryEntry{state_, L"原始状态", revision_}' in edit,
      'edit history first node is not 原始状态')
for token in ['JumpToHistory', 'Undo()', 'Redo()']:
    check(token in edit, f'edit history source missing {token}')

# Compare right-swipe + default main image on left.
right_fn = main[main.index('bool RightCompareGestureDirectionMatches'):main.index('bool RightCompareGestureCommitReady')]
check('if (dx <= deadZone) return false;' in right_fn,
      'compare gesture no longer requires a rightward drag')
check('继续右拖：进入对比' in main and '松开：进入对比' in main,
      'compare gesture HUD text is not aligned with right-swipe behavior')
roles = main[main.index('std::array<CompareRole, 4> BuildCompareLayoutRoles'):main.index('CompareRole CompareRoleAtPane')]
check('return {CompareRole::Original, compareSession_.RoleMru()[0]' in roles,
      'default Compare layout does not keep current/original image in the left/first pane')
check('左右平分，原图在左' in main,
      'Compare layout tooltip does not state original/main image is on the left')

# Compare exit is a dedicated current helper. The removed legacy Selection workspace
# used to own a generic ExitWorkspaceMode(); stale call sites caused an MSVC C3861
# build break after Selection was deleted. Keep all compare exit paths on the same helper.
check('ExitWorkspaceMode' not in main,
      'stale removed ExitWorkspaceMode call remains and will break the Windows build')
check('void ExitCompareWorkspace()' in main and main.count('ExitCompareWorkspace();') >= 4,
      'Compare button/close/Esc/toggle exits are not routed through ExitCompareWorkspace')

# Split preview and export share the confirmed session boundaries. Export applies
# its one-pixel safety inset through SplitSession, never by reinterpreting the
# user's cuts during ConfirmSplitExport.
confirm_split_export = split_ui[split_ui.index('void ConfirmSplitExport()'):split_ui.index('void HandleSplitExportReady(')]
preview_rects = split_session[split_session.index('std::vector<SplitRect> SplitSession::PreviewRects() const'):split_session.index('std::vector<SplitRect> SplitSession::ExportRects(')]
export_rects = split_session[split_session.index('std::vector<SplitRect> SplitSession::ExportRects('):split_session.index('void SplitSession::Normalize(')]
build_split_rects = split_session[split_session.index('std::vector<SplitRect> BuildSplitRects('):split_session.index('void SplitSession::Reset(')]
check('splitSession_.PreviewRects()' in confirm_split_export and
      'splitSession_.ExportRects(1)' in confirm_split_export and
      'ResolveLongExportBoundaries(' not in confirm_split_export,
      'Split confirmation reinterprets confirmed session boundaries instead of exporting them directly')
check('detection_.boundaries, 0' in preview_rects and
      'detection_.boundaries, safetyInset' in export_rects and
      'const int inset = std::max(0, safetyInset);' in build_split_rects and
      'SplitRect rect{x.first + inset, y.first + inset, x.second - inset, y.second - inset};' in build_split_rects,
      'Split preview/export no longer share session boundaries with the required 1px safety inset')

# Model3D is a standalone single-file viewer, like PDF. Ordinary Next/Previous
# and the F thumbnail wall are 2D-image-only; explicit model opens use a new Qiewer window.
navigate = main[main.index('void Navigate(int direction)'):main.index('void NavigateSingleComparePane')]
check('if (CurrentFileUsesStandaloneViewer()) return;' in navigate and
      'const BrowseContentKind targetKind = BrowseContentKind::Image2D;' in navigate,
      'PDF/3D standalone viewers still participate in ordinary folder Next/Previous navigation')
thumb_start = main.index('const std::vector<std::size_t>& NormalThumbnailBrowserCandidateIndices() const')
thumb_candidates = main[thumb_start:thumb_start + 6000]
check('BrowseContentKindForPath(sourceFiles[i]) != BrowseContentKind::Image2D' in thumb_candidates and
      'thumbnailContentTypeChangeAuthorized_' not in main,
      'normal F-thumbnail browser still exposes PDF/3D standalone content')
navigate_to_start = main.index('void NavigateTo(size_t index,')
navigate_to = main[navigate_to_start:navigate_to_start + 7000]
check('CurrentFileUsesStandaloneViewer()' in navigate_to and
      'BrowseContentKindForPath(files_[index]) != BrowseContentKind::Image2D' in navigate_to,
      'direct NavigateTo lacks standalone-viewer/content-family guard')
check('ShouldOpenPathInNewWindow' in main and 'IsStandaloneFileViewerPath(requestedPath)' in main,
      'explicit standalone PDF/3D opens are not routed to a new Qiewer window')

# HDR/EXR/PIC stay image-side but expose explicit Advanced HDR360 capability.
check('out.capabilities |= PreviewCapability::Hdr360;' in probe,
      'valid EXR/HDR/PIC do not expose Advanced HDR360 capability')
check('s.preferredMode=AdvancedPreviewMode::Hdr360' in probe,
      'advanced button state cannot route HDR/EXR/PIC to HDR360')
check('image.suggestedEquirectangular = true;' in session,
      'explicit HDR360 entry does not opt a valid HDR image into panorama inspection')
check(('SetControlEnabledIfChanged(advancedPreviewButton_, normalWorkspace && previewButtonState.enabled);' in main or
       'add(kButtonAdvancedPreview, advancedPreviewHost_.ButtonState().enabled);' in main),
      'main toolbar does not enable Advanced button from capability state')

# Settings field borders are drawn by the setting controls themselves. Cover the
# previous lower/right-edge clipping and the native-scrollbar double repaint in
# the existing settings source regression, including every field class involved.
settings_border_ids = settings[
    settings.index('bool IsSettingsEditorPathDisplayId('):
    settings.index('void PaintSettingsFieldFrame(')
]
for field_id in [
    'kIdToolbarAutoHideSeconds', 'kIdStaticEditorPath', 'kIdRawEditorPath',
    'kIdPsdEditorPath', 'kIdAiEditorPath', 'kIdOcrEngine',
    'kIdOcrSecretId', 'kIdOcrSecretKey'
]:
    check(field_id in settings_border_ids,
          f'settings field frame regression does not cover {field_id}')
settings_border_proc_start = settings.index(
    'LRESULT CALLBACK SettingsFieldBorderSubclassProc(',
    settings.index('void PaintSettingsFieldFrame('))
settings_border_proc = settings[
    settings_border_proc_start:settings.index('void SetSettingsChildClip(', settings_border_proc_start)
]
check('PaintSettingsFieldFrame(*state, hwnd)' in settings_border_proc and
      'DrawTextW(dc, text.c_str()' in settings_border_proc,
      'settings field frame is not redrawn after the native control or path text paint')
settings_add_control = settings[
    settings.index('HWND AddControl('):
    settings.index('HWND AddSwitchControl(', settings.index('HWND AddControl('))
]
settings_framed_helper = settings[
    settings.index('bool IsSettingsFramedControlId('):
    settings.index('void PaintSettingsFieldFrame(', settings.index('bool IsSettingsFramedControlId('))
]
check('IsSettingsFieldBorderId(id)' in settings_framed_helper and
      'IsSettingsFramedControlId(id)' in settings_add_control and
      'SetWindowSubclass(control, SettingsFieldBorderSubclassProc' in settings_add_control,
      'settings fields are not connected to the shared frame painter')
settings_scroll = settings[
    settings.index('void UpdateSettingsScrollInfo('):
    settings.index('void ScrollSettingsHorizontalTo(')
]
check('SetScrollInfo(state.hwnd, SB_VERT, &info, FALSE)' in settings_scroll and
      'SetScrollInfo(state.hwnd, SB_HORZ, &horizontal, FALSE)' in settings_scroll and
      re.search(r'if \(verticalVisibilityChanged\)\s*\{\s*ShowScrollBar\(', settings_scroll) and
      re.search(r'if \(horizontalVisibilityChanged\)\s*\{\s*ShowScrollBar\(', settings_scroll) and
      'SendMessageW(state.hwnd, WM_NCPAINT, 1, 0)' in settings_scroll,
      'settings scrolling still double-redraws or skips the nonclient scrollbar repaint')

# AI/PSD share shell grammar for common controls and avoid ordinary whole-workspace erase.
check('enum class ToolGlyph' in theme and 'BuildInspectorSplit' in theme and 'DrawHistoryPane' in theme,
      'shared Editor Shell icons/history layout are missing')
ai_rail = ai_ui[ai_ui.index('// Left icon rail'):ai_ui.index('// Right inspector dock')]
ai_header = ai_ui[ai_ui.index('// Unified inspector header'):ai_ui.index('const int contentTop = rightTop + headerH;')]
ai_history = ai_ui[ai_ui.index('const auto split = editorshell::BuildInspectorSplit'):ai_ui.index('// Unified inspector header')]
ai_tool_glyphs = {
    'SelectTool': 'Select', 'ColorTool': 'Color', 'ClusterTool': 'Cluster',
    'TransformTool': 'Transform', 'Undo': 'Undo', 'Redo': 'Redo',
    'MoreCommands': 'Menu', 'Close': 'Exit',
}
check(all(f'move(s.{name}ToolButton, leftX + 6, ly, leftW - 12, editorshell::kToolButtonHeight, TRUE);' in ai_rail
          for name in ('select', 'color', 'cluster', 'transform')) and
      all(f'move(s.{name}Button,' in ai_header for name in ('undo', 'redo')) and
      'const HWND actions[]{s.moreCommandsButton,s.closeButton};' in ai_ui and
      'move(control, 6, actionY, leftW - 12, editorshell::kToolButtonHeight, TRUE);' in ai_ui and
      all(re.search(rf'case kId{button}:\s*glyph = editorshell::ToolGlyph::{glyph};\s*break;', ai_ui)
          for button, glyph in ai_tool_glyphs.items()) and
      'editorshell::DrawToolGlyph(dis->hDC,glyphRect,visual.text,glyph);' in ai_ui,
      'AI tool rail and Inspector actions do not use the shared icon controls')
check('s.bottomPanelRect = RECT{};' in ai_ui and
      's.historyHeight, s.historyCollapsed' in ai_history and
      's.inspectorSplit = {makeRect(split.upper' in ai_history and
      'makeRect(split.header.left' in ai_history and 'makeRect(split.history.left' in ai_history and
      re.search(r'editorshell::DrawHistoryPane\(dc,s\.inspectorSplit,s\.uiFont,s\.historyCollapsed,\s*'
                r'static_cast<int>\(s\.history\.size\(\)\+1\),static_cast<int>\(s\.historyCursor\)', ai_ui) and
      'PtInRect(&s->inspectorSplit.header,p)' in ai_ui and 's->historyCollapsed=!s->historyCollapsed;' in ai_ui,
      'AI does not use the fixed Inspector history split and shared history renderer')
check('g_saveOriginalButton,g_saveButton,g_imageExportButton,g_fitViewButton,g_closeButton' in psd_ui and
      'g_bottomPanelRect = RECT{};' in psd_ui and 'editorshell::BuildInspectorSplit' in psd_ui,
      'PSD does not use the shared icon rail and fixed Inspector history')
check('const UINT repaintFlags = RDW_INVALIDATE | (control == s.tree ? RDW_ERASE : RDW_NOERASE);' in ai_ui and
      'RedrawWindow(control, nullptr, nullptr, repaintFlags)' in ai_ui and
      'RDW_ALLCHILDREN' not in ai_ui and 'RDW_ALLCHILDREN' not in psd_ui and
      '(hnd == g_layerList || hnd == g_batchList)' in psd_ui and
      '? RDW_INVALIDATE | RDW_ERASE | RDW_FRAME : RDW_INVALIDATE | RDW_NOERASE' in psd_ui,
      'AI/PSD localized redraw must preserve no-erase chrome and repaint moved native fields/list backgrounds')

if errors:
    print('Qiewer P0 static contract: FAILED')
    for error in errors:
        print(' -', error)
    sys.exit(1)
print('Qiewer P0 static contract: OK')
