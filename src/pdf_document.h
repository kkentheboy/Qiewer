#pragma once

#include "image_types.h"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace fasticc {

struct FileIdentityRecord;

struct PdfPageDescriptor {
    float widthDip = 0.0f;
    float heightDip = 0.0f;

    bool Valid() const noexcept { return widthDip > 0.0f && heightDip > 0.0f; }
};

struct PdfPageRegionSpec {
    float sourceX = 0.0f;
    float sourceY = 0.0f;
    float sourceW = 0.0f;
    float sourceH = 0.0f;
    std::uint32_t targetWidth = 0u;
    std::uint32_t targetHeight = 0u;

    bool Valid() const noexcept {
        return std::isfinite(sourceX) && std::isfinite(sourceY) &&
            std::isfinite(sourceW) && std::isfinite(sourceH) &&
            sourceW > 0.0f && sourceH > 0.0f &&
            targetWidth > 0u && targetWidth <= 4096u &&
            targetHeight > 0u && targetHeight <= 4096u;
    }
};

struct PdfDocumentDescriptor {
    std::wstring path;
    std::vector<PdfPageDescriptor> pages;

    std::uint32_t PageCount() const noexcept {
        return static_cast<std::uint32_t>(pages.size());
    }
};

bool IsPdfDocumentPath(const std::wstring& path) noexcept;

// Probe wrapper carrying an owning, thread-safe cancellation check without
// borrowed stack references or separate mirror polling threads.
class PdfCancellationProbe {
public:
    PdfCancellationProbe() noexcept = default;
    PdfCancellationProbe(std::nullptr_t) noexcept {}
    /* implicit */ PdfCancellationProbe(std::function<bool()> probe) : probe_(std::move(probe)) {}

    bool operator()() const {
        return probe_ ? probe_() : false;
    }

    bool IsCancelled() const {
        return probe_ ? probe_() : false;
    }

    explicit operator bool() const noexcept {
        return static_cast<bool>(probe_);
    }

private:
    std::function<bool()> probe_;
};

// A PDF document is opened once on a dedicated MTA worker owned by this session.
// Page renders, page metadata, thumbnail batches and exports are serialized on
// that worker so ordinary page navigation never re-opens the same PDF file.
class PdfDocumentSession final {
public:
    ~PdfDocumentSession();
    PdfDocumentSession(const PdfDocumentSession&) = delete;
    PdfDocumentSession& operator=(const PdfDocumentSession&) = delete;

    static std::shared_ptr<PdfDocumentSession> Open(
        const std::wstring& path, std::wstring& error,
        const PdfCancellationProbe& probe);
    static std::shared_ptr<PdfDocumentSession> Open(
        const std::wstring& path, std::wstring& error,
        const std::atomic<bool>* cancel = nullptr);

    std::uint32_t PageCount() const noexcept;
    const std::wstring& Path() const noexcept;

    bool PageDescriptor(std::uint32_t pageIndex, PdfPageDescriptor& out,
        std::wstring& error, const PdfCancellationProbe& probe,
        bool highPriority = false);
    bool PageDescriptor(std::uint32_t pageIndex, PdfPageDescriptor& out,
        std::wstring& error, const std::atomic<bool>* cancel = nullptr,
        bool highPriority = false);

    bool RenderPreview(std::uint32_t pageIndex, std::uint32_t maximumEdge,
        std::shared_ptr<DecodedImage>& out, std::wstring& error,
        const PdfCancellationProbe& probe,
        bool highPriority = false);
    bool RenderPreview(std::uint32_t pageIndex, std::uint32_t maximumEdge,
        std::shared_ptr<DecodedImage>& out, std::wstring& error,
        const std::atomic<bool>* cancel = nullptr,
        bool highPriority = false);

    bool RenderPreviewRegion(std::uint32_t pageIndex, const PdfPageRegionSpec& region,
        std::shared_ptr<DecodedImage>& out, std::wstring& error,
        const PdfCancellationProbe& probe,
        bool highPriority = false);
    bool RenderPreviewRegion(std::uint32_t pageIndex, const PdfPageRegionSpec& region,
        std::shared_ptr<DecodedImage>& out, std::wstring& error,
        const std::atomic<bool>* cancel = nullptr,
        bool highPriority = false);

    bool RenderPreviewBatch(const std::vector<std::uint32_t>& pageIndices,
        std::uint32_t maximumEdge,
        std::vector<std::pair<std::uint32_t, std::shared_ptr<DecodedImage>>>& out,
        std::vector<std::pair<std::uint32_t, PdfPageDescriptor>>* descriptors,
        std::wstring& error, const PdfCancellationProbe& probe);
    bool RenderPreviewBatch(const std::vector<std::uint32_t>& pageIndices,
        std::uint32_t maximumEdge,
        std::vector<std::pair<std::uint32_t, std::shared_ptr<DecodedImage>>>& out,
        std::vector<std::pair<std::uint32_t, PdfPageDescriptor>>* descriptors,
        std::wstring& error, const std::atomic<bool>* cancel = nullptr);

    bool RenderPng(std::uint32_t pageIndex, const std::wstring& outputPath,
        std::uint32_t targetDpi, std::wstring& error,
        const PdfCancellationProbe& probe,
        // Both backends return the identity captured by the final transaction;
        // the remote proxy transports it without querying the output pathname.
        FileIdentityRecord* committedIdentity = nullptr);
    bool RenderPng(std::uint32_t pageIndex, const std::wstring& outputPath,
        std::uint32_t targetDpi, std::wstring& error,
        const std::atomic<bool>* cancel = nullptr);

    bool RenderPagesPng(
        const std::vector<std::pair<std::uint32_t, std::wstring>>& pagesAndOutputs,
        std::uint32_t targetDpi, std::wstring& error,
        const PdfCancellationProbe& probe,
        const std::function<void(std::size_t, std::size_t)>& progress = {});
    bool RenderPagesPng(
        const std::vector<std::pair<std::uint32_t, std::wstring>>& pagesAndOutputs,
        std::uint32_t targetDpi, std::wstring& error,
        const std::atomic<bool>* cancel = nullptr,
        const std::function<void(std::size_t, std::size_t)>& progress = {});

private:
    struct Impl;
    explicit PdfDocumentSession(std::shared_ptr<Impl> impl);
    std::shared_ptr<Impl> impl_;
};

// Convenience one-shot helpers used by normal folder thumbnails and callers
// that do not own a document session. Document mode should prefer PdfDocumentSession.
bool LoadPdfDocumentDescriptor(const std::wstring& path, PdfDocumentDescriptor& out,
    std::wstring& error, const PdfCancellationProbe& probe);
bool LoadPdfDocumentDescriptor(const std::wstring& path, PdfDocumentDescriptor& out,
    std::wstring& error, const std::atomic<bool>* cancel = nullptr);

bool RenderPdfPagePreview(const std::wstring& path, std::uint32_t pageIndex,
    std::uint32_t maximumEdge, std::shared_ptr<DecodedImage>& out,
    std::wstring& error, const PdfCancellationProbe& probe);
bool RenderPdfPagePreview(const std::wstring& path, std::uint32_t pageIndex,
    std::uint32_t maximumEdge, std::shared_ptr<DecodedImage>& out,
    std::wstring& error, const std::atomic<bool>* cancel = nullptr);

bool RenderPdfPagePreviewBatch(const std::wstring& path,
    const std::vector<std::uint32_t>& pageIndices, std::uint32_t maximumEdge,
    std::vector<std::pair<std::uint32_t, std::shared_ptr<DecodedImage>>>& out,
    std::wstring& error, const PdfCancellationProbe& probe);
bool RenderPdfPagePreviewBatch(const std::wstring& path,
    const std::vector<std::uint32_t>& pageIndices, std::uint32_t maximumEdge,
    std::vector<std::pair<std::uint32_t, std::shared_ptr<DecodedImage>>>& out,
    std::wstring& error, const std::atomic<bool>* cancel = nullptr);

bool RenderPdfPagePng(const std::wstring& path, std::uint32_t pageIndex,
    const std::wstring& outputPath, std::uint32_t targetDpi,
    std::wstring& error, const PdfCancellationProbe& probe);
bool RenderPdfPagePng(const std::wstring& path, std::uint32_t pageIndex,
    const std::wstring& outputPath, std::uint32_t targetDpi,
    std::wstring& error, const std::atomic<bool>* cancel = nullptr);

bool RenderPdfPagesPng(const std::wstring& path,
    const std::vector<std::pair<std::uint32_t, std::wstring>>& pagesAndOutputs,
    std::uint32_t targetDpi, std::wstring& error,
    const PdfCancellationProbe& probe,
    const std::function<void(std::size_t, std::size_t)>& progress = {});
bool RenderPdfPagesPng(const std::wstring& path,
    const std::vector<std::pair<std::uint32_t, std::wstring>>& pagesAndOutputs,
    std::uint32_t targetDpi, std::wstring& error,
    const std::atomic<bool>* cancel = nullptr,
    const std::function<void(std::size_t, std::size_t)>& progress = {});

} // namespace fasticc
