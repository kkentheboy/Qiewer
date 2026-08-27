from pathlib import Path
import re
import sys

root = Path(__file__).resolve().parents[1]
main = (root / "src/main.cpp").read_text(encoding="utf-8")
header = (root / "src/folder_browse_runtime.h").read_text(encoding="utf-8")
cmake = (root / "CMakeLists.txt").read_text(encoding="utf-8")
errors = []

required = [
    "std::uint64_t NextScanGeneration()",
    "UiAsyncTicket BeginScanAuthority(",
    "bool CanCommitScan(",
    "bool DeliverScanIfCurrent(",
    "void QueueLatestScan(",
    "bool WaitTakeLatestScan(",
    "void RequestScanWorkerStop()",
    "std::uint64_t NextInitialPathGeneration()",
    "UiAsyncTicket BeginInitialPathAuthority(",
    "void QueueInitialPathRequest(",
    "bool WaitTakeInitialPathRequest(",
    "void RequestInitialPathWorkerStop()",
    "void SetDeferredFolderScan(",
    "TakeDeferredFolderScan()",
    "void ReplaceCompanionIndex(",
    "FindRasterCompanionByStem(",
    "void ReplaceFolderFingerprints(",
    "FindFolderFingerprint(",
]
for token in required:
    if token not in header:
        errors.append(f"FolderBrowseRuntime missing behavior API: {token}")

# No raw queue/lock/thread/gate/container/state reference may be exposed anymore.
forbidden_header = [
    r"UiAsyncGate\s*&\s*(?:ScanGate|InitialPathGate)\s*\(",
    r"std::atomic<std::uint64_t>\s*&\s*(?:ScanGeneration|InitialPathGeneration)\s*\(",
    r"std::thread\s*&\s*(?:ScanThread|InitialPathResolveThread)\s*\(",
    r"std::mutex\s*&\s*(?:ScanMutex|InitialPathResolveMutex|FolderFingerprintMutex)\s*\(",
    r"std::condition_variable\s*&\s*(?:ScanCondition|InitialPathResolveCondition)\s*\(",
    r"std::deque<FolderScanRequest>\s*&\s*ScanQueue\s*\(",
    r"std::optional<InitialPathResolveRequest>\s*&\s*InitialPathResolvePendingRequest\s*\(",
    r"std::unordered_set<std::wstring>\s*&\s*RawRasterCompanionPaths\s*\(",
    r"std::unordered_map<std::wstring,\s*std::wstring>\s*&\s*RasterCompanionByStem\s*\(",
    r"FolderFileFingerprints\s*\(",
    r"bool\s*&\s*(?:FolderRefreshInProgress|FolderScanPending|StopScanWorker|StopInitialPathResolveWorker)\s*\(",
]
for pattern in forbidden_header:
    if re.search(pattern, header):
        errors.append(f"FolderBrowseRuntime still exposes raw mutable internals: {pattern}")

forbidden_main = [
    "folderBrowse_.ScanGeneration()",
    "folderBrowse_.ScanGate()",
    "folderBrowse_.InitialPathGeneration()",
    "folderBrowse_.InitialPathGate()",
    "folderBrowse_.ScanQueue()",
    "folderBrowse_.ScanMutex()",
    "folderBrowse_.ScanCondition()",
    "folderBrowse_.ScanThread()",
    "folderBrowse_.InitialPathResolveMutex()",
    "folderBrowse_.InitialPathResolveCondition()",
    "folderBrowse_.InitialPathResolvePendingRequest()",
    "folderBrowse_.InitialPathResolveThread()",
    "folderBrowse_.FolderFileFingerprints()",
    "folderBrowse_.FolderFingerprintMutex()",
    "folderBrowse_.RawRasterCompanionPaths()",
    "folderBrowse_.RasterCompanionByStem()",
]
for token in forbidden_main:
    if token in main:
        errors.append(f"ViewerApp still penetrates FolderBrowse internals: {token}")

for token in [
    "folderBrowse_.QueueLatestScan(",
    "folderBrowse_.WaitTakeLatestScan(",
    "folderBrowse_.QueueInitialPathRequest(",
    "folderBrowse_.WaitTakeInitialPathRequest(",
    "folderBrowse_.ReplaceFolderFingerprints(",
    "folderBrowse_.ReplaceCompanionIndex(",
]:
    if token not in main:
        errors.append(f"ViewerApp is not routed through FolderBrowse behavior: {token}")

if "QiewerModularizationV3Phase16FolderBrowseBehaviorContract" not in cmake:
    errors.append("Phase 16 FolderBrowse contract is not registered in CMake")

if errors:
    print("PHASE 16 FOLDER BROWSE BEHAVIOR CONTRACT FAILED")
    for error in errors:
        print(f"- {error}")
    sys.exit(1)
print("PASS: FolderBrowse generations/gates/queues/indexes are behavior-owned by FolderBrowseRuntime")
