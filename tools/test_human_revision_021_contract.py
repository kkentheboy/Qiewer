#!/usr/bin/env python3
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / 'src/main.cpp').read_text(encoding='utf-8-sig')
COORD = (ROOT / 'src/edit_commit_coordinator.h').read_text(encoding='utf-8-sig')
RECIPE = (ROOT / 'src/recipe_save_runtime.h').read_text(encoding='utf-8-sig')
CMAKE = (ROOT / 'CMakeLists.txt').read_text(encoding='utf-8-sig')

# One canonical source token now anchors every RecipeSave submission.
assert 'bool MatchesSubmission(' in COORD
assert 'bool MatchesFile(' in COORD
assert 'SourceRevisionToken sourceToken{};' in RECIPE
assert 'struct RecipeSavePostActionRegistration' in RECIPE
assert 'AttachPostActionToLatest(' in RECIPE
assert 'TakePostAction(' in RECIPE
assert 'pendingPostActions_' in RECIPE
assert 'result->sourceToken.sourcePath = source;' in MAIN
assert 'result->sourceToken.sourceIdentity = sourceFileIdentity;' in MAIN
assert 'result->sourceToken.submissionGeneration = authority.generation;' in MAIN
assert 'result.sourceToken.MatchesSubmission(' in MAIN
assert 'result.sourceToken.MatchesFile(' in MAIN

# No ad-hoc save-completion path globals remain for external edit or deletion.
for retired in ('pendingExternalEditAfterSavePath_', 'pendingDeleteAfterSavePath_'):
    assert retired not in MAIN, retired
assert not re.search(r'\bpending[A-Za-z0-9_]*AfterSave[A-Za-z0-9_]*\b', MAIN)

# Normal-view Save owns a typed post-action request instead of setting globals after queuing.
assert 'struct ViewerSaveRequest' in COORD
assert 'EditCommitPostAction postAction{};' in COORD
assert 'CommitPostActionAuthority' in COORD
assert 'ExecutePostCommitActionIfCurrent(' in MAIN
assert 'recipeSave_.AttachPostActionToLatest(' in MAIN
assert 'recipeSave_.TakePostAction(' in MAIN
assert 'EditCommitPostActionKind::OpenExternalEditor' in MAIN
assert 'EditCommitPostActionKind::DeleteSource' in MAIN
assert 'MakePostCommitAction(' in MAIN
assert 'QueueRecipeSave(\n                notifyUser, overwriteRequested, expectedSourceIdentity, request.postAction, copyOptions)' in MAIN.replace('\r\n', '\n')

# Save completion is token + authority gated before any follow-up can fire.
normalized = MAIN.replace('\r\n', '\n')
post = normalized[normalized.index('void ExecutePostCommitActionIfCurrent('):]
assert 'postCommitActionAuthority_.Matches(authority)' in post
assert 'sourceToken.MatchesSubmission(generation, revision, source)' in post
assert 'postCommitActionAuthority_.Complete(authority);' in post

# Failure invalidates its structured follow-up instead of leaving a dangling action.
failed = normalized[normalized.index('if (!saved) {', normalized.index('void HandleRecipeSaveReady')):]
assert 'postCommitActionAuthority_.Matches(postAction->authority)' in failed
assert 'postCommitActionAuthority_.Cancel();' in failed

# Later physical-publication migrations may change rotation/compression internals;
# Revision 021 only requires the typed follow-up authority above to remain intact.

assert 'test_human_revision_021_contract.py' in CMAKE
print('PASS: Human Revision 021 contract')
