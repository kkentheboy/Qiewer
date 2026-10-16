#pragma once

#include <cstddef>
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace fasticc {

// Execution only. CopyFileEx owns partial-copy cleanup on PROGRESS_CANCEL;
// failure never authorizes a second deletion of the mutable destination path.
bool CopyTemporaryGroupFileCancelable(
    const std::wstring& source, const std::wstring& target,
    const std::atomic_bool& cancelled) noexcept;

constexpr std::size_t kTemporaryGroupMaximumItems = 12u;

struct TemporaryGroupState {
    std::uint64_t revision = 0u;
    bool open = false;
    bool collapsed = false;
    std::vector<std::wstring> paths;
};

enum class TemporaryGroupLoadStatus : std::uint8_t {
    Loaded,
    NotFound,
    Busy,
    ReadError,
    Corrupt,
    Unsupported,
};

struct TemporaryGroupLoadResult {
    TemporaryGroupLoadStatus status = TemporaryGroupLoadStatus::ReadError;
    TemporaryGroupState state{};

    bool loaded() const noexcept { return status == TemporaryGroupLoadStatus::Loaded; }
    bool canMutate() const noexcept {
        return status == TemporaryGroupLoadStatus::Loaded || status == TemporaryGroupLoadStatus::NotFound;
    }
};

// Empty paths/names select Qiewer's production LocalAppData store and named
// mutex. Tests and independent hosts can supply both explicitly so they never
// inspect or lock a user's real temporary-group state.
struct TemporaryGroupStoreOptions {
    std::wstring statePath;
    std::wstring mutexName;
    std::uint32_t lockTimeoutMs = 8u;
};

// Persistent, cross-process state. UpdateTemporaryGroupState holds a named
// mutex, reloads the newest state, applies the mutation, then atomically replaces
// the on-disk file so simultaneous Qiewer windows cannot overwrite each other
// from stale local snapshots.
TemporaryGroupLoadResult LoadTemporaryGroupStateResult(
    const TemporaryGroupStoreOptions& options = {});
bool UpdateTemporaryGroupState(
    const std::function<void(TemporaryGroupState&)>& mutation,
    TemporaryGroupState& updatedState);
bool UpdateTemporaryGroupState(
    const std::function<void(TemporaryGroupState&)>& mutation,
    TemporaryGroupState& updatedState,
    const TemporaryGroupStoreOptions& options);

std::wstring TemporaryGroupStateFilePath();
std::wstring TemporaryGroupStateFilePath(const TemporaryGroupStoreOptions& options);

// Persistent first-frame thumbnail cache for the temporary group. The cache is
// deliberately separate from Qiewer's normal in-memory thumbnail cache so a
// tiny startup fallback never suppresses the later asynchronous 192px refresh.
std::wstring TemporaryGroupThumbnailCacheTemporaryPath(const std::wstring& sourcePath);
bool ResolveTemporaryGroupThumbnailCache(
    const std::wstring& sourcePath,
    std::wstring& cachedImagePath,
    std::string* sourceFingerprint = nullptr);
bool CommitTemporaryGroupThumbnailCache(
    const std::wstring& sourcePath,
    std::string_view expectedFingerprint,
    const std::wstring& temporaryImagePath);
void RemoveTemporaryGroupThumbnailCache(const std::wstring& sourcePath);
void ClearTemporaryGroupThumbnailCache();
void CleanupTemporaryGroupThumbnailCacheArtifacts();

}  // namespace fasticc
