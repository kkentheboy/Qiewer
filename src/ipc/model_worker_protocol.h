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
    DecodeBrowse2D = 0x0107,
    ReleaseBrowse2DResource = 0x0108,
    OptimizeModel = 0x0109,
    SwitchModelVariant = 0x010a,
    ExportOptimizedModel = 0x010b,
    SetModelMaterialPreset = 0x010c,
    Result = 0x0180,
    SurfaceReady = 0x0181,
    Error = 0x0182,
    DecodeBrowse2DReady = 0x0183,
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
constexpr ProtocolVersion kModelProtocolVersion{1u, 6u};

constexpr std::uint64_t kMaxBrowse2DPayloadBytes = 512ull * 1024ull * 1024ull;

enum class Browse2DPayloadKind : std::uint32_t {
    HdrHalfRgba = 1u,
    TextureRgba8 = 2u,
    TextureDdsEncoded = 3u,
};

struct DecodeBrowse2DPayload final {
    std::uint32_t maximumEdge = 0u;
    std::uint32_t pathChars = 0u;
    std::uint8_t bounded = 0u;
    std::uint8_t reserved[7]{};
};

struct DecodeBrowse2DReadyPayload final {
    ResourceLease lease{};
    Browse2DPayloadKind kind = Browse2DPayloadKind::HdrHalfRgba;
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    std::uint32_t sourceWidth = 0u;
    std::uint32_t sourceHeight = 0u;
    std::uint32_t dataBytes = 0u;
    std::uint8_t explicitEquirectangular = 0u;
    std::uint8_t suggestedEquirectangular = 0u;
    std::uint8_t reserved[6]{};
    wchar_t formatLabel[32]{};
};

struct ReleaseBrowse2DResourcePayload final {
    ResourceId resourceId = 0u;
    LeaseId leaseId = 0u;
};

static_assert(std::is_standard_layout_v<DecodeBrowse2DPayload> && std::is_trivially_copyable_v<DecodeBrowse2DPayload>);
static_assert(std::is_standard_layout_v<DecodeBrowse2DReadyPayload> && std::is_trivially_copyable_v<DecodeBrowse2DReadyPayload>);
static_assert(std::is_standard_layout_v<ReleaseBrowse2DResourcePayload> && std::is_trivially_copyable_v<ReleaseBrowse2DResourcePayload>);
static_assert(sizeof(DecodeBrowse2DPayload) == 16u);
static_assert(sizeof(DecodeBrowse2DReadyPayload) == 72u + 32u * sizeof(wchar_t));
static_assert(sizeof(ReleaseBrowse2DResourcePayload) == 16u);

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

struct OptimizeModelPayload final {
    // Cleanup flags bitmask:
    // bit0:enableCleanup bit1:weld bit2:cleanDegenerate bit3:unifyNormals
    // bit4:fillSmallHoles bit5:removeTinyIslands bit6:taubinSmooth
    std::uint32_t cleanupFlags = 0u;
    std::uint32_t taubinIterations = 2u;
    // Retopo flags bitmask:
    // bit0:enableRetopo bit1:useRatio bit2:preserveSharpEdges bit3:preserveBorders
    std::uint32_t retopoFlags = 0u;
    std::uint32_t targetTriangles = 30000u;
    float targetRatio = 0.15f;
    float sharpAngleDeg = 45.0f;
    // Bake flags bitmask:
    // bit0:enableBake bit1:baseColor bit2:metallicRoughness bit3:normal
    // bit4:ao bit5:opacity bit6:antiBleedNormalFilter
    std::uint32_t bakeFlags = 0u;
    std::uint32_t targetTextureSize = 0u;
    std::uint32_t edgePaddingPx = 16u;
    std::uint8_t faceType = 0u;         // 0=Triangles, 1=QuadDominant
    std::uint8_t symmetryAxis = 0u;     // 0=None, 1=X, 2=Y, 3=Z
    std::uint8_t symmetryCenter = 0u;   // 0=BoundsCenter, 1=WorldOrigin
    std::uint8_t uvStrategy = 0u;       // 0=RebuildAndBake, 1=PreserveOriginalUv
    std::uint8_t reserved[8]{};
};

struct SwitchModelVariantPayload final {
    std::uint8_t variant = 0u; // 0=Original, 1=Optimized
    std::uint8_t reserved[3]{};
};

struct ModelMaterialPresetPayload final {
    std::uint8_t preset = 0u; // ModelMaterialPreset, Gray through Clay.
    std::uint8_t reserved[3]{};
};

struct ExportOptimizedModelPayload final {
    std::uint32_t pathChars = 0u;
    std::uint8_t format = 0u; // 0=Auto, 1=Glb, 2=Stl, 3=Obj
    std::uint8_t reserved[3]{};
};

struct SurfaceReadyPayload final {
    SurfaceDescriptor surface{};
    ResourceLease lease{};
    std::uint64_t triangleCount = 0u;
    std::uint64_t quadCount = 0u;
    std::uint64_t ngonCount = 0u;
    std::uint64_t sourceBytes = 0u;
    // v1.5 texture & optimization metadata
    std::uint64_t originalTriangleCount = 0u;
    std::uint32_t maxTextureEdge = 0u;
    std::uint32_t materialCount = 0u;
    std::uint32_t uvChartCount = 0u;
    std::uint32_t bakedTextureEdge = 0u;
    std::uint8_t hasAnyTexture = 0u;
    std::uint8_t textureChannelMask = 0u;
    std::uint8_t hasAlphaMaterial = 0u;
    std::uint8_t activeVariant = 0u;        // 0=Original, 1=Optimized
    std::uint8_t hasOptimizedVariant = 0u;
    std::uint8_t skippedUvAndBake = 0u;
    std::uint8_t hasOriginalMaterial = 0u;
    std::uint8_t materialPreset = 0u;
};

static_assert(std::is_standard_layout_v<LoadModelPayload> && std::is_trivially_copyable_v<LoadModelPayload>);
static_assert(std::is_standard_layout_v<EnvironmentPayload> && std::is_trivially_copyable_v<EnvironmentPayload>);
static_assert(std::is_standard_layout_v<ControlPayload> && std::is_trivially_copyable_v<ControlPayload>);
static_assert(std::is_standard_layout_v<ResizePayload> && std::is_trivially_copyable_v<ResizePayload>);
static_assert(std::is_standard_layout_v<ResultPayload> && std::is_trivially_copyable_v<ResultPayload>);
static_assert(std::is_standard_layout_v<OptimizeModelPayload> && std::is_trivially_copyable_v<OptimizeModelPayload>);
static_assert(std::is_standard_layout_v<SwitchModelVariantPayload> && std::is_trivially_copyable_v<SwitchModelVariantPayload>);
static_assert(std::is_standard_layout_v<ExportOptimizedModelPayload> && std::is_trivially_copyable_v<ExportOptimizedModelPayload>);
static_assert(std::is_standard_layout_v<SurfaceReadyPayload> && std::is_trivially_copyable_v<SurfaceReadyPayload>);
static_assert(sizeof(LoadModelPayload) == 16u, "LoadModelPayload wire size changed");
static_assert(sizeof(EnvironmentPayload) == 8u, "EnvironmentPayload wire size changed");
static_assert(sizeof(ControlPayload) == 12u, "ControlPayload wire size changed");
static_assert(sizeof(ResizePayload) == 8u, "ResizePayload wire size changed");
static_assert(sizeof(ResultPayload) == 8u, "ResultPayload wire size changed");
static_assert(sizeof(OptimizeModelPayload) == 48u, "OptimizeModelPayload wire size changed");
static_assert(sizeof(SwitchModelVariantPayload) == 4u, "SwitchModelVariantPayload wire size changed");
static_assert(sizeof(ExportOptimizedModelPayload) == 8u, "ExportOptimizedModelPayload wire size changed");
static_assert(sizeof(SurfaceReadyPayload) == sizeof(SurfaceDescriptor) + sizeof(ResourceLease) + 64u);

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
    case MessageType::DecodeBrowse2D:
    case MessageType::ReleaseBrowse2DResource:
    case MessageType::OptimizeModel:
    case MessageType::SwitchModelVariant:
    case MessageType::ExportOptimizedModel:
    case MessageType::SetModelMaterialPreset:
    case MessageType::Result:
    case MessageType::SurfaceReady:
    case MessageType::Error:
    case MessageType::DecodeBrowse2DReady:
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
    if (payload.hasAnyTexture > 1u || payload.hasAlphaMaterial > 1u ||
        payload.activeVariant > 1u || payload.hasOptimizedVariant > 1u ||
        payload.skippedUvAndBake > 1u || payload.hasOriginalMaterial > 1u ||
        payload.materialPreset > 6u ||
        (payload.materialPreset == 2u && payload.hasOriginalMaterial == 0u)) {
        return ErrorCode::InvalidHeader;
    }
    return ErrorCode::None;
}

inline ErrorCode ValidateOptimizePayload(
    const OptimizeModelPayload& payload,
    std::uint32_t payloadBytes) noexcept {
    if (payloadBytes != sizeof(OptimizeModelPayload)) return ErrorCode::InvalidCount;
    if (payload.faceType > 1u || payload.symmetryAxis > 3u ||
        payload.symmetryCenter > 1u || payload.uvStrategy > 1u) {
        return ErrorCode::InvalidHeader;
    }
    if (payload.targetTextureSize > 4096u || payload.edgePaddingPx > 64u || payload.taubinIterations > 16u) {
        return ErrorCode::InvalidSurfaceSize;
    }
    return ErrorCode::None;
}

inline ErrorCode ValidateSwitchVariantPayload(
    const SwitchModelVariantPayload& payload,
    std::uint32_t payloadBytes) noexcept {
    if (payloadBytes != sizeof(SwitchModelVariantPayload)) return ErrorCode::InvalidCount;
    if (payload.variant > 1u) return ErrorCode::InvalidHeader;
    return ErrorCode::None;
}

inline ErrorCode ValidateExportOptimizedPayload(
    const ExportOptimizedModelPayload& payload,
    std::uint32_t payloadBytes) noexcept {
    if (payload.format > 3u) return ErrorCode::InvalidHeader;
    return ValidateUtf16Payload(sizeof(ExportOptimizedModelPayload), payload.pathChars, kMaxPathChars, payloadBytes);
}

inline ErrorCode ValidateDecodeBrowse2DPayload(
    const DecodeBrowse2DPayload& payload,
    std::uint32_t payloadBytes) noexcept {
    if (payload.bounded > 1u) return ErrorCode::InvalidHeader;
    return ValidateUtf16Payload(sizeof(DecodeBrowse2DPayload), payload.pathChars, kMaxPathChars, payloadBytes);
}

inline ErrorCode ValidateDecodeBrowse2DReadyPayload(
    const DecodeBrowse2DReadyPayload& payload,
    std::uint32_t payloadBytes) noexcept {
    if (payloadBytes != sizeof(DecodeBrowse2DReadyPayload)) return ErrorCode::InvalidCount;
    const auto leaseError = ValidateLease(payload.lease);
    if (leaseError != ErrorCode::None) return leaseError;
    if (payload.lease.handleType != HandleType::Win32FileMapping) return ErrorCode::InvalidHandleType;
    if (payload.width == 0u || payload.height == 0u || payload.dataBytes == 0u ||
        payload.explicitEquirectangular > 1u || payload.suggestedEquirectangular > 1u ||
        static_cast<std::uint64_t>(payload.dataBytes) > payload.lease.byteSize ||
        payload.lease.byteSize > kMaxBrowse2DPayloadBytes) {
        return ErrorCode::InvalidSurfaceSize;
    }
    const std::uint64_t pixelCount =
        static_cast<std::uint64_t>(payload.width) * static_cast<std::uint64_t>(payload.height);
    if (pixelCount == 0u || pixelCount > (kMaxBrowse2DPayloadBytes / 4ull)) {
        return ErrorCode::InvalidSurfaceSize;
    }
    switch (payload.kind) {
    case Browse2DPayloadKind::HdrHalfRgba:
        return pixelCount * 4ull * sizeof(std::uint16_t) == payload.dataBytes
            ? ErrorCode::None
            : ErrorCode::SurfaceByteRangeOverflow;
    case Browse2DPayloadKind::TextureRgba8:
        return pixelCount * 4ull == payload.dataBytes
            ? ErrorCode::None
            : ErrorCode::SurfaceByteRangeOverflow;
    case Browse2DPayloadKind::TextureDdsEncoded:
        return ErrorCode::None;
    default:
        return ErrorCode::InvalidPixelFormat;
    }
}

} // namespace fasticc::ipc::model3d
