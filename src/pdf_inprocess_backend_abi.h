#pragma once

#include "pdf_document.h"
#include "pdf_text_search.h"

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace fasticc {

class PdfDocumentSessionInProcess final {
public:
    ~PdfDocumentSessionInProcess();
    PdfDocumentSessionInProcess(const PdfDocumentSessionInProcess&) = delete;
    PdfDocumentSessionInProcess& operator=(const PdfDocumentSessionInProcess&) = delete;
    static std::shared_ptr<PdfDocumentSessionInProcess> Open(const std::wstring&, std::wstring&, const PdfCancellationProbe&);
    static std::shared_ptr<PdfDocumentSessionInProcess> Open(const std::wstring&, std::wstring&, const std::atomic<bool>* = nullptr);
    std::uint32_t PageCount() const noexcept;
    const std::wstring& Path() const noexcept;
    bool PageDescriptor(std::uint32_t, PdfPageDescriptor&, std::wstring&, const PdfCancellationProbe&, bool = false);
    bool PageDescriptor(std::uint32_t, PdfPageDescriptor&, std::wstring&, const std::atomic<bool>* = nullptr, bool = false);
    bool RenderPreview(std::uint32_t, std::uint32_t, std::shared_ptr<DecodedImage>&, std::wstring&, const PdfCancellationProbe&, bool = false);
    bool RenderPreview(std::uint32_t, std::uint32_t, std::shared_ptr<DecodedImage>&, std::wstring&, const std::atomic<bool>* = nullptr, bool = false);
    bool RenderPreviewRegion(std::uint32_t, const PdfPageRegionSpec&, std::shared_ptr<DecodedImage>&, std::wstring&, const PdfCancellationProbe&, bool = false);
    bool RenderPreviewRegion(std::uint32_t, const PdfPageRegionSpec&, std::shared_ptr<DecodedImage>&, std::wstring&, const std::atomic<bool>* = nullptr, bool = false);
    bool RenderPreviewBatch(const std::vector<std::uint32_t>&, std::uint32_t,
        std::vector<std::pair<std::uint32_t, std::shared_ptr<DecodedImage>>>&,
        std::vector<std::pair<std::uint32_t, PdfPageDescriptor>>*, std::wstring&, const PdfCancellationProbe&);
    bool RenderPreviewBatch(const std::vector<std::uint32_t>&, std::uint32_t,
        std::vector<std::pair<std::uint32_t, std::shared_ptr<DecodedImage>>>&,
        std::vector<std::pair<std::uint32_t, PdfPageDescriptor>>*, std::wstring&, const std::atomic<bool>* = nullptr);
    bool RenderPng(std::uint32_t, const std::wstring&, std::uint32_t, std::wstring&, const PdfCancellationProbe&,
        FileIdentityRecord* committedIdentity = nullptr);
    bool RenderPng(std::uint32_t, const std::wstring&, std::uint32_t, std::wstring&, const std::atomic<bool>* = nullptr);
    bool RenderPagesPng(const std::vector<std::pair<std::uint32_t, std::wstring>>&, std::uint32_t, std::wstring&,
        const PdfCancellationProbe&, const std::function<void(std::size_t, std::size_t)>& = {});
    bool RenderPagesPng(const std::vector<std::pair<std::uint32_t, std::wstring>>&, std::uint32_t, std::wstring&,
        const std::atomic<bool>* = nullptr, const std::function<void(std::size_t, std::size_t)>& = {});
private:
    struct Impl;
    explicit PdfDocumentSessionInProcess(std::shared_ptr<Impl>);
    std::shared_ptr<Impl> impl_;
};

bool IsPdfDocumentPathInProcess(const std::wstring&) noexcept;
bool LoadPdfDocumentDescriptorInProcess(const std::wstring&, PdfDocumentDescriptor&, std::wstring&, const PdfCancellationProbe&);
bool LoadPdfDocumentDescriptorInProcess(const std::wstring&, PdfDocumentDescriptor&, std::wstring&, const std::atomic<bool>* = nullptr);
bool RenderPdfPagePreviewInProcess(const std::wstring&, std::uint32_t, std::uint32_t, std::shared_ptr<DecodedImage>&, std::wstring&, const PdfCancellationProbe&);
bool RenderPdfPagePreviewInProcess(const std::wstring&, std::uint32_t, std::uint32_t, std::shared_ptr<DecodedImage>&, std::wstring&, const std::atomic<bool>* = nullptr);
bool RenderPdfPagePreviewBatchInProcess(const std::wstring&, const std::vector<std::uint32_t>&, std::uint32_t,
    std::vector<std::pair<std::uint32_t, std::shared_ptr<DecodedImage>>>&, std::wstring&, const PdfCancellationProbe&);
bool RenderPdfPagePreviewBatchInProcess(const std::wstring&, const std::vector<std::uint32_t>&, std::uint32_t,
    std::vector<std::pair<std::uint32_t, std::shared_ptr<DecodedImage>>>&, std::wstring&, const std::atomic<bool>* = nullptr);
bool RenderPdfPagePngInProcess(const std::wstring&, std::uint32_t, const std::wstring&, std::uint32_t, std::wstring&, const PdfCancellationProbe&);
bool RenderPdfPagePngInProcess(const std::wstring&, std::uint32_t, const std::wstring&, std::uint32_t, std::wstring&, const std::atomic<bool>* = nullptr);
bool RenderPdfPagesPngInProcess(const std::wstring&, const std::vector<std::pair<std::uint32_t, std::wstring>>&, std::uint32_t, std::wstring&,
    const PdfCancellationProbe&, const std::function<void(std::size_t, std::size_t)>& = {});
bool RenderPdfPagesPngInProcess(const std::wstring&, const std::vector<std::pair<std::uint32_t, std::wstring>>&, std::uint32_t, std::wstring&,
    const std::atomic<bool>* = nullptr, const std::function<void(std::size_t, std::size_t)>& = {});
bool ExtractPdfTextPagesInProcess(const std::wstring&, std::vector<std::wstring>&, std::wstring&, const std::atomic<bool>* = nullptr);
bool SearchPdfTextLayerInProcess(const std::wstring&, const std::wstring&, PdfTextSearchReport&, std::wstring&, const std::atomic<bool>* = nullptr);
bool CheckPdfHasTextLayerInProcess(const std::wstring&, const std::atomic<bool>* = nullptr);

} // namespace fasticc
