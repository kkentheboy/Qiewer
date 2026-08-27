#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace qiewer::preview::pbr {

enum class Map : std::uint32_t {
    None      = 0u,
    Height    = 1u << 0u,
    Normal    = 1u << 1u,
    Roughness = 1u << 2u,
    Metallic  = 1u << 3u,
    Ao        = 1u << 4u,
    Diffuse   = 1u << 5u,
};

constexpr Map operator|(Map a, Map b) noexcept {
    return static_cast<Map>(static_cast<std::uint32_t>(a) | static_cast<std::uint32_t>(b));
}
constexpr Map operator&(Map a, Map b) noexcept {
    return static_cast<Map>(static_cast<std::uint32_t>(a) & static_cast<std::uint32_t>(b));
}
constexpr Map& operator|=(Map& a, Map b) noexcept {
    a = a | b;
    return a;
}
constexpr bool Any(Map value) noexcept {
    return static_cast<std::uint32_t>(value) != 0u;
}
constexpr Map AllMaps() noexcept {
    return Map::Diffuse | Map::Height | Map::Normal | Map::Roughness | Map::Metallic | Map::Ao;
}

enum class NormalFilter : std::uint8_t {
    Sobel,
    Simple,
};

enum class Preset : std::uint8_t {
    Default,
    Rock,
    Organic,
    Metal,
    Ground,
    Smooth,
};

struct Rgba8View {
    const std::uint8_t* pixels = nullptr;
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    std::size_t strideBytes = 0u;

    bool Valid() const noexcept {
        return pixels && width > 0u && height > 0u && strideBytes >= static_cast<std::size_t>(width) * 4u;
    }
};

struct Gray8Image {
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    std::vector<std::uint8_t> pixels;
    // Uniform scalar maps (notably default Metallic=0) can remain 1x1 on GPU.
    bool uniform = false;
    std::uint8_t uniformValue = 0u;

    bool Empty() const noexcept { return !uniform && pixels.empty(); }
};

struct Rgba8Image {
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    std::vector<std::uint8_t> pixels;

    bool Empty() const noexcept { return pixels.empty(); }
};

struct Params {
    // Original tool's pre-processing chain. Order is Seamless -> Delight -> maps.
    bool seamlessEnabled = false;
    float seamlessBlendPercent = 15.0f; // UI-compatible 5..40; internally clamped.

    bool delightEnabled = false;
    std::uint32_t delightRadius = 60u;
    float delightShadowStrength = 0.8f;    // 0..1
    float delightHighlightStrength = 0.5f; // 0..1
    float delightSharpen = 0.3f;           // 0..2

    // Height.
    float heightContrast = 1.0f;
    float heightBrightness = 0.0f; // normalized -1..1; source UI raw value maps as value/255
    bool heightInvert = false;

    // Tangent-space normal. Unlike the first PR draft, Normal is inferred from
    // processed Diffuse luminance so Height controls do not silently alter it.
    float normalStrength = 1.0f;
    NormalFilter normalFilter = NormalFilter::Sobel;
    bool normalSharpen = false;
    bool invertNormalX = false;
    bool invertNormalY = false;

    // Roughness keeps the source tool's inverse-luma + level behavior, with an
    // optional extra local-detail term. Presets use the legacy level semantics.
    float roughnessBias = 0.0f;    // normalized -1..1; source UI raw level maps as level/255
    float roughnessDetail = 0.0f;  // 0 reproduces the source behavior
    bool roughnessInvertLuma = true;

    // Metallic inference remains opt-in. If disabled, result is uniform 0.
    bool inferMetallic = false;
    float metallicThreshold = 0.50f;
    float metallicTransition = 0.10f;

    // AO uses actual radius/power controls (the source UI exposed them but its
    // implementation ignored both). Strength retains the improved cavity model.
    std::uint32_t aoRadius = 4u;
    float aoStrength = 1.0f;
    float aoPower = 1.0f;
};

struct Result {
    Rgba8Image diffuse;
    Gray8Image height;
    Rgba8Image normal;
    Gray8Image roughness;
    Gray8Image metallic;
    Gray8Image ao;
};

using CancelFn = std::function<bool()>;

Params DefaultParams() noexcept;
Params ParamsForPreset(Preset preset) noexcept;

// Thread-neutral and host-neutral. The caller owns scheduling/generation IDs.
// Only requested outputs are retained, but the full pre-processing chain is
// applied before map generation. Existing authored maps should still win in the
// AdvancedPreview material resolver; use this only for requested/missing maps.
bool Generate(
    const Rgba8View& baseColor,
    Map requested,
    const Params& params,
    Result& out,
    const CancelFn& cancelled = {});

} // namespace qiewer::preview::pbr
