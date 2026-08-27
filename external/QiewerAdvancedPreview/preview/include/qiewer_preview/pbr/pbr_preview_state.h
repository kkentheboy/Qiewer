#pragma once

#include <qiewer_preview/preview_api.h>

#include <cstdint>

namespace qiewer::preview::pbr {

using PreviewShape = qiewer::preview::PreviewShape;

enum class ViewMode : std::uint8_t {
    Pbr,
    Diffuse,
    Normal,
    Roughness,
    Ao,
    Metallic,
    Height,
};

enum class BackgroundMode : std::uint8_t {
    Dark,
    Light,
    Checker,
    CustomColor,
};

struct PreviewState {
    PreviewShape shape = PreviewShape::Sphere;
    ViewMode viewMode = ViewMode::Pbr;

    float uvTiling = 2.0f;          // source tool sets 2x after image load
    float displacementScale = 0.0f; // 0..0.5 in the source UI
    float scalarMetallic = 0.0f;    // used only when no metallic map is active

    float lightRotationDeg = 45.0f;
    float lightIntensity = 1.5f;
    float hdrRotationDeg = 0.0f;     // source UI exposed this but did not wire it
    float environmentIntensity = 1.0f;
    bool showEnvironmentBackground = false;

    BackgroundMode background = BackgroundMode::Dark;
    std::uint32_t customBackgroundRgb = 0x000000u;
};

inline PreviewState DefaultPreviewState() noexcept { return PreviewState{}; }

// Renderer/host contract: the AdvancedPreview PR owns D3D11 objects and applies
// this state. Keeping it as plain data prevents this module from depending on the
// current renderer implementation while preserving every source-tool control.
struct PreviewRendererSink {
    virtual ~PreviewRendererSink() = default;
    virtual void ApplyPbrPreviewState(const PreviewState& state) = 0;
};

} // namespace qiewer::preview::pbr
