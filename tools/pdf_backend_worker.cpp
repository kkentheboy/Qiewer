#include "pdf_document.h"
#include "pdf_text_search.h"
#include "file_commit_transaction.h"
#include "diagnostics.h"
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

bool ControlledPdfTestHooksEnabled() noexcept {
    wchar_t value[8]{};
    const DWORD length = GetEnvironmentVariableW(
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
    const DWORD length = GetEnvironmentVariableW(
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
    const DWORD length = GetEnvironmentVariableW(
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
    const DWORD length = GetEnvironmentVariableW(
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

std::wstring RenderPngTemporaryPath(const std::wstring& output, RequestId requestId) {
    return output + L".qiewer-pdf-worker-tmp-" +
        std::to_wstring(GetCurrentProcessId()) + L"-" +
        std::to_wstring(requestId);
}

bool ReadExact(HANDLE handle, void* data, DWORD bytes) {
    auto* cursor = static_cast<std::byte*>(data);
    DWORD remaining = bytes;
    while (remaining != 0u) {
        DWORD read = 0u;
        if (!ReadFile(handle, cursor, remaining, &read, nullptr) || read == 0u) return false;
        cursor += read;
        remaining -= read;
    }
    return true;
}

bool WriteExact(HANDLE handle, const void* data, DWORD bytes) {
    const auto* cursor = static_cast<const std::byte*>(data);
    DWORD remaining = bytes;
    while (remaining != 0u) {
        DWORD written = 0u;
        if (!WriteFile(handle, cursor, remaining, &written, nullptr) || written == 0u) return false;
        cursor += written;
        remaining -= written;
    }
    return true;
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

class PdfWorkerServer final {
public:
    PdfWorkerServer(HANDLE commandRead, HANDLE responseWrite)
        : commandRead_(commandRead), responseWrite_(responseWrite) {}

    int Run() {
        for (;;) {
            MessageHeader header{};
            if (!ReadExact(commandRead_, &header, sizeof(header))) return 0;
            if (fasticc::ipc::pdfworker::ValidateHeader(header) != ErrorCode::None) return 21;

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
    struct CachedRender final {
        std::uint32_t pageIndex = 0u;
        std::uint32_t maximumEdge = 0u;
        std::shared_ptr<DecodedImage> image;
        std::uint64_t bytes = 0u;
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
            if (!ReadExact(commandRead_, scratch.data(), chunk)) return false;
            remaining -= chunk;
        }
        return true;
    }

    bool ReadString(std::uint32_t chars, std::uint32_t maxChars, std::wstring& value) {
        if (chars == 0u || chars > maxChars) return false;
        const std::uint64_t bytes64 = static_cast<std::uint64_t>(chars) * sizeof(wchar_t);
        if (bytes64 > std::numeric_limits<DWORD>::max()) return false;
        value.assign(chars, L'\0');
        return ReadExact(commandRead_, value.data(), static_cast<DWORD>(bytes64));
    }

    std::shared_ptr<PdfDocumentSession> GetSession(
        const std::wstring& path, std::wstring& error) {
        if (session_ && sessionPath_ == path) return session_;
        session_.reset();
        sessionPath_.clear();
        renderCache_.clear();
        renderCacheBytes_ = 0u;
        auto opened = PdfDocumentSession::Open(path, error, nullptr);
        if (!opened) return {};
        sessionPath_ = path;
        session_ = std::move(opened);
        return session_;
    }

    std::shared_ptr<DecodedImage> FindCachedRender(
        std::uint32_t pageIndex, std::uint32_t maximumEdge) {
        for (auto& entry : renderCache_) {
            if (entry.pageIndex == pageIndex && entry.maximumEdge == maximumEdge) return entry.image;
        }
        return {};
    }

    void CacheRender(
        std::uint32_t pageIndex, std::uint32_t maximumEdge,
        const std::shared_ptr<DecodedImage>& image) {
        if (!image || cacheQuota_ == 0u) return;
        const std::uint64_t bytes = image->srgbPixels.size();
        if (bytes == 0u || bytes > cacheQuota_) return;
        for (auto it = renderCache_.begin(); it != renderCache_.end(); ++it) {
            if (it->pageIndex == pageIndex && it->maximumEdge == maximumEdge) {
                renderCacheBytes_ -= it->bytes;
                renderCache_.erase(it);
                break;
            }
        }
        while (!renderCache_.empty() && renderCacheBytes_ + bytes > cacheQuota_) {
            renderCacheBytes_ -= renderCache_.front().bytes;
            renderCache_.pop_front();
        }
        renderCache_.push_back(CachedRender{pageIndex, maximumEdge, image, bytes});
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
        if (!ReadExact(commandRead_, &payload, sizeof(payload))) return false;
        if (ValidatePathChars(sizeof(payload), payload.pathChars, header.payloadSize) != ErrorCode::None) {
            return SendError(header, Status::InvalidPayload, L"PDF worker: invalid open request.");
        }
        std::wstring path;
        if (!ReadString(payload.pathChars, kMaxPathChars, path)) return false;
        std::wstring error;
        auto session = GetSession(path, error);
        if (!session) return SendError(header, Status::OpenFailed, error);
        OpenResultPayload result{};
        result.pageCount = session->PageCount();
        return SendPayload(header, MessageType::OpenResult, result);
    }

    bool HandlePageDescriptor(const MessageHeader& header) {
        if (header.payloadSize < sizeof(PagePayload)) return false;
        PagePayload payload{};
        if (!ReadExact(commandRead_, &payload, sizeof(payload))) return false;
        if (ValidatePathChars(sizeof(payload), payload.pathChars, header.payloadSize) != ErrorCode::None) {
            return SendError(header, Status::InvalidPayload, L"PDF worker: invalid page request.");
        }
        std::wstring path;
        if (!ReadString(payload.pathChars, kMaxPathChars, path)) return false;
        std::wstring error;
        auto session = GetSession(path, error);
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

    bool HandleRenderPreview(const MessageHeader& header) {
        if (header.payloadSize < sizeof(PagePayload)) return false;
        PagePayload payload{};
        if (!ReadExact(commandRead_, &payload, sizeof(payload))) return false;
        if (ValidatePathChars(sizeof(payload), payload.pathChars, header.payloadSize) != ErrorCode::None ||
            payload.value == 0u) {
            return SendError(header, Status::InvalidPayload, L"PDF worker: invalid render request.");
        }
        std::wstring path;
        if (!ReadString(payload.pathChars, kMaxPathChars, path)) return false;
        std::wstring error;
        auto session = GetSession(path, error);
        if (!session) return SendError(header, Status::OpenFailed, error);

        // Test-only deterministic delay: the host still exercises the normal
        // response timeout, process termination and worker reset path.
        // The render-start event is emitted by the WinRT wait after a real
        // render is issued, rather than here before backend work or a cache hit.
        if (const DWORD delay = TestRenderDelayMilliseconds(); delay != 0u) Sleep(delay);

        auto image = FindCachedRender(payload.pageIndex, payload.value);
        if (!image) {
            if (!session->RenderPreview(payload.pageIndex, payload.value, image, error, nullptr, true) || !image) {
                return SendError(header, Status::RenderFailed, error);
            }
            CacheRender(payload.pageIndex, payload.value, image);
        }
        return SendImageSurface(header, payload.pageIndex, image);
    }

    bool HandleRenderPng(const MessageHeader& header) {
        if (header.payloadSize < sizeof(ExportPayload)) return false;
        ExportPayload payload{};
        if (!ReadExact(commandRead_, &payload, sizeof(payload))) return false;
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
        auto session = GetSession(path, error);
        if (!session) return SendError(header, Status::OpenFailed, error);
        const std::wstring temporary = RenderPngTemporaryPath(output, header.requestId);
        if (temporary.size() > kMaxPathChars) {
            return SendError(header, Status::InvalidPayload, L"PDF worker export path is too long.");
        }
        // The worker never writes the caller's final path while rendering.  A
        // host cancellation can terminate this process before either layer's
        // creator identity reaches the host, so the request-specific sibling
        // is retained as a diagnostic path rather than removed by pathname.
        if (GetFileAttributesW(temporary.c_str()) != INVALID_FILE_ATTRIBUTES) {
            return SendError(header, Status::RenderFailed, L"PDF worker export temporary path already exists.");
        }
        // Test-only deterministic delay keeps the export request admitted
        // while the host exercises its publication-ambiguous timeout path.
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
        // Test-only hold after the final no-overwrite publication and before
        // the response.  It makes the publication-unknown transport path
        // deterministic without changing production behavior.
        if (const DWORD hold = TestPublishHoldMilliseconds(); hold != 0u) Sleep(hold);
        return SendExportResult(header, published.committedIdentity);
    }

    bool HandleExtractText(const MessageHeader& header) {
        if (header.payloadSize < sizeof(PathPayload)) return false;
        PathPayload payload{};
        if (!ReadExact(commandRead_, &payload, sizeof(payload))) return false;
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
        if (!ReadExact(commandRead_, &payload, sizeof(payload))) return false;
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
        if (!WriteExact(responseWrite_, &response, sizeof(response)) ||
            !WriteExact(responseWrite_, &result, sizeof(result))) {
            return false;
        }
        if (!geometry.empty() && !WriteExact(
                responseWrite_, geometry.data(), static_cast<DWORD>(geometryBytes))) return false;
        return serialized.empty() ||
            WriteExact(responseWrite_, serialized.data(), static_cast<DWORD>(serialized.size()));
    }

    bool HandleHasText(const MessageHeader& header) {
        if (header.payloadSize < sizeof(PathPayload)) return false;
        PathPayload payload{};
        if (!ReadExact(commandRead_, &payload, sizeof(payload))) return false;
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
        if (!ReadExact(commandRead_, &payload, sizeof(payload))) return false;
        cacheQuota_ = std::min(payload.bytes, kMaximumRenderCacheQuota);
        TrimCache();
        return SendResult(header);
    }

    bool HandleReleaseResource(const MessageHeader& header) {
        if (header.payloadSize != sizeof(ResourceReleasePayload)) return false;
        ResourceReleasePayload payload{};
        if (!ReadExact(commandRead_, &payload, sizeof(payload))) return false;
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
        return WriteExact(responseWrite_, &response, sizeof(response)) &&
            WriteExact(responseWrite_, &payload, sizeof(payload));
    }

    bool SendResult(const MessageHeader& request) {
        MessageHeader response{};
        response.version = kPdfProtocolVersion;
        response.type = WireType(MessageType::Result);
        response.payloadSize = 0u;
        response.requestId = request.requestId;
        response.generation = request.generation;
        response.resourceId = request.resourceId;
        return WriteExact(responseWrite_, &response, sizeof(response));
    }

    bool SendExportResult(
        const MessageHeader& request, const FileIdentityRecord& committedIdentity) {
        const ExportIdentityPayload identity = EncodeExportIdentity(committedIdentity);
        if ((identity.flags & (kExportIdentityValid | kExportIdentityStableFileId)) !=
                (kExportIdentityValid | kExportIdentityStableFileId)) {
            // A successful publication without creator identity is ambiguous;
            // do not downgrade it to a normal error or invent path evidence.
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
        if (!WriteExact(responseWrite_, &response, sizeof(response)) ||
            !WriteExact(responseWrite_, &payload, sizeof(payload))) {
            return false;
        }
        return bytes == 0u || WriteExact(responseWrite_, message.data(), bytes);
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

    bool SendImageSurface(
        const MessageHeader& request, std::uint32_t pageIndex,
        const std::shared_ptr<DecodedImage>& image) {
        if (!image || image->width == 0u || image->height == 0u ||
            image->srgbPixels.size() !=
                static_cast<std::size_t>(image->width) * image->height * 4u) {
            return SendError(request, Status::SharedSurfaceFailed, L"PDF worker: invalid render pixels.");
        }
        const bool trace = fasticc::VerboseDiagnosticsEnabled();
        const std::int64_t allocationStarted = trace ? PdfWorkerPhaseQueryPerformanceTicks() : 0;
        CpuSharedSurface surface =
            CpuSharedSurface::Create(static_cast<std::uint64_t>(image->srgbPixels.size()), false);
        const std::int64_t allocationDone = trace ? PdfWorkerPhaseQueryPerformanceTicks() : 0;
        if (!surface.IsValid()) {
            if (trace) {
                const double allocationMs = PdfWorkerPhaseMilliseconds(allocationStarted, allocationDone);
                fasticc::AppendDiagnosticLogVerbose(L"PDF_PHASE",
                    L"phase=worker_surface pageZero=" + std::to_wstring(pageIndex) +
                    L" width=" + std::to_wstring(image->width) +
                    L" height=" + std::to_wstring(image->height) +
                    L" bytes=" + std::to_wstring(image->srgbPixels.size()) +
                    L" allocMs=" + std::to_wstring(allocationMs) +
                    L" copyMs=0 ok=0");
            }
            return SendError(request, Status::SharedSurfaceFailed, L"PDF worker: shared surface allocation failed.");
        }
        const std::int64_t copyStarted = trace ? PdfWorkerPhaseQueryPerformanceTicks() : 0;
        std::memcpy(surface.Data(), image->srgbPixels.data(), image->srgbPixels.size());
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
                L" ok=1");
        }

        ResourceId resourceId = 0u;
        LeaseId leaseId = 0u;
        NextResourceLease(resourceId, leaseId);
        auto resource = exportedResources_.emplace(
            resourceId, ExportedResource{leaseId, std::move(surface)});

        // Test observation only: the mapping is already worker-owned and has
        // not been published or duplicated into the host. It never pauses work.
        SignalTestResourceOwned();
        SurfaceReadyPayload payload{};
        payload.lease.resourceId = resourceId;
        payload.lease.leaseId = leaseId;
        payload.lease.byteSize = resource.first->second.surface.ByteSize();
        payload.lease.handleValue =
            static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(
                resource.first->second.surface.MappingHandle()));
        payload.lease.handleType = HandleType::Win32FileMapping;
        payload.width = image->width;
        payload.height = image->height;
        payload.rowStrideBytes = image->width * 4u;

        MessageHeader response{};
        response.version = kPdfProtocolVersion;
        response.type = WireType(MessageType::SurfaceReady);
        response.payloadSize = sizeof(payload);
        response.requestId = request.requestId;
        response.generation = request.generation;
        response.resourceId = resourceId;
        if (WriteExact(responseWrite_, &response, sizeof(response)) &&
            WriteExact(responseWrite_, &payload, sizeof(payload))) {
            return true;
        }
        exportedResources_.erase(resourceId);
        return false;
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
        if (WriteExact(responseWrite_, &response, sizeof(response)) &&
            WriteExact(responseWrite_, &payload, sizeof(payload))) {
            return true;
        }
        exportedResources_.erase(resourceId);
        return false;
    }

    HANDLE commandRead_ = nullptr;
    HANDLE responseWrite_ = nullptr;
    std::wstring sessionPath_;
    std::shared_ptr<PdfDocumentSession> session_;
    std::deque<CachedRender> renderCache_;
    std::uint64_t renderCacheBytes_ = 0u;
    std::uint64_t cacheQuota_ = kDefaultRenderCacheQuota;
    std::uint64_t resourceId_ = 0u;
    std::uint64_t leaseId_ = 0u;
    std::unordered_map<ResourceId, ExportedResource> exportedResources_;
};

bool ParseHandle(const wchar_t* text, HANDLE& handle) {
    if (!text || !*text) return false;
    wchar_t* end = nullptr;
    const unsigned long long value = _wcstoui64(text, &end, 10);
    if (!end || *end != L'\0' || value == 0u) return false;
    handle = reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(value));
    return true;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc != 4 || std::wstring(argv[1]) != L"--qiewer-pdf-worker") return 2;
    HANDLE commandRead = nullptr;
    HANDLE responseWrite = nullptr;
    if (!ParseHandle(argv[2], commandRead) ||
        !ParseHandle(argv[3], responseWrite)) {
        return 3;
    }
    PdfWorkerServer server(commandRead, responseWrite);
    return server.Run();
}
