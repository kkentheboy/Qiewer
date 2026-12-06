#pragma once

#include "file_identity.h"
#include "file_scan.h"
#include "image_format_policy.h"
#include "image_types.h"
#include "raw_jpeg_browse_preference.h"
#include "ui_async_gate.h"

#include <shlwapi.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <limits>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include <filesystem>
#include <cwctype>

namespace fasticc {

enum class ThumbnailSortMode : std::uint8_t {
    Explorer = 0, NameAscending, NameDescending, CreatedDescending, CreatedAscending,
    ModifiedDescending, ModifiedAscending, SizeDescending, SizeAscending,
    PixelCountDescending, PixelCountAscending, WidthDescending, WidthAscending,
    HeightDescending, HeightAscending, ExtensionAscending, ExtensionDescending,
    AspectRatioDescending, AspectRatioAscending
};

enum class ThumbnailOrientationFilter : std::uint8_t { Any = 0, Landscape, Portrait, Square };

enum class FolderEnumerationState : std::uint8_t {
    Pending = 0,
    FilenameComplete,
    MergeConflict,
    Truncated,
    IdentityVerified
};

enum ThumbnailTypeFilterMask : std::uint32_t {
    kThumbnailTypeMaskNone = 0u,
    kThumbnailTypeMaskJpg  = 1u << 0,
    kThumbnailTypeMaskPng  = 1u << 1,
    kThumbnailTypeMaskWebp = 1u << 2,
    kThumbnailTypeMaskGif  = 1u << 3,
    kThumbnailTypeMaskTiff = 1u << 4,
    kThumbnailTypeMaskPsd  = 1u << 5,
    kThumbnailTypeMaskRaw  = 1u << 6,
    kThumbnailTypeMaskHdr  = 1u << 7,
    kThumbnailTypeMaskVec  = 1u << 8,
    kThumbnailTypeMask3d   = 1u << 9,
    kThumbnailTypeMaskPdf  = 1u << 10,
};

struct ThumbnailFilterState {
    std::wstring filenameQuery;
    std::wstring extension;
    std::uint32_t typeMask = 0u;
    std::vector<std::wstring> excludeKeywords;
    std::vector<std::wstring> exactExtensions;
    int createdWithinDays = 0;
    int modifiedWithinDays = 0;
    std::uint64_t createdAfterFileTime = 0u;
    std::uint64_t createdBeforeFileTime = 0u;
    std::uint64_t modifiedAfterFileTime = 0u;
    std::uint64_t modifiedBeforeFileTime = 0u;
    std::uint64_t minimumBytes = 0u;
    std::uint64_t maximumBytes = 0u;
    std::uint32_t minimumWidth = 0u;
    std::uint32_t maximumWidth = 0u;
    std::uint32_t minimumHeight = 0u;
    std::uint32_t maximumHeight = 0u;
    std::uint32_t minimumLongEdge = 0u;
    std::uint32_t maximumLongEdge = 0u;
    std::uint64_t minimumPixels = 0u;
    std::uint64_t maximumPixels = 0u;
    ThumbnailOrientationFilter orientation = ThumbnailOrientationFilter::Any;
    int aspectClass = 0; // 0=any, 1=1:1, 2=4:3, 3=3:2, 4=16:9
    bool similarityEnabled = false;

    bool Active() const noexcept {
        return !filenameQuery.empty() || !extension.empty() || typeMask != 0u ||
            !excludeKeywords.empty() || !exactExtensions.empty() ||
            createdWithinDays > 0 || modifiedWithinDays > 0 ||
            createdAfterFileTime != 0u || createdBeforeFileTime != 0u ||
            modifiedAfterFileTime != 0u || modifiedBeforeFileTime != 0u ||
            minimumBytes || maximumBytes || minimumWidth || maximumWidth || minimumHeight || maximumHeight ||
            minimumLongEdge || maximumLongEdge ||
            minimumPixels || maximumPixels || orientation != ThumbnailOrientationFilter::Any || aspectClass != 0;
    }
};

struct ThumbnailFileMetadata {
    std::uint64_t fileSize = 0u;
    std::uint64_t modified = 0u;
    std::uint64_t created = 0u;
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    bool dimensionsKnown = false;
    bool dimensionsProbed = false;
};

struct ThumbnailSimilaritySignature {
    std::uint64_t dHash = 0u;
    // Keep a tiny luminance thumbnail in addition to dHash. dHash is intentionally
    // contrast/edge oriented and can tie on very different photos; the 8x8 grid
    // gives the ranker a cheap global-tone/shape signal without a full decode.
    std::array<std::uint8_t, 64> luminanceGrid{};
    std::array<std::uint16_t, 18> colorHistogram{};
    std::uint64_t fileSize = 0u;
    std::uint64_t modified = 0u;
    bool valid = false;
};

struct PostDeleteBrowseSelection {
    std::wstring deletedPath;
    int direction = 1;
};

struct FolderScanRequest {
    std::uint64_t generation = 0u;
    UiAsyncTicket ticket;
    std::wstring path;
    bool preferRasterCompanion = true;
    bool includeCurrentIfMissing = true;
    bool refresh = false;
    bool reconcile = false;
    std::optional<PostDeleteBrowseSelection> postDeleteSelection;
    bool thumbnailOnly = false;
    // Reuse the existing folder-scan worker for optional recursive filename search.
    // No UI-thread recursion and no second scheduler/scan authority.
    bool thumbnailRecursiveSearch = false;
    std::wstring thumbnailSearchQuery;
    bool invalidateThumbnailRecursiveSearchCacheRoot = false;
    BrowseSortMode sortMode = BrowseSortMode::FollowExplorer;
    std::vector<std::pair<std::wstring, FileIdentityRecord>> refreshCacheBaselines;
};

struct InitialPathResolveRequest {
    bool coldLaunchFirstFrame = false;
    std::uint64_t generation = 0u;
    UiAsyncTicket ticket;
    std::wstring requestedPath;
    bool preferRasterCompanion = true;
    bool rawJpegGroupBrowse = false;
    bool rawJpegPreferRaw = false;
    std::wstring monitorProfilePath;
    UINT maximumEdge = 0u;
    // A non-empty value represents one already-ordered external input source.
    // The initial-path owner transports this collection; it does not create a
    // second navigation or generation authority.  Empty means the legacy
    // single-path request.
    std::vector<std::wstring> orderedInputPaths;
    // Raw transport count, including entries rejected before the accepted
    // ordered source is installed.  This is presentation/diagnostic metadata,
    // not a collection size authority.
    std::size_t inputCount = 0u;
};

struct ExplorerOrderWork {
    std::uint64_t generation = 0u;
    std::uint64_t serial = 0u;
    UiAsyncTicket ticket;
    ExplorerOrderWindowRequest request;
};

// Owns folder discovery / refresh and initial-path resolution state. ViewerApp
// decides how completed scans affect UI, while the runtime owns generations,
// cancellation authority, request queues and folder indexes.
class FolderBrowseRuntime {
public:
    enum class ScanKind { Ordinary, ThumbnailDirectory, ThumbnailRecursive };
    ~FolderBrowseRuntime() {
        RequestInitialPathWorkerStop(); JoinInitialPathWorker();
        RequestScanWorkerStop(); JoinScanWorker();
        RequestOrderWorkerStop(); JoinOrderWorker();
        RequestSimilarityWorkersStop(); JoinSimilarityWorkers();
    }
    // ---- Scan authority / status ----
    std::uint64_t CurrentScanGeneration() const noexcept { return scanGeneration_.load(std::memory_order_acquire); }
    std::uint64_t NextScanGeneration() noexcept {
        const auto generation = scanGeneration_.fetch_add(1u, std::memory_order_acq_rel) + 1u;
        pendingScanKind_ = ScanKind::Ordinary;
        ResetEnumerationState(generation);
        return generation;
    }
    FolderEnumerationState CurrentEnumerationState() const noexcept {
        return enumerationState_;
    }
    std::uint64_t CurrentEnumerationGeneration() const noexcept {
        return enumerationGeneration_;
    }
    bool NavigationEnumerationTruncated() const noexcept {
        return enumerationGeneration_ == scanGeneration_.load(std::memory_order_acquire) &&
            enumerationState_ == FolderEnumerationState::Truncated;
    }
    void SetNavigationEnumerationTruncated(bool truncated) noexcept {
        if (truncated) {
            enumerationGeneration_ = scanGeneration_.load(std::memory_order_relaxed);
            enumerationState_ = FolderEnumerationState::Truncated;
        }
    }
    bool HasFullScanIdentityAuthority() const noexcept {
        return enumerationGeneration_ == scanGeneration_.load(std::memory_order_acquire) &&
            enumerationState_ == FolderEnumerationState::IdentityVerified;
    }
    bool HasNavigationEnumerationCommitted(std::uint64_t generation) const noexcept {
        return enumerationGeneration_ == generation &&
            (enumerationState_ == FolderEnumerationState::FilenameComplete ||
             enumerationState_ == FolderEnumerationState::MergeConflict ||
             enumerationState_ == FolderEnumerationState::IdentityVerified ||
             enumerationState_ == FolderEnumerationState::Truncated);
    }
    void ResetEnumerationState(std::uint64_t generation) noexcept {
        enumerationGeneration_ = generation;
        enumerationState_ = FolderEnumerationState::Pending;
    }
    void CommitEnumerationState(std::uint64_t generation, FolderEnumerationState state) noexcept {
        if (generation == 0u || generation != scanGeneration_.load(std::memory_order_acquire)) return;
        enumerationGeneration_ = generation;
        enumerationState_ = state;
    }
    UiAsyncTicket BeginScanAuthority(std::wstring identity) { return scanGate_.Begin(std::move(identity)); }
    bool CanCommitScan(const UiAsyncTicket& ticket) const { return scanGate_.CanCommit(ticket); }
    template<class Deliver>
    bool DeliverScanIfCurrent(const UiAsyncTicket& ticket, Deliver&& deliver) const {
        return scanGate_.DeliverIfCurrent(ticket, std::forward<Deliver>(deliver));
    }
    void CancelScanAuthority() noexcept { scanGate_.Cancel(); }

    bool FolderRefreshInProgress() const noexcept { return folderRefreshInProgress_; }
    void SetFolderRefreshInProgress(bool value) noexcept { folderRefreshInProgress_ = value; }
    bool FolderScanPending() const noexcept { return folderScanPending_; }
    PathCasePolicy CompleteFolderProjectionPolicy() const noexcept {
        return completeFolderProjectionGeneration_ == CurrentScanGeneration()
            ? completeFolderProjectionPolicy_ : PathCasePolicy::Unknown;
    }
    void SetCompleteFolderProjection(PathCasePolicy policy) noexcept {
        completeFolderProjectionGeneration_ = CurrentScanGeneration();
        completeFolderProjectionPolicy_ = policy;
    }
    std::uint64_t NextThumbnailScanGeneration() noexcept {
        const auto policy = CompleteFolderProjectionPolicy();
        const auto previousState = CurrentEnumerationState();
        const auto generation = NextScanGeneration();
        // A picker request advances the shared worker ticket, while the
        // committed ordinary browse list and its membership stay in place.
        // Preserve the prior ordinary enumeration state without letting a
        // thumbnail scan upgrade it to IdentityVerified.
        SetCompleteFolderProjection(policy);
        CommitEnumerationState(generation, previousState);
        return generation;
    }
    void SetLiveFolderReconcile(std::uint64_t generation) noexcept {
        liveFolderReconcileGeneration_ = generation;
    }
    bool IsLiveFolderReconcile() const noexcept {
        return liveFolderReconcileGeneration_ != 0u &&
            liveFolderReconcileGeneration_ == CurrentScanGeneration();
    }
    // UI-thread projection of the current request, including after worker take.
    ScanKind PendingScanKind() const noexcept { return pendingScanKind_; }
    void SetFolderScanPending(bool value) noexcept { folderScanPending_ = value; }
    // A settings change made while Sequence owns playback cannot dispatch a
    // folder scan.  Keep only this derived request bit in the folder owner so
    // the Normal workspace can retry the existing scan authority later.
    void RequestRawJpegGroupProjectionRefresh() noexcept {
        rawJpegGroupProjectionRefreshPending_ = true;
    }
    bool RawJpegGroupProjectionRefreshPending() const noexcept {
        return rawJpegGroupProjectionRefreshPending_;
    }
    void ConsumeRawJpegGroupProjectionRefresh() noexcept {
        rawJpegGroupProjectionRefreshPending_ = false;
    }
    const std::wstring& PendingFolderPath() const noexcept { return pendingFolderPath_; }
    void SetPendingFolderPath(std::wstring path) { pendingFolderPath_ = std::move(path); }
    void ClearPendingFolderPath() noexcept { pendingFolderPath_.clear(); }

    // An explicit source is a committed, ordered input projection (for
    // example, a multi-file external drop).  FolderBrowseRuntime owns the
    // projection; ViewerApp may copy it into its existing files_ presentation
    // vector but must not create another source owner.  Installation reuses
    // the existing scan/ticket authority and does not mint a generation.
    // Empty installation is rejected so a failed/empty input cannot erase the
    // currently committed source.
    bool InstallExplicitInputSource(std::vector<std::wstring> orderedPaths) {
        if (orderedPaths.empty()) return false;

        // Retire any scan/order result that was admitted for the previous
        // source.  The caller may still advance the existing scan generation
        // when starting the next normal source; this owner-level cancellation
        // is sufficient to make the old ticket non-committable without
        // introducing a second generation.
        CancelScanAuthority();
        explicitInputSource_ = std::move(orderedPaths);

        pendingFolderPath_.clear();
        deferredFolderScanPath_.clear();
        deferredFolderScanGeneration_ = 0u;
        deferredFolderScanMessageQueued_ = false;
        folderScanPending_ = false;

        // The Explorer order worker may already have taken a request.  Its
        // copied ticket is retired above; clear only the still-queued request
        // and the retained owner projection here.  ViewerApp's serial and
        // mailbox state remain its responsibility.
        {
            std::lock_guard<std::mutex> lock(orderMutex_);
            orderPending_.reset();
        }
        orderWindow_ = {};
        orderContext_ = {};
        orderSource_ = 0u;
        directoryOrderSource_ = false;
        navigationIndex_.clear();

        // An explicit source has no trusted folder companion/group evidence.
        // Keep the folder fingerprint owner intact, but retire these derived
        // projections until a complete folder scan rebuilds them.
        ClearCompanionIndex();
        rawJpegGroupProjectionRefreshPending_ = false;
        return true;
    }

    void ClearExplicitInputSource() noexcept { explicitInputSource_.clear(); }
    bool HasExplicitInputSource() const noexcept { return !explicitInputSource_.empty(); }
    const std::vector<std::wstring>& ExplicitInputSource() const noexcept {
        return explicitInputSource_;
    }

    // These mutations keep a committed external collection aligned with an
    // already-existing result or removal.  They mutate only the owner source
    // projection; scan generation and UI current-index authority stay with
    // their existing owners.
    bool ReplaceExplicitInputSourcePath(std::size_t index, std::wstring path) {
        if (path.empty() || index >= explicitInputSource_.size()) return false;
        explicitInputSource_[index] = std::move(path);
        return true;
    }
    bool RemoveExplicitInputSourcePath(std::size_t index) {
        if (index >= explicitInputSource_.size()) return false;
        explicitInputSource_.erase(explicitInputSource_.begin() + static_cast<std::ptrdiff_t>(index));
        return true;
    }

    // ---- Deferred scan message bookkeeping ----
    const std::wstring& DeferredFolderScanPath() const noexcept { return deferredFolderScanPath_; }
    std::uint64_t DeferredFolderScanGeneration() const noexcept { return deferredFolderScanGeneration_; }
    bool DeferredFolderScanMessageQueued() const noexcept { return deferredFolderScanMessageQueued_; }
    void SetDeferredFolderScan(std::wstring path, std::uint64_t generation) {
        deferredFolderScanPath_ = std::move(path);
        deferredFolderScanGeneration_ = generation;
    }
    bool MarkDeferredFolderScanMessageQueued() noexcept {
        if (deferredFolderScanMessageQueued_) return false;
        deferredFolderScanMessageQueued_ = true;
        return true;
    }
    void ClearDeferredFolderScanMessageQueued() noexcept { deferredFolderScanMessageQueued_ = false; }
    std::optional<std::pair<std::wstring, std::uint64_t>> TakeDeferredFolderScan() {
        if (deferredFolderScanPath_.empty() || deferredFolderScanGeneration_ == 0u) return std::nullopt;
        auto result = std::make_pair(std::move(deferredFolderScanPath_), deferredFolderScanGeneration_);
        deferredFolderScanPath_.clear();
        deferredFolderScanGeneration_ = 0u;
        deferredFolderScanMessageQueued_ = false;
        return result;
    }

    // ---- In-app thumbnail browser navigation/query state ----
    void InitializeThumbnailNavigation(const std::wstring& directory,
                                       const std::wstring& recentSerialized,
                                       const std::wstring& frequentSerialized) {
        if (thumbnailNavigationInitialized_) return;
        thumbnailNavigationInitialized_ = true;
        thumbnailDirectory_ = directory;
        if (!directory.empty()) {
            thumbnailHistory_.push_back(directory);
            thumbnailVisitSession_ = 1u;
            TouchRecentFolder(directory);
        }
        DecodeRecentFolders(recentSerialized);
        DecodeFrequentFolders(frequentSerialized);
    }
    const std::wstring& ThumbnailDirectory() const noexcept { return thumbnailDirectory_; }
    const std::vector<std::wstring>& ThumbnailRecentFolders() const noexcept { return thumbnailRecentFolders_; }
    std::vector<std::wstring> ThumbnailFrequentFolders() const {
        std::vector<std::pair<std::wstring,int>> ranked;
        ranked.reserve(thumbnailFrequentCounts_.size());
        for (const auto& entry : thumbnailFrequentCounts_) if (entry.second > 0) ranked.push_back(entry);
        std::stable_sort(ranked.begin(), ranked.end(), [&](const auto& a, const auto& b) {
            if (a.second != b.second) return a.second > b.second;
            // Equal-frequency rows must not reshuffle merely because navigation
            // touched the legacy Recent list. Use a deterministic natural path
            // tie-break so only actual image-open counts affect ranking.
            const std::wstring ad = thumbnailFrequentDisplay_.count(a.first) ? thumbnailFrequentDisplay_.at(a.first) : a.first;
            const std::wstring bd = thumbnailFrequentDisplay_.count(b.first) ? thumbnailFrequentDisplay_.at(b.first) : b.first;
            const int logical = StrCmpLogicalW(ad.c_str(), bd.c_str());
            return logical != 0 ? logical < 0 : _wcsicmp(ad.c_str(), bd.c_str()) < 0;
        });
        std::vector<std::wstring> out;
        for (const auto& entry : ranked) { if (out.size() >= 8u) break; out.push_back(entry.first); }
        return out;
    }
    bool NavigateThumbnailDirectory(std::wstring directory, bool pushHistory = true) {
        if (directory.empty()) return false;
        directory = std::filesystem::path(directory).lexically_normal().wstring();
        if (pushHistory) {
            if (thumbnailHistoryCursor_ + 1u < thumbnailHistory_.size())
                thumbnailHistory_.erase(thumbnailHistory_.begin() + static_cast<std::ptrdiff_t>(thumbnailHistoryCursor_ + 1u), thumbnailHistory_.end());
            if (thumbnailHistory_.empty() || FolderKey(thumbnailHistory_.back()) != FolderKey(directory)) thumbnailHistory_.push_back(directory);
            thumbnailHistoryCursor_ = thumbnailHistory_.empty() ? 0u : thumbnailHistory_.size() - 1u;
        }
        thumbnailDirectory_ = std::move(directory);
        ++thumbnailVisitSession_;
        TouchRecentFolder(thumbnailDirectory_);
        return true;
    }
    std::optional<std::wstring> ThumbnailBackFolder() {
        if (thumbnailHistory_.empty() || thumbnailHistoryCursor_ == 0u) return std::nullopt;
        --thumbnailHistoryCursor_;
        NavigateThumbnailDirectory(thumbnailHistory_[thumbnailHistoryCursor_], false);
        return thumbnailDirectory_;
    }
    std::optional<std::wstring> ThumbnailForwardFolder() {
        if (thumbnailHistory_.empty() || thumbnailHistoryCursor_ + 1u >= thumbnailHistory_.size()) return std::nullopt;
        ++thumbnailHistoryCursor_;
        NavigateThumbnailDirectory(thumbnailHistory_[thumbnailHistoryCursor_], false);
        return thumbnailDirectory_;
    }
    bool ThumbnailCanGoBack() const noexcept { return !thumbnailHistory_.empty() && thumbnailHistoryCursor_ > 0u; }
    bool ThumbnailCanGoForward() const noexcept { return !thumbnailHistory_.empty() && thumbnailHistoryCursor_ + 1u < thumbnailHistory_.size(); }
    void RecordThumbnailFolderFileOpen(const std::wstring& directory) {
        if (directory.empty()) return;
        // Count actual image opens, not merely one visit per folder session.
        // Opening three images from the same folder must contribute three uses.
        const std::wstring key = FolderKey(directory);
        auto found = thumbnailFrequentCounts_.find(key);
        if (found == thumbnailFrequentCounts_.end()) thumbnailFrequentCounts_[key] = 1;
        else ++found->second;
        thumbnailFrequentDisplay_[key] = directory;
        TouchRecentFolder(directory);
    }
    std::wstring EncodeThumbnailRecentFolders() const {
        std::wstring out;
        for (const auto& path : thumbnailRecentFolders_) { if (!out.empty()) out += L"|"; out += path; }
        return out;
    }
    std::wstring EncodeThumbnailFrequentFolders() const {
        std::wstring out;
        for (const auto& entry : thumbnailFrequentCounts_) {
            const auto display = thumbnailFrequentDisplay_.find(entry.first);
            if (display == thumbnailFrequentDisplay_.end()) continue;
            if (!out.empty()) out += L"|";
            out += display->second + L"\t" + std::to_wstring(entry.second);
        }
        return out;
    }
    ThumbnailFilterState& ThumbnailFilter() noexcept { return thumbnailFilter_; }
    const ThumbnailFilterState& ThumbnailFilter() const noexcept { return thumbnailFilter_; }
    ThumbnailSortMode ThumbnailSort() const noexcept { return thumbnailSort_; }
    void SetThumbnailSort(ThumbnailSortMode value) noexcept { thumbnailSort_ = value; }
    const std::wstring& ThumbnailSimilarityReferencePath() const noexcept { return thumbnailSimilarityReferencePath_; }
    void SetThumbnailSimilarityReferencePath(std::wstring path) { thumbnailSimilarityReferencePath_ = std::move(path); }
    void ClearThumbnailFilter() {
        // Search and similarity are top-level controls, not members of the Filter
        // pop-up. "清除全部筛选" must not silently clear either of them.
        const std::wstring query = thumbnailFilter_.filenameQuery;
        const bool similarity = thumbnailFilter_.similarityEnabled;
        thumbnailFilter_ = ThumbnailFilterState{};
        thumbnailFilter_.filenameQuery = query;
        thumbnailFilter_.similarityEnabled = similarity;
    }

    void UpsertThumbnailMetadata(const std::wstring& path, const ThumbnailFileMetadata& metadata) {
        if (path.empty()) return;
        thumbnailMetadata_[KeyForPath(path)] = metadata;
    }
    void UpsertThumbnailMetadata(const LogicalPathKey& key, const ThumbnailFileMetadata& metadata) {
        if (!key.empty()) thumbnailMetadata_[key] = metadata;
    }
    std::optional<ThumbnailFileMetadata> FindThumbnailMetadata(const std::wstring& path) const {
        const auto found = thumbnailMetadata_.find(KeyForPath(path));
        return found == thumbnailMetadata_.end() ? std::nullopt : std::optional<ThumbnailFileMetadata>(found->second);
    }
    std::optional<ThumbnailFileMetadata> FindThumbnailMetadata(const LogicalPathKey& key) const {
        const auto found = thumbnailMetadata_.find(key);
        return found == thumbnailMetadata_.end() ? std::nullopt : std::optional<ThumbnailFileMetadata>(found->second);
    }
    void UpdateThumbnailDimensions(const std::wstring& path, std::uint32_t width, std::uint32_t height) {
        if (path.empty() || width == 0u || height == 0u) return;
        auto& metadata = thumbnailMetadata_[KeyForPath(path)];
        metadata.width = width; metadata.height = height; metadata.dimensionsKnown = true; metadata.dimensionsProbed = true;
    }

    // Similarity workers consume only already-decoded thumbnail/proxy pixels. They never
    // touch the filesystem or invoke a full-resolution decoder.
    void EnsureSimilarityWorkersStarted(std::function<void()> notify) {
        std::lock_guard<std::mutex> lock(similarityMutex_);
        similarityNotify_ = std::move(notify);
        if (!similarityThreads_.empty()) return;
        similarityStop_ = false;
        for (std::size_t i = 0; i < 2u; ++i) similarityThreads_.emplace_back([this] { SimilarityWorkerLoop(); });
    }
    // Test-only synchronization seam. The callback runs outside
    // similarityMutex_ and cannot mutate runtime state; it only makes the
    // generation hand-off race deterministic in the existing unit target.
    void SetSimilarityBeforeComputeHookForTest(std::function<void(std::uint64_t)> hook) {
        std::lock_guard<std::mutex> lock(similarityMutex_);
        similarityBeforeComputeHook_ = std::move(hook);
    }
    std::uint64_t AdvanceSimilarityGeneration() {
        std::lock_guard<std::mutex> lock(similarityMutex_);
        const auto generation = similarityGeneration_.fetch_add(1u, std::memory_order_acq_rel) + 1u;
        similarityQueue_.clear();
        similarityQueuedKeys_.clear();
        similarityNotificationQueued_.store(false, std::memory_order_release);
        return generation;
    }
    std::uint64_t SimilarityGeneration() const noexcept { return similarityGeneration_.load(std::memory_order_acquire); }
    void QueueSimilarity(const std::wstring& path, const std::shared_ptr<DecodedImage>& image,
                         std::uint64_t fileSize, std::uint64_t modified, std::uint64_t generation) {
        if (path.empty() || !image || image->width == 0u || image->height == 0u) return;
        const LogicalPathKey key = KeyForPath(path);
        {
            std::lock_guard<std::mutex> lock(similarityMutex_);
            // Generation, queue and dedup registration are one synchronized
            // transition. A caller that observed the old generation before
            // AdvanceSimilarityGeneration() acquired this lock cannot append
            // stale work after the new queue has been cleared.
            if (generation != similarityGeneration_.load(std::memory_order_acquire)) return;
            const auto cached = similarityCache_.find(key);
            if (cached != similarityCache_.end() && cached->second.valid && cached->second.fileSize == fileSize && cached->second.modified == modified) return;
            const auto queued = similarityQueuedKeys_.find(key);
            if (queued != similarityQueuedKeys_.end() && queued->second == generation) return;
            similarityQueuedKeys_[key] = generation;
            similarityQueue_.push_back(SimilarityWork{generation, path, key, image, fileSize, modified});
        }
        similarityCondition_.notify_one();
    }
    std::optional<ThumbnailSimilaritySignature> FindSimilaritySignature(const std::wstring& path,
        std::uint64_t fileSize, std::uint64_t modified) const {
        std::lock_guard<std::mutex> lock(similarityMutex_);
        const auto found = similarityCache_.find(KeyForPath(path));
        if (found == similarityCache_.end() || !found->second.valid ||
            found->second.fileSize != fileSize || found->second.modified != modified) return std::nullopt;
        return found->second;
    }
    std::size_t SimilarityReadyCount(const std::vector<std::wstring>& paths) const {
        std::lock_guard<std::mutex> lock(similarityMutex_);
        std::size_t ready = 0u;
        for (const auto& path : paths) {
            const auto meta = thumbnailMetadata_.find(KeyForPath(path));
            const auto sig = similarityCache_.find(KeyForPath(path));
            if (meta != thumbnailMetadata_.end() && sig != similarityCache_.end() && sig->second.valid &&
                sig->second.fileSize == meta->second.fileSize && sig->second.modified == meta->second.modified) ++ready;
        }
        return ready;
    }
    void AcknowledgeSimilarityNotification() noexcept { similarityNotificationQueued_.store(false, std::memory_order_release); }
    void RequestSimilarityWorkersStop() {
        {
            std::lock_guard<std::mutex> lock(similarityMutex_);
            similarityStop_ = true;
            similarityQueue_.clear();
            similarityQueuedKeys_.clear();
            similarityNotificationQueued_.store(false, std::memory_order_release);
        }
        similarityCondition_.notify_all();
    }
    void JoinSimilarityWorkers() {
        for (auto& worker : similarityThreads_) if (worker.joinable()) worker.join();
        similarityThreads_.clear();
    }

    // ---- Initial-path authority / feedback ----
    std::uint64_t CurrentInitialPathGeneration() const noexcept { return initialPathGeneration_.load(std::memory_order_acquire); }
    std::uint64_t NextInitialPathGeneration() noexcept { return initialPathGeneration_.fetch_add(1u, std::memory_order_acq_rel) + 1u; }
    UiAsyncTicket BeginInitialPathAuthority(std::wstring identity) { return initialPathGate_.Begin(std::move(identity)); }
    bool CanCommitInitialPath(const UiAsyncTicket& ticket) const { return initialPathGate_.CanCommit(ticket); }
    template<class Deliver>
    bool DeliverInitialPathIfCurrent(const UiAsyncTicket& ticket, Deliver&& deliver) const {
        return initialPathGate_.DeliverIfCurrent(ticket, std::forward<Deliver>(deliver));
    }
    void CancelInitialPathAuthority() noexcept { initialPathGate_.Cancel(); }
    bool InitialPathResolvePending() const noexcept { return initialPathResolvePending_; }
    std::uint64_t InitialPathFeedbackGeneration() const noexcept { return initialPathFeedbackGeneration_; }
    void MarkInitialPathResolvePending(std::uint64_t generation) noexcept {
        initialPathResolvePending_ = true;
        initialPathFeedbackGeneration_ = generation;
    }
    void ClearInitialPathResolvePending() noexcept {
        initialPathResolvePending_ = false;
        initialPathFeedbackGeneration_ = 0u;
    }

    // ---- Initial-path worker queue / lifecycle ----
    template<class Worker>
    void StartInitialPathWorker(Worker&& worker) {
        initialPathResolveThread_ = std::thread(std::forward<Worker>(worker));
    }
    bool InitialPathWorkerJoinable() const noexcept { return initialPathResolveThread_.joinable(); }
    std::thread::native_handle_type InitialPathWorkerNativeHandle() { return initialPathResolveThread_.native_handle(); }
    void JoinInitialPathWorker() { if (initialPathResolveThread_.joinable()) initialPathResolveThread_.join(); }
    void ResumeInitialPathWorker() {
        std::lock_guard<std::mutex> lock(initialPathResolveMutex_);
        stopInitialPathResolveWorker_ = false;
    }
    void RequestInitialPathWorkerStop() {
        // A running resolver may be inside synchronous probing/decoding and
        // only observe its request ticket.  Retire the owner's authority
        // before waking the queue and joining so direct runtime destruction
        // cannot leave that worker waiting on an uncancelled ticket.
        initialPathGate_.Cancel();
        {
            std::lock_guard<std::mutex> lock(initialPathResolveMutex_);
            stopInitialPathResolveWorker_ = true;
            initialPathResolvePendingRequest_.reset();
        }
        initialPathResolveCondition_.notify_all();
    }
    bool WaitTakeInitialPathRequest(InitialPathResolveRequest& request) {
        std::unique_lock<std::mutex> lock(initialPathResolveMutex_);
        initialPathResolveCondition_.wait(lock, [this] {
            return stopInitialPathResolveWorker_ || initialPathResolvePendingRequest_.has_value();
        });
        if (stopInitialPathResolveWorker_) return false;
        request = std::move(*initialPathResolvePendingRequest_);
        initialPathResolvePendingRequest_.reset();
        return true;
    }
    void QueueInitialPathRequest(InitialPathResolveRequest request) {
        {
            std::lock_guard<std::mutex> lock(initialPathResolveMutex_);
            initialPathResolvePendingRequest_ = std::move(request);
        }
        initialPathResolveCondition_.notify_one();
    }
    void ClearPendingInitialPathRequest() {
        std::lock_guard<std::mutex> lock(initialPathResolveMutex_);
        initialPathResolvePendingRequest_.reset();
    }

    // ---- Scan worker queue / lifecycle ----
    template<class Worker>
    void StartScanWorker(Worker&& worker) { scanThread_ = std::thread(std::forward<Worker>(worker)); }
    bool ScanWorkerJoinable() const noexcept { return scanThread_.joinable(); }
    std::thread::native_handle_type ScanWorkerNativeHandle() { return scanThread_.native_handle(); }
    void JoinScanWorker() { if (scanThread_.joinable()) scanThread_.join(); }
    void ResumeScanWorker() {
        std::lock_guard<std::mutex> lock(scanMutex_);
        stopScanWorker_ = false;
    }
    void RequestScanWorkerStop() {
        // The active scan worker checks the FolderBrowseRuntime ticket between
        // filesystem operations.  Cancellation is part of this owner-level
        // stop transition, not a responsibility that callers must remember
        // before joining (including the destructor path).
        scanGate_.Cancel();
        {
            std::lock_guard<std::mutex> lock(scanMutex_);
            stopScanWorker_ = true;
            scanQueue_.clear();
        }
        scanCondition_.notify_all();
    }
    bool StopScanWorkerRequested() const {
        std::lock_guard<std::mutex> lock(scanMutex_);
        return stopScanWorker_;
    }
    void QueueLatestScan(FolderScanRequest request) {
        pendingScanKind_ = request.thumbnailRecursiveSearch ? ScanKind::ThumbnailRecursive
            : (request.thumbnailOnly ? ScanKind::ThumbnailDirectory : ScanKind::Ordinary);
        {
            std::lock_guard<std::mutex> lock(scanMutex_);
            scanQueue_.clear();
            scanQueue_.push_back(std::move(request));
        }
        scanCondition_.notify_one();
    }
    bool WaitTakeLatestScan(FolderScanRequest& request) {
        std::unique_lock<std::mutex> lock(scanMutex_);
        scanCondition_.wait(lock, [this] { return stopScanWorker_ || !scanQueue_.empty(); });
        if (stopScanWorker_) return false;
        request = std::move(scanQueue_.back());
        scanQueue_.clear();
        return true;
    }

    // Transient derived order window, under the same folder scan authority.
    // Its bounded executor runs independently of full-directory enrichment.
    ExplorerOrderWindow& OrderWindow() noexcept { return orderWindow_; }
    const ExplorerOrderWindow& OrderWindow() const noexcept { return orderWindow_; }
    void SetOrderSource(std::uintptr_t window) noexcept { orderSource_ = window; }
    std::uintptr_t OrderSource() const noexcept { return orderSource_; }
    void SetDirectoryOrderSource(bool value) noexcept { directoryOrderSource_ = value; }
    bool TakeDirectoryOrderSource() noexcept { return std::exchange(directoryOrderSource_, false); }
    void BindOrderSource(std::uintptr_t window) noexcept { orderContext_.request.sourceWindowHandle = window; }
    const ExplorerOrderWork& OrderContext() const noexcept { return orderContext_; }
    void SetOrderContext(ExplorerOrderWork work) { orderContext_ = std::move(work); orderWindow_ = {}; }
    void ReplaceNavigationIndex(std::unordered_map<LogicalPathKey, std::size_t> index) {
        navigationIndex_ = std::move(index);
    }
    std::optional<std::size_t> FindNavigationIndex(const LogicalPathKey& key) const {
        const auto found = navigationIndex_.find(key);
        return found == navigationIndex_.end() ? std::nullopt : std::optional<std::size_t>(found->second);
    }
    template<class Worker> void StartOrderWorker(Worker&& worker) {
        orderThread_ = std::thread(std::forward<Worker>(worker));
    }
    bool OrderWorkerJoinable() const noexcept { return orderThread_.joinable(); }
    std::thread::native_handle_type OrderWorkerNativeHandle() { return orderThread_.native_handle(); }
    void JoinOrderWorker() { if (orderThread_.joinable()) orderThread_.join(); }
    void RequestOrderWorkerStop() {
        { std::lock_guard<std::mutex> lock(orderMutex_); orderStop_ = true; orderPending_.reset(); }
        orderCondition_.notify_all();
    }
    void QueueOrderWork(ExplorerOrderWork work) {
        { std::lock_guard<std::mutex> lock(orderMutex_);
          if (orderStop_) return;
          orderPending_ = std::move(work); }
        orderCondition_.notify_one();
    }
    bool WaitTakeOrderWork(ExplorerOrderWork& work) {
        std::unique_lock<std::mutex> lock(orderMutex_);
        orderCondition_.wait(lock, [&] { return orderStop_ || orderPending_.has_value(); });
        if (orderStop_) return false;
        work = std::move(*orderPending_); orderPending_.reset(); return true;
    }

    // ---- Companion index ----
    void ClearCompanionIndex() {
        ClearRawJpegGroupProjection();
        rawRasterCompanionPaths_.clear();
        rasterCompanionByStem_.clear();
    }
    void ReplaceCompanionIndex(std::unordered_set<LogicalPathKey> rawPaths,
                               std::unordered_map<LogicalPathKey, std::wstring> rasterByStem) {
        rawRasterCompanionPaths_ = std::move(rawPaths);
        rasterCompanionByStem_ = std::move(rasterByStem);
    }
    bool IsRawRasterCompanion(const LogicalPathKey& path) const {
        return rawRasterCompanionPaths_.find(path) != rawRasterCompanionPaths_.end();
    }
    std::optional<std::wstring> FindRasterCompanionByStem(const LogicalPathKey& stem) const {
        const auto found = rasterCompanionByStem_.find(stem);
        if (found == rasterCompanionByStem_.end()) return std::nullopt;
        return found->second;
    }

    void UpsertCompanionPair(const LogicalPathKey& rawPathKey, const LogicalPathKey& stemKey,
                             const std::wstring& rasterDisplayPath) {
        if (!rawPathKey.empty()) rawRasterCompanionPaths_.insert(rawPathKey);
        if (!stemKey.empty() && !rasterDisplayPath.empty()) {
            rasterCompanionByStem_[stemKey] = rasterDisplayPath;
        }
    }
    template <typename KeyForPath>
    void EraseCompanionEntries(const std::unordered_set<LogicalPathKey>& removedPathKeys,
                               const std::unordered_set<LogicalPathKey>& affectedStemKeys,
                               KeyForPath&& keyForPath) {
        for (const auto& key : removedPathKeys) rawRasterCompanionPaths_.erase(key);
        for (const auto& stem : affectedStemKeys) {
            const auto found = rasterCompanionByStem_.find(stem);
            if (found != rasterCompanionByStem_.end() &&
                removedPathKeys.count(keyForPath(found->second)) != 0u) {
                rasterCompanionByStem_.erase(found);
            }
        }
    }

    // ---- RAW/JPEG browse-group projection ----
    // This is a rebuildable projection of one complete, committed physical
    // scan sequence.  It never becomes a second file or session authority:
    // the returned values are only physical file indices, while the caller
    // retains path and identity ownership in the committed scan snapshot.
    // A pair is formed only for exactly one RAW and exactly one .jpg/.jpeg
    // with the same stem in the same directory.  The physical first position
    // is the group representative, even when the members are non-adjacent.
    void ClearRawJpegGroupProjection() noexcept {
        rawJpegGroupMembers_.clear();
        rawJpegGroupRepresentatives_.clear();
        rawJpegGroupForFile_.clear();
        rawJpegGroupRawMembers_.clear();
        rawJpegGroupJpegMembers_.clear();
        rawJpegGroupProjectionUsable_ = false;
    }

    // The preference is process-shared when the application explicitly
    // initializes the adapter.  Runtime instances used by unit tests retain
    // the adapter's local fallback until that initialization occurs.
    bool InitializeRawJpegBrowsePreference(const wchar_t* testMappingName = nullptr) {
        return rawJpegBrowsePreference_.Initialize(testMappingName);
    }
    void SetRawJpegPreferRaw(bool value) noexcept {
        rawJpegBrowsePreference_.SetPreferRaw(value);
    }
    bool RawJpegPreferRaw() const noexcept {
        return rawJpegBrowsePreference_.PreferRaw();
    }
    std::optional<std::size_t> PreferredRawJpegMember(std::size_t currentIndex) const noexcept {
        if (!rawJpegGroupProjectionUsable_ || currentIndex >= rawJpegGroupForFile_.size()) {
            return std::nullopt;
        }
        const std::size_t groupIndex = rawJpegGroupForFile_[currentIndex];
        if (groupIndex == (std::numeric_limits<std::size_t>::max)() ||
            groupIndex >= rawJpegGroupRawMembers_.size() ||
            groupIndex >= rawJpegGroupJpegMembers_.size()) {
            return std::nullopt;
        }
        const std::size_t rawIndex = rawJpegGroupRawMembers_[groupIndex];
        const std::size_t jpegIndex = rawJpegGroupJpegMembers_[groupIndex];
        constexpr std::size_t invalidIndex = (std::numeric_limits<std::size_t>::max)();
        if (rawIndex == invalidIndex || jpegIndex == invalidIndex) return std::nullopt;
        return rawJpegBrowsePreference_.PreferRaw() ? rawIndex : jpegIndex;
    }
    void RebuildRawJpegGroupProjection(
        const std::vector<std::wstring>& orderedPaths,
        PathCasePolicy casePolicy,
        bool scanComplete,
        bool provisional,
        bool truncated,
        std::size_t excludedIndex = (std::numeric_limits<std::size_t>::max)()) {
        const bool eligible = scanComplete && !provisional && !truncated;
        const std::size_t sanitizedExcludedIndex =
            excludedIndex < orderedPaths.size() ? excludedIndex : (std::numeric_limits<std::size_t>::max)();
        RebuildRawJpegGroupProjectionInternal(
            orderedPaths, casePolicy, eligible, sanitizedExcludedIndex);
    }
    // Complete, non-truncated directory filename enumeration can establish
    // browse-only RAW/JPEG group membership before full identity verification
    // finishes. Any injected missing current path is excluded from pairing so
    // deleted entries cannot manufacture a one-to-one group.
    void RebuildRawJpegGroupProjectionForNavigationEnumeration(
        const std::vector<std::wstring>& orderedPaths,
        PathCasePolicy casePolicy,
        bool directoryEnumerationComplete,
        bool truncated,
        std::size_t excludedIndex = (std::numeric_limits<std::size_t>::max)()) {
        const bool eligible = directoryEnumerationComplete && !truncated;
        const std::size_t sanitizedExcludedIndex =
            excludedIndex < orderedPaths.size() ? excludedIndex : (std::numeric_limits<std::size_t>::max)();
        RebuildRawJpegGroupProjectionInternal(
            orderedPaths, casePolicy, eligible, sanitizedExcludedIndex);
        enumerationGeneration_ = scanGeneration_.load(std::memory_order_relaxed);
        enumerationState_ = truncated
            ? FolderEnumerationState::Truncated
            : (directoryEnumerationComplete ? FolderEnumerationState::FilenameComplete : FolderEnumerationState::Pending);
    }

    // Resolve the initial file to the selected member of a unique RAW/JPEG
    // pair. This is a bounded read-only directory pass. The temporary
    // projection uses only the local preference fallback, so startup workers
    // never attach the process-shared preference mapping.
    static std::wstring ResolvePreferredRawJpegPath(
        const std::wstring& path,
        bool preferRaw,
        const std::function<bool()>& cancelled = {}) {
        if (path.empty() || (!IsRawExtension(path) && !HasExtension(path, {L".jpg", L".jpeg"}))) {
            return path;
        }
        const auto isCancelled = [&]() { return cancelled && cancelled(); };

        try {
            if (isCancelled()) return path;
            const std::filesystem::path requested(path);
            const std::filesystem::path directory = requested.parent_path().empty()
                ? std::filesystem::path(L".") : requested.parent_path();
            const PathCasePolicy casePolicy = QueryFolderPathCasePolicy(directory.wstring());
            if (casePolicy == PathCasePolicy::Unknown) return path;

            const std::wstring capturedCwd = FullPath(L".");
            const LogicalPathKey requestedStem = MakeLogicalPathKey(
                (directory / requested.stem()).wstring(), capturedCwd, casePolicy);
            if (requestedStem.empty()) return path;

            std::vector<std::wstring> candidates;
            const std::wstring pattern = (directory / (requested.stem().wstring() + L".*")).wstring();
            WIN32_FIND_DATAW data{};
            HANDLE search = FindFirstFileExW(
                pattern.c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr,
                FIND_FIRST_EX_LARGE_FETCH);
            if (search == INVALID_HANDLE_VALUE && GetLastError() == ERROR_INVALID_PARAMETER) {
                search = FindFirstFileExW(
                    pattern.c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, 0);
            }
            if (search == INVALID_HANDLE_VALUE) {
                return path;
            }
            struct FindHandleGuard {
                HANDLE handle = INVALID_HANDLE_VALUE;
                ~FindHandleGuard() {
                    if (handle != INVALID_HANDLE_VALUE) FindClose(handle);
                }
            } searchGuard{search};

            bool enumerationFailed = false;
            do {
                if (isCancelled()) return path;
                if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0u) continue;
                const std::wstring_view fileName(data.cFileName);
                if (!IsRawExtension(fileName) && !HasExtension(fileName, {L".jpg", L".jpeg"})) continue;
                const std::wstring candidate = (directory / data.cFileName).wstring();
                const auto candidatePath = std::filesystem::path(candidate);
                const LogicalPathKey candidateStem = MakeLogicalPathKey(
                    (candidatePath.parent_path() / candidatePath.stem()).wstring(), capturedCwd, casePolicy);
                if (candidateStem == requestedStem) candidates.push_back(candidate);
            } while (FindNextFileW(search, &data));
            const DWORD enumerationError = GetLastError();
            if (enumerationError != ERROR_NO_MORE_FILES) enumerationFailed = true;
            if (enumerationFailed || isCancelled() || candidates.empty()) return path;

            FolderBrowseRuntime projection;
            projection.SetRawJpegPreferRaw(preferRaw);
            projection.RebuildRawJpegGroupProjection(candidates, casePolicy, true, false, false);
            const LogicalPathKey requestedKey = MakeLogicalPathKey(path, capturedCwd, casePolicy);
            for (std::size_t index = 0u; index < candidates.size(); ++index) {
                if (MakeLogicalPathKey(candidates[index], capturedCwd, casePolicy) != requestedKey) continue;
                const auto preferred = projection.PreferredRawJpegMember(index);
                if (preferred && *preferred < candidates.size()) return candidates[*preferred];
                return path;
            }
        } catch (...) {
            return path;
        }
        return path;
    }
    bool RawJpegGroupProjectionUsable() const noexcept {
        return rawJpegGroupProjectionUsable_;
    }
    std::optional<std::size_t> ResolveGroupStep(std::size_t currentIndex, int direction) const noexcept {
        if (!rawJpegGroupProjectionUsable_ || currentIndex >= rawJpegGroupForFile_.size() ||
            rawJpegGroupRepresentatives_.empty()) return std::nullopt;
        const std::size_t currentGroup = rawJpegGroupForFile_[currentIndex];
        if (currentGroup == (std::numeric_limits<std::size_t>::max)()) return std::nullopt;
        const std::size_t count = rawJpegGroupRepresentatives_.size();
        const std::size_t step = direction > 0 ? 1u : (direction < 0 ? count - 1u : 0u);
        const std::size_t representative = rawJpegGroupRepresentatives_[(currentGroup + step) % count];
        return PreferredRawJpegMember(representative).value_or(representative);
    }
    // Resolve navigation inside a bounded Explorer order window.  The window
    // contains physical file indices supplied by the verified order source;
    // it is deliberately not treated as evidence of the rest of the folder.
    // A complete RAW/JPEG pair may be grouped only when both members are in
    // this window.  A partial member remains a singleton at its window
    // position, and every returned value is the representative's physical
    // file index (never a projected offset).
    std::optional<std::size_t> ResolveGroupStepInOrder(
        std::size_t currentIndex,
        int direction,
        const std::vector<std::size_t>& orderedIndices,
        bool wrap = false) const {
        if (orderedIndices.empty()) return std::nullopt;

        struct OrderGroup {
            std::vector<std::size_t> members;
            std::size_t representative = 0u;
        };
        constexpr std::size_t invalidIndex = (std::numeric_limits<std::size_t>::max)();
        std::vector<OrderGroup> groups;
        groups.reserve(orderedIndices.size());
        std::unordered_map<std::size_t, std::size_t> groupByFullPair;
        std::unordered_map<std::size_t, std::size_t> groupByIndex;
        groupByIndex.reserve(orderedIndices.size());

        for (const std::size_t fileIndex : orderedIndices) {
            // Duplicate physical indices make the bounded source ambiguous;
            // do not silently turn one item into a second group member.
            if (groupByIndex.find(fileIndex) != groupByIndex.end()) return std::nullopt;

            std::size_t fullPairGroup = invalidIndex;
            if (rawJpegGroupProjectionUsable_ && fileIndex < rawJpegGroupForFile_.size()) {
                const std::size_t candidate = rawJpegGroupForFile_[fileIndex];
                if (candidate != invalidIndex && candidate < rawJpegGroupMembers_.size() &&
                    rawJpegGroupMembers_[candidate].size() == 2u) {
                    fullPairGroup = candidate;
                }
            }

            if (fullPairGroup != invalidIndex) {
                const auto existing = groupByFullPair.find(fullPairGroup);
                if (existing != groupByFullPair.end()) {
                    const std::size_t groupIndex = existing->second;
                    groups[groupIndex].members.push_back(fileIndex);
                    groupByIndex.emplace(fileIndex, groupIndex);
                    continue;
                }
                const std::size_t groupIndex = groups.size();
                groups.push_back(OrderGroup{{fileIndex}, fileIndex});
                groupByFullPair.emplace(fullPairGroup, groupIndex);
                groupByIndex.emplace(fileIndex, groupIndex);
                continue;
            }

            const std::size_t groupIndex = groups.size();
            groups.push_back(OrderGroup{{fileIndex}, fileIndex});
            groupByIndex.emplace(fileIndex, groupIndex);
        }

        const auto current = groupByIndex.find(currentIndex);
        if (current == groupByIndex.end() || groups.empty()) return std::nullopt;
        const std::size_t currentGroup = current->second;
        std::size_t targetGroup = currentGroup;
        if (direction > 0) {
            if (currentGroup + 1u >= groups.size()) {
                if (!wrap) return std::nullopt;
                targetGroup = 0u;
            } else {
                targetGroup = currentGroup + 1u;
            }
        } else if (direction < 0) {
            if (currentGroup == 0u) {
                if (!wrap) return std::nullopt;
                targetGroup = groups.size() - 1u;
            } else {
                targetGroup = currentGroup - 1u;
            }
        }
        // direction == 0 resolves the current group without moving. A complete
        // pair uses the live preferred member, while a partial pair remains a
        // singleton at the first member known in this bounded order.
        const auto& target = groups[targetGroup];
        if (target.members.size() == 2u) {
            if (const auto preferred = PreferredRawJpegMember(target.members.front())) return preferred;
        }
        return target.representative;
    }
    std::vector<std::size_t> SameGroupIndices(std::size_t currentIndex) const {
        if (!rawJpegGroupProjectionUsable_ || currentIndex >= rawJpegGroupForFile_.size()) return {};
        const std::size_t groupIndex = rawJpegGroupForFile_[currentIndex];
        if (groupIndex == (std::numeric_limits<std::size_t>::max)() ||
            groupIndex >= rawJpegGroupMembers_.size()) return {};
        return rawJpegGroupMembers_[groupIndex];
    }
    std::optional<std::size_t> OtherMember(std::size_t currentIndex) const noexcept {
        if (!rawJpegGroupProjectionUsable_ || currentIndex >= rawJpegGroupForFile_.size()) return std::nullopt;
        const std::size_t groupIndex = rawJpegGroupForFile_[currentIndex];
        if (groupIndex == (std::numeric_limits<std::size_t>::max)() ||
            groupIndex >= rawJpegGroupMembers_.size()) return std::nullopt;
        const auto& members = rawJpegGroupMembers_[groupIndex];
        if (members.size() != 2u) return std::nullopt;
        if (members[0] == currentIndex) return members[1];
        if (members[1] == currentIndex) return members[0];
        return std::nullopt;
    }
    std::optional<std::size_t> FirstGroupRepresentative() const noexcept {
        if (!rawJpegGroupProjectionUsable_ || rawJpegGroupRepresentatives_.empty()) return std::nullopt;
        const std::size_t representative = rawJpegGroupRepresentatives_.front();
        return PreferredRawJpegMember(representative).value_or(representative);
    }
    std::optional<std::size_t> LastGroupRepresentative() const noexcept {
        if (!rawJpegGroupProjectionUsable_ || rawJpegGroupRepresentatives_.empty()) return std::nullopt;
        const std::size_t representative = rawJpegGroupRepresentatives_.back();
        return PreferredRawJpegMember(representative).value_or(representative);
    }

    // ---- Folder file fingerprints ----
    void AcceptFolderPathPolicy(const LogicalPathKey& key) {
        if (key.empty()) return;
        std::lock_guard<std::mutex> lock(folderFingerprintMutex_);
        RememberFolderPolicyLocked(key);
    }
    LogicalPathKey KeyForPath(const std::wstring& displayPath) const {
        const auto exact = MakeLogicalPathKey(displayPath, capturedWorkingDirectory_);
        if (exact.empty()) return {};
        const auto directory = std::filesystem::path(exact.DisplayPath()).parent_path().wstring();
        const auto directoryExact = MakeLogicalPathKey(directory, capturedWorkingDirectory_);
        const auto directoryFolded = MakeLogicalPathKey(directory, capturedWorkingDirectory_, PathCasePolicy::Insensitive);
        std::lock_guard<std::mutex> lock(folderFingerprintMutex_);
        auto policy = folderPathPolicies_.find(directoryExact);
        if (policy == folderPathPolicies_.end()) policy = folderPathPolicies_.find(directoryFolded);
        // The path itself may name a known folder (refresh/parent comparison).
        if (policy == folderPathPolicies_.end()) policy = folderPathPolicies_.find(exact);
        if (policy == folderPathPolicies_.end()) policy = folderPathPolicies_.find(
            MakeLogicalPathKey(displayPath, capturedWorkingDirectory_, PathCasePolicy::Insensitive));
        return MakeLogicalPathKey(displayPath, capturedWorkingDirectory_,
            policy == folderPathPolicies_.end() ? PathCasePolicy::Unknown : policy->second);
    }
    std::optional<FolderFileFingerprint> FindFolderFingerprint(const LogicalPathKey& key) const {
        std::lock_guard<std::mutex> lock(folderFingerprintMutex_);
        const auto found = folderFileFingerprints_.find(key);
        if (found == folderFileFingerprints_.end()) return std::nullopt;
        return found->second;
    }
    void ReplaceFolderFingerprints(
        std::unordered_map<LogicalPathKey, FolderFileFingerprint> fingerprints) {
        std::lock_guard<std::mutex> lock(folderFingerprintMutex_);
        for (const auto& item : fingerprints) RememberFolderPolicyLocked(item.first);
        folderFileFingerprints_ = std::move(fingerprints);
    }
    void UpsertFolderFingerprint(LogicalPathKey key, FolderFileFingerprint fingerprint) {
        if (key.empty()) return;
        std::lock_guard<std::mutex> lock(folderFingerprintMutex_);
        RememberFolderPolicyLocked(key);
        const auto existing = folderFileFingerprints_.find(key);
        if (existing != folderFileFingerprints_.end() &&
            fingerprint.source != FolderFingerprintSource::FullScan) {
            if (existing->second.source == FolderFingerprintSource::FullScan) {
                if (existing->second.identity.valid &&
                    fingerprint.identity.valid &&
                    SameFileIdentity(existing->second.identity, fingerprint.identity)) {
                    // Retain verified FullScan provenance when normal decode,
                    // prefetch, or Explorer order observes the exact same file.
                    fingerprint.source = FolderFingerprintSource::FullScan;
                    if (fingerprint.created == 0u) {
                        fingerprint.created = existing->second.created;
                    }
                }
                // Otherwise the file changed or the new identity is invalid:
                // replace with the non-FullScan record so stale authority is revoked.
            } else if (existing->second.source == FolderFingerprintSource::ExplorerOrder &&
                       fingerprint.source == FolderFingerprintSource::Unverified &&
                       existing->second.identity.valid &&
                       fingerprint.identity.valid &&
                       SameFileIdentity(existing->second.identity, fingerprint.identity)) {
                fingerprint.source = FolderFingerprintSource::ExplorerOrder;
                if (fingerprint.created == 0u) {
                    fingerprint.created = existing->second.created;
                }
            }
        }
        folderFileFingerprints_[std::move(key)] = std::move(fingerprint);
    }
    void InvalidateFolderIdentity(const LogicalPathKey& key) {
        std::lock_guard<std::mutex> lock(folderFingerprintMutex_);
        const auto found = folderFileFingerprints_.find(key);
        if (found != folderFileFingerprints_.end()) found->second.identity = {};
    }
    void EraseFolderFingerprint(const LogicalPathKey& key) {
        std::lock_guard<std::mutex> lock(folderFingerprintMutex_);
        folderFileFingerprints_.erase(key);
    }

    void SetWindowAlive(bool alive) {
        scanGate_.SetWindowAlive(alive);
        initialPathGate_.SetWindowAlive(alive);
    }
    void SetClosing(bool closing) {
        scanGate_.SetClosing(closing);
        initialPathGate_.SetClosing(closing);
    }

private:
    void RebuildRawJpegGroupProjectionInternal(
        const std::vector<std::wstring>& orderedPaths,
        PathCasePolicy casePolicy,
        bool eligible,
        std::size_t excludedIndex) {
        ClearRawJpegGroupProjection();
        if (!eligible) return;

        constexpr std::size_t invalidIndex = (std::numeric_limits<std::size_t>::max)();
        rawJpegGroupForFile_.assign(orderedPaths.size(), invalidIndex);

        struct CandidateBucket {
            std::vector<std::size_t> raw;
            std::vector<std::size_t> jpeg;
        };
        std::unordered_map<LogicalPathKey, CandidateBucket> candidates;
        if (casePolicy != PathCasePolicy::Unknown) {
            for (std::size_t index = 0u; index < orderedPaths.size(); ++index) {
                if (index == excludedIndex) continue;
                const std::wstring& path = orderedPaths[index];
                const bool isRaw = IsRawExtension(path);
                const bool isJpeg = HasExtension(path, {L".jpg", L".jpeg"});
                if (!isRaw && !isJpeg) continue;

                const std::filesystem::path filePath(path);
                const LogicalPathKey stemKey = MakeLogicalPathKey(
                    (filePath.parent_path() / filePath.stem()).wstring(),
                    capturedWorkingDirectory_, casePolicy);
                if (stemKey.empty()) continue;
                auto& bucket = candidates[stemKey];
                (isRaw ? bucket.raw : bucket.jpeg).push_back(index);
            }
        }

        std::vector<bool> paired(orderedPaths.size(), false);
        struct GroupRecord {
            std::vector<std::size_t> members;
            std::size_t rawMember;
            std::size_t jpegMember;
        };
        std::vector<GroupRecord> groups;
        groups.reserve(orderedPaths.size());
        // Only an exact one-to-one bucket is a pair.  Every ambiguous member
        // remains a normal singleton in the projection.
        for (const auto& candidate : candidates) {
            const auto& raw = candidate.second.raw;
            const auto& jpeg = candidate.second.jpeg;
            if (raw.size() != 1u || jpeg.size() != 1u) continue;
            const std::size_t rawIndex = raw.front();
            const std::size_t jpegIndex = jpeg.front();
            if (paired[rawIndex] || paired[jpegIndex]) continue;
            std::vector<std::size_t> members{rawIndex, jpegIndex};
            std::sort(members.begin(), members.end());
            paired[rawIndex] = true;
            paired[jpegIndex] = true;
            groups.push_back(GroupRecord{std::move(members), rawIndex, jpegIndex});
        }
        for (std::size_t index = 0u; index < orderedPaths.size(); ++index) {
            if (!paired[index]) groups.push_back(GroupRecord{{index}, invalidIndex, invalidIndex});
        }
        std::sort(groups.begin(), groups.end(), [](const auto& left, const auto& right) {
            return left.members.front() < right.members.front();
        });

        rawJpegGroupMembers_.reserve(groups.size());
        rawJpegGroupRawMembers_.reserve(groups.size());
        rawJpegGroupJpegMembers_.reserve(groups.size());
        rawJpegGroupRepresentatives_.reserve(groups.size());
        for (auto& group : groups) {
            rawJpegGroupMembers_.push_back(std::move(group.members));
            rawJpegGroupRawMembers_.push_back(group.rawMember);
            rawJpegGroupJpegMembers_.push_back(group.jpegMember);
            const auto& members = rawJpegGroupMembers_.back();
            rawJpegGroupRepresentatives_.push_back(members.front());
            const std::size_t groupIndex = rawJpegGroupMembers_.size() - 1u;
            for (const std::size_t fileIndex : members) rawJpegGroupForFile_[fileIndex] = groupIndex;
        }
        rawJpegGroupProjectionUsable_ = true;
    }
    void RememberFolderPolicyLocked(const LogicalPathKey& key) {
        const auto directory = std::filesystem::path(key.DisplayPath()).parent_path().wstring();
        const auto exact = MakeLogicalPathKey(directory, capturedWorkingDirectory_);
        const auto folded = MakeLogicalPathKey(directory, capturedWorkingDirectory_, PathCasePolicy::Insensitive);
        folderPathPolicies_.erase(exact);
        folderPathPolicies_.erase(folded);
        folderPathPolicies_[key.CasePolicy() == PathCasePolicy::Insensitive ? folded : exact] = key.CasePolicy();
    }
    struct SimilarityWork {
        std::uint64_t generation = 0u;
        std::wstring path;
        LogicalPathKey key;
        std::shared_ptr<DecodedImage> image;
        std::uint64_t fileSize = 0u;
        std::uint64_t modified = 0u;
    };
    static std::wstring FolderKey(const std::wstring& path) {
        std::wstring key = std::filesystem::path(path).lexically_normal().wstring();
        std::transform(key.begin(), key.end(), key.begin(), [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
        return key;
    }
    void TouchRecentFolder(const std::wstring& directory) {
        if (directory.empty()) return;
        const std::wstring key = FolderKey(directory);
        thumbnailRecentFolders_.erase(std::remove_if(thumbnailRecentFolders_.begin(), thumbnailRecentFolders_.end(),
            [&](const auto& p) { return FolderKey(p) == key; }), thumbnailRecentFolders_.end());
        thumbnailRecentFolders_.insert(thumbnailRecentFolders_.begin(), directory);
        if (thumbnailRecentFolders_.size() > 8u) thumbnailRecentFolders_.resize(8u);
    }
    void DecodeRecentFolders(const std::wstring& serialized) {
        std::size_t start = 0u;
        while (start <= serialized.size() && thumbnailRecentFolders_.size() < 8u) {
            const auto end = serialized.find(L'|', start);
            const std::wstring path = serialized.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start);
            if (!path.empty()) TouchRecentFolder(path);
            if (end == std::wstring::npos) break; start = end + 1u;
        }
    }
    void DecodeFrequentFolders(const std::wstring& serialized) {
        std::size_t start = 0u;
        while (start <= serialized.size()) {
            const auto end = serialized.find(L'|', start);
            const std::wstring item = serialized.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start);
            const auto tab = item.rfind(L'\t');
            if (tab != std::wstring::npos && tab > 0u) {
                const std::wstring path = item.substr(0u, tab);
                try {
                    const int count = std::max(0, std::stoi(item.substr(tab + 1u)));
                    const std::wstring key = FolderKey(path);
                    thumbnailFrequentCounts_[key] = count;
                    thumbnailFrequentDisplay_[key] = path;
                } catch (...) {}
            }
            if (end == std::wstring::npos) break; start = end + 1u;
        }
    }
    static ThumbnailSimilaritySignature ComputeSimilarity(const SimilarityWork& work) {
        ThumbnailSimilaritySignature signature{};
        signature.fileSize = work.fileSize; signature.modified = work.modified;
        if (!work.image || work.image->width == 0u || work.image->height == 0u) return signature;
        const auto& preferred = !work.image->displayPixels.empty() ? work.image->displayPixels : work.image->srgbPixels;
        if (preferred.size() < static_cast<std::size_t>(work.image->width) * work.image->height * 4u) return signature;
        const auto sampleGray = [&](std::uint32_t x, std::uint32_t y) -> int {
            x = std::min(x, work.image->width - 1u); y = std::min(y, work.image->height - 1u);
            const std::size_t offset = (static_cast<std::size_t>(y) * work.image->width + x) * 4u;
            return (static_cast<int>(preferred[offset]) * 29 + static_cast<int>(preferred[offset + 1u]) * 150 +
                    static_cast<int>(preferred[offset + 2u]) * 77) >> 8;
        };
        std::uint64_t hash = 0u; std::size_t bit = 0u;
        for (std::uint32_t y = 0u; y < 8u; ++y) {
            for (std::uint32_t x = 0u; x < 8u; ++x, ++bit) {
                const std::uint32_t yPos = (y * (work.image->height - 1u)) / 7u;
                const std::uint32_t x0 = (x * (work.image->width - 1u)) / 8u;
                const std::uint32_t x1 = ((x + 1u) * (work.image->width - 1u)) / 8u;
                if (sampleGray(x0, yPos) < sampleGray(x1, yPos)) hash |= (std::uint64_t{1} << bit);
                const std::uint32_t gridX = (x * (work.image->width - 1u)) / 7u;
                signature.luminanceGrid[bit] = static_cast<std::uint8_t>(sampleGray(gridX, yPos));
            }
        }
        signature.dHash = hash;
        std::array<std::uint32_t,18> bins{}; std::uint32_t samples = 0u;
        for (std::uint32_t gy = 0u; gy < 8u; ++gy) for (std::uint32_t gx = 0u; gx < 8u; ++gx) {
            const std::uint32_t y = (gy * (work.image->height - 1u)) / 7u;
            const std::uint32_t x = (gx * (work.image->width - 1u)) / 7u;
            const std::size_t off = (static_cast<std::size_t>(y) * work.image->width + x) * 4u;
            for (std::size_t channel = 0u; channel < 3u; ++channel) {
                const std::size_t bin = std::min<std::size_t>(5u, preferred[off + channel] / 43u);
                ++bins[channel * 6u + bin];
            }
            ++samples;
        }
        if (samples != 0u) for (std::size_t i = 0u; i < bins.size(); ++i)
            signature.colorHistogram[i] = static_cast<std::uint16_t>((bins[i] * 65535u) / samples);
        signature.valid = true;
        return signature;
    }
    void SimilarityWorkerLoop() {
        // Similarity is deliberately background-only; it must never compete with
        // foreground decode/render work for interactive responsiveness.
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        for (;;) {
            SimilarityWork work;
            {
                std::unique_lock<std::mutex> lock(similarityMutex_);
                similarityCondition_.wait(lock, [&] { return similarityStop_ || !similarityQueue_.empty(); });
                if (similarityStop_) return;
                work = std::move(similarityQueue_.front()); similarityQueue_.pop_front();
            }
            std::function<void(std::uint64_t)> beforeCompute;
            {
                std::lock_guard<std::mutex> lock(similarityMutex_);
                beforeCompute = similarityBeforeComputeHook_;
            }
            if (beforeCompute) beforeCompute(work.generation);
            ThumbnailSimilaritySignature signature = ComputeSimilarity(work);
            std::function<void()> notify;
            {
                std::lock_guard<std::mutex> lock(similarityMutex_);
                const auto queued = similarityQueuedKeys_.find(work.key);
                // A stale worker may finish after a newer request for the same
                // key. Only the generation that owns the registration may
                // erase it, otherwise G2 can be silently de-duplicated forever.
                if (queued != similarityQueuedKeys_.end() && queued->second == work.generation)
                    similarityQueuedKeys_.erase(queued);
                if (similarityStop_ || work.generation != similarityGeneration_.load(std::memory_order_acquire)) continue;
                if (signature.valid) similarityCache_[work.key] = signature;
                if (!similarityNotificationQueued_.exchange(true, std::memory_order_acq_rel)) notify = similarityNotify_;
            }
            if (notify) notify();
        }
    }

    std::atomic<std::uint64_t> scanGeneration_{0u};
    UiAsyncGate scanGate_;
    std::atomic<std::uint64_t> initialPathGeneration_{0u};
    UiAsyncGate initialPathGate_;
    bool initialPathResolvePending_ = false;
    std::uint64_t initialPathFeedbackGeneration_ = 0u;
    std::thread initialPathResolveThread_;
    std::mutex initialPathResolveMutex_;
    std::condition_variable initialPathResolveCondition_;
    std::optional<InitialPathResolveRequest> initialPathResolvePendingRequest_;
    bool stopInitialPathResolveWorker_ = false;

    std::wstring pendingFolderPath_;
    std::vector<std::wstring> explicitInputSource_;
    std::wstring deferredFolderScanPath_;
    std::uint64_t deferredFolderScanGeneration_ = 0u;
    bool deferredFolderScanMessageQueued_ = false;
    bool folderRefreshInProgress_ = false;
    bool folderScanPending_ = false;
    std::uint64_t completeFolderProjectionGeneration_ = 0u;
    PathCasePolicy completeFolderProjectionPolicy_ = PathCasePolicy::Unknown;
    std::uint64_t liveFolderReconcileGeneration_ = 0u;
    ScanKind pendingScanKind_ = ScanKind::Ordinary;

    std::unordered_set<LogicalPathKey> rawRasterCompanionPaths_;
    std::unordered_map<LogicalPathKey, std::wstring> rasterCompanionByStem_;
    std::vector<std::vector<std::size_t>> rawJpegGroupMembers_;
    std::vector<std::size_t> rawJpegGroupRepresentatives_;
    std::vector<std::size_t> rawJpegGroupForFile_;
    std::vector<std::size_t> rawJpegGroupRawMembers_;
    std::vector<std::size_t> rawJpegGroupJpegMembers_;
    bool rawJpegGroupProjectionUsable_ = false;
    std::uint64_t enumerationGeneration_ = 0u;
    FolderEnumerationState enumerationState_ = FolderEnumerationState::Pending;
    bool rawJpegGroupProjectionRefreshPending_ = false;
    RawJpegBrowsePreference rawJpegBrowsePreference_;
    const std::wstring capturedWorkingDirectory_ = FullPath(L".");
    std::unordered_map<LogicalPathKey, PathCasePolicy> folderPathPolicies_;
    std::unordered_map<LogicalPathKey, FolderFileFingerprint> folderFileFingerprints_;
    mutable std::mutex folderFingerprintMutex_;

    bool thumbnailNavigationInitialized_ = false;
    std::wstring thumbnailDirectory_;
    std::vector<std::wstring> thumbnailHistory_;
    std::size_t thumbnailHistoryCursor_ = 0u;
    std::vector<std::wstring> thumbnailRecentFolders_;
    std::unordered_map<std::wstring,int> thumbnailFrequentCounts_;
    std::unordered_map<std::wstring,std::wstring> thumbnailFrequentDisplay_;
    std::uint64_t thumbnailVisitSession_ = 1u;
    ThumbnailFilterState thumbnailFilter_{};
    ThumbnailSortMode thumbnailSort_ = ThumbnailSortMode::Explorer;
    std::wstring thumbnailSimilarityReferencePath_;
    std::unordered_map<LogicalPathKey,ThumbnailFileMetadata> thumbnailMetadata_;

    mutable std::mutex similarityMutex_;
    std::condition_variable similarityCondition_;
    std::deque<SimilarityWork> similarityQueue_;
    std::unordered_map<LogicalPathKey, std::uint64_t> similarityQueuedKeys_;
    std::unordered_map<LogicalPathKey,ThumbnailSimilaritySignature> similarityCache_;
    std::vector<std::thread> similarityThreads_;
    std::function<void()> similarityNotify_;
    std::function<void(std::uint64_t)> similarityBeforeComputeHook_;
    std::atomic<std::uint64_t> similarityGeneration_{1u};
    std::atomic<bool> similarityNotificationQueued_{false};
    bool similarityStop_ = false;
    std::deque<FolderScanRequest> scanQueue_;
    mutable std::mutex scanMutex_;
    std::condition_variable scanCondition_;
    std::thread scanThread_;
    bool stopScanWorker_ = false;
    bool directoryOrderSource_ = false;
    ExplorerOrderWindow orderWindow_;
    std::unordered_map<LogicalPathKey, std::size_t> navigationIndex_;
    ExplorerOrderWork orderContext_;
    std::uintptr_t orderSource_ = 0u;
    std::thread orderThread_;
    std::mutex orderMutex_;
    std::condition_variable orderCondition_;
    std::optional<ExplorerOrderWork> orderPending_;
    bool orderStop_ = false;
};

} // namespace fasticc
