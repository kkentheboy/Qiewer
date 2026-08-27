#!/usr/bin/env python3
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / 'src/main.cpp').read_text(encoding='utf-8')
SETTINGS = (ROOT / 'src/settings.cpp').read_text(encoding='utf-8')
COMPRESS = (ROOT / 'src/custom_compression_ui.cpp').read_text(encoding='utf-8')
FORMAT = (ROOT / 'src/ui_display_format.h').read_text(encoding='utf-8')
SPLIT = (ROOT / 'src/split_ui.inc').read_text(encoding='utf-8')
RECIPE_H = (ROOT / 'src/edit_recipe.h').read_text(encoding='utf-8')
RECIPE_CPP = (ROOT / 'src/edit_recipe.cpp').read_text(encoding='utf-8')
fail=[]

def need(ok,msg):
    if not ok: fail.append(msg)

def block(src,start,end):
    a=src.find(start)
    if a<0: return ''
    b=src.find(end,a+len(start))
    return src[a:] if b<0 else src[a:b]

# One formatter owns user-visible aspect/file-size rules.
need('FormatDisplayAspectRatio' in FORMAT and 'FormatDisplayFileSize' in FORMAT,
     'shared display formatter missing')
need('return fasticc::FormatDisplayAspectRatio(width, height);' in MAIN and
     'return fasticc::FormatDisplayFileSize(bytes);' in MAIN,
     'browser metadata is not delegated to shared formatter')
need('FormatDisplayAspectRatio(state->sourceWidth, state->sourceHeight)' in COMPRESS and
     'FormatDisplayFileSize(state->sourceBytes)' in COMPRESS,
     'custom compression does not use shared formatter')
need('std::wstring FormatAspectRatio(UINT width, UINT height)' not in COMPRESS and
     'FormatFileSizeCompact' not in COMPRESS,
     'custom compression still has duplicate formatter logic')

# Sync is explicit: typing/focus changes never silently alter the other field.
need('dimensionAutoFillArmed' not in COMPRESS and 'TryAutoFillOtherDimension' not in COMPRESS,
     'implicit dimension auto-fill survived')
need('id == kSyncDimensions && notification == BN_CLICKED' in COMPRESS and
     'SyncDimensions(*state);' in COMPRESS,
     'explicit width/height sync button is not wired')
need('请点击 ↔ 按原图比例同步另一项' in COMPRESS,
     'single-dimension validation does not explain explicit sync')

# Settings scrolling: reposition children without per-control repaint, repaint once.
layout=block(SETTINGS, 'void LayoutSettingsControls', 'void UpdateHelpNavigationFromScroll')
scroll=block(SETTINGS, 'void ScrollSettingsTo', 'HWND AddControl')
need('SWP_NOREDRAW' in layout and 'redrawChildren' in layout,
     'settings child layout cannot suppress redraw')
need('UpdateSettingsScrollInfo(state, false);' in scroll and
     'LayoutSettingsControls(state, false);' in scroll and
     'RDW_NOERASE' in scroll and 'RDW_ERASE' not in scroll,
     'settings scroll still repaints each child or erases the whole page')

# Split delete+open is atomic from the user perspective: deletion failure means no jump.
post=block(SPLIT, 'if (action == kSplitDeleteAndJump && !firstOutput.empty())', 'ShowToast(L"切割结果已保存到原文件夹')
need('if (!recycled)' in post and '不自动跳转' in post,
     'split failure path does not explain that current image is retained')
recycle_fail=block(post, 'if (!recycled)', '}\n            InvalidateCachedPath')
need('OpenPath(firstOutput)' not in recycle_fail,
     'split still opens output when source deletion failed')

# R7 requested features must remain present together.
normal=block(MAIN, 'void DrawCurrentImageInfo', 'void Paint()')
need('L" — "' in normal and 'L" · "' not in normal and 'FormatAspectRatio' in normal,
     'browser metadata punctuation/aspect regressed')
need('Ctrl + ←/→ — 上一张原图组 / 下一张原图组' in MAIN and 'NavigateCompareFamily' in MAIN,
     'compare whole-family navigation/hint missing')
family_nav=block(MAIN, 'std::optional<std::wstring> FindAdjacentCompareFamilyBasePath', 'void NavigateCompareFamily')
need('CompareRoleNewestFilePath(CompareRole::Original)' in family_nav,
     'rapid Ctrl+arrow navigation still starts from the stale displayed family instead of the latest pending family')
need('cropRotationDegrees' in RECIPE_H and 'cropRotationDegrees' in RECIPE_CPP and
     'CropDragMode::Rotate' in MAIN,
     'free-angle crop rotation path missing')
need('kFlipVisualDurationMs = 145' in MAIN and 'StartFlipVisualAnimation' in MAIN,
     'nonblocking flip visual feedback missing')
need('OcrWorkspaceImageRect()' in MAIN and 'OcrWorkspacePanelRect()' in MAIN and
     'BeginWorkspace(' in MAIN,
     'OCR split reading workspace is missing')


if fail:
    print('R7.1 COMPLETION AUDIT FAILED')
    for item in fail: print('-', item)
    sys.exit(1)
print('R7.1 COMPLETION AUDIT PASS')
