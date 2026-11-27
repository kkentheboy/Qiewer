#pragma once

#include <qiewer_preview/optimize/model_optimize_types.h>

#include <string>

namespace qiewer::preview::optimize::detail {

// Pure unlit 3D-space texture transfer & tangent-space normal baking.
// Never applies any scene lights, shading, or tone mapping:
// - BaseColor transfers raw sRGB texels identically
// - Roughness / Metallic / AO / Opacity transfer raw linear channel values
// - Optional Normal map projects source shaded normal into target tangent space
// - Applies edge padding (dilation) on all generated maps to prevent mipmap seams
bool TransferTexturesUnlit(
    const ModelData& sourceHigh,
    ModelData& targetLow,
    const ModelTextureSummary& summary,
    const ModelOptimizeOptions& options,
    std::uint32_t& outBakedWidth,
    std::uint32_t& outBakedHeight,
    std::wstring& error,
    const OptimizeCancelFn& cancelled = {},
    const OptimizeProgressFn& progress = {});

} // namespace qiewer::preview::optimize::detail
