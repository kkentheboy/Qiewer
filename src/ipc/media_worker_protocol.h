#pragma once

#include "process_contract.h"

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace fasticc::ipc::mediaworker {

enum class MessageType : std::uint16_t {
    Shutdown = 0x0300,
    DecodeRawPreview = 0x0301,
    DecodeRawFull = 0x0302,
    DecodeRawColorDraft = 0x0303,
    ReadRawMetadata = 0x0304,
    ReencodePng = 0x0305,
    ReleaseResource = 0x0306,
    Result = 0x0380,
    RawDataReady = 0x0381,
    PngReencodeReady = 0x0382,
    Error = 0x038f,
};

constexpr std::uint16_t kMediaProtocolMinor = kProtocolMinor;
constexpr ProtocolVersion kMediaProtocolVersion{kProtocolMajor, kMediaProtocolMinor};

enum class Status : std::uint32_t {
    Ok = 0,
    InvalidMessage = 1,
    InvalidPayload = 2,
    InvalidPath = 3,
    DecodeFailed = 4,
    EncodeFailed = 5,
    SharedSurfaceFailed = 6,
    HandleTransferFailed = 7,
    Cancelled = 8,
    InternalError = 9,
};

constexpr std::uint32_t kMaxPathChars = 16u * 1024u;
constexpr std::uint32_t kMaxErrorChars = 4u * 1024u;
constexpr std::uint64_t kMaxRawPayloadBytes = 768ull * 1024ull * 1024ull;
constexpr std::uint64_t kMediaForegroundMemoryLimitBytes = 2048ull * 1024ull * 1024ull;
constexpr std::uint64_t kMediaBackgroundMemoryLimitBytes = 1024ull * 1024ull * 1024ull;

struct RawPathRequestPayload final {
    std::uint32_t requestedEdge = 0u;
    std::uint32_t pathChars = 0u;
    std::uint8_t allowShellFallback = 0u;
    std::uint8_t reserved[3]{};
};

struct RawDataReadyPayload final {
    ResourceLease lease{};
    std::int32_t hresult = static_cast<std::int32_t>(0x80004005u);
    std::uint32_t byteSize = 0u;
    std::uint32_t previewSource = 0u;
    std::uint32_t containerOrientation = 0u;
    std::uint32_t failureKind = 0u;
    std::uint32_t reserved = 0u;
};

struct PngReencodeRequestPayload final {
    std::uint32_t sourceChars = 0u;
    std::uint32_t outputChars = 0u;
};

constexpr std::uint32_t kPngIdentityValid = 1u << 0u;
constexpr std::uint32_t kPngIdentityStableFileId = 1u << 1u;
constexpr std::uint32_t kPngIdentityHasChangeTime = 1u << 2u;
constexpr std::uint32_t kPngIdentityKnownFlags =
    kPngIdentityValid | kPngIdentityStableFileId | kPngIdentityHasChangeTime;

struct PngIdentityPayload final {
    std::uint64_t fileSize = 0u;
    std::uint64_t fileIndex = 0u;
    std::int64_t changeTime = 0;
    std::uint32_t volumeSerialNumber = 0u;
    std::uint32_t lastWriteLow = 0u;
    std::uint32_t lastWriteHigh = 0u;
    std::uint32_t flags = 0u;
};

struct PngReencodeReadyPayload final {
    std::int32_t hresult = static_cast<std::int32_t>(0x80004005u);
    std::uint32_t reserved = 0u;
    PngIdentityPayload outputIdentity{};
};

struct ResourceReleasePayload final {
    ResourceId resourceId = 0u;
    LeaseId leaseId = 0u;
};

struct ResultPayload final {
    Status status = Status::Ok;
    std::int32_t detailHr = 0;
    std::uint32_t messageChars = 0u;
};

static_assert(std::is_standard_layout_v<RawPathRequestPayload> && std::is_trivially_copyable_v<RawPathRequestPayload>);
static_assert(std::is_standard_layout_v<RawDataReadyPayload> && std::is_trivially_copyable_v<RawDataReadyPayload>);
static_assert(std::is_standard_layout_v<PngReencodeRequestPayload> && std::is_trivially_copyable_v<PngReencodeRequestPayload>);
static_assert(std::is_standard_layout_v<PngIdentityPayload> && std::is_trivially_copyable_v<PngIdentityPayload>);
static_assert(std::is_standard_layout_v<PngReencodeReadyPayload> && std::is_trivially_copyable_v<PngReencodeReadyPayload>);
static_assert(std::is_standard_layout_v<ResourceReleasePayload> && std::is_trivially_copyable_v<ResourceReleasePayload>);
static_assert(std::is_standard_layout_v<ResultPayload> && std::is_trivially_copyable_v<ResultPayload>);
static_assert(sizeof(RawPathRequestPayload) == 12u);
static_assert(sizeof(PngReencodeRequestPayload) == 8u);
static_assert(sizeof(PngIdentityPayload) == 40u);
static_assert(sizeof(PngReencodeReadyPayload) == 48u);
static_assert(sizeof(ResourceReleasePayload) == 16u);
static_assert(sizeof(ResultPayload) == 12u);

constexpr fasticc::ipc::MessageType WireType(MessageType type) noexcept {
    return static_cast<fasticc::ipc::MessageType>(static_cast<std::uint16_t>(type));
}

constexpr MessageType MediaType(const fasticc::ipc::MessageHeader& header) noexcept {
    return static_cast<MessageType>(static_cast<std::uint16_t>(header.type));
}

constexpr bool IsKnownMessageType(MessageType type) noexcept {
    switch (type) {
    case MessageType::Shutdown:
    case MessageType::DecodeRawPreview:
    case MessageType::DecodeRawFull:
    case MessageType::DecodeRawColorDraft:
    case MessageType::ReadRawMetadata:
    case MessageType::ReencodePng:
    case MessageType::ReleaseResource:
    case MessageType::Result:
    case MessageType::RawDataReady:
    case MessageType::PngReencodeReady:
    case MessageType::Error:
        return true;
    default:
        return false;
    }
}

inline ErrorCode ValidateHeader(const fasticc::ipc::MessageHeader& header) noexcept {
    if (header.magic != kProtocolMagic) return ErrorCode::BadMagic;
    if (header.version.major != kMediaProtocolVersion.major ||
        header.version.minor != kMediaProtocolVersion.minor) {
        return ErrorCode::UnsupportedVersion;
    }
    if (header.headerSize != sizeof(fasticc::ipc::MessageHeader)) return ErrorCode::InvalidHeader;
    if (header.payloadSize > kMaxControlPayloadBytes) return ErrorCode::OversizedControlPayload;
    if (!IsKnownMessageType(MediaType(header))) return ErrorCode::InvalidMessageType;
    return ErrorCode::None;
}

inline ErrorCode ValidatePathChars(
    std::uint32_t fixedBytes,
    std::uint32_t chars,
    std::uint32_t payloadBytes) noexcept {
    if (chars == 0u || chars > kMaxPathChars) return ErrorCode::InvalidCount;
    const std::uint64_t total = static_cast<std::uint64_t>(fixedBytes) +
        static_cast<std::uint64_t>(chars) * sizeof(wchar_t);
    return total == payloadBytes && total <= kMaxControlPayloadBytes
        ? ErrorCode::None
        : ErrorCode::InvalidCount;
}

inline ErrorCode ValidateTwoPathChars(
    std::uint32_t fixedBytes,
    std::uint32_t charsA,
    std::uint32_t charsB,
    std::uint32_t payloadBytes) noexcept {
    if (charsA == 0u || charsB == 0u || charsA > kMaxPathChars || charsB > kMaxPathChars) {
        return ErrorCode::InvalidCount;
    }
    const std::uint64_t total = static_cast<std::uint64_t>(fixedBytes) +
        (static_cast<std::uint64_t>(charsA) + static_cast<std::uint64_t>(charsB)) * sizeof(wchar_t);
    return total == payloadBytes && total <= kMaxControlPayloadBytes
        ? ErrorCode::None
        : ErrorCode::InvalidCount;
}

inline ErrorCode ValidateRawDataReadyPayload(
    const RawDataReadyPayload& payload,
    std::uint32_t payloadBytes) noexcept {
    if (payloadBytes != sizeof(RawDataReadyPayload)) return ErrorCode::InvalidCount;
    if (payload.byteSize == 0u) return ErrorCode::InvalidSurfaceSize;
    if (static_cast<std::uint64_t>(payload.byteSize) > kMaxRawPayloadBytes) {
        return ErrorCode::SurfaceByteRangeOverflow;
    }
    const auto leaseErr = ValidateLease(payload.lease);
    if (leaseErr != ErrorCode::None) return leaseErr;
    if (payload.lease.handleType != HandleType::Win32FileMapping ||
        payload.lease.byteSize < payload.byteSize) {
        return ErrorCode::InvalidLease;
    }
    return ErrorCode::None;
}

}  // namespace fasticc::ipc::mediaworker
