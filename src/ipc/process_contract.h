#pragma once

#include "../image_surface.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>

namespace fasticc::ipc {

constexpr std::uint32_t kProtocolMagic = 0x43504951u;  // "QIPC" in little-endian memory.
constexpr std::uint16_t kProtocolMajor = 1u;
constexpr std::uint16_t kProtocolMinor = 0u;
constexpr std::uint32_t kMaxControlPayloadBytes = 64u * 1024u;

using ResourceId = std::uint64_t;
using RequestId = std::uint64_t;
using LeaseId = std::uint64_t;
using CapabilityBits = std::uint64_t;

struct ProtocolVersion final {
    std::uint16_t major = kProtocolMajor;
    std::uint16_t minor = kProtocolMinor;
};

enum class MessageType : std::uint16_t {
    Invalid = 0,
    Hello = 1,
    Capabilities = 2,
    SurfaceReady = 3,
    ReleaseResource = 4,
    Error = 5,
    Shutdown = 6,
};

enum class SurfaceTransport : std::uint8_t {
    Invalid = 0,
    CpuSharedMemory = 1,
    DxgiSharedNtHandle = 2,
};

enum class HandleType : std::uint8_t {
    Invalid = 0,
    Win32FileMapping = 1,
    DxgiNtHandle = 2,
};

enum class WirePixelFormat : std::uint8_t {
    Invalid = 0,
    Bgra8Unorm = 1,
    Rgba8Unorm = 2,
    Rgba16Float = 3,
    Rgba32Float = 4,
};

enum class Capability : CapabilityBits {
    CpuSharedMemory = 1ull << 0u,
    DxgiSharedNtHandle = 1ull << 1u,
    GenerationDiscard = 1ull << 2u,
};

constexpr CapabilityBits CapabilityBit(Capability capability) noexcept {
    return static_cast<CapabilityBits>(capability);
}

enum class ErrorCode : std::uint32_t {
    None = 0,
    BadMagic = 1,
    UnsupportedVersion = 2,
    InvalidHeader = 3,
    OversizedControlPayload = 4,
    InvalidMessageType = 5,
    InvalidSurfaceSize = 6,
    InvalidSurfaceStride = 7,
    SurfaceByteRangeOverflow = 8,
    InvalidPixelFormat = 9,
    InvalidTransport = 10,
    InvalidHandleType = 11,
    InvalidRect = 12,
    InvalidLease = 13,
    InvalidCount = 14,
};

struct RectI32 final {
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
};

struct SurfaceDescriptor final {
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    std::uint32_t rowStrideBytes = 0u;
    std::uint32_t reserved0 = 0u;
    std::uint64_t byteSize = 0u;
    WirePixelFormat pixelFormat = WirePixelFormat::Invalid;
    SurfaceTransport transport = SurfaceTransport::Invalid;
    HandleType handleType = HandleType::Invalid;
    std::uint8_t reserved1 = 0u;
    std::uint32_t reserved2 = 0u;
};

struct ResourceLease final {
    ResourceId resourceId = 0u;
    LeaseId leaseId = 0u;
    std::uint64_t byteSize = 0u;
    std::uint64_t handleValue = 0u;
    HandleType handleType = HandleType::Invalid;
    std::uint8_t reserved[7]{};
};

struct MessageHeader final {
    std::uint32_t magic = kProtocolMagic;
    ProtocolVersion version{};
    std::uint16_t headerSize = static_cast<std::uint16_t>(sizeof(MessageHeader));
    MessageType type = MessageType::Invalid;
    std::uint32_t payloadSize = 0u;
    RequestId requestId = 0u;
    fasticc::GenerationTag generation{};
    ResourceId resourceId = 0u;
};

static_assert(sizeof(ProtocolVersion) == 4u, "ProtocolVersion wire size changed");
static_assert(sizeof(RectI32) == 16u, "RectI32 wire size changed");
static_assert(sizeof(SurfaceDescriptor) == 32u, "SurfaceDescriptor wire size changed");
static_assert(sizeof(ResourceLease) == 40u, "ResourceLease wire size changed");
static_assert(sizeof(MessageHeader) == 40u, "MessageHeader wire size changed");
static_assert(sizeof(fasticc::GenerationTag) == sizeof(std::uint64_t), "GenerationTag wire size changed");
static_assert(std::is_standard_layout_v<ProtocolVersion> && std::is_trivially_copyable_v<ProtocolVersion>);
static_assert(std::is_standard_layout_v<RectI32> && std::is_trivially_copyable_v<RectI32>);
static_assert(std::is_standard_layout_v<SurfaceDescriptor> && std::is_trivially_copyable_v<SurfaceDescriptor>);
static_assert(std::is_standard_layout_v<ResourceLease> && std::is_trivially_copyable_v<ResourceLease>);
static_assert(std::is_standard_layout_v<MessageHeader> && std::is_trivially_copyable_v<MessageHeader>);

constexpr bool IsSupportedProtocol(const ProtocolVersion& version) noexcept {
    return version.major == kProtocolMajor && version.minor <= kProtocolMinor;
}

constexpr bool IsKnownMessageType(MessageType type) noexcept {
    switch (type) {
    case MessageType::Hello:
    case MessageType::Capabilities:
    case MessageType::SurfaceReady:
    case MessageType::ReleaseResource:
    case MessageType::Error:
    case MessageType::Shutdown:
        return true;
    default:
        return false;
    }
}

constexpr bool IsKnownPixelFormat(WirePixelFormat format) noexcept {
    switch (format) {
    case WirePixelFormat::Bgra8Unorm:
    case WirePixelFormat::Rgba8Unorm:
    case WirePixelFormat::Rgba16Float:
    case WirePixelFormat::Rgba32Float:
        return true;
    default:
        return false;
    }
}

constexpr std::uint32_t BytesPerPixel(WirePixelFormat format) noexcept {
    switch (format) {
    case WirePixelFormat::Bgra8Unorm:
    case WirePixelFormat::Rgba8Unorm:
        return 4u;
    case WirePixelFormat::Rgba16Float:
        return 8u;
    case WirePixelFormat::Rgba32Float:
        return 16u;
    default:
        return 0u;
    }
}

constexpr bool IsTransportHandlePairValid(SurfaceTransport transport, HandleType handleType) noexcept {
    return (transport == SurfaceTransport::CpuSharedMemory && handleType == HandleType::Win32FileMapping) ||
           (transport == SurfaceTransport::DxgiSharedNtHandle && handleType == HandleType::DxgiNtHandle);
}

inline ErrorCode ValidateArrayCount(
    std::uint32_t count,
    std::uint32_t elementSize,
    std::uint32_t payloadSize) noexcept {
    if (elementSize == 0u) {
        return ErrorCode::InvalidCount;
    }
    const std::uint64_t required =
        static_cast<std::uint64_t>(count) * static_cast<std::uint64_t>(elementSize);
    if (required > kMaxControlPayloadBytes || required != payloadSize) {
        return ErrorCode::InvalidCount;
    }
    return ErrorCode::None;
}

inline ErrorCode ValidateHeader(const MessageHeader& header) noexcept {
    if (header.magic != kProtocolMagic) {
        return ErrorCode::BadMagic;
    }
    if (!IsSupportedProtocol(header.version)) {
        return ErrorCode::UnsupportedVersion;
    }
    if (header.headerSize != sizeof(MessageHeader)) {
        return ErrorCode::InvalidHeader;
    }
    if (header.payloadSize > kMaxControlPayloadBytes) {
        return ErrorCode::OversizedControlPayload;
    }
    if (!IsKnownMessageType(header.type)) {
        return ErrorCode::InvalidMessageType;
    }
    return ErrorCode::None;
}

inline ErrorCode ValidateSurfaceDescriptor(const SurfaceDescriptor& descriptor) noexcept {
    if (descriptor.width == 0u || descriptor.height == 0u || descriptor.byteSize == 0u) {
        return ErrorCode::InvalidSurfaceSize;
    }
    const std::uint32_t bytesPerPixel = BytesPerPixel(descriptor.pixelFormat);
    if (bytesPerPixel == 0u) {
        return ErrorCode::InvalidPixelFormat;
    }
    if (descriptor.transport != SurfaceTransport::CpuSharedMemory &&
        descriptor.transport != SurfaceTransport::DxgiSharedNtHandle) {
        return ErrorCode::InvalidTransport;
    }
    if (!IsTransportHandlePairValid(descriptor.transport, descriptor.handleType)) {
        return ErrorCode::InvalidHandleType;
    }

    const std::uint64_t minStride =
        static_cast<std::uint64_t>(descriptor.width) * static_cast<std::uint64_t>(bytesPerPixel);
    if (minStride > std::numeric_limits<std::uint32_t>::max() ||
        descriptor.rowStrideBytes < minStride) {
        return ErrorCode::InvalidSurfaceStride;
    }
    const std::uint64_t requiredBytes =
        static_cast<std::uint64_t>(descriptor.rowStrideBytes) * static_cast<std::uint64_t>(descriptor.height);
    if (requiredBytes < descriptor.rowStrideBytes || requiredBytes > descriptor.byteSize) {
        return ErrorCode::SurfaceByteRangeOverflow;
    }
    return ErrorCode::None;
}

inline ErrorCode ValidateRect(const RectI32& rect, const SurfaceDescriptor& surface) noexcept {
    if (rect.x < 0 || rect.y < 0 || rect.width == 0u || rect.height == 0u) {
        return ErrorCode::InvalidRect;
    }
    const std::uint64_t right = static_cast<std::uint64_t>(static_cast<std::uint32_t>(rect.x)) + rect.width;
    const std::uint64_t bottom = static_cast<std::uint64_t>(static_cast<std::uint32_t>(rect.y)) + rect.height;
    if (right > surface.width || bottom > surface.height) {
        return ErrorCode::InvalidRect;
    }
    return ErrorCode::None;
}

inline ErrorCode ValidateLease(const ResourceLease& lease) noexcept {
    if (lease.resourceId == 0u || lease.leaseId == 0u || lease.byteSize == 0u || lease.handleValue == 0u) {
        return ErrorCode::InvalidLease;
    }
    if (lease.handleType != HandleType::Win32FileMapping &&
        lease.handleType != HandleType::DxgiNtHandle) {
        return ErrorCode::InvalidHandleType;
    }
    return ErrorCode::None;
}

// Transport code may carry the existing immutable tag, but only the owning Runtime/Session
// is allowed to mint/invalidate generations. This helper only answers commit eligibility.
constexpr bool CanCommit(fasticc::GenerationTag received, fasticc::GenerationTag current) noexcept {
    return received.Value() != 0u && received.Value() == current.Value();
}

}  // namespace fasticc::ipc
