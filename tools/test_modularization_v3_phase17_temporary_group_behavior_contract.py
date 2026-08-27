from pathlib import Path
import re
import sys

root = Path(__file__).resolve().parents[1]
main = (root / "src/main.cpp").read_text(encoding="utf-8")
header = (root / "src/temporary_group_runtime.h").read_text(encoding="utf-8")
cmake = (root / "CMakeLists.txt").read_text(encoding="utf-8")
errors = []

required_header = [
    "const TemporaryGroupState& State() const noexcept",
    "void CommitState(",
    "void ReplaceFileIdentities(",
    "std::uint64_t NextAvailabilityGeneration()",
    "UiAsyncTicket BeginAvailabilityAuthority(",
    "bool CanCommitAvailability(",
    "bool DeliverAvailabilityIfCurrent(",
    "void QueueAvailabilityRequest(",
    "WaitTakeAvailabilityRequest()",
    "void RequestAvailabilityWorkerStop()",
    "std::shared_ptr<DecodedImage> FindFallbackImage(",
    "void SetFallbackImage(",
    "std::optional<std::string> FindSourceFingerprint(",
    "void SetSourceFingerprint(",
    "bool MarkThumbnailCacheDirty(",
    "ThumbnailCacheDirtySnapshot() const",
    "BeginThumbnailCacheWrite(",
    "bool CanCommitThumbnailCacheWrite(",
    "bool DeliverThumbnailCacheWriteIfCurrent(",
    "void CompleteThumbnailCacheWrite(",
    "void CancelThumbnailCacheWrite(",
    "ThumbnailCacheWritesInFlightCount() const",
]
for token in required_header:
    if token not in header:
        errors.append(f"TemporaryGroupRuntime missing behavior API: {token}")

# Business/worker internals must not leak as mutable references. The only platform
# escape hatch intentionally allowed is native_handle_type for CancelSynchronousIo.
forbidden_header = [
    r"(?m)^\s*(?!const\b)TemporaryGroupState\s*&\s*State\s*\(",
    r"(?m)^\s*(?!const\b)std::vector<std::pair<std::wstring,\s*FileIdentityRecord>>\s*&\s*FileIdentities\s*\(",
    r"std::atomic<std::uint64_t>\s*&\s*AvailabilityGeneration\s*\(",
    r"UiAsyncGate\s*&\s*AvailabilityGate\s*\(",
    r"std::thread\s*&\s*AvailabilityThread\s*\(",
    r"std::mutex\s*&\s*AvailabilityMutex\s*\(",
    r"std::condition_variable\s*&\s*AvailabilityCondition\s*\(",
    r"std::optional<TemporaryGroupAvailabilityRequest>\s*&\s*AvailabilityPending\s*\(",
    r"bool\s*&\s*StopAvailabilityWorker\s*\(",
    r"std::unordered_map<std::wstring,\s*std::shared_ptr<DecodedImage>>\s*&\s*FallbackImages\s*\(",
    r"std::unordered_map<std::wstring,\s*std::string>\s*&\s*SourceFingerprints\s*\(",
    r"std::vector<std::wstring>\s*&\s*ThumbnailCacheDirtyPaths\s*\(",
    r"std::mutex\s*&\s*ThumbnailCacheWriteMutex\s*\(",
    r"std::vector<std::wstring>\s*&\s*ThumbnailCacheWritesInFlight\s*\(",
    r"std::array<UiAsyncGate,\s*2u?>\s*&\s*ThumbnailCacheWriteGates\s*\(",
    r"std::array<bool,\s*2u?>\s*&\s*ThumbnailCacheWriteGateInUse\s*\(",
]
for pattern in forbidden_header:
    if re.search(pattern, header):
        errors.append(f"TemporaryGroupRuntime still exposes mutable internals: {pattern}")

forbidden_main = [
    "temporaryGroupRuntime_.AvailabilityGeneration()",
    "temporaryGroupRuntime_.AvailabilityGate()",
    "temporaryGroupRuntime_.AvailabilityThread()",
    "temporaryGroupRuntime_.AvailabilityMutex()",
    "temporaryGroupRuntime_.AvailabilityCondition()",
    "temporaryGroupRuntime_.AvailabilityPending()",
    "temporaryGroupRuntime_.StopAvailabilityWorker()",
    "temporaryGroupRuntime_.FallbackImages()",
    "temporaryGroupRuntime_.SourceFingerprints()",
    "temporaryGroupRuntime_.ThumbnailCacheDirtyPaths()",
    "temporaryGroupRuntime_.ThumbnailCacheWriteMutex()",
    "temporaryGroupRuntime_.ThumbnailCacheWritesInFlight()",
    "temporaryGroupRuntime_.ThumbnailCacheWriteGates()",
    "temporaryGroupRuntime_.ThumbnailCacheWriteGateInUse()",
]
for token in forbidden_main:
    if token in main:
        errors.append(f"ViewerApp still penetrates TemporaryGroup internals: {token}")

# State() itself is read-only; assignment/mutation through it must never return.
for pattern in [
    r"temporaryGroupRuntime_\.State\(\)\s*=(?!=)",
    r"temporaryGroupRuntime_\.State\(\)\.[A-Za-z_][A-Za-z0-9_]*\s*=(?!=)",
    r"temporaryGroupRuntime_\.State\(\)\.paths\.(?:clear|push_back|erase|insert|emplace_back)\(",
    r"temporaryGroupRuntime_\.FileIdentities\(\)\.(?:clear|push_back|erase|insert|emplace_back)\(",
]:
    if re.search(pattern, main):
        errors.append(f"ViewerApp still mutates TemporaryGroup business state directly: {pattern}")

required_main = [
    "temporaryGroupRuntime_.CommitState(",
    "temporaryGroupRuntime_.ReplaceFileIdentities(",
    "temporaryGroupRuntime_.QueueAvailabilityRequest(",
    "temporaryGroupRuntime_.WaitTakeAvailabilityRequest()",
    "temporaryGroupRuntime_.FindFallbackImage(",
    "temporaryGroupRuntime_.SetSourceFingerprint(",
    "temporaryGroupRuntime_.MarkThumbnailCacheDirty(",
    "temporaryGroupRuntime_.BeginThumbnailCacheWrite(",
    "temporaryGroupRuntime_.CompleteThumbnailCacheWrite(",
]
for token in required_main:
    if token not in main:
        errors.append(f"ViewerApp is not routed through TemporaryGroup behavior: {token}")

# Writer capacity belongs to the runtime scheduler, not ViewerApp.
if "constexpr std::size_t kMaximumTemporaryGroupThumbnailWriters = 2u;" not in header:
    errors.append("TemporaryGroup two-writer capacity is not runtime-owned")
if "constexpr std::size_t kMaximumTemporaryGroupThumbnailWriters = 2u;" in main:
    errors.append("TemporaryGroup writer capacity leaked back into ViewerApp")

if "QiewerModularizationV3Phase17TemporaryGroupBehaviorContract" not in cmake:
    errors.append("Phase 17 TemporaryGroup behavior contract is not registered in CMake")

if errors:
    print("PHASE 17 TEMPORARY GROUP BEHAVIOR CONTRACT FAILED")
    for error in errors:
        print(f"- {error}")
    sys.exit(1)
print("PASS: TemporaryGroup persistence/availability/fallback/fingerprint/cache-write scheduling is behavior-owned")
