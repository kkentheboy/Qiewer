#pragma once
#include "file_identity.h"

#include <cstdint>
#include <cstddef>
#include <functional>
#include <limits>
#include <string>
#include <vector>

namespace fasticc {

struct PhotoAsset {
    std::wstring displayPath;
    std::wstring rawPath;
    LogicalPathKey displayKey;
    PathCasePolicy casePolicy = PathCasePolicy::Unknown;
    // Derived from the authoritative full-scan fingerprints. Provisional
    // assets remain readable but cannot authorize paired deletion.
    FileIdentityRecord displayIdentity;
    FileIdentityRecord rawIdentity;
};

// The scan owner's directory policy must survive into destructive selection.
// This value-only projection never guesses case sensitivity or probes files.
inline std::vector<std::wstring> PhotoAssetPathsForDisplay(
    const std::vector<PhotoAsset>& assets,
    const std::wstring& displayPath,
    const std::function<LogicalPathKey(const std::wstring&)>& keyForPath) {
    if (displayPath.empty()) return {};
    std::vector<std::wstring> paths{displayPath};
    const auto displayKey = keyForPath(displayPath);
    if (displayKey.empty()) return paths;
    for (const auto& asset : assets) {
        if (keyForPath(asset.displayPath) != displayKey) continue;
        if (!asset.rawPath.empty() && keyForPath(asset.rawPath) != displayKey)
            paths.push_back(asset.rawPath);
        break;
    }
    return paths;
}

enum class FolderFingerprintSource : std::uint8_t {
    Unverified = 0,
    ExplorerOrder,
    FullScan
};

struct FolderFileFingerprint {
    LogicalPathKey logicalPathKey;
    FileIdentityRecord identity;
    std::wstring path;
    std::uint64_t fileSize = 0u;
    std::uint64_t modified = 0u;
    std::uint64_t created = 0u;
    FolderFingerprintSource source = FolderFingerprintSource::Unverified;
};

struct FolderScanSnapshot {
    PathCasePolicy pathCasePolicy = PathCasePolicy::Unknown;
    std::wstring capturedWorkingDirectory;
    std::wstring requestedPath;
    bool scanSucceeded = false;
    bool cancelled = false;
    bool truncated = false;
    bool directoryEnumerationComplete = false;
    bool currentPathInjected = false;
    std::size_t injectedCurrentIndex = (std::numeric_limits<std::size_t>::max)();
    std::uint32_t errorCode = 0u;
    std::vector<std::wstring> files;
    // One byte per files[] entry. Computed during the background folder scan so
    // normal left/right navigation can decide whether sequence mode is available
    // in O(1) instead of rescanning the entire folder on the UI thread.
    std::vector<std::uint8_t> sequenceCandidates;
    std::vector<FolderFileFingerprint> fingerprints;
    // Raster files that share a stem with a RAW file in the same folder.
    // Built during the one background directory scan so navigation never has
    // to probe the filesystem again just to identify a RAW companion.
    std::vector<std::wstring> rawRasterCompanionPaths;
    // A paired RAW is retained behind the browsed raster asset so opening and
    // processing can keep the JPG source while still knowing the camera file.
    // When preferRasterCompanion is disabled, files[] may contain both paths.
    std::vector<PhotoAsset> assets;
    std::size_t currentIndex = 0;
};

struct SequenceDetection {
    std::vector<std::wstring> frames;
    std::vector<std::uint64_t> frameNumbers;
    std::size_t currentIndex = 0;
    std::wstring prefix;
    std::wstring suffix;
    std::size_t minimumDigits = 0;
    std::size_t maximumDigits = 0;
};

enum class BrowseSortMode : int {
    FollowExplorer = 0,
    NameAscending = 1,
    NameDescending = 2,
    ModifiedTimeDescending = 3,
    ModifiedTimeAscending = 4,
    SizeDescending = 5,
    SizeAscending = 6,
};

// Shared deterministic name ordering used by folder scans and derived path lists.
void SortImagePathsNaturally(std::vector<std::wstring>& files);

// Returns one candidate flag per input path. An empty result for a non-empty
// input means the supplied scan was cancelled before indexing completed.
std::vector<std::uint8_t> IndexFolderSequenceCandidates(
    const std::vector<std::wstring>& files,
    const std::function<bool()>& shouldCancel = {});

// Explorer order is a transient navigation aid.  It is deliberately kept
// separate from FolderScanSnapshot: the latter is the Qiewer-owned directory
// index, while this value-only record is a bounded copy of one verified Shell
// view.  The constants are starting policy values, not a product contract.
constexpr std::size_t kExplorerOrderWindowTargetSize = 512u;
constexpr std::size_t kExplorerOrderWindowBackwardLimit = 256u;
constexpr std::size_t kExplorerOrderWindowForwardLimit = 256u;
constexpr std::size_t kExplorerOrderWindowInvalidIndex =
    (std::numeric_limits<std::size_t>::max)();

enum class ExplorerOrderWindowReason : std::uint8_t {
    OrderWindowHit = 0,
    OrderWindowExtend,
    NoSourceWindow,
    SourceWindowNotFound,
    SourceWindowAmbiguous,
    SourceDirectoryMismatch,
    CurrentItemMismatch,
    NoFocusedItem,
    CurrentItemNotSelected,
    SortUnavailable,
    SortChanged,
    ViewChanged,
    ItemPathUnavailable,
    Cancelled,
    ComUnavailable,
    InvalidRequest,
};

// Returns the bounded range [beginIndex, endIndex) and the current item index
// used by the Explorer window policy.  This pure helper is also used by the
// executable file-scan tests so the edge and quota rules stay independent of
// COM availability.
struct ExplorerOrderWindowRange {
    std::size_t beginIndex = 0u;
    std::size_t endIndex = 0u;
    std::size_t currentIndex = kExplorerOrderWindowInvalidIndex;
};

ExplorerOrderWindowRange ComputeExplorerOrderWindowRange(
    std::size_t totalItemCount,
    std::size_t currentIndex,
    std::size_t targetSize = kExplorerOrderWindowTargetSize,
    std::size_t backwardLimit = kExplorerOrderWindowBackwardLimit,
    std::size_t forwardLimit = kExplorerOrderWindowForwardLimit) noexcept;

struct ExplorerOrderWindowRequest {
    std::wstring directory;
    std::wstring currentPath;
    // The HWND is captured by the startup caller while the original Explorer
    // window is foreground.  The scan worker validates it against the live
    // Shell view. Only explicit internal Open permits directory-source discovery.
    std::uintptr_t sourceWindowHandle = 0u;
    // Explicit internal Open follows one unambiguous matching Explorer directory.
    bool discoverDirectorySource = false;
    std::size_t targetWindowSize = kExplorerOrderWindowTargetSize;
    std::size_t backwardLimit = kExplorerOrderWindowBackwardLimit;
    std::size_t forwardLimit = kExplorerOrderWindowForwardLimit;

    // Set extend=true only when a previous authoritative window is being
    // extended.  The old center path/index and sort signature are provenance
    // checks; they do not retain any COM object.
    bool extend = false;
    // Validate retained source/sort metadata without reading another path window.
    bool validateOnly = false;
    // Reacquire around the viewer current item after a verified sort change.
    bool refreshCurrent = false;
    bool extendForward = true;
    std::size_t previousWindowStartIndex = kExplorerOrderWindowInvalidIndex;
    std::size_t previousWindowEndIndex = kExplorerOrderWindowInvalidIndex;
    std::size_t previousCenterIndex = kExplorerOrderWindowInvalidIndex;
    std::wstring previousCenterPath;
    std::wstring previousSortSignature;
    std::wstring sourceAnchorPath;
    std::size_t sourceAnchorIndex = kExplorerOrderWindowInvalidIndex;
    std::size_t previousTotalItemCount = 0u;
};

struct ExplorerOrderWindowItem {
    std::wstring displayPath;
    std::size_t explorerIndex = kExplorerOrderWindowInvalidIndex;
    LogicalPathKey logicalPathKey;
    bool regularFile = false;
};

struct ExplorerOrderWindow {
    std::vector<ExplorerOrderWindowItem> items;
    std::wstring directory;
    std::wstring currentPath;
    std::wstring sortSignature;
    std::wstring sourceAnchorPath;
    std::size_t sourceAnchorIndex = kExplorerOrderWindowInvalidIndex;
    std::uintptr_t sourceWindowHandle = 0u;
    std::size_t totalItemCount = 0u;
    std::size_t windowStartIndex = 0u;
    std::size_t windowEndIndex = 0u;
    std::size_t currentExplorerIndex = kExplorerOrderWindowInvalidIndex;
    std::size_t currentWindowOffset = kExplorerOrderWindowInvalidIndex;
    ExplorerOrderWindowReason reason = ExplorerOrderWindowReason::InvalidRequest;
    bool authoritative = false;
    bool extension = false;

    bool usable() const noexcept {
        return authoritative && !items.empty() &&
            reason != ExplorerOrderWindowReason::Cancelled;
    }
};

bool IsDesktopPhysicalDirectory(const std::wstring& directory);

// Acquires one bounded copy of the verified source view.  An extension request
// reads only the next edge batch and returns those paths with global Explorer
// indices; the caller owns merging them into its transient window.  Every COM
// interface is released before this function returns.
ExplorerOrderWindow AcquireExplorerOrderWindow(
    const ExplorerOrderWindowRequest& request,
    const std::function<bool()>& shouldCancel = {});

// Human-readable diagnostic tokens used by the existing browse logging.  A
// failure maps to ORDER_FALLBACK_LOCAL while the detail token identifies the
// failed provenance check.
const wchar_t* ExplorerOrderWindowReasonName(ExplorerOrderWindowReason reason) noexcept;
const wchar_t* ExplorerOrderWindowReasonDetail(ExplorerOrderWindowReason reason) noexcept;

FolderScanSnapshot ScanImageFolder(
    const std::wstring& currentPath,
    bool preferRasterCompanion,
    const std::function<bool()>& shouldCancel = {});
FolderScanSnapshot ScanImageFolder(
    const std::wstring& currentPath,
    bool preferRasterCompanion,
    BrowseSortMode sortMode,
    const std::function<bool()>& shouldCancel = {});
FolderScanSnapshot ScanImageFolder(
    const std::wstring& currentPath,
    bool preferRasterCompanion,
    bool includeCurrentIfMissing,
    const std::function<bool()>& shouldCancel);
FolderScanSnapshot ScanImageFolder(
    const std::wstring& currentPath,
    bool preferRasterCompanion,
    bool includeCurrentIfMissing,
    BrowseSortMode sortMode,
    const std::function<bool()>& shouldCancel);
// Lightweight first-pass browse index used only to make very large folders
// navigable immediately. It deliberately avoids Explorer COM order, PBR indexing
// and sequence analysis; the normal ScanImageFolder pass enriches/replaces it later.
FolderScanSnapshot ScanImageFolderNavigationList(
    const std::wstring& currentPath,
    bool preferRasterCompanion,
    BrowseSortMode sortMode,
    const std::function<bool()>& shouldCancel = {});
SequenceDetection DetectImageSequence(
    const std::vector<std::wstring>& files,
    const std::wstring& currentPath);

}  // namespace fasticc
