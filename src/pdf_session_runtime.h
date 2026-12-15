#pragma once
#include "image_types.h"
#include "file_identity.h"
#include "path_utils.h"
#include "pdf_async_runtime.h"
#include "pdf_document.h"
#include "pdf_image_color.h"
#include "pdf_text_search.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
struct ID2D1Bitmap;
namespace fasticc {
struct PdfPagePlacement {
    enum class Kind { Scroll, Zoom };
    Kind kind=Kind::Scroll;
    float fitMultiplier=1.0f;
    float screenX=0.0f, screenY=0.0f;
    float pageX=0.5f, pageY=0.5f;
};
struct PdfPageRequestState {
    std::uint32_t pageIndex=0u;
    std::uint32_t previewEdge=2200u;
    bool preserveView=false;
    std::optional<PdfPagePlacement> placement={};
};
struct PdfPageWork {
    std::uint64_t operationGeneration=0u;
    std::shared_ptr<std::atomic<bool>> cancel;
};
struct PdfPageCompletion {
    bool expected=false;
    std::optional<PdfPageRequestState> queued;
    std::optional<PdfPagePlacement> placement;
};
struct PdfTextWork {
    std::uint64_t searchGeneration=0u;
    std::shared_ptr<std::atomic<bool>> cancel;
};
struct PdfColorWork {
    std::uint64_t documentGeneration=0u;
    std::uint64_t colorGeneration=0u;
    std::shared_ptr<std::atomic<bool>> cancel;
};
struct PdfScrollIndicatorMetrics {
    float railLeft = 0.0f;
    float railRight = 0.0f;
    float railWidth = 0.0f;
    float thumbLeft = 0.0f;
    float thumbWidth = 0.0f;
    float travel = 0.0f;
    float top = 0.0f;
    float height = 0.0f;
    bool canScrub = false;
};

inline constexpr std::uint64_t kPdfScrollIndicatorHoldMs = 2000u;
inline constexpr std::uint64_t kPdfScrollIndicatorFadeMs = 150u;

// Presentation only: disabling animation still preserves idle auto-hide.
inline float ComputePdfScrollIndicatorOpacity(
    std::uint64_t idleMs, bool interacting, bool animations) noexcept {
    if (interacting || idleMs <= kPdfScrollIndicatorHoldMs) return 1.0f;
    if (!animations) return 0.0f;
    const float t = std::clamp(static_cast<float>(idleMs - kPdfScrollIndicatorHoldMs) /
        static_cast<float>(kPdfScrollIndicatorFadeMs), 0.0f, 1.0f);
    return 1.0f - t * t * (3.0f - 2.0f * t);
}

inline std::uint32_t MapPdfScrubRatioToPage(float positionRatio, std::uint32_t pageCount) noexcept {
    if (pageCount <= 1u) return 0u;
    const float clamped = std::clamp(positionRatio, 0.0f, 1.0f);
    const float mapped = std::round(clamped * static_cast<float>(pageCount - 1u));
    return std::clamp<std::uint32_t>(static_cast<std::uint32_t>(mapped), 0u, pageCount - 1u);
}

inline float MapPdfPageToScrubRatio(std::uint32_t pageIndex, std::uint32_t pageCount) noexcept {
    if (pageCount <= 1u) return 0.0f;
    return std::clamp(static_cast<float>(std::min(pageIndex, pageCount - 1u)) /
        static_cast<float>(pageCount - 1u), 0.0f, 1.0f);
}

inline PdfScrollIndicatorMetrics ComputePdfScrollIndicatorMetrics(
    float clientLeft, float clientTop, float clientWidth,
    std::uint32_t pageCount, float currentPositionRatio,
    float uiScale = 1.0f) noexcept {
    PdfScrollIndicatorMetrics m{};
    if (pageCount == 0u) return m;
    const float indicatorLeft = clientLeft + 12.0f * uiScale;
    const float indicatorRight = clientLeft + clientWidth - 12.0f * uiScale;
    const float indicatorWidth = indicatorRight - indicatorLeft;
    if (indicatorWidth <= 8.0f * uiScale) return m;

    const float availableRailWidth = std::max(0.0f, clientWidth - 24.0f * uiScale);
    m.railWidth = std::min(availableRailWidth, std::max(320.0f * uiScale, clientWidth * 0.50f));
    m.railLeft = clientLeft + (clientWidth - m.railWidth) * 0.5f;
    m.railRight = m.railLeft + m.railWidth;

    // A very narrow client can leave a rail smaller than the normal minimum
    // thumb width. Keep clamp's lower bound ordered before its upper bound;
    // the rail itself is the effective minimum in that case.
    const float minimumThumbWidth = std::min(18.0f * uiScale, m.railWidth);
    const float originalThumbWidth = pageCount <= 1u
        ? m.railWidth
        : std::clamp(m.railWidth / static_cast<float>(pageCount), minimumThumbWidth, m.railWidth);
    m.thumbWidth = std::min(originalThumbWidth, m.railWidth);
    m.travel = m.railWidth - m.thumbWidth;
    m.canScrub = (pageCount > 1u && m.travel > 0.001f);

    const float pos = pageCount <= 1u ? 0.0f : std::clamp(currentPositionRatio, 0.0f, 1.0f);
    m.thumbLeft = m.railLeft + m.travel * pos;
    m.top = clientTop + 5.0f * uiScale;
    m.height = 4.0f * uiScale;
    return m;
}

inline float ComputePdfScrubRatioFromPointer(
    const PdfScrollIndicatorMetrics& m, float pointerX, float grabOffset) noexcept {
    if (!m.canScrub || m.travel <= 0.001f) return 0.0f;
    const float targetThumbLeft = pointerX - grabOffset;
    return std::clamp((targetThumbLeft - m.railLeft) / m.travel, 0.0f, 1.0f);
}

class PdfSessionRuntime {
public:
    struct PageCacheEntry {
        std::shared_ptr<DecodedImage> image;
        std::uint64_t lastUseSerial=0u;
    };
    struct InactiveDocumentRecord {
        std::wstring path;
        LogicalPathKey pathKey;
        FileIdentityRecord identity{};
        std::uint32_t pageCount=0u;
        std::uint32_t pageIndex=0u;
        float zoom=1.0f;
        bool fit=true;
        float panX=0.0f;
        float panY=0.0f;
        std::unordered_map<std::uint32_t, PageCacheEntry> pages;
        std::uint64_t lastUseSerial=0u;
        std::chrono::steady_clock::time_point lastReturnUse{};
        std::size_t totalBytes=0u;
    };

    ~PdfSessionRuntime() {
        CancelOperations();
        session_.reset();
        alternateColorVariant_.session.reset();
        RemoveFileQuietly(stagedColorPdfPath_);
        RemoveFileQuietly(alternateColorVariant_.stagedTempPath);
    }

    // ---- Read-only core session state. Mutations go through behavior methods. ----
    bool DocumentActive() const noexcept { return documentActive_; }
    bool PageBusy() const noexcept { return pageBusy_; }
    bool SearchBusy() const noexcept { return searchBusy_; }
    bool HasText() const noexcept { return hasText_; }
    PdfImageColorMode SourceImageColorMode() const noexcept { return sourceImageColorMode_; }
    PdfImageColorMode CurrentImageColorMode() const noexcept { return currentImageColorMode_; }
    std::size_t PdfImageCount() const noexcept { return pdfImageCount_; }
    std::size_t PdfConvertibleImageCount() const noexcept { return pdfConvertibleImageCount_; }
    bool ColorProbeBusy() const noexcept { return colorProbeBusy_; }
    bool ColorConvertBusy() const noexcept { return colorConvertBusy_; }
    std::uint64_t ColorGeneration() const noexcept { return colorGeneration_; }
    const std::wstring& StagedColorPdfPath() const noexcept { return stagedColorPdfPath_; }
    std::wstring TakeStagedColorPdfPath() noexcept {
        std::wstring staged = std::move(stagedColorPdfPath_);
        stagedColorPdfPath_.clear();
        return staged;
    }
    void TakeAllBackendsAndStagedPaths(
        std::vector<std::shared_ptr<PdfDocumentSession>>& outSessions,
        std::vector<std::wstring>& outStagedPaths) {
        if (session_) outSessions.push_back(std::move(session_));
        if (alternateColorVariant_.session) {
            outSessions.push_back(std::move(alternateColorVariant_.session));
        }
        if (!stagedColorPdfPath_.empty()) {
            outStagedPaths.push_back(std::move(stagedColorPdfPath_));
            stagedColorPdfPath_.clear();
        }
        if (!alternateColorVariant_.stagedTempPath.empty()) {
            outStagedPaths.push_back(std::move(alternateColorVariant_.stagedTempPath));
            alternateColorVariant_.stagedTempPath.clear();
        }
        alternateColorVariant_ = {};
    }
    bool CanSwapToAlternateColorVariant(PdfImageColorMode targetMode) const noexcept {
        return documentActive_ && !colorConvertBusy_ &&
            alternateColorVariant_.session != nullptr &&
            alternateColorVariant_.mode == targetMode;
    }
    bool HasUnsavedColorChange() const noexcept {
        return documentActive_ && colorDirty_;
    }
    const std::wstring& ActiveBackendPdfPath() const noexcept {
        return !stagedColorPdfPath_.empty() ? stagedColorPdfPath_ : document_.path;
    }
    const std::vector<std::wstring>& TextPages() const noexcept { return textPages_; }
    const std::wstring& TextStatusError() const noexcept { return textStatusError_; }
    const PdfTextSearchReport& SearchReport() const noexcept { return searchReport_; }
    const std::wstring& SearchQuery() const noexcept { return searchQuery_; }
    std::optional<std::size_t> CurrentSearchMatchIndex() const noexcept { return currentSearchMatch_; }
    const PdfTextMatch* CurrentSearchMatch() const noexcept {
        if (!currentSearchMatch_ || *currentSearchMatch_ >= searchReport_.matches.size()) return nullptr;
        return &searchReport_.matches[*currentSearchMatch_];
    }
    std::uint64_t Generation() const noexcept { return generation_; }
    std::uint64_t PageRequestGeneration() const noexcept { return pageRequestGeneration_; }
    std::uint64_t SearchGeneration() const noexcept { return searchGeneration_; }
    const PdfDocumentDescriptor& Document() const noexcept { return document_; }
    const std::shared_ptr<PdfDocumentSession>& Session() const noexcept { return session_; }
    std::shared_ptr<PdfDocumentSession> TakeBackendSession() noexcept { return std::move(session_); }
    const FileIdentityRecord& DocumentIdentity() const noexcept { return documentIdentity_; }
    std::uint32_t PageIndex() const noexcept { return pageIndex_; }
    const std::optional<std::uint32_t>& PendingPageIndex() const noexcept { return pendingPageIndex_; }
    const std::optional<PdfPageRequestState>& QueuedPageRequest() const noexcept { return queuedPageRequest_; }
    std::uint32_t DisplayedPreviewEdge() const noexcept { return displayedPreviewEdge_; }
    const std::shared_ptr<std::atomic<bool>>& OpenCancel() const noexcept { return openCancel_; }
    const std::shared_ptr<std::atomic<bool>>& PageCancel() const noexcept { return pageCancel_; }
    const std::shared_ptr<std::atomic<bool>>& TextCancel() const noexcept { return textCancel_; }

    // Document lifecycle. UI/bitmap ownership remains outside this runtime.
    std::uint64_t BeginDocumentOpen(const std::wstring& path, std::uint32_t initialPage) {
        CancelToken(openCancel_); CancelToken(pageCancel_); CancelToken(galleryCancel_);
        CancelToken(photoshopCancel_); CancelToken(exportCancel_); CancelToken(textCancel_);
        CancelToken(colorCancel_);
        openCancel_=FreshToken(); pageCancel_=FreshToken(); galleryCancel_=FreshToken();
        photoshopCancel_=FreshToken(); exportCancel_=FreshToken(); textCancel_=FreshToken();
        colorCancel_=FreshToken();
        ++pageRequestGeneration_; ++galleryGeneration_; ++photoshopGeneration_; ++exportGeneration_; ++searchGeneration_; ++colorGeneration_;
        searchBusy_=true; searchPanelActive_=false; hasText_=false; textPages_.clear(); textStatusError_.clear(); searchReport_={}; searchQuery_.clear(); currentSearchMatch_.reset();
        ++generation_;
        documentActive_=true;
        ClearPageCache();
        session_.reset();
        ResetColorState();
        documentIdentity_={};
        pageSelectionActive_=false; pageBusy_=true;
        thumbnailBatchBusy_=false; photoshopBusy_=false; exportBusy_=false;
        CommitPageIndex(initialPage); wheelRemainder_=0; pendingPageIndex_.reset(); queuedPageRequest_.reset();
        displayedPreviewEdge_=0u; fit_=true; zoom_=1.0f; spread_=false;
        pagePlacement_.reset();
        document_={}; document_.path=path;
        return generation_;
    }
    void CompleteDocumentOpen(std::shared_ptr<PdfDocumentSession> session,
                              PdfDocumentDescriptor document,
                              std::uint32_t pageIndex,
                              const FileIdentityRecord& identity = {}) {
        documentIdentity_=identity;
        session_=std::move(session); document_=std::move(document); CommitPageIndex(pageIndex);
        pageBusy_=false; pendingPageIndex_.reset(); queuedPageRequest_.reset();
        hasText_=false; textPages_.clear(); textStatusError_.clear();
        pageSelection_.assign(document_.PageCount(), false);
    }
    void FailDocumentOpen() {
        CancelToken(colorCancel_); ++colorGeneration_;
        pageBusy_=false; pendingPageIndex_.reset(); queuedPageRequest_.reset();
        spread_=false; pagePlacement_.reset();
        documentActive_=false; session_.reset();
        ResetColorState();
        documentIdentity_={};
        ClearPageCache();
        searchBusy_=false; hasText_=false; textPages_.clear(); searchReport_={}; searchQuery_.clear(); currentSearchMatch_.reset();
    }
    // Shutdown cancels producer tokens before joining callers. Keep document,
    // backend and cache ownership intact until those callers have retired.
    void CancelOperations() noexcept {
        CancelToken(openCancel_); CancelToken(pageCancel_); CancelToken(galleryCancel_);
        CancelToken(photoshopCancel_); CancelToken(exportCancel_); CancelToken(textCancel_);
        CancelToken(colorCancel_);
    }
    void ExitDocumentSession(bool preserveInactive = false,
                             const FileIdentityRecord* identity = nullptr,
                             float panX = 0.0f, float panY = 0.0f) {
        const bool hadUnsavedColor = HasUnsavedColorChange();
        CancelOperations();
        ++generation_; ++pageRequestGeneration_; ++galleryGeneration_; ++photoshopGeneration_; ++exportGeneration_; ++searchGeneration_; ++colorGeneration_;
        documentActive_=false; pageSelectionActive_=false; pageBusy_=false; thumbnailBatchBusy_=false;
        spread_=false; pagePlacement_.reset();
        photoshopBusy_=false; exportBusy_=false; searchBusy_=false; searchPanelActive_=false; hasText_=false;
        wheelRemainder_=0; pendingPageIndex_.reset(); queuedPageRequest_.reset(); textPages_.clear(); textStatusError_.clear(); searchReport_={}; searchQuery_.clear(); currentSearchMatch_.reset();
        const std::wstring exitedPath = document_.path;
        const auto exitedPageCount = document_.PageCount();
        const FileIdentityRecord openedIdentity = documentIdentity_;
        documentIdentity_={};
        document_={}; session_.reset(); displayedPreviewEdge_=0u; pageSelection_.clear(); selectionAnchor_.reset();
        ResetColorState();
        galleryPrefetchPending_=false; thumbnailGpuPromotionQueue_.clear();

        if (!hadUnsavedColor && preserveInactive && openedIdentity.valid && !exitedPath.empty() &&
            (!identity || SameFileIdentity(openedIdentity, *identity))) {
            InactiveDocumentRecord record;
            record.path = exitedPath;
            record.pathKey = IndexPathKey(exitedPath, &openedIdentity.logicalPathKey);
            record.identity = openedIdentity;
            record.pageCount = exitedPageCount;
            record.pageIndex = pageIndex_;
            record.zoom = zoom_;
            record.fit = fit_;
            record.panX = panX;
            record.panY = panY;
            record.lastReturnUse = std::chrono::steady_clock::now();

            {
                std::lock_guard<std::mutex> lock(pageCacheMutex_);
                record.pages = std::move(pageCache_);
                record.lastUseSerial = pageCacheUseSerial_;
                pageCache_.clear();
                pagePrefetchInFlight_.clear();
                pageCacheUseSerial_ = 0u;
                protectedCurrentPage_.reset();
                pageCacheGeneration_.reset();
            }

            record.totalBytes = 0u;
            for (const auto& pair : record.pages) {
                record.totalBytes += CalculateImageBytes(pair.second.image.get());
            }

            {
                std::lock_guard<std::mutex> lock(inactiveMutex_);
                for (auto it = inactiveRecords_.begin(); it != inactiveRecords_.end(); ++it) {
                    if (it->pathKey == record.pathKey) {
                        inactiveRecords_.erase(it);
                        break;
                    }
                }
                inactiveRecords_.push_back(std::move(record));
                PruneInactiveRecordsLocked(std::chrono::steady_clock::now());
            }
        } else {
            ClearPageCache();
        }
        MaintainCache();
    }
    void ApplyPageDescriptors(const std::vector<std::pair<std::uint32_t,PdfPageDescriptor>>& descriptors) {
        for (const auto& entry : descriptors) {
            if (entry.first < document_.pages.size() && entry.second.Valid()) document_.pages[entry.first]=entry.second;
        }
    }

    // Foreground page request lifecycle.
    void CommitCachedPage(std::uint32_t pageIndex) {
        // A cache hit supersedes any foreground render already in flight.
        // Retire its token/ticket before clearing busy, so its late message
        // cannot retire or publish over a subsequent page request.
        if (pageBusy_) { CancelToken(pageCancel_); pageCancel_=FreshToken(); }
        ++pageRequestGeneration_; async_.Cancel(PdfAsyncKind::PagePreview);
        CommitPageIndex(pageIndex);
        pendingPageIndex_.reset(); queuedPageRequest_.reset(); pagePlacement_.reset(); pageBusy_=false;
    }
    void QueuePageRequest(PdfPageRequestState request) {
        queuedPageRequest_=request; pendingPageIndex_=request.pageIndex; CancelToken(pageCancel_);
    }
    PdfPageWork BeginPageRequest(std::uint32_t pageIndex, std::optional<PdfPagePlacement> placement = {}) {
        CancelToken(pageCancel_); pageCancel_=FreshToken();
        PdfPageWork work{++pageRequestGeneration_, pageCancel_};
        pageBusy_=true; pendingPageIndex_=pageIndex;
        pagePlacement_=placement;
        return work;
    }
    void AbortPageRequestStart() { pageBusy_=false; pendingPageIndex_.reset(); pagePlacement_.reset(); }
    void ClearPagePlacement() noexcept {
        pagePlacement_.reset();
        if (queuedPageRequest_) queuedPageRequest_->placement.reset();
    }
    PdfPageCompletion FinishPageRequest(std::uint32_t resultPageIndex) {
        PdfPageCompletion completion;
        pageBusy_=false;
        if (queuedPageRequest_) {
            completion.queued=queuedPageRequest_;
            queuedPageRequest_.reset(); pendingPageIndex_.reset();
            pagePlacement_.reset();
            return completion;
        }
        completion.expected=pendingPageIndex_ && *pendingPageIndex_==resultPageIndex;
        if (completion.expected) completion.placement=pagePlacement_;
        pagePlacement_.reset();
        pendingPageIndex_.reset();
        return completion;
    }
    void CommitPageIndex(std::uint32_t pageIndex) {
        std::lock_guard<std::mutex> lock(pageCacheMutex_);
        pageIndex_=pageIndex;
        protectedCurrentPage_=pageIndex;
    }
    void SetDisplayedPreviewEdge(std::uint32_t edge) noexcept { displayedPreviewEdge_=edge; }

    // Page cache + speculative page reservations.
    void ClearPageCache() {
        std::lock_guard<std::mutex> lock(pageCacheMutex_);
        pageCache_.clear(); pagePrefetchInFlight_.clear();
        pageCacheUseSerial_=0u; protectedCurrentPage_.reset();
        pageCacheGeneration_=documentActive_?std::optional<std::uint64_t>(generation_):std::nullopt;
    }
    void StorePageCache(std::uint32_t pageIndex, std::shared_ptr<DecodedImage> image,
                        std::uint64_t documentGeneration) {
        if (!image) return;
        std::scoped_lock lock(inactiveMutex_, pageCacheMutex_);
        // The generation snapshot is published by the session owner under this
        // same lock. A late prefetch cannot repopulate a newly opened document.
        if (documentGeneration!=pageCacheGeneration_) return;
        const auto existing=pageCache_.find(pageIndex);
        if (existing!=pageCache_.end()) {
            auto& entry=existing->second;
            // A smaller speculative preview must never replace accepted detail.
            if (image->width>=entry.image->width && image->height>=entry.image->height)
                entry.image=std::move(image);
            entry.lastUseSerial=++pageCacheUseSerial_;
            TrimCacheBytesLocked();
            return;
        }
        pageCache_.emplace(pageIndex, PageCacheEntry{std::move(image),++pageCacheUseSerial_});
        if (pageCache_.size()<=32u) { TrimCacheBytesLocked(); return; }
        auto victim=pageCache_.end();
        for (const bool keepNearby : {true,false}) {
            for (auto it=pageCache_.begin(); it!=pageCache_.end(); ++it) {
                if (protectedCurrentPage_) {
                    const auto current=*protectedCurrentPage_;
                    const auto page=it->first;
                    const auto distance=page>current?page-current:current-page;
                    if (distance==0u || (keepNearby && distance==1u)) continue;
                }
                if (victim==pageCache_.end() || it->second.lastUseSerial<victim->second.lastUseSerial)
                    victim=it;
            }
            if (victim!=pageCache_.end()) break;
        }
        if (victim!=pageCache_.end()) pageCache_.erase(victim);
        TrimCacheBytesLocked();
    }
    std::shared_ptr<DecodedImage> FindPageCache(std::uint32_t pageIndex) const {
        std::lock_guard<std::mutex> lock(pageCacheMutex_);
        const auto it=pageCache_.find(pageIndex);
        if (it==pageCache_.end()) return nullptr;
        it->second.lastUseSerial=++pageCacheUseSerial_;
        return it->second.image;
    }
    static bool PageImageMeetsPreview(const DecodedImage& image, std::uint32_t previewEdge,
                                     PdfPageDescriptor descriptor = {}) noexcept {
        const auto edge=std::max(image.width,image.height);
        if (image.width==0u || image.height==0u || edge<previewEdge) return false;
        if (!descriptor.Valid()) return true;
        // Match the backend's longest-edge fit, allowing one pixel of rounding.
        const double longest=std::max(descriptor.widthDip,descriptor.heightDip);
        return std::fabs(static_cast<double>(image.width)-
                         std::max(1.0,std::round(edge*descriptor.widthDip/longest)))<=1.0 &&
               std::fabs(static_cast<double>(image.height)-
                         std::max(1.0,std::round(edge*descriptor.heightDip/longest)))<=1.0;
    }
    bool ReservePagePrefetch(std::uint32_t pageIndex, std::uint32_t previewEdge,
                             std::uint64_t documentGeneration, PdfPageDescriptor descriptor = {}) {
        std::lock_guard<std::mutex> lock(pageCacheMutex_);
        if (documentGeneration!=pageCacheGeneration_) return false;
        const auto cached=pageCache_.find(pageIndex);
        const bool meets=cached!=pageCache_.end() &&
            PageImageMeetsPreview(*cached->second.image,previewEdge,descriptor);
        if (meets || pagePrefetchInFlight_.count(pageIndex)!=0u) return false;
        pagePrefetchInFlight_.insert(pageIndex); return true;
    }
    void FinishPagePrefetch(std::uint32_t pageIndex, std::uint64_t documentGeneration) {
        std::lock_guard<std::mutex> lock(pageCacheMutex_);
        if (documentGeneration==pageCacheGeneration_) pagePrefetchInFlight_.erase(pageIndex);
    }

    // Text extraction/search lifecycle.
    void CancelTextSearch() {
        CancelToken(textCancel_); ++searchGeneration_; searchBusy_=false; searchPanelActive_=false;
        searchReport_={}; searchQuery_.clear(); currentSearchMatch_.reset();
    }
    PdfTextWork BeginTextExtraction() {
        CancelToken(textCancel_); ++searchGeneration_; textCancel_=FreshToken();
        searchBusy_=true; hasText_=false; textPages_.clear(); textStatusError_.clear();
        return PdfTextWork{searchGeneration_,textCancel_};
    }
    void FailTextExtraction(std::wstring error) {
        searchBusy_=false; hasText_=false; textPages_.clear(); textStatusError_=std::move(error);
    }
    bool CompleteTextExtraction(std::uint64_t searchGeneration, std::vector<std::wstring> pages,
                                bool hasText, std::wstring error, bool cancelled) {
        if (searchGeneration!=searchGeneration_) return false;
        searchBusy_=false;
        if (cancelled) return true;
        textStatusError_=std::move(error);
        if (textStatusError_.empty()) {
            textPages_=std::move(pages); hasText_=hasText;
            if (!hasText_) textPages_.clear();
        } else {
            textPages_.clear(); hasText_=false;
        }
        return true;
    }

    PdfTextWork BeginSearch(std::wstring query) {
        CancelToken(textCancel_); ++searchGeneration_; textCancel_=FreshToken();
        searchBusy_=true; searchPanelActive_=true; searchQuery_=std::move(query);
        searchReport_={}; currentSearchMatch_.reset();
        return PdfTextWork{searchGeneration_,textCancel_};
    }
    bool CompleteSearch(std::uint64_t searchGeneration, PdfTextSearchReport report,
                        std::wstring error, bool cancelled) {
        if (searchGeneration!=searchGeneration_) return false;
        searchBusy_=false;
        if (cancelled) return true;
        textStatusError_=std::move(error);
        if (textStatusError_.empty()) {
            searchReport_=std::move(report);
            if (!searchReport_.matches.empty()) currentSearchMatch_=0u;
        } else {
            searchReport_={}; currentSearchMatch_.reset();
        }
        return true;
    }

    // PDF embedded image color-mode probe & conversion lifecycle.
    PdfColorWork BeginColorProbe() {
        CancelToken(colorCancel_);
        colorCancel_ = FreshToken();
        colorProbeBusy_ = true;
        colorConvertBusy_ = false;
        sourceImageColorMode_ = PdfImageColorMode::Unknown;
        currentImageColorMode_ = PdfImageColorMode::Unknown;
        pdfImageCount_ = 0u;
        pdfConvertibleImageCount_ = 0u;
        return PdfColorWork{generation_, ++colorGeneration_, colorCancel_};
    }

    bool CompleteColorProbe(
        std::uint64_t docGeneration,
        std::uint64_t colorGen,
        PdfImageColorMode mode,
        std::size_t totalImages,
        std::size_t convertibleImages,
        bool cancelled) {
        if (docGeneration != generation_ || colorGen != colorGeneration_) return false;
        colorProbeBusy_ = false;
        if (cancelled) return false;
        sourceImageColorMode_ = mode;
        currentImageColorMode_ = mode;
        pdfImageCount_ = totalImages;
        pdfConvertibleImageCount_ = convertibleImages;
        return true;
    }

    PdfColorWork BeginColorConvert() {
        CancelToken(colorCancel_);
        colorCancel_ = FreshToken();
        colorConvertBusy_ = true;
        return PdfColorWork{generation_, ++colorGeneration_, colorCancel_};
    }

    bool FailColorConvert(std::uint64_t docGeneration, std::uint64_t colorGen) noexcept {
        if (docGeneration != generation_ || colorGen != colorGeneration_) return false;
        colorConvertBusy_ = false;
        return true;
    }

    bool CommitColorConversion(
        std::uint64_t docGeneration,
        std::uint64_t colorGen,
        std::wstring stagedPdfPath,
        PdfImageColorMode targetMode,
        std::shared_ptr<PdfDocumentSession> newSession,
        PdfDocumentDescriptor newDescriptor) {
        if (docGeneration != generation_ || colorGen != colorGeneration_ || !documentActive_ || !newSession) {
            return false;
        }
        colorConvertBusy_ = false;
        AlternateColorVariant retiredAlternate = std::move(alternateColorVariant_);
        alternateColorVariant_ = {};
        if (session_ && currentImageColorMode_ != PdfImageColorMode::Unknown &&
            currentImageColorMode_ != targetMode) {
            alternateColorVariant_.mode = currentImageColorMode_;
            alternateColorVariant_.stagedTempPath = std::move(stagedColorPdfPath_);
            alternateColorVariant_.session = std::move(session_);
            alternateColorVariant_.document = document_;
            {
                std::lock_guard<std::mutex> lock(pageCacheMutex_);
                alternateColorVariant_.pageCache = std::move(pageCache_);
                alternateColorVariant_.pageCacheUseSerial = pageCacheUseSerial_;
                pageCache_.clear();
                pagePrefetchInFlight_.clear();
                pageCacheUseSerial_ = 0u;
                protectedCurrentPage_.reset();
                pageCacheGeneration_.reset();
            }
        } else {
            const std::wstring previousStaged = std::move(stagedColorPdfPath_);
            stagedColorPdfPath_.clear();
            RemoveFileQuietly(previousStaged);
        }
        retiredAlternate.session.reset();
        if (!retiredAlternate.stagedTempPath.empty() &&
            retiredAlternate.stagedTempPath != stagedPdfPath &&
            retiredAlternate.stagedTempPath != alternateColorVariant_.stagedTempPath) {
            RemoveFileQuietly(retiredAlternate.stagedTempPath);
        }

        stagedColorPdfPath_ = std::move(stagedPdfPath);
        currentImageColorMode_ = targetMode;
        colorDirty_ = stagedColorPdfPath_.empty()
            ? false : (currentImageColorMode_ != sourceImageColorMode_);
        SwapBackendSessionLocked(std::move(newSession), std::move(newDescriptor));
        return true;
    }

    bool SwapToAlternateColorVariant() {
        if (!documentActive_ || colorConvertBusy_ || !alternateColorVariant_.session) {
            return false;
        }
        CancelToken(colorCancel_);
        ++colorGeneration_;
        CancelToken(pageCancel_); pageCancel_ = FreshToken();
        CancelToken(galleryCancel_); galleryCancel_ = FreshToken();
        CancelToken(prefetchCancel_); prefetchCancel_ = FreshToken();
        ++pageRequestGeneration_;
        ++galleryGeneration_;
        ++prefetchGeneration_;
        pageBusy_ = false;
        pendingPageIndex_.reset();
        queuedPageRequest_.reset();
        displayedPreviewEdge_ = 0u;

        std::swap(session_, alternateColorVariant_.session);
        std::swap(document_, alternateColorVariant_.document);
        std::swap(stagedColorPdfPath_, alternateColorVariant_.stagedTempPath);
        std::swap(currentImageColorMode_, alternateColorVariant_.mode);
        if (document_.PageCount() > 0u && pageIndex_ >= document_.PageCount()) {
            pageIndex_ = document_.PageCount() - 1u;
        }
        if (pageSelection_.size() != document_.PageCount()) {
            pageSelection_.assign(document_.PageCount(), false);
        }
        {
            std::lock_guard<std::mutex> lock(pageCacheMutex_);
            std::swap(pageCache_, alternateColorVariant_.pageCache);
            std::swap(pageCacheUseSerial_, alternateColorVariant_.pageCacheUseSerial);
            pageCacheGeneration_ = generation_;
            protectedCurrentPage_ = pageIndex_;
            pagePrefetchInFlight_.clear();
        }
        colorDirty_ = !stagedColorPdfPath_.empty() &&
            currentImageColorMode_ != sourceImageColorMode_;
        return true;
    }

    bool DiscardStagedColorConversion(
        std::shared_ptr<PdfDocumentSession> originalSession = nullptr,
        PdfDocumentDescriptor originalDescriptor = {}) {
        if (!documentActive_) return false;
        CancelToken(colorCancel_);
        ++colorGeneration_;
        colorConvertBusy_ = false;
        colorDirty_ = false;
        currentImageColorMode_ = sourceImageColorMode_;
        const std::wstring previousStaged = std::move(stagedColorPdfPath_);
        stagedColorPdfPath_.clear();
        alternateColorVariant_.session.reset();
        const std::wstring altStaged = std::move(alternateColorVariant_.stagedTempPath);
        alternateColorVariant_ = {};
        if (originalSession) {
            SwapBackendSessionLocked(std::move(originalSession), std::move(originalDescriptor));
        } else {
            session_.reset();
        }
        RemoveFileQuietly(previousStaged);
        RemoveFileQuietly(altStaged);
        return true;
    }

    bool MarkColorConversionSaved(
        bool overwritten,
        const FileIdentityRecord& newIdentity,
        std::shared_ptr<PdfDocumentSession> reloadedSession = nullptr,
        PdfDocumentDescriptor reloadedDescriptor = {}) {
        if (!documentActive_) return false;
        colorDirty_ = false;
        if (overwritten) {
            sourceImageColorMode_ = currentImageColorMode_;
            if (newIdentity.valid) {
                documentIdentity_ = newIdentity;
            }
            const std::wstring previousStaged = std::move(stagedColorPdfPath_);
            stagedColorPdfPath_.clear();
            alternateColorVariant_.session.reset();
            const std::wstring altStaged = std::move(alternateColorVariant_.stagedTempPath);
            alternateColorVariant_ = {};
            if (reloadedSession) {
                SwapBackendSessionLocked(std::move(reloadedSession), std::move(reloadedDescriptor));
            } else {
                session_.reset();
            }
            RemoveFileQuietly(previousStaged);
            RemoveFileQuietly(altStaged);
        }
        return true;
    }
    const PdfTextMatch* MoveSearchMatch(int direction) noexcept {
        if (searchReport_.matches.empty()) { currentSearchMatch_.reset(); return nullptr; }
        if (!currentSearchMatch_) currentSearchMatch_=0u;
        else if (direction > 0) currentSearchMatch_=(*currentSearchMatch_+1u)%searchReport_.matches.size();
        else if (direction < 0) currentSearchMatch_=(*currentSearchMatch_==0u?searchReport_.matches.size()-1u:*currentSearchMatch_-1u);
        return CurrentSearchMatch();
    }

    // ---- UI-oriented state kept exposed for this phase. ----
    void SetPageSelectionActive(bool value) noexcept { pageSelectionActive_ = value; }
    bool PageSelectionActive() const noexcept { return pageSelectionActive_; }
    bool ThumbnailBatchBusy() const noexcept { return thumbnailBatchBusy_; }
    void SetThumbnailBatchBusy(bool value) noexcept { thumbnailBatchBusy_ = value; }
    bool PhotoshopBusy() const noexcept { return photoshopBusy_; }
    void SetPhotoshopBusy(bool value) noexcept { photoshopBusy_ = value; }
    bool SearchPanelActive() const noexcept { return searchPanelActive_; }
    void SetSearchPanelActive(bool value) noexcept { searchPanelActive_ = value; }
    std::wstring& TextTooltipText() noexcept { return textTooltipText_; }
    PdfAsyncRuntime& Async() noexcept { return async_; }
    std::uint64_t GalleryGeneration() const noexcept { return galleryGeneration_; }
    std::uint64_t AdvanceGalleryGeneration() noexcept { return ++galleryGeneration_; }
    std::uint64_t PhotoshopGeneration() const noexcept { return photoshopGeneration_; }
    std::uint64_t AdvancePhotoshopGeneration() noexcept { return ++photoshopGeneration_; }
    std::uint64_t ExportGeneration() const noexcept { return exportGeneration_; }
    std::uint64_t AdvanceExportGeneration() noexcept { return ++exportGeneration_; }
    bool ExportBusy() const noexcept { return exportBusy_; }
    void SetExportBusy(bool value) noexcept { exportBusy_ = value; }
    float Zoom() const noexcept { return zoom_; }
    void SetZoom(float value) noexcept { zoom_ = value; }
    bool Fit() const noexcept { return fit_; }
    void SetFit(bool value) noexcept { fit_ = value; }
    bool Spread() const noexcept { return spread_; }
    void SetSpread(bool value) noexcept { spread_=value; wheelRemainder_=0; }
    std::uint32_t ReadingPositionCount() const noexcept {
        const auto count=document_.PageCount();
        return count > 1u && spread_ ? count-1u : count;
    }
    std::uint32_t ReadingLastPage() const noexcept {
        const auto count=ReadingPositionCount();
        return count > 0u ? count-1u : 0u;
    }
    bool ZoomScrubbing() const noexcept { return zoomScrubbing_; }
    void SetZoomScrubbing(bool value) noexcept { zoomScrubbing_ = value; }
    int ZoomScrubStartX() const noexcept { return zoomScrubStartX_; }
    void SetZoomScrubStartX(int value) noexcept { zoomScrubStartX_ = value; }
    float ZoomScrubStartScale() const noexcept { return zoomScrubStartScale_; }
    void SetZoomScrubStartScale(float value) noexcept { zoomScrubStartScale_ = value; }
    void ResetPageSelection(std::size_t count) { pageSelection_.assign(count, false); }
    void SetAllPagesSelected(bool selected) { std::fill(pageSelection_.begin(), pageSelection_.end(), selected); }
    void InvertPageSelection() { for (std::size_t i = 0; i < pageSelection_.size(); ++i) pageSelection_[i] = !pageSelection_[i]; }
    void SetPageSelected(std::uint32_t pageIndex, bool selected) {
        if (pageIndex < pageSelection_.size()) pageSelection_[pageIndex] = selected;
    }
    const std::vector<bool>& PageSelection() const noexcept { return pageSelection_; }
    const std::optional<std::uint32_t>& SelectionAnchor() const noexcept { return selectionAnchor_; }
    void SetSelectionAnchor(std::uint32_t pageIndex) noexcept { selectionAnchor_ = pageIndex; }
    void ClearSelectionAnchor() noexcept { selectionAnchor_.reset(); }
    void SetGalleryScrollRow(int value) noexcept { galleryScrollRow_ = value; }
    int GalleryScrollRow() const noexcept { return galleryScrollRow_; }
    int WheelRemainder() const noexcept { return wheelRemainder_; }
    void SetWheelRemainder(int value) noexcept { wheelRemainder_ = value; }
    void ClearThumbnailImages() { thumbnailImages_.clear(); }
    void StoreThumbnailImage(std::uint32_t pageIndex, std::shared_ptr<DecodedImage> image) {
        thumbnailImages_[pageIndex] = std::move(image);
    }
    template <typename KeepSet>
    void PruneThumbnailImages(const KeepSet& keep) {
        for (auto it = thumbnailImages_.begin(); it != thumbnailImages_.end();) {
            if (keep.find(it->first) == keep.end()) it = thumbnailImages_.erase(it);
            else ++it;
        }
    }
    const std::unordered_map<std::uint32_t,std::shared_ptr<DecodedImage>>& ThumbnailImages() const noexcept { return thumbnailImages_; }
    std::vector<ID2D1Bitmap*> TakeThumbnailBitmaps() {
        std::vector<ID2D1Bitmap*> bitmaps;
        bitmaps.reserve(thumbnailBitmaps_.size());
        for (auto& entry : thumbnailBitmaps_) if (entry.second) bitmaps.push_back(entry.second);
        thumbnailBitmaps_.clear();
        return bitmaps;
    }
    template <typename KeepSet>
    std::vector<ID2D1Bitmap*> TakeThumbnailBitmapsNotIn(const KeepSet& keep) {
        std::vector<ID2D1Bitmap*> bitmaps;
        for (auto it = thumbnailBitmaps_.begin(); it != thumbnailBitmaps_.end();) {
            if (keep.find(it->first) == keep.end()) {
                if (it->second) bitmaps.push_back(it->second);
                it = thumbnailBitmaps_.erase(it);
            } else {
                ++it;
            }
        }
        return bitmaps;
    }
    void StoreThumbnailBitmap(std::uint32_t pageIndex, ID2D1Bitmap* bitmap) { thumbnailBitmaps_[pageIndex] = bitmap; }
    const std::unordered_map<std::uint32_t,ID2D1Bitmap*>& ThumbnailBitmaps() const noexcept { return thumbnailBitmaps_; }
    void ClearThumbnailGpuPromotionQueue() { thumbnailGpuPromotionQueue_.clear(); }
    void QueueThumbnailGpuPromotion(std::uint32_t pageIndex) { thumbnailGpuPromotionQueue_.push_back(pageIndex); }
    void PopThumbnailGpuPromotion() { if (!thumbnailGpuPromotionQueue_.empty()) thumbnailGpuPromotionQueue_.pop_front(); }
    const std::deque<std::uint32_t>& ThumbnailGpuPromotionQueue() const noexcept { return thumbnailGpuPromotionQueue_; }
    void SetGalleryPrefetchPending(bool value) noexcept { galleryPrefetchPending_ = value; }
    bool GalleryPrefetchPending() const noexcept { return galleryPrefetchPending_; }
    std::shared_ptr<std::atomic<bool>> GalleryCancel() const noexcept { return galleryCancel_; }
    void CancelGalleryOperation() noexcept { if (galleryCancel_) galleryCancel_->store(true, std::memory_order_relaxed); }
    std::shared_ptr<std::atomic<bool>> ResetGalleryCancel() {
        CancelGalleryOperation();
        galleryCancel_ = std::make_shared<std::atomic<bool>>(false);
        return galleryCancel_;
    }
    std::shared_ptr<std::atomic<bool>> PhotoshopCancel() const noexcept { return photoshopCancel_; }
    void CancelPhotoshopOperation() noexcept { if (photoshopCancel_) photoshopCancel_->store(true, std::memory_order_relaxed); }
    std::shared_ptr<std::atomic<bool>> ResetPhotoshopCancel() {
        CancelPhotoshopOperation();
        photoshopCancel_ = std::make_shared<std::atomic<bool>>(false);
        return photoshopCancel_;
    }
    std::shared_ptr<std::atomic<bool>> ExportCancel() const noexcept { return exportCancel_; }
    void CancelExportOperation() noexcept { if (exportCancel_) exportCancel_->store(true, std::memory_order_relaxed); }
    std::shared_ptr<std::atomic<bool>> ResetExportCancel() {
        CancelExportOperation();
        exportCancel_ = std::make_shared<std::atomic<bool>>(false);
        return exportCancel_;
    }
    std::size_t PhotoshopCompleted() const noexcept { return photoshopCompleted_; }
    void SetPhotoshopCompleted(std::size_t value) noexcept { photoshopCompleted_ = value; }
    std::size_t PhotoshopTotal() const noexcept { return photoshopTotal_; }
    void SetPhotoshopTotal(std::size_t value) noexcept { photoshopTotal_ = value; }
    std::size_t ExportCompleted() const noexcept { return exportCompleted_; }
    void SetExportCompleted(std::size_t value) noexcept { exportCompleted_ = value; }
    std::size_t ExportTotal() const noexcept { return exportTotal_; }
    void SetExportTotal(std::size_t value) noexcept { exportTotal_ = value; }

    static LogicalPathKey ResolvePathKey(const std::wstring& path, const LogicalPathKey* known = nullptr) {
        if (known && !known->empty()) return *known;
        auto key = MakeLogicalPathKey(path, L"");
        if (key.empty()) key = MakeLogicalPathKey(path, FullPath(L"."));
        return key;
    }
    void SetKeyResolver(std::function<LogicalPathKey(const std::wstring&)> resolver) {
        keyResolver_ = std::move(resolver);
    }
    LogicalPathKey IndexPathKey(const std::wstring& path, const LogicalPathKey* known = nullptr) const {
        if (known && !known->empty()) return *known;
        return keyResolver_ ? keyResolver_(path) : ResolvePathKey(path);
    }

    bool HasInactiveRecord(const std::wstring& path) const {
        const auto key = IndexPathKey(path);
        std::lock_guard<std::mutex> lock(inactiveMutex_);
        for (const auto& r : inactiveRecords_) {
            if (r.pathKey == key) return true;
        }
        return false;
    }

    std::optional<InactiveDocumentRecord> PeekInactiveRecord(
        const std::wstring& path,
        const FileIdentityRecord& currentIdentity) {
        if (!currentIdentity.valid) return std::nullopt;
        const auto key = IndexPathKey(path, &currentIdentity.logicalPathKey);
        std::lock_guard<std::mutex> lock(inactiveMutex_);
        const auto now = std::chrono::steady_clock::now();
        PruneInactiveRecordsLocked(now);
        for (const auto& r : inactiveRecords_) {
            if (r.pathKey == key) {
                if (now - r.lastReturnUse > inactiveTtl_) return std::nullopt;
                if (SameFileIdentity(r.identity, currentIdentity)) {
                    return r;
                }
                return std::nullopt;
            }
        }
        return std::nullopt;
    }

    bool RestoreInactiveDocument(
        const std::wstring& path,
        const FileIdentityRecord& currentIdentity,
        std::uint32_t pageCount,
        std::uint32_t& restoredPageIndex,
        float& restoredZoom,
        bool& restoredFit,
        float& restoredPanX,
        float& restoredPanY) {
        if (!currentIdentity.valid) return false;
        const auto key = IndexPathKey(path, &currentIdentity.logicalPathKey);
        std::lock_guard<std::mutex> lock(inactiveMutex_);
        const auto now = std::chrono::steady_clock::now();
        for (auto it = inactiveRecords_.begin(); it != inactiveRecords_.end(); ++it) {
            if (it->pathKey == key) {
                if (now - it->lastReturnUse > inactiveTtl_ || !SameFileIdentity(it->identity, currentIdentity) ||
                    it->pageCount != pageCount || it->pageIndex >= pageCount) {
                    inactiveRecords_.erase(it);
                    return false;
                }
                auto record = std::move(*it);
                inactiveRecords_.erase(it);

                restoredPageIndex = (pageCount > 0u && record.pageIndex < pageCount)
                    ? record.pageIndex : 0u;
                restoredZoom = std::clamp(record.zoom, 0.01f, 64.0f);
                restoredFit = record.fit;
                restoredPanX = record.panX;
                restoredPanY = record.panY;

                {
                    std::lock_guard<std::mutex> cacheLock(pageCacheMutex_);
                    pageCache_ = std::move(record.pages);
                    pageCacheUseSerial_ = record.lastUseSerial;
                    pageCacheGeneration_ = generation_;
                    protectedCurrentPage_ = restoredPageIndex;
                    TrimCacheBytesLocked();
                }
                CommitPageIndex(restoredPageIndex);
                fit_ = restoredFit;
                zoom_ = restoredZoom;
                return true;
            }
        }
        return false;
    }

    void InvalidateInactiveRecord(const std::wstring& path) {
        const auto key = IndexPathKey(path);
        std::lock_guard<std::mutex> lock(inactiveMutex_);
        for (auto it = inactiveRecords_.begin(); it != inactiveRecords_.end();) {
            if (it->pathKey == key) it = inactiveRecords_.erase(it);
            else ++it;
        }
    }

    void ClearAllInactiveRecords() {
        std::lock_guard<std::mutex> lock(inactiveMutex_);
        inactiveRecords_.clear();
    }

    std::size_t InactiveRecordCount() const {
        std::lock_guard<std::mutex> lock(inactiveMutex_);
        return inactiveRecords_.size();
    }

    void SetMaxInactiveDocuments(std::size_t count) noexcept {
        std::lock_guard<std::mutex> lock(inactiveMutex_);
        maxInactiveDocuments_ = count;
        PruneInactiveRecordsLocked(std::chrono::steady_clock::now());
    }

    std::size_t MaxInactiveDocuments() const noexcept {
        std::lock_guard<std::mutex> lock(inactiveMutex_);
        return maxInactiveDocuments_;
    }

    void SetInactiveTtl(std::chrono::seconds ttl) noexcept {
        std::lock_guard<std::mutex> lock(inactiveMutex_);
        inactiveTtl_ = ttl;
        PruneInactiveRecordsLocked(std::chrono::steady_clock::now());
    }

    std::chrono::seconds InactiveTtl() const noexcept {
        std::lock_guard<std::mutex> lock(inactiveMutex_);
        return inactiveTtl_;
    }

    static std::size_t CalculateImageBytes(const DecodedImage* img) noexcept {
        if (!img) return 0u;
        std::size_t bytes = img->srgbPixels.size() + img->displayPixels.size();
        if (bytes == 0u) bytes = static_cast<std::size_t>(img->width) * img->height * 4u;
        return bytes;
    }

    void SetCacheByteBudget(std::size_t bytes) {
        std::scoped_lock lock(inactiveMutex_, pageCacheMutex_);
        cacheByteBudget_=bytes;
        TrimCacheBytesLocked();
    }
    void MaintainCache() {
        std::scoped_lock lock(inactiveMutex_, pageCacheMutex_);
        TrimCacheBytesLocked();
    }

    std::size_t TotalActiveCacheBytes() const {
        std::lock_guard<std::mutex> lock(pageCacheMutex_);
        std::size_t total = 0u;
        for (const auto& pair : pageCache_) {
            total += CalculateImageBytes(pair.second.image.get());
        }
        return total;
    }

    std::size_t TotalInactiveBytes() const {
        std::lock_guard<std::mutex> lock(inactiveMutex_);
        std::size_t total = 0u;
        for (const auto& r : inactiveRecords_) {
            total += r.totalBytes;
        }
        return total;
    }

    std::size_t TotalCachedBytes() const {
        std::scoped_lock lock(inactiveMutex_, pageCacheMutex_);
        std::size_t total=0u;
        for (const auto& page : pageCache_) total+=CalculateImageBytes(page.second.image.get());
        for (const auto& record : inactiveRecords_) total+=record.totalBytes;
        return total;
    }

private:
    // Both cache locks are held. Inactive working sets are reclaimed first,
    // then active LRU pages; only the committed current page may be oversize.
    void TrimCacheBytesLocked() {
        PruneInactiveRecordsLocked(std::chrono::steady_clock::now());
        auto totalBytes = [&]() {
            std::size_t total=0u;
            for (const auto& page : pageCache_) total+=CalculateImageBytes(page.second.image.get());
            for (const auto& record : inactiveRecords_) total+=record.totalBytes;
            return total;
        };
        while (totalBytes()>cacheByteBudget_ && !inactiveRecords_.empty()) {
            const auto oldest=std::min_element(inactiveRecords_.begin(),inactiveRecords_.end(),
                [](const auto& a,const auto& b){return a.lastReturnUse<b.lastReturnUse;});
            inactiveRecords_.erase(oldest);
        }
        while (totalBytes()>cacheByteBudget_) {
            auto victim=pageCache_.end();
            for (auto it=pageCache_.begin();it!=pageCache_.end();++it) {
                if (protectedCurrentPage_ && it->first==*protectedCurrentPage_) continue;
                if (victim==pageCache_.end() || it->second.lastUseSerial<victim->second.lastUseSerial) victim=it;
            }
            if (victim==pageCache_.end()) break;
            pageCache_.erase(victim);
        }
    }
    static void CancelToken(const std::shared_ptr<std::atomic<bool>>& token) {
        if (token) token->store(true,std::memory_order_relaxed);
    }
    static std::shared_ptr<std::atomic<bool>> FreshToken() {
        return std::make_shared<std::atomic<bool>>(false);
    }

    static void RemoveFileQuietly(const std::wstring& path) noexcept {
        if (path.empty()) return;
        std::error_code ec;
        std::filesystem::remove(std::filesystem::path(path), ec);
    }

    void ResetColorState() noexcept {
        sourceImageColorMode_ = PdfImageColorMode::Unknown;
        currentImageColorMode_ = PdfImageColorMode::Unknown;
        pdfImageCount_ = 0u;
        pdfConvertibleImageCount_ = 0u;
        colorProbeBusy_ = false;
        colorConvertBusy_ = false;
        colorDirty_ = false;
        const std::wstring stale = std::move(stagedColorPdfPath_);
        stagedColorPdfPath_.clear();
        alternateColorVariant_.session.reset();
        const std::wstring staleAlt = std::move(alternateColorVariant_.stagedTempPath);
        alternateColorVariant_ = {};
        RemoveFileQuietly(stale);
        RemoveFileQuietly(staleAlt);
    }

    void SwapBackendSessionLocked(
        std::shared_ptr<PdfDocumentSession> newSession,
        PdfDocumentDescriptor newDescriptor) {
        CancelToken(pageCancel_); pageCancel_ = FreshToken();
        CancelToken(galleryCancel_); galleryCancel_ = FreshToken();
        ++pageRequestGeneration_; ++galleryGeneration_; ++prefetchGeneration_;
        pageBusy_ = false;
        pendingPageIndex_.reset();
        queuedPageRequest_.reset();
        displayedPreviewEdge_ = 0u;
        const std::wstring logicalPath = document_.path;
        session_ = std::move(newSession);
        if (newDescriptor.PageCount() > 0u) {
            newDescriptor.path = logicalPath;
            document_ = std::move(newDescriptor);
            if (pageIndex_ >= document_.PageCount()) {
                pageIndex_ = document_.PageCount() - 1u;
            }
            if (pageSelection_.size() != document_.PageCount()) {
                pageSelection_.assign(document_.PageCount(), false);
            }
        }
        ClearPageCache();
    }

    bool documentActive_=false, pageSelectionActive_=false, pageBusy_=false, thumbnailBatchBusy_=false, photoshopBusy_=false;
    bool searchPanelActive_=false, searchBusy_=false, hasText_=false;
    std::vector<std::wstring> textPages_; std::wstring textStatusError_, textTooltipText_;
    PdfTextSearchReport searchReport_{}; std::wstring searchQuery_; std::optional<std::size_t> currentSearchMatch_;
    std::uint64_t generation_=0u; PdfAsyncRuntime async_;
    std::uint64_t pageRequestGeneration_=0u, galleryGeneration_=0u, photoshopGeneration_=0u, exportGeneration_=0u;
    bool exportBusy_=false;
    PdfDocumentDescriptor document_{}; std::shared_ptr<PdfDocumentSession> session_;
    FileIdentityRecord documentIdentity_{};
    std::size_t cacheByteBudget_=128u*1024u*1024u;
    std::uint32_t pageIndex_=0u; std::optional<std::uint32_t> pendingPageIndex_; std::optional<PdfPageRequestState> queuedPageRequest_;
    std::optional<PdfPagePlacement> pagePlacement_;
    bool spread_=false;
    std::uint32_t displayedPreviewEdge_=0u; float zoom_=1.0f; bool fit_=true; bool zoomScrubbing_=false; int zoomScrubStartX_=0; float zoomScrubStartScale_=1.0f;
    std::vector<bool> pageSelection_; std::optional<std::uint32_t> selectionAnchor_;
    int galleryScrollRow_=0, wheelRemainder_=0;
    std::unordered_map<std::uint32_t,std::shared_ptr<DecodedImage>> thumbnailImages_;
    std::unordered_map<std::uint32_t,ID2D1Bitmap*> thumbnailBitmaps_;
    std::deque<std::uint32_t> thumbnailGpuPromotionQueue_; bool galleryPrefetchPending_=false;
    mutable std::unordered_map<std::uint32_t,PageCacheEntry> pageCache_;
    mutable std::uint64_t pageCacheUseSerial_=0u;
    std::optional<std::uint32_t> protectedCurrentPage_;
    std::optional<std::uint64_t> pageCacheGeneration_;
    std::unordered_set<std::uint32_t> pagePrefetchInFlight_; mutable std::mutex pageCacheMutex_;
    std::shared_ptr<std::atomic<bool>> prefetchCancel_=FreshToken(); std::uint64_t prefetchGeneration_=0u;
    std::shared_ptr<std::atomic<bool>> openCancel_=FreshToken();
    std::shared_ptr<std::atomic<bool>> pageCancel_=FreshToken();
    std::shared_ptr<std::atomic<bool>> galleryCancel_=FreshToken();
    std::shared_ptr<std::atomic<bool>> photoshopCancel_=FreshToken();
    std::shared_ptr<std::atomic<bool>> exportCancel_=FreshToken();
    std::shared_ptr<std::atomic<bool>> textCancel_=FreshToken();
    std::shared_ptr<std::atomic<bool>> colorCancel_=FreshToken();
    std::uint64_t searchGeneration_=0u;
    std::uint64_t colorGeneration_=0u;
    PdfImageColorMode sourceImageColorMode_ = PdfImageColorMode::Unknown;
    PdfImageColorMode currentImageColorMode_ = PdfImageColorMode::Unknown;
    std::size_t pdfImageCount_ = 0u;
    std::size_t pdfConvertibleImageCount_ = 0u;
    bool colorProbeBusy_ = false;
    bool colorConvertBusy_ = false;
    bool colorDirty_ = false;
    std::wstring stagedColorPdfPath_;
    struct AlternateColorVariant {
        PdfImageColorMode mode = PdfImageColorMode::Unknown;
        std::wstring stagedTempPath;
        std::shared_ptr<PdfDocumentSession> session;
        PdfDocumentDescriptor document{};
        std::unordered_map<std::uint32_t, PageCacheEntry> pageCache;
        std::uint64_t pageCacheUseSerial = 0u;
    };
    AlternateColorVariant alternateColorVariant_{};
    void PruneInactiveRecordsLocked(std::chrono::steady_clock::time_point now) {
        for (auto it = inactiveRecords_.begin(); it != inactiveRecords_.end();) {
            if (now - it->lastReturnUse > inactiveTtl_) {
                it = inactiveRecords_.erase(it);
            } else {
                ++it;
            }
        }
        while (inactiveRecords_.size() > maxInactiveDocuments_) {
            auto oldest = inactiveRecords_.begin();
            for (auto it = inactiveRecords_.begin() + 1; it != inactiveRecords_.end(); ++it) {
                if (it->lastReturnUse < oldest->lastReturnUse) oldest = it;
            }
            inactiveRecords_.erase(oldest);
        }
    }

    mutable std::mutex inactiveMutex_;
    std::function<LogicalPathKey(const std::wstring&)> keyResolver_;
    std::vector<InactiveDocumentRecord> inactiveRecords_;
    std::size_t maxInactiveDocuments_ = 2u;
    std::chrono::seconds inactiveTtl_{30};
    std::size_t photoshopCompleted_=0u, photoshopTotal_=0u, exportCompleted_=0u, exportTotal_=0u;
};
} // namespace fasticc
