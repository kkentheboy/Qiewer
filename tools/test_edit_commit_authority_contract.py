#!/usr/bin/env python3
from pathlib import Path
import re

from viewer_app_source import read_viewer_app_main_body

ROOT = Path(__file__).resolve().parents[1]
MAIN = read_viewer_app_main_body(ROOT)
COORD_H = (ROOT / 'src/edit_commit_coordinator.h').read_text(encoding='utf-8-sig')
RUNTIME_H = (ROOT / 'src/edit_workspace_runtime.h').read_text(encoding='utf-8-sig')
RECIPE_H = (ROOT / 'src/recipe_save_runtime.h').read_text(encoding='utf-8-sig')
CMAKE = (ROOT / 'CMakeLists.txt').read_text(encoding='utf-8-sig')
SUITE = (ROOT / 'tools/run_contract_suite.py').read_text(encoding='utf-8-sig')

for token in (
    'enum class EditCommitWriteMode', 'enum class EditCommitExitPolicy',
    'enum class EditCommitUndoPolicy', 'enum class EditCommitOverwriteRule',
    'enum class EditCommitPresentation', 'enum class EditCommitPostActionKind',
    'struct EditCommitRequest', 'struct SourceRevisionToken', 'class EditCommitCoordinator'):
    assert token in COORD_H, token

# Migration-1 routes may not rebuild save semantics from bool soup/side channels.
for retired in ('QueueEditSessionSave(', 'RequestExitAfterSave', 'CancelExitAfterSave',
                'ConsumeExitAfterSave', 'exitAfterSave_', 'QuickEditCommitTransaction',
                'promoteEditSessionSaveUndoBoundary', 'markEditSessionSavedOnSuccess'):
    assert retired not in MAIN + RUNTIME_H + RECIPE_H, retired

assert 'QueueInteractiveEditorSave(fasticc::EditCommitRequest::InteractiveSave())' in MAIN
assert 'QueueEditCommit(fasticc::EditCommitRequest::InteractiveSave())' not in MAIN
interactive_save = MAIN[MAIN.index('bool QueueInteractiveEditorSave('):MAIN.index('bool PromptAndQueueEditSaveCopy()')]
for token in ('ChooseSaveWriteMode(true, source)', 'SaveWriteChoice::Cancel', 'PromptSaveCopyOptions(', 'EditCommitUndoPolicy::None', 'stillCurrent()', 'QueueEditCommit(request)'):
    assert token in interactive_save, token
save_copy_prompt = MAIN[MAIN.index('bool PromptAndQueueEditSaveCopy()'):MAIN.index('MakeSessionSaveCommitRequest')]
assert 'fasticc::EditCommitRequest::SaveCopy()' in save_copy_prompt
assert 'request.copyOptions = copyOptions;' in save_copy_prompt
assert 'QueueEditCommit(request)' in save_copy_prompt
assert 'QueueInteractiveEditorSave(fasticc::EditCommitRequest::OneShotOverwrite())' in MAIN
assert 'QueueEditCommit(fasticc::EditCommitRequest::OneShotOverwrite())' not in MAIN
assert 'result->editCommitRequest = request;' in MAIN
assert 'result->editCommitId = ticket.id;' in MAIN
assert 'editCommitCoordinator_.Matches(' in MAIN
assert 'editCommitCoordinator_.MarkDiskUndoBoundaryInstalled();' in MAIN
assert 'commitRequest.exitPolicy == fasticc::EditCommitExitPolicy::ExitOnSuccess' in MAIN
assert 'commitRequest.undoPolicy == fasticc::EditCommitUndoPolicy::InstallDiskBoundary' in MAIN

# Revision 021 removes ad-hoc save-completion globals entirely.
pending = set(re.findall(r'\b(pending[A-Za-z0-9_]*AfterSave[A-Za-z0-9_]*)\b', MAIN))
assert not pending, pending
assert 'struct ViewerSaveRequest' in COORD_H
assert 'class CommitPostActionAuthority' in COORD_H
assert 'ExecutePostCommitActionIfCurrent(' in MAIN
assert 'SourceRevisionToken sourceToken{};' in RECIPE_H
assert 'struct RecipeSavePostActionRegistration' in RECIPE_H
assert 'AttachPostActionToLatest(' in RECIPE_H
assert 'TakePostAction(' in RECIPE_H


# Close-after-background-save is also a structured post-commit action. The old
# closeAfterPendingSaves_ side channel must not return.
assert 'closeAfterPendingSaves_' not in MAIN
assert 'ArmDrainPostAction(' in RECIPE_H
assert 'TakeDrainPostActionIfDrained(' in RECIPE_H
assert 'HasDrainPostAction()' in RECIPE_H
assert 'EditCommitPostActionKind::CloseWindow' in MAIN

# The authority itself and its unit/static tests must be centrally reachable.
assert 'src/edit_commit_coordinator.cpp' in CMAKE
assert 'QiewerEditCommitCoordinatorTests' in CMAKE
assert 'test_edit_commit_authority_contract.py' in SUITE and 'QiewerArchitectureContracts' in CMAKE

print('PASS: Edit commit authority contract')
