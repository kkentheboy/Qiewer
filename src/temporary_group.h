#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace fasticc {

constexpr std::size_t kTemporaryGroupMaximumItems = 12u;

struct TemporaryGroupState {
    std::uint64_t revision = 0u;
    bool open = false;
    bool collapsed = false;
    std::vector<std::wstring> paths;
};

// Persistent, cross-process state. UpdateTemporaryGroupState holds a named
// mutex, reloads the newest state, applies the mutation, then atomically replaces
// the on-disk file so simultaneous Qiewer windows cannot overwrite each other
// from stale local snapshots.
TemporaryGroupState LoadTemporaryGroupState();
bool UpdateTemporaryGroupState(
    const std::function<void(TemporaryGroupState&)>& mutation,
    TemporaryGroupState& updatedState);

std::wstring TemporaryGroupStateFilePath();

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
