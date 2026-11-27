#!/usr/bin/env python3
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / 'src/main.cpp').read_text(encoding='utf-8-sig')
EDIT_INC = (ROOT / 'src/viewer_app_edit.inc').read_text(encoding='utf-8-sig')

# Save / Ctrl+S / exit-dialog Save converge on the same preset.
assert MAIN.count('QueueEditCommit(fasticc::EditCommitRequest::InteractiveSave())') >= 3
save_copy_prompt = MAIN[MAIN.index('bool PromptAndQueueEditSaveCopy()'):MAIN.index('MakeSessionSaveCommitRequest')]
assert 'fasticc::EditCommitRequest::SaveCopy()' in save_copy_prompt
assert 'QueueEditCommit(request)' in save_copy_prompt
assert 'QueueEditCommit(fasticc::EditCommitRequest::OneShotOverwrite())' in MAIN

# Successful overwrite commit owns one disk boundary then exits only for exact submitted state.
assert 'InstallDiskCommitUndoBoundary(' in MAIN
assert 'editCommitCoordinator_.MarkDiskUndoBoundaryInstalled();' in MAIN
assert 'editWorkspaceRuntime_.Session().Revision() == result->recipeRevision' in MAIN
assert '!editWorkspaceRuntime_.Session().HasUnsavedChanges()' in MAIN
assert 'BeginEditWorkspaceExitAnimation();' in MAIN
assert 'editCommitCoordinator_.ShouldRunUndoAfterWorkspaceExit()' in MAIN
assert 'UndoLastEdit();' in MAIN

# Unsafe normal Save must not silently degrade to Save Copy.
queue_start = MAIN.index('bool QueueEditCommit(')
queue_end = MAIN.index('bool QueueRecipeSave(', queue_start)
queue = MAIN[queue_start:queue_end]
assert 'EditCommitOverwriteRule::RequireSafeOverwrite' in queue
assert 'CurrentSaveOverwriteBlockReason' in queue

# Presentation barrier: no editor D2D chrome or native controls before ready.
assert 'void BeginEditWorkspacePresentationBarrier()' in MAIN
assert 'void CommitEditWorkspacePresentationBarrier()' in MAIN
assert 'editWorkspacePresentationReady_ = false;' in MAIN
assert 'editWorkspacePresentationReady_ = true;' in MAIN
assert 'WM_SETREDRAW' in MAIN and 'RDW_ALLCHILDREN' in MAIN
assert '!editWorkspacePresentationReady_' in MAIN[MAIN.index('void DrawEditorWorkspaceChrome()'):MAIN.index('void DrawToolbarSnapshotBitmap', MAIN.index('void DrawEditorWorkspaceChrome()'))]
assert 'const bool presentationReady = editWorkspacePresentationReady_;' in MAIN
assert 'const bool railVisible = presentationReady' in MAIN
assert 'const bool fits = railVisible && actionY >= railY;' in MAIN
assert 'show(control, fits);' in MAIN
assert 'BeginEditWorkspacePresentationBarrier();' in MAIN
assert 'CommitEditWorkspacePresentationBarrier();' in MAIN

# 017 Local live field remains protected.
assert 'fullResolutionViewInteractionRevision_' in MAIN

print('PASS: Human Revision 020 contract')
