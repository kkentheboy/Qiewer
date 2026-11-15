#!/usr/bin/env python3
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / 'src/main.cpp').read_text(encoding='utf-8-sig').replace('\r\n', '\n')
COMP_H = (ROOT / 'src/compression_runtime.h').read_text(encoding='utf-8-sig')
RECIPE_H = (ROOT / 'src/recipe_save_runtime.h').read_text(encoding='utf-8-sig')
TX_H = (ROOT / 'src/file_commit_transaction.h').read_text(encoding='utf-8-sig')
CMAKE = (ROOT / 'CMakeLists.txt').read_text(encoding='utf-8-sig')

assert 'FileCommitTransaction::ReplaceSource(' in MAIN
assert 'FileCommitTransaction::PublishNew(' in MAIN
assert 'FileCommitTransaction::CreateUndoCheckpoint(' in MAIN
assert 'FileCommitTransaction::DeleteUndoCheckpoint(' in MAIN

# Compression keeps transform/UI ownership but no longer invents a parallel file identity type.
assert 'FileIdentityRecord sourceIdentity{};' in COMP_H
assert 'CompressionSourceIdentity' not in COMP_H + MAIN + RECIPE_H

# Rotation shares the canonical Session and file-commit owners; legacy
# toolbar rotation no longer keeps a competing navigation/commit token.
rotation = MAIN[MAIN.index('void RotateCurrent('):MAIN.index('void FlipCurrent(')]
assert 'EnsureQuickRasterEditSession()' in rotation
assert 'editWorkspaceRuntime_.Session().Checkpoint(' in rotation
assert 'ReplaceOriginalFile(' not in rotation
assert 'TryStageAndCommitLosslessJpegRotation(' in MAIN
assert 'fasticc::RotateJpegLosslesslyQuarterTurns(' in MAIN
assert 'struct ToolbarRotationAutoSaveState' not in MAIN
assert 'toolbarRotationAutoSave_' not in MAIN

# Compression final publication and source recycle are identity guarded.
commit = MAIN[MAIN.index('void CommitCompressionResult(bool createCopy)'):
              MAIN.index('std::shared_ptr<DecodedImage> BuildInvertedImage(')]
assert 'const FileIdentityRecord expectedSourceIdentity = compression_.sourceIdentity;' in commit
assert 'CreateUndoBackup(' in commit
assert 'FileCommitTransaction::PublishNew(' in commit
assert 'ReplaceOriginalFile(' in commit
assert 'SameFileIdentity(backupIdentity, QueryFileIdentity(source))' in commit
assert 'InstallDiskCommitUndoBoundary(' in commit
assert 'compression_.stagedIdentity' in commit
assert '!createCopy && CompressionSaveRequestsRecycle(source, finalPath)' in commit
recycle_policy = MAIN[MAIN.index('bool CompressionSaveRequestsRecycle('):
                      MAIN.index('struct CompressionSavePresentation')]
assert '!SamePath(source, target) && settings_.replaceSourceAfterFormatChange' in recycle_policy
assert 'if (createCopy || !replaceSourceAfterFormatChange)' in commit
assert 'CompressionCopyFinalPath(source, compression_.finalPath)' in commit
assert 'CommitCompressionResult(false)' in MAIN[MAIN.index('void ConfirmCompression()'):]
assert 'CommitCompressionResult(true)' in MAIN[MAIN.index('void CreateCompressionCopy()'):]

# The physical transaction API owns backup/replace/new-path publication.
for token in ('CreateUndoCheckpoint(', 'ReplaceSource(', 'PublishNew('):
    assert token in TX_H

assert 'QiewerFileCommitTransactionTests' in CMAKE
assert 'test_file_commit_authority_contract.py' in CMAKE
assert 'test_human_revision_022_contract.py' in CMAKE
print('PASS: Human Revision 022 contract')
