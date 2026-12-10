#include <qiewer_preview/asset_loaders.h>
#include <qiewer_preview/preview_api.h>
#include <filesystem>
#include <ImfOutputFile.h>
#include <ImfHeader.h>
#include <ImfChannelList.h>
#include <ImfFrameBuffer.h>
#include <fstream>
#include <qiewer_preview/pbr/pbr_generator.h>
#include <qiewer_preview/pbr/pbr_export.h>
#include <qiewer_preview/pbr/pbr_preview_state.h>

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

using namespace qiewer::preview::pbr;

static void TestRadianceBoundedStream() {
    using namespace qiewer::preview;
    const auto path = std::filesystem::path("radiance-reader-fixture.hdr");
    const auto write = [&](bool truncated) {
        std::ofstream file(path, std::ios::binary);
        file << "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 8 +X 8\n";
        for (int y = 0; y < 8; ++y) {
            const char header[] = {2, 2, 0, 8};
            file.write(header, sizeof(header));
            for (int channel = 0; channel < 4; ++channel) {
                file.put(8); // literal packet, including unsampled rows
                for (int x = 0; x < 8; ++x) {
                    if (truncated && y == 1 && channel == 0 && x == 3) return;
                    file.put(static_cast<char>(channel == 3 ? 128 : 32 + x + y));
                }
            }
        }
    };
    HdrImageData full, bounded;
    std::wstring label, error;
    int width = 0, height = 0;
    write(false);
    assert(LoadHdrImage(path.wstring(), full, label, error));
    assert(LoadHdrImageBounded(path.wstring(), 1u, bounded, width, height, label, error));
    assert(width == 8 && height == 8 && bounded.width == 1 && bounded.height == 1);
    assert(std::equal(bounded.rgba16.begin(), bounded.rgba16.end(), full.rgba16.begin()));
    write(true);
    // Row 1 is skipped at edge=1. Skipping must still detect missing bytes.
    assert(!LoadHdrImageBounded(path.wstring(), 1u, bounded, width, height, label, error));
    assert(!LoadHdrImage(path.wstring(), full, label, error));
    assert(!LoadHdrImageBounded(path.wstring(), 1u, bounded, width, height, label, error,
        [] { return true; }));
    std::filesystem::remove(path);
}

static void TestExrBoundedScanlines() {
    using namespace qiewer::preview;
    namespace exr = OPENEXR_IMF_NAMESPACE;
    const auto path = std::filesystem::path("bounded-window-fixture.exr");
    // Layered FLOAT RGB/A, negative origin and a data window smaller than display.
    exr::Header header(12, 8);
    header.displayWindow() = IMATH_NAMESPACE::Box2i({-4, -3}, {7, 4});
    header.dataWindow() = IMATH_NAMESPACE::Box2i({-2, -1}, {5, 2});
    for (const char* channel : {"beauty.R", "beauty.G", "beauty.B", "beauty.A"})
        header.channels().insert(channel, exr::Channel(exr::FLOAT));
    std::vector<float> pixels(8u * 4u * 4u);
    for (std::size_t i = 0; i < pixels.size(); ++i) pixels[i] = float(i % 13u) / 16.0f;
    const auto pixelStride = sizeof(float) * 4u;
    const auto rowStride = pixelStride * 8u;
    char* base = reinterpret_cast<char*>(pixels.data()) + 2 * pixelStride + rowStride;
    exr::FrameBuffer frame;
    int channelIndex = 0;
    for (const char* channel : {"beauty.R", "beauty.G", "beauty.B", "beauty.A"}) {
        frame.insert(channel, exr::Slice(exr::FLOAT, base + channelIndex * sizeof(float),
            pixelStride, rowStride));
        ++channelIndex;
    }
    {
        exr::OutputFile file(path.string().c_str(), header);
        file.setFrameBuffer(frame);
        file.writePixels(4);
    }
    HdrImageData full, bounded;
    std::wstring label, error;
    int width = 0, height = 0;
    assert(LoadHdrImage(path.wstring(), full, label, error));
    assert(LoadHdrImageBounded(path.wstring(), 6u, bounded, width, height, label, error));
    assert(width == 12 && height == 8 && bounded.width == 6 && bounded.height == 4);
    for (int y = 0; y < bounded.height; ++y) {
        for (int x = 0; x < bounded.width; ++x) {
            const auto dst = (y * bounded.width + x) * 4u;
            const auto src = ((y * height / bounded.height) * width + x * width / bounded.width) * 4u;
            assert(std::equal(bounded.rgba16.begin() + dst, bounded.rgba16.begin() + dst + 4u,
                full.rgba16.begin() + src));
        }
    }
    assert(!LoadHdrImageBounded(path.wstring(), 6u, bounded, width, height, label, error,
        [] { return true; }));
    std::filesystem::remove(path);
}

struct GltfFixtureFiles {
    std::filesystem::path assetPath;
    std::filesystem::path externalBufferPath;
};

struct GltfFixtureBufferView {
    std::uint32_t offset = 0u;
    std::uint32_t length = 0u;
    std::uint32_t target = 0u;
};

struct GltfFixtureAccessor {
    std::uint32_t view = 0u;
    std::uint32_t componentType = 0u;
    std::uint32_t count = 0u;
    const char* type = "";
    std::string bounds;
};

template <typename T, std::size_t N>
static std::uint32_t AppendGltfFixtureArray(
    std::vector<std::uint8_t>& bytes, const std::array<T, N>& values) {
    const std::uint32_t offset = static_cast<std::uint32_t>(bytes.size());
    const auto* begin = reinterpret_cast<const std::uint8_t*>(values.data());
    bytes.insert(bytes.end(), begin, begin + sizeof(T) * N);
    return offset;
}

static void AppendGlbFixtureU32(std::vector<std::uint8_t>& bytes, std::uint32_t value) {
    bytes.push_back(static_cast<std::uint8_t>(value & 0xffu));
    bytes.push_back(static_cast<std::uint8_t>((value >> 8u) & 0xffu));
    bytes.push_back(static_cast<std::uint8_t>((value >> 16u) & 0xffu));
    bytes.push_back(static_cast<std::uint8_t>((value >> 24u) & 0xffu));
}

static GltfFixtureFiles WriteGltfCornerFixture(
    const std::string& stem, bool binaryContainer, bool includeNormals) {
    const std::array<float, 12> positions{{
        0.0f, 0.0f, 0.0f,
        1.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 1.0f
    }};
    const std::array<float, 12> normals{{
        1.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 1.0f,
        0.0f, -1.0f, 0.0f
    }};
    const std::array<float, 8> uv0{{
        0.125f, 0.25f, 0.375f, 0.5f, 0.625f, 0.75f, 0.875f, 1.0f
    }};
    const std::array<float, 8> uv1{{
        0.05f, 0.15f, 0.25f, 0.35f, 0.45f, 0.55f, 0.65f, 0.75f
    }};
    const std::array<std::uint16_t, 6> indices{{0u, 1u, 2u, 0u, 3u, 1u}};

    std::vector<std::uint8_t> binary;
    std::vector<GltfFixtureBufferView> views;
    std::vector<GltfFixtureAccessor> accessors;
    const auto addAccessor = [&](std::uint32_t offset, std::uint32_t length, std::uint32_t target,
                                 std::uint32_t componentType, std::uint32_t count, const char* type,
                                 const std::string& bounds) {
        const std::uint32_t view = static_cast<std::uint32_t>(views.size());
        views.push_back({offset, length, target});
        const std::uint32_t accessor = static_cast<std::uint32_t>(accessors.size());
        accessors.push_back({view, componentType, count, type, bounds});
        return accessor;
    };

    const std::uint32_t positionAccessor = addAccessor(
        AppendGltfFixtureArray(binary, positions), sizeof(positions), 34962u, 5126u, 4u, "VEC3",
        ",\"min\":[0,0,0],\"max\":[1,1,1]");
    std::uint32_t normalAccessor = 0u;
    if (includeNormals) {
        normalAccessor = addAccessor(AppendGltfFixtureArray(binary, normals), sizeof(normals),
            34962u, 5126u, 4u, "VEC3", "");
    }
    const std::uint32_t uv0Accessor = addAccessor(
        AppendGltfFixtureArray(binary, uv0), sizeof(uv0), 34962u, 5126u, 4u, "VEC2", "");
    const std::uint32_t uv1Accessor = addAccessor(
        AppendGltfFixtureArray(binary, uv1), sizeof(uv1), 34962u, 5126u, 4u, "VEC2", "");
    const std::uint32_t indexAccessor = addAccessor(
        AppendGltfFixtureArray(binary, indices), sizeof(indices), 34963u, 5123u, 6u, "SCALAR", "");

    std::string json = "{\"asset\":{\"version\":\"2.0\"},\"buffers\":[{\"byteLength\":" +
        std::to_string(binary.size());
    if (!binaryContainer) json += ",\"uri\":\"" + stem + ".bin\"";
    json += "}],\"bufferViews\":[";
    for (std::size_t i = 0u; i < views.size(); ++i) {
        if (i != 0u) json += ",";
        const auto& view = views[i];
        json += "{\"buffer\":0,\"byteOffset\":" + std::to_string(view.offset) +
            ",\"byteLength\":" + std::to_string(view.length) +
            ",\"target\":" + std::to_string(view.target) + "}";
    }
    json += "],\"accessors\":[";
    for (std::size_t i = 0u; i < accessors.size(); ++i) {
        if (i != 0u) json += ",";
        const auto& accessor = accessors[i];
        json += "{\"bufferView\":" + std::to_string(accessor.view) +
            ",\"componentType\":" + std::to_string(accessor.componentType) +
            ",\"count\":" + std::to_string(accessor.count) +
            ",\"type\":\"" + accessor.type + "\"" + accessor.bounds + "}";
    }
    std::string attributes = "\"POSITION\":" + std::to_string(positionAccessor);
    if (includeNormals) attributes += ",\"NORMAL\":" + std::to_string(normalAccessor);
    attributes += ",\"TEXCOORD_0\":" + std::to_string(uv0Accessor) +
        ",\"TEXCOORD_1\":" + std::to_string(uv1Accessor);
    json += "],\"meshes\":[{\"primitives\":[{\"attributes\":{" + attributes +
        "},\"indices\":" + std::to_string(indexAccessor) +
        "}]}],\"nodes\":[{\"mesh\":0,\"scale\":[-2,3,4]}],\"scenes\":[{\"nodes\":[0]}],\"scene\":0}";

    GltfFixtureFiles fixture;
    fixture.assetPath = stem + (binaryContainer ? ".glb" : ".gltf");
    if (binaryContainer) {
        while ((json.size() & 3u) != 0u) json.push_back(' ');
        std::vector<std::uint8_t> paddedBinary = binary;
        while ((paddedBinary.size() & 3u) != 0u) paddedBinary.push_back(0u);
        std::vector<std::uint8_t> glb;
        const std::uint32_t totalLength = static_cast<std::uint32_t>(
            12u + 8u + json.size() + 8u + paddedBinary.size());
        AppendGlbFixtureU32(glb, 0x46546c67u);
        AppendGlbFixtureU32(glb, 2u);
        AppendGlbFixtureU32(glb, totalLength);
        AppendGlbFixtureU32(glb, static_cast<std::uint32_t>(json.size()));
        AppendGlbFixtureU32(glb, 0x4e4f534au);
        glb.insert(glb.end(), json.begin(), json.end());
        AppendGlbFixtureU32(glb, static_cast<std::uint32_t>(paddedBinary.size()));
        AppendGlbFixtureU32(glb, 0x004e4942u);
        glb.insert(glb.end(), paddedBinary.begin(), paddedBinary.end());
        std::ofstream file(fixture.assetPath, std::ios::binary);
        assert(file.is_open());
        file.write(reinterpret_cast<const char*>(glb.data()), static_cast<std::streamsize>(glb.size()));
        assert(file.good());
    } else {
        fixture.externalBufferPath = stem + ".bin";
        std::ofstream binaryFile(fixture.externalBufferPath, std::ios::binary);
        assert(binaryFile.is_open());
        binaryFile.write(reinterpret_cast<const char*>(binary.data()), static_cast<std::streamsize>(binary.size()));
        assert(binaryFile.good());
        std::ofstream jsonFile(fixture.assetPath, std::ios::binary);
        assert(jsonFile.is_open());
        jsonFile.write(json.data(), static_cast<std::streamsize>(json.size()));
        assert(jsonFile.good());
    }
    return fixture;
}

static bool Near(float actual, float expected, float tolerance = 0.0001f) {
    return std::fabs(actual - expected) <= tolerance;
}

static bool Near3(const DirectX::XMFLOAT3& actual, const DirectX::XMFLOAT3& expected) {
    return Near(actual.x, expected.x) && Near(actual.y, expected.y) && Near(actual.z, expected.z);
}

struct ExpectedGltfCorner {
    DirectX::XMFLOAT3 position;
    DirectX::XMFLOAT2 uv0;
    DirectX::XMFLOAT2 uv1;
};

static std::size_t FindExpectedGltfCorner(const DirectX::XMFLOAT3& position) {
    const std::array<ExpectedGltfCorner, 4> expected{{
        {{0.0f, 0.0f, 0.0f}, {0.125f, 0.25f}, {0.05f, 0.15f}},
        {{-2.0f, 0.0f, 0.0f}, {0.375f, 0.5f}, {0.25f, 0.35f}},
        {{0.0f, 3.0f, 0.0f}, {0.625f, 0.75f}, {0.45f, 0.55f}},
        {{0.0f, 0.0f, -4.0f}, {0.875f, 1.0f}, {0.65f, 0.75f}}
    }};
    for (std::size_t i = 0u; i < expected.size(); ++i) {
        if (Near3(position, expected[i].position)) return i;
    }
    return expected.size();
}

static void AssertGltfFixtureUvs(const qiewer::preview::ModelData& model) {
    const std::array<ExpectedGltfCorner, 4> expected{{
        {{0.0f, 0.0f, 0.0f}, {0.125f, 0.25f}, {0.05f, 0.15f}},
        {{-2.0f, 0.0f, 0.0f}, {0.375f, 0.5f}, {0.25f, 0.35f}},
        {{0.0f, 3.0f, 0.0f}, {0.625f, 0.75f}, {0.45f, 0.55f}},
        {{0.0f, 0.0f, -4.0f}, {0.875f, 1.0f}, {0.65f, 0.75f}}
    }};
    for (const auto& vertex : model.vertices) {
        const std::size_t source = FindExpectedGltfCorner(vertex.position);
        assert(source < expected.size());
        assert(Near(vertex.uv0.x, expected[source].uv0.x) && Near(vertex.uv0.y, expected[source].uv0.y));
        assert(Near(vertex.uv1.x, expected[source].uv1.x) && Near(vertex.uv1.y, expected[source].uv1.y));
    }
}

static DirectX::XMFLOAT3 GltfFaceNormal(
    const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b, const DirectX::XMFLOAT3& c) {
    const float abx = b.x - a.x, aby = b.y - a.y, abz = b.z - a.z;
    const float acx = c.x - a.x, acy = c.y - a.y, acz = c.z - a.z;
    const float nx = aby * acz - abz * acy;
    const float ny = abz * acx - abx * acz;
    const float nz = abx * acy - aby * acx;
    const float length = std::sqrt(nx * nx + ny * ny + nz * nz);
    assert(length > 0.0f);
    return {nx / length, ny / length, nz / length};
}

static void AssertGltfNegativeNonUniformScale(const qiewer::preview::ModelData& model) {
    assert(Near(model.boundsMin.x, -2.0f) && Near(model.boundsMax.x, 0.0f));
    assert(Near(model.boundsMin.y, 0.0f) && Near(model.boundsMax.y, 3.0f));
    assert(Near(model.boundsMin.z, -4.0f) && Near(model.boundsMax.z, 0.0f));
}

static void TestGltfMissingNormalsUseFlatCornerNormals() {
    using namespace qiewer::preview;
    for (const bool binaryContainer : {false, true}) {
        auto fixture = WriteGltfCornerFixture(
            binaryContainer ? "pbr_missing_normal_glb_fixture" : "pbr_missing_normal_gltf_fixture",
            binaryContainer, false);
        ModelData model;
        std::wstring error;
        assert(LoadModelAsset(fixture.assetPath.wstring(), model, error));
        assert(model.vertices.size() == 6u && model.indices.size() == 6u);
        AssertGltfNegativeNonUniformScale(model);
        AssertGltfFixtureUvs(model);

        for (std::size_t i = 0u; i < 3u; ++i) {
            for (std::size_t j = 3u; j < 6u; ++j) assert(model.indices[i] != model.indices[j]);
        }
        std::size_t sharedCornerPairs = 0u;
        DirectX::XMFLOAT3 faceNormals[2]{};
        for (std::size_t triangle = 0u; triangle < 2u; ++triangle) {
            const std::size_t first = triangle * 3u;
            const auto& a = model.vertices[model.indices[first]].position;
            const auto& b = model.vertices[model.indices[first + 1u]].position;
            const auto& c = model.vertices[model.indices[first + 2u]].position;
            faceNormals[triangle] = GltfFaceNormal(a, b, c);
            for (std::size_t corner = 0u; corner < 3u; ++corner) {
                const auto& vertex = model.vertices[model.indices[first + corner]];
                assert(Near3(vertex.normal, faceNormals[triangle]));
            }
        }
        assert(!Near3(faceNormals[0], faceNormals[1]));
        for (std::size_t i = 0u; i < 3u; ++i) {
            const auto& left = model.vertices[model.indices[i]];
            for (std::size_t j = 3u; j < 6u; ++j) {
                const auto& right = model.vertices[model.indices[j]];
                if (!Near3(left.position, right.position)) continue;
                ++sharedCornerPairs;
                assert(!Near3(left.normal, right.normal));
                assert(Near(left.uv0.x, right.uv0.x) && Near(left.uv0.y, right.uv0.y));
                assert(Near(left.uv1.x, right.uv1.x) && Near(left.uv1.y, right.uv1.y));
            }
        }
        assert(sharedCornerPairs == 2u);

        std::filesystem::remove(fixture.assetPath);
        if (!fixture.externalBufferPath.empty()) std::filesystem::remove(fixture.externalBufferPath);
    }
}

static void TestGltfExplicitNormalsRemainIndexed() {
    using namespace qiewer::preview;
    auto fixture = WriteGltfCornerFixture("pbr_explicit_normal_glb_fixture", true, true);
    ModelData model;
    std::wstring error;
    assert(LoadModelAsset(fixture.assetPath.wstring(), model, error));
    assert(model.vertices.size() == 4u && model.indices.size() == 6u);
    AssertGltfNegativeNonUniformScale(model);
    AssertGltfFixtureUvs(model);

    const std::array<DirectX::XMFLOAT3, 4> expectedNormals{{
        {1.0f, 0.0f, 0.0f}, {0.0f, -1.0f, 0.0f},
        {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f}
    }};
    for (const auto& vertex : model.vertices) {
        const std::size_t source = FindExpectedGltfCorner(vertex.position);
        assert(source < expectedNormals.size());
        assert(Near3(vertex.normal, expectedNormals[source]));
    }
    const auto geometricNormal = GltfFaceNormal(
        model.vertices[model.indices[0]].position,
        model.vertices[model.indices[1]].position,
        model.vertices[model.indices[2]].position);
    assert(!Near3(model.vertices[model.indices[0]].normal, geometricNormal));
    std::filesystem::remove(fixture.assetPath);
}

static std::vector<std::uint8_t> MakeGradient(std::uint32_t w, std::uint32_t h) {
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(w) * h * 4u, 255u);
    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            const auto v = static_cast<std::uint8_t>((255u * x) / std::max(1u, w - 1u));
            const std::size_t i = (static_cast<std::size_t>(y) * w + x) * 4u;
            rgba[i] = v; rgba[i + 1u] = v; rgba[i + 2u] = v;
        }
    }
    return rgba;
}

static std::vector<std::uint8_t> MakeChecker(std::uint32_t w, std::uint32_t h) {
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(w) * h * 4u, 255u);
    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            const std::uint8_t v = ((x / 4u + y / 4u) & 1u) ? 220u : 40u;
            const std::size_t i = (static_cast<std::size_t>(y) * w + x) * 4u;
            rgba[i] = v; rgba[i + 1u] = static_cast<std::uint8_t>(std::min(255, v + 10)); rgba[i + 2u] = v;
        }
    }
    return rgba;
}

int main() {
    {
        using namespace qiewer::preview;
        assert(DefaultModelMaterialPreset(false) == ModelMaterialPreset::Gray);
        assert(DefaultModelMaterialPreset(true) == ModelMaterialPreset::Original);
        assert(EffectiveModelMaterialPreset(ModelMaterialPreset::Original, false) == ModelMaterialPreset::Gray);
        assert(EffectiveModelMaterialPreset(ModelMaterialPreset::Gold, false) == ModelMaterialPreset::Gold);
        assert(EffectiveModelMaterialPreset(ModelMaterialPreset::Original, true) == ModelMaterialPreset::Original);
        assert(!IsValidModelMaterialPreset(static_cast<ModelMaterialPreset>(7u)));

        const auto gray = ModelMaterialParameters(ModelMaterialPreset::Gray);
        const auto white = ModelMaterialParameters(ModelMaterialPreset::White);
        const auto gold = ModelMaterialParameters(ModelMaterialPreset::Gold);
        const auto silver = ModelMaterialParameters(ModelMaterialPreset::Silver);
        const auto skin = ModelMaterialParameters(ModelMaterialPreset::Skin);
        const auto clay = ModelMaterialParameters(ModelMaterialPreset::Clay);
        assert(gray.red == 0.52f && gray.green == 0.54f && gray.blue == 0.57f && gray.roughness == 0.78f);
        assert(white.red == 0.82f && white.green == 0.82f && white.blue == 0.82f &&
               white.roughness == 0.68f && white.red > gray.red);
        assert(gold.metallic == 1.0f && silver.metallic == 1.0f && gold.roughness != silver.roughness);
        assert(skin.subsurface > 0.0f);
        assert(clay.red > 4.0f * clay.green && clay.green > clay.blue);
        assert(clay.metallic == 0.0f && clay.subsurface == 0.0f);
        assert(clay.roughness > 0.3f && clay.roughness < 0.5f);

        ModelData model;
        model.materials.push_back({}); // loader placeholder
        MaterialData unusedAuthored{};
        unusedAuthored.sourceAuthored = true;
        model.materials.push_back(unusedAuthored);
        model.submeshes.push_back({0u, 3u, 0u, {}});
        assert(!AnalyzeModelMaterialAvailability(model).hasOriginalMaterial);
        model.submeshes.back().materialIndex = 1u;
        assert(AnalyzeModelMaterialAvailability(model).hasOriginalMaterial);

        model.materials[1].sourceAuthored = false;
        auto texture = std::make_shared<TextureImageData>();
        texture->width = 1;
        texture->height = 1;
        texture->rgba8 = {255u, 255u, 255u, 255u};
        model.materials[1].baseColorTexture = texture;
        const auto textured = AnalyzeModelMaterialAvailability(model);
        assert(textured.hasOriginalMaterial && textured.hasSourceTexture);
        model.submeshes.back().materialIndex = 0u;
        assert(!AnalyzeModelMaterialAvailability(model).hasOriginalMaterial);
    }
    TestGltfMissingNormalsUseFlatCornerNormals();
    TestGltfExplicitNormalsRemainIndexed();
    TestRadianceBoundedStream();
    TestExrBoundedScanlines();
    constexpr std::uint32_t w = 64u, h = 32u;
    auto rgba = MakeGradient(w, h);
    Rgba8View view{rgba.data(), w, h, static_cast<std::size_t>(w) * 4u};

    Result out;
    Params params = DefaultParams();
    assert(Generate(view, AllMaps(), params, out));
    assert(out.diffuse.pixels == rgba); // default preprocessing must be lossless
    assert(out.height.pixels.size() == static_cast<std::size_t>(w) * h);
    assert(out.normal.pixels.size() == static_cast<std::size_t>(w) * h * 4u);
    assert(out.roughness.pixels.size() == static_cast<std::size_t>(w) * h);
    assert(out.metallic.uniform && out.metallic.uniformValue == 0u);
    assert(out.ao.pixels.size() == static_cast<std::size_t>(w) * h);

    // Horizontal gradient should tilt X but stay centered in Y.
    const std::size_t center = (static_cast<std::size_t>(h / 2u) * w + w / 2u) * 4u;
    assert(out.normal.pixels[center] != 128u);
    assert(out.normal.pixels[center + 1u] >= 126u && out.normal.pixels[center + 1u] <= 129u);
    assert(out.normal.pixels[center + 2u] > 128u);

    // Flat input: neutral normal and white AO.
    std::vector<std::uint8_t> flat(static_cast<std::size_t>(w) * h * 4u, 128u);
    for (std::size_t i = 3u; i < flat.size(); i += 4u) flat[i] = 255u;
    Result flatOut;
    assert(Generate({flat.data(), w, h, static_cast<std::size_t>(w) * 4u}, Map::Normal | Map::Ao, params, flatOut));
    for (std::size_t i = 0u; i < flatOut.normal.pixels.size(); i += 4u) {
        assert(flatOut.normal.pixels[i] >= 127u && flatOut.normal.pixels[i] <= 128u);
        assert(flatOut.normal.pixels[i + 1u] >= 127u && flatOut.normal.pixels[i + 1u] <= 128u);
        assert(flatOut.normal.pixels[i + 2u] == 255u);
    }
    assert(std::all_of(flatOut.ao.pixels.begin(), flatOut.ao.pixels.end(), [](std::uint8_t v) { return v == 255u; }));

    // Seamless keeps dimensions, dramatically reduces border seam discontinuity
    // on non-periodic input, and avoids distorting an already-periodic texture.
    auto checker = MakeChecker(w, h);
    {
        Params seamless = params;
        seamless.seamlessEnabled = true;
        seamless.seamlessBlendPercent = 20.0f;
        Result seamlessGrad;
        assert(Generate(view, Map::Diffuse | Map::Normal | Map::Ao, seamless, seamlessGrad));
        assert(seamlessGrad.diffuse.width == w && seamlessGrad.diffuse.height == h);
        assert(seamlessGrad.diffuse.pixels != rgba);

        auto horizontalSeamError = [&](const std::vector<std::uint8_t>& px) -> double {
            double total = 0.0;
            for (std::uint32_t y = 0; y < h; ++y) {
                const std::size_t l = (static_cast<std::size_t>(y) * w) * 4u;
                const std::size_t r = (static_cast<std::size_t>(y) * w + (w - 1u)) * 4u;
                total += std::abs(static_cast<int>(px[l]) - static_cast<int>(px[r]));
            }
            return total / static_cast<double>(h);
        };
        const double beforeSeam = horizontalSeamError(rgba);
        const double afterSeam = horizontalSeamError(seamlessGrad.diffuse.pixels);
        assert(beforeSeam > 200.0);
        assert(afterSeam < beforeSeam * 0.15);

        // Already-periodic checkerboard must not be warped/blurred by seamless mode.
        Result seamlessChecker;
        assert(Generate({checker.data(), w, h, static_cast<std::size_t>(w) * 4u}, Map::Diffuse, seamless, seamlessChecker));
        assert(seamlessChecker.diffuse.width == w && seamlessChecker.diffuse.height == h);
        assert(horizontalSeamError(seamlessChecker.diffuse.pixels) >= 150.0); // crisp opposite checker phases preserved
    }

    // Delight flattens an illuminated gradient while preserving alpha.
    Params delight = params;
    delight.delightEnabled = true;
    delight.delightRadius = 8u;
    delight.delightShadowStrength = 1.0f;
    delight.delightHighlightStrength = 1.0f;
    delight.delightSharpen = 0.5f;
    Result delightOut;
    assert(Generate(view, Map::Diffuse, delight, delightOut));
    assert(delightOut.diffuse.pixels != rgba);
    for (std::size_t i = 3u; i < delightOut.diffuse.pixels.size(); i += 4u) assert(delightOut.diffuse.pixels[i] == 255u);
    {
        const std::size_t row = static_cast<std::size_t>(h / 2u) * w;
        const int beforeSpread = std::abs(static_cast<int>(rgba[(row + w - 4u) * 4u]) -
                                          static_cast<int>(rgba[(row + 4u) * 4u]));
        const int afterSpread = std::abs(static_cast<int>(delightOut.diffuse.pixels[(row + w - 4u) * 4u]) -
                                         static_cast<int>(delightOut.diffuse.pixels[(row + 4u) * 4u]));
        assert(afterSpread < beforeSpread);
    }

    // HBAO crevice occlusion: deep pit floor must be significantly darker than raised plateau.
    {
        std::vector<std::uint8_t> pit(static_cast<std::size_t>(w) * h * 4u, 220u);
        for (std::size_t i = 3u; i < pit.size(); i += 4u) pit[i] = 255u;
        for (std::uint32_t y = 10u; y < 22u; ++y) {
            for (std::uint32_t x = 24u; x < 40u; ++x) {
                const std::size_t o = (static_cast<std::size_t>(y) * w + x) * 4u;
                pit[o] = 20u; pit[o + 1u] = 20u; pit[o + 2u] = 20u;
            }
        }
        Result pitOut;
        Params aoParams = params;
        aoParams.aoRadius = 6u;
        aoParams.aoStrength = 1.5f;
        assert(Generate({pit.data(), w, h, static_cast<std::size_t>(w) * 4u}, Map::Ao, aoParams, pitOut));
        const std::uint8_t plateauAo = pitOut.ao.pixels[2u * w + 2u];
        const std::uint8_t pitCenterAo = pitOut.ao.pixels[16u * w + 32u];
        assert(plateauAo >= 245u);
        assert(pitCenterAo + 40u < plateauAo);
    }

    // Roughness micro-variance: textured surface with same mean luminance must be rougher than flat surface.
    {
        std::vector<std::uint8_t> flatMid(static_cast<std::size_t>(w) * h * 4u, 130u);
        for (std::size_t i = 3u; i < flatMid.size(); i += 4u) flatMid[i] = 255u;
        std::vector<std::uint8_t> roughMid(static_cast<std::size_t>(w) * h * 4u, 255u);
        for (std::uint32_t y = 0; y < h; ++y) {
            for (std::uint32_t x = 0; x < w; ++x) {
                const std::uint8_t v = ((x + y) & 1u) ? 180u : 80u; // exact mean = 130
                const std::size_t o = (static_cast<std::size_t>(y) * w + x) * 4u;
                roughMid[o] = v; roughMid[o + 1u] = v; roughMid[o + 2u] = v;
            }
        }
        Result flatRough, texRough;
        assert(Generate({flatMid.data(), w, h, static_cast<std::size_t>(w) * 4u}, Map::Roughness, params, flatRough));
        assert(Generate({roughMid.data(), w, h, static_cast<std::size_t>(w) * 4u}, Map::Roughness, params, texRough));
        double flatMean = 0.0, texMean = 0.0;
        for (std::size_t i = 0; i < flatRough.roughness.pixels.size(); ++i) {
            flatMean += flatRough.roughness.pixels[i];
            texMean += texRough.roughness.pixels[i];
        }
        assert(texMean > flatMean);
    }

    // Metallic chroma discrimination: neutral silver scores higher than vivid green dielectric of similar luma.
    {
        std::vector<std::uint8_t> metalTest(static_cast<std::size_t>(w) * h * 4u, 255u);
        for (std::uint32_t y = 0; y < h; ++y) {
            for (std::uint32_t x = 0; x < w; ++x) {
                const std::size_t o = (static_cast<std::size_t>(y) * w + x) * 4u;
                if (x < w / 2u) {
                    // Neutral silver (~165 luma)
                    metalTest[o] = 165u; metalTest[o + 1u] = 165u; metalTest[o + 2u] = 165u;
                } else {
                    // Vivid green dielectric (~165 luma: 0.2126*15 + 0.7152*225 + 0.0722*15 ≈ 165)
                    metalTest[o] = 15u; metalTest[o + 1u] = 225u; metalTest[o + 2u] = 15u;
                }
            }
        }
        Params mp = params;
        mp.inferMetallic = true;
        mp.metallicThreshold = 0.50f;
        mp.metallicTransition = 0.15f;
        Result metalOut;
        assert(Generate({metalTest.data(), w, h, static_cast<std::size_t>(w) * 4u}, Map::Metallic, mp, metalOut));
        const std::uint8_t silverVal = metalOut.metallic.pixels[static_cast<std::size_t>(h / 2u) * w + w / 4u];
        const std::uint8_t greenVal = metalOut.metallic.pixels[static_cast<std::size_t>(h / 2u) * w + (3u * w) / 4u];
        assert(silverVal > 200u);
        assert(greenVal + 80u < silverVal);
    }

    // Odd and tiny dimensions must succeed cleanly with all maps + seamless + delight.
    for (const auto [tw, th] : std::vector<std::pair<std::uint32_t, std::uint32_t>>{{1u, 1u}, {3u, 3u}, {17u, 13u}}) {
        auto smallRgba = MakeGradient(tw, th);
        Params fullP = ParamsForPreset(Preset::Ground);
        fullP.inferMetallic = true;
        Result smallOut;
        assert(Generate({smallRgba.data(), tw, th, static_cast<std::size_t>(tw) * 4u}, AllMaps(), fullP, smallOut));
        assert(smallOut.diffuse.width == tw && smallOut.diffuse.height == th);
        assert(smallOut.normal.pixels.size() == static_cast<std::size_t>(tw) * th * 4u);
        assert(smallOut.ao.pixels.size() == static_cast<std::size_t>(tw) * th);
    }

    // Simple and Sobel are now real separate normal filters.
    Params simple = params;
    simple.normalFilter = NormalFilter::Simple;
    Result simpleOut;
    assert(Generate({checker.data(), w, h, static_cast<std::size_t>(w) * 4u}, Map::Normal, simple, simpleOut));
    Result sobelOut;
    assert(Generate({checker.data(), w, h, static_cast<std::size_t>(w) * 4u}, Map::Normal, params, sobelOut));
    assert(simpleOut.normal.pixels != sobelOut.normal.pixels);

    Params sharp = params;
    sharp.normalSharpen = true;
    Result sharpOut;
    assert(Generate({checker.data(), w, h, static_cast<std::size_t>(w) * 4u}, Map::Normal, sharp, sharpOut));
    assert(sharpOut.normal.pixels != sobelOut.normal.pixels);

    // AO power/radius controls are active, unlike the source page's dead controls.
    Params aoA = params, aoB = params;
    aoA.aoRadius = 2u; aoA.aoPower = 0.5f;
    aoB.aoRadius = 8u; aoB.aoPower = 2.0f;
    Result aoOutA, aoOutB;
    assert(Generate({checker.data(), w, h, static_cast<std::size_t>(w) * 4u}, Map::Ao, aoA, aoOutA));
    assert(Generate({checker.data(), w, h, static_cast<std::size_t>(w) * 4u}, Map::Ao, aoB, aoOutB));
    assert(aoOutA.ao.pixels != aoOutB.ao.pixels);

    // All six presets are implemented and source-compatible in intent.
    assert(ParamsForPreset(Preset::Rock).normalStrength == 2.5f);
    assert(ParamsForPreset(Preset::Organic).normalFilter == NormalFilter::Simple);
    assert(ParamsForPreset(Preset::Metal).inferMetallic);
    assert(ParamsForPreset(Preset::Ground).seamlessEnabled);
    assert(ParamsForPreset(Preset::Smooth).roughnessBias < -0.15f && ParamsForPreset(Preset::Smooth).roughnessBias > -0.16f);
    assert(!ParamsForPreset(Preset::Default).seamlessEnabled);

    // Preview contract covers all four geometry modes, every debug view, UV tiling,
    // Height displacement and environment controls. These are plain-state checks;
    // the D3D renderer contract is validated separately by Qiewer's source/runtime tests.
    PreviewState preview = DefaultPreviewState();
    assert(preview.shape == PreviewShape::Sphere);
    for (PreviewShape shape : {PreviewShape::Sphere, PreviewShape::Plane, PreviewShape::Cube, PreviewShape::Cylinder}) {
        preview.shape = shape;
        assert(preview.shape == shape);
    }
    for (ViewMode mode : {ViewMode::Pbr, ViewMode::Diffuse, ViewMode::Normal, ViewMode::Roughness,
                          ViewMode::Ao, ViewMode::Metallic, ViewMode::Height}) {
        preview.viewMode = mode;
        assert(preview.viewMode == mode);
    }
    preview.uvTiling = 4.0f;
    preview.displacementScale = 0.23f;
    preview.hdrRotationDeg = 90.0f;
    preview.environmentIntensity = 1.8f;
    preview.showEnvironmentBackground = true;
    assert(preview.uvTiling == 4.0f && preview.displacementScale == 0.23f);
    assert(preview.hdrRotationDeg == 90.0f && preview.environmentIntensity == 1.8f);
    assert(preview.showEnvironmentBackground);

    // Portable TGA single export and dependency-free ZIP bundle.
    std::vector<EncodedFile> encoded;
    ExportOptions ex;
    ex.projectName = "TestMaterial";
    ex.format = ExportFormat::Tga;
    ex.includeUniformMetallic = true;
    std::string error;
    assert(EncodeMapSet(out, ex, encoded, &error));
    assert(encoded.size() == 6u);
    assert(encoded.front().filename == "TestMaterial_Diffuse.tga");
    assert(encoded.front().bytes.size() > 18u && encoded.front().bytes[2] == 2u);
    std::vector<std::uint8_t> zip;
    assert(BuildZipBundle(encoded, "TestMaterial", zip, &error));
    assert(zip.size() > 22u && zip[0] == 'P' && zip[1] == 'K' && zip[2] == 3 && zip[3] == 4);

    int cancelChecks = 0;
    Result cancelledOut;
    const bool completed = Generate(view, AllMaps(), params, cancelledOut, [&]() { return ++cancelChecks > 2; });
    assert(!completed);

    std::cout << "pbr_generator_tests: OK\n";
    return 0;
}
