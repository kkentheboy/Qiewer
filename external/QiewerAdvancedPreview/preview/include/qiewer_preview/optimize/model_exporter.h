#pragma once

#include <qiewer_preview/optimize/model_optimize_types.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace qiewer::preview::optimize {

// Smart default export format:
// - .glb -> .glb (preserves format, single-file PBR + embedded textures)
// - .stl -> .stl (preserves format, binary STL)
// - untextured .obj -> .obj (preserves format, retains quads if QuadDominant)
// - textured .obj / .gltf / proprietary .fbx -> .glb (best self-contained PBR)
ModelExportFormat ResolveDefaultExportFormat(
    const std::wstring& sourcePath,
    const ModelTextureSummary& summary) noexcept;

const wchar_t* ExportFormatExtension(ModelExportFormat format) noexcept;

// Encodes and writes an optimized model into `outputPath` (typically a host-
// owned staging path later committed via FileCommitTransaction).
bool ExportModelToFile(
    const ModelData& model,
    const std::vector<std::array<std::uint32_t, 4>>* quadFaces,
    const std::vector<std::array<std::uint32_t, 3>>* triFaces,
    const std::wstring& outputPath,
    ModelExportFormat format,
    std::wstring& error,
    const OptimizeCancelFn& cancelled = {});

} // namespace qiewer::preview::optimize
