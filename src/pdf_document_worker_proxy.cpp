#include "pdf_document.h"

#include "ipc/pdf_worker_client_win.h"
#include "pdf_inprocess_backend_abi.h"

#include <algorithm>
#include <cwctype>
#include <mutex>
#include <utility>

namespace fasticc {
namespace {

using fasticc::ipc::pdfworker::CallStatus;
using fasticc::ipc::pdfworker::PdfWorkerClient;

bool ShouldFallback(CallStatus status) noexcept {
    return status == CallStatus::Disabled || status == CallStatus::TransportFailed;
}

} // namespace

struct PdfDocumentSession::Impl {
    std::wstring path;
    std::uint32_t pageCount = 0u;
    std::uint64_t sessionLease = 0u;
    std::shared_ptr<PdfDocumentSessionInProcess> fallback;
    mutable std::mutex fallbackMutex;

    std::shared_ptr<PdfDocumentSessionInProcess> EnsureFallback(
        std::wstring& error, const std::atomic<bool>* cancel) {
        std::lock_guard<std::mutex> lock(fallbackMutex);
        if (fallback) return fallback;
        fallback = PdfDocumentSessionInProcess::Open(path, error, cancel);
        if (fallback) pageCount = fallback->PageCount();
        return fallback;
    }
};

PdfDocumentSession::PdfDocumentSession(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
PdfDocumentSession::~PdfDocumentSession() {
    if (impl_) PdfWorkerClient::Shared().ReleaseSession(impl_->sessionLease);
}

bool IsPdfDocumentPath(const std::wstring& path) noexcept {
    return IsPdfDocumentPathInProcess(path);
}

std::shared_ptr<PdfDocumentSession> PdfDocumentSession::Open(
    const std::wstring& path, std::wstring& error, const std::atomic<bool>* cancel) {
    error.clear();
    if (!IsPdfDocumentPath(path)) {
        error = L"不是 PDF 文件";
        return {};
    }

    std::uint32_t pageCount = 0u;
    std::uint64_t sessionLease = 0u;
    const CallStatus remote =
        PdfWorkerClient::Shared().Open(path, pageCount, error, cancel, 0u, &sessionLease);
    if (remote == CallStatus::Success) {
        auto impl = std::make_unique<Impl>();
        impl->path = path;
        impl->pageCount = pageCount;
        impl->sessionLease = sessionLease;
        return std::shared_ptr<PdfDocumentSession>(new PdfDocumentSession(std::move(impl)));
    }
    if (!ShouldFallback(remote)) return {};

    std::wstring fallbackError;
    auto fallback = PdfDocumentSessionInProcess::Open(path, fallbackError, cancel);
    if (!fallback) {
        if (!fallbackError.empty()) error = std::move(fallbackError);
        return {};
    }
    auto impl = std::make_unique<Impl>();
    impl->path = path;
    impl->pageCount = fallback->PageCount();
    impl->fallback = std::move(fallback);
    error.clear();
    return std::shared_ptr<PdfDocumentSession>(new PdfDocumentSession(std::move(impl)));
}

std::uint32_t PdfDocumentSession::PageCount() const noexcept {
    return impl_ ? impl_->pageCount : 0u;
}

const std::wstring& PdfDocumentSession::Path() const noexcept {
    static const std::wstring empty;
    return impl_ ? impl_->path : empty;
}

bool PdfDocumentSession::PageDescriptor(
    std::uint32_t pageIndex, PdfPageDescriptor& out, std::wstring& error,
    const std::atomic<bool>* cancel, bool highPriority) {
    (void)highPriority;
    out = {};
    error.clear();
    if (!impl_ || pageIndex >= impl_->pageCount) {
        error = L"PDF 页码无效";
        return false;
    }
    if (impl_->fallback) {
        return impl_->fallback->PageDescriptor(pageIndex, out, error, cancel, highPriority);
    }

    const CallStatus remote = PdfWorkerClient::Shared().PageDescriptor(
        impl_->path, pageIndex, out, error, cancel, 0u);
    if (remote == CallStatus::Success) return true;
    if (!ShouldFallback(remote)) return false;

    auto fallback = impl_->EnsureFallback(error, cancel);
    return fallback && fallback->PageDescriptor(pageIndex, out, error, cancel, highPriority);
}

bool PdfDocumentSession::RenderPreview(
    std::uint32_t pageIndex, std::uint32_t maximumEdge,
    std::shared_ptr<DecodedImage>& out, std::wstring& error,
    const std::atomic<bool>* cancel, bool highPriority) {
    (void)highPriority;
    out.reset();
    error.clear();
    if (!impl_ || pageIndex >= impl_->pageCount) {
        error = L"PDF 页码无效";
        return false;
    }
    if (impl_->fallback) {
        return impl_->fallback->RenderPreview(
            pageIndex, maximumEdge, out, error, cancel, highPriority);
    }

    const CallStatus remote = PdfWorkerClient::Shared().RenderPreview(
        impl_->path, pageIndex, maximumEdge, out, error, cancel, 0u);
    if (remote == CallStatus::Success) return true;
    if (!ShouldFallback(remote)) return false;

    auto fallback = impl_->EnsureFallback(error, cancel);
    return fallback && fallback->RenderPreview(
        pageIndex, maximumEdge, out, error, cancel, highPriority);
}

bool PdfDocumentSession::RenderPreviewBatch(
    const std::vector<std::uint32_t>& pageIndices, std::uint32_t maximumEdge,
    std::vector<std::pair<std::uint32_t, std::shared_ptr<DecodedImage>>>& out,
    std::vector<std::pair<std::uint32_t, PdfPageDescriptor>>* descriptors,
    std::wstring& error, const std::atomic<bool>* cancel) {
    out.clear();
    if (descriptors) descriptors->clear();
    error.clear();
    if (!impl_) {
        error = L"PDF 文档会话不可用";
        return false;
    }
    if (impl_->fallback) {
        return impl_->fallback->RenderPreviewBatch(
            pageIndices, maximumEdge, out, descriptors, error, cancel);
    }

    out.reserve(pageIndices.size());
    if (descriptors) descriptors->reserve(pageIndices.size());
    for (const auto pageIndex : pageIndices) {
        if (cancel && cancel->load(std::memory_order_relaxed)) {
            error = L"已取消";
            return false;
        }
        if (pageIndex >= impl_->pageCount) continue;
        PdfPageDescriptor descriptor{};
        const CallStatus descStatus = PdfWorkerClient::Shared().PageDescriptor(
            impl_->path, pageIndex, descriptor, error, cancel, 0u);
        if (descStatus != CallStatus::Success) {
            if (ShouldFallback(descStatus)) {
                out.clear();
                if (descriptors) descriptors->clear();
                auto fallback = impl_->EnsureFallback(error, cancel);
                return fallback && fallback->RenderPreviewBatch(
                    pageIndices, maximumEdge, out, descriptors, error, cancel);
            }
            return false;
        }
        std::shared_ptr<DecodedImage> image;
        const CallStatus renderStatus = PdfWorkerClient::Shared().RenderPreview(
            impl_->path, pageIndex, maximumEdge, image, error, cancel, 0u);
        if (renderStatus != CallStatus::Success) {
            if (ShouldFallback(renderStatus)) {
                out.clear();
                if (descriptors) descriptors->clear();
                auto fallback = impl_->EnsureFallback(error, cancel);
                return fallback && fallback->RenderPreviewBatch(
                    pageIndices, maximumEdge, out, descriptors, error, cancel);
            }
            return false;
        }
        if (descriptors) descriptors->emplace_back(pageIndex, descriptor);
        out.emplace_back(pageIndex, std::move(image));
    }
    return true;
}

bool PdfDocumentSession::RenderPng(
    std::uint32_t pageIndex, const std::wstring& outputPath,
    std::uint32_t targetDpi, std::wstring& error, const std::atomic<bool>* cancel) {
    error.clear();
    if (!impl_ || pageIndex >= impl_->pageCount) {
        error = L"PDF 页码无效";
        return false;
    }
    if (impl_->fallback) {
        return impl_->fallback->RenderPng(pageIndex, outputPath, targetDpi, error, cancel);
    }
    const CallStatus remote = PdfWorkerClient::Shared().RenderPng(
        impl_->path, pageIndex, outputPath, targetDpi, error, cancel, 0u);
    if (remote == CallStatus::Success) return true;
    if (!ShouldFallback(remote)) return false;
    auto fallback = impl_->EnsureFallback(error, cancel);
    return fallback && fallback->RenderPng(pageIndex, outputPath, targetDpi, error, cancel);
}

bool PdfDocumentSession::RenderPagesPng(
    const std::vector<std::pair<std::uint32_t, std::wstring>>& pagesAndOutputs,
    std::uint32_t targetDpi, std::wstring& error,
    const std::atomic<bool>* cancel,
    const std::function<void(std::size_t, std::size_t)>& progress) {
    error.clear();
    if (!impl_) {
        error = L"PDF 文档会话不可用";
        return false;
    }
    if (impl_->fallback) {
        return impl_->fallback->RenderPagesPng(
            pagesAndOutputs, targetDpi, error, cancel, progress);
    }

    const std::size_t total = pagesAndOutputs.size();
    for (std::size_t i = 0; i < total; ++i) {
        if (cancel && cancel->load(std::memory_order_relaxed)) {
            error = L"已取消";
            return false;
        }
        const auto& item = pagesAndOutputs[i];
        const CallStatus remote = PdfWorkerClient::Shared().RenderPng(
            impl_->path, item.first, item.second, targetDpi, error, cancel, 0u);
        if (remote == CallStatus::Success) {
            if (progress) progress(i + 1u, total);
            continue;
        }
        if (!ShouldFallback(remote)) return false;

        auto fallback = impl_->EnsureFallback(error, cancel);
        if (!fallback) return false;
        std::vector<std::pair<std::uint32_t, std::wstring>> remaining(
            pagesAndOutputs.begin() + static_cast<std::ptrdiff_t>(i),
            pagesAndOutputs.end());
        const auto wrappedProgress = [progress, i, total](std::size_t done, std::size_t) {
            if (progress) progress(i + done, total);
        };
        return fallback->RenderPagesPng(
            remaining, targetDpi, error, cancel, wrappedProgress);
    }
    return true;
}

bool LoadPdfDocumentDescriptor(
    const std::wstring& path, PdfDocumentDescriptor& out,
    std::wstring& error, const std::atomic<bool>* cancel) {
    out = {};
    auto session = PdfDocumentSession::Open(path, error, cancel);
    if (!session) return false;
    out.path = path;
    out.pages.resize(session->PageCount());
    for (std::uint32_t i = 0u; i < session->PageCount(); ++i) {
        if (!session->PageDescriptor(i, out.pages[i], error, cancel, true)) {
            out = {};
            return false;
        }
    }
    return true;
}

bool RenderPdfPagePreview(
    const std::wstring& path, std::uint32_t pageIndex, std::uint32_t maximumEdge,
    std::shared_ptr<DecodedImage>& out, std::wstring& error,
    const std::atomic<bool>* cancel) {
    auto session = PdfDocumentSession::Open(path, error, cancel);
    return session && session->RenderPreview(
        pageIndex, maximumEdge, out, error, cancel, true);
}

bool RenderPdfPagePreviewBatch(
    const std::wstring& path, const std::vector<std::uint32_t>& pageIndices,
    std::uint32_t maximumEdge,
    std::vector<std::pair<std::uint32_t, std::shared_ptr<DecodedImage>>>& out,
    std::wstring& error, const std::atomic<bool>* cancel) {
    auto session = PdfDocumentSession::Open(path, error, cancel);
    return session && session->RenderPreviewBatch(
        pageIndices, maximumEdge, out, nullptr, error, cancel);
}

bool RenderPdfPagePng(
    const std::wstring& path, std::uint32_t pageIndex,
    const std::wstring& outputPath, std::uint32_t targetDpi,
    std::wstring& error, const std::atomic<bool>* cancel) {
    auto session = PdfDocumentSession::Open(path, error, cancel);
    return session && session->RenderPng(
        pageIndex, outputPath, targetDpi, error, cancel);
}

bool RenderPdfPagesPng(
    const std::wstring& path,
    const std::vector<std::pair<std::uint32_t, std::wstring>>& pagesAndOutputs,
    std::uint32_t targetDpi, std::wstring& error,
    const std::atomic<bool>* cancel,
    const std::function<void(std::size_t, std::size_t)>& progress) {
    auto session = PdfDocumentSession::Open(path, error, cancel);
    return session && session->RenderPagesPng(
        pagesAndOutputs, targetDpi, error, cancel, progress);
}

} // namespace fasticc
