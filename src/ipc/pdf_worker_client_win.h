#pragma once

#include "../pdf_document.h"
#include "../pdf_text_search.h"
#include "pdf_worker_protocol.h"
#include "shared_surface_win.h"

#ifdef _WIN32
#include <Windows.h>
#endif

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

namespace fasticc::ipc::pdfworker {

enum class CallStatus : std::uint8_t { Success = 0, Disabled, OperationFailed, TransportFailed, Cancelled };

class PdfWorkerClient final {
public:
    static PdfWorkerClient& Shared() noexcept;
    PdfWorkerClient(const PdfWorkerClient&) = delete;
    PdfWorkerClient& operator=(const PdfWorkerClient&) = delete;

    CallStatus Open(const std::wstring& path, std::uint32_t& pageCount, std::wstring& error,
        const PdfCancellationProbe& probe, std::uint64_t generation = 0u);
    CallStatus Open(const std::wstring& path, std::uint32_t& pageCount, std::wstring& error,
        const std::atomic<bool>* cancel = nullptr, std::uint64_t generation = 0u);
    CallStatus Open(const std::wstring& path, std::uint32_t& pageCount, std::wstring& error,
        const PdfCancellationProbe& probe, std::uint64_t generation, std::uint64_t* sessionLease);
    CallStatus Open(const std::wstring& path, std::uint32_t& pageCount, std::wstring& error,
        const std::atomic<bool>* cancel, std::uint64_t generation, std::uint64_t* sessionLease);
    void ReleaseSession(std::uint64_t sessionLease) noexcept;
    CallStatus PageDescriptor(const std::wstring& path, std::uint32_t pageIndex,
        PdfPageDescriptor& descriptor, std::wstring& error,
        const PdfCancellationProbe& probe, std::uint64_t generation = 0u);
    CallStatus PageDescriptor(const std::wstring& path, std::uint32_t pageIndex,
        PdfPageDescriptor& descriptor, std::wstring& error,
        const std::atomic<bool>* cancel = nullptr, std::uint64_t generation = 0u);
    CallStatus RenderPreview(const std::wstring& path, std::uint32_t pageIndex,
        std::uint32_t maximumEdge, std::shared_ptr<DecodedImage>& image, std::wstring& error,
        const PdfCancellationProbe& probe, std::uint64_t generation = 0u);
    CallStatus RenderPreview(const std::wstring& path, std::uint32_t pageIndex,
        std::uint32_t maximumEdge, std::shared_ptr<DecodedImage>& image, std::wstring& error,
        const std::atomic<bool>* cancel = nullptr, std::uint64_t generation = 0u);
    CallStatus RenderPng(const std::wstring& path, std::uint32_t pageIndex,
        const std::wstring& outputPath, std::uint32_t targetDpi, std::wstring& error,
        const PdfCancellationProbe& probe, std::uint64_t generation = 0u,
        FileIdentityRecord* committedIdentity = nullptr);
    CallStatus RenderPng(const std::wstring& path, std::uint32_t pageIndex,
        const std::wstring& outputPath, std::uint32_t targetDpi, std::wstring& error,
        const std::atomic<bool>* cancel = nullptr, std::uint64_t generation = 0u,
        FileIdentityRecord* committedIdentity = nullptr);
    CallStatus ExtractTextPages(const std::wstring& path, std::vector<std::wstring>& pages,
        std::wstring& error, const PdfCancellationProbe& probe, std::uint64_t generation = 0u);
    CallStatus ExtractTextPages(const std::wstring& path, std::vector<std::wstring>& pages,
        std::wstring& error, const std::atomic<bool>* cancel = nullptr, std::uint64_t generation = 0u);
    CallStatus SearchText(const std::wstring& path, const std::wstring& query,
        PdfTextSearchReport& report, std::wstring& error,
        const PdfCancellationProbe& probe, std::uint64_t generation = 0u);
    CallStatus SearchText(const std::wstring& path, const std::wstring& query,
        PdfTextSearchReport& report, std::wstring& error,
        const std::atomic<bool>* cancel = nullptr, std::uint64_t generation = 0u);
    CallStatus HasText(const std::wstring& path, bool& hasText, std::wstring& error,
        const PdfCancellationProbe& probe, std::uint64_t generation = 0u);
    CallStatus HasText(const std::wstring& path, bool& hasText, std::wstring& error,
        const std::atomic<bool>* cancel = nullptr, std::uint64_t generation = 0u);
    bool SetCacheQuota(std::uint64_t bytes, std::wstring& error);
    bool CrashProbeForTest(std::wstring& error);
    std::uint32_t WorkerProcessIdForTest() const noexcept;
    // Observation only: attempts to acquire a worker resource in this process.
    // Survives transport resets; never request, generation or lease authority.
    std::uint64_t ResourceTransferAttemptsForTest() const noexcept;
    void Shutdown() noexcept;

private:
    PdfWorkerClient() = default;
    ~PdfWorkerClient();
#ifdef _WIN32
    CallStatus OpenLocked(const std::wstring&, std::uint32_t&, std::wstring&, const PdfCancellationProbe&, std::uint64_t);
    CallStatus PageDescriptorLocked(const std::wstring&, std::uint32_t, PdfPageDescriptor&, std::wstring&, const PdfCancellationProbe&, std::uint64_t);
    CallStatus RenderPreviewLocked(const std::wstring&, std::uint32_t, std::uint32_t, std::shared_ptr<DecodedImage>&, std::wstring&, const PdfCancellationProbe&, std::uint64_t);
    CallStatus RenderPngLocked(const std::wstring&, std::uint32_t, const std::wstring&, std::uint32_t, std::wstring&, const PdfCancellationProbe&, std::uint64_t, FileIdentityRecord*);
    CallStatus ExtractTextPagesLocked(const std::wstring&, std::vector<std::wstring>&, std::wstring&, const PdfCancellationProbe&, std::uint64_t);
    CallStatus SearchTextLocked(const std::wstring&, const std::wstring&, PdfTextSearchReport&, std::wstring&, const PdfCancellationProbe&, std::uint64_t);
    CallStatus HasTextLocked(const std::wstring&, bool&, std::wstring&, const PdfCancellationProbe&, std::uint64_t);
    bool DisabledByEnvironment() const noexcept;
    bool EnsureWorkerLocked(std::wstring&, const PdfCancellationProbe& probe = {});
    bool LaunchWorkerLocked(std::wstring&);
    bool WorkerAliveLocked() const noexcept;
    void ResetWorkerLocked() noexcept;
    void AppendWorkerExitDiagnosticLocked(std::wstring&) const;
    bool WriteExact(HANDLE, const void*, DWORD, std::wstring&,
        const PdfCancellationProbe& probe = {}) const;
    bool ReadExact(HANDLE, void*, DWORD, const PdfCancellationProbe&, std::wstring&);
    bool ReadHeader(HANDLE, fasticc::ipc::MessageHeader&, std::uint64_t, const PdfCancellationProbe&, std::wstring&);
    bool AdoptResourceLocked(const fasticc::ipc::MessageHeader&, const ResourceLease&, CpuSharedSurface&, std::wstring&);
    bool ReleaseResourceLocked(const ResourceLease&, std::wstring&);
    RequestId NextRequestIdLocked() noexcept;
    bool SendHeaderLocked(MessageType, std::uint64_t, std::uint32_t, RequestId,
        std::wstring&, const PdfCancellationProbe& probe = {});
    template <typename Payload>
    bool SendPathLocked(MessageType, std::uint64_t, const Payload&, const std::wstring&, RequestId,
        std::wstring&, const PdfCancellationProbe& probe = {});
    CallStatus ReadResultLocked(RequestId, std::uint64_t, const PdfCancellationProbe&, std::wstring&);
    CallStatus ReadExportResultLocked(RequestId, std::uint64_t, const PdfCancellationProbe&, std::wstring&, FileIdentityRecord&);
    CallStatus ReadErrorLocked(const fasticc::ipc::MessageHeader&, const PdfCancellationProbe&, std::wstring&);
    bool RetryableTransportFailureLocked(CallStatus, const std::wstring&) const noexcept;
    mutable std::mutex ioMutex_;
    UniqueWinHandle commandWrite_{};
    UniqueWinHandle responseRead_{};
    UniqueWinHandle process_{};
    UniqueWinHandle job_{};
    DWORD processId_ = 0u;
    std::uint64_t requestId_ = 0u;
    std::atomic<std::uint64_t> resourceTransferAttempts_{0u};
    // Transport lifetime only; never a Viewer/PDF generation authority.
    std::uint64_t sessionLeaseSerial_ = 0u;
    std::unordered_set<std::uint64_t> activeSessionLeases_;
    std::uint64_t desiredCacheQuota_ = kDefaultRenderCacheQuota;
#endif
};

} // namespace fasticc::ipc::pdfworker
