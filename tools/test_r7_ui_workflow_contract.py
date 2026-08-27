#!/usr/bin/env python3
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / 'src' / 'main.cpp').read_text(encoding='utf-8')
SETTINGS = (ROOT / 'src' / 'settings.cpp').read_text(encoding='utf-8')
COMPRESS = (ROOT / 'src' / 'custom_compression_ui.cpp').read_text(encoding='utf-8')
RECIPE_H = (ROOT / 'src' / 'edit_recipe.h').read_text(encoding='utf-8')
RECIPE_CPP = (ROOT / 'src' / 'edit_recipe.cpp').read_text(encoding='utf-8')
SPLIT = (ROOT / 'src' / 'split_ui.inc').read_text(encoding='utf-8')
fail=[]

def need(ok,msg):
    if not ok: fail.append(msg)

def body(start,end,src=MAIN):
    a=src.find(start)
    if a<0: return ''
    b=src.find(end,a+len(start))
    return src[a:] if b<0 else src[a:b]

# Unified metadata punctuation/aspect.
normal=body('void DrawCurrentImageInfo', 'void Paint()')
need('FormatAspectRatio(' in normal and 'DisplayFormatName(path)' in normal and 'L" — "' in normal,
     'browse metadata is not unified to aspect/format/em-dash')
need('L" · "' not in normal, 'browse metadata still uses middle dots')
need('FormatDisplayAspectRatio(state->sourceWidth, state->sourceHeight)' in COMPRESS and 'FormatDisplayFileSize(state->sourceBytes)' in COMPRESS and 'L" — "' in COMPRESS,
     'compression source facts do not reuse shared aspect/size/em-dash presentation')

# PS-style compact crop preset dropdown and dimension inputs.
for token in ('kButtonCropAspectMenu', 'kEditCropWidth', 'kButtonCropAspectLock', 'kEditCropHeight', 'kButtonCropScaleUnit'):
    need(token in MAIN, f'missing compact crop control: {token}')
layout=body('place(cropAspectButton_', 'place(customCropConfirmButton_')
need('cropAspectButton_' in layout and 'cropPixelWidthEdit_' in layout and 'cropAspectLockButton_' in layout and 'cropPixelHeightEdit_' in layout,
     'compact crop ratio and dimension controls missing in toolbar layout')
need('Rotate' in body('enum class CropDragMode', 'struct', MAIN) or 'CropDragMode::Rotate' in MAIN,
     'crop rotation drag mode missing')
need('15.0f' in body('void UpdateCropDrag', 'void EndCropDrag') and 'shiftHeld' in body('void UpdateCropDrag', 'void EndCropDrag') and 'VK_SHIFT' in MAIN,
     'crop rotation Shift 15-degree snap missing')
need('cropRotationDegrees' in RECIPE_H and 'cropRotationDegrees' in RECIPE_CPP,
     'crop rotation is not carried into destructive crop execution')

# Flip animation is visual/nonblocking.
need('kFlipVisualDurationMs = 145' in MAIN and 'StartFlipVisualAnimation' in MAIN and 'FlipVisualScale' in MAIN,
     'flip animation contract missing')

# Chroma hierarchy/labels.
for text in ('L"整图"', 'L"区域"', 'L"移除"', 'L"恢复"', 'L"撤销"', 'L"应用"'):
    need(text in MAIN, f'chroma UI text missing: {text}')
confirm=body('const bool confirmAction =', 'const bool dangerAction')
need('kButtonChromaFinish' in confirm and 'kButtonChromaApplySample' not in confirm,
     'Chroma Apply must not share the solid primary confirmation styling')

# Compression summary and validation/sync.
summary=body('void DrawCompressionSummary', 'void DrawModeGuidanceOverlay')
need('L" → "' in summary and 'sizeChange' not in summary, 'compression result is not concise old→new')
need('constexpr UINT kSyncDimensions' in COMPRESS and 'SyncDimensions(*state)' in COMPRESS,
     'custom compression sync control missing')
need('maximumBytes >= state->sourceBytes' in COMPRESS and '体积上限必须小于原文件' in COMPRESS,
     'custom compression source-size cap validation missing')

# Settings tabs/help/scroll behavior.
for heading in ('浏览','编辑','裁剪缩放','对比','OCR','压缩','快捷键'):
    need(f'L"{heading}"' in SETTINGS, f'help mode heading missing: {heading}')
scroll=body('void ScrollSettingsTo', 'void EnsureSettingsControlVisible', SETTINGS)
need('WM_SETREDRAW' in scroll and 'LayoutSettingsControls(state, false)' in scroll and
     'RedrawWindow' in scroll and 'RDW_NOERASE' in scroll and 'RDW_ERASE' not in scroll,
     'settings scrolling still repaints/rebuilds children on every wheel tick')
need('NULL_PEN' in SETTINGS, 'settings top tabs still paint an outer outline')

# Context hints + family navigation.
need('Ctrl + ←/→ — 上一张原图组 / 下一张原图组' in MAIN, 'compare family shortcut hint missing')
guidance=body('void DrawModeGuidanceOverlay', 'void DrawCenteredStatusOverlay')
need('FindAdjacentCompareFamilyBasePath' in MAIN and 'NavigateCompareFamily' in MAIN and
     'FindPrefixCompareCandidateForPath' in MAIN, 'compare whole-family navigation missing')
key_body=body('void HandleKey(WPARAM key)', 'void ToggleBlackWhitePreview()')
need('workspaceMode_ == WorkspaceMode::Compare && control' in MAIN and 'NavigateCompareFamily(key == VK_LEFT ? -1 : 1);' in MAIN,
     'Ctrl+arrow is not wired to family navigation')

# OCR uses a stable image-left/content-right workspace and follows resize.
need('RECT OcrWorkspaceImageRect() const' in MAIN and
     'RECT OcrWorkspacePanelRect() const' in MAIN and
     'ocrOverlay_.BeginWorkspace(' in MAIN and
     'ocrOverlay_.UsesSplitWorkspace() ? OcrWorkspacePanelRect() : OverlaySafeViewportRect()' in MAIN,
     'OCR split workspace geometry or resize integration is missing')

# Split completion workflow.
need('删除并跳转' in SPLIT and '保留' in SPLIT and 'MovePathToRecycleBin' in SPLIT and 'OpenPath(firstOutput)' in SPLIT,
     'split completion direct delete/jump choice missing')


if fail:
    print('R7 UI WORKFLOW CONTRACT FAILED')
    for f in fail: print('-',f)
    sys.exit(1)
print('R7 UI WORKFLOW CONTRACT PASS')
