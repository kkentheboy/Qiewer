#!/usr/bin/env python3
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / 'src/main.cpp').read_text(encoding='utf-8-sig').replace('\r\n', '\n')
TX_H = (ROOT / 'src/file_commit_transaction.h').read_text(encoding='utf-8-sig')
TX_CPP = (ROOT / 'src/file_commit_transaction.cpp').read_text(encoding='utf-8-sig')
COMP_H = (ROOT / 'src/compression_runtime.h').read_text(encoding='utf-8-sig')
RECIPE_H = (ROOT / 'src/recipe_save_runtime.h').read_text(encoding='utf-8-sig')
CMAKE = (ROOT / 'CMakeLists.txt').read_text(encoding='utf-8-sig')

for token in (
    'class FileCommitTransaction', 'CreateUndoCheckpoint(', 'DeleteUndoCheckpoint(',
    'ReplaceSource(', 'PublishNew('):
    assert token in TX_H + TX_CPP, token

# Feature-level current-source publication must delegate to the physical commit authority.
def block(start: str, end: str) -> str:
    a = MAIN.index(start)
    b = MAIN.index(end, a)
    return MAIN[a:b]

replace = block('bool ReplaceOriginalFile(', 'bool SaveImageOverPath(')
assert 'FileCommitTransaction::ReplaceSource(' in replace
assert 'ReplaceFileW(' not in replace and 'MoveFileExW(' not in replace

backup = block('std::wstring CreateUndoBackup(', 'static void DeleteDeletedAssetUndoRecord')
assert 'FileCommitTransaction::CreateUndoCheckpoint(' in backup
assert 'CreateHardLinkW(' not in backup and 'CopyFileW(' not in backup

save_copy = block('bool SaveImageToChosenPath(', 'void RememberCurrentPathForNextSession()')
assert 'FileCommitTransaction::PublishNew(' in save_copy
assert 'MoveFileExW(' not in save_copy

compression = block('void ConfirmCompression()', 'std::shared_ptr<DecodedImage> BuildInvertedImage(')
assert 'FileCommitTransaction::PublishNew(' in compression
assert 'ReplaceOriginalFile(' in compression
assert 'MoveFileExW(' not in compression and 'ReplaceFileW(' not in compression
assert 'SameFileIdentity(backupIdentity, QueryFileIdentity(source))' in compression

# Compression and RecipeSave now use the canonical FileIdentityRecord/SourceRevisionToken.
for retired in ('CompressionSourceIdentity', 'QueryCompressionSourceIdentity', 'SameCompressionSourceIdentity'):
    assert retired not in MAIN + COMP_H + RECIPE_H, retired
assert 'FileIdentityRecord sourceIdentity{};' in COMP_H
assert 'CompressionSourceIdentity sourceIdentity{};' not in RECIPE_H
assert 'SourceRevisionToken sourceToken{};' in RECIPE_H

# Toolbar auto-save no longer carries its own path/identity/generation/revision tuple.
toolbar = block('struct ToolbarRotationAutoSaveState', 'struct FastBrowseFeedbackRequest')
assert 'SourceRevisionToken sourceToken{};' in toolbar
for retired in ('sourcePath;', 'sourceIdentity{};', 'generation =', 'recipeRevision ='):
    assert retired not in toolbar, retired

# Permanent build/test reachability.
assert 'src/file_commit_transaction.cpp' in CMAKE
assert 'QiewerFileCommitTransactionTests' in CMAKE
assert 'test_file_commit_authority_contract.py' in CMAKE

print('PASS: File commit authority contract')
