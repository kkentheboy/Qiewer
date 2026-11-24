#pragma once

#include "process_contract.h"

#include <cstdint>
#include <type_traits>

namespace fasticc::ipc::pdfworker {

enum class MessageType : std::uint16_t {
    Open = 0x0200,
    PageDescriptor = 0x0201,
    RenderPreview = 0x0202,
    RenderPng = 0x0203,
    ExtractTextPages = 0x0204,
    SearchText = 0x0205,
    HasText = 0x0206,
    SetCacheQuota = 0x0207,
    Shutdown = 0x0208,
    CrashProbe = 0x0209,
    ReleaseResource = 0x020a,
    RenderPreviewBatch = 0x020b,
    RenderPreviewRegion = 0x020c,
    Result = 0x0280,
    OpenResult = 0x0281,
    DescriptorResult = 0x0282,
    SurfaceReady = 0x0283,
    BlobReady = 0x0284,
    SearchResult = 0x0285,
    BoolResult = 0x0286,
    ExportResult = 0x0287,
    BatchPageReady = 0x0288,
    Error = 0x028f,
};

// PDF transport has an independent wire revision.  Keep the shared process
// contract version untouched: an older PDF worker must reject the first
// request instead of misinterpreting ring-slot / batch payloads.
// 1.1: pull-handle shared-resource replies
// 1.2: export committed FileIdentityRecord reply
// 1.3: overlapped named-pipe transport, pre-mapped shared-memory ring slots,
//      multi-document LRU, and composite RenderPreviewBatch burst messages.
// 1.4: high-zoom viewport SourceRect region rendering (RenderPreviewRegion).
constexpr std::uint16_t kPdfProtocolMinor = static_cast<std::uint16_t>(kProtocolMinor + 4u);
constexpr ProtocolVersion kPdfProtocolVersion{kProtocolMajor, kPdfProtocolMinor};

enum class Status : std::uint32_t {
    Ok = 0,
    InvalidMessage = 1,
    InvalidPayload = 2,
    InvalidPath = 3,
    OpenFailed = 4,
    RenderFailed = 5,
    TextFailed = 6,
    SharedSurfaceFailed = 7,
    HandleTransferFailed = 8,
    Cancelled = 9,
    InternalError = 10,
};

constexpr std::uint32_t kMaxPathChars = 16u * 1024u;
constexpr std::uint32_t kMaxQueryChars = 16u * 1024u;
constexpr std::uint32_t kMaxErrorChars = 4u * 1024u;
constexpr std::uint32_t kMaxSnippetChars = 1024u;
constexpr std::uint32_t kMaxSnippetCount = 32u;
constexpr std::uint32_t kMaxSearchGeometryMatches = 512u;
constexpr std::uint32_t kPdfRingSlotCount = 4u;
constexpr std::uint32_t kSurfaceFlagRingNewMapping = 1u << 0u;
constexpr std::uint32_t kSurfaceFlagRingReused = 1u << 1u;
constexpr std::uint64_t kDefaultRenderCacheQuota = 128ull * 1024ull * 1024ull;
constexpr std::uint64_t kMaximumRenderCacheQuota = 512ull * 1024ull * 1024ull;

struct PathPayload final { std::uint32_t pathChars = 0u; };
struct PagePayload final {
    std::uint32_t pageIndex = 0u;
    std::uint32_t value = 0u;
    std::uint32_t pathChars = 0u;
    std::uint32_t reserved = 0u;
};
struct BatchRenderPayload final {
    std::uint32_t maximumEdge = 0u;
    std::uint32_t pageCount = 0u;
    std::uint32_t pathChars = 0u;
    std::uint32_t includeDescriptors = 0u;
};
struct RenderRegionPayload final {
    std::uint32_t pageIndex = 0u;
    std::uint32_t targetWidth = 0u;
    std::uint32_t targetHeight = 0u;
    std::uint32_t pathChars = 0u;
    float sourceX = 0.0f;
    float sourceY = 0.0f;
    float sourceW = 0.0f;
    float sourceH = 0.0f;
};
struct ExportPayload final {
    std::uint32_t pageIndex = 0u;
    std::uint32_t targetDpi = 0u;
    std::uint32_t pathChars = 0u;
    std::uint32_t outputChars = 0u;
};
struct SearchPayload final { std::uint32_t pathChars = 0u; std::uint32_t queryChars = 0u; };
struct CacheQuotaPayload final { std::uint64_t bytes = 0u; };
struct ResultPayload final { Status status = Status::Ok; std::uint32_t messageChars = 0u; };
struct OpenResultPayload final { std::uint32_t pageCount = 0u; std::uint32_t reserved = 0u; };
struct DescriptorResultPayload final { float widthDip = 0.0f; float heightDip = 0.0f; };
struct SurfaceReadyPayload final {
    ResourceLease lease{};
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    std::uint32_t rowStrideBytes = 0u;
    std::uint32_t pixelLayout = 1u;
    std::uint32_t ringSlotIndex = 0u;
    std::uint32_t ringSlotGeneration = 0u;
    std::uint32_t ringFlags = 0u;
    std::uint32_t reserved = 0u;
};
struct BatchPageReadyPayload final {
    SurfaceReadyPayload surface{};
    std::uint32_t pageIndex = 0u;
    std::uint32_t reserved = 0u;
    float widthDip = 0.0f;
    float heightDip = 0.0f;
};
struct BlobReadyPayload final {
    ResourceLease lease{};
    std::uint32_t itemCount = 0u;
    std::uint32_t encoding = 1u;
};
struct ResourceReleasePayload final {
    ResourceId resourceId = 0u;
    LeaseId leaseId = 0u;
};
struct SearchResultPayload final {
    std::uint64_t matchCount = 0u;
    std::uint32_t snippetCount = 0u;
    std::uint32_t textChars = 0u;
    std::uint32_t geometryCount = 0u;
    std::uint32_t reserved = 0u;
};
struct SearchGeometryRecord final {
    std::uint32_t pageIndex = 0u;
    std::uint32_t startChar = 0u;
    std::uint32_t charCount = 0u;
    std::uint32_t reserved = 0u;
    float left = 0.0f;
    float top = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;
};
struct BoolResultPayload final { std::uint8_t value = 0u; std::uint8_t reserved[7]{}; };
// This is deliberately a fixed-width projection of FileIdentityRecord.  It
// carries no LogicalPathKey or pathname; the worker's committed object is the
// sole source, and a host must never rebuild it by querying the final path.
struct ExportIdentityPayload final {
    std::uint64_t fileSize = 0u;
    std::uint64_t fileIndex = 0u;
    std::int64_t changeTime = 0;
    std::uint32_t volumeSerialNumber = 0u;
    std::uint32_t lastWriteLow = 0u;
    std::uint32_t lastWriteHigh = 0u;
    std::uint32_t flags = 0u;
};
struct ExportResultPayload final {
    ExportIdentityPayload committedIdentity{};
};

constexpr std::uint32_t kExportIdentityValid = 1u << 0u;
constexpr std::uint32_t kExportIdentityStableFileId = 1u << 1u;
constexpr std::uint32_t kExportIdentityHasChangeTime = 1u << 2u;
constexpr std::uint32_t kExportIdentityKnownFlags =
    kExportIdentityValid | kExportIdentityStableFileId | kExportIdentityHasChangeTime;

static_assert(std::is_trivially_copyable_v<PathPayload>);
static_assert(std::is_trivially_copyable_v<PagePayload>);
static_assert(std::is_trivially_copyable_v<BatchRenderPayload>);
static_assert(std::is_trivially_copyable_v<RenderRegionPayload>);
static_assert(sizeof(RenderRegionPayload) == 32u);
static_assert(std::is_trivially_copyable_v<ExportPayload>);
static_assert(std::is_trivially_copyable_v<SearchPayload>);
static_assert(std::is_trivially_copyable_v<CacheQuotaPayload>);
static_assert(std::is_trivially_copyable_v<ResultPayload>);
static_assert(std::is_trivially_copyable_v<OpenResultPayload>);
static_assert(std::is_trivially_copyable_v<DescriptorResultPayload>);
static_assert(std::is_trivially_copyable_v<SurfaceReadyPayload>);
static_assert(std::is_trivially_copyable_v<BatchPageReadyPayload>);
static_assert(std::is_trivially_copyable_v<BlobReadyPayload>);
static_assert(std::is_trivially_copyable_v<ResourceReleasePayload>);
static_assert(std::is_trivially_copyable_v<SearchResultPayload>);
static_assert(std::is_trivially_copyable_v<SearchGeometryRecord>);
static_assert(std::is_trivially_copyable_v<BoolResultPayload>);
static_assert(sizeof(ExportIdentityPayload) == 40u);
static_assert(sizeof(ExportResultPayload) == sizeof(ExportIdentityPayload));
static_assert(std::is_standard_layout_v<ExportIdentityPayload> &&
    std::is_trivially_copyable_v<ExportIdentityPayload>);
static_assert(std::is_standard_layout_v<ExportResultPayload> &&
    std::is_trivially_copyable_v<ExportResultPayload>);

constexpr fasticc::ipc::MessageType WireType(MessageType type) noexcept {
    return static_cast<fasticc::ipc::MessageType>(static_cast<std::uint16_t>(type));
}
constexpr MessageType PdfType(const fasticc::ipc::MessageHeader& header) noexcept {
    return static_cast<MessageType>(static_cast<std::uint16_t>(header.type));
}
constexpr bool IsKnownMessageType(MessageType type) noexcept {
    switch (type) {
    case MessageType::Open: case MessageType::PageDescriptor: case MessageType::RenderPreview:
    case MessageType::RenderPng: case MessageType::ExtractTextPages: case MessageType::SearchText:
    case MessageType::HasText: case MessageType::SetCacheQuota: case MessageType::Shutdown:
    case MessageType::CrashProbe: case MessageType::ReleaseResource:
    case MessageType::RenderPreviewBatch: case MessageType::RenderPreviewRegion:
    case MessageType::Result: case MessageType::OpenResult:
    case MessageType::DescriptorResult: case MessageType::SurfaceReady: case MessageType::BlobReady:
    case MessageType::SearchResult: case MessageType::BoolResult:
    case MessageType::ExportResult: case MessageType::BatchPageReady: case MessageType::Error:
        return true;
    default: return false;
    }
}
inline ErrorCode ValidateHeader(const fasticc::ipc::MessageHeader& header) noexcept {
    if (header.magic != kProtocolMagic) return ErrorCode::BadMagic;
    if (header.version.major != kPdfProtocolVersion.major ||
        header.version.minor != kPdfProtocolVersion.minor) {
        return ErrorCode::UnsupportedVersion;
    }
    if (header.headerSize != sizeof(fasticc::ipc::MessageHeader)) return ErrorCode::InvalidHeader;
    if (header.payloadSize > kMaxControlPayloadBytes) return ErrorCode::OversizedControlPayload;
    if (!IsKnownMessageType(PdfType(header))) return ErrorCode::InvalidMessageType;
    return ErrorCode::None;
}
inline ErrorCode ValidatePathChars(std::uint32_t fixedBytes, std::uint32_t chars,
    std::uint32_t payloadBytes) noexcept {
    if (chars == 0u || chars > kMaxPathChars) return ErrorCode::InvalidCount;
    const std::uint64_t total = static_cast<std::uint64_t>(fixedBytes) +
        static_cast<std::uint64_t>(chars) * sizeof(wchar_t);
    return total == payloadBytes && total <= kMaxControlPayloadBytes
        ? ErrorCode::None : ErrorCode::InvalidCount;
}

} // namespace fasticc::ipc::pdfworker
