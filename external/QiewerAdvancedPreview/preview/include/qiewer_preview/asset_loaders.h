#pragma once

#include <qiewer_preview/preview_asset.h>
#include <qiewer_preview/pbr/pbr_generator.h>
#include <cstdint>
#include <string>

namespace qiewer::preview {

bool LoadModelAsset(const std::wstring& path, ModelData& out, std::wstring& error,
                    bool collectShadingTopology = false);
bool LoadHdrImage(const std::wstring& path, HdrImageData& out, std::wstring& formatLabel, std::wstring& error,
                  const pbr::CancelFn& cancelled = {});
bool LoadHdrImageBounded(const std::wstring& path, std::uint32_t maximumEdge,
                         HdrImageData& out, int& sourceWidth, int& sourceHeight,
                         std::wstring& formatLabel, std::wstring& error,
                         const pbr::CancelFn& cancelled = {});
bool LoadTexturePreview(const std::wstring& path, TextureImagePtr& out, std::wstring& error);
bool LoadPbrMaterialPreview(const std::wstring& selectedTexture, PreviewShape shape,
                            ModelData& out, std::wstring& error,
                            const pbr::Params& generatorParams = pbr::DefaultParams(),
                            const pbr::CancelFn& cancelled = {},
                            std::shared_ptr<pbr::Result>* resolvedMapSet = nullptr,
                            bool forceSelectedAsBaseColor = false);
ModelData BuildMaterialPreviewModel(const MaterialData& material, const std::wstring& sourcePath,
                                    const std::wstring& setName, PreviewShape shape);
ModelData BuildPreviewGeometry(PreviewShape shape);

// Explicit host request only. This never runs as a side effect of Renderer::Render().
// The caller decides when it is acceptable to scan/decode a nearby environment.
bool LoadNearbyEnvironmentImage(const std::wstring& sourcePath, HdrImageData& out,
                                std::wstring& resolvedPath, std::wstring& error,
                                const pbr::CancelFn& cancelled = {});
bool BuildProceduralSkyEnvironment(ModelEnvironmentPreset preset, HdrImageData& out,
                                   std::wstring& error);

struct LoaderMetrics {
    std::uint64_t hdrDecodeCount = 0;
    std::uint64_t textureDecodeCount = 0;
    std::uint64_t totalBrowse2DDecodeCount = 0;
};
LoaderMetrics GetLoaderMetrics();
void ResetLoaderMetrics();

} // namespace qiewer::preview
