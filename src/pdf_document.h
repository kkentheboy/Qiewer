#pragma once

#include "image_types.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace fasticc {

struct PdfPageDescriptor {
    float widthDip = 0.0f;
    float heightDip = 0.0f;

    bool Valid() const noexcept { return widthDip > 0.0f && heightDip > 0.0f; }
};

struct PdfDocumentDescriptor {
    std::wstring path;
    std::vector<PdfPageDescriptor> pages;

    std::uint32_t PageCount() const noexcept {
        return static_cast<std::uint32_t>(pages.size());
    }
};

bool IsPdfDocumentPath(const std::wstring& path) noexcept;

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
        const std::atomic<bool>* cancel = nullptr);

    std::uint32_t PageCount() const noexcept;
    const std::wstring& Path() const noexcept;

    bool PageDescriptor(std::uint32_t pageIndex, PdfPageDescriptor& out,
        std::wstring& error, const std::atomic<bool>* cancel = nullptr,
        bool highPriority = false);

    bool RenderPreview(std::uint32_t pageIndex, std::uint32_t maximumEdge,
        std::shared_ptr<DecodedImage>& out, std::wstring& error,
        const std::atomic<bool>* cancel = nullptr,
        bool highPriority = false);

    bool RenderPreviewBatch(const std::vector<std::uint32_t>& pageIndices,
        std::uint32_t maximumEdge,
        std::vector<std::pair<std::uint32_t, std::shared_ptr<DecodedImage>>>& out,
        std::vector<std::pair<std::uint32_t, PdfPageDescriptor>>* descriptors,
        std::wstring& error, const std::atomic<bool>* cancel = nullptr);

    bool RenderPng(std::uint32_t pageIndex, const std::wstring& outputPath,
        std::uint32_t targetDpi, std::wstring& error,
        const std::atomic<bool>* cancel = nullptr);

    bool RenderPagesPng(
        const std::vector<std::pair<std::uint32_t, std::wstring>>& pagesAndOutputs,
        std::uint32_t targetDpi, std::wstring& error,
        const std::atomic<bool>* cancel = nullptr,
        const std::function<void(std::size_t, std::size_t)>& progress = {});

private:
    struct Impl;
    explicit PdfDocumentSession(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

// Convenience one-shot helpers used by normal folder thumbnails and callers
// that do not own a document session. Document mode should prefer PdfDocumentSession.
bool LoadPdfDocumentDescriptor(const std::wstring& path, PdfDocumentDescriptor& out,
    std::wstring& error, const std::atomic<bool>* cancel = nullptr);

bool RenderPdfPagePreview(const std::wstring& path, std::uint32_t pageIndex,
    std::uint32_t maximumEdge, std::shared_ptr<DecodedImage>& out,
    std::wstring& error, const std::atomic<bool>* cancel = nullptr);

bool RenderPdfPagePreviewBatch(const std::wstring& path,
    const std::vector<std::uint32_t>& pageIndices, std::uint32_t maximumEdge,
    std::vector<std::pair<std::uint32_t, std::shared_ptr<DecodedImage>>>& out,
    std::wstring& error, const std::atomic<bool>* cancel = nullptr);

bool RenderPdfPagePng(const std::wstring& path, std::uint32_t pageIndex,
    const std::wstring& outputPath, std::uint32_t targetDpi,
    std::wstring& error, const std::atomic<bool>* cancel = nullptr);

bool RenderPdfPagesPng(const std::wstring& path,
    const std::vector<std::pair<std::uint32_t, std::wstring>>& pagesAndOutputs,
    std::uint32_t targetDpi, std::wstring& error,
    const std::atomic<bool>* cancel = nullptr,
    const std::function<void(std::size_t, std::size_t)>& progress = {});

} // namespace fasticc
