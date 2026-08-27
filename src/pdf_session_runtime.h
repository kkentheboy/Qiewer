#pragma once
#include "image_types.h"
#include "pdf_async_runtime.h"
#include "pdf_document.h"
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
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
struct PdfPageRequestState {
    std::uint32_t pageIndex=0u;
    std::uint32_t previewEdge=2200u;
    bool preserveView=false;
};
struct PdfPageWork {
    std::uint64_t operationGeneration=0u;
    std::shared_ptr<std::atomic<bool>> cancel;
};
struct PdfPageCompletion {
    bool expected=false;
    std::optional<PdfPageRequestState> queued;
};
struct PdfTextWork {
    std::uint64_t searchGeneration=0u;
    std::shared_ptr<std::atomic<bool>> cancel;
};
class PdfSessionRuntime {
public:
    // ---- Read-only core session state. Mutations go through behavior methods. ----
    bool DocumentActive() const noexcept { return documentActive_; }
    bool PageBusy() const noexcept { return pageBusy_; }
    bool SearchBusy() const noexcept { return searchBusy_; }
    bool HasText() const noexcept { return hasText_; }
    const std::vector<std::wstring>& TextPages() const noexcept { return textPages_; }
    const std::wstring& TextStatusError() const noexcept { return textStatusError_; }
    std::uint64_t Generation() const noexcept { return generation_; }
    std::uint64_t PageRequestGeneration() const noexcept { return pageRequestGeneration_; }
    std::uint64_t SearchGeneration() const noexcept { return searchGeneration_; }
    const PdfDocumentDescriptor& Document() const noexcept { return document_; }
    const std::shared_ptr<PdfDocumentSession>& Session() const noexcept { return session_; }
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
        openCancel_=FreshToken(); pageCancel_=FreshToken(); galleryCancel_=FreshToken();
        photoshopCancel_=FreshToken(); exportCancel_=FreshToken(); textCancel_=FreshToken();
        ++pageRequestGeneration_; ++galleryGeneration_; ++photoshopGeneration_; ++exportGeneration_; ++searchGeneration_;
        searchBusy_=true; searchPanelActive_=false; hasText_=false; textPages_.clear(); textStatusError_.clear();
        ClearPageCache();
        session_.reset();
        documentActive_=true; pageSelectionActive_=false; pageBusy_=true;
        thumbnailBatchBusy_=false; photoshopBusy_=false; exportBusy_=false;
        pageIndex_=initialPage; wheelRemainder_=0; pendingPageIndex_.reset(); queuedPageRequest_.reset();
        displayedPreviewEdge_=0u; fit_=true; zoom_=1.0f;
        document_={}; document_.path=path;
        return ++generation_;
    }
    void CompleteDocumentOpen(std::shared_ptr<PdfDocumentSession> session,
                              PdfDocumentDescriptor document,
                              std::uint32_t pageIndex) {
        session_=std::move(session); document_=std::move(document); pageIndex_=pageIndex;
        pageBusy_=false; pendingPageIndex_.reset(); queuedPageRequest_.reset();
        hasText_=false; textPages_.clear(); textStatusError_.clear();
        pageSelection_.assign(document_.PageCount(), false);
    }
    void FailDocumentOpen() {
        pageBusy_=false; pendingPageIndex_.reset(); queuedPageRequest_.reset();
        documentActive_=false; session_.reset();
        searchBusy_=false; hasText_=false; textPages_.clear();
    }
    void ExitDocumentSession() {
        CancelToken(openCancel_); CancelToken(pageCancel_); CancelToken(galleryCancel_);
        CancelToken(photoshopCancel_); CancelToken(exportCancel_); CancelToken(textCancel_);
        ++generation_; ++pageRequestGeneration_; ++galleryGeneration_; ++photoshopGeneration_; ++exportGeneration_; ++searchGeneration_;
        documentActive_=false; pageSelectionActive_=false; pageBusy_=false; thumbnailBatchBusy_=false;
        photoshopBusy_=false; exportBusy_=false; searchBusy_=false; searchPanelActive_=false; hasText_=false;
        wheelRemainder_=0; pendingPageIndex_.reset(); queuedPageRequest_.reset(); textPages_.clear(); textStatusError_.clear();
        document_={}; session_.reset(); displayedPreviewEdge_=0u; pageSelection_.clear(); selectionAnchor_.reset();
        galleryPrefetchPending_=false; thumbnailGpuPromotionQueue_.clear();
        ClearPageCache();
    }
    void ApplyPageDescriptors(const std::vector<std::pair<std::uint32_t,PdfPageDescriptor>>& descriptors) {
        for (const auto& entry : descriptors) {
            if (entry.first < document_.pages.size() && entry.second.Valid()) document_.pages[entry.first]=entry.second;
        }
    }

    // Foreground page request lifecycle.
    void CommitCachedPage(std::uint32_t pageIndex) {
        pageIndex_=pageIndex; pendingPageIndex_.reset(); queuedPageRequest_.reset(); pageBusy_=false;
    }
    void QueuePageRequest(PdfPageRequestState request) {
        queuedPageRequest_=request; pendingPageIndex_=request.pageIndex; CancelToken(pageCancel_);
    }
    PdfPageWork BeginPageRequest(std::uint32_t pageIndex) {
        CancelToken(pageCancel_); pageCancel_=FreshToken();
        PdfPageWork work{++pageRequestGeneration_, pageCancel_};
        pageBusy_=true; pendingPageIndex_=pageIndex;
        return work;
    }
    void AbortPageRequestStart() { pageBusy_=false; pendingPageIndex_.reset(); }
    PdfPageCompletion FinishPageRequest(std::uint32_t resultPageIndex) {
        PdfPageCompletion completion;
        pageBusy_=false;
        if (queuedPageRequest_) {
            completion.queued=queuedPageRequest_;
            queuedPageRequest_.reset(); pendingPageIndex_.reset();
            return completion;
        }
        completion.expected=pendingPageIndex_ && *pendingPageIndex_==resultPageIndex;
        pendingPageIndex_.reset();
        return completion;
    }
    void CommitPageIndex(std::uint32_t pageIndex) noexcept { pageIndex_=pageIndex; }
    void SetDisplayedPreviewEdge(std::uint32_t edge) noexcept { displayedPreviewEdge_=edge; }

    // Page cache + speculative page reservations.
    void ClearPageCache() {
        std::lock_guard<std::mutex> lock(pageCacheMutex_);
        pageCache_.clear(); pagePrefetchInFlight_.clear();
    }
    void StorePageCache(std::uint32_t pageIndex, std::shared_ptr<DecodedImage> image) {
        if (!image) return;
        std::lock_guard<std::mutex> lock(pageCacheMutex_);
        if (pageCache_.size()>=32u) pageCache_.clear();
        pageCache_[pageIndex]=std::move(image);
    }
    std::shared_ptr<DecodedImage> FindPageCache(std::uint32_t pageIndex) const {
        std::lock_guard<std::mutex> lock(pageCacheMutex_);
        const auto it=pageCache_.find(pageIndex);
        return it==pageCache_.end()?nullptr:it->second;
    }
    bool ReservePagePrefetch(std::uint32_t pageIndex, std::uint32_t previewEdge) {
        std::lock_guard<std::mutex> lock(pageCacheMutex_);
        const auto cached=pageCache_.find(pageIndex);
        const bool meets=cached!=pageCache_.end() && cached->second &&
            std::max(cached->second->width,cached->second->height)>=previewEdge;
        if (meets || pagePrefetchInFlight_.count(pageIndex)!=0u) return false;
        pagePrefetchInFlight_.insert(pageIndex); return true;
    }
    void FinishPagePrefetch(std::uint32_t pageIndex) {
        std::lock_guard<std::mutex> lock(pageCacheMutex_); pagePrefetchInFlight_.erase(pageIndex);
    }

    // Text extraction/search lifecycle.
    void CancelTextSearch() {
        CancelToken(textCancel_); ++searchGeneration_; searchBusy_=false; searchPanelActive_=false;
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

    // ---- UI-oriented state kept exposed for this phase. ----
    bool& PageSelectionActive() noexcept { return pageSelectionActive_; }
    bool PageSelectionActive() const noexcept { return pageSelectionActive_; }
    bool& ThumbnailBatchBusy() noexcept { return thumbnailBatchBusy_; }
    bool& PhotoshopBusy() noexcept { return photoshopBusy_; }
    bool& SearchPanelActive() noexcept { return searchPanelActive_; }
    std::wstring& TextTooltipText() noexcept { return textTooltipText_; }
    PdfAsyncRuntime& Async() noexcept { return async_; }
    std::uint64_t& GalleryGeneration() noexcept { return galleryGeneration_; }
    std::uint64_t& PhotoshopGeneration() noexcept { return photoshopGeneration_; }
    std::uint64_t& ExportGeneration() noexcept { return exportGeneration_; }
    bool& ExportBusy() noexcept { return exportBusy_; }
    float& Zoom() noexcept { return zoom_; }
    bool& Fit() noexcept { return fit_; }
    bool& ZoomScrubbing() noexcept { return zoomScrubbing_; }
    int& ZoomScrubStartX() noexcept { return zoomScrubStartX_; }
    float& ZoomScrubStartScale() noexcept { return zoomScrubStartScale_; }
    std::vector<bool>& PageSelection() noexcept { return pageSelection_; }
    const std::vector<bool>& PageSelection() const noexcept { return pageSelection_; }
    std::optional<std::uint32_t>& SelectionAnchor() noexcept { return selectionAnchor_; }
    int& GalleryScrollRow() noexcept { return galleryScrollRow_; }
    int GalleryScrollRow() const noexcept { return galleryScrollRow_; }
    int& WheelRemainder() noexcept { return wheelRemainder_; }
    std::unordered_map<std::uint32_t,std::shared_ptr<DecodedImage>>& ThumbnailImages() noexcept { return thumbnailImages_; }
    const std::unordered_map<std::uint32_t,std::shared_ptr<DecodedImage>>& ThumbnailImages() const noexcept { return thumbnailImages_; }
    std::unordered_map<std::uint32_t,ID2D1Bitmap*>& ThumbnailBitmaps() noexcept { return thumbnailBitmaps_; }
    const std::unordered_map<std::uint32_t,ID2D1Bitmap*>& ThumbnailBitmaps() const noexcept { return thumbnailBitmaps_; }
    std::deque<std::uint32_t>& ThumbnailGpuPromotionQueue() noexcept { return thumbnailGpuPromotionQueue_; }
    const std::deque<std::uint32_t>& ThumbnailGpuPromotionQueue() const noexcept { return thumbnailGpuPromotionQueue_; }
    bool& GalleryPrefetchPending() noexcept { return galleryPrefetchPending_; }
    bool GalleryPrefetchPending() const noexcept { return galleryPrefetchPending_; }
    std::shared_ptr<std::atomic<bool>>& GalleryCancel() noexcept { return galleryCancel_; }
    std::shared_ptr<std::atomic<bool>>& PhotoshopCancel() noexcept { return photoshopCancel_; }
    std::shared_ptr<std::atomic<bool>>& ExportCancel() noexcept { return exportCancel_; }
    std::size_t& PhotoshopCompleted() noexcept { return photoshopCompleted_; }
    std::size_t& PhotoshopTotal() noexcept { return photoshopTotal_; }
    std::size_t& ExportCompleted() noexcept { return exportCompleted_; }
    std::size_t& ExportTotal() noexcept { return exportTotal_; }

private:
    static void CancelToken(const std::shared_ptr<std::atomic<bool>>& token) {
        if (token) token->store(true,std::memory_order_relaxed);
    }
    static std::shared_ptr<std::atomic<bool>> FreshToken() {
        return std::make_shared<std::atomic<bool>>(false);
    }

    bool documentActive_=false, pageSelectionActive_=false, pageBusy_=false, thumbnailBatchBusy_=false, photoshopBusy_=false;
    bool searchPanelActive_=false, searchBusy_=false, hasText_=false;
    std::vector<std::wstring> textPages_; std::wstring textStatusError_, textTooltipText_;
    std::uint64_t generation_=0u; PdfAsyncRuntime async_;
    std::uint64_t pageRequestGeneration_=0u, galleryGeneration_=0u, photoshopGeneration_=0u, exportGeneration_=0u;
    bool exportBusy_=false;
    PdfDocumentDescriptor document_{}; std::shared_ptr<PdfDocumentSession> session_;
    std::uint32_t pageIndex_=0u; std::optional<std::uint32_t> pendingPageIndex_; std::optional<PdfPageRequestState> queuedPageRequest_;
    std::uint32_t displayedPreviewEdge_=0u; float zoom_=1.0f; bool fit_=true; bool zoomScrubbing_=false; int zoomScrubStartX_=0; float zoomScrubStartScale_=1.0f;
    std::vector<bool> pageSelection_; std::optional<std::uint32_t> selectionAnchor_;
    int galleryScrollRow_=0, wheelRemainder_=0;
    std::unordered_map<std::uint32_t,std::shared_ptr<DecodedImage>> thumbnailImages_;
    std::unordered_map<std::uint32_t,ID2D1Bitmap*> thumbnailBitmaps_;
    std::deque<std::uint32_t> thumbnailGpuPromotionQueue_; bool galleryPrefetchPending_=false;
    std::unordered_map<std::uint32_t,std::shared_ptr<DecodedImage>> pageCache_;
    std::unordered_set<std::uint32_t> pagePrefetchInFlight_; mutable std::mutex pageCacheMutex_;
    std::shared_ptr<std::atomic<bool>> prefetchCancel_=FreshToken(); std::uint64_t prefetchGeneration_=0u;
    std::shared_ptr<std::atomic<bool>> openCancel_=FreshToken();
    std::shared_ptr<std::atomic<bool>> pageCancel_=FreshToken();
    std::shared_ptr<std::atomic<bool>> galleryCancel_=FreshToken();
    std::shared_ptr<std::atomic<bool>> photoshopCancel_=FreshToken();
    std::shared_ptr<std::atomic<bool>> exportCancel_=FreshToken();
    std::shared_ptr<std::atomic<bool>> textCancel_=FreshToken();
    std::uint64_t searchGeneration_=0u;
    std::size_t photoshopCompleted_=0u, photoshopTotal_=0u, exportCompleted_=0u, exportTotal_=0u;
};
} // namespace fasticc
