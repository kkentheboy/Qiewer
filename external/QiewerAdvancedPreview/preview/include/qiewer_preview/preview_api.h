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
    ToggleHdr360,
    ShapeSphere,
    ShapePlane,
    ShapeCube,
    ShapeCylinder,
    ToggleSmoothShading,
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
