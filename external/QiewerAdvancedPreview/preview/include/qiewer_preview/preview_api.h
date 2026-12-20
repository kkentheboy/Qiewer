#pragma once

#include <cstdint>
#include <string>

namespace qiewer::preview {

using NativeSurfaceHandle = void*; // HWND on Windows; owned by the host, never by PreviewCore.

enum class PreviewCapability : std::uint32_t {
    None        = 0u,
    Model3D     = 1u << 0u,
    Hdr360      = 1u << 1u,
    PbrMaterial = 1u << 2u,
};

constexpr PreviewCapability operator|(PreviewCapability a, PreviewCapability b) noexcept {
    return static_cast<PreviewCapability>(static_cast<std::uint32_t>(a) | static_cast<std::uint32_t>(b));
}
constexpr PreviewCapability operator&(PreviewCapability a, PreviewCapability b) noexcept {
    return static_cast<PreviewCapability>(static_cast<std::uint32_t>(a) & static_cast<std::uint32_t>(b));
}
constexpr PreviewCapability& operator|=(PreviewCapability& a, PreviewCapability b) noexcept {
    a = a | b; return a;
}
constexpr bool HasCapability(PreviewCapability value, PreviewCapability flag) noexcept {
    return (static_cast<std::uint32_t>(value) & static_cast<std::uint32_t>(flag)) != 0u;
}

enum class PreviewSourceKind : std::uint8_t {
    Unknown,
    HostRaster,     // Existing Qiewer image decoder remains authoritative.
    PreviewHdr2D,   // EXR / HDR / PIC through the float preview path.
    PreviewTexture2D, // TGA / DDS through the preview texture path.
    ModelAsset,     // Standalone model document; a lightweight placeholder may stage only its explicit open.
};

enum class BrowseLoadPolicy : std::uint8_t {
    HostRaster,
    DeferredPreview2D,
    PlaceholderOnly,
    Unsupported,
};

enum class AdvancedPreviewMode : std::uint8_t {
    None,
    Model3D,
    Hdr360,
    PbrMaterial,
};

enum class PreviewShape : std::uint8_t {
    Sphere = 1,
    Plane = 2,
    Cube = 3,
    Cylinder = 4,
};

// Interactive Model3D-only shading override. Presets affect presentation and
// leave the imported model and its source materials unchanged.
enum class ModelMaterialPreset : std::uint8_t {
    Gray = 0,
    White = 1,
    Original = 2,
    Gold = 3,
    Silver = 4,
    Skin = 5,
    Clay = 6,
};

struct ModelMaterialPresetParameters final {
    float red = 0.0f;
    float green = 0.0f;
    float blue = 0.0f;
    float metallic = 0.0f;
    float roughness = 0.0f;
    float subsurface = 0.0f;
};

constexpr bool IsValidModelMaterialPreset(ModelMaterialPreset preset) noexcept {
    return static_cast<std::uint8_t>(preset) <= static_cast<std::uint8_t>(ModelMaterialPreset::Clay);
}

constexpr ModelMaterialPreset DefaultModelMaterialPreset(bool hasOriginalTexture) noexcept {
    return hasOriginalTexture ? ModelMaterialPreset::Original : ModelMaterialPreset::Gray;
}

constexpr ModelMaterialPreset EffectiveModelMaterialPreset(
    ModelMaterialPreset preferred, bool hasOriginalMaterial) noexcept {
    if (!IsValidModelMaterialPreset(preferred)) return ModelMaterialPreset::Gray;
    return preferred == ModelMaterialPreset::Original && !hasOriginalMaterial
        ? ModelMaterialPreset::Gray : preferred;
}

constexpr ModelMaterialPresetParameters ModelMaterialParameters(ModelMaterialPreset preset) noexcept {
    switch (preset) {
    case ModelMaterialPreset::White: return {0.82f, 0.82f, 0.82f, 0.0f, 0.68f, 0.0f};
    case ModelMaterialPreset::Gold: return {0.78f, 0.47f, 0.16f, 1.0f, 0.24f, 0.0f};
    case ModelMaterialPreset::Silver: return {0.73f, 0.76f, 0.81f, 1.0f, 0.11f, 0.0f};
    case ModelMaterialPreset::Skin: return {0.72f, 0.42f, 0.32f, 0.0f, 0.48f, 0.85f};
    // Dark, low-saturation red clay with a broad, soft dielectric highlight (scene-linear RGB).
    case ModelMaterialPreset::Clay: return {0.11f, 0.036f, 0.032f, 0.0f, 0.40f, 0.0f};
    case ModelMaterialPreset::Gray: return {0.52f, 0.54f, 0.57f, 0.0f, 0.78f, 0.0f};
    case ModelMaterialPreset::Original:
    default: return {0.78f, 0.78f, 0.80f, 0.0f, 0.55f, 0.0f};
    }
}

// Interactive Model3D-only normal/shading mode. Original keeps imported geometry
// unchanged; Flat/Smooth/Angle recompute normals/tangents from source topology.
enum class ModelShadingMode : std::uint8_t {
    Original = 0,
    Flat = 1,
    Smooth = 2,
    Angle = 3,
};

inline constexpr std::uint16_t kDefaultModelShadingAngleDeg = 30u;
inline constexpr std::uint16_t kMaxModelShadingAngleDeg = 180u;

constexpr bool IsValidModelShadingMode(ModelShadingMode mode) noexcept {
    return static_cast<std::uint8_t>(mode) <= static_cast<std::uint8_t>(ModelShadingMode::Angle);
}

constexpr bool IsValidModelShadingAngle(std::uint16_t deg) noexcept {
    return deg <= kMaxModelShadingAngleDeg;
}

enum class ModelEnvironmentPreset : std::uint8_t {
    Default = 0, // Neutral monochrome studio background (no HDRI).
    BlueSky = 1, // Procedural blue sky equirectangular HDRI.
    Sunset = 2,  // Procedural sunset equirectangular HDRI.
    Custom = 3,  // External or nearby HDR/EXR file.
};

constexpr bool IsValidModelEnvironmentPreset(ModelEnvironmentPreset preset) noexcept {
    return static_cast<std::uint8_t>(preset) <= static_cast<std::uint8_t>(ModelEnvironmentPreset::Custom);
}

enum class PreviewToolbarProfile : std::uint8_t {
    None,
    Model,
    Hdr360,
    Pbr,
};

enum class PreviewCommand : std::uint8_t {
    Exit,
    Open,
    Fit,
    Reset,
    ToggleEnvironment,
    ToggleWireframe,
    ToggleXRay,
    ToggleHdr360,
    ShapeSphere,
    ShapePlane,
    ShapeCube,
    ShapeCylinder,
};

struct ExtensionProbeResult {
    PreviewSourceKind sourceKind = PreviewSourceKind::Unknown;
    BrowseLoadPolicy browsePolicy = BrowseLoadPolicy::Unsupported;
    PreviewCapability potentialCapabilities = PreviewCapability::None;
    bool browseable = false;
    bool hostRaster = false;
    bool heavyOnBrowse = false;
    std::wstring formatLabel;
};

struct PreviewProbeResult {
    PreviewSourceKind sourceKind = PreviewSourceKind::Unknown;
    BrowseLoadPolicy browsePolicy = BrowseLoadPolicy::Unsupported;
    PreviewCapability capabilities = PreviewCapability::None;
    std::wstring path;
    std::wstring formatLabel;
    std::wstring pbrSetName;
    int width = 0;
    int height = 0;
    bool explicitEnvironment = false;
    bool suggestedEnvironment = false;
    bool multiLayerChannels = false;
    bool valid = false;
};

struct PreviewButtonState {
    bool visible = true;
    bool enabled = false;
    AdvancedPreviewMode preferredMode = AdvancedPreviewMode::None;
    std::wstring tooltip;
};

struct PreviewToolbarAction {
    PreviewCommand command = PreviewCommand::Exit;
    const wchar_t* text = L"";
    const wchar_t* tooltip = L"";
};

} // namespace qiewer::preview
