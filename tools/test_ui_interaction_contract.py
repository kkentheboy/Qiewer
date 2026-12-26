#!/usr/bin/env python3
from pathlib import Path
import re
import sys
import subprocess

from viewer_app_source import read_source_with_includes, read_viewer_app_main_body

ROOT = Path(__file__).resolve().parents[1]
main = read_viewer_app_main_body(ROOT)
ocr_h = (ROOT / 'src/ocr/ocr_overlay.h').read_text(encoding='utf-8')
ocr = (ROOT / 'src/ocr/ocr_overlay.cpp').read_text(encoding='utf-8')
batch_ui = read_source_with_includes('src/batch_conversion_ui.cpp', ROOT)
batch_h = (ROOT / 'src/batch_conversion_ui.h').read_text(encoding='utf-8')
batch_inc = (ROOT / 'src/viewer_app_batch_conversion.inc').read_text(encoding='utf-8')
edit_inc = (ROOT / 'src/viewer_app_edit.inc').read_text(encoding='utf-8')
toolbar_layout_h = (ROOT / 'src/toolbar_layout.h').read_text(encoding='utf-8')
toolbar_layout_cpp = (ROOT / 'src/toolbar_layout.cpp').read_text(encoding='utf-8')
edit_centering = (ROOT / 'src/edit_control_centering.h').read_text(encoding='utf-8')
settings = (ROOT / 'src/settings.cpp').read_text(encoding='utf-8')
editor_theme = (ROOT / 'src/editor_shell_theme.h').read_text(encoding='utf-8')
numeric_scrub = (ROOT / 'src/ui/numeric_scrub_edit.h').read_text(encoding='utf-8')
compare_session = (ROOT / 'src/compare_session_runtime.h').read_text(encoding='utf-8')
operation_gate = (ROOT / 'src/operation_gate.cpp').read_text(encoding='utf-8') if (ROOT / 'src/operation_gate.cpp').exists() else ''
operation_gate_h = (ROOT / 'src/operation_gate.h').read_text(encoding='utf-8') if (ROOT / 'src/operation_gate.h').exists() else ''
tooltip_catalog = (ROOT / 'src/tooltip_catalog.cpp').read_text(encoding='utf-8')
hsl_popup = (ROOT / 'src/ui/hsl_color_picker_popup.cpp').read_text(encoding='utf-8')

failures = []
def require(condition, message):
    if not condition:
        failures.append(message)

def block(text, start_token, end_token):
    start = text.find(start_token)
    if start < 0:
        return ''
    end = text.find(end_token, start + len(start_token))
    return text[start:] if end < 0 else text[start:end]

# Hotkey routing / input focus.
require('bool IsTextEntryFocused() const noexcept' in main,
        'text-entry focus guard is missing')

# UI-002: numeric scrub must preserve a single value/commit owner and cancel
# captured gestures when the control becomes unavailable or is destroyed.
scrub_mouse_up = block(numeric_scrub, 'case WM_LBUTTONUP:', 'case WM_LBUTTONDBLCLK:')
scrub_lifecycle = block(numeric_scrub, 'case WM_CAPTURECHANGED:', 'case WM_KEYDOWN:')
scrub_destroy = block(numeric_scrub, 'case WM_NCDESTROY:', 'default:')
scrub_policy = block(numeric_scrub, 'inline bool CanInteract(', 'inline void FinishDrag(')
scrub_live_gate = block(numeric_scrub, 'const auto canInteractNow =', 'switch (message)')
scrub_finish = block(numeric_scrub, 'inline void FinishDrag(', 'inline void PlaceInsertCaretAtPoint(')
scrub_visibility = block(numeric_scrub, 'inline bool IsNumericScrubWindowVisible(', 'struct NumericScrubEditState')
require('if (IsWindowVisible(hwnd)) return true;' in scrub_visibility and
        '#if defined(QIEWER_ENABLE_TEST_HOOKS)' in scrub_visibility and
        '!IsWindowEnabled(hwnd)' in scrub_policy and '!IsNumericScrubWindowVisible(hwnd)' in scrub_policy and
        'const bool allowed = CanInteract(hwnd, *state);' in scrub_live_gate and
        'allowed && stillAttached() && IsWindowEnabled(hwnd) && IsNumericScrubWindowVisible(hwnd)' in scrub_live_gate and
        'const bool commit = canInteractNow();' in scrub_mouse_up and
        'if (stillAttached() && state->pointerDown && state->dragging)' in scrub_mouse_up and
        'FinishDrag(hwnd, *state, commit, true);' in scrub_mouse_up and
        'onEnd(commit && stillInteractive, changed, startValue);' in scrub_finish,
        'numeric scrub must cancel rather than commit when disabled during a captured drag')
require('case WM_CANCELMODE:' in scrub_lifecycle and 'case WM_ENABLE:' in scrub_lifecycle and
        'case WM_SHOWWINDOW:' in scrub_lifecycle and 'FinishDrag(hwnd, *state, false, true);' in scrub_lifecycle,
        'numeric scrub must cancel on capture cancellation, disable, and hide')
require('FinishDrag(hwnd, *state, false, true);' in scrub_destroy,
        'destroying a numeric scrub edit must close the active gesture as a cancel')

scrub_double_click = block(numeric_scrub, 'case WM_LBUTTONDBLCLK:', 'case WM_SETFOCUS:')
require('EM_SETSEL, 0, -1' in scrub_double_click and 'onReset' not in scrub_double_click,
        'numeric double-click must select the value and never reset')
require('BlurNumericScrubOnOutsideClick(hwnd_)' in main and
        'RouteNumericScrubMessage(message)' in main and
        'RouteNumericScrubMessage(message)' in settings and
        'RouteNumericScrubMessage(message)' in batch_ui,
        'numeric text edit must lose focus on outside pointer routing')

# Shared numeric row geometry and the special Chroma/annotation layouts.
transform_edit_create = block(main, 'HWND CreateTransformEditControl(', 'void EnsureCustomCropControls()')
sequence_create = block(main, 'void EnsureSequenceControls()', 'void EnsureChromaControls()')
chroma_create = block(main, 'void EnsureChromaControls()', 'void EnsureCompareControls()')
redact_create = block(edit_inc, 'void EnsureRedactControls()', 'bool FullEditorVisible() const noexcept')
pdf_create = block((ROOT / 'src/viewer_app_pdf.inc').read_text(encoding='utf-8'),
                   'void EnsurePdfControls()', 'void AddPdfToolbarTooltips()')
require('kInputHeight = 28' in editor_theme and
        'Ui(qiewer::editorshell::kInputHeight)' in transform_edit_create and
        'Ui(qiewer::editorshell::kInputHeight)' in sequence_create and
        'Ui(qiewer::editorshell::kInputHeight)' in chroma_create and
        'Ui(qiewer::editorshell::kInputHeight)' in redact_create and
        'Ui(qiewer::editorshell::kInputHeight)' in pdf_create,
        'editable numeric controls must use the shared 28-DIP input height')
parameter_track = block(main, 'void PaintLinearParameterTrack(', 'bool ChromaParameterGestureActive(')
require('Ui(1)' in parameter_track and 'Ui(5)' in parameter_track,
        'shared parameter tracks must retain the 2-DIP line and 10-DIP round thumb')
require('kInspectorValueVerticalInsetDip = 3.0f' in toolbar_layout_cpp and
        'rowHeightDip = 34.0f' in toolbar_layout_h and
        'ParameterUsesInlineSlider' in toolbar_layout_cpp and 'sliderInline = true' in toolbar_layout_cpp,
        'editor inspector must keep label/slider/value on one row when width permits and use 28-DIP fields')
chroma_track = block(main, 'RECT ChromaParameterTrackRect(', 'void PaintLinearParameterTrack(')
require('ChromaParameterTrackRect' in main and 'Ui(1)' in parameter_track and
        'chromaToleranceEdit_' in chroma_create and 'chromaConnectivityEdit_' in chroma_create and
        'SetChromaToleranceValue' in main and 'SetChromaConnectivityValue' in main,
        'Chroma slider labels and numeric fields must continue to share the same parameter values')
require('redactBrushSizeButton_' in redact_create and 'redactEraserSizeEdit_' in redact_create and
        'SyncAnnotationEraserSizeText' in edit_inc and 'CommitAnnotationEraserSizeInput' in edit_inc and
        'kRedactBrushSliderMinimum = 0' in main and 'kRedactBrushSliderMaximum = 199' in main,
        'annotation brush size slider and direct input must preserve their shared diameter mapping and range')
require('bool BlockGlobalShortcutInNestedMode' in main or 'ResolveKeyRoute' in main,
        'nested-mode global shortcut guard is missing')
require('case WM_KEYUP:' in main and 'HandleKeyUp(wParam);' in main,
        'WM_KEYUP routing is missing')
require('(std::uintptr_t{1} << 30u)' in main and 'navigationKeyAutoRepeat_' in main,
        'navigation ribbon does not distinguish real WM_KEYDOWN auto-repeat from manual taps')
require('navigationProcessPersistentRibbon_' in main and 'NavigationMetadataBandTravelMs' in main,
        'navigation ribbon persistent/cadence visual state is missing')
if "if (BlockGlobalShortcutInNestedMode(key, control)) return;" in main:
    ctrl_o_region = block(main, "if (BlockGlobalShortcutInNestedMode(key, control)) return;", "if (IsChromaMode())")
    require('SetSequencePreviewEnabled(false)' not in ctrl_o_region,
            'Ctrl+O still silently exits sequence mode')
else:
    require('ResolveKeyRoute' in main and 'KeyRouteOwner::SequenceMode' in main,
            'Ctrl+O still silently exits sequence mode')
require('CanReplaceCurrentSource(&replaceReason)' in block(main, 'void OpenPath(', 'void QueueFolderScan('),
        'OpenPath does not route through the source-replacement guard')
replace_guard = block(main, 'bool CanReplaceCurrentSource(', 'bool PrepareActiveWorkspaceForWindowClose(')
require('SequenceActive() || IsSequenceWorkspace()' in replace_guard or
        ('CanReplaceSource()' in replace_guard and
         'state_.sequenceActive || state_.sequenceWorkspace' in operation_gate),
        'sequence mode is missing from source-replacement protection')
handle_key = block(main, 'void HandleKey(WPARAM key)', 'void StartClearCachesAsync')
if 'void HandleSequenceKeyRoute(WPARAM key)' in main:
    sequence_keys = block(main, 'void HandleSequenceKeyRoute(WPARAM key) {', 'void HandleAdvancedPreview2DKeyRoute(')
    for token in ('StepSequence(-1)', 'StepSequence(1)', 'ToggleSequencePlayback()'):
        require(token in sequence_keys, f'sequence keyboard ownership missing: {token}')
    require('SetSequencePreviewEnabled(false)' in main, 'sequence keyboard ownership missing: SetSequencePreviewEnabled(false)')
    require("R/Delete/Open/Save/Undo" in sequence_keys,
            'sequence keyboard guard does not document swallowed browse/edit keys')
else:
    sequence_keys = block(handle_key, 'if (SequenceActive() || IsSequenceWorkspace()) {', 'if (workspaceMode_ == WorkspaceMode::CompressionCompare')
    for token in ('StepSequence(-1)', 'StepSequence(1)', 'ToggleSequencePlayback()', 'SetSequencePreviewEnabled(false)'):
        require(token in sequence_keys, f'sequence keyboard ownership missing: {token}')
    require("R/Delete/Open/Save/Undo" in sequence_keys,
            'sequence keyboard guard does not document swallowed browse/edit keys')

if 'void HandleCompareKeyRoute(WPARAM key, bool control)' in main:
    compare_keys = block(main, 'void HandleCompareKeyRoute(WPARAM key, bool control) {', 'void HandleNormalKeyRoute(')
    compare_zoom = block(main, 'void ZoomCompareFromKey(', 'void HandleCompareKeyRoute(')
    require('FitActiveComparePane();' in compare_keys and 'ZoomCompareFromKey(delta);' in compare_keys and
            'ZoomCompare(delta, center);' in compare_zoom,
            'compare keyboard routing is not self-contained')
else:
    compare_keys = block(handle_key, 'if (IsCompareVisualMode()) {', "if (workspaceMode_ == WorkspaceMode::Normal && control && key == 'V')")
    require('FitActiveComparePane();' in compare_keys and 'ZoomCompare(' in compare_keys,
            'compare keyboard routing is not self-contained')
require('PrepareActiveWorkspaceForWindowClose()' in main and
        'if (!PrepareActiveWorkspaceForWindowClose()) return 0;' in main,
        'window close does not protect active modal workspaces')
require('workspaceMode_ != WorkspaceMode::Normal || SequenceActive()' in block(main, 'void ReloadCurrentFromDisk(', 'void ReloadBitmapsAfterDeviceLoss('),
        'reload can still cut through an active special mode')

# Crop: visible actions, ratios, fixed-aspect implementation, thirds grid.
for token in ('kButtonCropAspectFree', 'kButtonCropAspectSquare', 'kButtonCropAspectFourThree',
              'kButtonCropAspectThreeTwo', 'kButtonCropAspectSixteenNine', 'kButtonCropAspectThreeFour',
              'kButtonCropAspectTwoThree', 'kButtonCropAspectNineSixteen'):
    require(token in main, f'crop aspect control missing: {token}')
for bad in ('kButtonCropAspectFreeAspectSquareAspectFourThree',
            'kButtonCropAspectThreeTwoAspectSixteenNine',
            'kButtonCropAspectThreeFourAspectTwoThreeAspectNineSixteen'):
    require(bad not in main, f'composite crop aspect identifier returned: {bad}')
require('SetCropAspectPreset(CropAspectPreset preset)' in main,
        'crop aspect preset handler is missing')
require('const double activeAspect = ActiveCropAspect();' in main,
        'crop dragging does not use the active preset aspect')
require('for (int third = 1; third <= 2; ++third)' in main,
        'crop thirds grid is missing')
require('cropAspectButton_ = CreateOwnerButton(L"自由"' in main and
        'case kButtonCropAspectMenu: icon = Icon::ChevronDown;' in main and
        'DrawToolbarGlyph(item->hDC, id, arrowRect, text, pressed);' in main,
        'crop aspect selector does not advertise its dropdown interaction')
toolbar_layout = block(main, 'void LayoutToolbarButtons()', 'void UpdateToolbarState()')
crop_start = 'if (toolbarMode == fasticc::ToolbarLayoutMode::Crop)' if 'if (toolbarMode == fasticc::ToolbarLayoutMode::Crop)' in toolbar_layout else 'if (effectiveMode == WorkspaceMode::Crop)'
quick_crop_layout = block(toolbar_layout, crop_start, 'finishLayout();' if 'if (toolbarMode == fasticc::ToolbarLayoutMode::Crop)' in toolbar_layout else 'if (compareWorkspace)')
require('place(customCropCancelButton_' in quick_crop_layout and 'place(customCropConfirmButton_' in quick_crop_layout,
        'quick crop must expose explicit cancel/confirm actions')
require('cropScaleLabelButton_' not in quick_crop_layout and 'cropScaleEdit_' not in quick_crop_layout and
        'cropScaleUnitButton_' not in quick_crop_layout,
        'visible quick-crop toolbar must not expose output multiplier controls')
inspector_layout = block(toolbar_layout, 'if (toolbarMode == fasticc::ToolbarLayoutMode::Edit)', 'finishLayout();')
inspector_action_controls = block(edit_inc, 'HWND EditorControlForInspectorAction(', 'bool ResetEditorCardParameters(')
require('EditorControlForInspectorAction(action.id)' in inspector_layout and
        'EditorInspectorActionId::CropCancel: return editorCropCancelButton_' in inspector_action_controls and
        'EditorInspectorActionId::CropConfirm: return editorCropConfirmButton_' in inspector_action_controls,
        'edit crop option row must expose cancel/confirm actions')
require(not any(control in inspector_layout + inspector_action_controls
                for control in ('cropScaleLabelButton_', 'cropScaleEdit_', 'cropScaleUnitButton_')),
        'edit crop option row must not expose output multiplier controls')

# Compare: one unified session. Persistent role labels use user-facing names;
# compact A/B/C/D badges remain available for dense drag/status surfaces.
require('case CompareRole::Original: return L"原图";' in main,
        'compare original role label is missing')
require('case CompareRole::Compare1: return L"对比1";' in main and
        'case CompareRole::Compare2: return L"对比2";' in main and
        'case CompareRole::Compare3: return L"对比3";' in main,
        'compare role labels are not independently identifiable')
require('CompareSessionKind' not in main and 'compareSessionKind_' not in main and
        'role += L" · 锁定";' not in main,
        'legacy AutoMerged compare lock/session state returned')
require('DrawCompareEmptyPicker' in main and 'DrawThumbnailCardLabel(cell, L"添加文件"' not in main,
        'empty compare-pane thumbnail browser must not reintroduce the removed add-file tile')
require('ComparePaneIsEmptyReplaceable(pane)' in main and 'HitCompareEmptyPicker' in main and
        'StartCompareLoad(selectedPath, pane, CompareLoadReason::Thumbnail);' in main,
        'replaceable empty compare roles are not clickable through folder thumbnails')
require('void OpenDialog(int compareTargetPane = -1)' in main,
        'OpenDialog cannot target a comparison pane')

# Chroma: stable row + parameter disclosure instead of dumping every parameter.
require('constexpr UINT kButtonChromaParameters = 1049;' in main,
        'chroma parameters toggle is missing')
require('bool chromaParametersVisible_' in main,
        'chroma parameters visibility state is missing')
require('L"移除"' in main and 'L"恢复"' in main and 'L"全图同色"' in main and 'L"相连区域"' in main,
        'chroma scope/operation terminology is missing')
require('bool CanChromaRestore() const noexcept' in main and
        'add(kButtonChromaSubtract, !chromaBusy_ && chromaToolMode_ != ChromaToolMode::None && CanChromaRestore());' in main and
        'add(kButtonChromaSubtract, maskInteractive && chromaToolMode_ != ChromaToolMode::None && canRestore);' in main,
        'chroma restore button is not gated by CanChromaRestore in both Quick Chroma and Full Editor Mask')
require('Stable primary row' in main and 'if (chromaParametersVisible_)' in main,
        'chroma controls are not split into stable primary/parameter layers')

# Sequence: keep the normal left utility order, then the player controls.
sequence_layout = block(main, 'if (sequenceActive) {', 'if (redact) {')
for token in ('place(settingsButton_', 'place(sequenceButton_', 'place(openButton_',
              'place(buttons_[0]', 'place(sequencePlayButton_', 'place(buttons_[1]'):
    require(token in sequence_layout, f'sequence control missing: {token}')
order = [sequence_layout.find(token) for token in (
    'place(settingsButton_', 'place(sequenceButton_', 'place(openButton_',
    'place(buttons_[0]', 'place(sequencePlayButton_', 'place(buttons_[1]')]
require(order == sorted(order), 'sequence toolbar order is not Settings / Sequence / Open / Previous / Play / Next')
require('(normalWorkspace || sequenceActive)' in main or ('ToolbarLayoutMode::Sequence' in main and 'add(kButtonOpen' in main), 'Open is not enabled while sequence mode is active')
require('id == kButtonOpen' in block(main, 'bool IsCommandAllowedDuringSequenceBuffering', 'void UpdateToolbarState()'),
        'Open is blocked while sequence buffering is active')

require('CurrentOperationGate().CanDelete().allowed' in main and
        'state_.recipeSaveBusy' in operation_gate and
        'state_.fileCommitBusy' in operation_gate,
        'destructive Delete hotkey is not protected by the shared async-source OperationGate')

# Native recycle is one capability projection.  The standard Windows path is
# now available, so the persisted preference remains an ordinary enabled
# setting; the shared capability query still owns the projection.
require('#include "operation_gate.h"' in settings and
        'OperationGate::NativeRecycleAvailable()' in settings and
        'SetWindowTextW(state.replaceSourceAfterFormatChange' in settings and
        'L"格式转换后回收原文件"' in settings and
        'EnableWindow(state.replaceSourceAfterFormatChange' in settings,
        'Settings does not project the shared native-recycle capability')
require('#include "operation_gate.h"' in tooltip_catalog and
        'OperationGate::NativeRecycleAvailable()' in tooltip_catalog and
        '仅当保存流程明确要求替换源文件且必须转换格式时' in tooltip_catalog,
        'Settings recycle tooltip does not use the shared native-recycle capability')
require('NativeRecycleAvailable' in operation_gate_h and
        'NativeRecycleUnavailableReason' in operation_gate_h and
        re.search(r'NativeRecycleAvailable\(\).*?return true;', operation_gate_h, re.S),
        'OperationGate native-recycle capability declaration is missing or disabled')

# Visual-state semantics: no retired Selection destructive toolbar action remains.
require('const bool dangerAction = false;' in main,
        'retired selection destructive toolbar state returned')
require('Cancel/Exit stays neutral on the original light toolbar theme.' in main,
        'cancel/exit neutral-color contract is missing')
require('RGB(66, 119, 164)' not in main and 'D2D1::ColorF(0.0f, 0.47f, 0.84f)' not in main and 'COLOR_HIGHLIGHT' not in main,
        'legacy/system blue active accent remains in the main UI')

# Auto-optimize: current EditWorkspace parameter controls and route.
require('editorAutoStrengthButton_' in main and 'editorAutoLuminanceButton_' in main and
        'editorAutoColorButton_' in main,
        'EditWorkspace auto-optimize numeric controls are missing')
editor_parameter_texts = block(main, 'void UpdateEditorControlTexts()', 'void ')
require('EditorParameterLabel(kind)' in editor_parameter_texts and
        'EditorParameterValueText(kind, true)' in editor_parameter_texts and
        'SyncEditorParameterWidgets(kind)' in editor_parameter_texts and
        'SetControlTextIfChanged(widget.value, EditorParameterValueText(kind))' in edit_inc and
        'DrawTextW(item->hDC, EditorParameterLabel(kind)' in main,
        'EditWorkspace auto-optimize values are not rendered')
require('case kButtonAutoOptimize:' in main and 'EnterEditWorkspace();' in main and
        'bool EnsureEditorAutoOptimizePlan()' in main,
        'main Auto Optimize entry is not routed through EditWorkspace')

# All Inspector parameter rows project resident inline sliders from Inspector geometry.
inline_inspector_geometry = block(toolbar_layout_cpp,
    'EditorInspectorLayout BuildEditorInspectorLayout(', 'EditorCardId HitTestEditorCardHeader(')
require('bool sliderInline = false;' in toolbar_layout_h and
        'bool expandedDetailsVisible = false;' in toolbar_layout_h and
        'ParameterUsesInlineSlider(' in inline_inspector_geometry and
        'parameter.sliderInline = true;' in inline_inspector_geometry,
        'Inline parameter slider must remain a derived Inspector layout projection')
inspector_layout = block(main, 'void LayoutToolbarButtons()', 'void UpdateToolbarState()')
require('row.sliderInline' in inspector_layout and 'row.expandedDetailsVisible' in inspector_layout,
        'inline slider HWND placement must remain distinct from its optional range detail row')
# ED-02: Color Adjustment retains all sliders at narrow widths without exposing
# a separate range band. Native edit/trackbar continue using the same value owner.
require('const bool colorWrapped = !sliderInline && input.tool == EditTool::ColorAdjustment;' in inline_inspector_geometry and
        'else if (colorWrapped)' in inline_inspector_geometry and
        'row.sliderInline || row.expanded || row.sliderVisible' in inspector_layout,
        'narrow color rows must retain their native slider without a range band')
require('widget.rangeTooltip = std::wstring(EditorParameterLabel(kind))' in edit_inc and
        'steps.minValue, steps.maxValue' in edit_inc and
        'AddToolbarTooltip(widget.value, widget.rangeTooltip.c_str())' in edit_inc and
        'AddToolbarTooltip(widget.slider, widget.rangeTooltip.c_str())' in edit_inc,
        'parameter ranges must be exposed by a tooltip derived from existing bounds')
require('app->Ui(2)' in edit_inc and 'trackTop + trackHeight' in edit_inc and
        'rangeMin < 0 && rangeMax > 0' in edit_inc,
        'resident trackbars must retain 2-DIP tracks with zero/minimum fill origin')
dblclk_block = block(main, 'case WM_LBUTTONDBLCLK:', 'case WM_LBUTTONDOWN:')
require('HandleEditorInspectionOverlayClick(' in dblclk_block,
        'Editor histogram inspection overlay must consume double-clicks before viewport zoom')
editor_inspection = block(main, 'void DrawEditorInspectionOverlay()', 'void DrawEditorClippingOverlay(')
require(all(token in editor_inspection for token in (
            'UiPalette::kSurfacePanel', 'UiPalette::kShellBorder', 'UiPalette::kTextPrimary',
            'UiPalette::kTextSecondary', 'UiPalette::kBrandLightFill', 'UiPalette::kBrandLightText',
            'UiPalette::kQuietControlFill', 'UiPalette::kControlBorder')) and
        'D2D1::ColorF(0.18f, 0.44f, 0.88f, 0.92f)' in editor_inspection and
        'D2D1::ColorF(0.10f, 0.62f, 0.29f, 0.92f)' in editor_inspection and
        'D2D1::ColorF(0.86f, 0.20f, 0.20f, 0.92f)' in editor_inspection and
        'D2D1::ColorF(42.0f / 255.0f, 52.0f / 255.0f, 65.0f / 255.0f' not in editor_inspection,
        'Editor inspection HUD must use shared chrome tokens while preserving semantic RGB histogram channels')
parameter_value_owner = block(edit_inc, 'static LRESULT CALLBACK EditorParameterValueSubclassProc(',
                              'void EnsureEditorParameterWidgets()')
parameter_widget_creation = block(edit_inc, 'void EnsureEditorParameterWidgets()',
                                  'static LRESULT CALLBACK EditorParameterSliderSubclassProc(')
parameter_slider_route = block(edit_inc, 'bool HandleEditorParameterSlider(', 'void QueueEditorParameterPreview(')
parameter_value_commit = block(edit_inc, 'void CommitEditorParameterInput(', 'void ExpandEditorParameterSlider(')
require('ES_RIGHT | ES_AUTOHSCROLL' in parameter_widget_creation and
        'TRACKBAR_CLASSW' in parameter_widget_creation and 'WS_TABSTOP' in parameter_widget_creation and
        'GetNextDlgTabItem(' in parameter_value_owner and 'WM_KILLFOCUS' in parameter_value_owner and
        'SetEditorParameterValue(kind' in parameter_slider_route and
        'QueueEditorParameterPreview();' in parameter_slider_route and
        'EndEditorParameterScrub(false)' in parameter_slider_route and
        'Session().Checkpoint(EditorParameterHistoryLabel(kind))' in parameter_value_commit,
        'Basic Lighting must keep native keyboard/focus, slider preview, and one Session history path')

# Thumbnail navigation clarity: 4.5.97+ uses the in-canvas F browser, not the retired bottom strip.
require('ToggleViewportThumbnailBrowserAtCursor' in main and 'DrawNormalThumbnailBrowser' in main and
        'HandleNormalThumbnailBrowserWheel' in main and 'HandleNormalThumbnailBrowserClick' in main,
        'normal viewport thumbnail browser routing is incomplete')
require('ToggleCompareThumbnailBrowser' in main and 'ComparePaneAtPoint(point.x, point.y)' in main,
        'compare viewport thumbnail browser cannot target the pane under the cursor')
for dead in ('BeginThumbnailStripPan', 'UpdateThumbnailStripPan', 'EndThumbnailStripPan',
             'thumbnailStripPanning_', 'thumbnailDragging_', 'thumbnailStripVisible_'):
    require(dead not in main, f'retired thumbnail-strip state remains: {dead}')

# OCR: explicit copy-all and single-column reading-order protection.
require('RECT copyButtonRect_' in ocr_h and 'bool CopyAllToClipboard();' in ocr_h,
        'OCR copy-all control state is missing')
require('L"复制全部"' in ocr and 'CopyAllToClipboard()' in ocr,
        'OCR copy-all action is missing')
require('const bool canUseTwoColumns = false' in ocr,
        'OCR still auto-splits long plain text into two columns')

# OCR result remains a bounded reading card inside the right-hand split pane.
require('RECT cardRect_' in ocr_h and 'overlay->resultTitle_.c_str()' in ocr and
        'cardRect_ = RECT{pad, pad' in ocr and
        'const int contentWidth' in ocr and
        'const int contentBottom' in ocr,
        'OCR result is not laid out as the right-hand reading pane')
require('availableWidth' in ocr and 'availableHeight' in ocr,
        'OCR card lacks small-window bounds protection')

# Navigation and shared toolbar commands have direct mode guards, not just hidden buttons.
for function_name, end_marker in ((
        'void Navigate(int direction)', 'void NavigateTo(size_t index,'),
        ('void NavigateTo(size_t index,', 'void LoadCurrent')):
    segment = block(main, function_name, end_marker)
    require('workspaceMode_ != WorkspaceMode::Normal && workspaceMode_ != WorkspaceMode::Sequence' in segment,
            f'navigation direct-call mode guard is missing: {function_name}')
require('if (workspaceMode_ == WorkspaceMode::Compare) ExitCompareWorkspace();' in main,
        'compare-exit command can still exit an unrelated workspace')
require('workspaceMode_ == WorkspaceMode::Normal || workspaceMode_ == WorkspaceMode::Sequence' in
        block(main, 'case kButtonSettings:', 'case kContextEdit:'),
        'settings command can still open through an unrelated modal workspace')

require('notification == BN_CLICKED && IsSequenceWorkspace()' in
        block(main, 'case kButtonSequenceLoop:', 'case kButtonSettings:'),
        'sequence-only loop command can still mutate settings outside sequence workspace')

# Direct entry points reject cross-mode activation even if a stray command reaches them.

for function_name, end_marker in ((
        'void RotateCurrent(bool clockwise)', 'void FlipCurrent(bool horizontal)'),
        ('void FlipCurrent(bool horizontal)', 'void DisarmFlipToggle()')):
    segment = block(main, function_name, end_marker)
    require('workspaceMode_ != WorkspaceMode::Normal' in segment or
            ('CanMutateImage()' in segment and '!state_.normalWorkspace' in operation_gate),
            f'direct edit entry lacks normal-workspace guard: {function_name}')
edit_entry = block(main, 'bool EnterEditWorkspace(bool quickOverlay = false)', 'void HandleEditWorkspacePrepareTerminal(')
require('bool EnterEditWorkspace(bool quickOverlay = false)' in main and
        ('workspaceMode_ != WorkspaceMode::Normal' in edit_entry or
         ('CanEnterEdit()' in edit_entry and '!state_.normalWorkspace' in operation_gate)),
        'edit workspace direct-entry guard is missing')
require('if (enabled && (workspaceMode_ != WorkspaceMode::Normal || clipboardPasteBusy_)) return;' in main,
        'sequence direct-entry guard is missing')
require('EnterCustomCompressionCrop' not in main and
        'QueuePendingCustomCompression' not in main,
        'custom compression entry points must remain retired')
viewport_browser = block(main, 'void ToggleViewportThumbnailBrowserAtCursor', 'bool ComparePaneIsEmptyReplaceable')
require('workspaceMode_ == WorkspaceMode::Normal' in viewport_browser and
        'workspaceMode_ == WorkspaceMode::Compare' in viewport_browser and
        'advancedPreviewHost_.AdvancedActive()' in viewport_browser and 'SequenceActive()' in viewport_browser,
        'viewport thumbnail browser direct-entry guards are incomplete')
left_down = block(main, 'void HandleLeftButtonDown(int x, int y)', 'void HandleLeftButtonUp')
require('ComparePaneShowsThumbnailBrowser(browserPane)' in left_down and
        'StartCompareLoad(selectedPath, browserPane, CompareLoadReason::Thumbnail)' in left_down,
        'compare viewport thumbnail click does not fill the pane under the pointer')

# Geometry/visual regressions found after the first UI refactor.
require('DragQueryPoint(drop, &dropPoint)' in main and
        'ComparePaneAtPoint(point.x, point.y)' in main and
        'HandleDroppedImagePaths(paths, dropPoint, hasClientDropPoint, count)' in main and
        'HandleDroppedImagePath(paths.front(), point, hasPoint, 1u)' in main,
        'Explorer compare drop does not honor the actual pane under the pointer')
require('bool CanReplaceCompareRole(CompareRole role) const noexcept' in main and
        'if (role == CompareRole::Original)' in main and
        'SyncComparisonRolesForReplacementOriginal' in main and
        'ConfirmManualOriginalReplacement()' not in main and
        '自动合并对比中的原图不可替换' not in main,
        'unified compare Original replacement policy is missing')
grid_layout = block(main, 'CompareEmptyPickerLayout BuildThumbnailGridLayout',
                    'bool ViewportThumbnailBrowserActive() const noexcept')
normal_browser_layout = block(main, 'CompareEmptyPickerLayout BuildNormalThumbnailBrowserLayout',
                              'std::vector<std::size_t> NormalThumbnailBrowserCandidateIndices')
require('layout.visibleRows' in grid_layout and 'layout.visibleCapacity' in grid_layout and
        'scrollRow = std::clamp' in grid_layout and 'BuildThumbnailGridLayout(' in normal_browser_layout and
        'normalThumbnailBrowserState_.scrollRow' in normal_browser_layout,
        'viewport thumbnail browser adaptive shared grid/scroll layout is incomplete')
require(('std::vector<std::vector<ToolbarMeasuredRect>> rows;' in main and 'maximumRowSpan' in main) or
        ('void UpdateToolbarMinimumWidth()' in main and 'toolbarMinimumWindowWidth_ = 0;' in main),
        'expanded multi-row toolbar sizing contract is missing')
minmax = block(main, 'case WM_GETMINMAXINFO:', 'case WM_DPICHANGED:')
require('kMinimumWindowWidthDip = 640' in main and 'kMinimumWindowHeightDip = 480' in main and
        'Ui(kMinimumWindowWidthDip)' in minmax and 'Ui(kMinimumWindowHeightDip)' in minmax,
        '640x480 DIP minimum window protection is missing')
require('void DrawSharedPanelChrome(' in main and
        'DrawSharedPanelChrome(panel, fasticc::UiPanelChromeVariant::Toolbar);' in main and
        'panelControlBrush_ = CreateSolidBrush(RGB(246, 246, 246))' in main,
        'main toolbar did not preserve the shared Qiewer light panel theme')
for token in ('kToolbarAutoHideDurationMs = 400', 'kToolbarAutoShowDurationMs = 200',
              'settings_.toolbarAutoHideSeconds', 'kToolbarAutoHideIdleTimerId = 116',
              'ScheduleToolbarAutoHideAfterIdle', 'HandleToolbarAutoHideIdleTimer',
              'ToolbarPanelBaseRect()', 'ToolbarRevealZoneContainsPoint',
              'SetToolbarAutoHideTarget(true, true)', 'AdvanceToolbarAutoHideAnimation()',
              'toolbarAutoHideAnimating_ || rightLoopSelectionVeilFading_',
              'uiFeedbackTicker_.StartUs(hwnd_, kMessageUiFeedbackTick, intervalUs)',
              'UiFeedbackTickIntervalUs()', 'UiAnimationTickUs()',
              'SetTimer(hwnd_, kUiFeedbackTimerId, interval, nullptr)',
              'UiAnimationTickMs()'):
    require(token in main, f'idle-aware screenshot-safe shared-motion toolbar missing: {token}')
reveal_zone = block(main, 'bool ToolbarRevealZoneContainsPoint',
                    'void CancelToolbarAutoHideIdleTimer')
require('clientHeight * 0.32f' in reveal_zone and 'UiF(220.0f)' in reveal_zone and
        'UiF(420.0f)' in reveal_zone and '* 0.60f' in reveal_zone and
        'const float revealWidth = baseWidth * 1.10f;' in reveal_zone and
        'horizontalPadding' not in reveal_zone,
        'toolbar reveal zone does not match the reduced-height / 110%-width contract')
require('toolbarRevealWaitsForMovement_' in main and 'genuinelyMoved' in
        block(main, 'void UpdateToolbarAutoHideFromCursor()',
              'void CaptureToolbarControlsForAnimation('),
        'idle-hidden toolbar can reappear without genuine pointer movement')
require('justLeftRevealZone' in main and
        'ScheduleToolbarAutoHideAfterIdle(justLeftRevealZone)' in main,
        'motion outside the reveal zone can still postpone hiding indefinitely')
require('0.985f * opacity' not in block(main, 'void DrawToolbarBackground()',
                                       'void MoveToolbarControlsForAnimation(float previousProgress)'),
        'toolbar panel still alpha-fades independently from native child buttons')
toolbar_animation = block(main, 'void MoveToolbarControlsForAnimation(float previousProgress)',
                          'bool ToolbarPanelContainsPoint(')
require('BeginDeferWindowPos' in toolbar_animation and 'DeferWindowPos' in toolbar_animation and
        'MoveToolbarControlsForAnimation(previousProgress);' in toolbar_animation and
        'toolbarAutoHideTarget_ >= 0.5f ? SWP_NOREDRAW : 0u' in toolbar_animation and
        'offsetFromStart' in toolbar_animation,
        'toolbar animation still lacks batched native-control movement')
require('if (toolbarAutoHideAnimating_) AdvanceToolbarAutoHideAnimation();' in main and
        'uiFeedbackTicker_.Acknowledge' in main and
        'SetTimer(hwnd_, kUiFeedbackTimerId, interval, nullptr)' in main,
        'toolbar animation is not routed through the shared high-resolution UI ticker with fallback')
advance_animation = block(main, 'void AdvanceToolbarAutoHideAnimation()',
                          'bool ToolbarPanelContainsPoint(')
require('RedrawWindow(control.hwnd' in advance_animation and
        'RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW' in advance_animation,
        'toolbar show completion does not force a clean native-control repaint')
require(advance_animation.find('MoveToolbarControlsForAnimation(previousProgress);') >= 0 and
        advance_animation.find('LayoutToolbarButtons();') > advance_animation.find('if (t >= 1.0f)'),
        'toolbar animation still performs a full layout on every frame')
cursor_autohide = block(main, 'bool ToolbarCursorAutoHideEligible() const noexcept',
                        'bool ToolbarInteractionOwnsFocusOrCapture() const')
require('const WorkspaceSurface surface = ActiveWorkspaceSurface();' in cursor_autohide and
        'surface == WorkspaceSurface::Image' in cursor_autohide and
        'surface == WorkspaceSurface::Compare' in cursor_autohide and
        'surface == WorkspaceSurface::PdfReading' in cursor_autohide and
        'surface == WorkspaceSurface::AdvancedPreview &&' in cursor_autohide and
        '(CurrentBrowseContentIsModel() || startupDirectModelEntryPending_)' in cursor_autohide and
        'WorkspaceSurface::PdfPageSelection' not in cursor_autohide and
        'WorkspaceSurface::Edit' not in cursor_autohide and
        'IsCompareVisualMode()' not in cursor_autohide,
        'cursor auto-hide must include standalone models and exclude advanced editing workspaces')
activate_handler = block(main, 'case WM_ACTIVATE:', 'case WM_COMMAND:')
require('GetWindowThreadProcessId(activatedWindow, &activatedProcessId)' in activate_handler and
        'activatedProcessId != GetCurrentProcessId()' in activate_handler and
        'toolbarExternalDeactivated_' in activate_handler,
        'same-process Qiewer popups can still be mistaken for an external screenshot overlay')
mouse_leave_handlers = re.findall(r'case WM_MOUSELEAVE:\s*\{(?:(?!case WM_).)*', main, re.S)
mouse_leave = [handler for handler in mouse_leave_handlers if 'ClearCrossWorkspaceHoverState();' in handler]
require(len(mouse_leave) == 1 and 'UpdateToolbarAutoHideFromCursor();' in mouse_leave[0] and
        'SetToolbarAutoHideTarget(true);' not in mouse_leave[0],
        'main-window mouse leave bypasses the interactive-workspace auto-hide gate')
toolbar_state = block(main, 'void UpdateToolbarState()', 'void UpdateSequencePositionControls(')
require('!ToolbarCursorAutoHideEligible()' in toolbar_state and
        'SetToolbarAutoHideTarget(false);' in toolbar_state,
        'entering an interactive workspace does not restore its persistent toolbar')
require('D2D1::ColorF(0.15f, 0.45f, 0.88f' not in main and
        'RGB(151, 181, 206)' not in main,
        'legacy blue selection/hover accents remain')
compression_summary = block(main, 'void DrawCompressionSummary', 'void DrawModeGuidanceOverlay')
require('L" → "' in compression_summary and 'FormatFileSize(' in compression_summary and 'sizeChange' not in compression_summary,
        'compression summary is not the concise old-size to new-size presentation')
require('cardRect_ = RECT{pad, pad' in ocr and
        'WS_VSCROLL | ES_AUTOVSCROLL' in ocr and
        'contentOverflow_' in ocr,
        'OCR reading pane does not fill its bounded column or preserve scrolling')
for token in ('scale(18)', 'scale(28)', 'scale(12)'):
    require(token in ocr, f'OCR paint geometry is not DPI-scaled: {token}')
require('SetWindowTextW(GetDlgItem(hwnd, kIdThumbnailRepair), L"已修复")' not in settings,
        'thumbnail repair button still becomes a stale success state')

# Batch conversion / export: size cap control and validation.
require('std::uint64_t maxOutputBytes' in batch_h and 'kSizeLimitUnit' in batch_ui and
        'options.maxOutputBytes' in batch_inc,
        'batch conversion must expose the size unit selector and enforce the byte limit')
nc_paint = block(edit_centering, 'case WM_NCPAINT:', 'case WM_ERASEBKGND:')
require('DefSubclassProc(hwnd, message, wParam, lParam)' in nc_paint and
        'WS_BORDER' in nc_paint and 'WS_EX_CLIENTEDGE' in nc_paint and
        'GetWindowDC' in nc_paint and 'FillRect' in nc_paint and 'WM_CTLCOLOREDIT' in nc_paint,
        'centered borderless edits must repair non-client padding while native bordered edits keep the native painter')
quick_compression = block(main, 'void StartCompression()', 'void HandleCompressionReady(')
require('if (!savedFileValid && !png && !cancelled())' in quick_compression and
        'hr = EncodeImageToFile(' in quick_compression and
        quick_compression.count('savedFileValid = SUCCEEDED(hr) && VerifySavedImageFile(') == 1,
        'quick JPEG compression does not retry a WIC-verified candidate after fast-path validation failure')



# Risk hardening: role-local Compare loads, hidden-role preservation, stale-source overwrite protection, checked D2D stride.
require('std::array<std::atomic<std::uint64_t>,4> upgradeGeneration_{}, loadGeneration_{}' in compare_session and
        'std::array<std::optional<ImageLoadSource>,4> pendingSourceByRole_{}' in compare_session and
        'compareLoadGeneration_' not in main and 'comparePendingPath_' not in main,
        'compare initial loads are still globally cancelling unrelated roles')
compare_load = block(main, 'void StartCompareLoadForRole(', 'void StartCompareLoad(')
compare_worker = block(main, 'void StartCompareLoadWorker(', 'bool EnsureCompareLoadWorkerStarted(')
require('const std::size_t roleIndex = CompareRoleIndex(role);' in compare_load and
        'compareSession_.BeginLoadRequest(roleIndex, source, reason, sourceIdentity)' in compare_load and
        'compareSession_.PublishLoadRequest(roleIndex' in compare_load and
        'CancelCompareLoadIo(roleIndex);' in compare_load and
        'request.generation' in compare_worker,
        'compare load cancellation is not role-local')
auto_merge_result = block(main, 'void ApplyAutoCompareIpcResult(', 'void BeginAutoCompareFromOtherWindows()')
require('for (CompareRole role : {CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3})' in auto_merge_result and
        'StartCompareLoadForRole(FileImageLoadSource(committedPaths[i]), emptyRoles[i]' in auto_merge_result and
        'emptyRoles[emptyCount++] = role;' in auto_merge_result,
        'auto-merge IPC loader can target the Original role')
compare_layout = block(main, 'void SetCompareLayout(', 'void SwitchHiddenComparePaneRole(')
require('Hidden roles keep image, pending load, generation and pane-local transform.' in compare_layout and
        '++compareSession_.LoadGeneration()' not in compare_layout and
        'compareSession_.PendingPathByPane()' not in compare_layout,
        'shrinking compare layout mutates hidden-role content or pending work')
compare_ready = block(main, 'void HandleCompareImageReady(', 'void QueueComparePaneUpgrade(')
require('compareSession_.CanCommitLoad(roleIndex, result->generation, result->ticket)' in compare_ready and
        'compareSession_.ClearPendingLoad(roleIndex);' in compare_ready,
        'compare completion generation guard is not role-local')
require('FileIdentityRecord displayedSourceIdentity_' in main and
        'DisplayedSourceStillMatchesDisk' in main and
        '原文件在当前画面加载后已被其他程序修改或替换' in main,
        'destructive save lacks edit-session source identity protection')
save_current = block(main, 'bool SaveCurrentEdits(const fasticc::ViewerSaveRequest& request = {})', 'void ReapCompareUpgradeThreads()')
require('(overwriteRequested || recipeSave) && !sourceStillMatchesDisplay' in save_current,
        'recipe save-as-copy can re-decode a source that changed after the displayed pixels were loaded')
load_current = block(main, 'void LoadCurrent(', 'void Navigate(int direction)')
display_loaded = block(main, 'void DisplayLoadedImage(', 'void QueueCurrentDecode(')
edit_ready = block(main, 'bool IsCurrentImageReadyForEditing()', 'bool SequenceBufferingInteractionLocked()')
deferred_boundary = block(
    load_current,
    'const bool deferredPreviewOwnsPresentation =',
    '// Ordinary host-raster browsing must not synchronously reset the')
ordinary_load_current = load_current.replace(deferred_boundary, '')
require('currentImageMatchesSource_ = false;' in ordinary_load_current and
        'displayedSourceIdentity_ =' not in ordinary_load_current and
        'displayedSourceIdentityPath_.clear()' not in ordinary_load_current,
        'ordinary foreground navigation no longer preserves the old presented identity while it blocks editing stale pixels')
require('currentImageMatchesSource_ = false;' in deferred_boundary and
        'action=retain-last-complete-frame' in deferred_boundary and
        'ReleaseCurrentImagePresentation();' not in deferred_boundary and
        'displayedSourceIdentityPath_.clear();' not in deferred_boundary,
        'DeferredPreview2D no longer preserves the last complete frame as non-editable presentation-only state')
require('currentImageMatchesSource_ = true;' in display_loaded and
        'displayedSourceIdentity_ = candidateIdentity;' in display_loaded and
        'displayedSourceIdentityPath_ = displayedPath;' in display_loaded,
        'new displayed source identity is not established at the presentation commit')
require('currentImageMatchesSource_ && !displayedSourceIdentityPath_.empty()' in edit_ready and
        'SamePath(displayedSourceIdentityPath_, files_[currentIndex_])' in edit_ready,
        'edit readiness can accept old presented pixels under a new requested source')
compare_transfer = block(main, 'bool IsEligibleForCompareTransfer(bool ignoreLease = false) const', 'void ReleaseCompareTransferLease()')
require('!currentImage_ || !bitmap_ || !currentImageMatchesSource_' in compare_transfer and
        '!displayedSourceIdentity_.valid' in compare_transfer and
        '!SamePath(displayedSourceIdentityPath_, path)' in compare_transfer,
        'Compare transfer can accept stale retained pixels after logical navigation moved to a new source')
unlocked_pan = block(main, 'PanBounds ComputeUnlockedPanBounds() const',
                     'void ClampPanToBounds(')
wheel_pan = block(main, 'void ApplyWheelZoomPanAndAnchor(', 'void StartSmoothZoom(')
require('bounds.maxX += viewportWidth * kUnlockedOverscrollViewportFraction;' in unlocked_pan and
        'bounds.maxY += viewportHeight * kUnlockedOverscrollViewportFraction;' in unlocked_pan and
        'imageSize.cx * actualZoom_ > viewportWidth' not in unlocked_pan and
        'StepWheelZoomPanAndAnchor(' in wheel_pan,
        'ordinary wheel axis clamp has leaked into shared canvas-drag overscroll bounds')
recipe_queue = block(main, 'bool QueueRecipeSaveSnapshot(', 'bool QueueRecipeSave(')
recipe_save = block(main, 'bool SaveRenderedRecipeResult(', 'void HandleRecipeSaveReady(')
require('result->sourceToken.sourceIdentity = sourceFileIdentity;' in recipe_queue and
        'result.sourceToken.MatchesFile(source, currentSourceIdentity)' in recipe_save and
        'result.sourceToken.MatchesSubmission(' in recipe_save,
        'background recipe save is not anchored to the source revision token that produced the displayed pixels')
rotate = block(main, 'void RotateCurrent(bool clockwise)', 'void FlipCurrent(bool horizontal)')
quick_session = block(main, 'bool EnsureQuickRasterEditSession()', 'void CompactLatestUndoSourceForInteractiveEdit(')
edit_commit = block(main, 'bool QueueEditCommit(', 'bool QueueRecipeSave(')
require('EnsureQuickRasterEditSession()' in rotate and
        'SamePath(editWorkspaceRuntime_.SourcePath(), rotateSourcePath)' in rotate and
        '!displayedSourceIdentity_.valid' in quick_session and
        'SamePath(displayedSourceIdentityPath_, source)' in quick_session and
        'source.empty() ? FileIdentityRecord{} : displayedSourceIdentity_;' in quick_session and
        'CachedFolderIdentity(source)' not in quick_session and
        'const FileIdentityRecord identity = editWorkspaceRuntime_.SourceIdentity();' in edit_commit and
        'result->sourceFileIdentity = identity;' in edit_commit and
        'result->sourceToken = ticket.source;' in edit_commit and
        'result.sourceToken.MatchesFile(source, currentSourceIdentity)' in recipe_save,
        'quick rotation can reacquire an external file identity instead of freezing the displayed source')
require('settings_.rotateAutoSave' not in rotate and
        'CurrentSaveOverwriteBlockReason(rotateSourcePath)' in rotate,
        'toolbar rotation unexpectedly uses the retired rotate-auto-save setting or lost overwrite eligibility')
require('L"旋转后立即保存"' not in settings,
        'settings still exposes a rotate-auto-save switch even though toolbar rotation is always persistent when safe')
require('CurrentSaveOverwriteBlockReason(rotateSourcePath)' in rotate and
        'rotateCanOverwrite' in rotate and
        '旋转已保留为未保存修改' in rotate and
        'CurrentSaveCanOverwrite(editWorkspaceRuntime_.SourcePath())' in edit_commit and
        'result->overwriteRequested = safeOverwrite;' in edit_commit,
        'Quick Session rotation and later save do not share safe-overwrite policy')
require('image->width > std::numeric_limits<UINT>::max() / 4u' in
        block(main, 'HRESULT CreateBitmapForImage', 'void ResetCompareTransforms') and
        'currentImage_->width > std::numeric_limits<UINT>::max() / 4u' in
        block(main, 'HRESULT RecreateD2DBitmap()', 'void ReloadBitmapsAfterDeviceLoss'),
        'D2D bitmap upload stride lacks checked-width protection')
require(('std::max<int>(effectiveWidth' in main and 'static_cast<int>(measured.cx)' in main) or
        ('void UpdateToolbarMinimumWidth()' in main and 'toolbarMinimumWindowWidth_ = 0;' in main),
        'toolbar width sizing contract is inconsistent')

# Newly added controls must participate in lifecycle/font/state chains.
destructor = block(main, '~ViewerApp()', 'int Run(')
fonts = block(main, 'void ApplyToolbarFonts()', 'void RecreateToolbarFonts()')
for token in ('chromaParametersButton_', 'cropAspectFreeButton_'):
    require(token in destructor, f'new UI control missing destruction coverage: {token}')
    require(token in fonts, f'new UI control missing font/DPI coverage: {token}')
require('#include <cstring>' in ocr,
        'OCR clipboard implementation lacks explicit <cstring> include')

# Settings: user-facing thumbnail repair wording should not expose only provider jargon.

require('kIdAdvancedToggle' not in settings and 'advancedToggle' not in settings and
        'SetAdvancedControlsVisible' not in settings,
        'dead advanced-settings disclosure logic remains even though the UI has no advanced toggle')
require('L"重新接管全部缩略图"' in settings and
        'RetakeAllThumbnailFormats(hwnd)' in block(settings, 'if (id == kIdThumbnailRepair)', 'if (id == kIdThumbnailRefresh)'),
        'settings thumbnail retakeover action is not consolidated')



# Bottom-toolbar / image canvas contract.
# Default Fit is centered in the whole canvas with a small edge margin and may sit
# beneath the floating toolbar. UI overlays keep their toolbar-safe viewport.
require('RECT ImageCanvasRect() const' in main and
        'GetClientRect(hwnd_, &client);' in block(main, '    RECT ImageCanvasRect() const {', '    RECT ImageViewportRect() const {'),
        'full client image canvas is missing')
require('CurrentViewportGeometry().imageViewport' in block(main, '    RECT ImageViewportRect() const {', '    RECT ImagePresentationInvalidationRect() const {') and
        'CurrentToolbarHeight()' in block(main, '    fasticc::ViewportGeometry CurrentViewportGeometry() const {', '    RECT ImageViewportRect() const {'),
        'UI-safe viewport no longer reserves the bottom control band')
fit_viewport = block(main, '    RECT ImageFitViewportRect() const {',
                     '    RECT ImagePresentationInvalidationRect() const {')
require('CurrentViewportGeometry().fitViewport' in fit_viewport and
        'BuildViewportGeometry' in main and 'RoundedUi(18.0f' in (ROOT / 'src/viewport_geometry.cpp').read_text(encoding='utf-8'),
        'default Fit is not centered in the full canvas with an edge margin')
presentation = block(main, '    RECT ImagePresentationInvalidationRect() const {', '    RECT OverlaySafeViewportRect() const {')
require('IsCompareVisualMode()' in presentation and
        'if (bitmap_) return ImageCanvasRect();' in presentation and
        'return ImageViewportRect();' in presentation,
        'image redraw no longer expands beneath the floating toolbar')
overlay_safe = block(main, '    RECT OverlaySafeViewportRect() const {', '    POINT ViewportCenterPoint() const {')
require('RECT OverlaySafeViewportRect() const' in main and
        'CurrentViewportGeometry().overlaySafeViewport' in overlay_safe and
        'ToolbarPanelBaseRect()' in block(main, '    fasticc::ViewportGeometry CurrentViewportGeometry() const {', '    RECT ImageViewportRect() const {'),
        'overlay safe viewport no longer keeps overlays clear of the stable toolbar footprint')
require('toolbarAutoHideAnimating_' not in overlay_safe and 'toolbarAutoHideProgress_' not in overlay_safe,
        'help/toast/navigation overlays still move when the toolbar auto-hides')
hud_clear = block(main, '    D2D1_RECT_F KeepMetadataHudClearOfPersistentOverlays(', '    void UpdateToolbarMinimumWidth(')
require('fasticc::PlaceOverlay(' in hud_clear and 'ToolbarPanelBaseRect()' in hud_clear and 'toolbarAutoHideAnimating_' not in hud_clear and
        'toolbarAutoHideProgress_' not in hud_clear,
        'metadata HUD still changes position with toolbar reveal/hide state')
browser_layout = block(main, '    CompareEmptyPickerLayout BuildNormalThumbnailBrowserLayout(',
                       '    std::vector<std::size_t> NormalThumbnailBrowserCandidateIndices() const')
shared_grid = block(main, '    CompareEmptyPickerLayout BuildThumbnailGridLayout(',
                    '    bool ViewportThumbnailBrowserActive() const noexcept')
require('ImageCanvasRect()' in block(main, 'void QueueNormalThumbnailBrowserPrefetch()',
                                    'void DrawThumbnailBrowserModelFallback') and
        'side.left + style.horizontalPadding' in shared_grid and
        'side.right - style.horizontalPadding' in shared_grid and
        'BuildThumbnailGridLayout(' in browser_layout,
        'viewport thumbnail browser no longer stays bounded to the image canvas/shared grid')
require('GetClientRect(hwnd_, &viewport);' in
        block(main, '    void DrawCurrentImageInfo(', '    void Paint()'),
        'single-image file info is not anchored to the window client bottom-right')
require('ocrOverlay_.BeginWorkspace(' in main and
        'ocrOverlay_.UsesSplitWorkspace() ? OcrWorkspacePanelRect() : OverlaySafeViewportRect()' in main and
        'OcrWorkspaceImageRect()' in main,
        'OCR image-left/content-right workspace is missing')
for fn in ('void InvalidateImageViewport()', 'void InvalidateMouseDrivenViewport()',
           'void InvalidateImageViewportOnly()'):
    require('ImagePresentationInvalidationRect()' in block(main, '    ' + fn + ' {', '    void '),
            f'{fn} no longer repaints the full client while zoomed')
zoom_start = block(main, '    void StartSmoothZoom(', '    void FinishSmoothZoomImmediately()')
require('fitMode_ ? ImageFitViewportRect() : ImageCanvasRect()' in zoom_start,
        'zoomed mouse anchor is still clamped to the Fit-safe toolbar boundary')
context_menu = block(main, '    void ShowImageContextMenu(', '    void ToggleFullscreen()')
require('fitMode_ ? ImageFitViewportRect() : ImageCanvasRect()' in context_menu,
        'zoomed image context-menu hit test still rejects visible pixels below the Fit-safe boundary')

# Save prompt: an unsafe overwrite is not a preference choice. Do not show a
# dead Overwrite button plus a misleading "remember overwrite" checkbox.
save_prompt = block(main, '    SaveWriteChoice ChooseSaveWriteMode(', '    bool DisplayedSourceStillMatchesDisk(')
require('CurrentSaveOverwriteBlockReason(source)' in save_prompt,
        'save prompt does not explain the concrete overwrite-safety reason')
require('copyOnlyButtons' in save_prompt and
        'config.pButtons = overwriteAllowed ? overwriteButtons : copyOnlyButtons;' in save_prompt,
        'unsafe save prompt still exposes the unusable Overwrite action')
require('config.pszVerificationText = overwriteAllowed' in save_prompt and
        '? L"默认覆盖，下次不再出现提醒" : nullptr;' in save_prompt,
        'unsafe save prompt still exposes the misleading default-overwrite checkbox')
require('settings_.overwriteOriginal && CurrentSaveCanOverwrite(source)' in main,
        'save tooltip does not share the same overwrite-safety authority')

# U4: a task-dialog close/cancel/failure must never become the default Copy
# action.  Keep this on the production prompt seam and its SaveCurrentEdits
# caller so a positive-ID allowlist cannot regress into a copied predicate.
require('controlledSaveWritePrompt_' in save_prompt and
        'ControlledGuiValidationMode()' in save_prompt,
        'save prompt lacks the controlled production callback seam')
require('const SaveWriteChoice writeChoice = ChooseSaveWriteMode(notifyUser, source);' in save_current and
        re.search(r'if \(writeChoice == SaveWriteChoice::Cancel(?:\s*\|\|[^;]+)?\)\s*return false;',
                  save_current) is not None,
        'SaveCurrentEdits does not stop at the explicit save-choice cancellation result')
require(re.search(
            r'if\s*\(FAILED\(hr\)\s*\|\|\s*\(pressed\s*!=\s*kSavePromptCopy\s*&&\s*'
            r'\(pressed\s*!=\s*kSavePromptOverwrite\s*\|\|\s*!overwriteAllowed\)\)\)\s*'
            r'return SaveWriteChoice::Cancel;', save_prompt, re.S) is not None,
        'save prompt does not fail closed for IDCANCEL, Esc/close, unknown IDs, or unsafe overwrite')
require('if (pressed == kSavePromptOverwrite && overwriteAllowed && rememberOverwrite)' in save_prompt and
        'if (pressed == kSavePromptOverwrite && overwriteAllowed) return SaveWriteChoice::Overwrite;' in save_prompt,
        'save prompt does not bind the preference update and overwrite result to the positive overwrite ID')

# U5: compression Save and Create Copy have distinct source-disposition policies.
# Save follows the explicit format-conversion preference and existing transaction;
# Create Copy is a no-overwrite publication that always retains the source.
compression_compare_summary = block(main, '    void DrawCompressionSummary()',
                                    '    struct CompareEmptyPickerLayout')
compression_controls = block(main, '    void EnsureCompressionControls()',
                             '    void EnsureCustomCropControls()')
require('kButtonCompressionSave' in compression_controls and
        'CreateOwnerButton(L"创建副本", kButtonCompressionCopy' in compression_controls and
        'CreateOwnerButton(L"取消", kButtonCompressionCancel' in compression_controls,
        'compression compare must expose separate Save, Create Copy and Cancel controls')
compression_commands = block(main, '            case kButtonCompressionSave:',
                              '            case kButtonAutoOptimize:')
require('ConfirmCompression()' in compression_commands and 'CreateCompressionCopy()' in compression_commands,
        'compression Save and Create Copy controls must reach their respective production actions')
commit_compression = block(main, '    void CommitCompressionResult(bool createCopy)',
                            '    std::shared_ptr<DecodedImage> BuildInvertedImage(')
compression_recycle = block(commit_compression,
                            'if (SamePath(source, finalPath))',
                            'if (!committed)')
require('CurrentCompressionSavePresentation().button' in toolbar_layout and
        'CurrentCompressionSavePresentation().detail' in compression_compare_summary and
        'compression_.finalPath' in compression_compare_summary,
        'compression toolbar and summary must present the same action and destination')
require('if (createCopy || !replaceSourceAfterFormatChange)' in commit_compression and
        'CompressionCopyFinalPath(source, compression_.finalPath)' in commit_compression,
        'Create Copy must publish a new extension-correct path without entering source-removal policy')
require('SameFileIdentity(compression_.sourceIdentity, QueryFileIdentity(source))' in commit_compression and
        'FileCommitTransaction::DeleteOwnedFile(temporary, stagedIdentity)' in commit_compression and
        'CreateUndoBackup(' in commit_compression and
        'compression_.stagedIdentity' in commit_compression and
        'SameFileIdentity(backupIdentity, QueryFileIdentity(source))' in compression_recycle and
        'FileCommitActivity' in compression_recycle and
        ('MovePathToRecycleBin(source, backupIdentity)' in compression_recycle or
         'FileCommitTransaction::RecycleNativeSource' in compression_recycle) and
        'sourceRemovedByCommit' in compression_recycle and
        'error =' in compression_recycle,
        'compression commit does not retain source identity, stage and backup guards before replacement/recycle')
require('if (!error.empty()) ShowCenteredMessageBox(hwnd_, error.c_str(), L"Qiewer", MB_OK | MB_ICONWARNING);' in commit_compression and
        'ShowToast(compressionSummary,' in commit_compression and
        'createCopy ? fasticc::UiToastKind::ActionSuccess : fasticc::UiToastKind::Undoable' in commit_compression,
        'compression completion does not separate real warnings from the single success feedback')

# File info must stay below the toolbar panel in the D2D paint order.
# Toolbar buttons are native child HWNDs, so painting file info after the panel makes
# the info visually sit between the panel and the buttons in narrow windows.
paint_block = block(main, '    void Paint() {', '    D2D1_RECT_F DrawToastOverlay(')
file_info_draw = paint_block.find('DrawCurrentImageInfo(D2D1::RectF());')
toolbar_background_draw = paint_block.find('DrawToolbarBackground();')
require(file_info_draw >= 0 and toolbar_background_draw >= 0 and
        file_info_draw < toolbar_background_draw,
        'file info must be painted before the toolbar background so it stays below the toolbar')

# PR66 manual-help interaction regression. The real Win32 pointer and native
# BN_CLICKED paths must both close/consume help before dispatching edit/PDF commands.
button_down = block(main, '            case WM_LBUTTONDOWN: {', '            case WM_MOUSEMOVE: {')
# The popup must own a double-click as well as its first single-click.  Keep
# this check semantic: either the shared guidance router or its popup hit-test
# may provide the guard, but it must run before any underlying image/editor
# action and retain the matching mouse-up.
button_double_click = block(main, '            case WM_LBUTTONDBLCLK: {', '            case WM_GESTURE: {')
double_click_guard = re.search(
    r'(?:HandleModeGuidanceClick|ModeGuidancePopupContainsPoint)\s*\(',
    button_double_click)
double_click_guard_offset = double_click_guard.start() if double_click_guard else -1
double_click_actions = [
    offset for offset in (
        button_double_click.find('ToggleFitAndActual('),
        button_double_click.find('ToggleCompareFitAndActual('),
        button_double_click.find('ConfirmCrop('),
        button_double_click.find('ConfirmEditorCrop('),
        button_double_click.find('HandleSplitDoubleClick('),
    ) if offset >= 0
]
require(double_click_guard is not None and
        all(double_click_guard_offset < offset for offset in double_click_actions) and
        'SetCapture(hwnd_)' in button_double_click and
        'modeGuidanceConsumedMainMouseDown_' in button_double_click,
        'manual-help popup double-click can reach the underlying fit/editor action')
# Match the actual guarded block, not a retired one-line spelling of the same check.
# Preserve the input ownership contract: claim mouse-down, capture its matching
# release, then return before any history/editor/PDF pointer handler runs.
guidance_click = re.search(
    r'if\s*\(\s*HandleModeGuidanceClick\(x,\s*y\)\s*\)\s*\{'
    r'(?P<body>.*?)\n\s*\}',
    button_down, re.S)
guidance_body = guidance_click.group('body') if guidance_click else ''
guidance_offset = guidance_click.start() if guidance_click else -1
claim_offset = guidance_body.find('modeGuidanceConsumedMainMouseDown_ = true;')
capture_offset = guidance_body.find('SetCapture(hwnd_);')
return_offset = guidance_body.find('return 0;')
require(guidance_click is not None and
        0 <= claim_offset < capture_offset < return_offset and
        0 <= guidance_offset < button_down.find('HandleEditHistoryClick(x, y)') and
        0 <= guidance_offset < button_down.find('EditorChromeContainsPoint(x, y)') and
        0 <= guidance_offset < button_down.find('pdfRuntime_.PageSelectionActive()'),
        'FullEditor/PDF native pointer owners can swallow the manual help button')
button_up_start = main.rfind('            case WM_LBUTTONUP: {')
button_up_end = main.find('            case WM_CAPTURECHANGED: {', button_up_start)
button_up = main[button_up_start:button_up_end] if button_up_start >= 0 and button_up_end >= 0 else ''
left_release_guard = button_up.find('modeGuidanceConsumedMainMouseDown_')
left_release_dispatch = button_up.find('DispatchPointerInteractionUp(')
require(left_release_guard >= 0 and
        'ReleaseCapture()' in button_up and
        (left_release_dispatch < 0 or left_release_guard < left_release_dispatch),
        'manual-help popup mouse-down does not consume its matching main-window release')
right_down = block(main, '            case WM_RBUTTONDOWN:', '            case WM_RBUTTONUP:')
right_up = block(main, '            case WM_RBUTTONUP:', '            case WM_LBUTTONDBLCLK: {')
right_guidance_guard = re.search(
    r'(?:HandleModeGuidanceClick|ModeGuidancePopupContainsPoint)\s*\(',
    right_down)
right_guidance_offset = right_guidance_guard.start() if right_guidance_guard else -1
right_actions = [
    offset for offset in (
        right_down.find('BeginRedactRightLoopGesture('),
        right_down.find('HandleTemporaryGroupRightButtonDown('),
        right_down.find('ShowImageContextMenu('),
    ) if offset >= 0
]
require(right_guidance_guard is not None and
        all(right_guidance_offset < offset for offset in right_actions) and
        'modeGuidanceConsumedRightMouseDown_' in right_down and
        'suppressNextContextMenu_' in right_down and
        'SetCapture(hwnd_)' in right_down,
        'manual-help popup right-click can start an underlying gesture')
right_release_guard = right_up.find('modeGuidanceConsumedRightMouseDown_')
right_release_dispatch = right_up.find('DispatchPointerInteractionRightUp(')
require(right_release_guard >= 0 and
        'ReleaseCapture()' in right_up and
        (right_release_dispatch < 0 or right_release_guard < right_release_dispatch),
        'manual-help popup right-click does not consume its matching release')
context_menu = block(main, '            case WM_CONTEXTMENU:', '            case WM_MENUSELECT:')
context_guidance_guard = re.search(
    r'(?:HandleModeGuidanceClick|ModeGuidancePopupContainsPoint)\s*\(',
    context_menu)
context_guidance_offset = context_guidance_guard.start() if context_guidance_guard else -1
context_actions = [
    offset for offset in (
        context_menu.find('ShowNormalThumbnailBrowserContextMenu('),
        context_menu.find('ShowSplitBoundaryContextMenu('),
        context_menu.find('ShowCompareThumbnailBrowserContextMenu('),
        context_menu.find('ShowComparePaneContextMenu('),
        context_menu.find('ShowImageContextMenu('),
    ) if offset >= 0
]
require(context_guidance_guard is not None and
        all(context_guidance_offset < offset for offset in context_actions) and
        'GetFocus() == modeHelpButton_' in context_menu,
        'manual-help popup/context-menu path can open an underlying context menu')
wm_command = block(main, '            case WM_COMMAND:', '            case WM_DROPFILES:')
button_subclass = block(main, '    static LRESULT CALLBACK ToolbarButtonWndProc(', '    void SubclassToolbarButton(')
require('kButtonModeGuidanceHelp' in wm_command and
        'reinterpret_cast<HWND>(lParam) == modeHelpButton_' in wm_command and
        'GetPropW(reinterpret_cast<HWND>(lParam), L"QiewerOwner")' in wm_command and
        'message == WM_LBUTTONDOWN' in button_subclass and
        'hwnd != app->modeHelpButton_' in button_subclass and
        'app->CloseModeGuidancePopup();' in button_subclass and
        button_subclass.find('app->CloseModeGuidancePopup();') <
        button_subclass.find('const EditorParameterKind editorParameter'),
        'native toolbar mouse press must dismiss and consume before dangerous native commands')
enter_route_start = button_subclass.find('hwnd == app->modeHelpButton_')
enter_route_end = button_subclass.find('message == WM_LBUTTONDOWN', enter_route_start)
enter_route = (button_subclass[enter_route_start:enter_route_end]
               if enter_route_start >= 0 and enter_route_end >= 0 else '')
require('message == WM_KEYDOWN' in enter_route and
        'wParam == VK_RETURN' in enter_route and
        'SendMessageW' in enter_route and
        'BM_CLICK' in enter_route,
        'focused native help Enter does not use the button owner BN_CLICKED path')
require('Owned child keyboard activation is allowed to continue.' in wm_command and
        'GetPropW(reinterpret_cast<HWND>(lParam), L"QiewerOwner") == nullptr' in wm_command and
        wm_command.find('HandleCommand(') > wm_command.find('CloseModeGuidancePopup();'),
        'native keyboard BN_CLICKED is incorrectly classified as a mouse click')
require('message == WM_KEYDOWN && wParam == VK_TAB' in button_subclass and
        'GetNextDlgTabItem(' in button_subclass and
        'CreateOwnerButton(L"帮助", kButtonModeGuidanceHelp' in main and
        'if (!normalGlyphState && id == kButtonModeGuidanceHelp && enabled &&' in main and
        '(item->itemState & ODS_FOCUS) != 0' in main and
        'roundRectSurfaceCache_.Paint(' in main and
        'SetFocus(modeHelpButton_)' in main,
        'mode help needs an accessible tab-stop and Enter/Space button owner')
require('void HideModeGuidanceHelpControl()' in main and
        'if (modeHelpButton_ && GetFocus() == modeHelpButton_) SetFocus(hwnd_);' in main and
        '(FullEditorVisible() || control == modeHelpButton_) && GetFocus() == control' in main,
        'hidden mode help button must retire child keyboard focus')
help_ticker = block(main, '    bool UiFeedbackNeedsTicks() const', '    void EnsureUiFeedbackTickerRunning()')
require('settings_.uiAnimations && modeGuidancePopupAnimating_' in help_ticker and
        'guidanceElapsed < kModeGuidanceLifetimeMs' not in help_ticker,
        'manual-help open/close animation is still gated by obsolete 60s expiry')
help_spec = block(main, '    ModeGuidanceSpec BuildModeGuidanceSpec() const', '    void DrawModeGuidanceOverlay()')
help_text = block(main, '    std::wstring BuildModeGuidanceText() const', '    void DrawModeGuidanceOverlay()')
help_draw = block(main, '    void DrawModeGuidanceOverlay()', '    bool EnsureProcessingLogoGeometry()')
require('HideModeGuidanceHelpControl();' not in help_draw and
        'SetControlVisibleIfChanged(modeHelpButton_' not in help_draw and
        'toolbarRow && ModeGuidancePopupAvailable()' in main,
        'the help painter must not override toolbar help visibility')
guidance_text = help_spec or help_text or help_draw
viewport_bindings = block(main, '    void AppendModeGuidanceViewportBindings(',
                         '    ModeGuidanceSpec BuildModeGuidanceSpec() const')
require('ModeGuidanceBoundAction(fasticc::ShortcutAction::Open' in guidance_text or
        'fasticc::ShortcutAction::Open' in guidance_text,
        'manual-help text missing Open binding projection')
require('fasticc::ShortcutAction::Save' in guidance_text and
        'settings_.wheelBehavior' in guidance_text and
        'ShortcutActionAllowed(action, context)' in main and
        'fasticc::ShortcutAction::QuickCrop' in guidance_text,
        'manual-help text must project configured bindings and action context')

require('ShortcutMatches(settings_.shortcutModeHelp, key)' in main and
        'DispatchModeHelpCommand(routeOwner)' in main,
        'manual guidance has no configurable ModeHelp/unbound-F1 keyboard alternative')
settings_layout = block(settings, 'void LayoutSettingsControls(', 'void UpdateHelpNavigationFromScroll(')
settings_measure = block(settings, 'void MeasureSettingsLayout(', 'int ActiveSettingsContentHeightLogical(')
settings_scroll = block(settings, 'void UpdateSettingsScrollInfo(SettingsWindowState& state, bool relayout = true)',
                        'void ScrollSettingsHorizontalTo(')
dynamic_text_layout = block(settings, 'void RefreshSettingsDynamicTextLayout(',
                            'void RefreshEditorDisplayControls(')
require('state.layoutDirty = true;' in dynamic_text_layout and
        'if (!state.tabVisibilityInitialized) return;' in dynamic_text_layout and
        'UpdateSettingsScrollInfo(state, true);' in dynamic_text_layout,
        'dynamic wrapped text must invalidate cached geometry and refresh an initialized dialog')
for start, end in (
        ('void RefreshEditorDisplayControls(', 'bool ExistingExecutable('),
        ('void ApplyThumbnailProviderStatus(', 'bool ConsumePendingThumbnailCheck('),
        ('void StartThumbnailProviderCheck(', 'void PopulateSettingsControls(')):
    require('RefreshSettingsDynamicTextLayout(state);' in block(settings, start, end),
            f'{start} leaves async text changes in stale measured layout')
require('state.narrowLayout = logicalWidth < 900' in settings_measure and
        'state.measuredCards = state.sectionCards' in settings_measure and
        'state.measuredControls = state.controls' in settings_measure and
        'item.x = left + 12' in settings_measure and
        'nextCardY += card.height + 12' in settings_measure and
        'for (const ControlPlacement& placement : state.measuredControls)' in settings_layout and
        'state.measuredCards' in settings and
        'SB_HORZ' in settings_scroll,
        'settings must actually reflow all existing HWNDs into one column at narrow DPI viewports')
require('case WM_HSCROLL:' in settings and 'ScrollSettingsHorizontalTo(*state, next);' in settings,
        'settings horizontal fallback does not dispatch scrollbar input')

require('(modeGuidancePopupOpen_ || modeGuidancePopupAnimating_)' in main,
        'closing guidance popup permits click or wheel-through during fade')
require('const bool fading = modeGuidancePopupAnimating_;' in main and
        'return fading || IsDangerousActionClick(x, y);' in main,
        'closing guidance fade must consume outside pointer presses')
require('id == kButtonModeGuidanceHelp' in main and
        'case kButtonModeGuidanceHelp: icon = Icon::CircleQuestionMark;' in main and
        '!DrawToolbarGlyph(item->hDC, id, rect, text, pressed)' in main and
        'qiewer::lucide::Draw(dc, glyph, icon, iconColor);' in main,
        'native accessible help control must visibly render the explicit question mark')
require('CurrentEditorShellLayout().safeCanvas.right' in help_draw,
        'FullEditor guidance is measured without the safe canvas')
# Task 17: use measured wrapping for actual shortcuts, including remapped
# combinations, with the same geometry during painting and scrolling.
require(all(token in help_draw for token in (
        'measured.stacked = naturalKey + naturalLabel',
        'measured.keyWidth = std::min(ms.colWidth',
        'ms.rowHeights[row] = std::max(ms.rowHeights[row], measured.height)',
        'for (const float rowHeight : ms.rowHeights) y += rowHeight + rowGap;',
        'const float rowHeight = sec.rowHeights[r];',
        'measured.label = item.label;', 'measured.key = item.key;',
        'specHash = hashStr(specHash, item.label);',
        'specHash = hashStr(specHash, item.key);',
        'modeGuidanceLayoutCache_.contentHash == specHash',
        'modeGuidanceLayoutCache_.dpi == layoutDpi',
        'DWRITE_WORD_WRAPPING_CHARACTER',
        'modeGuidanceScrollOffset_ / modeGuidanceScrollMaximum_',
        'KeepMetadataHudClearOfPersistentOverlays(finalPopupRect, bounds, true)')),
        'help needs measured keycap reflow, consistent scroll geometry and bounded placement')
help_tip_sync = block(main, 'void SyncModeGuidanceTooltipActivation()', 'void ActivateModeGuidance()')
require(all(token in help_tip_sync for token in (
        'modeGuidancePopupOpen_ || modeGuidancePopupAnimating_',
        'ClearThumbnailFilenameTooltip();', 'HideOperationReasonTooltip();',
        'TTM_POP', 'TTM_ACTIVATE, !suppress')),
        'help must retire both delayed tooltip producers and any displayed tip until fade ends')
settings_font_refresh = block(settings, 'void RecreateSettingsFont(', 'bool IsHelpSectionHeading(')
require('ApplySettingsTooltipStyle(*state);' in settings and
        settings_font_refresh.find('ApplySettingsTooltipStyle(state);') >= 0 and
        settings_font_refresh.find('ApplySettingsTooltipStyle(state);') < settings_font_refresh.find('DeleteObject(oldFont)') and
        'UiTooltipStyle::hoverDelayMs' in settings and 'UiTooltipStyle::hoverDelayMs' in main,
        'settings tooltip must receive replacement DPI font before the old font is deleted')
# Split/Chroma must project the configured Fit/Actual bindings at render time;
# the old fixed 0/1 labels become wrong as soon as the user remaps shortcuts.
split_help = block(guidance_text, 'else if (IsSplitMode()) {', 'else if (IsChromaMode()) {')
chroma_help = block(guidance_text, 'else if (IsChromaMode()) {',
                    'else if (workspaceMode_ == WorkspaceMode::CompressionCompare)')
for label, region in (('Split', split_help), ('Chroma', chroma_help)):
    require(region and
            'AppendModeGuidanceViewportBindings' in region and
            'ShortcutAction::Fit' in viewport_bindings and
            'ShortcutAction::Actual' in viewport_bindings and
            ('ModeGuidanceBoundAction' in viewport_bindings or
             'ModeGuidanceShortcutLabel' in viewport_bindings or
             'ResolveConfiguredShortcut' in viewport_bindings),
            f'{label} guidance does not project the configured Fit/Actual bindings')
    require('0 适应' not in region and '1 实际' not in region,
            f'{label} guidance still hard-codes the default 0/1 Fit/Actual labels')
require('SetFocus(state.tabs[static_cast<std::size_t>(nextTab)])' in settings,
        'switching settings sections may retain focus in a hidden page')
toolbar_layout = block(main, '    void LayoutToolbarButtons()', '    static void SetControlEnabledIfChanged(')
dedicated_crop = block(toolbar_layout,
    '        if (toolbarMode == fasticc::ToolbarLayoutMode::Crop) {',
    '        if (compareWorkspace) {')
require('add(kButtonOpen);' in main and
        'show(openButton_, true);' in dedicated_crop and
        'place(openButton_, x, rowY, buttonSize, buttonSize)' in dedicated_crop and
        dedicated_crop.find('show(openButton_, true);') < dedicated_crop.find('finishLayout();') and
        'return;' in dedicated_crop,
        'dedicated Crop returns before shared Normal layout; Open must be reachable there')
require('SetCapture(hwnd); // route the matching mouse-up' in button_subclass and
        'message == WM_LBUTTONUP && app->modeHelpConsumedMouseButton_ == hwnd' in button_subclass and
        'ReleaseCapture();' in button_subclass,
        'native mouse-down consumption does not own or consume its matching release')
toolbar_cursor_update = block(main, '    void UpdateToolbarAutoHideFromCursor()',
                              '    struct ToolbarAnimationControl')
popup_hold = re.search(
    r'if \(modeGuidancePopupOpen_ \|\| OnboardingTipRequiresExpandedToolbar\(\)\)\s*\{([^{}]*)\}',
    toolbar_cursor_update)
focus_or_capture = block(main, '    bool ToolbarInteractionOwnsFocusOrCapture() const',
                         '    bool ToolbarRevealZoneContainsPoint(')
idle_handler = block(main, '    void HandleToolbarAutoHideIdleTimer()',
                     '    void ArmToolbarRevealAfterEditorExit()')
workspace_hold = re.search(
    r'if \(!ToolbarCursorAutoHideEligible\(\)\)\s*\{\s*CancelToolbarAutoHideIdleTimer\(\);\s*'
    r'[^{}]*SetToolbarAutoHideTarget\(false\);\s*return;',
    toolbar_cursor_update)
require(popup_hold and
        re.search(r'CancelToolbarAutoHideIdleTimer\(\);\s*SetToolbarAutoHideTarget\(false\);\s*return;', popup_hold.group(1)) and
        'if (modeGuidancePopupOpen_ || onboardingTipActive_) return true;' in focus_or_capture and
        'if (ToolbarInteractionOwnsFocusOrCapture()) return;' in idle_handler,
        'mode help popup must hold the normal auto-hide chrome visible and prevent idle hiding')
require(workspace_hold and toolbar_cursor_update.find('if (!ToolbarCursorAutoHideEligible())') <
        toolbar_cursor_update.find('GetCursorPos(&point)'),
        'cursor auto-hide must preserve the toolbar in interactive workspaces before processing pointer position')

helper_result = subprocess.run(
    [sys.executable, str(ROOT / 'tools/test_navigation_ribbon_cleanup.py'), '--self-test'],
    cwd=ROOT, capture_output=True, text=True, encoding='utf-8', errors='replace', timeout=20)
require(helper_result.returncode == 0,
        'navigation ribbon pixel helpers failed: ' + helper_result.stdout + helper_result.stderr)

ui_theme = (ROOT / 'src/ui_theme.h').read_text(encoding='utf-8')
editor_theme = (ROOT / 'src/editor_shell_theme.h').read_text(encoding='utf-8')
thumbnail_badge = (ROOT / 'src/thumbnail_badge.h').read_text(encoding='utf-8')
split_ui = (ROOT / 'src/split_ui.inc').read_text(encoding='utf-8')
show_toast_block = block(main, '    void ShowToast(', '    void ClearEditorSaveFeedback()')

# UI-001: shared color and typography roles are a single source of truth.
require(all(token in ui_theme for token in (
            'kNeutralText{0x33, 0x33, 0x38}',
            'kNeutralIcon{0x52, 0x52, 0x5B}',
            'kNeutralSecondary{0x66, 0x66, 0x6E}',
            'kNeutralDisabled{0xA1, 0xA1, 0xAA}',
            'kBrandAccent{0xB5, 0x73, 0x35}',
            'kPrimarySubmit{0x96, 0x5B, 0x28}',
            'kBrandLightFill{0xFB, 0xF4, 0xEC}',
            'kBrandLightBorder{0xE7, 0xCE, 0xB2}',
            'kBrandLightText{0x8F, 0x54, 0x20}',
            'static constexpr int title = 16;',
            'static constexpr int section = 15;',
            'static constexpr int body = 14;',
            'static constexpr int compact = 13;',
            'static constexpr int auxiliary = 12;',
            'static constexpr int numeric = body;')),
        'UI-001 shared palette/typography roles drifted from the v2.1 specification')
require('ResolveIconColor' in editor_theme and
        'roleColor == kTextPrimary || roleColor == kTextSecondary || roleColor == kTextMuted' in editor_theme and
        '? kNeutralIcon : roleColor;' in editor_theme and
        'ResolveIconColor(color)' in editor_theme,
        'neutral icon ink must use #52525B while preserving selected/disabled semantic colors')
toolbar_glyph = block(main, '    bool DrawToolbarGlyph(', '    void ReleaseOwnerButtonPresentationCaches()')
parameter_chevron = block(main, '        if (parameterChevron) {', '        } else if (id >= kEditorToolAutoOptimize')
require('ResolveIconColor(color)' in toolbar_glyph and 'ResolveIconColor(text)' in parameter_chevron,
        'Viewer Lucide glyphs must project neutral text roles to the default-icon token')
require('enabled ? qiewer::editorshell::kNeutralIcon : kDisabledTextColor' in batch_ui and
        'hovered ? kAccentPressedColor : qiewer::editorshell::kNeutralIcon' in batch_ui,
        'batch-conversion neutral glyphs must use the default-icon token, not secondary text ink')
require('FW_SEMIBOLD' in thumbnail_badge and 'fasticc::UiTypography::family' not in thumbnail_badge,
        'Explorer baked badge pixels must not inherit an application UI font change without a Provider revision')
switch_subclass = block(settings, 'LRESULT CALLBACK SettingsOwnerDrawSubclassProc(', 'void PaintSettingsCards(')
switch_paint = block(settings, 'if (IsSettingsSwitch(*state, draw->hwndItem)) {', 'if (draw->CtlType == ODT_BUTTON)')
require('case WM_ERASEBKGND:' in switch_subclass and 'IsSettingsSwitch(*state, hwnd)' in switch_subclass and
        'case WM_SETFOCUS:' in switch_subclass and 'case WM_KILLFOCUS:' in switch_subclass and 'case WM_ENABLE:' in switch_subclass,
        'settings switches must suppress stale native erase and repaint on focus transitions')
require('SaveDC(draw->hDC)' in switch_paint and 'IntersectClipRect(draw->hDC' in switch_paint and
        'RoundRect(draw->hDC, focus.left, focus.top' in switch_paint and
        'ODS_NOFOCUSRECT' in switch_paint and 'Rectangle(draw->hDC, focus.left' not in switch_paint,
        'settings switch must clip its full-row paint and draw a rounded amber focus ring around the track')
# Stage 21: settings switches retain a uniform card backing, their own
# state colors, DPI-safe circular knob and independently rounded focus.
require('const COLORREF itemBackground = SettingsColor(UiPalette::kSurfaceCard);' in switch_paint and
        'hovered ? UiPalette::kPrimarySubmitHover' in switch_paint and
        'switchHeight - 2 * inset' in switch_paint and
        'knobTop = track.top + (switchHeight - knob) / 2' in switch_paint and
        'focus.bottom - focus.top' in switch_paint,
        'settings switch painting must keep a card backing and a centered, DPI-bounded knob')
require('case WM_SHOWWINDOW:' in switch_subclass and 'IsWindowEnabled(hwnd)' in switch_subclass,
        'settings hidden or disabled buttons must retire hover')
settings_tab_switch = block(settings, 'void SetSettingsTab(', 'void UpdateSettingsScrollInfo(')
require('TTM_ACTIVATE, FALSE' in settings_tab_switch and 'TTM_POP' in settings_tab_switch and
        'TTM_ACTIVATE, TRUE' in settings_tab_switch,
        'settings tab changes must retire old tooltip before the new page is shown')
require(settings.count('WS_TABSTOP | ES_NUMBER | ES_RIGHT') == 3 and
        'WS_TABSTOP | ES_RIGHT | ES_AUTOHSCROLL' in settings and
        'UiTypography::numeric' in settings and 'SettingsControlFont(state, control)' in settings,
        'settings numeric fields must use right-aligned 14-DIP text')
actual_glyph = block(editor_theme, 'if (glyph == ToolGlyph::Actual)', '    using qiewer::lucide::Icon;')
require('UiTypography::numeric' in actual_glyph and 'FW_NORMAL' in actual_glyph and
        'GetDeviceCaps(target, LOGPIXELSY)' in actual_glyph,
        '1:1 numeric glyph must use the 14-DIP regular numeric role and follow target DPI')
require('enum class UiToastKind' in ui_theme and
        'actionSuccessDurationMs = 1200u;' in ui_theme and
        'statusDurationMs = 1000u;' in ui_theme and
        'undoableDurationMs = 2000u;' in ui_theme and
        'warningDurationMs = 3000u;' in ui_theme and
        'fadeInDurationMs = 80u;' in ui_theme and
        'fadeOutDurationMs = 80u;' in ui_theme,
        'UiToastStyle no longer centralizes the unified toast display and fade durations')
toast_timer_block = block(main, 'if (wParam == kToastTimerId) {', 'ClearColorSamplerCopyFeedback();')
require('fasticc::UiToastKind kind = fasticc::UiToastKind::Status' in show_toast_block and
        'fasticc::ToastDurationMs(kind)' in show_toast_block and
        'ShowToast(text, fasticc::UiToastKind::ActionSuccess);' in show_toast_block and
        'KillTimer(hwnd_, kToastTimerId);' in show_toast_block and
        'const UINT timerDelayMs = (settings_.uiAnimations && toastDurationMs_ > fadeOutThresholdMs)' in show_toast_block and
        'SetTimer(hwnd_, kToastTimerId, timerDelayMs, nullptr)' in show_toast_block and
        'elapsed < toastDurationMs_' in toast_timer_block and
        'SetTimer(hwnd_, kToastTimerId, remaining, nullptr)' in toast_timer_block,
        'ShowToast/ShowActionToast do not share centralized UiToastKind replacement and timer control')
require('kActionToastDurationMs' not in main,
        'duplicate action toast duration constant returned to main.cpp')
require(re.search(r'Show(?:Action)?Toast\s*\([^;\n]*,\s*\d+', read_viewer_app_main_body(ROOT, extra=('src/split_ui.inc',))) is None,
        'scattered hardcoded numeric toast durations returned to Viewer callsites')

start_auto_export = block(main, '    bool StartAutoImageExport(', '    void EditCurrentImage(bool)')
run_auto_export_dialog = block(main, '    static bool RunAutoImageExportDialog(', '    static int RunBatchConversionCommandLine(')
run_batch_cli = block(main, '    static int RunBatchConversionCommandLine(', '    static int RunPngCompressionWorker(')
require('RunAutoImageExportDialog(' in start_auto_export and
        'fasticc::ImageOutputIntent::AutoExportImage' in run_auto_export_dialog and
        'MakeBatchConversionCallbacks()' in run_auto_export_dialog and
        'RunAutoImageExportDialog(' in run_batch_cli,
        'in-app StartAutoImageExport and CLI --export-image must share RunAutoImageExportDialog / AutoExportImage')
for menu_fn, next_fn in (
        ('    void ShowImageContextMenu(', '    void ToggleFullscreen()'),
        ('    void ShowComparePaneContextMenu(', '    void DeleteCompareContextPane()'),
        ('    bool ShowThumbnailBrowserContextMenu(', '    bool ShowNormalThumbnailBrowserContextMenu(')):
    menu_block = block(main, menu_fn, next_fn)
    require('IsAutoExportImageExtension(' in menu_block and '导出图片' in menu_block,
            f'{menu_fn.strip()} must query shared IsAutoExportImageExtension for 导出图片')
require('ShowThumbnailBrowserContextMenu(-1,' in block(main, '    bool ShowNormalThumbnailBrowserContextMenu(', '    void UpdateNormalThumbnailBrowserHover(') and
        'ShowThumbnailBrowserContextMenu(pane,' in block(main, '    bool ShowCompareThumbnailBrowserContextMenu(', '    void UpdateCompareThumbnailBrowserHover('),
        'Normal and Compare thumbnail context menus must delegate to ShowThumbnailBrowserContextMenu')

compare_pane_menu = block(main, '    void ShowComparePaneContextMenu(', '    void DeleteCompareContextPane()')
compare_handle_cmd = block(main, '    bool HandleCompareCommand(', '    bool HandleSequenceCommand(')
require('const std::wstring capturedPanePath = compareSession_.PanePath()[index];' in compare_pane_menu and
        compare_pane_menu.find('capturedPanePath') < compare_pane_menu.find('ShowRoundedContextPopup(') and
        'target.path = capturedPanePath;' in compare_pane_menu and
        'StartAutoImageExport({captured.path}' in compare_handle_cmd and
        'CurrentSourcePath()' not in compare_pane_menu and
        'ActivePane()' not in compare_pane_menu[compare_pane_menu.find('ShowRoundedContextPopup('):],
        'ShowComparePaneContextMenu must freeze capturedPanePath before ShowRoundedContextPopup and never read CurrentSourcePath/ActivePane')

shared_thumb_menu = block(main, '    bool ShowThumbnailBrowserContextMenu(', '    bool ShowNormalThumbnailBrowserContextMenu(')
require('target.path = *path;' in shared_thumb_menu and
        'target.path = normalThumbnailSelection_' not in shared_thumb_menu,
        'ShowThumbnailBrowserContextMenu must export only the clicked thumbnail path, not the multi-selection')

close_popup = (ROOT / 'src/viewer_app_chrome.inc').read_text(encoding='utf-8')
close_popup_fn = block(close_popup, '    void CloseContextPopup(', '    void RecreateTimelineTextFormat(')
require('if (!preservePendingContextExport)' in close_popup_fn and
        'pendingContextExport_ = {};' in close_popup_fn,
        'CloseContextPopup must clear pendingContextExport_ unless explicitly preserved for the export command')
wm_close_block = block(main, '            case WM_CLOSE: {', '            case WM_DESTROY:')
require('if (batchConversionDialogActive_) return 0;' in wm_close_block,
        'WM_CLOSE must not destroy main window while modal batch/auto-export dialog owns it')

# UI v2.1 candidate source regressions; Windows frame/input tests remain separate.
control_visibility = block(main, 'static bool SetControlVisibleIfChanged(', 'static bool MoveControlIfChanged(')
require('GetWindowLongPtrW(control, GWL_STYLE) & WS_VISIBLE' in control_visibility and
        'const bool current = IsWindowVisible(control)' not in control_visibility,
        'layout must compare child-owned visibility even while its parent is hidden')
rail_tick = block(main, '    void LayoutEditorToolRailForVisualTick(', '    void ')
require('std::array<RECT, 5> targets' in rail_tick and
        'if (!fits[i]) SetControlVisibleIfChanged' in rail_tick and
        'for (HWND control : railControls) SetControlVisibleIfChanged(control, false)' not in rail_tick,
        'rail animation must not unconditionally hide all tool controls')
snapshot = block(main, '    void CaptureToolbarAnimationSnapshot(', '    void ')
require('CreateToolbarSnapshotBitmap(base, controls)' in snapshot and
        'snapshotControls.erase' not in snapshot,
        'toolbar bitmap must retain the pencil in its control projection')
require('ShowToolbarHandoffFrame(base, controls)' in snapshot and
        snapshot.index('ShowToolbarHandoffFrame(base, controls)') <
        snapshot.index('SetControlVisibleIfChanged(control.hwnd, false)',
                       snapshot.index('ShowToolbarHandoffFrame(base, controls)')) and
        'toolbarNativeRevealed_ = false' in snapshot,
        'native toolbar must be covered before the animation snapshot takes ownership')
toolbar_target = block(main, '    void SetToolbarAutoHideTarget(', '    bool BeginToolbarContentTransition(')
require('RedrawWindow(hwnd_, nullptr, nullptr, RDW_UPDATENOW | RDW_NOCHILDREN)' in toolbar_target and
        toolbar_target.index('RedrawWindow(hwnd_, nullptr, nullptr, RDW_UPDATENOW | RDW_NOCHILDREN)') <
        toolbar_target.index('DwmFlush()') < toolbar_target.index('DestroyWindow(nativeHandoff)'),
        'toolbar handoff must retain the cover until the snapshot frame is presented')
compare_entry_clip = block(main, '            D2D1_RECT_F drawClip = side;',
                           '            renderTarget_->PushAxisAlignedClip(drawClip')
require('ImageCanvasRect()' in compare_entry_clip and 'ImageViewportRect()' not in compare_entry_clip,
        'Compare entry must clip the moving original to the full client canvas')
exit_reveal = block(main, '    void ArmToolbarRevealAfterEditorExit(', '    void ')
require('toolbarIdleHideCursor_ = cursor' in exit_reveal and
        'toolbarRevealBlockedUntilZoneExit_' in exit_reveal and
        'toolbarRevealBlockedUntilZoneExit_ = true' not in exit_reveal and
        'toolbarRevealMovementTolerancePx_ = 0' in exit_reveal,
        'editor exit must use the existing motion baseline, not arm a zone-exit block')
editor_exit = block(main, '    void BeginEditWorkspaceExitAnimation(', '    void RequestExitEditWorkspace(')
quick_exit = block(editor_exit, 'if (!FullEditorVisible()) {', 'CancelEditWorkspacePreparation();')
require('SetToolbarAutoHideStateImmediate(true, false)' in quick_exit and
        quick_exit.index('LeaveEditWorkspaceNow();') < quick_exit.index('ArmToolbarRevealAfterEditorExit();'),
        'QuickOverlay exit must settle the toolbar and arm motion-based reveal after leaving edit')
require('HFONT font = controlFont_;' in main and
        'caption[0] != L\'\\0\' || id == kButtonRedactBrushSize' not in main,
        'all owner-drawn text, including localized color labels with empty captions, must use the text font')
require('basicLightingSample' not in edit_inc and 'radius = std::min(maxRadius, std::max(4, app->Ui(5)))' in edit_inc and
        'rangeMin < 0 && rangeMax > 0' in edit_inc and 'DrawFocusRect(paintDc, &focus)' in edit_inc,
        'all editor parameter tracks must share fixed thumb geometry, signed zero origin and independent focus')
chroma_track = block(main, '    bool HandleChromaParameterTrack(', '    void SetChromaToleranceValue(')
require('ChromaParameterTrackRect(bounds, connectivity)' in chroma_track and
        'SetChromaToleranceValue(v, preview)' in chroma_track and 'SetChromaConnectivityValue(v, preview)' in chroma_track and
        'WM_CAPTURECHANGED' in chroma_track and 'WM_CANCELMODE' in chroma_track and 'WM_LBUTTONUP' in chroma_track and
        'set(static_cast<int>(start - 1), true)' in chroma_track and
        'PaintLinearParameterTrack(item->hDC, track, connectivity ? chromaConnectivityStrictness_ : chromaTolerance_' in main,
        'chroma track must use the existing value owners, shared paint/hit geometry and capture cancellation')
chroma_queue = block(main, '    void QueueChromaParameterPreview(', '    bool HandleChromaParameterTrack(')
chroma_flush = block(main, '    void FlushChromaParameterPreview(', '    void QueueChromaParameterPreview(')
chroma_gate = block(main, '    bool CanAdjustChromaParameter(', '    void ClearChromaParameterPreviewQueue(')
require('chromaParameterPreviewQueued_ = true' in chroma_queue and 'SetTimer' in chroma_queue and
        'if (chromaBusy_) return;' in chroma_flush and
        'StartChromaPreview(chromaSeedX_, chromaSeedY_, false, true)' in chroma_flush and
        'ChromaParameterGestureActive(control)' in chroma_gate and 'chromaCommitPending_' in chroma_gate and
        'if (chromaParameterPreviewQueued_) FlushChromaParameterPreview();' in main,
        'live chroma drag must retain only captured input and coalesce into the existing preview lane')
chroma_ready = main[main.index('    void HandleChromaReady('):]
require(chroma_ready.index('if (supersededParameterPreview)') < chroma_ready.index('if (!result->preview)') and
        'return;' in chroma_ready[chroma_ready.index('if (supersededParameterPreview)'):chroma_ready.index('if (!result->preview)')],
        'superseded parameter completions must return before preview/error publication')
require('case kButtonRedactRect: icon = Icon::Square;' in main and
        'case kButtonRedactLasso: icon = Icon::LassoSelect;' in main and
        'case kEditorAnnotationEraser: icon = Icon::Eraser;' in main,
        'annotation glyphs must match the demo icons')

# Task 16: both tracks use bounded shared geometry; the native command names
# and DocumentSession/preview paths remain separate from visual labels.
require('fasticc::BuildParameterTrackSpan(' in main and
        'fasticc::BuildParameterTrackSpan(' in edit_inc and
        'RedactBrushTrackRect(rect)' in main and 'RedactBrushTrackRect(client)' in edit_inc,
        'Chroma and annotation track paint/input must agree on bounded geometry')
redact_scrub = block(edit_inc, 'void BeginRedactBrushSizeScrub(', 'void EnsureRedactControls(')
require('GetCapture() != redactBrushSizeButton_' in redact_scrub and
        'IsWindowEnabled(redactBrushSizeButton_)' in redact_scrub and
        'IsWindowVisible(redactBrushSizeButton_)' in redact_scrub and
        'InvalidateRect(redactBrushSizeButton_, nullptr, FALSE)' in redact_scrub,
        'annotation slider must not change values after capture/visibility/enable loss')
redact_route = block(main, 'if (hwnd == app->redactBrushSizeButton_) {', 'if (hwnd == app->pdfZoomRatioButton_) {')
require(all(token in redact_route for token in ('WM_CANCELMODE', 'WM_NCDESTROY', 'WM_ENABLE', 'WM_SHOWWINDOW', 'WM_CAPTURECHANGED')),
        'annotation slider must settle the gesture when the HWND is disabled, hidden, destroyed or loses capture')
require('inspectorRedactFill = FullEditorVisible() && id == kButtonRedactFill' in main and
        '!inspectorRedactFill && !confirmAction' in main and
        'const int labelHeight = Ui(16)' in main and 'const int glyphHeight = std::min<int>(Ui(18)' in main,
        'annotation choices retain a stacked visual label; effect name uses the body-text role')

# Readable role sizes and DPI reflow must not reinitialize live native fields.
ocr_layout = block(ocr, 'void OcrOverlay::LayoutChildren()', 'void OcrOverlay::')
require('RefreshFonts(dpi)' in ocr_layout and 'SetWindowTextW(edit_' not in ocr_layout and
        'const bool canUseTwoColumns = false;' in ocr_layout,
        'OCR layout must preserve the text viewport, selection and reading order')
ocr_fonts = block(ocr, 'void OcrOverlay::RefreshFonts(', 'void OcrOverlay::LayoutDocumentChildren(')
require('UiTypography::body' in ocr_fonts and 'FW_NORMAL' in ocr_fonts and
        'LB_SETITEMHEIGHT' in ocr_fonts and ocr_fonts.index('WM_SETFONT') < ocr_fonts.index('DeleteObject(oldFont);'),
        'OCR native controls must receive new role fonts before old fonts are deleted')
settings_fonts = block(settings, 'void RecreateSettingsFont(', 'bool IsHelpSectionHeading(')
require('if (!nextFont || !nextEmphasis || !nextTab || !nextNumeric)' in settings_fonts and
        settings_fonts.index('WM_SETFONT') < settings_fonts.index('DeleteObject(oldFont);') and
        'state.font = nextFont;' in settings_fonts,
        'settings DPI font replacement must be all-or-nothing and release old fonts after HWND handoff')
toolbar_fonts = block(main, 'void RecreateToolbarFonts()', 'HWND CreateOwnerButton(')
require('if (!nextButtonFont || !nextControlFont)' in toolbar_fonts and
        toolbar_fonts.index('ApplyToolbarFonts();') < toolbar_fonts.index('DeleteObject(oldButtonFont);') and
        'buttonFont_ = nextButtonFont;' in toolbar_fonts,
        'viewer toolbar DPI font replacement must preserve the previous complete font pair on failure')
require(ocr_fonts.index('textFont_ = nextText;') < ocr_fonts.index('WM_SETFONT') < ocr_fonts.index('DeleteObject(oldFont);'),
        'OCR must publish the replacement font generation before synchronous control repaint and release')
save_copy_ui = (ROOT / 'src/ui/save_copy_dialog.cpp').read_text(encoding='utf-8')
save_copy_dpi = block(save_copy_ui, 'case WM_DPICHANGED:', 'case WM_ERASEBKGND:')
require('RefreshSaveCopyFonts(*state)' in save_copy_dpi and 'LayoutSaveCopyControls(*state)' in save_copy_dpi and
        'AdjustWindowRectExForDpi' in save_copy_dpi and 'SetWindowTextW' not in save_copy_dpi,
        'save-copy DPI change must reflow chrome without modifying any input values')
thumb_text = block(main, '    void DrawThumbnailText(', '    void DrawThumbnailAddressText(')
require(all(token in thumb_text for token in ('GetTrimming', 'SetTrimming(&oldTrimming, oldSign)',
        'SetTextAlignment(oldAlignment)', 'SetParagraphAlignment(oldParagraph)', 'SetWordWrapping(oldWrapping)', 'SafeRelease(oldSign)')),
        'shared DWrite thumbnail format state must be restored after drawing')
compression_summary = block(main, '    void DrawCompressionSummary()', '    struct CompareEmptyPickerLayout')
require('compression_.jpegQuality > 0' in compression_summary and 'compression_.pngQuality > 0' in compression_summary and
        'targetPath.extension()' in compression_summary and 'CurrentCompressionSavePresentation().detail' in compression_summary,
        'compression summary must reflect encoded result and existing save disposition')
require('const bool qualityInline = wQuality >=' in batch_ui and 'qualityInline ? fieldY : labelY' in batch_ui,
        'batch quality label must wrap only if the column has insufficient width')
batch_font_recreate = block(batch_ui, 'void RecreateFont(DialogState& state) {',
    'void LayoutControls(DialogState& state, int clientWidth, int clientHeight, bool force = false) {')
require('const UINT dpi = std::max<UINT>(96u, state.dpi);' in batch_font_recreate and
        'if (!font || !emphasisFont || !titleFont || !smallFont)' in batch_font_recreate and
        batch_font_recreate.index('HFONT font = create') < batch_font_recreate.index('const auto previous') <
        batch_font_recreate.index('SetFontForControl(state, control);') <
        batch_font_recreate.index('DeleteObject(oldFont);') and
        'DeleteObject(state.font)' not in batch_font_recreate,
        'batch conversion must allocate the full DPI font set, apply it, then release old fonts')

# Settings help and very narrow viewports preserve their original commands.
settings_source = (ROOT / 'src/settings.cpp').read_text(encoding='utf-8')
settings_help = block(settings_source, 'void ApplyHelpTextFormatting(SettingsWindowState& state) {', 'void CacheHelpSectionOffsets(SettingsWindowState& state) {')
require(all(t in settings_help for t in ('EM_EXGETSEL', 'EM_GETSCROLLPOS', 'EM_SETSCROLLPOS', 'UiTypography::section', 'format.dwEffects = 0', 'logicalDip * 15')),
        'settings help must use regular role sizes and retain selection/scroll on reflow')
file_info = block(main, '    void DrawFileInfoCard(', '    void DrawNormalViewLockPill()')
require('std::min(badgeBudget' in file_info and 'std::max(0.0f, availableWidth - formatBadgeWidth - activeFormatGap)' in file_info and
        'PushAxisAlignedClip(summaryRect' in file_info and 'layout->SetTrimming(&trimming' in file_info,
        'metadata summary and format button must share actual pane width and clip text independently')
copy_layout = block(save_copy_ui, 'void LayoutSaveCopyControls(', 'int FormatIndexFromSaveFormat(')
require('ShowScrollBar(state.hwnd, SB_HORZ, needH)' in copy_layout and 'ShowScrollBar(state.hwnd, SB_VERT, needV)' in copy_layout and
        'OffsetRect(&r, -state.scrollX, -state.scrollY)' in copy_layout and 'GetWindowRect(focused, &rect)' in copy_layout and
        'if (!state.done && GetFocus() != beforeFocus) RevealSaveCopyFocus(state)' in save_copy_ui,
        'save-copy compact screen viewport must preserve and reveal all native fields and actions')

hsl_font_refresh = block(hsl_popup, 'bool RefreshPickerFonts(PickerState& st) {', '} // namespace')
require('if (!nextTitle || !nextBody || !nextSmall || !nextMono)' in hsl_font_refresh and
        hsl_font_refresh.index('SendMessageW(st.hexEdit, WM_SETFONT') <
        hsl_font_refresh.index('DeleteObject(oldFont);') and
        'fasticc::UiTypography::family' in hsl_font_refresh and 'L"Consolas"' in hsl_font_refresh,
        'HSL popup must allocate all DPI fonts, update the HEX edit, then release the old font set')
hsl_dpi = block(hsl_popup, 'case WM_DPICHANGED:', 'case WM_KEYDOWN:')
require('st->dpi = std::max<UINT>(96u, requestedDpi)' in hsl_dpi and
        'st->Layout();' in hsl_dpi and 'RefreshPickerFonts(*st)' in hsl_dpi and
        'SetWindowPos(hwnd' in hsl_dpi and 'SetWindowPos(st->hexEdit' in hsl_dpi and
        'st->ReleaseBitmaps();' in hsl_dpi and 'CreateRoundRectRgn' in hsl_dpi,
        'HSL popup DPI changes must reflow the panel, child edit, rounded region and cached gradients')

# Task 10: the persistent TemporaryGroup panel stays a presentation of its
# existing runtime, with the specified top-dock geometry, semantic controls,
# state feedback and hover-owned tooltips.
temporary_group_layout = block(main,
    'TemporaryGroupLayout BuildTemporaryGroupLayout() const {',
    'D2D1_RECT_F TemporaryGroupVisualArea() const {')
temporary_group_draw = block(main,
    'void DrawTemporaryGroup() {',
    'ID2D1SolidColorBrush* GestureVisualBrush(')
temporary_group_tooltip = block(main,
    'void UpdateTemporaryGroupHoverTooltip(',
    'void RefreshTemporaryGroupHoverAtPoint(')
temporary_group_mouse = block(main,
    'bool UpdateTemporaryGroupMouseMove(',
    'std::size_t ThumbnailCacheTarget() const noexcept {')
temporary_group_release = block(main,
    'bool HandleTemporaryGroupLeftButtonUp(',
    'bool HandleTemporaryGroupRightButtonDown(')
temporary_group_right_down = block(main,
    'bool HandleTemporaryGroupRightButtonDown(',
    'bool HandleTemporaryGroupRightButtonUp(')
tracked_tooltip = block(main,
    'void ActivatePendingTrackedTooltip()',
    'void SetThumbnailFilenameTooltip(')
require(all(token in temporary_group_layout for token in (
        'UiF(104.0f)', 'UiF(82.0f)', 'UiF(58.0f)', 'UiF(44.0f)', 'UiF(22.0f)',
        'OverlaySafeViewportRect()', 'temporaryGroupWindowStart_')),
        'TemporaryGroup must retain the centered 104-DIP panel, 82/58-DIP cells and 44x22-DIP collapse handle')
require(all(token in temporary_group_draw for token in (
        'DrawWarmThumbnailPanelChrome(layout.panel)',
        'qiewer::lucide::Icon::X', 'qiewer::lucide::Icon::Download',
        'qiewer::lucide::Icon::ChevronUp', 'qiewer::lucide::Icon::ChevronDown',
        'kBrandHoverFill', 'kBrandPressedFill', 'kFeedbackError',
        'temporaryGroupPressedIndex_', 'temporaryGroupPressedControl_')),
        'TemporaryGroup must use shared theme roles, Lucide control glyphs and stable hover/pressed states')
require(all(token in temporary_group_tooltip for token in (
        'ArmTrackedTooltip(L"关闭并清空选片篮',
        'ArmTrackedTooltip(L"将选片篮中的图片复制',
        'ArmTrackedTooltip(L"折叠选片篮")',
        'ArmTrackedTooltip(L"展开选片篮")',
        'SetThumbnailFilenameTooltip(')),
        'TemporaryGroup icon controls and thumbnail cards must expose stable hover tooltips')
require('TemporaryGroupWorkspaceVisible() && temporaryGroupRuntime_.State().open' in tracked_tooltip and
        'temporaryGroupHoverIndex_.has_value()' in tracked_tooltip and
        'temporaryGroupHoverControl_ != TemporaryGroupControl::None' in tracked_tooltip,
        'tracked TemporaryGroup tips must be cancelled when their owning panel is no longer hovered')
require('UpdateTemporaryGroupHoverTooltip(hoverIndex, hoverControl)' in temporary_group_mouse and
        'ClearThumbnailFilenameTooltip();' in temporary_group_mouse and
        'RefreshTemporaryGroupHoverAtPoint(x, y);' in temporary_group_release and
        'ClearThumbnailFilenameTooltip();' in temporary_group_right_down,
        'TemporaryGroup hover tips must follow pointer ownership and clear before context menus/captured actions')
require('清空选片篮不会删除任何原文件' in main and
        'CopyTemporaryGroupFileCancelable(source, target, shuttingDown_)' in main and
        'UniqueTemporaryGroupExportPath(destination, source)' in main,
        'TemporaryGroup close/export must preserve confirmation, no-source-delete and collision-safe copy semantics')

# Task 11: the running-image panel remains a presentation of the existing ViewerApp/IPC
# snapshots, retains unavailable peers only while HWND+PID identity still matches, and
# shares the source-info / zoom-lock presentation across Normal and Compare.
running_snapshot = block(main, 'struct RunningImageWindowSnapshot {', 'enum class RunningImagePanelRequestKind')
running_layout = block(main, 'RunningImagePanelLayout BuildRunningImagePanelLayout() const {', 'bool RunningImagePanelContainsPoint(')
running_result = block(main, 'struct RunningImagePanelAsyncResult {', 'using fasticc::CompressionTransaction;')
running_eligibility = block(main, 'bool RunningImagePanelCompareSnapshotEligible(', 'bool RunningImagePanelSelfSnapshotMatchesCurrent(')
running_collage_eligibility = block(main, 'bool RunningImagePanelCollageSnapshotEligible(', 'bool RunningImagePanelSelfSnapshotMatchesCurrent(')
running_status = block(main, 'std::wstring RunningImagePanelStatusText(', 'bool UpdateRunningImagePanelHover(')
running_refresh_worker = block(main, 'void StartRunningImagePanelRequest(', 'void DrainRunningImagePanelResults(')
running_refresh_apply = block(main, 'if (result->kind == RunningImagePanelRequestKind::Refresh) {', 'if (result->kind == RunningImagePanelRequestKind::CloseReconcile) {')
running_reconcile = block(main, 'if (result->kind == RunningImagePanelRequestKind::CloseReconcile) {', 'if (!result->workerAvailable || result->unresponsive != 0u ||')
running_panel_draw = block(main, 'void DrawRunningImagePanel() {', 'bool HandleRunningImagePanelWheel(')
running_collage_button = block(main, 'void DrawDockCollageButton(', 'void DrawRunningImagePanelButton(')
running_action_button = block(main, 'void DrawRunningImagePanelButton(', 'void DrawRunningImagePanel()')
close_others_safety = block(main, 'const bool othersSafe = std::all_of(', 'if (!othersSafe)')
zoom_pill_draw = block(main, 'void DrawZoomScalePill(', 'void DrawCompareZoomScalePill(')
compare_zoom_pill = block(main, 'void DrawCompareZoomScalePill(', 'void DrawImageFormatBadge(')
normal_lock_pill = block(main, 'void DrawNormalViewLockPill()', 'void DrawCurrentImageInfo(')
file_info_draw = block(main, 'void DrawFileInfoCard(', 'void DrawNormalViewLockPill()')
compare_info_draw = block(main, 'void DrawComparePaneInfo(', 'bool CompressionSaveRequestsRecycle(')
require('bool unavailable = false;' in running_snapshot and
        'std::vector<std::pair<HWND, DWORD>> unresponsiveWindows;' in running_result,
        'RunningImagePanel must retain only a lightweight unavailable marker and exact HWND/PID identities')
require('item.unavailable' in running_eligibility and 'item.unavailable' in running_collage_eligibility,
        'unavailable peer snapshots must be excluded from Compare and Collage action snapshots')
require(all(token in running_status for token in ('窗口暂不可用', '正在处理', '有未保存修改')),
        'running-image cards must expose unavailable, busy and dirty reasons in their existing tooltip')
require('GetWindowThreadProcessId(candidate, &candidatePid)' in running_refresh_worker and
        'result->unresponsiveWindows.emplace_back(candidate, candidatePid)' in running_refresh_worker,
        'running-image IPC failures must carry the exact live HWND/PID back to the UI owner')
require(all(token in running_refresh_apply for token in (
        '!result->workerAvailable', 'result->unresponsiveWindows', 'IsWindow(previous.hwnd)',
        'GetWindowThreadProcessId(previous.hwnd, &currentPid)', 'currentPid != previous.pid',
        'GetPropW(previous.hwnd, kCompareActiveTickPropertyName)', 'currentActiveTick != previous.activeTick',
        'unavailable.unavailable = true', 'unavailable.eligible = false')),
        'refresh must retain a last-known peer only while the same HWND/PID is still alive and mark it unavailable')
require('result->unresponsive != 0u' in running_reconcile and
        '!item.dirty && !item.busy && !item.unavailable' in close_others_safety,
        'close reconciliation and close-others must preserve dirty/busy/unavailable protection')
require(all(token in running_panel_draw for token in (
        'kSurfaceCard', 'kControlBorder', 'kBrandAccent', 'UiF(1.0f)',
        'unavailableOverlay', 'statusUnavailable', 'statusBusy', 'statusDirty',
        'qiewer::lucide::Icon::Image')),
        'running-image cards must use shared neutral surfaces, a thin orange current outline and distinct unavailable/busy/dirty feedback')
require('qiewer::lucide::Icon::Grid2x2' in running_collage_button and 'L"拼合"' in running_collage_button and
        'qiewer::lucide::Icon::CopyX' in running_action_button and 'qiewer::lucide::Icon::Columns2' in running_action_button and
        'L"关闭其他窗口"' in running_action_button and 'L"对比"' in running_action_button and
        'available < UiF(480.0f)' in running_layout and 'UiF(128.0f)' in running_layout and
        'UiF(116.0f)' in running_layout and 'UiF(70.0f)' in running_layout and
        'rect.right - rect.left < UiF(80.0f)' in running_action_button,
        'running-image panel actions must use compact icon+label controls within the existing horizontal card dock')
require('DrawZoomScalePill(' in normal_lock_pill and 'DrawZoomScalePill(' in compare_zoom_pill and
        'LockKeyhole' in zoom_pill_draw and 'LockKeyholeOpen' in zoom_pill_draw and
        'compareSession_.SyncOperations()' in compare_zoom_pill and
        'compareSession_.ZoomFactor()[index]' in compare_zoom_pill and
        'ComparePaneFitScale(pane)' in compare_zoom_pill and 'ComparePaneActualProxyScale(pane)' in compare_zoom_pill,
        'Normal lock and Compare per-pane zoom must share one accurate scale/lock pill painter')
require('fasticc::PlaceOverlay(desired, side, obstacles' in compare_zoom_pill and
        'ToolbarPanelBaseRect()' in compare_zoom_pill and 'CompareCandidateStripVisible()' in compare_zoom_pill and
        'TemporaryGroupVisualArea()' in compare_zoom_pill and 'compareInfoHitRects_[index]' in compare_zoom_pill and
        'compareHudFilenameRects_[index]' in compare_zoom_pill,
        'Compare zoom pills must avoid the toolbar, candidate strip, TemporaryGroup, source HUD and role/name surfaces')
require('DrawCompareZoomScalePill(pane, side, roleBox);' in compare_info_draw and
        'if (fileDetailsHidden_)' in compare_info_draw,
        'Compare zoom/lock feedback must remain visible independently of the file-details preference')
require('kControlBorder' in file_info_draw and 'kTextSecondary' in file_info_draw and
        'kDivider' in file_info_draw,
        'Normal and Compare source-information cards must use shared border, secondary-text and divider roles')

# ED-01: full editor chrome and Auto Optimize are a projection of the
# existing tool selection and effect state, not a second edit owner.
editor_chrome = block(main, '    void DrawEditorWorkspaceChromeImpl(', '    void DrawToolbarSnapshotBitmap(')
editor_action_paint = block(main, '        } else if (isInspectorAction) {', '        } else if (toleranceLabel) {')
editor_rail_glyph = block(main, '        } else if (id >= kEditorToolAutoOptimize && id <= kEditorToolAnnotation) {', '        } else if (FullEditorVisible() && (id == kEditorUndo')
editor_shell_layout = block(edit_inc, '    fasticc::EditorShellLayout CurrentEditorShellLayout()', '    fasticc::RecipeDimensions EditorTransformOriginalLogicalDimensions')
require(all(role in editor_chrome for role in ('kSurfacePanel', 'kShellBorder', 'kDivider', 'kBrandLightFill', 'kBrandLightText', 'kBrandHoverFill', 'kTextSecondary')) and
        'Session().History()' in editor_chrome and 'Session().CurrentHistoryIndex()' in editor_chrome,
        'full editor and history chrome must project shared visual roles from the existing Session history')
require('id == kEditorAutoToggle' in editor_action_paint and 'kToolSelectedFill' in editor_action_paint and 'kSurfaceCard' in editor_action_paint and
        'L"点击开启自动优化"' in main and 'L"自动优化：已开启 ✓"' in main and
        'enabled && !active' in editor_rail_glyph and 'CurrentEditSessionState().autoOptimize.enabled' in editor_rail_glyph and
        'PaintSmoothCircle' in editor_rail_glyph and 'kToolGlyphExtent' in editor_rail_glyph,
        'auto optimize keeps its action button and distinguishes enabled effect from active rail page')
require('kRailWidth' in editor_shell_layout and 'kInspectorWidth' in editor_shell_layout and
        'kBottomPanelHeight' in editor_shell_layout and 'QuickResizeInspectorVisible() ? 0.0f' in editor_shell_layout and
        'input.historyVisible = !QuickResizeInspectorVisible()' in editor_shell_layout and
        'kBottomPanelHeight = 0' in editor_theme,
        'full editor must keep the fixed rail/inspector and no footer while quick resize exposes only the inspector')
require('interactive && autoOptimizeEligible && autoOptEnabled' in main and
        all(('ParameterRow(EditorParameterKind::' + k + ')') in toolbar_layout_cpp for k in ('AutoStrength', 'AutoLuminance', 'AutoColor')) and
        'ActionRow(Shape::Full, {Action::AutoReset})' in toolbar_layout_cpp,
        'auto optimize keeps all three parameter rows and reset, disabled without changing layout when off')

# Task 18: PDF and Sequence retain existing native input and time/page owners.
require(all('EnableCenteredEditRoundedBorder(' + field in sequence_create
            for field in ('frameEdit_', 'fpsEdit_')) and
        'EnableCenteredEditRoundedBorder(pdfPageEdit_' in pdf_create and
        'EnableCenteredEditRoundedBorder(pdfSearchEdit_' in pdf_create and
        'AttachSequenceNumericScrub(frameEdit_' in sequence_create and
        'AttachSequenceNumericScrub(fpsEdit_' in sequence_create and
        'AttachNumericScrubEdit(pdfPageEdit_' in pdf_create,
        'PDF and sequence numeric edits must share the rounded frame without replacing their scrub owners')
pdf_rail = block(main, 'void DrawPdfScrollIndicator()', 'bool PdfScrollIndicatorHitTest(')
pdf_rail_dirty = block(main, 'void InvalidatePdfScrollIndicator()', 'void StartPdfScrollIndicator(')
require('MeasureSingleLineTextWidth(label)' in pdf_rail and
        'page + 1u < pdfRuntime_.Document().PageCount()' in pdf_rail and
        'search.right + UiF(8.0f) + badgeWidth <= client.right' in pdf_rail and
        'search.bottom + UiF(6.0f)' in pdf_rail and 'Ui(100)' in pdf_rail_dirty,
        'PDF page badge must fit its label, avoid search, and repaint its fallback position')
pdf_gallery = block(main, 'void DrawPdfPageSelection()', 'bool PdfSelectionTopPanelContainsPoint(')
require('PdfGalleryLayout(true)' in pdf_gallery and 'PdfThumbnailBitmap(item.pageIndex)' in pdf_gallery and
        'pdfRuntime_.PageSelection()[item.pageIndex]' in pdf_gallery and
        'kBrandLightFill' in pdf_gallery and 'kBrandLightText' in pdf_gallery and
        'DrawRectangle(preview, selectedBrush, UiF(1.5f))' in pdf_gallery and
        'L"暂无预览"' in pdf_gallery and 'DrawThumbnailText(label, labelRect' in pdf_gallery and
        'timelineTextFormat_->SetTextAlignment' not in pdf_gallery,
        'PDF selection styling must project existing selection and cached previews without leaking text format')
sequence_ruler = block(main, 'void DrawSequenceTimeline()', 'void DrawCropOverlay(')
require('kBrandLightText' in sequence_ruler and 'sequenceSession_.SecondMarkerIndices()' in sequence_ruler and
        'if (currentX > rect.left)' in sequence_ruler and
        'PushAxisAlignedClip(rect,' in sequence_ruler and 'PopAxisAlignedClip()' in sequence_ruler and
        'if (centerX < lastLabelRight + labelGap) continue;' in sequence_ruler and
        'rect.left, rect.right - labelWidth' in sequence_ruler and
        'lastLabelRight = labelRect.right' in sequence_ruler,
        'Sequence ruler must retain time markers while clipping geometry and avoiding overlapping labels')

# Task 19: chrome only. Keep existing geometry and session routes separate from drawing.
split_overlay = block(split_ui, 'void DrawSplitOverlay(', 'bool SplitRedetectNeeded(')
require('splitSession_.PreviewRects()' in split_overlay and
        'UnsafeSplitExportRectIndices(1)' in split_overlay and
        'badgeW + inset * 2.0f' in split_overlay and 'badgeH + inset * 2.0f' in split_overlay and
        'DrawThumbnailText(label, badge, errorBadge ? invalidNumberText : numberText' in split_overlay,
        'Split badges must fit their own slice and retain readable error feedback')
collage_ui = (ROOT / 'src/collage_ui.inc').read_text(encoding='utf-8')
collage_draw = block(collage_ui, 'void DrawCollageWorkspace()', 'std::optional<std::size_t> HitTestCollageDivider(')
require('collageSession_.CurrentLayout()' in collage_draw and
        'KeepMetadataHudClearOfPersistentOverlays' in collage_draw and
        'safe.right - safe.left) - UiF(28.0f)' in collage_draw and
        'DrawThumbnailText(pillText,' in collage_draw,
        'Collage summary must remain inside the safe viewport and use shared text drawing')
require('if (isSwapTarget && selectStroke)' in collage_draw and 'swapFill' not in collage_draw,
        'Collage swap feedback must not tint the image')
quick_crop_hint = block(main, 'D2D1_RECT_F DrawQuickCropModeHint()', 'std::vector<D2D1_POINT_2F> ExtractClosedGestureLoop(')
require('CropSelectionLogicalDimensions()' in quick_crop_hint and
        'label += L" · " + std::to_wstring(dimensions.width) + L" × "' in quick_crop_hint and
        'std::to_wstring(dimensions.height);' in quick_crop_hint and
        'cropHasSelection_ ? L" · 选区 "' not in quick_crop_hint and
        '+ L" px"' not in quick_crop_hint,
        'Quick crop hint must show the mode, aspect and dimensions as in the demo')

# Task 20: preview controls project the current geometry and HDR display state.
preview_selected = block(main, 'bool AdvancedPreviewToolbarSelected(', 'fasticc::ToolbarPresentationSpec BuildToolbarPresentationSpec(')
preview_profile = block(main, 'case fasticc::ToolbarLayoutMode::AdvancedPreview: {', 'case fasticc::ToolbarLayoutMode::Compare:')
preview_host = (ROOT / 'src/advanced_preview_host.h').read_text(encoding='utf-8')
preview_adapter = (ROOT / 'src/ipc/model_worker_preview_bridge.h').read_text(encoding='utf-8')
preview_bridge = (ROOT / 'external/QiewerAdvancedPreview/integration/qiewer/qiewer_preview_bridge.h').read_text(encoding='utf-8')
require('CurrentPbrShape()' in preview_selected and 'Hdr360ViewEnabled()' in preview_selected and
        'CurrentPbrShape() const noexcept { return bridge_.Shape(); }' in preview_host and
        'Hdr360ViewEnabled() const noexcept { return bridge_.Hdr360ViewEnabled(); }' in preview_host and
        'Hdr360ViewEnabled() const noexcept { return legacy_.Hdr360ViewEnabled(); }' in preview_adapter and
        'Hdr360ViewEnabled() const noexcept { return session_.Renderer().Hdr360(); }' in preview_bridge and
        all('AdvancedPreviewToolbarSelected(kButtonPreview' + button + ')' in preview_profile
            for button in ('Sphere', 'Plane', 'Cube', 'Cylinder', 'Toggle360')) and
        'AdvancedPreviewToolbarSelected(id) ||' in main,
        'advanced preview selection must read committed geometry and actual HDR renderer state, not duplicate it')
preview_execute = block(main, 'void ExecuteAdvancedPreviewCommand(', 'void FailAdvancedPreviewActivation(')
require('command == Command::ToggleHdr360) UpdateToolbarState();' in preview_execute and
        'const auto effect = advancedPreviewHost_.Execute(command);' in preview_execute,
        'existing advanced preview commands must refresh their checked projection after successful redraw')
pbr_menu = block(main, 'void ShowPbrMenu(', 'void ShowPbrRootMenu(')
pbr_root = block(main, 'void ShowPbrRootMenu(', 'void ShowPbrCategoryMenu(')
require('if (item.id != 0u || item.separator) continue;' in pbr_menu and
        'item.valueText = item.text.substr(colon + 1);' in pbr_menu and
        'DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_NOPREFIX | DT_END_ELLIPSIS' in main and
        'advancedPreviewHost_.PbrExportBusy() ? L"导出（处理中…）"' in pbr_root and
        'advancedPreviewHost_.HasResolvedPbrMapSet() && !advancedPreviewHost_.PbrExportBusy()' in pbr_root,
        'PBR value rows and busy label must project the existing export admission gate')
require('UiF(spec.modelActive ? 460.0f : 360.0f)' in main and
        'Ui(CurrentBrowseContentIsModel() ? 650 : 500)' in main and
        'appendOcclusion(currentImageInfoHitRect_, Ui(6));' in main,
        'model HUD width, redraw area and child surface cutout must match')

# Task 26: presentation geometry, not a separate task or pointer owner.
feedback = block(main, 'void InvalidateUiFeedbackVisuals()', 'void AdvanceUiFeedback')
require('InvalidateOverlayRect(centeredStatusPaintRect_);' in feedback and
        'InvalidateOverlayRect(toastPaintRect_);' in feedback and
        'const auto statusRect = DrawCenteredStatusOverlay(transientRects);' in paint_block and
        'DrawToastOverlay(statusRect, transientRects)' in paint_block and
        'RecordFeedbackPaintRect(toastPaintRect_, toastRect,' in paint_block,
        'status and toast must invalidate their placed rectangles and avoid each other')
gesture_card = block(main, 'D2D1_RECT_F DrawGestureStatusCard(', 'D2D1_RECT_F RightMouseGestureHintRect()')
require('CreateTextLayout' in gesture_card and 'layout->SetTrimming' in gesture_card and
        'PushAxisAlignedClip(bounds' in gesture_card and 'timelineTextFormat_->SetTextAlignment' not in gesture_card,
        'transient hint must use its own clipped text layout without mutating the shared format')
require(main.count('fasticc::BoundedOverlayStroke(preview, UiF(2.0f))') == 2 and
        main.count('fasticc::FitCenteredOverlay(') >= 2,
        'both compare reveal paths and both thumbnail drag ghosts must use bounded presentation geometry')
sampler_layout = block(main, 'D2D1_RECT_F ColorSamplerOverlayRectForPointInBounds(', 'D2D1_RECT_F ColorSamplerOverlayRectForPoint(')
require('KeepMetadataHudClearOfPersistentOverlays' in sampler_layout and
        'safe.right - safe.left' in sampler_layout and 'safe.bottom - safe.top' in sampler_layout and
        'localObstacles' in sampler_layout,
        'sampler chrome must stay in its actual pane and avoid persistent overlays')

# Task 27: keep native dialogs owned by the invoking HWND and title their actual action.
modal = (ROOT / 'src/win32_dialogs.cpp').read_text(encoding='utf-8')
cbt = block(modal, 'LRESULT CALLBACK CenterMessageBoxCbtProc', '}  // namespace')
require('HCBT_ACTIVATE && state && state->hook' in cbt and
        'lstrcmpW(className, L"#32770")' in cbt and
        'GetWindow(dialog, GW_OWNER) != owner' in cbt and
        'lstrcmpW(caption, state->caption)' in cbt and
        cbt.index('UnhookWindowsHookEx(state->hook)') < cbt.index('SetWindowPos(dialog') and
        'SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE' in cbt and
        'RECT anchor = monitorInfo.rcWork;' in cbt,
        'native prompt centering must ignore unrelated activation and preserve window ownership/focus')
for start, end, title in (
    ('void ExportCurrentAnimationFrame()', 'GetSaveFileNameW(&dialog)', 'L"导出当前动画帧"'),
    ('void OpenDialog(int compareTargetPane', 'GetOpenFileNameW(&dialog)', 'L"选择对比图片" : L"打开文件"'),
    ('bool ChoosePbrSavePath(', 'GetSaveFileNameW(&dialog)', 'L"保存 PBR 导出文件"'),
):
    native = block(main, start, end)
    require('dialog.hwndOwner = hwnd_;' in native and 'dialog.lpstrTitle = ' in native and title in native,
            'native file dialog must retain invoking owner and identify its action: ' + start)
collage_native = (ROOT / 'src/collage_ui.inc').read_text(encoding='utf-8')
require('ofn.hwndOwner = hwnd_;' in collage_native and
        'ofn.lpstrTitle = L"导出拼合图片";' in collage_native,
        'native collage export must identify its action and retain the viewer owner')

# UI v2.1 popup glyphs: command identity, layout and existing cache stay separate.
popup_glyph = block(main, '    std::optional<qiewer::lucide::Icon> ContextPopupGlyph(', '    static LRESULT CALLBACK ContextPopupStaticWndProc(')
popup_paint = block(main, '    LRESULT ContextPopupWndProc(', '    void AdvanceContextPopupFade(')
popup_measure = block(main, '    void ShowRoundedContextPopup(', '    static void TrackEditImeComposition(')
popup_glyph_required = (
    'kContextCopyImage', 'kContextReveal', 'kContextExportImage', 'kContextOcr',
    'kCompareCandidateStripFillActive', 'kCompareCandidateStripReveal', 'kCompareCandidateStripRemove',
    'kCompareContextCopyOriginalFile', 'kCompareDeletePane', 'kThumbnailContextMatchSimilar',
    'kThumbnailContextPinFolder', 'kThumbnailContextCollageSelection', 'kOperationCompare',
    'kOperationBatchConvert', 'kOperationSplit', 'kOperationCollage', 'kPdfOcrEntireDocument',
    'kPbrMenuExport', 'kPbrExportZip', 'kPbrEnvironmentIntensityUp', 'kPbrNormalStrengthDown',
    'kContextModelShadingAngle', 'kPreviewEnvironmentChoose',
)
require(all('case ' + cmd + ':' in popup_glyph for cmd in popup_glyph_required),
        'context menus must map existing commands to semantic glyphs')
require('kModelMaterialMenuFirst' in popup_glyph and 'kModelMaterialMenuLast' in popup_glyph and
        'kPbrPresetDefault' in popup_glyph and 'kPbrPresetSmooth' in popup_glyph and
        'default: return std::nullopt;' in popup_glyph,
        'material/preset ranges and informational/unknown menu rows must be handled explicitly')
require('ContextPopupGlyph(item.id)' in popup_paint and
        'lucideGlyphCache_.Draw(dc, glyphRect, *glyph, ink)' in popup_paint and
        'qiewer::lucide::Draw(dc, glyphRect, *glyph, ink)' in popup_paint and
        'textRect.left += glyphColumn;' in popup_paint and
        'kContextPopupGlyphDip + kContextPopupGlyphGapDip' in popup_measure,
        'context menu glyphs must use the shared bounded cache and reserve measured label space')

if failures:
    print('UI INTERACTION CONTRACT FAILED')
    for failure in failures:
        print(f'- {failure}')
    sys.exit(1)
print('UI INTERACTION CONTRACT PASSED')
