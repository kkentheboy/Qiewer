#pragma once

#include "process_contract.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>

namespace fasticc::ipc::model3d {

// PR12 extends the PR11 envelope only for the isolated 3D worker.  These values
// deliberately live outside MessageType's core range; ordinary IPC continues to
// accept only the PR11 control messages.
enum class MessageType : std::uint16_t {
    LoadModel = 0x0100,
    ActivateStagedModel = 0x0101,
    Environment = 0x0102,
    Control = 0x0103,
    ReleaseScene = 0x0104,
    Shutdown = 0x0105,
    Resize = 0x0106,
    Result = 0x0180,
    SurfaceReady = 0x0181,
    Error = 0x0182,
};

enum class ControlCommand : std::uint16_t {
    Fit = 1,
    Reset = 2,
    ToggleEnvironment = 3,
    ToggleWireframe = 4,
    Orbit = 5,
    OrbitLight = 6,
    Pan = 7,
    Zoom = 8,
    Focus = 9,
    AdjustFocalLength = 10,
    ToggleSmoothShading = 11,
    Roll = 12,
    ResetRoll = 13,
};

enum class Status : std::uint32_t {
    Ok = 0,
    InvalidMessage = 1,
    InvalidPayload = 2,
    InvalidPath = 3,
    LoadFailed = 4,
    NoStagedModel = 5,
    RenderFailed = 6,
    SharedSurfaceFailed = 7,
    HandleTransferFailed = 8,
    Cancelled = 9,
    InternalError = 10,
};

constexpr std::uint32_t kMaxPathChars = 16u * 1024u;
constexpr std::uint32_t kMaxErrorChars = 4u * 1024u;
constexpr std::uint32_t kMaxSurfaceEdge = 16384u;
constexpr ProtocolVersion kModelProtocolVersion{1u, 2u};

struct LoadModelPayload final {
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    std::uint32_t pathChars = 0u;
    std::uint8_t stageOnly = 0u;
    std::uint8_t reserved[3]{};
};

struct EnvironmentPayload final {
    std::uint32_t pathChars = 0u;
    std::uint8_t explicitPath = 0u;
    std::uint8_t reserved[3]{};
};

struct ControlPayload final {
    ControlCommand command = ControlCommand::Fit;
    std::uint16_t reserved = 0u;
    // Orbit/pan/zoom retain their existing deltas. For Focus these are
    // integer-valued pixels in the worker's current remote surface; the host
    // performs display-to-remote mapping before sending the control message.
    float x = 0.0f;
    float y = 0.0f;
};

// Resize is a host-owned target request. The worker validates the bounded
// dimensions, rebuilds its own render/shared surface, and replies with a new
// SurfaceReady lease tagged with the request generation.
struct ResizePayload final {
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
};

struct ResultPayload final {
    Status status = Status::Ok;
    std::uint32_t messageChars = 0u;
};

struct SurfaceReadyPayload final {
    SurfaceDescriptor surface{};
    ResourceLease lease{};
    std::uint64_t triangleCount = 0u;
    std::uint64_t quadCount = 0u;
    std::uint64_t ngonCount = 0u;
    std::uint64_t sourceBytes = 0u;
};

static_assert(std::is_standard_layout_v<LoadModelPayload> && std::is_trivially_copyable_v<LoadModelPayload>);
static_assert(std::is_standard_layout_v<EnvironmentPayload> && std::is_trivially_copyable_v<EnvironmentPayload>);
static_assert(std::is_standard_layout_v<ControlPayload> && std::is_trivially_copyable_v<ControlPayload>);
static_assert(std::is_standard_layout_v<ResizePayload> && std::is_trivially_copyable_v<ResizePayload>);
static_assert(std::is_standard_layout_v<ResultPayload> && std::is_trivially_copyable_v<ResultPayload>);
static_assert(std::is_standard_layout_v<SurfaceReadyPayload> && std::is_trivially_copyable_v<SurfaceReadyPayload>);
static_assert(sizeof(LoadModelPayload) == 16u, "LoadModelPayload wire size changed");
static_assert(sizeof(EnvironmentPayload) == 8u, "EnvironmentPayload wire size changed");
static_assert(sizeof(ControlPayload) == 12u, "ControlPayload wire size changed");
static_assert(sizeof(ResizePayload) == 8u, "ResizePayload wire size changed");
static_assert(sizeof(ResultPayload) == 8u, "ResultPayload wire size changed");
static_assert(sizeof(SurfaceReadyPayload) == sizeof(SurfaceDescriptor) + sizeof(ResourceLease) + 32u);

constexpr fasticc::ipc::MessageType WireType(MessageType type) noexcept {
    return static_cast<fasticc::ipc::MessageType>(static_cast<std::uint16_t>(type));
}

constexpr MessageType ModelType(const fasticc::ipc::MessageHeader& header) noexcept {
    return static_cast<MessageType>(static_cast<std::uint16_t>(header.type));
}

constexpr bool IsKnownMessageType(MessageType type) noexcept {
    switch (type) {
    case MessageType::LoadModel:
    case MessageType::ActivateStagedModel:
    case MessageType::Environment:
    case MessageType::Control:
    case MessageType::ReleaseScene:
    case MessageType::Shutdown:
    case MessageType::Resize:
    case MessageType::Result:
    case MessageType::SurfaceReady:
    case MessageType::Error:
        return true;
    default:
        return false;
    }
}

inline ErrorCode ValidateHeader(const fasticc::ipc::MessageHeader& header) noexcept {
    if (header.magic != kProtocolMagic) return ErrorCode::BadMagic;
    if (header.version.major != kModelProtocolVersion.major ||
        header.version.minor != kModelProtocolVersion.minor) return ErrorCode::UnsupportedVersion;
    if (header.headerSize != sizeof(fasticc::ipc::MessageHeader)) return ErrorCode::InvalidHeader;
    if (header.payloadSize > kMaxControlPayloadBytes) return ErrorCode::OversizedControlPayload;
    if (!IsKnownMessageType(ModelType(header))) return ErrorCode::InvalidMessageType;
    return ErrorCode::None;
}

inline ErrorCode ValidateUtf16Payload(
    std::uint32_t fixedBytes,
    std::uint32_t chars,
    std::uint32_t maxChars,
    std::uint32_t payloadBytes) noexcept {
    if (chars == 0u || chars > maxChars) return ErrorCode::InvalidCount;
    const std::uint64_t stringBytes = static_cast<std::uint64_t>(chars) * sizeof(wchar_t);
    const std::uint64_t total = static_cast<std::uint64_t>(fixedBytes) + stringBytes;
    if (total > kMaxControlPayloadBytes || total != payloadBytes) return ErrorCode::InvalidCount;
    return ErrorCode::None;
}

inline ErrorCode ValidateLoadPayload(const LoadModelPayload& payload, std::uint32_t payloadBytes) noexcept {
    if (payload.width == 0u || payload.height == 0u ||
        payload.width > kMaxSurfaceEdge || payload.height > kMaxSurfaceEdge) {
        return ErrorCode::InvalidSurfaceSize;
    }
    if (payload.stageOnly > 1u) return ErrorCode::InvalidHeader;
    return ValidateUtf16Payload(sizeof(LoadModelPayload), payload.pathChars, kMaxPathChars, payloadBytes);
}

inline ErrorCode ValidateResizePayload(
    const ResizePayload& payload,
    std::uint32_t payloadBytes) noexcept {
    if (payloadBytes != sizeof(ResizePayload) || payload.width == 0u || payload.height == 0u ||
        payload.width > kMaxSurfaceEdge || payload.height > kMaxSurfaceEdge) {
        return ErrorCode::InvalidSurfaceSize;
    }
    return ErrorCode::None;
}

inline ErrorCode ValidateEnvironmentPayload(
    const EnvironmentPayload& payload,
    std::uint32_t payloadBytes) noexcept {
    if (payload.explicitPath > 1u) return ErrorCode::InvalidHeader;
    return ValidateUtf16Payload(sizeof(EnvironmentPayload), payload.pathChars, kMaxPathChars, payloadBytes);
}

inline ErrorCode ValidateControlPayload(const ControlPayload& payload, std::uint32_t payloadBytes) noexcept {
    if (payloadBytes != sizeof(ControlPayload)) return ErrorCode::InvalidCount;
    switch (payload.command) {
    case ControlCommand::Fit:
    case ControlCommand::Reset:
    case ControlCommand::ToggleEnvironment:
    case ControlCommand::ToggleWireframe:
    case ControlCommand::Orbit:
    case ControlCommand::OrbitLight:
    case ControlCommand::Pan:
    case ControlCommand::Zoom:
    case ControlCommand::Focus:
    case ControlCommand::AdjustFocalLength:
    case ControlCommand::ToggleSmoothShading:
    case ControlCommand::Roll:
    case ControlCommand::ResetRoll:
        return ErrorCode::None;
    default:
        return ErrorCode::InvalidMessageType;
    }
}

inline ErrorCode ValidateSurfacePayload(const SurfaceReadyPayload& payload, std::uint32_t payloadBytes) noexcept {
    if (payloadBytes != sizeof(SurfaceReadyPayload)) return ErrorCode::InvalidCount;
    const auto surfaceError = ValidateSurfaceDescriptor(payload.surface);
    if (surfaceError != ErrorCode::None) return surfaceError;
    const auto leaseError = ValidateLease(payload.lease);
    if (leaseError != ErrorCode::None) return leaseError;
    if (payload.surface.byteSize != payload.lease.byteSize ||
        payload.surface.handleType != payload.lease.handleType ||
        payload.surface.transport != SurfaceTransport::DxgiSharedNtHandle) {
        return ErrorCode::InvalidLease;
    }
    return ErrorCode::None;
}

} // namespace fasticc::ipc::model3d
