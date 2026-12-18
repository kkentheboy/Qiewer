#!/usr/bin/env python3
from pathlib import Path
import re

from viewer_app_source import read_viewer_app_main_body

ROOT = Path(__file__).resolve().parents[1]
MAIN = read_viewer_app_main_body(ROOT)
GATE_H = (ROOT / 'src/operation_gate.h').read_text(encoding='utf-8-sig')
GATE_CPP = (ROOT / 'src/operation_gate.cpp').read_text(encoding='utf-8-sig')
CMAKE = (ROOT / 'CMakeLists.txt').read_text(encoding='utf-8-sig')
SUITE = (ROOT / 'tools/run_contract_suite.py').read_text(encoding='utf-8-sig')

for token in (
    'class OperationGate', 'OperationGateState', 'OperationGateDecision',
    'CanMutateImage()', 'CanCommit()', 'CanReplaceSource()', 'CanNavigate()',
    'CanDelete()', 'CanEnterEdit()', 'CanStartExternalEdit()', 'CanStartAutoImageExport()',
    'CanPresentEditControls()'):
    assert token in GATE_H + GATE_CPP, token

# Native recycle is now a supported production capability.  Enabling the
# capability must not remove the shared destructive-operation safety boundary:
# shutdown, close drain, in-flight delete/Undo, and file-commit activity still
# belong to OperationGate rather than to individual input routes.
assert re.search(
    r'static\s+constexpr\s+bool\s+NativeRecycleAvailable\(\)\s+noexcept\s*\{\s*return\s+true;\s*\}',
    GATE_H,
    re.S,
), 'NativeRecycleAvailable must advertise the standard Windows capability'
for token in (
    'if (state_.shuttingDown)', 'if (state_.closeDrainPending)',
    'if (state_.deleteBusy)', 'if (state_.deletedUndoBusy)',
    'if (state_.fileCommitBusy)',
):
    assert token in GATE_CPP, f'OperationGate source-removal safety lost: {token}'

assert '#include "operation_gate.h"' in MAIN
assert 'BuildOperationGateState() const' in MAIN
assert 'CurrentOperationGate() const' in MAIN
assert 'OperationGateReason(' in MAIN


def block(start: str, end: str) -> str:
    a = MAIN.index(start)
    b = MAIN.index(end, a)
    return MAIN[a:b]

# Every migrated command path must ask the same authority rather than copying
# its own busy/source/workspace expression.
assert '.CanReplaceSource()' in block('bool CanReplaceCurrentSource(', 'bool PrepareActiveWorkspaceForWindowClose(')
assert '.CanCommit()' in block('bool QueueEditCommit(', 'bool QueueRecipeSave(')
assert '.CanCommit()' in block('bool SaveCurrentEdits(', 'void ReapCompareUpgradeThreads(')
assert '.CanNavigate()' in block('void Navigate(int direction)', 'void NavigateToBoundaryImage(')
assert '.CanNavigate()' in block('void NavigateTo(size_t index,', 'void NavigateSingleComparePane(')
assert '.CanDelete()' in block('bool DeletePhotoAsset(', 'void HandleDeletePhotoReady(')
assert '.CanEnterEdit()' in block('bool EnterEditWorkspace(bool quickOverlay = false)', 'void HandleEditWorkspacePrepareTerminal(')
assert '.CanStartExternalEdit()' in block('void EditCurrentImage(bool)', 'void HandleExternalEditReturn(')
assert '.CanStartAutoImageExport()' in block('bool StartAutoImageExport(', 'void EditCurrentImage(bool)')
assert '.CanStartAutoImageExport()' in block('void ShowImageContextMenu(', 'void ToggleFullscreen()')
assert '.CanStartAutoImageExport()' in block('void ShowComparePaneContextMenu(', 'void DeleteCompareContextPane()')
shared_thumb_menu = block('bool ShowThumbnailBrowserContextMenu(', 'bool ShowNormalThumbnailBrowserContextMenu(')
assert '.CanStartAutoImageExport()' in shared_thumb_menu
assert 'ShowThumbnailBrowserContextMenu(' in block('bool ShowNormalThumbnailBrowserContextMenu(', 'void UpdateNormalThumbnailBrowserHover(')
assert 'ShowThumbnailBrowserContextMenu(' in block('bool ShowCompareThumbnailBrowserContextMenu(', 'void UpdateCompareThumbnailBrowserHover(')
assert '.CanMutateImage()' in block('void RotateCurrent(bool clockwise)', 'void FlipCurrent(bool horizontal)')
assert '.CanMutateImage()' in block('void FlipCurrent(bool horizontal)', 'void EnterChromaMode()')
assert '.CanMutateImage()' in block('void EnterChromaMode()', 'void FinishChromaMode(')
assert '.CanMutateImage()' in block('void InvertCurrentImage()', 'void ApplyDetectedEditors(')

# Toolbar state and command paths intentionally share one gate snapshot. The
# presentation-only edit decision is also owned by OperationGate so the old
# no-flash behavior is explicit policy, not another copied busy expression.
toolbar = block('fasticc::ToolbarPresentationSpec BuildToolbarPresentationSpec()', 'void UpdateSequencePositionControls(') if 'fasticc::ToolbarPresentationSpec BuildToolbarPresentationSpec()' in MAIN else block('void UpdateToolbarState()', 'void UpdateSequencePositionControls(')
for token in ('CurrentOperationGate()', 'CanMutateImage()', 'CanCommit()', 'CanNavigate()'):
    assert token in toolbar, token

# These old compound gates must not return inside the migrated command blocks.
delete = block('bool DeletePhotoAsset(', 'void HandleDeletePhotoReady(')
assert 'deletePhotoBusy_ || deletedAssetUndoBusy_ || compression_.busy' not in delete
external = block('void EditCurrentImage(bool)', 'void HandleExternalEditReturn(')
assert 'compression_.busy || imageLoad_.IsForegroundActive()' not in external
replace = block('bool CanReplaceCurrentSource(', 'bool PrepareActiveWorkspaceForWindowClose(')
assert 'if (clipboardPasteBusy_)' not in replace


# Bypass-audit closure: input/UI routes that previously retained private busy
# expressions must delegate to the same gate as execution.
if 'case VK_DELETE:' in MAIN:
    keyboard = block('case VK_DELETE:', 'case VK_ESCAPE:')
    assert 'CurrentOperationGate().CanDelete().allowed' in keyboard
    for retired in ('recipeSave_.PendingCount()', 'activeFileCommitCount_', 'imageLoad_.IsForegroundActive()', 'folderBrowse_.FolderRefreshInProgress()'):
        assert retired not in keyboard, retired
else:
    assert 'CurrentOperationGate().CanDelete().allowed' in MAIN
    assert 'ResolveDeleteTarget' in MAIN

toolbar_start = 'fasticc::ToolbarPresentationSpec BuildToolbarPresentationSpec()' if 'fasticc::ToolbarPresentationSpec BuildToolbarPresentationSpec()' in MAIN else 'void UpdateToolbarState()'
toolbar = block(toolbar_start, 'void UpdateSequencePositionControls(')
assert 'canPresentMutation = operationGate.CanPresentEditControls().allowed' in toolbar
assert 'operationGate.CanEnterEdit().allowed' in toolbar
assert 'structuredEdit =' not in toolbar

enter_edit = block('bool EnterEditWorkspace(bool quickOverlay = false)', 'void HandleEditWorkspacePrepareTerminal(')
assert enter_edit.index('CurrentOperationGate().CanEnterEdit()') < enter_edit.index('EnterPsdQuickEdit()')
assert enter_edit.index('CurrentOperationGate().CanEnterEdit()') < enter_edit.index('EnterAiElementEdit()')
assert 'structuredDocument' in enter_edit

assert 'closeDrainPending' in GATE_H + GATE_CPP + MAIN
assert 'CloseDrainPending' in GATE_H + GATE_CPP + MAIN

# Permanent reachability. A future feature cannot silently remove the gate test
# or make it documentation-only.
assert 'src/operation_gate.cpp' in CMAKE
assert 'QiewerOperationGateTests' in CMAKE
assert 'test_operation_gate_authority_contract.py' in SUITE and 'QiewerArchitectureContracts' in CMAKE

print('PASS: OperationGate authority contract')
