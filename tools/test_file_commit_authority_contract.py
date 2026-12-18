#!/usr/bin/env python3
from pathlib import Path
from viewer_app_source import read_viewer_app_main_body
import re

ROOT = Path(__file__).resolve().parents[1]
MAIN = read_viewer_app_main_body(ROOT)
TX_H = (ROOT / 'src/file_commit_transaction.h').read_text(encoding='utf-8-sig')
TX_CPP = (ROOT / 'src/file_commit_transaction.cpp').read_text(encoding='utf-8-sig')
COMP_H = (ROOT / 'src/compression_runtime.h').read_text(encoding='utf-8-sig')
RECIPE_H = (ROOT / 'src/recipe_save_runtime.h').read_text(encoding='utf-8-sig')
CMAKE = (ROOT / 'CMakeLists.txt').read_text(encoding='utf-8-sig')
SUITE = (ROOT / 'tools/run_contract_suite.py').read_text(encoding='utf-8-sig')

for token in (
    'class FileCommitTransaction', 'CreateUndoCheckpoint(', 'DeleteUndoCheckpoint(',
    'ReplaceSource(', 'PublishNew('):
    assert token in TX_H + TX_CPP, token
assert 'QIEWER_RECYCLE_V1' in TX_CPP
assert 'FlushFileBuffers(file)' in TX_CPP and 'AppendFlushedJournalFrame(' in TX_CPP
assert 'ExtractLatestCompleteJournalFrame(' in TX_CPP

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

compression = block('void CommitCompressionResult(bool createCopy)', 'std::shared_ptr<DecodedImage> BuildInvertedImage(')
assert 'FileCommitTransaction::PublishNew(' in compression
assert 'ReplaceOriginalFile(' in compression
assert 'MoveFileExW(' not in compression and 'ReplaceFileW(' not in compression
assert 'SameFileIdentity(backupIdentity, QueryFileIdentity(source))' in compression
assert 'CreateUndoBackup(' in compression
assert 'compression_.stagedIdentity' in compression
assert '!createCopy && CompressionSaveRequestsRecycle(source, finalPath)' in compression
assert '!SamePath(source, target) && settings_.replaceSourceAfterFormatChange' in block(
    'bool CompressionSaveRequestsRecycle(', 'struct CompressionSavePresentation')
assert 'if (createCopy || !replaceSourceAfterFormatChange)' in compression
assert 'CompressionCopyFinalPath(source, compression_.finalPath)' in compression

# Cross-volume disk Undo must stage in the destination directory before any
# replacement. A backup must never CopyFile directly into an existing original.
undo = block('void UndoLastEdit(', 'std::vector<std::wstring> PhotoAssetPaths(')
assert 'BuildSiblingTemporaryPath(snapshot.originalPath, L".undo")' in undo
assert 'FileCommitTransaction::RestoreCheckpointNew(' in undo
assert 'CopyFileW(snapshot.backupPath.c_str(), restoreStage.c_str()' not in undo
assert 'FileCommitTransaction::ReplaceSource(' in undo
assert 'FileCommitTransaction::PublishNew(' in undo
assert 'snapshot.backupPath.c_str(), snapshot.originalPath.c_str(), FALSE' not in undo
assert '!snapshot.committedIdentity.valid' in undo
assert 'FileCommitTransaction::DeleteOwnedFile(' in undo

# Ordinary deleted-photo worker must register its Shell commit before closing
# admission may become true; ordinary delete uses native Recycle Bin without
# creating a second physical checkpoint copy.
delete_worker = block('bool DeletePhotoAsset(', 'bool MovePathToRecycleBin(')
assert 'FileCommitActivity commitActivity(' in delete_worker
assert 'if (!commitActivity.Allowed() || cancelled())' in delete_worker
assert 'FileCommitTransaction::RecycleNativeSource(' in delete_worker
assert 'expected.first, &expected.second, nullptr, cancelled' in delete_worker
assert 'DeletedAssetUndoSource::NativeRecycle' in delete_worker
assert 'CaptureOrdinaryDeletePlan(' in delete_worker
# Shell may never claim success for zero files or silently skip a member.
recycle_adapter = block('static bool MovePathsToRecycleBinWithOwner(', 'bool MovePathsToRecycleBin(')
assert 'paths.empty() || !expectedVersions || expectedVersions->size() != paths.size()' in recycle_adapter
assert 'SameFileIdentity((*expectedVersions)[i]' in recycle_adapter
assert 'FileCommitTransaction::RecycleNativeSource(' in recycle_adapter
assert 'return false;' in recycle_adapter
assert 'DeleteFileW(snapshot.replacementPath.c_str())' not in undo

delete_undo = block('bool UndoLastDeletedAsset() {', 'void DeleteSnapshotBackup(')
assert 'RestoreDeletedAssetUndoMembers(*result, cancelled' in delete_undo
restore_members = block('static void RestoreDeletedAssetUndoMembers(', 'static void PreserveDeleteRecoveryOnPartialRecycle(')
assert 'FileCommitTransaction::RestoreNativeRecycledSource(' in restore_members
assert 'FileCommitTransaction::RestoreCheckpointNew(' in restore_members
assert 'FileCommitTransaction::RestoreRecoveredCheckpoint(' in restore_members
assert 'CreateHardLinkW(' not in restore_members and 'DeleteFileW(' not in restore_members
assert 'CreateHardLinkW(' not in delete_undo
assert 'DeleteFileW(path.c_str())' not in delete_undo
assert 'for (const auto& path : restored) DeleteFileW' not in delete_undo
assert 'PreserveDeleteRecoveryOnPartialRecycle(result->record' in delete_undo
assert 'restoredIdentities' in delete_undo

delete_cleanup = block('static void DeleteDeletedAssetUndoRecord(', 'void ClearDeletedAssetUndoHistory()')
assert 'if (record.source == DeletedAssetUndoSource::NativeRecycle)' in delete_cleanup
assert 'DeleteUndoCheckpoint(entry.second, owned->second)' in delete_cleanup
assert 'GetFileAttributesW(entry.first.c_str()) == INVALID_FILE_ATTRIBUTES' not in delete_cleanup
assert 'record.files.clear()' in delete_cleanup
assert 'if (record.unresolvedRecovery || !confirmedRestored)' in delete_cleanup
assert 'SameFileIdentity(restored->second, QueryFileIdentity(entry.first))' in delete_cleanup
assert 'record.unresolvedRecovery = true' in MAIN

asset_paths = block('std::vector<std::wstring> PhotoAssetPaths(', 'static bool MovePathsToRecycleBinWithOwner(')
assert 'asset.casePolicy != currentPolicy' in asset_paths
assert 'asset.displayKey == key' in asset_paths
assert 'PathCasePolicy::Unknown' in asset_paths
scan_h = (ROOT / 'src/file_scan.h').read_text(encoding='utf-8-sig')
scan_cpp = (ROOT / 'src/file_scan.cpp').read_text(encoding='utf-8-sig')
assert 'LogicalPathKey displayKey;' in scan_h
assert 'asset.displayKey = MakeLogicalPathKey(display, capturedCwd, casePolicy);' in scan_cpp
assert scan_cpp.count('rawCounts.at(stemKey(candidate)) == 1u') >= 3
assert 'rawCounts.at(stem) == 1u' in scan_cpp
import re
assert len(re.findall(r'^\s*std::unordered_map<LogicalPathKey, std::size_t> rawCounts;', scan_cpp, re.MULTILINE)) == 2

psd = (ROOT / 'external/PsdQuickEdit/src/psd_quick_edit_window.cpp').read_text(encoding='utf-8-sig')
psd_save = psd[psd.index('void SaveOriginalDocument()'):psd.index('void OnFontSelectionChanged()')]
assert 'PsdSourceStillAtVersion(g_openPath, g_openVersion)' in psd_save
assert 'REPLACEFILE_WRITE_THROUGH' not in psd_save

psd_copy = psd[psd.index('void SaveDocument()'):psd.index('void SaveOriginalDocument()')]
assert 'ReplaceFileW(' not in psd_copy
assert 'MOVEFILE_REPLACE_EXISTING' not in psd_copy
assert 'targetAttributes != INVALID_FILE_ATTRIBUTES' in psd_copy
assert 'PsdSourceStillAtVersion(temp.wstring(), ownedStageVersion)' in psd_copy
assert 'FileCommitTransaction::ReplaceSource(' in psd_save
assert 'PsdVersionFromCommittedIdentity(published.committedIdentity)' in psd_save
assert 'AppendDiagnosticLog(L"PSD_RECOVERY", failure)' in psd_save
assert 'PsdSaveMessageBox(g_hwnd, failure.c_str()' in psd_save
assert 'ReplaceFileW(' not in psd_save
assert 'MOVEFILE_REPLACE_EXISTING' not in psd_save

psd_original = psd[psd.index('void SaveOriginalDocument()'):psd.index('void OnFontSelectionChanged()')]
for psd_operation in (psd_copy, psd_original):
    assert 'DeleteFileW(temp.c_str())' not in psd_operation
    assert 'FileCommitTransaction::DeleteOwnedFile(temp.wstring(), ownedIdentity)' in psd_operation
    assert 'savePhase != fasticc::PerformanceStage::PsdSavePublish' in psd_operation

# Compression and RecipeSave now use the canonical FileIdentityRecord/SourceRevisionToken.
for retired in ('CompressionSourceIdentity', 'QueryCompressionSourceIdentity', 'SameCompressionSourceIdentity'):
    assert retired not in MAIN + COMP_H + RECIPE_H, retired
assert 'FileIdentityRecord sourceIdentity{};' in COMP_H
assert 'CompressionSourceIdentity sourceIdentity{};' not in RECIPE_H
assert 'SourceRevisionToken sourceToken{};' in RECIPE_H

# Browsing rotation is a Quick DocumentSession operation and never owns a
# second direct-disk publication state machine.
rotation = block('void RotateCurrent(', 'void FlipCurrent(')
assert 'EnsureQuickRasterEditSession()' in rotation
assert 'editWorkspaceRuntime_.Session().State().crop' in rotation
assert 'editWorkspaceRuntime_.Session().Checkpoint(' in rotation
assert 'ReplaceOriginalFile(' not in rotation
assert 'TryStageAndCommitLosslessJpegRotation(' in MAIN
assert 'fasticc::RotateJpegLosslesslyQuarterTurns(' in MAIN
for retired in ('ToolbarRotationAutoSaveState', 'toolbarRotationAutoSave_',
                'BeginToolbarRotationAutoSave(', 'DeferToolbarRotationNavigation(',
                'RotateCurrentJpegLosslessly('):
    assert retired not in MAIN, retired

# Permanent build/test reachability.
assert 'src/file_commit_transaction.cpp' in CMAKE
assert 'QiewerFileCommitTransactionTests' in CMAKE
assert 'test_file_commit_authority_contract.py' in SUITE and 'QiewerArchitectureContracts' in CMAKE


# Shutdown may diagnose a blocked worker but must not kill the user's app.
assert 'TerminateProcess(GetCurrentProcess(), ERROR_TIMEOUT)' not in MAIN
assert 'std::lock_guard<std::mutex> lock(fileCommitAdmissionMutex_)' in MAIN
assert re.search(r'if\s*\(!commitActivity.Allowed\(\)\s*\|\|\s*cancelled\(\)\)\s*\{\s*result->error = ERROR_CANCELLED;', delete_undo)
assert 'if (commitActivity.Allowed() && MovePathToRecycleBin(source, expectedFileIdentity))' in MAIN

# PDF fallback opens its local backend outside the session mutex and prevents
# a recursive open from acquiring the same in-flight gate.
pdf_proxy = (ROOT / 'src/pdf_document_worker_proxy.cpp').read_text(encoding='utf-8-sig')
assert 'fallbackCv.wait_for(lock, std::chrono::milliseconds(10))' in pdf_proxy
assert 'fallbackOpeningThread == std::this_thread::get_id()' in pdf_proxy
assert 'lock.unlock();\n\n        std::shared_ptr<PdfDocumentSessionInProcess> candidate;' in pdf_proxy

print('PASS: File commit authority contract')
