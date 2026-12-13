#pragma once
#include <qiewer_preview/preview_api.h>
#include <qiewer_preview/model_shading_normals.h>
#include <DirectXMath.h>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace qiewer::preview {

enum class TextureStorage : uint8_t {
    Rgba8 = 0,
    Dds = 1,
};

struct TextureImageData {
    int width = 0;
    int height = 0;
    TextureStorage storage = TextureStorage::Rgba8;
    std::vector<uint8_t> rgba8;
    // DDS stays in its native BC/uncompressed payload so D3D11 can upload it
    // directly without a large CPU-side decompression copy.
    std::vector<uint8_t> encoded;
    std::wstring sourceLabel;
    bool empty() const {
        if (width <= 0 || height <= 0) return true;
        return storage == TextureStorage::Dds ? encoded.empty() : rgba8.empty();
    }
};
using TextureImagePtr = std::shared_ptr<TextureImageData>;

enum class AlphaMode : uint8_t {
    Opaque = 0,
    Mask = 1,
    Blend = 2,
};

enum class TextureWrap : uint8_t {
    Repeat = 0,
    Clamp = 1,
    Mirror = 2,
};
enum class TextureFilter : uint8_t {
    Linear = 0,
    Nearest = 1,
};

struct TextureSamplingData {
    uint8_t texCoord = 0; // 0 => TEXCOORD_0, 1 => TEXCOORD_1
    DirectX::XMFLOAT2 offset{0.0f, 0.0f};
    DirectX::XMFLOAT2 scale{1.0f, 1.0f};
    float rotation = 0.0f;
    TextureWrap wrapU = TextureWrap::Repeat;
    TextureWrap wrapV = TextureWrap::Repeat;
    TextureFilter filter = TextureFilter::Linear;
    uint8_t channel = 0; // scalar maps: 0=R, 1=G, 2=B, 3=A
};

struct Vertex {
    DirectX::XMFLOAT3 position{};
    DirectX::XMFLOAT3 normal{0, 1, 0};
    DirectX::XMFLOAT2 uv0{};
    DirectX::XMFLOAT2 uv1{};
    DirectX::XMFLOAT4 tangent{1, 0, 0, 1};
};

struct MaterialData {
    DirectX::XMFLOAT4 baseColor{0.78f, 0.78f, 0.80f, 1.0f};
    float metallic = 0.0f;
    float roughness = 0.55f;
    float ao = 1.0f;
    float normalScale = 1.0f;
    float normalYSign = 1.0f;
    float heightScale = 0.035f;
    float opacity = 1.0f;
    AlphaMode alphaMode = AlphaMode::Opaque;
    float alphaCutoff = 0.5f;
    bool doubleSided = true;

    TextureImagePtr baseColorTexture;
    TextureImagePtr normalTexture;
    TextureImagePtr roughnessTexture;
    TextureImagePtr metallicTexture;
    TextureImagePtr aoTexture;
    TextureImagePtr heightTexture;
    TextureImagePtr opacityTexture;

    TextureSamplingData baseColorSampling;
    TextureSamplingData normalSampling;
    TextureSamplingData roughnessSampling;
    TextureSamplingData metallicSampling;
    TextureSamplingData aoSampling;
    TextureSamplingData heightSampling;
    TextureSamplingData opacitySampling;
    // True only when this material came from an authored source material record.
    // Kept last so existing aggregate initializers retain their field order.
    bool sourceAuthored = false;
};

struct SubmeshData {
    uint32_t indexStart = 0;
    uint32_t indexCount = 0;
    uint32_t materialIndex = 0;
    DirectX::XMFLOAT3 center{};
};

struct ModelFaceCounts {
    std::uint64_t triangles = 0u;
    std::uint64_t quads = 0u;
    std::uint64_t ngons = 0u;
};

struct ModelData {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    // Optional polygon-boundary wireframe edge list (2 indices per edge, no internal
    // quad/n-gon diagonals). Empty for pure-triangle meshes.
    std::vector<uint32_t> wireframeEdgeIndices;
    std::vector<MaterialData> materials;
    std::vector<SubmeshData> submeshes;
    DirectX::XMFLOAT3 boundsMin{};
    DirectX::XMFLOAT3 boundsMax{};
    std::wstring sourcePath;
    std::wstring formatLabel;
    std::wstring materialSetName;
    bool materialPreview = false;
    ModelFaceCounts sourceFaces{};
    // Optional, immutable source polygon/corner mapping. A null value means
    // collection was not requested or exceeded its own bounded budget.
    std::shared_ptr<const shading::SourceTopology> shadingTopology;

    bool empty() const { return vertices.empty() || indices.empty(); }
};

// Geometry-only variant. Material textures, submesh ranges, face counts,
// bounds and file identity remain owned by the original ModelData.
struct ModelShadingGeometry {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<uint32_t> wireframeEdgeIndices;
};

// The cache must have been built from this immutable model's topology. The
// caller supplies the remaining transient budget after resident CPU/GPU data,
// excluding output (its retained capacity is charged here).
shading::Status BuildModelShadingGeometry(const ModelData& original, const shading::Cache& cache,
    shading::Mode mode, unsigned angleDeg, size_t byteBudget, ModelShadingGeometry& output,
    const shading::Cancel& cancelled = {});

struct ModelMaterialAvailability final {
    bool hasOriginalMaterial = false;
    bool hasSourceTexture = false;
};

inline ModelMaterialAvailability AnalyzeModelMaterialAvailability(const ModelData& model) noexcept {
    ModelMaterialAvailability availability{};
    for (const auto& submesh : model.submeshes) {
        if (submesh.materialIndex >= model.materials.size()) continue;
        const auto& material = model.materials[submesh.materialIndex];
        const auto hasTexture = [](const TextureImagePtr& image) {
            return image && !image->empty();
        };
        const bool textured = hasTexture(material.baseColorTexture) ||
            hasTexture(material.normalTexture) || hasTexture(material.roughnessTexture) ||
            hasTexture(material.metallicTexture) || hasTexture(material.aoTexture) ||
            hasTexture(material.heightTexture) || hasTexture(material.opacityTexture);
        availability.hasOriginalMaterial = availability.hasOriginalMaterial || material.sourceAuthored || textured;
        availability.hasSourceTexture = availability.hasSourceTexture || textured;
    }
    return availability;
}

struct HdrImageData {
    int width = 0;
    int height = 0;
    // Native half-float RGBA payload. Keeping EXR in half precision avoids the old
    // Rgba-half -> float32 RGBA -> half conversion chain and cuts peak CPU memory.
    std::vector<uint16_t> rgba16;
    std::wstring sourcePath;
    // Explicit environment evidence (eg. OpenEXR envmap=LATLONG). This enables
    // the Advanced Preview button but normal browsing still stays in 2D until
    // the host explicitly enters Hdr360 mode.
    bool explicitEquirectangular = false;
    // 2:1 without explicit metadata is only a hint. It may also enable the
    // Advanced Preview button, but never forces 360 during normal browsing.
    bool suggestedEquirectangular = false;
    bool empty() const { return width <= 0 || height <= 0 || rgba16.empty(); }
};

struct Browse2DCpuPayload {
    enum class Kind : std::uint8_t { None, Hdr, Texture };
    Kind kind = Kind::None;
    std::wstring formatLabel;
    std::shared_ptr<const HdrImageData> hdr;
    TextureImagePtr texture;

    bool empty() const {
        if (kind == Kind::Hdr) return !hdr || hdr->empty();
        if (kind == Kind::Texture) return !texture || texture->empty();
        return true;
    }

    std::size_t ByteSize() const {
        if (kind == Kind::Hdr && hdr) {
            return sizeof(HdrImageData) + hdr->rgba16.size() * sizeof(uint16_t);
        }
        if (kind == Kind::Texture && texture) {
            return sizeof(TextureImageData) + texture->rgba8.size() + texture->encoded.size();
        }
        return 0;
    }

    int Width() const {
        if (kind == Kind::Hdr && hdr) return hdr->width;
        if (kind == Kind::Texture && texture) return texture->width;
        return 0;
    }

    int Height() const {
        if (kind == Kind::Hdr && hdr) return hdr->height;
        if (kind == Kind::Texture && texture) return texture->height;
        return 0;
    }
};

} // namespace qiewer::preview
