#include "folder_browse_runtime.h"
#include <cstdlib>
#include <iostream>
#include <unordered_map>
#include <unordered_set>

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

    std::unordered_set<std::wstring> raw{L"a.raw"};
    std::unordered_map<std::wstring,std::wstring> companions{{L"a",L"a.jpg"}};
    runtime.ReplaceCompanionIndex(std::move(raw), std::move(companions));
    Check(runtime.IsRawRasterCompanion(L"a.raw"), "raw companion index is runtime-owned");
    const auto companion = runtime.FindRasterCompanionByStem(L"a");
    Check(companion && *companion == L"a.jpg", "companion lookup should be read-only");

    runtime.UpsertFolderFingerprint(L"a.jpg", {123u, 456u});
    const auto fingerprint = runtime.FindFolderFingerprint(L"a.jpg");
    Check(fingerprint && fingerprint->first == 123u && fingerprint->second == 456u, "fingerprint index is runtime-owned");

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
