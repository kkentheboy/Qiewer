from pathlib import Path
import re

from viewer_app_source import read_viewer_app_main_body

ROOT = Path(__file__).resolve().parents[1]
MAIN = read_viewer_app_main_body(ROOT)
LAYOUT_H = (ROOT / 'src' / 'toolbar_layout.h').read_text(encoding='utf-8')
LAYOUT_TEST = (ROOT / 'tools' / 'tests' / 'test_toolbar_layout.cpp').read_text(encoding='utf-8')
OCR = (ROOT / 'src' / 'ocr' / 'ocr_overlay.cpp').read_text(encoding='utf-8')
LUCIDE_H = (ROOT / 'src' / 'ui' / 'lucide_icons.h').read_text(encoding='utf-8')
LUCIDE_PATHS = (ROOT / 'third_party' / 'lucide_icons' / 'paths.inc').read_text(encoding='utf-8')
EDITOR_SHELL = (ROOT / 'src' / 'editor_shell_theme.h').read_text(encoding='utf-8')


def block(source: str, start: str, end: str) -> str:
    i = source.index(start)
    return source[i:source.index(end, i + len(start))]


def require(token: str, reason: str, source: str = MAIN) -> None:
    if token not in source:
        raise AssertionError(f'{reason}: missing {token!r}')


def require_order(tokens: list[str], reason: str, source: str) -> None:
    positions = [source.find(token) for token in tokens]
    if any(position < 0 for position in positions) or positions != sorted(positions):
        raise AssertionError(f'{reason}: expected ordered tokens {tokens!r}; got {positions!r}')


EXPECTED_MODES = [
    'Normal', 'Compare', 'PdfReading', 'PdfPageSelection', 'AdvancedPreview',
    'Sequence', 'Chroma', 'Edit', 'QuickOverlay', 'QuickEdit', 'Ocr',
    'Compression', 'Split', 'Collage', 'Redact', 'Crop',
]
enum = block(LAYOUT_H, 'enum class ToolbarLayoutMode {', '};')
actual_modes = re.findall(r'^\s*([A-Za-z][A-Za-z0-9_]*)\s*,?\s*$', enum, re.MULTILINE)
if actual_modes != EXPECTED_MODES:
    raise AssertionError(f'ToolbarLayoutMode census drifted: {actual_modes!r}')

spec = block(MAIN, 'fasticc::ToolbarPresentationSpec BuildToolbarPresentationSpec() const {',
             'void ApplyToolbarPresentationSpecState(')
layout = block(MAIN, 'void LayoutToolbarButtons() {',
               'fasticc::ToolbarPresentationSpec BuildToolbarPresentationSpec() const {')

# Every enum must be resolved by the capability projection, even when the
# correct projection is deliberately empty because another owner draws it.
for mode in EXPECTED_MODES:
    require(f'case fasticc::ToolbarLayoutMode::{mode}:',
            f'{mode} needs an explicit toolbar capability projection', spec)

# The 16 modes must all have an explicit layout path. QuickOverlay, QuickEdit,
# and OCR are intentionally separate surfaces; they must not fall through to Normal.
layout_paths = {
    'Normal': 'if (normal) {',
    'Compare': 'if (compareWorkspace) {',
    'PdfReading': 'toolbarMode == fasticc::ToolbarLayoutMode::PdfReading ||',
    'PdfPageSelection': 'toolbarMode == fasticc::ToolbarLayoutMode::PdfPageSelection)',
    'AdvancedPreview': 'if (advancedPreview) {',
    'Sequence': 'if (sequenceActive) {',
    'Chroma': 'if (chroma) {',
    'Edit': 'if (toolbarMode == fasticc::ToolbarLayoutMode::Edit) {',
    'QuickOverlay': 'if (toolbarMode == fasticc::ToolbarLayoutMode::QuickOverlay) {',
    'QuickEdit': 'if (toolbarMode == fasticc::ToolbarLayoutMode::QuickEdit) {',
    'Ocr': 'if (toolbarMode == fasticc::ToolbarLayoutMode::Ocr) {',
    'Compression': 'if (compression) {',
    'Split': 'if (split) {',
    'Collage': 'if (collage) {',
    'Redact': 'if (redact) {',
    'Crop': 'if (toolbarMode == fasticc::ToolbarLayoutMode::Crop) {',
}
for mode, token in layout_paths.items():
    require(token, f'{mode} needs a dedicated layout branch', layout)

# Normal and Compare share the thumbnail-list HWND, but each mode must project
# its own enabled/checked state. The Compare omission left stale state from the
# previous Normal workspace and could render the visible picker control disabled.
compare_spec = block(spec, 'case fasticc::ToolbarLayoutMode::Compare:',
                     'case fasticc::ToolbarLayoutMode::Sequence:')
for command in (
    'kButtonCompareExit', 'kCompareLayoutSingleFlip', 'kCompareLayoutTwoVertical',
    'kCompareLayoutTwoHorizontal', 'kCompareLayoutThreeColumns', 'kCompareLayoutFourGrid',
    'kButtonCompareSync', 'kButtonCompareFollow', 'kButtonThumbnailList',
    'kButtonCompareCandidateStrip',
):
    require(f'add({command}', f'Compare visible command {command} must be projected', compare_spec)
require('add(kButtonThumbnailList, !autoCompareTransferActive_, ThumbnailInputActive());',
        'Compare thumbnail-list state must follow the active pane picker and transfer lock', compare_spec)
require('place(thumbnailListButton_', 'Compare must retain the thumbnail-list hit target', layout)
require('case kButtonThumbnailList:', 'thumbnail-list command must keep its existing click route', MAIN)

normal_spec = block(spec, 'case fasticc::ToolbarLayoutMode::Normal:', '        }\n        return spec;')
for command in (
    'kButtonSettings', 'kButtonSequence', 'kButtonAdvancedPreview', 'kButtonPrevious',
    'kButtonNext', 'kButtonRotateLeft', 'kButtonRotateRight', 'kButtonThumbnailList',
    'kButtonSave', 'kButtonOperations', 'kButtonAutoOptimize',
):
    require(f'add({command}', f'Normal visible command {command} must be projected', normal_spec)

# PDF Reading and Page Selection are separate layouts and retain their existing
# command families; page/zoom/status/search controls are native fields projected
# by UpdateToolbarState rather than fake command buttons.
pdf_read = block(spec, 'case fasticc::ToolbarLayoutMode::PdfReading:',
                 'case fasticc::ToolbarLayoutMode::PdfPageSelection:')
pdf_select = block(spec, 'case fasticc::ToolbarLayoutMode::PdfPageSelection:',
                   'case fasticc::ToolbarLayoutMode::AdvancedPreview:')
for command in ('kPdfPreviousPage', 'kPdfNextPage', 'kPdfSpread', 'kPdfSearch', 'kPdfOcr', 'kPdfExport'):
    require(f'add({command}', f'PDF Reading command {command} must be projected', pdf_read)
for command in ('kPdfSelectAll', 'kPdfSelectNone', 'kPdfSelectInvert', 'kPdfSelectionCancel',
                'kPdfExportAll', 'kPdfExportCustom', 'kPdfSendPhotoshop', 'kPdfSelectionSend'):
    require(f'add({command}', f'PDF Page Selection command {command} must be projected', pdf_select)
require('SetControlEnabledIfChanged(pdfPageEdit_', 'PDF page input must retain its native enable projection')
require('SetControlEnabledIfChanged(pdfZoomRatioButton_', 'PDF zoom control must retain its native enable projection')
require('pdfRuntime_.PageSelectionActive()) return false;',
        'PDF Page Selection must not be mistaken for the narrow two-row PDF Reading toolbar',
        (ROOT / 'src' / 'viewer_app_pdf.inc').read_text(encoding='utf-8'))
require('const D2D1_RECT_F top = PdfSelectionOptionPanelRect();',
        'PDF Page Selection must keep its upper selection controls in their separate option panel', layout)

# Advanced Preview uses the actual active/pending profile; the model, PBR and
# HDR360 command sets are intentionally different.
advanced = block(spec, 'case fasticc::ToolbarLayoutMode::AdvancedPreview:',
                 'case fasticc::ToolbarLayoutMode::Compare:')
for token in ('PreviewToolbarProfile::Pbr', 'PreviewToolbarProfile::Hdr360',
              'kButtonPreviewSphere', 'kButtonPreviewToggle360', 'kButtonPreviewMaterial',
              'kButtonPreviewExit', 'kButtonPreviewOpen'):
    require(token, f'Advanced Preview profile mapping must retain {token}', advanced)

# Sequence and Chroma preserve their real controls and parameter enable owners.
sequence = block(spec, 'case fasticc::ToolbarLayoutMode::Sequence:',
                 'case fasticc::ToolbarLayoutMode::Chroma:')
for command in ('kButtonSettings', 'kButtonSequence', 'kButtonOpen', 'kButtonPrevious',
                'kButtonSequencePlay', 'kButtonNext', 'kButtonSequenceLoop'):
    require(f'add({command}', f'Sequence command {command} must be projected', sequence)
chroma = block(spec, 'case fasticc::ToolbarLayoutMode::Chroma:',
               'case fasticc::ToolbarLayoutMode::Compression:')
for command in ('kButtonChromaExit', 'kButtonChromaGlobal', 'kButtonChromaLocal',
                'kButtonChromaAdd', 'kButtonChromaSubtract', 'kButtonChromaCancelSample',
                'kButtonChromaApplySample', 'kButtonChromaParameters',
                'kButtonChromaBackgroundTransparent', 'kButtonChromaBackgroundColor',
                'kButtonChromaFinish'):
    require(f'add({command}', f'Chroma command {command} must be projected', chroma)
require('CanAdjustChromaParameter(parameter)', 'Chroma parameter fields must keep the existing local-mode/busy enable gate')

# Full Editor owns its rail/Inspector actions; quick task modes keep their own
# command rows and must not be promoted into the Full Editor shell.
edit = block(spec, 'case fasticc::ToolbarLayoutMode::Edit:',
             'case fasticc::ToolbarLayoutMode::PdfReading:')
for command in ('kEditorToolAutoOptimize', 'kEditorToolColor', 'kEditorToolCrop',
                'kEditorToolMask', 'kEditorToolAnnotation', 'kEditorExit', 'kEditorSave',
                'kEditorSaveCopy', 'kEditorUndo', 'kEditorRedo', 'kEditorInspector',
                'kEditorHistory', 'kEditorFit'):
    require(f'add({command}', f'Full Editor command {command} must be projected', edit)
quick_overlay = block(spec, 'case fasticc::ToolbarLayoutMode::QuickOverlay:',
                      'case fasticc::ToolbarLayoutMode::QuickEdit:')
if 'add(' in quick_overlay:
    raise AssertionError('QuickOverlay must not invent a Full Editor toolbar command')
quick_edit = block(spec, 'case fasticc::ToolbarLayoutMode::QuickEdit:',
                   'case fasticc::ToolbarLayoutMode::Ocr:')
require('if (!ExternalEditorOwnsFooter()) add(kEditorExit);',
        'QuickEdit host cancel/exit must appear only while the external editor does not own its footer', quick_edit)
ocr_spec = block(spec, 'case fasticc::ToolbarLayoutMode::Ocr:',
                 'case fasticc::ToolbarLayoutMode::Edit:')
if 'add(' in ocr_spec:
    raise AssertionError('OCR split must not project duplicate commands into the main toolbar')
require('ocrOverlay_.UsesSplitWorkspace()', 'OCR mode must be selected from the OCR overlay owner')
require('PsdQuickEditActive() || AiElementEditActive() || ocrOverlay_.UsesSplitWorkspace()',
        'external editor/OCR command strips must suppress the main toolbar background')

# Task rows: command sets stay in the same order as their native layout branch.
compression = block(spec, 'case fasticc::ToolbarLayoutMode::Compression:',
                    'case fasticc::ToolbarLayoutMode::Split:')
for command in ('kButtonCompressionCancel', 'kButtonCompressionCopy', 'kButtonCompressionSave'):
    require(f'add({command}', f'Compression command {command} must be projected', compression)
split = block(spec, 'case fasticc::ToolbarLayoutMode::Split:',
              'case fasticc::ToolbarLayoutMode::Collage:')
for command in ('kButtonSplitLong', 'kButtonSplitWide', 'kButtonSplitGrid', 'kButtonSplitUndo',
                'kButtonSplitRedetect', 'kButtonSplitCancel', 'kButtonSplitConfirm'):
    require(f'add({command}', f'Split command {command} must be projected', split)
collage = block(spec, 'case fasticc::ToolbarLayoutMode::Collage:',
                'case fasticc::ToolbarLayoutMode::Redact:')
for command in ('kButtonCollageSmart', 'kButtonCollageGrid', 'kButtonCollageLong', 'kButtonCollageWide',
                'kButtonCollageGridRatio', 'kButtonCollageVariant', 'kButtonCollageReorder',
                'kButtonCollageSizeAuto', 'kButtonCollageAdd', 'kButtonCollageGap',
                'kButtonCollageBackground', 'kButtonCollageUndo', 'kButtonCollageCancel',
                'kButtonCollageExport'):
    require(f'add({command}', f'Collage command {command} must be projected', collage)
redact = block(spec, 'case fasticc::ToolbarLayoutMode::Redact:',
               'case fasticc::ToolbarLayoutMode::Crop:')
for command in ('kButtonRedactExit', 'kButtonRedactFill', 'kButtonRedactRect',
                'kButtonRedactLasso', 'kButtonRedactBrush', 'kButtonRedactConfirm'):
    require(f'add({command}', f'Quick Redact command {command} must be projected', redact)
crop = block(spec, 'case fasticc::ToolbarLayoutMode::Crop:',
             'case fasticc::ToolbarLayoutMode::Normal:')
for command in ('kButtonOpen', 'kButtonCropAspectMenu', 'kButtonCropAspectLock',
                'kButtonCustomCropCancel', 'kButtonCustomCropConfirm'):
    require(f'add({command}', f'Quick Crop command {command} must be projected', crop)

# OCR's real floating command strip is owned by OcrOverlay, not the main toolbar.
for token in ('copyButtonRect_', 'searchButtonRect_', 'closeButtonRect_',
              'L"复制全部"', 'L"关闭"', 'L"取消"'):
    require(token, f'OCR overlay command surface must retain {token}', OCR)

# Every command projected for any of the 16 modes must still have an owner-draw
# path and a command route. This catches a visible HWND whose ID silently falls
# out of WM_DRAWITEM or WM_COMMAND after a future refactor.
projected_ids = list(dict.fromkeys(re.findall(r'\badd\((k\w+)', spec)))
owner_draw = block(MAIN, 'bool DrawOwnerButton(DRAWITEMSTRUCT* item) {',
                   'static D2D1_COLOR_F PaletteColor(')
known = block(owner_draw, 'const bool known =', 'if (!known) return false;')
constants = {
    name: int(value, 0)
    for name, value in re.findall(r'constexpr UINT (k\w+)\s*=\s*(0x[0-9A-Fa-f]+|[0-9]+);', MAIN)
}
explicit_draw_ids = set(re.findall(r'\bid\s*==\s*(k\w+)', known))
draw_ranges = []
for first, last in re.findall(r'\bid\s*>=\s*(k\w+)\s*&&\s*id\s*<=\s*(k\w+)', known):
    if first in constants and last in constants:
        draw_ranges.append((constants[first], constants[last]))
for command in projected_ids:
    if command not in explicit_draw_ids and not (
        command in constants and any(lo <= constants[command] <= hi for lo, hi in draw_ranges)
    ):
        raise AssertionError(f'projected toolbar command {command} has no DrawOwnerButton owner-draw route')

all_source = '\n'.join(
    path.read_text(encoding='utf-8', errors='ignore')
    for path in (ROOT / 'src').rglob('*')
    if path.suffix in {'.cpp', '.h', '.inc'}
)
# Remove visual switch labels so only the real command/control source remains.
for start, end in (
    ('bool DrawToolbarGlyph(', 'void ReleaseOwnerButtonPresentationCaches('),
    ('bool DrawOwnerButton(', 'static D2D1_COLOR_F PaletteColor('),
):
    start_at = all_source.find(start)
    if start_at >= 0:
        end_at = all_source.find(end, start_at + len(start))
        if end_at >= 0:
            all_source = all_source[:start_at] + all_source[end_at:]
for command in projected_ids:
    if not re.search(r'case\s+' + re.escape(command) + r'\s*:', all_source) and not re.search(
        r'\b(?:id|commandId|controlId)\s*==\s*' + re.escape(command) + r'\b', all_source
    ):
        raise AssertionError(f'projected toolbar command {command} has no command-handler route')

# SVG-backed icon contract: all mapped Lucide names must exist in the checked-in
# source package. The main toolbar keeps a 22-DIP base box with 21/23-DIP optical
# overrides, 1.8-DIP stroke, and a bounded 4x cache.
glyph = block(MAIN, 'bool DrawToolbarGlyph(', 'void ReleaseOwnerButtonPresentationCaches(')
icon_names = set(re.findall(r'icon = Icon::(\w+)', glyph))
path_enum = re.search(r'enum class Icon \{([^}]+)\};', LUCIDE_PATHS)
if not path_enum:
    raise AssertionError('generated Lucide path package has no Icon enum')
source_icons = set(re.findall(r'[A-Za-z][A-Za-z0-9]*', path_enum.group(1)))
missing_icons = sorted(icon_names - source_icons)
if missing_icons:
    raise AssertionError(f'toolbar glyphs are missing source SVG paths: {missing_icons!r}')
require('int targetDip = 22;', 'toolbar glyph box must keep its 22 DIP base', glyph)
require('targetDip = 23;', 'settings glyph must keep its 23 DIP optical box', glyph)
require('targetDip = 21;', 'chevron glyphs must keep their 21 DIP optical box', glyph)
require('std::min<int>({Ui(targetDip)', 'toolbar glyphs must clamp their optical extent', glyph)
require('constexpr float kToolbarStrokeWidth = 1.8f;', 'toolbar glyph stroke must remain 1.8 DIP', LUCIDE_H)
require('const int sw = key.width * 4;', 'Lucide cache must rasterize at 4x width', LUCIDE_H)
require('const int sh = key.height * 4;', 'Lucide cache must rasterize at 4x height', LUCIDE_H)
require('static constexpr std::size_t kMaxEntries = 128u;', 'Lucide bitmap cache must remain bounded', LUCIDE_H)
require('#include \"../../third_party/lucide_icons/paths.inc\"',
        'Lucide adapter must use the checked-in SVG-derived source package', LUCIDE_H)
require('qiewer::lucide::Draw(target, iconRect, icon, ResolveIconColor(color)',
        'Full Editor tool glyphs must use the same SVG-derived Lucide source package', EDITOR_SHELL)
for token in ('ODS_DISABLED', 'ODS_SELECTED', 'hoveredButton_', 'ODS_FOCUS', 'drawBorder = enabled && active'):
    require(token, f'toolbar must retain disabled/pressed/hover/checked/focus visual state {token}', owner_draw)
require('drawSurface = enabled && (active || hovered || pressed);',
        'ordinary toolbar glyphs must stay borderless at rest and gain a surface only for interaction', owner_draw)

# Verify the actual visual placement order, not the order in the state projection.
# The projection controls enabled/checked state; LayoutToolbarButtons owns placement.
normal_layout = block(layout, 'if (normal) {', 'finishLayout();\n    }')
require_order([
    'place(settingsButton_', 'place(sequenceButton_', 'place(advancedPreviewButton_',
    'place(thumbnailListButton_', 'place(saveButton_', 'place(buttons_[index]',
    'place(operationsButton_', 'place(autoOptimizeButton_',
], 'Normal toolbar visual order changed', normal_layout)
compare_layout = block(layout, 'if (compareWorkspace) {', 'if (compression) {')
require_order([
    'place(compareExitButton_', 'place(compareLayoutSingleFlipButton_',
    'compareLayoutTwoVerticalButton_, compareLayoutTwoHorizontalButton_',
    'place(compareSyncButton_', 'place(compareFollowButton_', 'place(thumbnailListButton_',
    'place(compareCandidateStripButton_',
], 'Compare toolbar visual order changed', compare_layout)
pdf_layout = block(layout, 'if (toolbarMode == fasticc::ToolbarLayoutMode::PdfReading ||',
                   'if (advancedPreview) {')
require_order([
    'topControls{pdfSelectAllButton_, pdfSelectNoneButton_, pdfSelectInvertButton_, pdfSelectionStatusButton_}',
    'bottomControls{', 'pdfSelectionCancelButton_, pdfSelectionExportAllButton_, pdfSelectionExportSelectedButton_',
    'upper{pdfPreviousButton_, pdfPageEdit_, pdfPageTotalLabel_, pdfNextButton_, pdfZoomRatioButton_}',
    'lower{pdfSpreadButton_, pdfSearchButton_, pdfOcrButton_, pdfExportButton_}',
    'controls{pdfPreviousButton_, pdfPageEdit_, pdfPageTotalLabel_, pdfNextButton_, pdfZoomRatioButton_',
    'place(pdfSearchEdit_', 'place(pdfSearchGoButton_', 'place(pdfSearchCloseButton_',
], 'PDF reading/selection command order changed', pdf_layout)
advanced_layout = block(layout, 'if (advancedPreview) {', 'if (chroma) {')
require_order([
    'row.insert(row.end(), {previewExitButton_, previewOpenButton_})',
    'row.insert(row.end(), {previewSphereButton_, previewPlaneButton_, previewCubeButton_',
    'previewPbrControlsButton_, previewFitButton_, previewResetButton_,',
    'row.insert(row.end(), {previewToggle360Button_, previewResetButton_})',
    'row.insert(row.end(), {previewFitButton_, previewResetButton_, previewEnvironmentButton_',
], 'Advanced Preview profile command order changed', advanced_layout)
chroma_layout = block(layout, 'if (chroma) {', 'if (sequenceActive) {')
require_order([
    'place(chromaExitButton_', 'place(chromaGlobalButton_', 'place(chromaLocalButton_',
    'place(chromaAddButton_', 'place(chromaSubtractButton_', 'place(chromaCancelSampleButton_',
    'place(chromaApplySampleButton_', 'place(chromaParametersButton_', 'place(chromaFinishButton_',
], 'Chroma primary-row order changed', chroma_layout)
sequence_layout = block(layout, 'if (sequenceActive) {', 'if (redact) {')
require_order([
    'place(settingsButton_', 'place(sequenceButton_', 'place(openButton_', 'place(buttons_[0]',
    'place(sequencePlayButton_', 'place(buttons_[1]', 'place(frameEdit_', 'place(frameTotalLabel_',
    'place(fpsEdit_', 'place(fpsLabel_',
], 'Sequence player command/field order changed', sequence_layout)
compression_layout = block(layout, 'if (compression) {', 'if (split) {')
require_order(['place(compressionSaveButton_', 'place(compressionCopyButton_', 'place(compressionCancelButton_'],
              'Compression primary/secondary/cancel action order changed', compression_layout)
split_layout = block(layout, 'if (split) {', 'if (collage) {')
require_order(['place(splitLongButton_', 'place(splitWideButton_', 'place(splitGridButton_',
               'place(splitRowsEdit_', 'place(splitMultiplyLabel_', 'place(splitColsEdit_',
               'place(splitRedetectButton_', 'place(splitUndoButton_', 'place(splitCancelButton_', 'place(splitConfirmButton_'],
              'Split control order changed', split_layout)
collage_layout = block(layout, 'if (collage) {', 'if (normal) {')
require_order(['place(collageSmartButton_', 'place(collageGridButton_', 'place(collageLongButton_',
               'place(collageWideButton_', 'place(collageGridRatioButton_', 'place(collageVariantButton_',
               'place(collageReorderButton_', 'place(collageOutputWidthEdit_', 'place(collageOutputHeightEdit_',
               'place(collageSizeAutoButton_', 'place(collageAddButton_', 'place(collageGapButton_',
               'place(collageBackgroundButton_', 'place(collageUndoButton_', 'place(collageCancelButton_',
               'place(collageExportButton_'], 'Collage control order changed', collage_layout)
redact_layout = block(layout, 'if (redact) {', 'if (toolbarMode == fasticc::ToolbarLayoutMode::Crop) {')
require_order(['place(redactExitButton_', 'place(redactFillButton_', 'place(redactRectButton_',
               'place(redactLassoButton_', 'place(redactBrushButton_', 'place(redactBrushSizeButton_',
               'place(redactEraserSizeEdit_', 'place(redactConfirmButton_'],
              'Redact control order changed', redact_layout)
crop_layout = block(layout, 'if (toolbarMode == fasticc::ToolbarLayoutMode::Crop) {',
                    'if (compareWorkspace) {')
require_order(['place(openButton_', 'place(customCropCancelButton_', 'place(cropAspectButton_',
               'place(cropPixelWidthEdit_', 'place(cropAspectLockButton_', 'place(cropPixelHeightEdit_',
               'place(customCropConfirmButton_'], 'Crop control order changed', crop_layout)
edit_layout = block(layout, 'if (toolbarMode == fasticc::ToolbarLayoutMode::Edit) {',
                    'if (toolbarMode == fasticc::ToolbarLayoutMode::PdfReading ||')
require_order([
    'const std::array<HWND, 5> railControls = {editorToolAutoButton_, editorToolColorButton_,',
    'const std::array<HWND, 4> actions{editorSaveButton_, editorSaveCopyButton_, editorFitButton_, editorExitButton_}',
    'place(editorRedoButton_', 'place(editorUndoButton_',
    'placeInspectorControl(EditorControlForParameter(row.kind)',
    'placeInspectorControl(EditorControlForInspectorAction(action.id)',
], 'Full Editor rail/inspector/action placement order changed', edit_layout)
quick_edit_layout = block(layout, 'if (toolbarMode == fasticc::ToolbarLayoutMode::QuickEdit) {',
                          'if (toolbarMode == fasticc::ToolbarLayoutMode::Ocr) {')
require_order(['show(editorExitButton_, hostExitVisible)', 'place(editorExitButton_'],
              'QuickEdit host-exit owner/order changed', quick_edit_layout)
quick_overlay_layout = block(layout, 'if (toolbarMode == fasticc::ToolbarLayoutMode::QuickOverlay) {',
                             'if (toolbarMode == fasticc::ToolbarLayoutMode::QuickEdit) {')
if 'place(' in quick_overlay_layout:
    raise AssertionError('QuickOverlay must not grow a fixed main-toolbar row')

# All 16 modes are covered by the C++ geometry suite at every requested DPI,
# including 175%, and in narrow through wide client widths.
for mode in EXPECTED_MODES:
    require(f'fasticc::ToolbarLayoutMode::{mode}', f'geometry tests must include {mode}', LAYOUT_TEST)
require('constexpr float scales[] = {1.0f, 1.25f, 1.5f, 1.75f, 2.0f};',
        'toolbar geometry tests must cover 100/125/150/175/200% DPI', LAYOUT_TEST)
require('constexpr float widthsDip[] = {360.0f, 480.0f, 640.0f, 1280.0f};',
        'toolbar geometry tests must cover narrow and wide client widths', LAYOUT_TEST)
require('TestToolbarModeHeightAndWidthProfiles();',
        'toolbar geometry tests must assert each mode-specific row height and width', LAYOUT_TEST)

# Verify toolbar grouping decorations and divider parity between GDI and Direct2D.
decorations_fn = block(MAIN, 'void VisitToolbarDecorations(', 'void DrawToolbarDecorationsToGdi(')
gdi_decorations_fn = block(MAIN, 'void DrawToolbarDecorationsToGdi(', 'void DrawToolbarDecorationsD2D(')
d2d_decorations_fn = block(MAIN, 'void DrawToolbarDecorationsD2D(', 'void DrawToolbarBackground(')
require('VisitToolbarDecorations(', 'GDI toolbar decorations must share VisitToolbarDecorations', gdi_decorations_fn)
require('VisitToolbarDecorations(', 'Direct2D toolbar decorations must share VisitToolbarDecorations', d2d_decorations_fn)
require('DrawToolbarDecorationsToGdi(memDc, panelLeft, panelTop, controls);',
        'the snapshot must pass its projected controls to GDI decorations', MAIN)
require('ToolbarChildClientRect(leftControl, &leftRc, snapshotControls)',
        'snapshot divider geometry must accept projected HWNDs', decorations_fn)
require('spec.mode == fasticc::ToolbarLayoutMode::Normal ? &controls : nullptr',
        'Normal GDI snapshot must supply its HWND projection while controls are hidden', gdi_decorations_fn)
require('ToolbarChildClientRect(', 'toolbar decorations must derive from visible child HWND bounds', decorations_fn)
require('rightRc.left <= leftRc.right + minGapPx', 'toolbar dividers must guard minimum gap', decorations_fn)
require('std::abs((leftRc.top + leftRc.bottom) - (rightRc.top + rightRc.bottom)) > Ui(6)',
        'toolbar dividers must not span across wrapped rows', decorations_fn)
for decorated_mode in ('Normal', 'Collage', 'Split', 'Compare', 'PdfReading', 'PdfPageSelection',
                       'Sequence', 'Chroma', 'Compression', 'Redact', 'Crop'):
    require(f'fasticc::ToolbarLayoutMode::{decorated_mode}',
            f'VisitToolbarDecorations must explicitly handle {decorated_mode}', decorations_fn)
normal_decorations = block(decorations_fn, 'spec.mode == fasticc::ToolbarLayoutMode::Normal', '} else if')
for left, right in (('settingsButton_', 'sequenceButton_'), ('saveButton_', 'buttons_[0]'),
                    ('buttons_[1]', 'buttons_[2]'), ('buttons_[3]', 'operationsButton_')):
    require(f'paintDividerBetweenControls({left}, {right},',
            f'Normal toolbar must divide {left} and {right}', normal_decorations)

print('PASS: v2.1 toolbar census — 16 modes, 135 command routes, SVG glyphs, state visuals, row order, DPI/width geometry, GDI/D2D decorations')
