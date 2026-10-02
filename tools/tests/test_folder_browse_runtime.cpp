#include "folder_browse_runtime.h"
#include <cstdlib>
#include <iostream>
#include <unordered_map>
#include <unordered_set>
#include <filesystem>
#include <fstream>

namespace qiewer::integration {
bool ShouldIncludeInBrowse(const std::wstring&) { return false; }
bool ShouldRunSequenceDetection(const std::wstring&) { return false; }
}
namespace qiewer::preview {
// These tests exercise BMP indexing/identity, without preview/PBR execution.
void PrimePbrDirectoryIndex(const std::vector<std::wstring>&) {}
}

namespace { void Check(bool v, const char* m){ if(!v){ std::cerr << "FAIL: " << m << '\n'; std::exit(1);} } }

int main(){
    fasticc::FolderBrowseRuntime runtime;
    const auto scan = runtime.BeginScanAuthority(L"folder-A");
    Check(runtime.CanCommitScan(scan), "scan ticket should start current");
    const auto generation = runtime.NextScanGeneration();
    Check(generation == 1u && runtime.CurrentScanGeneration() == 1u, "scan generation is runtime-owned");
    runtime.SetPendingFolderPath(L"folder-A");
    runtime.SetFolderScanPending(true);
    Check(runtime.PendingFolderPath() == L"folder-A" && runtime.FolderScanPending(), "folder pending state is runtime-owned");

    fasticc::FolderScanRequest request{};
    request.generation = generation;
    request.path = L"folder-A";
    runtime.QueueLatestScan(request);
    fasticc::FolderScanRequest taken{};
    Check(runtime.WaitTakeLatestScan(taken), "queued scan should be retrievable");
    Check(taken.generation == generation && taken.path == L"folder-A", "scan queue preserves request");

    runtime.SetDeferredFolderScan(L"folder-A", generation);
    Check(runtime.MarkDeferredFolderScanMessageQueued(), "deferred message should mark once");
    Check(!runtime.MarkDeferredFolderScanMessageQueued(), "deferred message should not double-mark");
    const auto deferred = runtime.TakeDeferredFolderScan();
    Check(deferred && deferred->first == L"folder-A" && deferred->second == generation, "deferred scan should transfer atomically");

    const auto rawKey = runtime.KeyForPath(L"a.raw");
    const auto stemKey = runtime.KeyForPath(L"a");
    std::unordered_set<fasticc::LogicalPathKey> raw{rawKey};
    std::unordered_map<fasticc::LogicalPathKey,std::wstring> companions{{stemKey,L"a.jpg"}};
    runtime.ReplaceCompanionIndex(std::move(raw), std::move(companions));
    Check(runtime.IsRawRasterCompanion(rawKey), "raw companion index is runtime-owned");
    const auto companion = runtime.FindRasterCompanionByStem(stemKey);
    Check(companion && *companion == L"a.jpg", "companion lookup should be read-only");

    const auto key = fasticc::MakeLogicalPathKey(L"C:\\folder\\a.jpg", L"C:\\", fasticc::PathCasePolicy::Insensitive);
    fasticc::FolderFileFingerprint record;
    record.path = key.DisplayPath(); record.logicalPathKey = key;
    record.fileSize = 123u; record.modified = 456u;
    runtime.UpsertFolderFingerprint(key, record);
    const auto sharpS = fasticc::MakeLogicalPathKey(L"C:\\folder\\ß.jpg", L"C:\\", fasticc::PathCasePolicy::Insensitive);
    auto sharpSRecord = record; sharpSRecord.path = sharpS.DisplayPath(); sharpSRecord.logicalPathKey = sharpS;
    runtime.UpsertFolderFingerprint(sharpS, sharpSRecord);
    const auto alias = runtime.KeyForPath(L"c:/FOLDER/./A.jpg");
    Check(alias == key, "background folder policy makes case/dot aliases direct keys");
    const auto fingerprint = runtime.FindFolderFingerprint(alias);
    Check(fingerprint && fingerprint->fileSize == 123u && fingerprint->modified == 456u, "fingerprint index is runtime-owned");
    Check(!fingerprint->identity.valid, "enumeration metadata does not invent identity");
    record.identity.valid = true; record.identity.hasStableFileId = true;
    record.identity.fileIndex = 42u;
    runtime.UpsertFolderFingerprint(key, record);
    Check(runtime.FindFolderFingerprint(alias)->identity.fileIndex == 42u, "identity snapshot is preserved");
    runtime.InvalidateFolderIdentity(alias);
    Check(!runtime.FindFolderFingerprint(key)->identity.valid, "watcher invalidation removes identity eligibility");
    const auto sensitiveA = fasticc::MakeLogicalPathKey(L"C:\\sensitive\\A.jpg", L"C:\\", fasticc::PathCasePolicy::Sensitive);
    const auto sensitivea = fasticc::MakeLogicalPathKey(L"C:\\sensitive\\a.jpg", L"C:\\", fasticc::PathCasePolicy::Sensitive);
    record.logicalPathKey = sensitiveA; runtime.UpsertFolderFingerprint(sensitiveA, record);
    record.fileSize = 999u; record.logicalPathKey = sensitivea; runtime.UpsertFolderFingerprint(sensitivea, record);
    Check(runtime.KeyForPath(sensitiveA.DisplayPath()) != runtime.KeyForPath(sensitivea.DisplayPath()), "sensitive file keys stay separate");
    Check(runtime.FindFolderFingerprint(sensitiveA)->fileSize == 123u && runtime.FindFolderFingerprint(sensitivea)->fileSize == 999u, "two sensitive records never overwrite");

    // Exercise the production directory scan as well as the owner index.
    const auto fixture = std::filesystem::path(fasticc::FullPath(L".")) / L"test_artifacts" / L"b1-folder-scan";
    std::filesystem::create_directories(fixture);
    const HANDLE directoryHandle = CreateFileW(fixture.c_str(), FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    FILE_CASE_SENSITIVE_INFO flags{FILE_CS_FLAG_CASE_SENSITIVE_DIR};
    const bool caseSensitive = directoryHandle != INVALID_HANDLE_VALUE &&
        SetFileInformationByHandle(directoryHandle, FileCaseSensitiveInfo, &flags, sizeof(flags));
    const DWORD policyError = caseSensitive ? ERROR_SUCCESS : GetLastError();
    if (directoryHandle != INVALID_HANDLE_VALUE) CloseHandle(directoryHandle);
    const auto writeBmp = [&](const wchar_t* filename, unsigned char pixel) {
        const unsigned char header[] = { 'B','M',58,0,0,0,0,0,0,0,54,0,0,0,40,0,0,0,1,0,0,0,1,0,0,0,1,0,24,0,0,0,0,0,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0 };
        std::ofstream output(fixture / filename, std::ios::binary | std::ios::trunc);
        output.write(reinterpret_cast<const char*>(header), sizeof(header));
        const unsigned char row[] = {pixel,0,0,0};
        output.write(reinterpret_cast<const char*>(row), sizeof(row));
        Check(output.good(), "BMP fixture write");
    };
    writeBmp(L"A.bmp", 255u);
    if (caseSensitive) writeBmp(L"a.bmp", 0u);
    const auto requested = (fixture / (caseSensitive ? L"a.bmp" : L"A.bmp")).wstring();
    const auto scanned = fasticc::ScanImageFolder(requested, false, fasticc::BrowseSortMode::NameAscending);
    Check(scanned.scanSucceeded && !scanned.cancelled, "production folder scan succeeds");
    Check(scanned.files.size() == (caseSensitive ? 2u : 1u), "production scan retains separate sensitive files");
    Check(scanned.files[scanned.currentIndex] == requested, "current index preserves exact sensitive selection");
    fasticc::FolderBrowseRuntime scannedOwner;
    for (const auto& entry : scanned.fingerprints) {
        Check(entry.identity.valid && !entry.logicalPathKey.empty(), "full scan acquires trusted identity and logical key");
        scannedOwner.UpsertFolderFingerprint(entry.logicalPathKey, entry);
        Check(scannedOwner.FindFolderFingerprint(scannedOwner.KeyForPath(entry.path))->identity.fileIndex == entry.identity.fileIndex,
            "scan-to-owner mapping preserves physical file identity");
    }
    const auto scanCwd = std::filesystem::current_path();
    const auto relativeRequested = std::filesystem::relative(requested, scanCwd).wstring();
    bool cwdChanged = false;
    const auto relativeScan = fasticc::ScanImageFolder(relativeRequested, false, fasticc::BrowseSortMode::NameAscending, [&] {
        if (!cwdChanged) { std::filesystem::current_path(fixture); cwdChanged = true; }
        return false;
    });
    std::filesystem::current_path(scanCwd);
    Check(cwdChanged && relativeScan.scanSucceeded && relativeScan.files == scanned.files,
        "relative scan fixes execution paths before cwd changes");
    for (const auto& entry : relativeScan.fingerprints)
        Check(entry.identity.valid && std::filesystem::path(entry.path).is_absolute(),
            "relative scan acquires identities using captured absolute paths");
    const auto relativeNavigation = fasticc::ScanImageFolderNavigationList(relativeRequested, false, fasticc::BrowseSortMode::NameAscending);
    Check(relativeNavigation.scanSucceeded && relativeNavigation.files == scanned.files,
        "relative navigation resolves paths with the captured working directory");
    const auto navigation = fasticc::ScanImageFolderNavigationList(requested, false, fasticc::BrowseSortMode::NameAscending);
    Check(navigation.scanSucceeded && navigation.files.size() == scanned.files.size(), "fast navigation scan preserves logical files");
    for (const auto& entry : navigation.fingerprints)
        Check(!entry.identity.valid, "fast enumeration does not fabricate trusted identity");
    std::cout << "PRODUCTION_FOLDER_SCAN=PASS CASE_SENSITIVE=" << (caseSensitive ? "PASS" : "NOT_TESTED")
        << " error=" << policyError << '\n';

    const auto initial = runtime.BeginInitialPathAuthority(L"image-A");
    Check(runtime.CanCommitInitialPath(initial), "initial-path ticket should start current");
    const auto initialGeneration = runtime.NextInitialPathGeneration();
    runtime.MarkInitialPathResolvePending(initialGeneration);
    Check(runtime.InitialPathResolvePending() && runtime.InitialPathFeedbackGeneration() == initialGeneration,
        "initial-path feedback state is runtime-owned");
    runtime.ClearInitialPathResolvePending();

    runtime.SetClosing(true);
    Check(!runtime.CanCommitScan(scan), "closing must invalidate scan commit");
    Check(!runtime.CanCommitInitialPath(initial), "closing must invalidate initial-path commit");
    std::cout << "PASS: folder browse runtime\n";
    return 0;
}
