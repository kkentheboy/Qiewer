#pragma once

#include "../pdf_document.h"
#include "../pdf_text_search.h"
#include "pdf_worker_protocol.h"
#include "shared_surface_win.h"

#ifdef _WIN32
#include <Windows.h>
#endif

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace fasticc::ipc::pdfworker {

enum class CallStatus : std::uint8_t {
    Success = 0,
    Disabled,
    WorkerUnavailable,
    OperationFailed,
    TransportFailed,
    Cancelled
};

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
    CallStatus RenderPreviewRegion(const std::wstring& path, std::uint32_t pageIndex,
        const PdfPageRegionSpec& region, std::shared_ptr<DecodedImage>& image, std::wstring& error,
        const PdfCancellationProbe& probe, std::uint64_t generation = 0u);
    CallStatus RenderPreviewRegion(const std::wstring& path, std::uint32_t pageIndex,
        const PdfPageRegionSpec& region, std::shared_ptr<DecodedImage>& image, std::wstring& error,
        const std::atomic<bool>* cancel = nullptr, std::uint64_t generation = 0u);
    CallStatus RenderPreviewBatch(const std::wstring& path,
        const std::vector<std::uint32_t>& pageIndices, std::uint32_t maximumEdge,
        std::vector<std::pair<std::uint32_t, std::shared_ptr<DecodedImage>>>& out,
        std::vector<std::pair<std::uint32_t, PdfPageDescriptor>>* descriptors,
        std::wstring& error, const PdfCancellationProbe& probe, std::uint64_t generation = 0u);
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
    std::uint32_t BackgroundWorkerProcessIdForTest() const noexcept;
    // Observation only: attempts to acquire a worker resource in this process.
    // Survives transport resets; never request, generation or lease authority.
    std::uint64_t ResourceTransferAttemptsForTest() const noexcept;
    void Shutdown() noexcept;

private:
    PdfWorkerClient() = default;
    ~PdfWorkerClient();
#ifdef _WIN32
    struct MappedRingSlot final {
        std::uint32_t generation = 0u;
        CpuSharedSurface surface{};
    };

    struct WorkerChannel final {
        const wchar_t* role = L"pdf";
        mutable std::mutex ioMutex_;
        UniqueWinHandle pipe_{};
        UniqueWinHandle process_{};
        UniqueWinHandle job_{};
        DWORD processId_ = 0u;
        std::uint64_t requestId_ = 0u;
        std::array<MappedRingSlot, kPdfRingSlotCount> ringSlots_{};
    };

    CallStatus OpenLocked(WorkerChannel&, const std::wstring&, std::uint32_t&, std::wstring&, const PdfCancellationProbe&, std::uint64_t);
    CallStatus PageDescriptorLocked(WorkerChannel&, const std::wstring&, std::uint32_t, PdfPageDescriptor&, std::wstring&, const PdfCancellationProbe&, std::uint64_t);
    CallStatus RenderPreviewLocked(WorkerChannel&, const std::wstring&, std::uint32_t, std::uint32_t, std::shared_ptr<DecodedImage>&, std::wstring&, const PdfCancellationProbe&, std::uint64_t);
    CallStatus RenderPreviewRegionLocked(WorkerChannel&, const std::wstring&, std::uint32_t, const PdfPageRegionSpec&, std::shared_ptr<DecodedImage>&, std::wstring&, const PdfCancellationProbe&, std::uint64_t);
    CallStatus RenderPreviewBatchChunkLocked(WorkerChannel&, const std::wstring&,
        const std::uint32_t* pageIndices, std::uint32_t pageCount, std::uint32_t maximumEdge,
        std::vector<std::pair<std::uint32_t, std::shared_ptr<DecodedImage>>>&,
        std::vector<std::pair<std::uint32_t, PdfPageDescriptor>>*,
        std::wstring&, const PdfCancellationProbe&, std::uint64_t);
    CallStatus RenderPngLocked(WorkerChannel&, const std::wstring&, std::uint32_t, const std::wstring&, std::uint32_t, std::wstring&, const PdfCancellationProbe&, std::uint64_t, FileIdentityRecord*);
    CallStatus ExtractTextPagesLocked(WorkerChannel&, const std::wstring&, std::vector<std::wstring>&, std::wstring&, const PdfCancellationProbe&, std::uint64_t);
    CallStatus SearchTextLocked(WorkerChannel&, const std::wstring&, const std::wstring&, PdfTextSearchReport&, std::wstring&, const PdfCancellationProbe&, std::uint64_t);
    CallStatus HasTextLocked(WorkerChannel&, const std::wstring&, bool&, std::wstring&, const PdfCancellationProbe&, std::uint64_t);
    bool DisabledByEnvironment() const noexcept;
    CallStatus EnsureWorkerLocked(WorkerChannel&, std::wstring&, const PdfCancellationProbe& probe = {});
    bool LaunchWorkerLocked(WorkerChannel&, std::wstring&, const PdfCancellationProbe& probe = {});
    bool WorkerAliveLocked(const WorkerChannel&) const noexcept;
    void ResetWorkerLocked(WorkerChannel&) noexcept;
    void ShutdownChannelLocked(WorkerChannel&) noexcept;
    void AppendWorkerExitDiagnosticLocked(const WorkerChannel&, std::wstring&) const;
    bool WriteExact(WorkerChannel&, const void*, DWORD, std::wstring&,
        const PdfCancellationProbe& probe = {});
    bool ReadExact(WorkerChannel&, void*, DWORD, const PdfCancellationProbe&, std::wstring&);
    bool ReadHeader(WorkerChannel&, fasticc::ipc::MessageHeader&, std::uint64_t, const PdfCancellationProbe&, std::wstring&);
    bool AdoptResourceLocked(WorkerChannel&, const fasticc::ipc::MessageHeader&, const ResourceLease&, CpuSharedSurface&, std::wstring&);
    bool ReadSurfacePixelsLocked(WorkerChannel&, const fasticc::ipc::MessageHeader&,
        const SurfaceReadyPayload&, std::uint32_t pageIndex, std::shared_ptr<DecodedImage>& out, std::wstring& error);
    bool ReleaseResourceLocked(WorkerChannel&, const ResourceLease&, std::wstring&);
    RequestId NextRequestIdLocked(WorkerChannel&) noexcept;
    bool SendHeaderLocked(WorkerChannel&, MessageType, std::uint64_t, std::uint32_t, RequestId,
        std::wstring&, const PdfCancellationProbe& probe = {});
    template <typename Payload>
    bool SendPathLocked(WorkerChannel&, MessageType, std::uint64_t, const Payload&, const std::wstring&, RequestId,
        std::wstring&, const PdfCancellationProbe& probe = {});
    CallStatus ReadResultLocked(WorkerChannel&, RequestId, std::uint64_t, const PdfCancellationProbe&, std::wstring&);
    CallStatus ReadExportResultLocked(WorkerChannel&, RequestId, std::uint64_t, const PdfCancellationProbe&, std::wstring&, FileIdentityRecord&);
    CallStatus ReadErrorLocked(WorkerChannel&, const fasticc::ipc::MessageHeader&, const PdfCancellationProbe&, std::wstring&);
    bool RetryableTransportFailureLocked(CallStatus, const std::wstring&) const noexcept;

    WorkerChannel foregroundChannel_{L"pdf_fg"};
    WorkerChannel backgroundChannel_{L"pdf_bg"};
    std::atomic<std::uint64_t> resourceTransferAttempts_{0u};
    std::atomic<std::uint64_t> desiredCacheQuota_{kDefaultRenderCacheQuota};
    // Transport lifetime only; never a Viewer/PDF generation authority.
    mutable std::mutex leaseMutex_;
    std::uint64_t sessionLeaseSerial_ = 0u;
    std::unordered_set<std::uint64_t> activeSessionLeases_;
#endif
};

} // namespace fasticc::ipc::pdfworker
