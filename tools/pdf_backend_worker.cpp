#include "../src/test_hooks.h"
#include "pdf_document.h"
#include "pdf_text_search.h"
#include "file_commit_transaction.h"
#include "file_identity.h"
#include "diagnostics.h"
#include "path_utils.h"
#include "ipc/overlapped_pipe_win.h"
#include "ipc/pdf_worker_protocol.h"
#include "ipc/shared_surface_win.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <limits>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

using namespace fasticc;
using namespace fasticc::ipc;
using namespace fasticc::ipc::pdfworker;
using MessageType = fasticc::ipc::pdfworker::MessageType;

constexpr DWORD kPdfWorkerIdleTimeoutMs = 30000u;
constexpr DWORD kPdfWorkerIoTimeoutMs = 30000u;
constexpr std::size_t kMaxOpenDocsLru = 4u;

bool ControlledPdfTestHooksEnabled() noexcept {
    wchar_t value[8]{};
    const DWORD length = ::qiewer::test_hooks::ReadEnvironmentVariable(
        L"QIEWER_CONTROLLED_GUI_TEST", value, static_cast<DWORD>(std::size(value)));
    return length == 1u && value[0] == L'1';
}

std::int64_t PdfWorkerPhaseQueryPerformanceTicks() noexcept {
    LARGE_INTEGER value{};
    return QueryPerformanceCounter(&value) ? value.QuadPart : 0;
}

double PdfWorkerPhaseMilliseconds(std::int64_t started, std::int64_t finished) noexcept {
    if (started == 0 || finished == 0 || finished < started) return 0.0;
    static const double frequency = []() noexcept {
        LARGE_INTEGER value{};
        return QueryPerformanceFrequency(&value) && value.QuadPart > 0
            ? static_cast<double>(value.QuadPart) : 1.0;
    }();
    return static_cast<double>(finished - started) * 1000.0 / frequency;
}

void SignalTestResourceOwned() noexcept {
#if defined(QIEWER_PDF_WORKER_TEST_HOOKS)
    if (!ControlledPdfTestHooksEnabled()) return;
    wchar_t name[256]{};
    const DWORD length = ::qiewer::test_hooks::ReadEnvironmentVariable(
        L"QIEWER_PDF_TEST_RESOURCE_OWNED_EVENT", name, static_cast<DWORD>(std::size(name)));
    if (length == 0u || length >= std::size(name)) return;
    UniqueWinHandle event(OpenEventW(EVENT_MODIFY_STATE, FALSE, name));
    if (event) SetEvent(event.Get());
#endif
}

DWORD TestRenderDelayMilliseconds() noexcept {
#if defined(QIEWER_PDF_WORKER_TEST_HOOKS)
    if (!ControlledPdfTestHooksEnabled()) return 0u;
    wchar_t value[16]{};
    const DWORD length = ::qiewer::test_hooks::ReadEnvironmentVariable(
        L"QIEWER_PDF_TEST_RENDER_DELAY_MS", value, static_cast<DWORD>(std::size(value)));
    if (length == 0u || length >= std::size(value)) return 0u;
    wchar_t* end = nullptr;
    const unsigned long parsed = std::wcstoul(value, &end, 10);
    if (end == value || *end != L'\0' || parsed > 60000u) return 0u;
    return static_cast<DWORD>(parsed);
#else
    return 0u;
#endif
}

ExportIdentityPayload EncodeExportIdentity(const FileIdentityRecord& identity) noexcept {
    ExportIdentityPayload wire{};
    if (!identity.valid || !identity.hasStableFileId || identity.fileIndex == 0u) return wire;
    wire.fileSize = identity.fileSize;
    wire.fileIndex = identity.fileIndex;
    wire.changeTime = identity.changeTime;
    wire.volumeSerialNumber = identity.volumeSerialNumber;
    wire.lastWriteLow = identity.lastWrite.dwLowDateTime;
    wire.lastWriteHigh = identity.lastWrite.dwHighDateTime;
    wire.flags = kExportIdentityValid | kExportIdentityStableFileId;
    if (identity.hasChangeTime) wire.flags |= kExportIdentityHasChangeTime;
    return wire;
}

DWORD TestPublishHoldMilliseconds() noexcept {
#if defined(QIEWER_PDF_WORKER_TEST_HOOKS)
    if (!ControlledPdfTestHooksEnabled()) return 0u;
    wchar_t value[16]{};
    const DWORD length = ::qiewer::test_hooks::ReadEnvironmentVariable(
        L"QIEWER_PDF_TEST_PUBLISH_HOLD_MS", value, static_cast<DWORD>(std::size(value)));
    if (length == 0u || length >= std::size(value)) return 0u;
    wchar_t* end = nullptr;
    const unsigned long parsed = std::wcstoul(value, &end, 10);
    if (end == value || *end != L'\0' || parsed > 60000u) return 0u;
    return static_cast<DWORD>(parsed);
#else
    return 0u;
#endif
}

void MaybeCrashForControlledTest(MessageType type) noexcept {
#if defined(QIEWER_PDF_WORKER_TEST_HOOKS)
    if (!ControlledPdfTestHooksEnabled()) return;
    wchar_t value[32]{};
    const DWORD length = ::qiewer::test_hooks::ReadEnvironmentVariable(
        L"QIEWER_PDF_TEST_CRASH_ON_MESSAGE", value, static_cast<DWORD>(std::size(value)));
    if (length == 0u || length >= std::size(value)) return;
    const std::wstring mode(value, length);
    const bool hit =
        (mode == L"open" && type == MessageType::Open) ||
        (mode == L"render" &&
            (type == MessageType::RenderPreview ||
             type == MessageType::RenderPreviewRegion ||
             type == MessageType::RenderPreviewBatch)) ||
        (mode == L"render_region" && type == MessageType::RenderPreviewRegion) ||
        (mode == L"descriptor" && type == MessageType::PageDescriptor) ||
        (mode == L"text" &&
            (type == MessageType::ExtractTextPages ||
             type == MessageType::SearchText ||
             type == MessageType::HasText));
    if (hit) {
        TerminateProcess(GetCurrentProcess(), 0xE1C4u);
    }
#else
    (void)type;
#endif
}

std::wstring RenderPngTemporaryPath(const std::wstring& output, RequestId requestId) {
    return output + L".qiewer-pdf-worker-tmp-" +
        std::to_wstring(GetCurrentProcessId()) + L"-" +
        std::to_wstring(requestId);
}

bool ReadExact(HANDLE pipe, void* data, DWORD bytes, DWORD timeoutMs = kPdfWorkerIoTimeoutMs) {
    return fasticc::ipc::pipe::ReadExactOverlapped(pipe, data, bytes, timeoutMs) ==
        fasticc::ipc::pipe::IoStatus::Ok;
}

bool WriteExact(HANDLE pipe, const void* data, DWORD bytes, DWORD timeoutMs = kPdfWorkerIoTimeoutMs) {
    return fasticc::ipc::pipe::WriteExactOverlapped(pipe, data, bytes, timeoutMs) ==
        fasticc::ipc::pipe::IoStatus::Ok;
}

std::vector<std::byte> SerializeStrings(const std::vector<std::wstring>& strings) {
    std::uint64_t total = 0u;
    for (const auto& text : strings) {
        total += sizeof(std::uint32_t) +
            static_cast<std::uint64_t>(text.size()) * sizeof(wchar_t);
    }
    if (total == 0u || total > static_cast<std::uint64_t>(SIZE_MAX)) return {};
    std::vector<std::byte> bytes(static_cast<std::size_t>(total));
    std::byte* cursor = bytes.data();
    for (const auto& text : strings) {
        const std::uint32_t chars = static_cast<std::uint32_t>(
            std::min<std::size_t>(text.size(), std::numeric_limits<std::uint32_t>::max()));
        std::memcpy(cursor, &chars, sizeof(chars));
        cursor += sizeof(chars);
        const std::size_t count = static_cast<std::size_t>(chars) * sizeof(wchar_t);
        if (count != 0u) {
            std::memcpy(cursor, text.data(), count);
            cursor += count;
        }
    }
    return bytes;
}

std::uint64_t RoundUpRingCapacity(std::uint64_t requiredBytes) noexcept {
    constexpr std::uint64_t kGranularity = 65536ull;
    if (requiredBytes <= kGranularity) return kGranularity;
    const std::uint64_t rounded = ((requiredBytes + kGranularity - 1ull) / kGranularity) * kGranularity;
    return rounded;
}

LogicalPathKey WorkerPathKey(const std::wstring& path) {
    const std::wstring full = FullPath(path);
    const std::wstring& input = full.empty() ? path : full;
    LogicalPathKey key = MakeLogicalPathKey(input, L"", PathCasePolicy::Unknown);
    if (key.empty()) {
        key = LogicalPathKey::PresentationToken(input);
    }
    return key;
}

class PdfWorkerServer final {
public:
    explicit PdfWorkerServer(UniqueWinHandle pipe)
        : pipe_(std::move(pipe)) {}

    int Run() {
        for (;;) {
            MessageHeader header{};
            if (!ReadExact(pipe_.Get(), &header, sizeof(header), kPdfWorkerIdleTimeoutMs)) return 0;
            if (fasticc::ipc::pdfworker::ValidateHeader(header) != ErrorCode::None) return 21;

            MaybeCrashForControlledTest(PdfType(header));
            switch (PdfType(header)) {
            case MessageType::Open:
                if (!HandleOpen(header)) return 22;
                break;
            case MessageType::PageDescriptor:
                if (!HandlePageDescriptor(header)) return 23;
                break;
            case MessageType::RenderPreview:
                if (!HandleRenderPreview(header)) return 24;
                break;
            case MessageType::RenderPreviewRegion:
                if (!HandleRenderPreviewRegion(header)) return 35;
                break;
            case MessageType::RenderPreviewBatch:
                if (!HandleRenderPreviewBatch(header)) return 34;
                break;
            case MessageType::RenderPng:
                if (!HandleRenderPng(header)) return 25;
                break;
            case MessageType::ExtractTextPages:
                if (!HandleExtractText(header)) return 26;
                break;
            case MessageType::SearchText:
                if (!HandleSearchText(header)) return 27;
                break;
            case MessageType::HasText:
                if (!HandleHasText(header)) return 28;
                break;
            case MessageType::SetCacheQuota:
                if (!HandleSetQuota(header)) return 29;
                break;
            case MessageType::ReleaseResource:
                if (!HandleReleaseResource(header)) return 30;
                break;
            case MessageType::Shutdown:
                if (header.payloadSize != 0u || !SendResult(header)) return 31;
                return 0;
            case MessageType::CrashProbe:
                TerminateProcess(GetCurrentProcess(), 0xE1C3u);
                return 32;
            default:
                if (!Discard(header.payloadSize)) return 33;
                if (!SendError(header, Status::InvalidMessage, L"PDF worker: unsupported request.")) return 33;
                break;
            }
        }
    }

private:
    struct OpenDocEntry final {
        LogicalPathKey pathKey;
        std::wstring path;
        FileIdentityRecord identity{};
        std::shared_ptr<PdfDocumentSession> session;
    };

    struct CachedRender final {
        LogicalPathKey pathKey;
        std::uint32_t pageIndex = 0u;
        std::uint32_t maximumEdge = 0u;
        std::shared_ptr<DecodedImage> image;
        std::uint64_t bytes = 0u;
    };

    struct RingSlot final {
        std::uint32_t generation = 0u;
        ResourceId resourceId = 0u;
        LeaseId leaseId = 0u;
        CpuSharedSurface surface{};
    };

    struct ExportedResource final {
        LeaseId leaseId = 0u;
        CpuSharedSurface surface{};

        ExportedResource(LeaseId lease, CpuSharedSurface&& value) noexcept
            : leaseId(lease), surface(std::move(value)) {}
        ExportedResource(const ExportedResource&) = delete;
        ExportedResource& operator=(const ExportedResource&) = delete;
        ExportedResource(ExportedResource&&) noexcept = default;
        ExportedResource& operator=(ExportedResource&&) noexcept = default;
    };

    bool Discard(std::uint32_t bytes) {
        std::array<std::byte, 4096> scratch{};
        std::uint32_t remaining = bytes;
        while (remaining != 0u) {
            const DWORD chunk = std::min<DWORD>(remaining, static_cast<DWORD>(scratch.size()));
            if (!ReadExact(pipe_.Get(), scratch.data(), chunk)) return false;
            remaining -= chunk;
        }
        return true;
    }

    bool ReadString(std::uint32_t chars, std::uint32_t maxChars, std::wstring& value) {
        if (chars == 0u || chars > maxChars) return false;
        const std::uint64_t bytes64 = static_cast<std::uint64_t>(chars) * sizeof(wchar_t);
        if (bytes64 > std::numeric_limits<DWORD>::max()) return false;
        value.assign(chars, L'\0');
        return ReadExact(pipe_.Get(), value.data(), static_cast<DWORD>(bytes64));
    }

    void EraseRenderCacheForKey(const LogicalPathKey& key) {
        for (auto it = renderCache_.begin(); it != renderCache_.end();) {
            if (it->pathKey == key) {
                renderCacheBytes_ -= it->bytes;
                it = renderCache_.erase(it);
            } else {
                ++it;
            }
        }
    }

    std::shared_ptr<PdfDocumentSession> GetSession(
        const std::wstring& path, bool validateIdentity, std::wstring& error) {
        const LogicalPathKey key = WorkerPathKey(path);
        FileIdentityRecord currentIdentity{};
        if (validateIdentity) {
            currentIdentity = QueryFileIdentity(path, false);
        }
        for (auto it = openDocs_.begin(); it != openDocs_.end(); ++it) {
            if (it->pathKey == key) {
                if (!validateIdentity ||
                    (currentIdentity.valid && it->identity.valid &&
                     SameFileIdentity(it->identity, currentIdentity))) {
                    auto entry = std::move(*it);
                    openDocs_.erase(it);
                    openDocs_.push_front(std::move(entry));
                    return openDocs_.front().session;
                }
                // File changed on disk: evict stale document and its cached renders.
                openDocs_.erase(it);
                EraseRenderCacheForKey(key);
                break;
            }
        }
        if (!currentIdentity.valid) {
            currentIdentity = QueryFileIdentity(path, false);
        }
        auto opened = PdfDocumentSession::Open(path, error, nullptr);
        if (!opened) return {};
        while (openDocs_.size() >= kMaxOpenDocsLru) {
            const LogicalPathKey evictedKey = openDocs_.back().pathKey;
            openDocs_.pop_back();
            EraseRenderCacheForKey(evictedKey);
        }
        openDocs_.push_front(OpenDocEntry{key, path, currentIdentity, opened});
        return opened;
    }

    std::shared_ptr<DecodedImage> FindCachedRender(
        const LogicalPathKey& key, std::uint32_t pageIndex, std::uint32_t maximumEdge) {
        for (auto it = renderCache_.begin(); it != renderCache_.end(); ++it) {
            if (it->pathKey == key && it->pageIndex == pageIndex && it->maximumEdge == maximumEdge) {
                auto entry = std::move(*it);
                renderCache_.erase(it);
                renderCache_.push_back(std::move(entry));
                return renderCache_.back().image;
            }
        }
        return {};
    }

    void CacheRender(
        const LogicalPathKey& key, std::uint32_t pageIndex, std::uint32_t maximumEdge,
        const std::shared_ptr<DecodedImage>& image) {
        if (!image || cacheQuota_ == 0u) return;
        const std::uint64_t bytes = image->srgbPixels.size();
        if (bytes == 0u || bytes > cacheQuota_) return;
        for (auto it = renderCache_.begin(); it != renderCache_.end(); ++it) {
            if (it->pathKey == key && it->pageIndex == pageIndex && it->maximumEdge == maximumEdge) {
                renderCacheBytes_ -= it->bytes;
                renderCache_.erase(it);
                break;
            }
        }
        while (!renderCache_.empty() && renderCacheBytes_ + bytes > cacheQuota_) {
            renderCacheBytes_ -= renderCache_.front().bytes;
            renderCache_.pop_front();
        }
        renderCache_.push_back(CachedRender{key, pageIndex, maximumEdge, image, bytes});
        renderCacheBytes_ += bytes;
    }

    void TrimCache() {
        while (!renderCache_.empty() && renderCacheBytes_ > cacheQuota_) {
            renderCacheBytes_ -= renderCache_.front().bytes;
            renderCache_.pop_front();
        }
    }

    bool HandleOpen(const MessageHeader& header) {
        if (header.payloadSize < sizeof(PathPayload)) return false;
        PathPayload payload{};
        if (!ReadExact(pipe_.Get(), &payload, sizeof(payload))) return false;
        if (ValidatePathChars(sizeof(payload), payload.pathChars, header.payloadSize) != ErrorCode::None) {
            return SendError(header, Status::InvalidPayload, L"PDF worker: invalid open request.");
        }
        std::wstring path;
        if (!ReadString(payload.pathChars, kMaxPathChars, path)) return false;
        std::wstring error;
        auto session = GetSession(path, true, error);
        if (!session) return SendError(header, Status::OpenFailed, error);
        OpenResultPayload result{};
        result.pageCount = session->PageCount();
        return SendPayload(header, MessageType::OpenResult, result);
    }

    bool HandlePageDescriptor(const MessageHeader& header) {
        if (header.payloadSize < sizeof(PagePayload)) return false;
        PagePayload payload{};
        if (!ReadExact(pipe_.Get(), &payload, sizeof(payload))) return false;
        if (ValidatePathChars(sizeof(payload), payload.pathChars, header.payloadSize) != ErrorCode::None) {
            return SendError(header, Status::InvalidPayload, L"PDF worker: invalid page request.");
        }
        std::wstring path;
        if (!ReadString(payload.pathChars, kMaxPathChars, path)) return false;
        std::wstring error;
        auto session = GetSession(path, false, error);
        if (!session) return SendError(header, Status::OpenFailed, error);
        PdfPageDescriptor descriptor{};
        if (!session->PageDescriptor(payload.pageIndex, descriptor, error, nullptr, true)) {
            return SendError(header, Status::RenderFailed, error);
        }
        DescriptorResultPayload result{};
        result.widthDip = descriptor.widthDip;
        result.heightDip = descriptor.heightDip;
        return SendPayload(header, MessageType::DescriptorResult, result);
    }

    bool PopulateRingSlot(
        std::uint32_t slotIndex,
        std::uint32_t pageIndex,
        const std::shared_ptr<DecodedImage>& image,
        SurfaceReadyPayload& outPayload) {
        outPayload = {};
        if (!image || image->width == 0u || image->height == 0u ||
            image->srgbPixels.size() !=
                static_cast<std::size_t>(image->width) * image->height * 4u ||
            slotIndex >= kPdfRingSlotCount) {
            return false;
        }
        auto& slot = ringSlots_[slotIndex];
        const std::uint64_t requiredBytes = static_cast<std::uint64_t>(image->srgbPixels.size());
        const bool trace = fasticc::VerboseDiagnosticsEnabled();
        const std::int64_t allocationStarted = trace ? PdfWorkerPhaseQueryPerformanceTicks() : 0;
        bool newMapping = false;
        if (!slot.surface.IsValid() || slot.surface.ByteSize() < requiredBytes) {
            const std::uint64_t capacity = RoundUpRingCapacity(requiredBytes);
            CpuSharedSurface fresh = CpuSharedSurface::Create(capacity, false);
            if (!fresh.IsValid()) {
                return false;
            }
            slot.surface = std::move(fresh);
            ++slot.generation;
            if (slot.generation == 0u) ++slot.generation;
            NextResourceLease(slot.resourceId, slot.leaseId);
            newMapping = true;
        }
        const std::int64_t allocationDone = trace ? PdfWorkerPhaseQueryPerformanceTicks() : 0;
        const std::int64_t copyStarted = trace ? PdfWorkerPhaseQueryPerformanceTicks() : 0;
        std::memcpy(slot.surface.Data(), image->srgbPixels.data(), image->srgbPixels.size());
        const std::int64_t copyDone = trace ? PdfWorkerPhaseQueryPerformanceTicks() : 0;
        if (trace) {
            const double allocationMs = PdfWorkerPhaseMilliseconds(allocationStarted, allocationDone);
            const double copyMs = PdfWorkerPhaseMilliseconds(copyStarted, copyDone);
            fasticc::AppendDiagnosticLogVerbose(L"PDF_PHASE",
                L"phase=worker_surface pageZero=" + std::to_wstring(pageIndex) +
                L" width=" + std::to_wstring(image->width) +
                L" height=" + std::to_wstring(image->height) +
                L" bytes=" + std::to_wstring(image->srgbPixels.size()) +
                L" allocMs=" + std::to_wstring(allocationMs) +
                L" copyMs=" + std::to_wstring(copyMs) +
                L" ringNew=" + std::to_wstring(newMapping ? 1 : 0) +
                L" ok=1");
        }

        // Test observation only: mapping is worker-owned and has not yet been
        // adopted by the host. It never pauses work.
        SignalTestResourceOwned();

        outPayload.lease.resourceId = slot.resourceId;
        outPayload.lease.leaseId = slot.leaseId;
        outPayload.lease.byteSize = slot.surface.ByteSize();
        outPayload.lease.handleValue =
            static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(slot.surface.MappingHandle()));
        outPayload.lease.handleType = HandleType::Win32FileMapping;
        outPayload.width = image->width;
        outPayload.height = image->height;
        outPayload.rowStrideBytes = image->width * 4u;
        outPayload.pixelLayout = 1u;
        outPayload.ringSlotIndex = slotIndex;
        outPayload.ringSlotGeneration = slot.generation;
        outPayload.ringFlags = newMapping ? kSurfaceFlagRingNewMapping : kSurfaceFlagRingReused;
        return true;
    }

    bool HandleRenderPreview(const MessageHeader& header) {
        if (header.payloadSize < sizeof(PagePayload)) return false;
        PagePayload payload{};
        if (!ReadExact(pipe_.Get(), &payload, sizeof(payload))) return false;
        if (ValidatePathChars(sizeof(payload), payload.pathChars, header.payloadSize) != ErrorCode::None ||
            payload.value == 0u) {
            return SendError(header, Status::InvalidPayload, L"PDF worker: invalid render request.");
        }
        std::wstring path;
        if (!ReadString(payload.pathChars, kMaxPathChars, path)) return false;
        std::wstring error;
        auto session = GetSession(path, false, error);
        if (!session) return SendError(header, Status::OpenFailed, error);

        if (const DWORD delay = TestRenderDelayMilliseconds(); delay != 0u) Sleep(delay);

        const LogicalPathKey key = WorkerPathKey(path);
        auto image = FindCachedRender(key, payload.pageIndex, payload.value);
        if (!image) {
            if (!session->RenderPreview(payload.pageIndex, payload.value, image, error, nullptr, true) || !image) {
                return SendError(header, Status::RenderFailed, error);
            }
            CacheRender(key, payload.pageIndex, payload.value, image);
        }
        SurfaceReadyPayload surfacePayload{};
        // Single-page RenderPreview is synchronous request-response, so reusing
        // slot 0 avoids allocating extra ring mappings on 1-page churn loops
        // while RenderPreviewBatch uses all 4 slots for 4-page bursts.
        if (!PopulateRingSlot(0u, payload.pageIndex, image, surfacePayload)) {
            return SendError(header, Status::SharedSurfaceFailed, L"PDF worker: shared surface allocation failed.");
        }
        MessageHeader response{};
        response.version = kPdfProtocolVersion;
        response.type = WireType(MessageType::SurfaceReady);
        response.payloadSize = sizeof(surfacePayload);
        response.requestId = header.requestId;
        response.generation = header.generation;
        response.resourceId = surfacePayload.lease.resourceId;
        return WriteExact(pipe_.Get(), &response, sizeof(response)) &&
               WriteExact(pipe_.Get(), &surfacePayload, sizeof(surfacePayload));
    }

    bool HandleRenderPreviewRegion(const MessageHeader& header) {
        if (header.payloadSize < sizeof(RenderRegionPayload)) return false;
        RenderRegionPayload payload{};
        if (!ReadExact(pipe_.Get(), &payload, sizeof(payload))) return false;
        const PdfPageRegionSpec region{
            payload.sourceX, payload.sourceY, payload.sourceW, payload.sourceH,
            payload.targetWidth, payload.targetHeight};
        if (ValidatePathChars(sizeof(payload), payload.pathChars, header.payloadSize) != ErrorCode::None ||
            !region.Valid()) {
            return SendError(header, Status::InvalidPayload, L"PDF worker: invalid region render request.");
        }
        std::wstring path;
        if (!ReadString(payload.pathChars, kMaxPathChars, path)) return false;
        std::wstring error;
        auto session = GetSession(path, false, error);
        if (!session) return SendError(header, Status::OpenFailed, error);

        if (const DWORD delay = TestRenderDelayMilliseconds(); delay != 0u) Sleep(delay);

        std::shared_ptr<DecodedImage> image;
        if (!session->RenderPreviewRegion(payload.pageIndex, region, image, error, nullptr, true) || !image) {
            return SendError(header, Status::RenderFailed, error);
        }
        SurfaceReadyPayload surfacePayload{};
        if (!PopulateRingSlot(0u, payload.pageIndex, image, surfacePayload)) {
            return SendError(header, Status::SharedSurfaceFailed, L"PDF worker: shared surface allocation failed.");
        }
        MessageHeader response{};
        response.version = kPdfProtocolVersion;
        response.type = WireType(MessageType::SurfaceReady);
        response.payloadSize = sizeof(surfacePayload);
        response.requestId = header.requestId;
        response.generation = header.generation;
        response.resourceId = surfacePayload.lease.resourceId;
        return WriteExact(pipe_.Get(), &response, sizeof(response)) &&
               WriteExact(pipe_.Get(), &surfacePayload, sizeof(surfacePayload));
    }

    bool HandleRenderPreviewBatch(const MessageHeader& header) {
        if (header.payloadSize < sizeof(BatchRenderPayload)) return false;
        BatchRenderPayload payload{};
        if (!ReadExact(pipe_.Get(), &payload, sizeof(payload))) return false;
        const std::uint64_t expected = sizeof(payload) +
            static_cast<std::uint64_t>(payload.pathChars) * sizeof(wchar_t) +
            static_cast<std::uint64_t>(payload.pageCount) * sizeof(std::uint32_t);
        if (payload.maximumEdge == 0u || payload.pageCount == 0u ||
            payload.pageCount > kPdfRingSlotCount ||
            payload.pathChars == 0u || payload.pathChars > kMaxPathChars ||
            expected != header.payloadSize || expected > kMaxControlPayloadBytes) {
            return SendError(header, Status::InvalidPayload, L"PDF worker: invalid batch render request.");
        }
        std::wstring path;
        if (!ReadString(payload.pathChars, kMaxPathChars, path)) return false;
        std::vector<std::uint32_t> pages(payload.pageCount, 0u);
        if (!ReadExact(pipe_.Get(), pages.data(), payload.pageCount * static_cast<DWORD>(sizeof(std::uint32_t)))) {
            return false;
        }
        std::wstring error;
        auto session = GetSession(path, false, error);
        if (!session) return SendError(header, Status::OpenFailed, error);

        const LogicalPathKey key = WorkerPathKey(path);
        for (std::uint32_t i = 0u; i < payload.pageCount; ++i) {
            const std::uint32_t pageIndex = pages[i];
            PdfPageDescriptor descriptor{};
            if (payload.includeDescriptors != 0u) {
                if (!session->PageDescriptor(pageIndex, descriptor, error, nullptr, false)) {
                    return SendError(header, Status::RenderFailed, error);
                }
            }
            if (const DWORD delay = TestRenderDelayMilliseconds(); delay != 0u) Sleep(delay);
            auto image = FindCachedRender(key, pageIndex, payload.maximumEdge);
            if (!image) {
                if (!session->RenderPreview(pageIndex, payload.maximumEdge, image, error, nullptr, false) || !image) {
                    return SendError(header, Status::RenderFailed, error);
                }
                CacheRender(key, pageIndex, payload.maximumEdge, image);
            }
            BatchPageReadyPayload pagePayload{};
            pagePayload.pageIndex = pageIndex;
            pagePayload.widthDip = descriptor.widthDip;
            pagePayload.heightDip = descriptor.heightDip;
            if (!PopulateRingSlot(i, pageIndex, image, pagePayload.surface)) {
                return SendError(header, Status::SharedSurfaceFailed, L"PDF worker: batch shared surface failed.");
            }
            MessageHeader itemHeader{};
            itemHeader.version = kPdfProtocolVersion;
            itemHeader.type = WireType(MessageType::BatchPageReady);
            itemHeader.payloadSize = sizeof(pagePayload);
            itemHeader.requestId = header.requestId;
            itemHeader.generation = header.generation;
            itemHeader.resourceId = pagePayload.surface.lease.resourceId;
            if (!WriteExact(pipe_.Get(), &itemHeader, sizeof(itemHeader)) ||
                !WriteExact(pipe_.Get(), &pagePayload, sizeof(pagePayload))) {
                return false;
            }
        }
        return SendResult(header);
    }

    bool HandleRenderPng(const MessageHeader& header) {
        if (header.payloadSize < sizeof(ExportPayload)) return false;
        ExportPayload payload{};
        if (!ReadExact(pipe_.Get(), &payload, sizeof(payload))) return false;
        const std::uint64_t expected = sizeof(payload) +
            static_cast<std::uint64_t>(payload.pathChars + payload.outputChars) * sizeof(wchar_t);
        if (payload.pathChars == 0u || payload.pathChars > kMaxPathChars ||
            payload.outputChars == 0u || payload.outputChars > kMaxPathChars ||
            expected != header.payloadSize || expected > kMaxControlPayloadBytes) {
            return SendError(header, Status::InvalidPayload, L"PDF worker: invalid export request.");
        }
        std::wstring path;
        std::wstring output;
        if (!ReadString(payload.pathChars, kMaxPathChars, path) ||
            !ReadString(payload.outputChars, kMaxPathChars, output)) {
            return false;
        }
        std::wstring error;
        auto session = GetSession(path, false, error);
        if (!session) return SendError(header, Status::OpenFailed, error);
        const std::wstring temporary = RenderPngTemporaryPath(output, header.requestId);
        if (temporary.size() > kMaxPathChars) {
            return SendError(header, Status::InvalidPayload, L"PDF worker export path is too long.");
        }
        if (GetFileAttributesW(temporary.c_str()) != INVALID_FILE_ATTRIBUTES) {
            return SendError(header, Status::RenderFailed, L"PDF worker export temporary path already exists.");
        }
        if (const DWORD delay = TestRenderDelayMilliseconds(); delay != 0u) Sleep(delay);
        FileIdentityRecord envelopeIdentity{};
        if (!session->RenderPng(
                payload.pageIndex, temporary, payload.targetDpi, error, nullptr,
                &envelopeIdentity)) {
            return SendError(header, Status::RenderFailed, error);
        }
        const FileCommitPublishResult published = FileCommitTransaction::PublishNew(
            temporary, output, &envelopeIdentity);
        if (!published.committed) {
            return SendError(
                header, Status::RenderFailed,
                published.error.empty() ? L"提交 PDF PNG 失败" : published.error);
        }
        if (const DWORD hold = TestPublishHoldMilliseconds(); hold != 0u) Sleep(hold);
        return SendExportResult(header, published.committedIdentity);
    }

    bool HandleExtractText(const MessageHeader& header) {
        if (header.payloadSize < sizeof(PathPayload)) return false;
        PathPayload payload{};
        if (!ReadExact(pipe_.Get(), &payload, sizeof(payload))) return false;
        if (ValidatePathChars(sizeof(payload), payload.pathChars, header.payloadSize) != ErrorCode::None) {
            return SendError(header, Status::InvalidPayload, L"PDF worker: invalid text request.");
        }
        std::wstring path;
        if (!ReadString(payload.pathChars, kMaxPathChars, path)) return false;
        std::vector<std::wstring> pages;
        std::wstring error;
        if (!ExtractPdfTextPages(path, pages, error, nullptr)) {
            return SendError(header, Status::TextFailed, error);
        }
        const auto bytes = SerializeStrings(pages);
        if (bytes.empty()) {
            return SendError(header, Status::TextFailed, L"PDF worker: empty text payload.");
        }
        return SendBlob(header, bytes, static_cast<std::uint32_t>(pages.size()));
    }

    bool HandleSearchText(const MessageHeader& header) {
        if (header.payloadSize < sizeof(SearchPayload)) return false;
        SearchPayload payload{};
        if (!ReadExact(pipe_.Get(), &payload, sizeof(payload))) return false;
        const std::uint64_t expected = sizeof(payload) +
            static_cast<std::uint64_t>(payload.pathChars + payload.queryChars) * sizeof(wchar_t);
        if (payload.pathChars == 0u || payload.pathChars > kMaxPathChars ||
            payload.queryChars == 0u || payload.queryChars > kMaxQueryChars ||
            expected != header.payloadSize || expected > kMaxControlPayloadBytes) {
            return SendError(header, Status::InvalidPayload, L"PDF worker: invalid search request.");
        }
        std::wstring path;
        std::wstring query;
        if (!ReadString(payload.pathChars, kMaxPathChars, path) ||
            !ReadString(payload.queryChars, kMaxQueryChars, query)) {
            return false;
        }
        PdfTextSearchReport report{};
        std::wstring error;
        if (!SearchPdfTextLayer(path, query, report, error, nullptr)) {
            return SendError(header, Status::TextFailed, error);
        }
        std::vector<std::wstring> snippets = report.snippets;
        if (snippets.size() > kMaxSnippetCount) snippets.resize(kMaxSnippetCount);
        for (auto& snippet : snippets) {
            if (snippet.size() > kMaxSnippetChars) snippet.resize(kMaxSnippetChars);
        }
        const auto serialized = SerializeStrings(snippets);
        std::vector<SearchGeometryRecord> geometry;
        geometry.reserve(std::min<std::size_t>(report.matches.size(), kMaxSearchGeometryMatches));
        for (const auto& match : report.matches) {
            if (geometry.size() >= kMaxSearchGeometryMatches) break;
            if (match.rects.empty()) continue;
            const auto& rect = match.rects.front();
            SearchGeometryRecord record{};
            record.pageIndex = match.pageIndex;
            record.startChar = match.startChar;
            record.charCount = match.charCount;
            record.left = rect.left;
            record.top = rect.top;
            record.right = rect.right;
            record.bottom = rect.bottom;
            geometry.push_back(record);
        }
        SearchResultPayload result{};
        result.matchCount = static_cast<std::uint64_t>(report.matchCount);
        result.snippetCount = static_cast<std::uint32_t>(snippets.size());
        result.geometryCount = static_cast<std::uint32_t>(geometry.size());
        std::uint64_t textChars = 0u;
        for (const auto& snippet : snippets) textChars += snippet.size();
        result.textChars = static_cast<std::uint32_t>(
            std::min<std::uint64_t>(textChars, std::numeric_limits<std::uint32_t>::max()));
        const std::uint64_t geometryBytes = static_cast<std::uint64_t>(geometry.size()) * sizeof(SearchGeometryRecord);
        const std::uint64_t total = sizeof(result) + geometryBytes + serialized.size();
        if (total > kMaxControlPayloadBytes) {
            return SendError(header, Status::TextFailed, L"PDF worker: search response too large.");
        }
        MessageHeader response{};
        response.version = kPdfProtocolVersion;
        response.type = WireType(MessageType::SearchResult);
        response.payloadSize = static_cast<std::uint32_t>(total);
        response.requestId = header.requestId;
        response.generation = header.generation;
        response.resourceId = header.resourceId;
        if (!WriteExact(pipe_.Get(), &response, sizeof(response)) ||
            !WriteExact(pipe_.Get(), &result, sizeof(result))) {
            return false;
        }
        if (!geometry.empty() && !WriteExact(
                pipe_.Get(), geometry.data(), static_cast<DWORD>(geometryBytes))) return false;
        return serialized.empty() ||
            WriteExact(pipe_.Get(), serialized.data(), static_cast<DWORD>(serialized.size()));
    }

    bool HandleHasText(const MessageHeader& header) {
        if (header.payloadSize < sizeof(PathPayload)) return false;
        PathPayload payload{};
        if (!ReadExact(pipe_.Get(), &payload, sizeof(payload))) return false;
        if (ValidatePathChars(sizeof(payload), payload.pathChars, header.payloadSize) != ErrorCode::None) {
            return SendError(header, Status::InvalidPayload, L"PDF worker: invalid text-layer request.");
        }
        std::wstring path;
        if (!ReadString(payload.pathChars, kMaxPathChars, path)) return false;
        std::wstring error;
        const bool hasText = CheckPdfHasTextLayer(path, error, nullptr);
        if (!hasText && !error.empty()) return SendError(header, Status::TextFailed, error);
        BoolResultPayload result{};
        result.value = hasText ? 1u : 0u;
        return SendPayload(header, MessageType::BoolResult, result);
    }

    bool HandleSetQuota(const MessageHeader& header) {
        if (header.payloadSize != sizeof(CacheQuotaPayload)) return false;
        CacheQuotaPayload payload{};
        if (!ReadExact(pipe_.Get(), &payload, sizeof(payload))) return false;
        cacheQuota_ = std::min(payload.bytes, kMaximumRenderCacheQuota);
        TrimCache();
        return SendResult(header);
    }

    bool HandleReleaseResource(const MessageHeader& header) {
        if (header.payloadSize != sizeof(ResourceReleasePayload)) return false;
        ResourceReleasePayload payload{};
        if (!ReadExact(pipe_.Get(), &payload, sizeof(payload))) return false;
        if (header.resourceId == 0u || payload.resourceId != header.resourceId ||
            payload.leaseId == 0u) {
            return SendError(header, Status::InvalidPayload, L"PDF worker: invalid resource release.");
        }
        const auto it = exportedResources_.find(payload.resourceId);
        if (it == exportedResources_.end() || it->second.leaseId != payload.leaseId) {
            return SendError(header, Status::HandleTransferFailed, L"PDF worker: unknown resource lease.");
        }
        exportedResources_.erase(it);
        return SendResult(header);
    }

    template <typename Payload>
    bool SendPayload(const MessageHeader& request, MessageType type, const Payload& payload) {
        MessageHeader response{};
        response.version = kPdfProtocolVersion;
        response.type = WireType(type);
        response.payloadSize = sizeof(payload);
        response.requestId = request.requestId;
        response.generation = request.generation;
        response.resourceId = request.resourceId;
        return WriteExact(pipe_.Get(), &response, sizeof(response)) &&
            WriteExact(pipe_.Get(), &payload, sizeof(payload));
    }

    bool SendResult(const MessageHeader& request) {
        MessageHeader response{};
        response.version = kPdfProtocolVersion;
        response.type = WireType(MessageType::Result);
        response.payloadSize = 0u;
        response.requestId = request.requestId;
        response.generation = request.generation;
        response.resourceId = request.resourceId;
        return WriteExact(pipe_.Get(), &response, sizeof(response));
    }

    bool SendExportResult(
        const MessageHeader& request, const FileIdentityRecord& committedIdentity) {
        const ExportIdentityPayload identity = EncodeExportIdentity(committedIdentity);
        if ((identity.flags & (kExportIdentityValid | kExportIdentityStableFileId)) !=
                (kExportIdentityValid | kExportIdentityStableFileId)) {
            return false;
        }
        ExportResultPayload payload{};
        payload.committedIdentity = identity;
        return SendPayload(request, MessageType::ExportResult, payload);
    }

    bool SendError(const MessageHeader& request, Status status, const std::wstring& rawMessage) {
        const std::wstring message = rawMessage.substr(0u, kMaxErrorChars);
        ResultPayload payload{};
        payload.status = status;
        payload.messageChars = static_cast<std::uint32_t>(message.size());
        const std::uint32_t bytes =
            payload.messageChars * static_cast<std::uint32_t>(sizeof(wchar_t));
        MessageHeader response{};
        response.version = kPdfProtocolVersion;
        response.type = WireType(MessageType::Error);
        response.payloadSize = sizeof(payload) + bytes;
        response.requestId = request.requestId;
        response.generation = request.generation;
        response.resourceId = request.resourceId;
        if (!WriteExact(pipe_.Get(), &response, sizeof(response)) ||
            !WriteExact(pipe_.Get(), &payload, sizeof(payload))) {
            return false;
        }
        return bytes == 0u || WriteExact(pipe_.Get(), message.data(), bytes);
    }

    void NextResourceLease(ResourceId& resourceId, LeaseId& leaseId) {
        do {
            ++resourceId_;
        } while (resourceId_ == 0u || exportedResources_.find(resourceId_) != exportedResources_.end());
        ++leaseId_;
        if (leaseId_ == 0u) ++leaseId_;
        resourceId = resourceId_;
        leaseId = leaseId_;
    }

    bool SendBlob(
        const MessageHeader& request, const std::vector<std::byte>& bytes,
        std::uint32_t itemCount) {
        CpuSharedSurface surface =
            CpuSharedSurface::Create(static_cast<std::uint64_t>(bytes.size()), false);
        if (!surface.IsValid()) {
            return SendError(request, Status::SharedSurfaceFailed, L"PDF worker: text shared resource allocation failed.");
        }
        std::memcpy(surface.Data(), bytes.data(), bytes.size());
        ResourceId resourceId = 0u;
        LeaseId leaseId = 0u;
        NextResourceLease(resourceId, leaseId);
        auto resource = exportedResources_.emplace(
            resourceId, ExportedResource{leaseId, std::move(surface)});

        BlobReadyPayload payload{};
        payload.lease.resourceId = resourceId;
        payload.lease.leaseId = leaseId;
        payload.lease.handleValue =
            static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(
                resource.first->second.surface.MappingHandle()));
        payload.lease.byteSize = resource.first->second.surface.ByteSize();
        payload.lease.handleType = HandleType::Win32FileMapping;
        payload.itemCount = itemCount;

        MessageHeader response{};
        response.version = kPdfProtocolVersion;
        response.type = WireType(MessageType::BlobReady);
        response.payloadSize = sizeof(payload);
        response.requestId = request.requestId;
        response.generation = request.generation;
        response.resourceId = resourceId;
        if (WriteExact(pipe_.Get(), &response, sizeof(response)) &&
            WriteExact(pipe_.Get(), &payload, sizeof(payload))) {
            return true;
        }
        exportedResources_.erase(resourceId);
        return false;
    }

    UniqueWinHandle pipe_{};
    std::deque<OpenDocEntry> openDocs_;
    std::deque<CachedRender> renderCache_;
    std::uint64_t renderCacheBytes_ = 0u;
    std::uint64_t cacheQuota_ = kDefaultRenderCacheQuota;
    std::array<RingSlot, kPdfRingSlotCount> ringSlots_{};
    std::uint32_t nextRingSlot_ = 0u;
    std::uint64_t resourceId_ = 0u;
    std::uint64_t leaseId_ = 0u;
    std::unordered_map<ResourceId, ExportedResource> exportedResources_;
};

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc != 4 || !argv[1] || !argv[2] || !argv[3] ||
        std::wstring(argv[1]) != L"--qiewer-pdf-worker" ||
        std::wstring(argv[2]) != L"--pipe" || !*argv[3]) {
        return 2;
    }
    UniqueWinHandle pipe;
    if (!fasticc::ipc::pipe::ConnectClientPipe(argv[3], pipe, 5000u)) {
        return 3;
    }
    PdfWorkerServer server(std::move(pipe));
    return server.Run();
}
