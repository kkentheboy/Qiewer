#include "test_hooks.h"
#include "pdf_document.h"

#include "file_identity.h"
#include "ipc/pdf_worker_client_win.h"
#include "pdf_inprocess_backend_abi.h"

#include <Windows.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cwchar>
#include <cwctype>
#include <iterator>
#include <mutex>
#include <thread>
#include <utility>

namespace fasticc {
namespace {

using fasticc::ipc::pdfworker::CallStatus;
using fasticc::ipc::pdfworker::PdfWorkerClient;

// Only fall back to the in-process backend when the worker is explicitly
// disabled or unavailable before launch. A TransportFailed result after launch
// (worker crash, timeout, broken pipe, or protocol corruption) fails closed so
// a malformed/poison PDF cannot crash the main Qiewer.exe process.
bool ShouldFallback(CallStatus status) noexcept {
    return status == CallStatus::Disabled || status == CallStatus::WorkerUnavailable;
}

// An export has an external side effect. Once its worker request has been
// admitted, TransportFailed means that publication may have happened without
// a response reaching the host. Re-running the same output through the
// in-process backend would create a second submission with no proof that the
// first one did not commit. Only a worker that was disabled or unavailable
// before admission is safe to route through the fallback backend.
bool ShouldFallbackExport(CallStatus status) noexcept {
    return status == CallStatus::Disabled || status == CallStatus::WorkerUnavailable;
}

// The fallback opener is deliberately kept behind the same opt-in controlled
// test switch as the rest of the facade tests.  It gives the registered
// facade test a deterministic window in which a second request can exercise
// cancellation while waiting for the first opener, without changing normal
// PDF load timing or introducing a production timeout policy.
bool ControlledPdfTestHooksEnabled() noexcept {
    wchar_t value[8]{};
    const DWORD length = ::qiewer::test_hooks::ReadEnvironmentVariable(
        L"QIEWER_CONTROLLED_GUI_TEST", value, static_cast<DWORD>(std::size(value)));
    return length == 1u && value[0] == L'1';
}

void DelayControlledFallbackOpenForTest() noexcept {
    if (!ControlledPdfTestHooksEnabled()) return;
    wchar_t configured[16]{};
    const DWORD length = ::qiewer::test_hooks::ReadEnvironmentVariable(
        L"QIEWER_PDF_TEST_FALLBACK_OPEN_DELAY_MS", configured,
        static_cast<DWORD>(std::size(configured)));
    if (length == 0u || length >= std::size(configured)) return;
    wchar_t* end = nullptr;
    const unsigned long parsed = std::wcstoul(configured, &end, 10);
    if (end == configured || *end != L'\0' || parsed == 0ul || parsed > 60000ul) return;
    auto remaining = std::chrono::milliseconds(static_cast<long long>(parsed));
    while (remaining.count() > 0) {
        const auto slice = std::min(remaining, std::chrono::milliseconds(10));
        std::this_thread::sleep_for(slice);
        remaining -= slice;
    }
}

void SignalControlledFallbackOpenStartedForTest() noexcept {
    if (!ControlledPdfTestHooksEnabled()) return;
    wchar_t eventName[512]{};
    const DWORD length = ::qiewer::test_hooks::ReadEnvironmentVariable(
        L"QIEWER_PDF_TEST_FALLBACK_OPEN_STARTED_EVENT", eventName,
        static_cast<DWORD>(std::size(eventName)));
    if (length == 0u || length >= std::size(eventName)) return;
    HANDLE signal = OpenEventW(EVENT_MODIFY_STATE, FALSE, eventName);
    if (!signal) signal = CreateEventW(nullptr, TRUE, FALSE, eventName);
    if (signal) {
        SetEvent(signal);
        CloseHandle(signal);
    }
}

} // namespace

struct PdfDocumentSession::Impl {
    std::wstring path;
    std::uint32_t pageCount = 0u;
    std::uint64_t sessionLease = 0u;
    std::shared_ptr<PdfDocumentSessionInProcess> fallback;
    mutable std::mutex fallbackMutex;
    std::condition_variable fallbackCv;
    bool fallbackOpening = false;
    std::thread::id fallbackOpeningThread{};

    // Probe-based primary: used internally.
    std::shared_ptr<PdfDocumentSessionInProcess> EnsureFallback(
        std::wstring& error, const PdfCancellationProbe& probe) {
        // Do not claim the shared opener for a request that is already stale.
        // The probe is caller-owned and may re-enter this session, so it must
        // remain outside fallbackMutex just like the expensive open below.
        if (probe && probe()) {
            error = L"已取消";
            return {};
        }
        std::unique_lock<std::mutex> lock(fallbackMutex);
        // Exactly one parser opens the fallback, but expensive work and
        // cancellation/progress callbacks never execute under this mutex.
        while (fallbackOpening) {
            if (fallbackOpeningThread == std::this_thread::get_id()) {
                error = L"PDF fallback 初始化期间发生重入";
                return {};
            }
            fallbackCv.wait_for(lock, std::chrono::milliseconds(10));

            // A waiter must be able to retire independently of the opener.
            // Release the gate before invoking an arbitrary/re-entrant probe,
            // then reacquire it before returning or retrying the state check.
            lock.unlock();
            const bool cancelled = probe && probe();
            lock.lock();
            if (cancelled) {
                error = L"已取消";
                return {};
            }
        }
        if (fallback) return fallback;
        fallbackOpening = true;
        fallbackOpeningThread = std::this_thread::get_id();
        lock.unlock();

        std::shared_ptr<PdfDocumentSessionInProcess> candidate;
        try {
            SignalControlledFallbackOpenStartedForTest();
            DelayControlledFallbackOpenForTest();
            candidate = PdfDocumentSessionInProcess::Open(path, error, probe);
        } catch (...) {
            lock.lock();
            fallbackOpening = false;
            fallbackOpeningThread = {};
            lock.unlock();
            fallbackCv.notify_all();
            throw;
        }

        // PageCount belongs to the local candidate, not the shared state
        // lock; backend callbacks must never execute while it is held.
        const std::uint32_t candidatePageCount = candidate ? candidate->PageCount() : 0u;
        lock.lock();
        if (candidate) {
            fallback = std::move(candidate);
            pageCount = candidatePageCount;
            error.clear();
        }
        fallbackOpening = false;
        fallbackOpeningThread = {};
        const auto selected = fallback;
        lock.unlock();
        fallbackCv.notify_all();
        return selected;
    }

    std::shared_ptr<PdfDocumentSessionInProcess> GetFallback() const {
        std::lock_guard<std::mutex> lock(fallbackMutex);
        return fallback;
    }

    std::uint32_t GetPageCount() const {
        std::lock_guard<std::mutex> lock(fallbackMutex);
        return pageCount;
    }

    // Atomic adapter.
    std::shared_ptr<PdfDocumentSessionInProcess> EnsureFallback(
        std::wstring& error, const std::atomic<bool>* cancel) {
        if (!cancel) return EnsureFallback(error, PdfCancellationProbe{});
        return EnsureFallback(error,
            PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }));
    }
};

PdfDocumentSession::PdfDocumentSession(std::shared_ptr<Impl> impl) : impl_(std::move(impl)) {}
PdfDocumentSession::~PdfDocumentSession() {
    if (impl_) PdfWorkerClient::Shared().ReleaseSession(impl_->sessionLease);
}

bool IsPdfDocumentPath(const std::wstring& path) noexcept {
    return IsPdfDocumentPathInProcess(path);
}

// ---------------------------------------------------------------------------
// PdfDocumentSession::Open — probe primary
// ---------------------------------------------------------------------------
std::shared_ptr<PdfDocumentSession> PdfDocumentSession::Open(
    const std::wstring& path, std::wstring& error,
    const PdfCancellationProbe& probe) {
    error.clear();
    if (!IsPdfDocumentPath(path)) {
        error = L"不是 PDF 文件";
        return {};
    }

    std::uint32_t pageCount = 0u;
    std::uint64_t sessionLease = 0u;
    const CallStatus remote =
        PdfWorkerClient::Shared().Open(path, pageCount, error, probe, 0u, &sessionLease);
    if (remote == CallStatus::Success) {
        auto impl = std::make_shared<Impl>();
        impl->path = path;
        impl->pageCount = pageCount;
        impl->sessionLease = sessionLease;
        return std::shared_ptr<PdfDocumentSession>(new PdfDocumentSession(std::move(impl)));
    }
    if (!ShouldFallback(remote)) return {};

    std::wstring fallbackError;
    auto fallback = PdfDocumentSessionInProcess::Open(path, fallbackError, probe);
    if (!fallback) {
        if (!fallbackError.empty()) error = std::move(fallbackError);
        return {};
    }
    auto impl = std::make_shared<Impl>();
    impl->path = path;
    impl->pageCount = fallback->PageCount();
    impl->fallback = std::move(fallback);
    error.clear();
    return std::shared_ptr<PdfDocumentSession>(new PdfDocumentSession(std::move(impl)));
}

// Atomic adapter
std::shared_ptr<PdfDocumentSession> PdfDocumentSession::Open(
    const std::wstring& path, std::wstring& error,
    const std::atomic<bool>* cancel) {
    if (!cancel) return Open(path, error, PdfCancellationProbe{});
    return Open(path, error,
        PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }));
}

std::uint32_t PdfDocumentSession::PageCount() const noexcept {
    return impl_ ? impl_->GetPageCount() : 0u;
}

const std::wstring& PdfDocumentSession::Path() const noexcept {
    static const std::wstring empty;
    return impl_ ? impl_->path : empty;
}

// ---------------------------------------------------------------------------
// PageDescriptor — probe primary
// ---------------------------------------------------------------------------
bool PdfDocumentSession::PageDescriptor(
    std::uint32_t pageIndex, PdfPageDescriptor& out, std::wstring& error,
    const PdfCancellationProbe& probe, bool highPriority) {
    (void)highPriority;
    out = {};
    error.clear();
    if (!impl_ || pageIndex >= impl_->GetPageCount()) {
        error = L"PDF 页码无效";
        return false;
    }
    if (auto fallback = impl_->GetFallback()) {
        return fallback->PageDescriptor(pageIndex, out, error, probe, highPriority);
    }

    const CallStatus remote = PdfWorkerClient::Shared().PageDescriptor(
        impl_->path, pageIndex, out, error, probe, 0u);
    if (remote == CallStatus::Success) return true;
    if (!ShouldFallback(remote)) return false;

    auto fallback = impl_->EnsureFallback(error, probe);
    return fallback && fallback->PageDescriptor(pageIndex, out, error, probe, highPriority);
}

// Atomic adapter
bool PdfDocumentSession::PageDescriptor(
    std::uint32_t pageIndex, PdfPageDescriptor& out, std::wstring& error,
    const std::atomic<bool>* cancel, bool highPriority) {
    if (!cancel) return PageDescriptor(pageIndex, out, error, PdfCancellationProbe{}, highPriority);
    return PageDescriptor(pageIndex, out, error,
        PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }),
        highPriority);
}

// ---------------------------------------------------------------------------
// RenderPreview — probe primary
// ---------------------------------------------------------------------------
bool PdfDocumentSession::RenderPreview(
    std::uint32_t pageIndex, std::uint32_t maximumEdge,
    std::shared_ptr<DecodedImage>& out, std::wstring& error,
    const PdfCancellationProbe& probe, bool highPriority) {
    (void)highPriority;
    out.reset();
    error.clear();
    if (!impl_ || pageIndex >= impl_->GetPageCount()) {
        error = L"PDF 页码无效";
        return false;
    }
    if (auto fallback = impl_->GetFallback()) {
        return fallback->RenderPreview(
            pageIndex, maximumEdge, out, error, probe, highPriority);
    }

    const CallStatus remote = PdfWorkerClient::Shared().RenderPreview(
        impl_->path, pageIndex, maximumEdge, out, error, probe, 0u);
    if (remote == CallStatus::Success) return true;
    if (!ShouldFallback(remote)) return false;

    auto fallback = impl_->EnsureFallback(error, probe);
    return fallback && fallback->RenderPreview(
        pageIndex, maximumEdge, out, error, probe, highPriority);
}

// Atomic adapter
bool PdfDocumentSession::RenderPreview(
    std::uint32_t pageIndex, std::uint32_t maximumEdge,
    std::shared_ptr<DecodedImage>& out, std::wstring& error,
    const std::atomic<bool>* cancel, bool highPriority) {
    if (!cancel) return RenderPreview(pageIndex, maximumEdge, out, error, PdfCancellationProbe{}, highPriority);
    return RenderPreview(pageIndex, maximumEdge, out, error,
        PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }),
        highPriority);
}

// ---------------------------------------------------------------------------
// RenderPreviewRegion — probe primary
// ---------------------------------------------------------------------------
bool PdfDocumentSession::RenderPreviewRegion(
    std::uint32_t pageIndex, const PdfPageRegionSpec& region,
    std::shared_ptr<DecodedImage>& out, std::wstring& error,
    const PdfCancellationProbe& probe, bool highPriority) {
    out.reset();
    error.clear();
    if (!impl_ || pageIndex >= impl_->GetPageCount()) {
        error = L"PDF 页码无效";
        return false;
    }
    if (!region.Valid()) {
        error = L"PDF 局部渲染区域无效";
        return false;
    }
    if (auto fallback = impl_->GetFallback()) {
        return fallback->RenderPreviewRegion(
            pageIndex, region, out, error, probe, highPriority);
    }

    const CallStatus remote = PdfWorkerClient::Shared().RenderPreviewRegion(
        impl_->path, pageIndex, region, out, error, probe, 0u);
    if (remote == CallStatus::Success) return true;
    if (!ShouldFallback(remote)) return false;

    auto fallback = impl_->EnsureFallback(error, probe);
    return fallback && fallback->RenderPreviewRegion(
        pageIndex, region, out, error, probe, highPriority);
}

bool PdfDocumentSession::RenderPreviewRegion(
    std::uint32_t pageIndex, const PdfPageRegionSpec& region,
    std::shared_ptr<DecodedImage>& out, std::wstring& error,
    const std::atomic<bool>* cancel, bool highPriority) {
    if (!cancel) return RenderPreviewRegion(pageIndex, region, out, error, PdfCancellationProbe{}, highPriority);
    return RenderPreviewRegion(pageIndex, region, out, error,
        PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }),
        highPriority);
}

// ---------------------------------------------------------------------------
// RenderPreviewBatch — probe primary
// ---------------------------------------------------------------------------
bool PdfDocumentSession::RenderPreviewBatch(
    const std::vector<std::uint32_t>& pageIndices, std::uint32_t maximumEdge,
    std::vector<std::pair<std::uint32_t, std::shared_ptr<DecodedImage>>>& out,
    std::vector<std::pair<std::uint32_t, PdfPageDescriptor>>* descriptors,
    std::wstring& error, const PdfCancellationProbe& probe) {
    out.clear();
    if (descriptors) descriptors->clear();
    error.clear();
    if (!impl_) {
        error = L"PDF 文档会话不可用";
        return false;
    }
    if (auto fallback = impl_->GetFallback()) {
        return fallback->RenderPreviewBatch(
            pageIndices, maximumEdge, out, descriptors, error, probe);
    }

    const std::uint32_t totalPages = impl_->GetPageCount();
    std::vector<std::uint32_t> validPages;
    validPages.reserve(pageIndices.size());
    for (const auto pageIndex : pageIndices) {
        if (pageIndex < totalPages) validPages.push_back(pageIndex);
    }
    if (validPages.empty()) return true;

    const CallStatus batchStatus = PdfWorkerClient::Shared().RenderPreviewBatch(
        impl_->path, validPages, maximumEdge, out, descriptors, error, probe, 0u);
    if (batchStatus == CallStatus::Success) return true;
    if (ShouldFallback(batchStatus)) {
        out.clear();
        if (descriptors) descriptors->clear();
        auto fallback = impl_->EnsureFallback(error, probe);
        return fallback && fallback->RenderPreviewBatch(
            pageIndices, maximumEdge, out, descriptors, error, probe);
    }
    return false;
}

// Atomic adapter
bool PdfDocumentSession::RenderPreviewBatch(
    const std::vector<std::uint32_t>& pageIndices, std::uint32_t maximumEdge,
    std::vector<std::pair<std::uint32_t, std::shared_ptr<DecodedImage>>>& out,
    std::vector<std::pair<std::uint32_t, PdfPageDescriptor>>* descriptors,
    std::wstring& error, const std::atomic<bool>* cancel) {
    if (!cancel) return RenderPreviewBatch(pageIndices, maximumEdge, out, descriptors, error, PdfCancellationProbe{});
    return RenderPreviewBatch(pageIndices, maximumEdge, out, descriptors, error,
        PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }));
}

// ---------------------------------------------------------------------------
// RenderPng — probe primary
// ---------------------------------------------------------------------------
bool PdfDocumentSession::RenderPng(
    std::uint32_t pageIndex, const std::wstring& outputPath,
    std::uint32_t targetDpi, std::wstring& error,
    const PdfCancellationProbe& probe, FileIdentityRecord* committedIdentity) {
    if (committedIdentity) *committedIdentity = {};
    error.clear();
    if (!impl_ || pageIndex >= impl_->GetPageCount()) {
        error = L"PDF 页码无效";
        return false;
    }
    if (auto fallback = impl_->GetFallback()) {
        return fallback->RenderPng(
            pageIndex, outputPath, targetDpi, error, probe, committedIdentity);
    }
    const CallStatus remote = PdfWorkerClient::Shared().RenderPng(
        impl_->path, pageIndex, outputPath, targetDpi, error, probe, 0u, committedIdentity);
    if (remote == CallStatus::Success) {
        return true;
    }
    if (!ShouldFallbackExport(remote)) return false;
    auto fallback = impl_->EnsureFallback(error, probe);
    return fallback && fallback->RenderPng(
        pageIndex, outputPath, targetDpi, error, probe, committedIdentity);
}

// Atomic adapter
bool PdfDocumentSession::RenderPng(
    std::uint32_t pageIndex, const std::wstring& outputPath,
    std::uint32_t targetDpi, std::wstring& error,
    const std::atomic<bool>* cancel) {
    if (!cancel) return RenderPng(pageIndex, outputPath, targetDpi, error, PdfCancellationProbe{});
    return RenderPng(pageIndex, outputPath, targetDpi, error,
        PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }));
}

// ---------------------------------------------------------------------------
// RenderPagesPng — probe primary
// ---------------------------------------------------------------------------
bool PdfDocumentSession::RenderPagesPng(
    const std::vector<std::pair<std::uint32_t, std::wstring>>& pagesAndOutputs,
    std::uint32_t targetDpi, std::wstring& error,
    const PdfCancellationProbe& probe,
    const std::function<void(std::size_t, std::size_t)>& progress) {
    error.clear();
    if (!impl_) {
        error = L"PDF 文档会话不可用";
        return false;
    }
    if (auto fallback = impl_->GetFallback()) {
        return fallback->RenderPagesPng(
            pagesAndOutputs, targetDpi, error, probe, progress);
    }

    const std::size_t total = pagesAndOutputs.size();
    for (std::size_t i = 0; i < total; ++i) {
        if (probe()) {
            error = L"已取消";
            return false;
        }
        const auto& item = pagesAndOutputs[i];
        const CallStatus remote = PdfWorkerClient::Shared().RenderPng(
            impl_->path, item.first, item.second, targetDpi, error, probe, 0u);
        if (remote == CallStatus::Success) {
            if (progress) progress(i + 1u, total);
            continue;
        }
        if (!ShouldFallbackExport(remote)) return false;

        auto fallback = impl_->EnsureFallback(error, probe);
        if (!fallback) return false;
        std::vector<std::pair<std::uint32_t, std::wstring>> remaining(
            pagesAndOutputs.begin() + static_cast<std::ptrdiff_t>(i),
            pagesAndOutputs.end());
        const auto wrappedProgress = [progress, i, total](std::size_t done, std::size_t) {
            if (progress) progress(i + done, total);
        };
        return fallback->RenderPagesPng(
            remaining, targetDpi, error, probe, wrappedProgress);
    }
    return true;
}

// Atomic adapter
bool PdfDocumentSession::RenderPagesPng(
    const std::vector<std::pair<std::uint32_t, std::wstring>>& pagesAndOutputs,
    std::uint32_t targetDpi, std::wstring& error,
    const std::atomic<bool>* cancel,
    const std::function<void(std::size_t, std::size_t)>& progress) {
    if (!cancel) return RenderPagesPng(pagesAndOutputs, targetDpi, error, PdfCancellationProbe{}, progress);
    return RenderPagesPng(pagesAndOutputs, targetDpi, error,
        PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }),
        progress);
}

// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// Free functions — probe primary + atomic adapter overloads
// ---------------------------------------------------------------------------

bool LoadPdfDocumentDescriptor(
    const std::wstring& path, PdfDocumentDescriptor& out,
    std::wstring& error, const PdfCancellationProbe& probe) {
    out = {};
    auto session = PdfDocumentSession::Open(path, error, probe);
    if (!session) return false;
    out.path = path;
    out.pages.resize(session->PageCount());
    for (std::uint32_t i = 0u; i < session->PageCount(); ++i) {
        if (!session->PageDescriptor(i, out.pages[i], error, probe, true)) {
            out = {};
            return false;
        }
    }
    return true;
}

bool LoadPdfDocumentDescriptor(
    const std::wstring& path, PdfDocumentDescriptor& out,
    std::wstring& error, const std::atomic<bool>* cancel) {
    if (!cancel) return LoadPdfDocumentDescriptor(path, out, error, PdfCancellationProbe{});
    return LoadPdfDocumentDescriptor(path, out, error,
        PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }));
}

bool RenderPdfPagePreview(
    const std::wstring& path, std::uint32_t pageIndex, std::uint32_t maximumEdge,
    std::shared_ptr<DecodedImage>& out, std::wstring& error,
    const PdfCancellationProbe& probe) {
    auto session = PdfDocumentSession::Open(path, error, probe);
    return session && session->RenderPreview(
        pageIndex, maximumEdge, out, error, probe, true);
}

bool RenderPdfPagePreview(
    const std::wstring& path, std::uint32_t pageIndex, std::uint32_t maximumEdge,
    std::shared_ptr<DecodedImage>& out, std::wstring& error,
    const std::atomic<bool>* cancel) {
    if (!cancel) return RenderPdfPagePreview(path, pageIndex, maximumEdge, out, error, PdfCancellationProbe{});
    return RenderPdfPagePreview(path, pageIndex, maximumEdge, out, error,
        PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }));
}

bool RenderPdfPagePreviewBatch(
    const std::wstring& path, const std::vector<std::uint32_t>& pageIndices,
    std::uint32_t maximumEdge,
    std::vector<std::pair<std::uint32_t, std::shared_ptr<DecodedImage>>>& out,
    std::wstring& error, const PdfCancellationProbe& probe) {
    auto session = PdfDocumentSession::Open(path, error, probe);
    return session && session->RenderPreviewBatch(
        pageIndices, maximumEdge, out, nullptr, error, probe);
}

bool RenderPdfPagePreviewBatch(
    const std::wstring& path, const std::vector<std::uint32_t>& pageIndices,
    std::uint32_t maximumEdge,
    std::vector<std::pair<std::uint32_t, std::shared_ptr<DecodedImage>>>& out,
    std::wstring& error, const std::atomic<bool>* cancel) {
    if (!cancel) return RenderPdfPagePreviewBatch(path, pageIndices, maximumEdge, out, error, PdfCancellationProbe{});
    return RenderPdfPagePreviewBatch(path, pageIndices, maximumEdge, out, error,
        PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }));
}

bool RenderPdfPagePng(
    const std::wstring& path, std::uint32_t pageIndex,
    const std::wstring& outputPath, std::uint32_t targetDpi,
    std::wstring& error, const PdfCancellationProbe& probe) {
    auto session = PdfDocumentSession::Open(path, error, probe);
    return session && session->RenderPng(
        pageIndex, outputPath, targetDpi, error, probe);
}

bool RenderPdfPagePng(
    const std::wstring& path, std::uint32_t pageIndex,
    const std::wstring& outputPath, std::uint32_t targetDpi,
    std::wstring& error, const std::atomic<bool>* cancel) {
    if (!cancel) return RenderPdfPagePng(path, pageIndex, outputPath, targetDpi, error, PdfCancellationProbe{});
    return RenderPdfPagePng(path, pageIndex, outputPath, targetDpi, error,
        PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }));
}

bool RenderPdfPagesPng(
    const std::wstring& path,
    const std::vector<std::pair<std::uint32_t, std::wstring>>& pagesAndOutputs,
    std::uint32_t targetDpi, std::wstring& error,
    const PdfCancellationProbe& probe,
    const std::function<void(std::size_t, std::size_t)>& progress) {
    auto session = PdfDocumentSession::Open(path, error, probe);
    return session && session->RenderPagesPng(
        pagesAndOutputs, targetDpi, error, probe, progress);
}

bool RenderPdfPagesPng(
    const std::wstring& path,
    const std::vector<std::pair<std::uint32_t, std::wstring>>& pagesAndOutputs,
    std::uint32_t targetDpi, std::wstring& error,
    const std::atomic<bool>* cancel,
    const std::function<void(std::size_t, std::size_t)>& progress) {
    if (!cancel) return RenderPdfPagesPng(path, pagesAndOutputs, targetDpi, error, PdfCancellationProbe{}, progress);
    return RenderPdfPagesPng(path, pagesAndOutputs, targetDpi, error,
        PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }),
        progress);
}

} // namespace fasticc
