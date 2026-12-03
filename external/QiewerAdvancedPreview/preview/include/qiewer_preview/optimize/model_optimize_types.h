#pragma once

#include <qiewer_preview/preview_asset.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace qiewer::preview::optimize {

enum TextureChannelMask : std::uint8_t {
    kTexChannelNone      = 0u,
    kTexChannelBaseColor = 1u << 0u,
    kTexChannelNormal    = 1u << 1u,
    kTexChannelRoughness = 1u << 2u,
    kTexChannelMetallic  = 1u << 3u,
    kTexChannelAo        = 1u << 4u,
    kTexChannelOpacity   = 1u << 5u,
    kTexChannelHeight    = 1u << 6u,
};

struct ModelTextureSummary final {
    std::uint8_t hasAnyTexture = 0u;
    std::uint8_t channelMask = 0u;
    std::uint8_t hasAlphaMaterial = 0u;
    std::uint8_t reserved = 0u;
    std::uint32_t materialCount = 0u;
    std::uint32_t maxTextureEdge = 0u;

    bool HasChannel(std::uint8_t bit) const noexcept { return (channelMask & bit) != 0u; }
};

enum class OptimizeFaceType : std::uint8_t {
    Triangles = 0u,
    QuadDominant = 1u,
};

enum class OptimizeSymmetryAxis : std::uint8_t {
    None = 0u,
    X = 1u,
    Y = 2u,
    Z = 3u,
};

enum class OptimizeSymmetryCenter : std::uint8_t {
    BoundsCenter = 0u,
    WorldOrigin = 1u,
};

enum class OptimizeUvStrategy : std::uint8_t {
    RebuildAndBake = 0u,      // Clean xatlas UV unwrap + pure unlit multi-channel texture transfer
    PreserveOriginalUv = 1u,  // Attribute-aware decimation keeping original UVs & textures untouched
};

enum class ModelExportFormat : std::uint8_t {
    Auto = 0u,
    Glb = 1u,
    Stl = 2u,
    Obj = 3u,
};

enum class ModelOptimizeStage : std::uint8_t {
    Cleanup = 0u,
    Retopo = 1u,
    UvUnwrap = 2u,
    TextureBake = 3u,
    Finalize = 4u,
};

struct ModelOptimizeOptions final {
    // Section 1: Mesh Cleanup
    bool enableCleanup = true;
    bool weldVertices = true;
    bool cleanDegenerate = true;
    bool unifyNormals = true;
    bool fillSmallHoles = false;
    bool removeTinyIslands = false;
    bool taubinSmooth = false;
    std::uint32_t taubinIterations = 2u;

    // Section 2: Retopology / Decimation
    bool enableRetopo = true;
    OptimizeFaceType faceType = OptimizeFaceType::Triangles;
    bool useRatio = false;
    std::uint32_t targetTriangles = 30000u;
    float targetRatio = 0.15f; // [0.01, 1.0]
    OptimizeSymmetryAxis symmetryAxis = OptimizeSymmetryAxis::None;
    OptimizeSymmetryCenter symmetryCenter = OptimizeSymmetryCenter::BoundsCenter;
    bool preserveSharpEdges = true;
    float sharpAngleDeg = 45.0f;
    bool preserveBorders = true;

    // Section 3: UV & Unlit Texture Baking (auto-skipped when !hasAnyTexture)
    bool enableBake = true;
    OptimizeUvStrategy uvStrategy = OptimizeUvStrategy::RebuildAndBake;
    std::uint32_t targetTextureSize = 0u; // 0 = follow source (clamped 512..4096)
    bool bakeBaseColor = true;
    bool bakeMetallicRoughness = true;
    bool bakeNormal = true;
    bool bakeAo = true;
    bool bakeOpacity = true;
    std::uint32_t edgePaddingPx = 16u;
    bool antiBleedNormalFilter = true;
};

struct ModelOptimizeStats final {
    std::uint64_t inputVertices = 0u;
    std::uint64_t inputTriangles = 0u;
    std::uint64_t outputVertices = 0u;
    std::uint64_t outputTriangles = 0u;
    std::uint64_t outputQuads = 0u;
    std::uint64_t weldedVertices = 0u;
    std::uint64_t removedDegenerateTriangles = 0u;
    std::uint64_t filledHoleTriangles = 0u;
    std::uint64_t removedIslandTriangles = 0u;
    std::uint32_t uvChartCount = 0u;
    std::uint32_t bakedTextureWidth = 0u;
    std::uint32_t bakedTextureHeight = 0u;
    std::uint64_t elapsedMs = 0u;
    bool skippedUvAndBake = false;
    bool usedSymmetry = false;
    bool usedQuadDominant = false;
};

struct OptimizedModelResult final {
    std::shared_ptr<ModelData> model;
    // Optional native polygon topology retained for Quad-Dominant OBJ export
    // and quad wireframe diagnostics. Each index refers to model->vertices.
    std::vector<std::array<std::uint32_t, 4>> quadFaces;
    std::vector<std::array<std::uint32_t, 3>> triFaces;
    // Optional render-vertex -> coincident topological representative mapping.
    // Derived only from explicit shading/UV splits; never from proximity welding.
    std::vector<std::uint32_t> topologyVertexRepresentatives;
    ModelTextureSummary textureSummary{};
    ModelOptimizeStats stats{};
};

using OptimizeCancelFn = std::function<bool()>;
using OptimizeProgressFn = std::function<void(ModelOptimizeStage stage, float progress01, const wchar_t* label)>;

inline ModelTextureSummary AnalyzeModelTextures(const ModelData& model) noexcept {
    ModelTextureSummary summary{};
    summary.materialCount = static_cast<std::uint32_t>(model.materials.size());

    auto inspectTex = [&](const TextureImagePtr& tex, std::uint8_t bit) {
        if (!tex || tex->empty()) return;
        summary.hasAnyTexture = 1u;
        summary.channelMask = static_cast<std::uint8_t>(summary.channelMask | bit);
        const std::uint32_t edge = static_cast<std::uint32_t>(
            tex->width > tex->height ? tex->width : tex->height);
        if (edge > summary.maxTextureEdge) summary.maxTextureEdge = edge;
    };

    for (const auto& mat : model.materials) {
        if (mat.alphaMode != AlphaMode::Opaque) {
            summary.hasAlphaMaterial = 1u;
        }
        inspectTex(mat.baseColorTexture, kTexChannelBaseColor);
        inspectTex(mat.normalTexture, kTexChannelNormal);
        inspectTex(mat.roughnessTexture, kTexChannelRoughness);
        inspectTex(mat.metallicTexture, kTexChannelMetallic);
        inspectTex(mat.aoTexture, kTexChannelAo);
        inspectTex(mat.opacityTexture, kTexChannelOpacity);
        inspectTex(mat.heightTexture, kTexChannelHeight);
    }
    return summary;
}

inline std::uint32_t RoundNiceFaceCount(double raw) noexcept {
    if (raw <= 100.0) return 100u;
    double step = 50.0;
    if (raw >= 200000.0) step = 10000.0;
    else if (raw >= 50000.0) step = 5000.0;
    else if (raw >= 10000.0) step = 1000.0;
    else if (raw >= 2000.0) step = 500.0;
    else if (raw > 500.0) step = 100.0;
    const double rounded = std::round(raw / step) * step;
    return static_cast<std::uint32_t>(std::clamp(rounded, 100.0, 2000000.0));
}

struct RetopoTargetPlan final {
    std::uint32_t minTarget = 100u;
    std::uint32_t maxTarget = 1000u;
    std::uint32_t presetLow = 500u;
    std::uint32_t presetBalanced = 1000u;
    std::uint32_t presetHigh = 1000u;
    std::uint32_t safeBakeMin = 0u;
    std::uint32_t cautionFloor = 0u;
};

inline RetopoTargetPlan BuildRetopoTargetPlan(
    std::uint64_t sourceTriangles,
    bool hasTextures) noexcept {
    const std::uint64_t orig = std::clamp<std::uint64_t>(
        sourceTriangles > 0u ? sourceTriangles : 30000u, 100u, 2'000'000u);
    RetopoTargetPlan plan{};
    plan.maxTarget = static_cast<std::uint32_t>(orig);

    const double rawMin = std::clamp(static_cast<double>(orig) * 0.01, 100.0, 2000.0);
    plan.minTarget = std::min(RoundNiceFaceCount(rawMin), plan.maxTarget);

    double rLow = 0.25;
    double rBal = 0.50;
    double rHigh = 0.75;
    if (orig >= 300000u) {
        rLow = 0.04; rBal = 0.10; rHigh = 0.25;
    } else if (orig >= 100000u) {
        rLow = 0.08; rBal = 0.20; rHigh = 0.45;
    } else if (orig >= 30000u) {
        rLow = 0.12; rBal = 0.30; rHigh = 0.55;
    } else if (orig >= 8000u) {
        rLow = 0.15; rBal = 0.35; rHigh = 0.60;
    }

    auto clampPreset = [&](double raw) noexcept -> std::uint32_t {
        return std::clamp(RoundNiceFaceCount(raw), plan.minTarget, plan.maxTarget);
    };

    plan.presetLow = clampPreset(static_cast<double>(orig) * rLow);
    plan.presetBalanced = clampPreset(static_cast<double>(orig) * rBal);
    plan.presetHigh = clampPreset(static_cast<double>(orig) * rHigh);

    if (orig >= 400u) {
        const std::uint32_t step = orig >= 10000u ? 1000u : 100u;
        if (plan.presetBalanced <= plan.presetLow) {
            plan.presetBalanced = std::min(plan.maxTarget, plan.presetLow + step);
        }
        if (plan.presetHigh <= plan.presetBalanced) {
            plan.presetHigh = std::min(plan.maxTarget, plan.presetBalanced + step);
        }
        if (plan.presetLow >= plan.presetBalanced && plan.presetBalanced > plan.minTarget) {
            plan.presetLow = std::max(plan.minTarget, plan.presetBalanced > step ? plan.presetBalanced - step : plan.minTarget);
        }
    } else {
        plan.presetBalanced = std::max(plan.presetLow, plan.presetBalanced);
        plan.presetHigh = std::max(plan.presetBalanced, plan.presetHigh);
    }

    if (hasTextures) {
        const double rawSafe = std::clamp(static_cast<double>(orig) * 0.03, 1500.0, 15000.0);
        const std::uint32_t cap = static_cast<std::uint32_t>(std::max<double>(100.0, static_cast<double>(orig) * 0.40));
        plan.safeBakeMin = std::clamp(std::min(cap, RoundNiceFaceCount(rawSafe)), plan.minTarget, plan.presetBalanced);
        plan.cautionFloor = std::clamp(
            RoundNiceFaceCount(static_cast<double>(plan.safeBakeMin) * 1.4),
            plan.safeBakeMin,
            plan.presetBalanced);
    } else {
        plan.safeBakeMin = 0u;
        const double rawGeomCaution = std::clamp(static_cast<double>(orig) * 0.015, 300.0, 5000.0);
        const std::uint32_t cap = static_cast<std::uint32_t>(std::max<double>(100.0, static_cast<double>(orig) * 0.20));
        plan.cautionFloor = std::clamp(
            std::min(cap, RoundNiceFaceCount(rawGeomCaution)),
            plan.minTarget,
            plan.presetLow);
    }
    return plan;
}

enum class RetopoGuidanceLevel : std::uint8_t {
    Optimal = 0u,
    HighDetail = 1u,
    Caution = 2u,
    BakeRisk = 3u,
};

struct RetopoGuidance final {
    RetopoGuidanceLevel level = RetopoGuidanceLevel::Optimal;
    std::uint32_t effectiveTargetTris = 0u;
    std::uint32_t suggestedMinTris = 0u;
    float retainedRatio = 0.0f;
};

inline RetopoGuidance EvaluateRetopoGuidance(
    std::uint64_t sourceTriangles,
    const ModelOptimizeOptions& opt,
    bool hasTextures) noexcept {
    const std::uint64_t orig = std::clamp<std::uint64_t>(
        sourceTriangles > 0u ? sourceTriangles : 30000u, 100u, 2'000'000u);
    const RetopoTargetPlan plan = BuildRetopoTargetPlan(orig, hasTextures);

    RetopoGuidance out{};
    if (opt.useRatio) {
        const double ratio = std::clamp(static_cast<double>(opt.targetRatio), 0.01, 1.0);
        out.effectiveTargetTris = static_cast<std::uint32_t>(
            std::clamp(std::round(static_cast<double>(orig) * ratio), 100.0, static_cast<double>(orig)));
    } else {
        out.effectiveTargetTris = std::clamp(opt.targetTriangles, plan.minTarget, plan.maxTarget);
    }
    out.retainedRatio = static_cast<float>(out.effectiveTargetTris) / static_cast<float>(orig);

    const bool bakingActive = hasTextures && opt.enableBake &&
        (opt.uvStrategy == OptimizeUvStrategy::RebuildAndBake);

    if (bakingActive) {
        if (out.effectiveTargetTris < plan.safeBakeMin && orig > plan.safeBakeMin) {
            out.level = RetopoGuidanceLevel::BakeRisk;
            out.suggestedMinTris = plan.safeBakeMin;
            return out;
        }
        if (out.effectiveTargetTris < plan.cautionFloor && orig > plan.cautionFloor) {
            out.level = RetopoGuidanceLevel::Caution;
            out.suggestedMinTris = plan.cautionFloor;
            return out;
        }
    } else if (out.effectiveTargetTris < plan.cautionFloor && orig > plan.cautionFloor) {
        out.level = RetopoGuidanceLevel::Caution;
        out.suggestedMinTris = plan.cautionFloor;
        return out;
    }

    out.level = (out.retainedRatio > 0.55f)
        ? RetopoGuidanceLevel::HighDetail
        : RetopoGuidanceLevel::Optimal;
    out.suggestedMinTris = plan.presetBalanced;
    return out;
}

inline ModelOptimizeOptions DefaultModelOptimizeOptions(
    std::uint64_t sourceTriangles,
    const ModelTextureSummary& summary) noexcept {
    ModelOptimizeOptions opt{};
    opt.fillSmallHoles = (summary.hasAlphaMaterial == 0u);
    const RetopoTargetPlan plan = BuildRetopoTargetPlan(sourceTriangles, summary.hasAnyTexture != 0u);
    opt.targetTriangles = plan.presetBalanced;
    const std::uint64_t denom = sourceTriangles > 0u ? sourceTriangles : 30000u;
    opt.targetRatio = std::clamp(
        static_cast<float>(plan.presetBalanced) / static_cast<float>(denom),
        0.05f,
        0.60f);
    opt.enableBake = (summary.hasAnyTexture != 0u);
    opt.bakeBaseColor = summary.HasChannel(kTexChannelBaseColor);
    opt.bakeMetallicRoughness =
        summary.HasChannel(kTexChannelRoughness) || summary.HasChannel(kTexChannelMetallic);
    opt.bakeNormal = (summary.hasAnyTexture != 0u);
    opt.bakeAo = summary.HasChannel(kTexChannelAo);
    opt.bakeOpacity = summary.HasChannel(kTexChannelOpacity);
    return opt;
}

} // namespace qiewer::preview::optimize
