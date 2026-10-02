#pragma once
#include "file_identity.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace fasticc {

struct PhotoAsset {
    std::wstring displayPath;
    std::wstring rawPath;
};

struct FolderFileFingerprint {
    LogicalPathKey logicalPathKey;
    FileIdentityRecord identity;
    std::wstring path;
    std::uint64_t fileSize = 0u;
    std::uint64_t modified = 0u;
    std::uint64_t created = 0u;
};

struct FolderScanSnapshot {
    PathCasePolicy pathCasePolicy = PathCasePolicy::Unknown;
    std::wstring capturedWorkingDirectory;
    std::wstring requestedPath;
    bool scanSucceeded = false;
    bool cancelled = false;
    bool truncated = false;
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
