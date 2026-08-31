#!/usr/bin/env python3
from pathlib import Path
import re
from contract_effective_sources import read_effective_installer

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / 'src/main.cpp').read_text(encoding='utf-8-sig')
SETTINGS = (ROOT / 'src/settings.cpp').read_text(encoding='utf-8-sig')
ISS = read_effective_installer(ROOT)
POLICY = (ROOT / 'src/image_format_policy.cpp').read_text(encoding='utf-8-sig')
PREVIEW = (ROOT / 'external/QiewerAdvancedPreview/preview/src/preview_probe.cpp').read_text(encoding='utf-8-sig')


def body(signature: str, next_signature: str) -> str:
    start = MAIN.index(signature)
    end = MAIN.index(next_signature, start + len(signature))
    return MAIN[start:end]

# 1. Filename cards adapt one/two/three-line font sizes, center the visible
# label in both axes, and compact only overlong three-line labels.
thumb = body('D2D1_RECT_F ThumbnailCardImageRect(', 'void ClearThumbnailFilenameTooltip()')
assert 'const float filenameBand = UiF(38.0f);' in thumb
assert 'BuildThreeLineThumbnailLabel' in thumb
assert 'MeasureThumbnailLabelLineCount' in thumb
assert 'const float oneLineFontSize = 12.0f * dpiScale;' in thumb
assert 'const float twoLineFontSize = 10.5f * dpiScale;' in thumb
assert 'const float threeLineFontSize = 9.0f * dpiScale;' in thumb
assert 'DWRITE_TEXT_ALIGNMENT_CENTER' in thumb
assert 'DWRITE_PARAGRAPH_ALIGNMENT_CENTER' in thumb
assert 'metrics.lineCount <= 3u' in thumb
assert 'constexpr wchar_t kMiddleDots[] = L"......";' in thumb
assert 'line1 = label.substr(0u, firstLength)' in thumb
assert 'line3 = label.substr(thirdStart)' in thumb

# 2. Gesture distance is exactly 20% shorter than the old 40% / 96 DIP rule.
gesture = body('bool RightCompareGestureCommitReady(', 'void SetRightCompareGesturePreview(')
assert 'Ui(77)' in gesture and 'width * 0.32' in gesture
assert '视口宽度 32%' in SETTINGS
assert 'if (dx <= deadZone) return false;' in MAIN
assert 'x - temporaryGroupRightStart_.x >= threshold;' in gesture

# 3. Right-gesture Compare uses same-family direct population first; an empty
# pane remains the implicit thumbnail-browser fallback only when there is no match.
entry = body('bool EnterEmptyCompareFromGesture(', 'void CommitEdgeCompareDrop(')
prepared = body('void ApplyPreparedRightCompareCandidateIfPossible(', 'void HandleRightCompareCandidateReady(')
assert 'PrepareRightCompareCandidateAsync(originalPath)' in entry
assert 'ApplyPreparedRightCompareCandidateIfPossible(originalPath)' in entry
assert 'ActivatePrefixCompareRule(originalPath);' in prepared
assert 'StartCompareLoadForRole(' in prepared
assert 'CompareRole::Compare1' in prepared
assert 'rightCompareCandidatePending_' in MAIN
assert 'QueryFileIdentity(' not in entry
assert 'compareSession_.ConfigureLayout(' in entry
assert 'BuildCompareLayoutRoles(CompareLayout::TwoVertical)' in entry

# 4. Every extension already advertised through OpenWith has the explicit verb,
# plus PDF/TGA/DDS which are currently browse/open formats outside that set.
openwith = set(re.findall(r'Software\\Classes\\(\.[A-Za-z0-9]+)\\OpenWithProgids', ISS, re.I))
verbs = set(re.findall(r'SystemFileAssociations\\(\.[A-Za-z0-9]+)\\shell\\QiewerOpen', ISS, re.I))
assert not (openwith - verbs), sorted(openwith - verbs)
for ext in ('.pdf', '.tga', '.dds', '.fbx', '.obj', '.stl', '.glb', '.gltf',
            '.hdr', '.exr', '.pic', '.psd', '.psb', '.ai', '.svg'):
    assert ext in verbs, ext
for ext in re.findall(r'L"(\.[A-Za-z0-9]+)"', POLICY):
    assert ext.lower() in verbs, ext
assert 'ValueData: "用 Qiewer 打开"' in ISS
assert '""{app}\\{#MyAppExeName}"" ""%1"""' in ISS

# 5. Ordinary Edit entry is immediate and proxy preparation is optional; exit
# restores the retained frame and must not call LoadCurrent or wait on toolbar.
edit = body('void ClearEditBrowseFrameSnapshot()', 'void UndoEditSessionState()')
assert 'CaptureEditBrowseFrameSnapshot(currentImageMatchesSource_);' in edit
assert 'editWorkspaceRuntime_.BeginWorkspace(' in edit
assert 'SetToolbarAutoHideStateImmediate(true, false);' in edit
assert 'if (maxEdge <= 2048u) return true;' in edit
assert 'BuildPreviewProxy(' in edit
assert 'ConvertSrgbPixelsForMonitor(' in edit
assert 'loadStatusOverlayText_ = L"正在准备编辑工作区…"' not in edit
assert 'TryCommitPreparedEditWorkspace' not in MAIN
assert 'pendingEditWorkspacePrepared_' not in MAIN
leave = body('void LeaveEditWorkspaceNow()', 'void BeginEditWorkspaceExitAnimation()')
assert 'RestoreEditBrowseFrameForExit' in leave
assert 'if (reloadAfterExit || !browseFrameRestored)' in leave
assert 'LoadCurrent();' in leave
exit_tick = body('if (editWorkspaceExitVisualActive_) {', 'if (normalThumbnailBrowserState_.visible')
assert 'if (railFinished)' in exit_tick
assert 'bottomFinished' not in exit_tick
assert 'SetToolbarAutoHideStateImmediate(true, false);' in exit_tick
ready = body('void HandleRecipeSaveReady(', 'bool CurrentSaveCanOverwrite(')
assert 'CaptureEditBrowseFrameSnapshot(true);' in ready
assert 'editBrowseReloadAfterExit_ = true;' in ready

print('PASS: Qiewer 4.5.125 thumbnail / compare / shell / fast-edit contract')
