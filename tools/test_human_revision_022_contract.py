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

# Rotation's deferred-navigation transaction is bound to the canonical source token.
rotation_state = MAIN[MAIN.index('struct ToolbarRotationAutoSaveState'):MAIN.index('struct FastBrowseFeedbackRequest')]
assert 'fasticc::SourceRevisionToken sourceToken{};' in rotation_state
assert 'sourcePath;' not in rotation_state
assert 'FileIdentityRecord sourceIdentity{};' not in rotation_state

# Compression final publication and source recycle are identity guarded.
confirm = MAIN[MAIN.index('void ConfirmCompression()'):MAIN.index('std::shared_ptr<DecodedImage> BuildInvertedImage(')]
assert 'const FileIdentityRecord expectedSourceIdentity = compression_.sourceIdentity;' in confirm
assert 'CreateUndoBackup(' in confirm
assert 'FileCommitTransaction::PublishNew(' in confirm
assert 'ReplaceOriginalFile(' in confirm
assert 'SameFileIdentity(backupIdentity, QueryFileIdentity(source))' in confirm
assert 'InstallDiskCommitUndoBoundary(' in confirm

# The physical transaction API owns backup/replace/new-path publication.
for token in ('CreateUndoCheckpoint(', 'ReplaceSource(', 'PublishNew('):
    assert token in TX_H

assert 'QiewerFileCommitTransactionTests' in CMAKE
assert 'test_file_commit_authority_contract.py' in CMAKE
assert 'test_human_revision_022_contract.py' in CMAKE
print('PASS: Human Revision 022 contract')
