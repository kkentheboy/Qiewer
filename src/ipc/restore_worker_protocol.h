#pragma once

#include "process_contract.h"

#include <cstdint>
#include <type_traits>

namespace fasticc::ipc::restoreworker {

enum class MessageType : std::uint16_t {
    Shutdown = 0x0400,
    PrepareBuffer = 0x0401,
    ExecuteRestore = 0x0402,
    Trim = 0x0403,
    ReleaseResource = 0x0404,
    Result = 0x0480,
    BufferReady = 0x0481,
    RestoreReady = 0x0482,
    Error = 0x048f,
};

constexpr std::uint16_t kRestoreProtocolMinor = kProtocolMinor;
constexpr ProtocolVersion kRestoreProtocolVersion{kProtocolMajor, kRestoreProtocolMinor};

enum class Status : std::uint32_t {
    Ok = 0,
    Cancelled = 1,
    Unavailable = 2,
    Failed = 3,
    InvalidMessage = 4,
    InvalidPayload = 5,
    SharedSurfaceFailed = 6,
};

constexpr std::uint64_t kMaxRestoreSurfaceBytes = 512ull * 1024ull * 1024ull;
constexpr std::uint64_t kRestoreWorkerMemoryLimitBytes = 3072ull * 1024ull * 1024ull;
constexpr std::uint32_t kMaxDiagTextBytes = 256u;
constexpr std::uint32_t kMaxErrorChars = 2048u;

struct PrepareBufferPayload final {
    std::uint64_t totalBytes = 0u;
};

struct BufferReadyPayload final {
    ResourceLease lease{};
};

struct ExecuteRestorePayload final {
    ResourceId resourceId = 0u;
    LeaseId leaseId = 0u;
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    std::uint32_t strideBytes = 0u;
    std::uint32_t inputOffset = 0u;
    std::uint32_t outputOffset = 0u;
    std::uint32_t reserved = 0u;
};

struct RestoreReadyPayload final {
    Status status = Status::Failed;
    std::uint32_t reserved = 0u;
    double totalMs = 0.0;
    char mode[64]{};
    char repairRoute[64]{};
    char backendUsed[64]{};
    char deviceName[64]{};
    char error[256]{};
};

struct ResourceReleasePayload final {
    ResourceId resourceId = 0u;
    LeaseId leaseId = 0u;
};

struct ResultPayload final {
    Status status = Status::Ok;
    std::uint32_t messageChars = 0u;
};

static_assert(std::is_standard_layout_v<PrepareBufferPayload> && std::is_trivially_copyable_v<PrepareBufferPayload>);
static_assert(std::is_standard_layout_v<BufferReadyPayload> && std::is_trivially_copyable_v<BufferReadyPayload>);
static_assert(std::is_standard_layout_v<ExecuteRestorePayload> && std::is_trivially_copyable_v<ExecuteRestorePayload>);
static_assert(std::is_standard_layout_v<RestoreReadyPayload> && std::is_trivially_copyable_v<RestoreReadyPayload>);
static_assert(std::is_standard_layout_v<ResourceReleasePayload> && std::is_trivially_copyable_v<ResourceReleasePayload>);
static_assert(std::is_standard_layout_v<ResultPayload> && std::is_trivially_copyable_v<ResultPayload>);
static_assert(sizeof(PrepareBufferPayload) == 8u);
static_assert(sizeof(BufferReadyPayload) == 40u);
static_assert(sizeof(ExecuteRestorePayload) == 40u);
static_assert(sizeof(RestoreReadyPayload) == 528u);
static_assert(sizeof(ResourceReleasePayload) == 16u);
static_assert(sizeof(ResultPayload) == 8u);

constexpr fasticc::ipc::MessageType WireType(MessageType type) noexcept {
    return static_cast<fasticc::ipc::MessageType>(static_cast<std::uint16_t>(type));
}

constexpr MessageType RestoreType(const fasticc::ipc::MessageHeader& header) noexcept {
    return static_cast<MessageType>(static_cast<std::uint16_t>(header.type));
}

constexpr bool IsKnownMessageType(MessageType type) noexcept {
    switch (type) {
    case MessageType::Shutdown:
    case MessageType::PrepareBuffer:
    case MessageType::ExecuteRestore:
    case MessageType::Trim:
    case MessageType::ReleaseResource:
    case MessageType::Result:
    case MessageType::BufferReady:
    case MessageType::RestoreReady:
    case MessageType::Error:
        return true;
    default:
        return false;
    }
}

inline ErrorCode ValidateHeader(const fasticc::ipc::MessageHeader& header) noexcept {
    if (header.magic != kProtocolMagic) return ErrorCode::BadMagic;
    if (header.version.major != kRestoreProtocolVersion.major ||
        header.version.minor != kRestoreProtocolVersion.minor) {
        return ErrorCode::UnsupportedVersion;
    }
    if (header.headerSize != sizeof(fasticc::ipc::MessageHeader)) return ErrorCode::InvalidHeader;
    if (header.payloadSize > kMaxControlPayloadBytes) return ErrorCode::OversizedControlPayload;
    if (!IsKnownMessageType(RestoreType(header))) return ErrorCode::InvalidMessageType;
    return ErrorCode::None;
}

}  // namespace fasticc::ipc::restoreworker
