#include <qiewer_preview/asset_loaders.h>
#include <qiewer_preview/optimize/model_exporter.h>
#include <qiewer_preview/optimize/model_optimize_pipeline.h>

#include "../preview/src/optimize/instant_remesher_internal.h"

#include <Windows.h>
#include <objbase.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using namespace qiewer::preview;
using namespace qiewer::preview::optimize;

namespace {

constexpr float kPi = 3.14159265358979323846f;

#define CHECK(cond, msg)                                                                  \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::cerr << "[FAIL] " << msg << " (line " << __LINE__ << ")\n";              \
            return 1;                                                                     \
        }                                                                                 \
    } while (0)

ModelData MakeUvSphere(int segs, int rings, bool splitEveryTri, bool addTexture) {
    ModelData m{};
    m.sourcePath = addTexture ? L"test_sphere.glb" : L"test_sphere.obj";
    m.formatLabel = addTexture ? L"GLB" : L"OBJ";

    std::vector<Vertex> baseVerts;
    std::vector<std::uint32_t> baseIdx;
    for (int y = 0; y <= rings; ++y) {
        const float v = static_cast<float>(y) / static_cast<float>(rings);
        const float phi = v * kPi;
        for (int x = 0; x <= segs; ++x) {
            const float u = static_cast<float>(x) / static_cast<float>(segs);
            const float th = u * 2.0f * kPi;
            Vertex vx{};
            vx.position = {std::sin(phi) * std::cos(th), std::cos(phi), std::sin(phi) * std::sin(th)};
            vx.normal = vx.position;
            vx.uv0 = {u, v};
            vx.uv1 = vx.uv0;
            vx.tangent = {-std::sin(th), 0.0f, std::cos(th), 1.0f};
            baseVerts.push_back(vx);
        }
    }
    for (int y = 0; y < rings; ++y) {
        for (int x = 0; x < segs; ++x) {
            const std::uint32_t a = static_cast<std::uint32_t>(y * (segs + 1) + x);
            const std::uint32_t b = a + 1u;
            const std::uint32_t c = static_cast<std::uint32_t>((y + 1) * (segs + 1) + x);
            const std::uint32_t d = c + 1u;
            if (y > 0) {
                baseIdx.insert(baseIdx.end(), {a, b, c});
            }
            if (y < rings - 1) {
                baseIdx.insert(baseIdx.end(), {b, d, c});
            }
        }
    }

    if (splitEveryTri) {
        // Deliberately explode vertices like a fragmented-UV AI mesh!
        m.vertices.reserve(baseIdx.size());
        m.indices.reserve(baseIdx.size());
        for (std::size_t i = 0; i < baseIdx.size(); ++i) {
            m.vertices.push_back(baseVerts[baseIdx[i]]);
            m.indices.push_back(static_cast<std::uint32_t>(i));
        }
    } else {
        m.vertices = std::move(baseVerts);
        m.indices = std::move(baseIdx);
    }

    // Add 1 degenerate triangle to verify cleanup removes it
    const std::uint32_t d0 = static_cast<std::uint32_t>(m.vertices.size());
    m.vertices.push_back(m.vertices[0]);
    m.indices.insert(m.indices.end(), {d0, d0, d0});

    MaterialData mat{};
    mat.baseColor = {0.8f, 0.7f, 0.6f, 1.0f};
    mat.roughness = 0.4f;
    mat.metallic = 0.1f;

    if (addTexture) {
        constexpr int kW = 256;
        constexpr int kH = 256;
        auto baseTex = std::make_shared<TextureImageData>();
        baseTex->width = kW;
        baseTex->height = kH;
        baseTex->storage = TextureStorage::Rgba8;
        baseTex->rgba8.resize(static_cast<std::size_t>(kW) * kH * 4u);

        auto mrTex = std::make_shared<TextureImageData>();
        mrTex->width = kW;
        mrTex->height = kH;
        mrTex->storage = TextureStorage::Rgba8;
        mrTex->rgba8.resize(static_cast<std::size_t>(kW) * kH * 4u);

        for (int y = 0; y < kH; ++y) {
            for (int x = 0; x < kW; ++x) {
                const std::size_t o = (static_cast<std::size_t>(y) * kW + x) * 4u;
                // Distinct color bands: upper hemisphere rich blue, lower hemisphere warm gold
                const bool upper = y < (kH / 2);
                baseTex->rgba8[o + 0u] = upper ? 42u : 210u;
                baseTex->rgba8[o + 1u] = upper ? 76u : 175u;
                baseTex->rgba8[o + 2u] = upper ? 158u : 68u;
                baseTex->rgba8[o + 3u] = 255u;

                mrTex->rgba8[o + 0u] = 255u;
                mrTex->rgba8[o + 1u] = upper ? 180u : 80u;  // Roughness (G)
                mrTex->rgba8[o + 2u] = upper ? 20u : 220u;  // Metallic (B)
                mrTex->rgba8[o + 3u] = 255u;
            }
        }
        mat.baseColor = {1.0f, 1.0f, 1.0f, 1.0f};
        mat.roughness = 1.0f;
        mat.metallic = 1.0f;
        mat.baseColorTexture = baseTex;
        mat.roughnessTexture = mrTex;
        mat.roughnessSampling.channel = 1u;
        mat.metallicTexture = mrTex;
        mat.metallicSampling.channel = 2u;
    }

    m.materials.push_back(std::move(mat));
    m.submeshes.push_back({0u, static_cast<std::uint32_t>(m.indices.size()), 0u, {}});
    m.boundsMin = {-1.0f, -1.0f, -1.0f};
    m.boundsMax = {1.0f, 1.0f, 1.0f};
    return m;
}

int TestUntexturedFastPathAndFormats(const std::filesystem::path& tmpDir) {
    ModelData sphere = MakeUvSphere(36, 24, true, false);
    const ModelTextureSummary sum = AnalyzeModelTextures(sphere);
    CHECK(sum.hasAnyTexture == 0u, "Untextured sphere must report hasAnyTexture == 0");

    // Verify smart default export format matrix
    CHECK(ResolveDefaultExportFormat(L"a.glb", sum) == ModelExportFormat::Glb, "glb -> glb");
    CHECK(ResolveDefaultExportFormat(L"a.stl", sum) == ModelExportFormat::Stl, "stl -> stl");
    CHECK(ResolveDefaultExportFormat(L"a.obj", sum) == ModelExportFormat::Obj, "untextured obj -> obj");
    CHECK(ResolveDefaultExportFormat(L"a.fbx", sum) == ModelExportFormat::Glb, "fbx -> glb");
    ModelTextureSummary texSum = sum;
    texSum.hasAnyTexture = 1u;
    CHECK(ResolveDefaultExportFormat(L"a.obj", texSum) == ModelExportFormat::Glb, "textured obj -> glb");

    // Run untextured pipeline with QuadDominant + X-symmetry
    ModelOptimizeOptions opt = DefaultModelOptimizeOptions(sphere.indices.size() / 3u, sum);
    opt.faceType = OptimizeFaceType::QuadDominant;
    opt.targetTriangles = 400u;
    opt.symmetryAxis = OptimizeSymmetryAxis::X;
    opt.taubinSmooth = true;
    opt.taubinIterations = 1u;

    OptimizedModelResult res{};
    std::wstring err;
    CHECK(RunModelOptimizePipeline(sphere, opt, res, err), "Untextured optimize pipeline failed");
    CHECK(res.stats.skippedUvAndBake, "Untextured model must skip UV unwrap and texture baking");
    CHECK(res.stats.uvChartCount == 0u, "Untextured model must not generate UV charts");
    CHECK(res.stats.weldedVertices > 1000u, "Weld pass must merge exploded duplicate vertices");
    CHECK(res.stats.removedDegenerateTriangles >= 1u, "Degenerate triangle must be removed");
    CHECK(res.stats.usedSymmetry, "Symmetry pass must execute");
    CHECK(res.stats.usedQuadDominant && res.stats.outputQuads > 20u, "Quad-dominant pass must produce quads");
    CHECK(res.stats.outputTriangles < sphere.indices.size() / 3u / 2u, "Triangle count must be reduced");

    // Export OBJ (with quads!), STL, and GLB and verify reload
    const auto objPath = tmpDir / L"untextured_quad.obj";
    const auto stlPath = tmpDir / L"untextured.stl";
    const auto glbPath = tmpDir / L"untextured.glb";
    CHECK(ExportModelToFile(*res.model, &res.quadFaces, &res.triFaces, objPath.wstring(), ModelExportFormat::Obj, err),
          "OBJ export failed");
    CHECK(ExportModelToFile(*res.model, nullptr, nullptr, stlPath.wstring(), ModelExportFormat::Stl, err),
          "STL export failed");
    CHECK(ExportModelToFile(*res.model, nullptr, nullptr, glbPath.wstring(), ModelExportFormat::Glb, err),
          "GLB export failed");

    ModelData reloadedObj{}, reloadedStl{}, reloadedGlb{};
    CHECK(LoadModelAsset(objPath.wstring(), reloadedObj, err) && !reloadedObj.empty(), "Reload OBJ failed");
    CHECK(reloadedObj.sourceFaces.quads == res.stats.outputQuads, "OBJ must preserve exact quad count");
    CHECK(LoadModelAsset(stlPath.wstring(), reloadedStl, err) && !reloadedStl.empty(), "Reload STL failed");
    CHECK(LoadModelAsset(glbPath.wstring(), reloadedGlb, err) && !reloadedGlb.empty(), "Reload GLB failed");

    std::cout << "[PASS] Untextured fast path, symmetry, quads, and OBJ/STL/GLB export\n";
    return 0;
}

int TestTexturedUnlitTransferAndExport(const std::filesystem::path& tmpDir) {
    ModelData sphere = MakeUvSphere(36, 24, true, true);
    const ModelTextureSummary sum = AnalyzeModelTextures(sphere);
    CHECK(sum.hasAnyTexture == 1u, "Textured sphere must report hasAnyTexture == 1");
    CHECK(sum.HasChannel(kTexChannelBaseColor), "Must detect BaseColor");
    CHECK(sum.HasChannel(kTexChannelRoughness) && sum.HasChannel(kTexChannelMetallic), "Must detect MR");

    ModelOptimizeOptions opt = DefaultModelOptimizeOptions(sphere.indices.size() / 3u, sum);
    opt.targetTriangles = 400u;
    opt.targetTextureSize = 512u;
    opt.edgePaddingPx = 8u;
    opt.bakeBaseColor = true;
    opt.bakeMetallicRoughness = true;
    opt.bakeNormal = true;

    OptimizedModelResult res{};
    std::wstring err;
    CHECK(RunModelOptimizePipeline(sphere, opt, res, err), "Textured optimize pipeline failed");
    CHECK(!res.stats.skippedUvAndBake, "Textured model must run UV + bake");
    CHECK(res.stats.uvChartCount > 0u, "xatlas must generate UV charts");
    CHECK(res.model && !res.model->materials.empty(), "Result model must have material");

    const auto& outMat = res.model->materials[0];
    CHECK(outMat.baseColorTexture && !outMat.baseColorTexture->empty(), "Must bake BaseColor");
    CHECK(outMat.roughnessTexture && !outMat.roughnessTexture->empty(), "Must bake Roughness");
    CHECK(outMat.normalTexture && !outMat.normalTexture->empty(), "Must bake Normal");

    // Verify ZERO lighting / ZERO gamma distortion: sample non-black baked BaseColor average
    // Original texture is 50% (42,76,158) and 50% (210,175,68) -> expected mean ~(126, 125.5, 113)
    double sumR = 0.0, sumG = 0.0, sumB = 0.0;
    std::size_t count = 0u;
    const auto& px = outMat.baseColorTexture->rgba8;
    for (std::size_t i = 0; i + 3u < px.size(); i += 4u) {
        if (px[i] + px[i + 1u] + px[i + 2u] > 15u) {
            sumR += px[i + 0u];
            sumG += px[i + 1u];
            sumB += px[i + 2u];
            ++count;
        }
    }
    CHECK(count > 10000u, "Baked BaseColor must cover significant UV area");
    const double avgR = sumR / static_cast<double>(count);
    const double avgG = sumG / static_cast<double>(count);
    const double avgB = sumB / static_cast<double>(count);
    CHECK(std::abs(avgR - 126.0) < 15.0 && std::abs(avgG - 125.5) < 15.0 && std::abs(avgB - 113.0) < 15.0,
          "Unlit BaseColor mean drifted unexpectedly (possible gamma/lighting error)");

    // Export GLB and verify reload preserves textures & mesh
    const auto glbPath = tmpDir / L"textured_optimized.glb";
    CHECK(ExportModelToFile(*res.model, nullptr, nullptr, glbPath.wstring(), ModelExportFormat::Glb, err),
          "Textured GLB export failed");
    ModelData reloaded{};
    CHECK(LoadModelAsset(glbPath.wstring(), reloaded, err) && !reloaded.empty(), "Reload textured GLB failed");
    const std::size_t rMatIdx = !reloaded.submeshes.empty() ? reloaded.submeshes[0].materialIndex : 0u;
    CHECK(rMatIdx < reloaded.materials.size() && reloaded.materials[rMatIdx].baseColorTexture &&
          !reloaded.materials[rMatIdx].baseColorTexture->empty(),
          "Reloaded GLB must preserve BaseColor texture");
    CHECK(reloaded.materials[rMatIdx].normalTexture && !reloaded.materials[rMatIdx].normalTexture->empty(),
          "Reloaded GLB must preserve Normal texture");

    std::cout << "[PASS] Textured unlit transfer (charts=" << res.stats.uvChartCount
              << ", avgRGB=" << avgR << "," << avgG << "," << avgB
              << ", tris=" << res.stats.inputTriangles << "->" << res.stats.outputTriangles << ")\n";
    return 0;
}

int TestCancellation() {
    ModelData sphere = MakeUvSphere(36, 24, true, true);
    ModelOptimizeOptions opt{};
    opt.targetTriangles = 400u;
    OptimizedModelResult res{};
    std::wstring err;
    int calls = 0;
    const bool ok = RunModelOptimizePipeline(
        sphere, opt, res, err,
        [&]() { return ++calls >= 2; });
    CHECK(!ok, "Cancelled optimization must return false");
    std::cout << "[PASS] Cooperative cancellation\n";
    return 0;
}

int TestDynamicRetopoPlanAndGuidance() {
    // 1. Large textured model (~500k): max == orig, distinct dynamic presets
    const auto planLarge = BuildRetopoTargetPlan(498942u, true);
    CHECK(planLarge.maxTarget == 498942u, "Large model maxTarget must equal source triangles");
    CHECK(planLarge.minTarget <= planLarge.presetLow &&
          planLarge.presetLow < planLarge.presetBalanced &&
          planLarge.presetBalanced < planLarge.presetHigh &&
          planLarge.presetHigh <= planLarge.maxTarget,
          "Large model presets must be strictly ordered within [min, max]");
    ModelTextureSummary texSum{};
    texSum.hasAnyTexture = 1u;
    const auto defLarge = DefaultModelOptimizeOptions(498942u, texSum);
    CHECK(defLarge.targetTriangles == planLarge.presetBalanced, "Default target should match balanced preset");

    // 2. Medium, small, tiny models
    for (const std::uint64_t n : {100000ull, 20000ull, 4000ull, 500ull}) {
        const auto p = BuildRetopoTargetPlan(n, n >= 20000ull);
        CHECK(p.maxTarget == n, "Plan maxTarget must match source triangles");
        CHECK(p.minTarget <= p.presetLow && p.presetLow < p.presetBalanced &&
              p.presetBalanced < p.presetHigh && p.presetHigh <= p.maxTarget,
              "Plan presets must remain strictly ordered for every model scale");
    }

    // 3. Texture-baking risk guidance
    ModelOptimizeOptions opt = defLarge;
    opt.targetTriangles = 5000u;
    const auto gRisk = EvaluateRetopoGuidance(498942u, opt, true);
    CHECK(gRisk.level == RetopoGuidanceLevel::BakeRisk, "5k on 500k textured model must warn BakeRisk");
    CHECK(gRisk.suggestedMinTris == planLarge.safeBakeMin, "Suggested floor must match safeBakeMin");

    // Applying suggested floor clears BakeRisk
    opt.targetTriangles = gRisk.suggestedMinTris;
    const auto gApplied = EvaluateRetopoGuidance(498942u, opt, true);
    CHECK(gApplied.level != RetopoGuidanceLevel::BakeRisk, "Applying suggested min must clear BakeRisk");

    // Balanced preset -> Optimal; High -> HighDetail
    opt.targetTriangles = planLarge.presetBalanced;
    CHECK(EvaluateRetopoGuidance(498942u, opt, true).level == RetopoGuidanceLevel::Optimal,
          "Balanced preset must be Optimal");
    opt.targetTriangles = 350000u;
    CHECK(EvaluateRetopoGuidance(498942u, opt, true).level == RetopoGuidanceLevel::HighDetail,
          ">55% faces must be HighDetail");

    // Bake disabled or untextured must not emit BakeRisk
    opt.targetTriangles = 8000u;
    opt.enableBake = false;
    CHECK(EvaluateRetopoGuidance(498942u, opt, true).level != RetopoGuidanceLevel::BakeRisk,
          "Bake off must not warn BakeRisk");
    opt.enableBake = true;
    CHECK(EvaluateRetopoGuidance(498942u, opt, false).level != RetopoGuidanceLevel::BakeRisk,
          "Untextured model must not warn BakeRisk");

    // Ratio mode also triggers BakeRisk when effective triangle count falls below safeBakeMin
    opt.useRatio = true;
    opt.targetRatio = 0.01f; // ~4989 tris
    const auto gRatioRisk = EvaluateRetopoGuidance(498942u, opt, true);
    CHECK(gRatioRisk.effectiveTargetTris == 4989u && gRatioRisk.level == RetopoGuidanceLevel::BakeRisk,
          "Ratio mode 1% on 500k textured model must compute ~5k and trigger BakeRisk");

    std::cout << "[PASS] Dynamic retopo plan & texture-bake guidance\n";
    return 0;
}

ModelData MakeSubdividedCube(int divPerEdge) {
    ModelData m{};
    m.sourcePath = L"test_cube.obj";
    m.formatLabel = L"OBJ";

    struct FaceDef {
        DirectX::XMFLOAT3 origin;
        DirectX::XMFLOAT3 uAxis;
        DirectX::XMFLOAT3 vAxis;
        DirectX::XMFLOAT3 normal;
    };
    const FaceDef faces[6] = {
        {{-1.0f, -1.0f,  1.0f}, { 2.0f, 0.0f, 0.0f}, {0.0f, 2.0f, 0.0f}, { 0.0f,  0.0f,  1.0f}},
        {{ 1.0f, -1.0f, -1.0f}, {-2.0f, 0.0f, 0.0f}, {0.0f, 2.0f, 0.0f}, { 0.0f,  0.0f, -1.0f}},
        {{ 1.0f, -1.0f,  1.0f}, { 0.0f, 0.0f,-2.0f}, {0.0f, 2.0f, 0.0f}, { 1.0f,  0.0f,  0.0f}},
        {{-1.0f, -1.0f, -1.0f}, { 0.0f, 0.0f, 2.0f}, {0.0f, 2.0f, 0.0f}, {-1.0f,  0.0f,  0.0f}},
        {{-1.0f,  1.0f,  1.0f}, { 2.0f, 0.0f, 0.0f}, {0.0f, 0.0f,-2.0f}, { 0.0f,  1.0f,  0.0f}},
        {{-1.0f, -1.0f, -1.0f}, { 2.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 2.0f}, { 0.0f, -1.0f,  0.0f}},
    };

    for (int f = 0; f < 6; ++f) {
        const std::uint32_t base = static_cast<std::uint32_t>(m.vertices.size());
        for (int iy = 0; iy <= divPerEdge; ++iy) {
            const float ty = static_cast<float>(iy) / static_cast<float>(divPerEdge);
            for (int ix = 0; ix <= divPerEdge; ++ix) {
                const float tx = static_cast<float>(ix) / static_cast<float>(divPerEdge);
                Vertex v{};
                v.position = {
                    faces[f].origin.x + faces[f].uAxis.x * tx + faces[f].vAxis.x * ty,
                    faces[f].origin.y + faces[f].uAxis.y * tx + faces[f].vAxis.y * ty,
                    faces[f].origin.z + faces[f].uAxis.z * tx + faces[f].vAxis.z * ty,
                };
                v.normal = faces[f].normal;
                v.uv0 = {tx, ty};
                v.uv1 = v.uv0;
                m.vertices.push_back(v);
            }
        }
        for (int iy = 0; iy < divPerEdge; ++iy) {
            for (int ix = 0; ix < divPerEdge; ++ix) {
                const std::uint32_t a = base + static_cast<std::uint32_t>(iy * (divPerEdge + 1) + ix);
                const std::uint32_t b = a + 1u;
                const std::uint32_t c = base + static_cast<std::uint32_t>((iy + 1) * (divPerEdge + 1) + ix);
                const std::uint32_t d = c + 1u;
                m.indices.insert(m.indices.end(), {a, b, d, a, d, c});
            }
        }
    }
    m.materials.push_back({});
    m.submeshes.push_back({0u, static_cast<std::uint32_t>(m.indices.size()), 0u, {}});
    m.boundsMin = {-1.0f, -1.0f, -1.0f};
    m.boundsMax = {1.0f, 1.0f, 1.0f};
    return m;
}

int TestInstantRemeshUniformTriangles6Sy() {
    ModelData sphere = MakeUvSphere(48, 32, false, false);
    const ModelTextureSummary sum = AnalyzeModelTextures(sphere);
    ModelOptimizeOptions opt = DefaultModelOptimizeOptions(sphere.indices.size() / 3u, sum);
    opt.faceType = OptimizeFaceType::Triangles;
    opt.targetTriangles = 600u;

    OptimizedModelResult res{};
    std::wstring err;
    CHECK(RunModelOptimizePipeline(sphere, opt, res, err), "6-Sy uniform triangle pipeline failed");
    CHECK(!res.stats.usedQuadDominant && res.stats.outputQuads == 0u, "6-Sy must output pure triangles");
    CHECK(res.stats.outputTriangles >= 250u && res.stats.outputTriangles <= 1150u,
          "6-Sy triangle count must be near requested target");
    CHECK(res.model->wireframeEdgeIndices.empty(), "Pure triangle mode leaves wireframeEdgeIndices empty");

    double radialErrSum = 0.0;
    for (const auto& v : res.model->vertices) {
        const double r = std::sqrt(
            static_cast<double>(v.position.x) * v.position.x +
            static_cast<double>(v.position.y) * v.position.y +
            static_cast<double>(v.position.z) * v.position.z);
        radialErrSum += std::abs(r - 1.0);
    }
    const double meanRadialErr = radialErrSum / static_cast<double>(res.model->vertices.size());
    CHECK(meanRadialErr < 0.03, "6-Sy sphere must adhere closely to unit sphere");

    // Measure triangle isotropy via mean minimum interior angle (equilateral = 60 deg)
    double minAngleSumDeg = 0.0;
    const std::size_t tc = res.model->indices.size() / 3u;
    for (std::size_t t = 0; t < tc; ++t) {
        const auto& p0 = res.model->vertices[res.model->indices[t * 3u + 0u]].position;
        const auto& p1 = res.model->vertices[res.model->indices[t * 3u + 1u]].position;
        const auto& p2 = res.model->vertices[res.model->indices[t * 3u + 2u]].position;
        auto angleAt = [](const DirectX::XMFLOAT3& o, const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b) {
            const double ax = a.x - o.x, ay = a.y - o.y, az = a.z - o.z;
            const double bx = b.x - o.x, by = b.y - o.y, bz = b.z - o.z;
            const double la = std::sqrt(ax * ax + ay * ay + az * az);
            const double lb = std::sqrt(bx * bx + by * by + bz * bz);
            if (la < 1e-12 || lb < 1e-12) return 0.0;
            const double c = std::clamp((ax * bx + ay * by + az * bz) / (la * lb), -1.0, 1.0);
            return std::acos(c) * (180.0 / 3.14159265358979323846);
        };
        const double m = std::min({angleAt(p0, p1, p2), angleAt(p1, p2, p0), angleAt(p2, p0, p1)});
        minAngleSumDeg += m;
    }
    const double meanMinAngle = minAngleSumDeg / static_cast<double>(tc);
    CHECK(meanMinAngle > 38.0, "6-Sy triangle mesh must achieve high isotropy (mean min angle > 38 deg)");

    std::cout << "[PASS] 6-Sy Uniform Triangles (" << res.stats.outputTriangles
              << " tris, meanMinAngle=" << meanMinAngle
              << " deg, meanRadialErr=" << meanRadialErr << ")\n";
    return 0;
}

int TestStage3SkipProtectionAndBakedQuad() {
    ModelData cleanSphere = MakeUvSphere(36, 24, false, true);
    const ModelTextureSummary sum = AnalyzeModelTextures(cleanSphere);
    ModelOptimizeOptions opt = DefaultModelOptimizeOptions(cleanSphere.indices.size() / 3u, sum);
    opt.faceType = OptimizeFaceType::QuadDominant;
    opt.targetTriangles = 600u;
    opt.enableBake = false; // User turned off Stage 3 texture baking

    OptimizedModelResult res{};
    std::wstring err;
    CHECK(RunModelOptimizePipeline(cleanSphere, opt, res, err), "Retopo with bake disabled failed");
    CHECK(res.stats.skippedUvAndBake, "Stage 3 must be skipped when enableBake=false");
    CHECK(!res.model->materials.empty() && !res.model->materials[0].baseColorTexture,
          "Rebuilt topology without texture bake must clear mismatched original textures");

    ModelData soupSphere = MakeUvSphere(36, 24, true, true);
    opt.enableBake = true;
    opt.targetTextureSize = 256u;
    OptimizedModelResult soupRes{};
    CHECK(RunModelOptimizePipeline(soupSphere, opt, soupRes, err), "Quad retopo + Stage 3 bake failed");
    CHECK(soupRes.stats.usedQuadDominant && soupRes.stats.outputQuads > 50u,
          "Quad retopo must produce clean quad mesh");
    CHECK(soupRes.model->materials[0].baseColorTexture &&
          !soupRes.model->materials[0].baseColorTexture->empty(),
          "Stage 3 bake must succeed on rebuilt quad mesh");

    std::cout << "[PASS] Stage-3 skip protection and quad texture baking\n";
    return 0;
}

struct MeshQualityMetrics final {
    std::size_t totalEdges = 0u;
    std::size_t openEdges = 0u;
    std::size_t nonManifoldEdges = 0u;
    std::size_t windingConflictEdges = 0u;
    std::size_t vertexLinkNonManifoldVertices = 0u;
    std::size_t smallAreaTriangles = 0u;
    std::size_t degenerateTriangles = 0u;
    double medianEdge = 0.0;
    double maxEdge = 0.0;
    double edgeRatio = 0.0;
    double meanMinTriAngleDeg = 0.0;
};

MeshQualityMetrics MeasureMeshQuality(const OptimizedModelResult& res) {
    MeshQualityMetrics qm{};
    const auto& verts = res.model->vertices;
    auto indices = res.model->indices;
    const auto topologyIndex = [&](std::uint32_t index) {
        return res.topologyVertexRepresentatives.empty() ? index : res.topologyVertexRepresentatives.at(index);
    };
    for (auto& index : indices) index = topologyIndex(index);
    if (verts.empty() || indices.size() < 3u) return qm;

    auto packEdge = [](std::uint32_t a, std::uint32_t b) noexcept {
        const std::uint32_t lo = a < b ? a : b;
        const std::uint32_t hi = a < b ? b : a;
        return (static_cast<std::uint64_t>(lo) << 32u) | static_cast<std::uint64_t>(hi);
    };
    auto edgeLen = [&](std::uint32_t a, std::uint32_t b) noexcept {
        const double dx = static_cast<double>(verts[a].position.x) - verts[b].position.x;
        const double dy = static_cast<double>(verts[a].position.y) - verts[b].position.y;
        const double dz = static_cast<double>(verts[a].position.z) - verts[b].position.z;
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    };

    std::unordered_map<std::uint64_t, std::uint32_t> edgeCounts;
    std::unordered_map<std::uint64_t, int> edgeOrientationBalance;
    std::vector<double> edgeLengths;
    auto recordEdge = [&](std::uint32_t a, std::uint32_t b) {
        a = topologyIndex(a); b = topologyIndex(b);
        if (a >= verts.size() || b >= verts.size()) return;
        const std::uint64_t key = packEdge(a, b);
        if (++edgeCounts[key] == 1u) edgeLengths.push_back(edgeLen(a, b));
        edgeOrientationBalance[key] += a < b ? 1 : (a > b ? -1 : 0);
    };
    if (!res.quadFaces.empty()) {
        edgeCounts.reserve(res.quadFaces.size() * 2u + res.triFaces.size() * 2u);
        edgeOrientationBalance.reserve(res.quadFaces.size() * 2u + res.triFaces.size() * 2u);
        for (const auto& q : res.quadFaces) {
            for (int e = 0; e < 4; ++e) {
                const std::uint32_t a = q[e];
                const std::uint32_t b = q[(e + 1) % 4];
                recordEdge(a, b);
            }
        }
        for (const auto& tf : res.triFaces) {
            for (int e = 0; e < 3; ++e) {
                const std::uint32_t a = tf[e];
                const std::uint32_t b = tf[(e + 1) % 3];
                recordEdge(a, b);
            }
        }
    } else {
        const std::size_t tc = indices.size() / 3u;
        edgeCounts.reserve(tc * 2u);
        edgeOrientationBalance.reserve(tc * 2u);
        for (std::size_t t = 0u; t < tc; ++t) {
            const std::uint32_t v[3] = {indices[t * 3u + 0u], indices[t * 3u + 1u], indices[t * 3u + 2u]};
            for (int e = 0; e < 3; ++e) {
                const std::uint32_t a = v[e];
                const std::uint32_t b = v[(e + 1) % 3];
                recordEdge(a, b);
            }
        }
    }

    qm.totalEdges = edgeCounts.size();
    for (const auto& kv : edgeCounts) {
        if (kv.second == 1u) ++qm.openEdges;
        else if (kv.second >= 3u) ++qm.nonManifoldEdges;
        else if (kv.second == 2u && std::abs(edgeOrientationBalance[kv.first]) == 2) {
            ++qm.windingConflictEdges;
        }
    }
    if (!edgeLengths.empty()) {
        std::sort(edgeLengths.begin(), edgeLengths.end());
        qm.medianEdge = edgeLengths[edgeLengths.size() / 2u];
        qm.maxEdge = edgeLengths.back();
        qm.edgeRatio = qm.medianEdge > 1e-12 ? (qm.maxEdge / qm.medianEdge) : 999.0;
    }

    const std::size_t tc = indices.size() / 3u;
    double minX = std::numeric_limits<double>::max();
    double minY = std::numeric_limits<double>::max();
    double minZ = std::numeric_limits<double>::max();
    double maxX = -std::numeric_limits<double>::max();
    double maxY = -std::numeric_limits<double>::max();
    double maxZ = -std::numeric_limits<double>::max();
    for (const auto& vertex : verts) {
        minX = std::min(minX, static_cast<double>(vertex.position.x));
        minY = std::min(minY, static_cast<double>(vertex.position.y));
        minZ = std::min(minZ, static_cast<double>(vertex.position.z));
        maxX = std::max(maxX, static_cast<double>(vertex.position.x));
        maxY = std::max(maxY, static_cast<double>(vertex.position.y));
        maxZ = std::max(maxZ, static_cast<double>(vertex.position.z));
    }
    const double dx = maxX - minX, dy = maxY - minY, dz = maxZ - minZ;
    const double diagSq = dx * dx + dy * dy + dz * dz;
    const double smallAreaDoubleAreaSqThreshold = diagSq * diagSq * 1.0e-24;
    std::vector<std::vector<std::pair<std::uint32_t, std::uint32_t>>> vertexLinkEdges(verts.size());
    double angleSum = 0.0;
    std::size_t angleTriangleCount = 0u;
    for (std::size_t t = 0u; t < tc; ++t) {
        const std::uint32_t i0 = indices[t * 3u + 0u];
        const std::uint32_t i1 = indices[t * 3u + 1u];
        const std::uint32_t i2 = indices[t * 3u + 2u];
        if (i0 >= verts.size() || i1 >= verts.size() || i2 >= verts.size()) {
            ++qm.degenerateTriangles;
            continue;
        }
        const auto& p0 = verts[indices[t * 3u + 0u]].position;
        const auto& p1 = verts[indices[t * 3u + 1u]].position;
        const auto& p2 = verts[indices[t * 3u + 2u]].position;
        const double ux = static_cast<double>(p1.x) - p0.x;
        const double uy = static_cast<double>(p1.y) - p0.y;
        const double uz = static_cast<double>(p1.z) - p0.z;
        const double vx = static_cast<double>(p2.x) - p0.x;
        const double vy = static_cast<double>(p2.y) - p0.y;
        const double vz = static_cast<double>(p2.z) - p0.z;
        const double nx = uy * vz - uz * vy;
        const double ny = uz * vx - ux * vz;
        const double nz = ux * vy - uy * vx;
        const double doubleAreaSq = nx * nx + ny * ny + nz * nz;
        if (!std::isfinite(doubleAreaSq)) {
            ++qm.degenerateTriangles;
            continue;
        }
        if (doubleAreaSq <= smallAreaDoubleAreaSqThreshold) ++qm.smallAreaTriangles;

        const double abx = static_cast<double>(p1.x) - p0.x;
        const double aby = static_cast<double>(p1.y) - p0.y;
        const double abz = static_cast<double>(p1.z) - p0.z;
        const double bcx = static_cast<double>(p2.x) - p1.x;
        const double bcy = static_cast<double>(p2.y) - p1.y;
        const double bcz = static_cast<double>(p2.z) - p1.z;
        const double cax = static_cast<double>(p0.x) - p2.x;
        const double cay = static_cast<double>(p0.y) - p2.y;
        const double caz = static_cast<double>(p0.z) - p2.z;
        const double abSq = abx * abx + aby * aby + abz * abz;
        const double bcSq = bcx * bcx + bcy * bcy + bcz * bcz;
        const double caSq = cax * cax + cay * cay + caz * caz;
        const double maxEdgeLengthSq = std::max({abSq, bcSq, caSq});
        const double localDegenerateDoubleAreaSqThreshold =
            maxEdgeLengthSq * maxEdgeLengthSq * 1.0e-24;
        if (!std::isfinite(maxEdgeLengthSq) ||
            doubleAreaSq <= localDegenerateDoubleAreaSqThreshold) {
            ++qm.degenerateTriangles;
            continue;
        }
        vertexLinkEdges[i0].emplace_back(i1, i2);
        vertexLinkEdges[i1].emplace_back(i2, i0);
        vertexLinkEdges[i2].emplace_back(i0, i1);
        auto angleAt = [](const DirectX::XMFLOAT3& o, const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b) {
            const double ax = a.x - o.x, ay = a.y - o.y, az = a.z - o.z;
            const double bx = b.x - o.x, by = b.y - o.y, bz = b.z - o.z;
            const double la = std::sqrt(ax * ax + ay * ay + az * az);
            const double lb = std::sqrt(bx * bx + by * by + bz * bz);
            if (la < 1e-12 || lb < 1e-12) return 0.0;
            const double c = std::clamp((ax * bx + ay * by + az * bz) / (la * lb), -1.0, 1.0);
            return std::acos(c) * (180.0 / 3.14159265358979323846);
        };
        angleSum += std::min({angleAt(p0, p1, p2), angleAt(p1, p2, p0), angleAt(p2, p0, p1)});
        ++angleTriangleCount;
    }
    if (angleTriangleCount > 0u) qm.meanMinTriAngleDeg = angleSum / static_cast<double>(angleTriangleCount);

    for (const auto& linkEdges : vertexLinkEdges) {
        if (linkEdges.empty()) continue;
        std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> linkAdj;
        linkAdj.reserve(linkEdges.size() * 2u);
        for (const auto& edge : linkEdges) {
            linkAdj[edge.first].push_back(edge.second);
            linkAdj[edge.second].push_back(edge.first);
        }
        bool nonManifoldLink = false;
        std::size_t endpoints = 0u;
        for (const auto& item : linkAdj) {
            if (item.second.size() == 1u) ++endpoints;
            else if (item.second.size() != 2u) nonManifoldLink = true;
        }
        if (endpoints != 0u && endpoints != 2u) nonManifoldLink = true;

        std::unordered_set<std::uint32_t> visited;
        visited.reserve(linkAdj.size());
        std::size_t components = 0u;
        std::vector<std::uint32_t> pending;
        for (const auto& item : linkAdj) {
            if (!visited.insert(item.first).second) continue;
            ++components;
            pending.push_back(item.first);
            while (!pending.empty()) {
                const std::uint32_t current = pending.back();
                pending.pop_back();
                for (const std::uint32_t next : linkAdj[current]) {
                    if (visited.insert(next).second) pending.push_back(next);
                }
            }
        }
        if (components != 1u) nonManifoldLink = true;
        if (nonManifoldLink) ++qm.vertexLinkNonManifoldVertices;
    }
    return qm;
}

int TestMeshQualitySeparatesSmallAreaAndDegenerateTriangles() {
    OptimizedModelResult res{};
    res.model = std::make_shared<ModelData>();
    auto addVertex = [&](float x, float y, float z) {
        Vertex v{};
        v.position = {x, y, z};
        res.model->vertices.push_back(v);
        return static_cast<std::uint32_t>(res.model->vertices.size() - 1u);
    };

    // A large anchor fixes the global scale used by the small-area diagnostic.
    const std::uint32_t anchor0 = addVertex(-1.0f, 0.0f, 0.0f);
    const std::uint32_t anchor1 = addVertex(1.0f, 0.0f, 0.0f);
    const std::uint32_t anchor2 = addVertex(0.0f, 1.7320508f, 0.0f);
    res.model->indices.insert(res.model->indices.end(), {anchor0, anchor1, anchor2});

    // This legal rectangle reproduces the two small R14 faces; each right
    // triangle has a minimum angle near 27.6 degrees despite tiny area.
    const std::uint32_t a = addVertex(-0.13369247317314148f, 0.39253202080726624f, 0.015755580738186836f);
    const std::uint32_t b = addVertex(-0.1336931437253952f, 0.3925333023071289f, 0.015755580738186836f);
    const std::uint32_t c = addVertex(-0.1336931437253952f, 0.39253202080726624f, 0.015755580738186836f);
    const std::uint32_t d = addVertex(-0.13369247317314148f, 0.3925333023071289f, 0.015755580738186836f);
    res.model->indices.insert(res.model->indices.end(), {a, b, c, b, a, d});

    // This large-scale triangle is exactly collinear, so it is a real local
    // geometric degeneracy rather than a legal micro-face.
    const std::uint32_t line0 = addVertex(-0.9f, 0.8f, 0.5f);
    const std::uint32_t line1 = addVertex(0.0f, 0.8f, 0.5f);
    const std::uint32_t line2 = addVertex(0.9f, 0.8f, 0.5f);
    res.model->indices.insert(res.model->indices.end(), {line0, line1, line2});

    const MeshQualityMetrics quality = MeasureMeshQuality(res);
    CHECK(quality.smallAreaTriangles == 3u,
          "Global-scale small-area metric must report the two legal quad triangles and the collinear face");
    CHECK(quality.degenerateTriangles == 1u,
          "Only the truly collinear face must be counted as locally degenerate");
    CHECK(quality.meanMinTriAngleDeg > 38.0 && quality.meanMinTriAngleDeg < 39.0,
          "Angle statistics must include both legal small faces and exclude the collinear face");

    std::cout << "[PASS] Mesh quality separates small-area and degenerate triangles"
              << " (smallArea=" << quality.smallAreaTriangles
              << ", degenerate=" << quality.degenerateTriangles
              << ", meanMinAngle=" << quality.meanMinTriAngleDeg << ")\n";
    return 0;
}

ModelData MakeMixedDensitySculptureOnPlinth() {
    ModelData m{};
    m.sourcePath = L"mixed_density.obj";
    m.formatLabel = L"OBJ";

    // Component 1: Very dense sculpted bumpy organic mesh (~12k tris)
    const int segs = 96;
    const int rings = 64;
    for (int y = 0; y <= rings; ++y) {
        const float v = static_cast<float>(y) / static_cast<float>(rings);
        const float phi = v * kPi;
        for (int x = 0; x <= segs; ++x) {
            const float u = static_cast<float>(x) / static_cast<float>(segs);
            const float th = u * 2.0f * kPi;
            const float bump = 1.0f + 0.14f * std::sin(5.0f * th) * std::sin(4.0f * phi);
            Vertex vx{};
            vx.position = {
                bump * 1.4f * std::sin(phi) * std::cos(th),
                bump * 0.75f * std::cos(phi) + 0.85f,
                bump * 0.75f * std::sin(phi) * std::sin(th),
            };
            vx.normal = {0.0f, 1.0f, 0.0f};
            vx.uv0 = {u, v};
            vx.uv1 = vx.uv0;
            m.vertices.push_back(vx);
        }
    }
    for (int y = 0; y < rings; ++y) {
        for (int x = 0; x < segs; ++x) {
            const std::uint32_t a = static_cast<std::uint32_t>(y * (segs + 1) + x);
            const std::uint32_t b = a + 1u;
            const std::uint32_t c = static_cast<std::uint32_t>((y + 1) * (segs + 1) + x);
            const std::uint32_t d = c + 1u;
            if (y > 0) m.indices.insert(m.indices.end(), {a, b, c});
            if (y < rings - 1) m.indices.insert(m.indices.end(), {b, d, c});
        }
    }

    // Component 2: Very coarse flat rectangular plinth base (only 24 tris!)
    const std::uint32_t baseV = static_cast<std::uint32_t>(m.vertices.size());
    ModelData box = MakeSubdividedCube(1);
    for (const auto& bv : box.vertices) {
        Vertex vx = bv;
        vx.position = {bv.position.x * 2.0f, bv.position.y * 0.18f - 0.18f, bv.position.z * 1.1f};
        m.vertices.push_back(vx);
    }
    for (std::uint32_t ix : box.indices) m.indices.push_back(baseV + ix);

    m.materials.push_back({});
    m.submeshes.push_back({0u, static_cast<std::uint32_t>(m.indices.size()), 0u, {}});
    m.boundsMin = {-2.0f, -0.36f, -1.1f};
    m.boundsMax = {2.0f, 1.7f, 1.1f};
    return m;
}

int TestMixedDensitySculptureOnFlatBase() {
    ModelData mixed = MakeMixedDensitySculptureOnPlinth();
    const ModelTextureSummary sum = AnalyzeModelTextures(mixed);
    std::wstring err;

    // 4-Sy Pure Quad
    {
        ModelOptimizeOptions opt = DefaultModelOptimizeOptions(mixed.indices.size() / 3u, sum);
        opt.faceType = OptimizeFaceType::QuadDominant;
        opt.targetTriangles = 2400u;
        opt.preserveSharpEdges = true;
        opt.sharpAngleDeg = 45.0f;

        OptimizedModelResult res{};
        CHECK(RunModelOptimizePipeline(mixed, opt, res, err), "Mixed-density 4-Sy failed");
        const MeshQualityMetrics qm = MeasureMeshQuality(res);
        std::cout << "[MIXED 4-Sy] quads=" << res.stats.outputQuads
                  << " tris=" << res.stats.outputTriangles
                  << " open=" << qm.openEdges << "/" << qm.totalEdges
                  << " nonManifold=" << qm.nonManifoldEdges
                  << " edgeRatio=" << qm.edgeRatio << "\n";
        CHECK(res.stats.outputQuads >= 400u, "Mixed-density 4-Sy must produce sufficient quads");
        CHECK(qm.nonManifoldEdges == 0u, "Mixed-density 4-Sy must have 0 non-manifold edges");
        CHECK(qm.openEdges * 50u <= qm.totalEdges, "Mixed-density 4-Sy must have <2% open edges (no holes in flat base)");
        CHECK(qm.edgeRatio < 4.0, "Mixed-density 4-Sy must not create long slice chords");
    }

    // 6-Sy Uniform Triangles
    {
        ModelOptimizeOptions opt = DefaultModelOptimizeOptions(mixed.indices.size() / 3u, sum);
        opt.faceType = OptimizeFaceType::Triangles;
        opt.targetTriangles = 2400u;
        opt.preserveSharpEdges = true;
        opt.sharpAngleDeg = 45.0f;

        OptimizedModelResult res{};
        CHECK(RunModelOptimizePipeline(mixed, opt, res, err), "Mixed-density 6-Sy failed");
        const MeshQualityMetrics qm = MeasureMeshQuality(res);
        std::cout << "[MIXED 6-Sy] tris=" << res.stats.outputTriangles
                  << " open=" << qm.openEdges << "/" << qm.totalEdges
                  << " nonManifold=" << qm.nonManifoldEdges
                  << " edgeRatio=" << qm.edgeRatio
                  << " meanMinAngle=" << qm.meanMinTriAngleDeg << " deg\n";
        CHECK(qm.nonManifoldEdges == 0u, "Mixed-density 6-Sy must have 0 non-manifold edges");
        CHECK(qm.openEdges * 50u <= qm.totalEdges, "Mixed-density 6-Sy must have <2% open edges");
        CHECK(qm.edgeRatio < 4.0, "Mixed-density 6-Sy must not create long slice chords");
        CHECK(qm.meanMinTriAngleDeg > 42.0, "Mixed-density 6-Sy must have high triangle isotropy");
    }

    std::cout << "[PASS] Mixed-density sculpture + sparse flat plinth base\n";
    return 0;
}

int TestInstantRemeshQuadDominantAndWireframe(const std::filesystem::path& tmpDir) {
    ModelData sphere = MakeUvSphere(48, 32, false, false);
    const ModelTextureSummary sum = AnalyzeModelTextures(sphere);
    ModelOptimizeOptions opt = DefaultModelOptimizeOptions(sphere.indices.size() / 3u, sum);
    opt.faceType = OptimizeFaceType::QuadDominant;
    opt.targetTriangles = 800u; // Source-preserving 4-Sy may retain triangle faces.

    OptimizedModelResult res{};
    std::wstring err;
    CHECK(RunModelOptimizePipeline(sphere, opt, res, err), "4-Sy quad-dominant pipeline failed");
    CHECK(res.stats.usedQuadDominant, "Must mark usedQuadDominant");
    CHECK(res.stats.outputQuads >= 150u, "Quad-dominant mode must generate sufficient quads");
    CHECK(res.quadFaces.size() == res.stats.outputQuads &&
          res.triFaces.size() + 2u * res.quadFaces.size() == res.stats.outputTriangles,
          "Quad-dominant output must report its retained triangle and quad faces consistently");
    CHECK(!res.model->wireframeEdgeIndices.empty(), "Quad wireframe edge indices must be populated");

    const MeshQualityMetrics topology = MeasureMeshQuality(res);
    CHECK(topology.openEdges == 0u, "Quad-dominant sphere must remain closed");
    CHECK(topology.nonManifoldEdges == 0u, "Quad-dominant sphere must have no non-manifold edges");
    CHECK(topology.vertexLinkNonManifoldVertices == 0u, "Quad-dominant sphere must have manifold vertex links");
    CHECK(topology.windingConflictEdges == 0u, "Quad-dominant sphere must have consistent winding");
    CHECK(topology.degenerateTriangles == 0u, "Quad-dominant sphere must have no degenerate triangles");

    // Closed mixed polygon mesh has E = (3*T + 4*Q) / 2 boundary edges.
    // Extra edges indicate that internal quad diagonals leaked into the wireframe.
    const std::size_t edgeCount = res.model->wireframeEdgeIndices.size() / 2u;
    const std::uint64_t polygonSideCount =
        3ull * static_cast<std::uint64_t>(res.triFaces.size()) +
        4ull * static_cast<std::uint64_t>(res.quadFaces.size());
    const std::size_t maxWireEdges = static_cast<std::size_t>(polygonSideCount / 2u) + 32u;
    CHECK(edgeCount <= maxWireEdges,
          "Wireframe edge buffer must not include internal quad diagonals");

    double radialErrSum = 0.0;
    for (const auto& v : res.model->vertices) {
        const double r = std::sqrt(
            static_cast<double>(v.position.x) * v.position.x +
            static_cast<double>(v.position.y) * v.position.y +
            static_cast<double>(v.position.z) * v.position.z);
        radialErrSum += std::abs(r - 1.0);
    }
    const double meanRadialErr = radialErrSum / static_cast<double>(res.model->vertices.size());
    CHECK(meanRadialErr < 0.03, "4-Sy quad-dominant sphere must adhere closely to unit sphere");

    const auto objPath = tmpDir / L"instant_quad_dominant.obj";
    CHECK(ExportModelToFile(*res.model, &res.quadFaces, &res.triFaces, objPath.wstring(), ModelExportFormat::Obj, err),
          "4-Sy quad-dominant OBJ export failed");
    ModelData reloaded{};
    CHECK(LoadModelAsset(objPath.wstring(), reloaded, err) && !reloaded.empty(), "Reload 4-Sy quad-dominant OBJ failed");
    CHECK(reloaded.sourceFaces.quads == res.stats.outputQuads, "Reloaded OBJ must preserve quad count");
    CHECK(!reloaded.wireframeEdgeIndices.empty(), "Reloaded quad OBJ must populate wireframeEdgeIndices");

    std::cout << "[PASS] 4-Sy Quad-Dominant (" << res.stats.outputQuads
              << " quads, " << res.stats.outputTriangles << " tris, wireEdges=" << edgeCount
              << ", meanRadialErr=" << meanRadialErr << ")\n";
    return 0;
}

// Absolute counts and angle targets describe the reproducible mixed-density
// fixture. For a supplied scan, feature protection can exceed the soft budget.
// Measure that case against its own cleanup and verify topology independently.
int TestGlbRetopoQuality(const std::filesystem::path& path, bool referenceFixture) {
    ModelData src{};
    std::wstring err;
    CHECK(LoadModelAsset(path.wstring(), src, err) && !src.empty(), "Failed to load GLB quality fixture");
    const ModelTextureSummary sum = AnalyzeModelTextures(src);
    double inputOpenRatio = 0.0;
    double cleanAngle = 0.0;
    std::uint64_t cleanTriangles = 0u;
    {
        OptimizedModelResult cleanOnly{};
        ModelOptimizeOptions copt = DefaultModelOptimizeOptions(src.indices.size() / 3u, sum);
        copt.enableRetopo = false;
        copt.enableBake = false;
        CHECK(RunModelOptimizePipeline(src, copt, cleanOnly, err) && cleanOnly.model,
              "Failed to prepare GLB cleanup comparison");
        const MeshQualityMetrics cqm = MeasureMeshQuality(cleanOnly);
        cleanTriangles = cleanOnly.stats.outputTriangles;
        cleanAngle = cqm.meanMinTriAngleDeg;
        inputOpenRatio = cqm.totalEdges > 0u
            ? static_cast<double>(cqm.openEdges) / static_cast<double>(cqm.totalEdges)
            : 0.0;
        std::cout << "[GLB CLEAN INPUT] tris=" << cleanOnly.stats.outputTriangles
                  << " open=" << cqm.openEdges << "/" << cqm.totalEdges
                  << " nonManifold=" << cqm.nonManifoldEdges << "\n";
    }
    const double maxAllowedOpenRatio = std::max(0.05, inputOpenRatio);

    const auto checkTopology = [](const MeshQualityMetrics& quality) {
        return quality.totalEdges > 0u && quality.vertexLinkNonManifoldVertices == 0u &&
            quality.windingConflictEdges == 0u && quality.degenerateTriangles == 0u;
    };

    // 4-Sy Quad-Dominant
    {
        ModelOptimizeOptions opt = DefaultModelOptimizeOptions(src.indices.size() / 3u, sum);
        opt.faceType = OptimizeFaceType::QuadDominant;
        opt.targetTriangles = 8000u;
        opt.preserveSharpEdges = true;
        opt.sharpAngleDeg = 45.0f;
        opt.enableBake = false;

        OptimizedModelResult res{};
        CHECK(RunModelOptimizePipeline(src, opt, res, err), "GLB 4-Sy failed");
        const MeshQualityMetrics qm = MeasureMeshQuality(res);
        const double openRatio = qm.totalEdges > 0u
            ? static_cast<double>(qm.openEdges) / static_cast<double>(qm.totalEdges)
            : 1.0;
        std::cout << "[GLB 4-Sy] inTris=" << (src.indices.size() / 3u)
                  << " outQuads=" << res.stats.outputQuads
                  << " remTris=" << res.triFaces.size()
                  << " open=" << qm.openEdges << "/" << qm.totalEdges
                  << " nonManifold=" << qm.nonManifoldEdges
                  << " edgeRatio=" << qm.edgeRatio
                  << " ms=" << res.stats.elapsedMs << "\n";
        CHECK(checkTopology(qm), "GLB 4-Sy has invalid vertex fans, winding or degenerate faces");
        if (referenceFixture) {
            CHECK(res.stats.outputQuads >= 1600u && res.stats.outputQuads <= 8000u,
                  "GLB 4-Sy quad count out of expected range");
        } else {
            CHECK(res.stats.outputQuads > 0u && res.stats.outputTriangles < cleanTriangles &&
                  res.quadFaces.size() + res.triFaces.size() < res.stats.inputTriangles,
                  "Supplied GLB 4-Sy must reduce polygon count and retain quads");
        }
        CHECK(res.stats.usedQuadDominant, "GLB 4-Sy must use the quad-dominant path");
        CHECK(res.quadFaces.size() == res.stats.outputQuads &&
              res.triFaces.size() + 2u * res.quadFaces.size() == res.stats.outputTriangles,
              "GLB 4-Sy triangle count must match its retained mixed-topology face list");
        CHECK(!res.model->wireframeEdgeIndices.empty(), "GLB 4-Sy must populate wireframeEdgeIndices");
        CHECK(qm.nonManifoldEdges == 0u, "GLB 4-Sy must have 0 non-manifold edges");
        CHECK(openRatio <= maxAllowedOpenRatio, "GLB 4-Sy open edge ratio must not exceed input");
        CHECK(qm.edgeRatio < 4.5, "GLB 4-Sy must not create long slice chords");
    }

    // 6-Sy Uniform Triangles
    {
        ModelOptimizeOptions opt = DefaultModelOptimizeOptions(src.indices.size() / 3u, sum);
        opt.faceType = OptimizeFaceType::Triangles;
        opt.targetTriangles = 8000u;
        opt.preserveSharpEdges = true;
        opt.sharpAngleDeg = 45.0f;
        opt.enableBake = false;

        OptimizedModelResult res{};
        CHECK(RunModelOptimizePipeline(src, opt, res, err), "GLB 6-Sy failed");
        const MeshQualityMetrics qm = MeasureMeshQuality(res);
        const double openRatio = qm.totalEdges > 0u
            ? static_cast<double>(qm.openEdges) / static_cast<double>(qm.totalEdges)
            : 1.0;
        std::cout << "[GLB 6-Sy] inTris=" << (src.indices.size() / 3u)
                  << " outTris=" << res.stats.outputTriangles
                  << " open=" << qm.openEdges << "/" << qm.totalEdges
                  << " nonManifold=" << qm.nonManifoldEdges
                  << " edgeRatio=" << qm.edgeRatio
                  << " meanMinAngle=" << qm.meanMinTriAngleDeg
                  << " deg ms=" << res.stats.elapsedMs << "\n";
        CHECK(checkTopology(qm), "GLB 6-Sy has invalid vertex fans, winding or degenerate faces");
        CHECK(res.triFaces.size() == res.stats.outputTriangles && res.quadFaces.empty(),
              "GLB 6-Sy must report its retained triangles");
        if (referenceFixture) {
            CHECK(res.stats.outputTriangles >= 3200u && res.stats.outputTriangles <= 16000u,
                  "GLB 6-Sy triangle count out of expected range");
            CHECK(qm.meanMinTriAngleDeg > 42.0, "GLB 6-Sy must have high triangle isotropy (>42 deg)");
        } else {
            CHECK(res.stats.outputTriangles < cleanTriangles && qm.meanMinTriAngleDeg > cleanAngle,
                  "Supplied GLB 6-Sy must reduce cleaned triangles and improve minimum angles");
        }
        CHECK(qm.nonManifoldEdges == 0u, "GLB 6-Sy must have 0 non-manifold edges");
        CHECK(openRatio <= maxAllowedOpenRatio, "GLB 6-Sy open edge ratio must not exceed input");
        CHECK(qm.edgeRatio < 4.5, "GLB 6-Sy must not create long slice chords");
    }

    std::cout << "[PASS] GLB 4-Sy & 6-Sy quality checks\n";
    return 0;
}

int TestHardSurfaceCubeAlignment() {
    ModelData cube = MakeSubdividedCube(10);
    const ModelTextureSummary sum = AnalyzeModelTextures(cube);
    ModelOptimizeOptions opt = DefaultModelOptimizeOptions(cube.indices.size() / 3u, sum);
    opt.faceType = OptimizeFaceType::QuadDominant;
    opt.targetTriangles = 400u;
    opt.preserveSharpEdges = true;
    opt.sharpAngleDeg = 45.0f;

    OptimizedModelResult res{};
    std::wstring err;
    CHECK(RunModelOptimizePipeline(cube, opt, res, err), "Hard-surface cube 4-Sy failed");
    CHECK(res.stats.usedQuadDominant && res.stats.outputQuads >= 60u, "Cube must produce quads");

    double errSum = 0.0;
    float maxCoord = 0.0f;
    for (const auto& v : res.model->vertices) {
        const float ax = std::abs(v.position.x);
        const float ay = std::abs(v.position.y);
        const float az = std::abs(v.position.z);
        const float m = std::max({ax, ay, az});
        maxCoord = std::max(maxCoord, m);
        errSum += std::abs(static_cast<double>(m) - 1.0);
    }
    const double meanFaceErr = errSum / static_cast<double>(res.model->vertices.size());
    CHECK(maxCoord <= 1.05f && meanFaceErr < 0.04, "Hard-surface cube vertices must stay on [-1,1]^3");

    std::cout << "[PASS] Hard-surface cube 4-Sy alignment (quads=" << res.stats.outputQuads
              << ", tris=" << res.stats.outputTriangles
              << ", meanFaceErr=" << meanFaceErr << ")\n";
    return 0;
}

int TestUnimodularRotationSymmetry() {
    using qiewer::preview::optimize::detail::ComputeInstantRemeshEdgeGridDist;
    using DirectX::XMFLOAT3;

    auto rotInPlane = [](const XMFLOAT3& o, const XMFLOAT3& n, float rad) noexcept -> XMFLOAT3 {
        // Rodrigues around unit n: o*cos(rad) + (n x o)*sin(rad) (since o . n == 0)
        const float c = std::cos(rad);
        const float s = std::sin(rad);
        const float cx = n.y * o.z - n.z * o.y;
        const float cy = n.z * o.x - n.x * o.z;
        const float cz = n.x * o.y - n.y * o.x;
        return {o.x * c + cx * s, o.y * c + cy * s, o.z * c + cz * s};
    };

    const float rho = 0.25f;
    // Two vertices separated along a 30-degree curved surface:
    // Surface curves around Y so ni = (0,0,1), nj = (sin 30, 0, cos 30), chord lies on average tangent/arc
    const float tiltRad = 30.0f * (kPi / 180.0f);
    const float sin30 = std::sin(tiltRad);
    const float cos30 = std::cos(tiltRad);
    const XMFLOAT3 ni{0.0f, 0.0f, 1.0f};
    const XMFLOAT3 nj{sin30, 0.0f, cos30};
    const XMFLOAT3 oiBase{cos30 * 0.8f + 0.2f, 0.0f, 0.0f}; // Normalized below
    const XMFLOAT3 oiUnit{1.0f, 0.0f, 0.0f};
    (void)oiBase;
    const XMFLOAT3 ojUnit{cos30, 0.0f, -sin30}; // Tangent parallel-transported 30 deg around Y

    const XMFLOAT3 vi{0.0f, 0.0f, 0.0f};
    const XMFLOAT3 vjBlue{0.05f * rho, 0.03f * rho, -0.01f * rho};
    const XMFLOAT3 vjRed{1.0f * rho * std::cos(0.25f), 0.0f, -1.0f * rho * std::sin(0.25f)};

    // Test both 4-Sy (S=4, 90-deg steps) and 6-Sy (S=6, 60-deg steps)
    for (int S : {4, 6}) {
        const float stepRad = (2.0f * kPi) / static_cast<float>(S);
        // Same lattice point (blue edge: gDist == 0)
        const XMFLOAT3 piBlue{0.02f * rho, -0.01f * rho, 0.0f};
        const XMFLOAT3 pjBlue{0.04f * rho, 0.01f * rho, -0.005f * rho};
        // Neighbor lattice point along o (red edge: gDist == 1)
        const XMFLOAT3 piRed{0.0f, 0.0f, 0.0f};
        const XMFLOAT3 pjRed = vjRed;

        for (int m = 0; m < S; ++m) {
            const XMFLOAT3 oi = rotInPlane(oiUnit, ni, static_cast<float>(m) * stepRad);
            for (int k = 0; k < S; ++k) {
                const XMFLOAT3 oj = rotInPlane(ojUnit, nj, static_cast<float>(k) * stepRad);

                const int dBlueIJ = ComputeInstantRemeshEdgeGridDist(S, piBlue, vi, ni, oi, pjBlue, vjBlue, nj, oj, rho);
                const int dBlueJI = ComputeInstantRemeshEdgeGridDist(S, pjBlue, vjBlue, nj, oj, piBlue, vi, ni, oi, rho);
                CHECK(dBlueIJ == 0, "Rotated blue edge must always yield gDist == 0");
                CHECK(dBlueIJ == dBlueJI, "Rotated blue edge gDist must be symmetric (i,j)==(j,i)");

                const int dRedIJ = ComputeInstantRemeshEdgeGridDist(S, piRed, vi, ni, oi, pjRed, vjRed, nj, oj, rho);
                const int dRedJI = ComputeInstantRemeshEdgeGridDist(S, pjRed, vjRed, nj, oj, piRed, vi, ni, oi, rho);
                CHECK(dRedIJ == 1, "Rotated red edge must always yield gDist == 1");
                CHECK(dRedIJ == dRedJI, "Rotated red edge gDist must be symmetric (i,j)==(j,i)");
            }
        }
    }

    // Near-antiparallel normals (Dot ~ -0.95): must stay finite and safe (no q explosion)
    const XMFLOAT3 nAnti{std::sin(18.0f * kPi / 180.0f), 0.0f, -std::cos(18.0f * kPi / 180.0f)};
    const XMFLOAT3 oAnti{0.0f, 1.0f, 0.0f};
    const int dAnti = ComputeInstantRemeshEdgeGridDist(
        4, {0.0f, 0.0f, 0.0f}, vi, ni, oiUnit,
        {0.05f * rho, 0.0f, 0.0f}, {0.05f * rho, 0.0f, 0.0f}, nAnti, oAnti, rho);
    CHECK(dAnti >= 0 && dAnti <= 4, "Near-antiparallel normal pair must remain bounded without NaN/explosion");

    std::cout << "[PASS] Unimodular R_k rotation invariance & symmetry (4-Sy & 6-Sy)\n";
    return 0;
}

int TestRealGlb(const std::wstring& realPath, const std::filesystem::path& tmpDir) {
    ModelData src{};
    std::wstring err;
    CHECK(LoadModelAsset(realPath, src, err), "Failed to load real GLB");
    const ModelTextureSummary sum = AnalyzeModelTextures(src);
    std::cout << "[REAL] Loaded tris=" << (src.indices.size() / 3u)
              << " verts=" << src.vertices.size()
              << " hasTex=" << int(sum.hasAnyTexture)
              << " maxEdge=" << sum.maxTextureEdge << "\n";

    ModelOptimizeOptions opt = DefaultModelOptimizeOptions(src.indices.size() / 3u, sum);
    opt.targetTriangles = 30000u;
    opt.targetTextureSize = 2048u;
    opt.edgePaddingPx = 12u;

    OptimizedModelResult res{};
    CHECK(RunModelOptimizePipeline(src, opt, res, err), "Real GLB optimization failed");
    std::cout << "[REAL] Optimized tris=" << res.stats.outputTriangles
              << " verts=" << res.stats.outputVertices
              << " welded=" << res.stats.weldedVertices
              << " charts=" << res.stats.uvChartCount
              << " elapsedMs=" << res.stats.elapsedMs << "\n";

    const auto outGlb = tmpDir / L"real_cpp_optimized.glb";
    CHECK(ExportModelToFile(*res.model, nullptr, nullptr, outGlb.wstring(), ModelExportFormat::Glb, err),
          "Real GLB export failed");
    ModelData reloaded{};
    CHECK(LoadModelAsset(outGlb.wstring(), reloaded, err) && !reloaded.empty(), "Reload real optimized GLB failed");
    const std::size_t rMat = !reloaded.submeshes.empty() ? reloaded.submeshes[0].materialIndex : 0u;
    CHECK(rMat < reloaded.materials.size() && reloaded.materials[rMat].baseColorTexture &&
          !reloaded.materials[rMat].baseColorTexture->empty(),
          "Reloaded real GLB must have BaseColor texture");
    std::cout << "[PASS] Real GLB end-to-end C++ pipeline -> " << outGlb.string()
              << " (" << (std::filesystem::file_size(outGlb) / (1024.0 * 1024.0)) << " MB)\n";
    return 0;
}

int TestSymmetryCleanupScaleInvariant() {
    for (const float scale : {1.0e-3f, 1.0f, 1.0e3f}) {
        detail::WorkingMesh mesh{};
        mesh.positions = {
            {0.25f * scale, 0.0f, 0.0f},
            {0.25f * scale, 1.0f * scale, 0.0f},
            {0.25f * scale, 0.0f, 1.0f * scale},
            {0.25f * scale, 1.5f * scale, 1.5f * scale},
            {0.25f * scale, (1.5f + 1.0e-4f) * scale, 1.5f * scale},
            {0.25f * scale, 1.5f * scale, (1.5f + 1.0e-4f) * scale},
        };
        mesh.normals.assign(mesh.positions.size(), DirectX::XMFLOAT3{1.0f, 0.0f, 0.0f});
        mesh.indices = {0u, 1u, 2u, 3u, 4u, 5u};
        mesh.triMaterials = {0u, 42u};

        float planeCoord = 0.0f;
        CHECK(detail::SliceMeshForSymmetry(mesh, OptimizeSymmetryAxis::X,
                                           OptimizeSymmetryCenter::WorldOrigin, planeCoord),
              "Symmetry slice must retain a legal triangle at every model scale");
        CHECK(mesh.indices.size() == 6u, "Slice cleanup must preserve both legal triangles");
        CHECK(planeCoord == 0.0f, "Origin symmetry plane must stay fixed across scales");

        auto countMaterialTriangles = [](const detail::WorkingMesh& candidate, std::uint32_t material) {
            std::size_t count = 0u;
            for (std::size_t i = 0u; i + 2u < candidate.indices.size(); i += 3u) {
                const std::size_t tri = i / 3u;
                const std::uint32_t triMaterial = tri < candidate.triMaterials.size()
                    ? candidate.triMaterials[tri] : 0u;
                if (triMaterial != material) continue;
                const auto& a = candidate.positions[candidate.indices[i + 0u]];
                const auto& b = candidate.positions[candidate.indices[i + 1u]];
                const auto& c = candidate.positions[candidate.indices[i + 2u]];
                const double ux = static_cast<double>(b.x) - a.x;
                const double uy = static_cast<double>(b.y) - a.y;
                const double uz = static_cast<double>(b.z) - a.z;
                const double vx = static_cast<double>(c.x) - a.x;
                const double vy = static_cast<double>(c.y) - a.y;
                const double vz = static_cast<double>(c.z) - a.z;
                const double nx = uy * vz - uz * vy;
                const double ny = uz * vx - ux * vz;
                const double nz = ux * vy - uy * vx;
                if (nx * nx + ny * ny + nz * nz > 0.0) ++count;
            }
            return count;
        };
        CHECK(countMaterialTriangles(mesh, 42u) == 1u,
              "Slice cleanup must retain the proportional small legal triangle");

        detail::MirrorAndWeldSymmetryMesh(mesh, OptimizeSymmetryAxis::X, planeCoord);
        CHECK(mesh.indices.size() == 12u, "Mirror cleanup must preserve all four source and mirrored triangles");
        CHECK(countMaterialTriangles(mesh, 42u) == 2u,
              "Mirror cleanup must retain both copies of the proportional small triangle");
    }
    std::cout << "[PASS] Symmetry cleanup preserves a small legal triangle at scales 1e-3, 1, and 1e3\n";
    return 0;
}

int TestCurvedSourceFacetDeviation() {
    detail::WorkingMesh source{};
    constexpr int segments = 16;
    for (int i = 0; i <= segments; ++i) {
        const double angle = 1.57079632679489661923 * i / segments;
        source.positions.push_back({static_cast<float>(std::cos(angle)), static_cast<float>(std::sin(angle)), 0.0f});
        source.positions.push_back({static_cast<float>(std::cos(angle)), static_cast<float>(std::sin(angle)), 1.0f});
        if (i < segments) {
            const auto a = static_cast<std::uint32_t>(i * 2);
            source.indices.insert(source.indices.end(), {a, a + 2u, a + 1u, a + 1u, a + 2u, a + 3u});
        }
    }
    // All three vertices are source vertices. Their coarse facet cuts through
    // the cylinder: the midpoint of the long chord is about 0.293 inside it.
    const std::array<DirectX::XMFLOAT3, 3> chord{source.positions[0], source.positions[segments * 2], source.positions[1]};
    const std::array<DirectX::XMFLOAT3, 3> sourceFacet{source.positions[0], source.positions[2], source.positions[1]};
    CHECK(!detail::InstantRemeshFacetFitsSource(source, chord, 0.05f),
          "On-source vertices must not admit an interior chord outside the surface error allowance");
    CHECK(detail::InstantRemeshFacetFitsSource(source, chord, 0.4f),
          "The same facet must fit a sufficiently larger geometric allowance");
    CHECK(detail::InstantRemeshFacetFitsSource(source, sourceFacet, 0.001f),
          "A facet retained from the source must meet a small geometric allowance");
    std::cout << "[PASS] Curved-source facet interior deviation is checked independently of its vertices\n";
    return 0;
}

int TestThinSurfaceCollapseEmbedding() {
    detail::WorkingMesh mesh{};
    mesh.positions = {
        {0.0f, 0.0f, 0.0f}, {0.2f, 0.0f, 0.0f},
        {0.0f, 1.0f, 0.0f}, {0.0f, -1.0f, 0.0f},
        {-1.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f},
        {0.05f, 0.1f, 0.4f}, {0.35f, 0.1f, 0.4f}, {0.05f, 0.9f, 0.4f},
    };
    mesh.indices = {0u, 1u, 2u, 1u, 0u, 3u, 0u, 2u, 4u,
                    1u, 5u, 2u, 4u, 3u, 0u, 3u, 5u, 1u, 6u, 7u, 8u};
    // Both proposals preserve the disk's link, positive signed areas and
    // nearest-source normal signs. The larger lift pierces another sheet.
    CHECK(detail::InstantRemeshCollapsePreservesEmbedding(mesh, 0u, 1u, {0.1f, 0.0f, 0.1f}, 1.0f),
          "Nonintersecting source collapse must remain admissible");
    CHECK(!detail::InstantRemeshCollapsePreservesEmbedding(mesh, 0u, 1u, {0.1f, 0.0f, 1.0f}, 1.0f),
          "A source collapse must not pierce a different sheet despite positive normal checks");
    std::cout << "[PASS] Thin-surface collapse rejects cross-sheet intersections\n";
    return 0;
}

int TestSourceRetopoShadingFans() {
    detail::WorkingMesh mesh{};
    mesh.positions = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}, {0, 0, 1},
                      {1, 0, 0}, {0, 0, 0}, {0, 0, 1}};
    mesh.normals.assign(mesh.positions.size(), {0.0f, 0.70710678f, 0.70710678f});
    mesh.indices = {0, 1, 2, 0, 2, 3, 1, 0, 4, 5, 6, 7};
    const auto oldPositions = mesh.positions;
    const auto oldIndices = mesh.indices;
    std::vector<std::array<std::uint32_t, 4>> quads{{0, 1, 2, 3}};
    std::vector<std::array<std::uint32_t, 3>> triangles{{1, 0, 4}, {5, 6, 7}};
    std::vector<std::uint32_t> topology;
    CHECK(detail::RebuildSourceRetopoShading(mesh, quads, triangles, true, 45.0f, topology),
          "Source shading rebuild must succeed");
    CHECK(mesh.indices.size() == oldIndices.size(), "Shading must retain every triangle");
    for (std::size_t i = 0u; i < mesh.indices.size(); ++i) {
        const auto& before = oldPositions[oldIndices[i]];
        const auto& after = mesh.positions[mesh.indices[i]];
        CHECK(before.x == after.x && before.y == after.y && before.z == after.z,
              "Shading fan split must not change any embedded triangle corner");
        const auto& normal = mesh.normals[mesh.indices[i]];
        CHECK(i < 6u ? normal.z > 0.99999f : normal.y > 0.99999f,
              "Planar and hard-edge normals must not retain interpolated shading waves");
    }
    CHECK(quads[0][0] == mesh.indices[0] && quads[0][0] == mesh.indices[3] &&
          quads[0][2] == mesh.indices[2] && quads[0][2] == mesh.indices[4] &&
          triangles[0][0] == mesh.indices[6],
          "Shading seams must retain quad diagonal and remaining triangle references");
    CHECK(mesh.indices[0] != mesh.indices[7], "Hard edge must have separate shading normals");
    CHECK(topology[mesh.indices[0]] == topology[mesh.indices[7]],
          "Explicit shading seams must retain shared topological identity");
    CHECK(topology[mesh.indices[6]] != topology[mesh.indices[9]],
          "Coincident disconnected source contacts must retain distinct topological identities");
    for (std::size_t i = 0u; i < topology.size(); ++i) {
        CHECK(topology[i] < mesh.positions.size() && topology[topology[i]] == topology[i],
              "Topology representatives must be valid and idempotent");
    }
    std::cout << "[PASS] Source retopo planar and crease shading preserves embedded triangles\n";
    return 0;
}

int TestThreeLayerThinBoxRetopo() {
    const ModelData baseBox = MakeSubdividedCube(8);
    ModelData source{};
    source.sourcePath = L"three_layer_thin_box.obj";
    source.formatLabel = L"OBJ";
    source.materials = baseBox.materials;

    constexpr float kThicknessScale = 0.005f;
    const std::array<float, 3> layerCenters{-0.04f, 0.0f, 0.04f};
    for (const float centerZ : layerCenters) {
        const std::uint32_t vertexBase = static_cast<std::uint32_t>(source.vertices.size());
        const std::uint32_t indexStart = static_cast<std::uint32_t>(source.indices.size());
        for (const Vertex& original : baseBox.vertices) {
            Vertex v = original;
            v.position.z = original.position.z * kThicknessScale + centerZ;
            const double nx = original.normal.x;
            const double ny = original.normal.y;
            const double nz = static_cast<double>(original.normal.z) / kThicknessScale;
            const double nLen = std::sqrt(nx * nx + ny * ny + nz * nz);
            if (nLen > 0.0) {
                v.normal = {static_cast<float>(nx / nLen), static_cast<float>(ny / nLen),
                            static_cast<float>(nz / nLen)};
            }
            source.vertices.push_back(v);
        }
        for (const std::uint32_t index : baseBox.indices) {
            source.indices.push_back(vertexBase + index);
        }
        source.submeshes.push_back({indexStart, static_cast<std::uint32_t>(baseBox.indices.size()), 0u, {}});
    }
    source.boundsMin = {-1.0f, -1.0f, -0.045f};
    source.boundsMax = {1.0f, 1.0f, 0.045f};

    double surfaceArea = 0.0;
    for (std::size_t i = 0u; i + 2u < source.indices.size(); i += 3u) {
        const auto& a = source.vertices[source.indices[i + 0u]].position;
        const auto& b = source.vertices[source.indices[i + 1u]].position;
        const auto& c = source.vertices[source.indices[i + 2u]].position;
        const double ux = static_cast<double>(b.x) - a.x;
        const double uy = static_cast<double>(b.y) - a.y;
        const double uz = static_cast<double>(b.z) - a.z;
        const double vx = static_cast<double>(c.x) - a.x;
        const double vy = static_cast<double>(c.y) - a.y;
        const double vz = static_cast<double>(c.z) - a.z;
        const double nx = uy * vz - uz * vy;
        const double ny = uz * vx - ux * vz;
        const double nz = ux * vy - uy * vx;
        surfaceArea += 0.5 * std::sqrt(nx * nx + ny * ny + nz * nz);
    }
    const double bboxArea = 2.0 * (4.0 + 2.0 * 0.09 + 2.0 * 0.09);
    CHECK(surfaceArea / bboxArea > 2.0,
          "Three thin boxes must exercise the high surface-area-to-bounds ratio path");

    const ModelTextureSummary textureSummary = AnalyzeModelTextures(source);
    auto runAndCheck = [&](const char* routeName, OptimizeFaceType faceType, bool useWorldOriginXSymmetry, bool bake = false) -> int {
        ModelOptimizeOptions opt = DefaultModelOptimizeOptions(source.indices.size() / 3u, AnalyzeModelTextures(source));
        opt.faceType = faceType;
        opt.targetTriangles = 900u;
        opt.enableBake = bake;
        if (bake) opt.targetTextureSize = 512u;
        opt.preserveSharpEdges = true;
        if (useWorldOriginXSymmetry) {
            opt.symmetryAxis = OptimizeSymmetryAxis::X;
            opt.symmetryCenter = OptimizeSymmetryCenter::WorldOrigin;
        }

        OptimizedModelResult result{};
        std::wstring err;
        CHECK(RunModelOptimizePipeline(source, opt, result, err),
              std::string("Three-layer thin-box ") + routeName + " retopo failed");
        const MeshQualityMetrics quality = MeasureMeshQuality(result);
        CHECK(quality.openEdges == 0u,
              std::string("Three-layer thin-box ") + routeName + " result must have no open edges");
        CHECK(quality.nonManifoldEdges == 0u,
              std::string("Three-layer thin-box ") + routeName + " result must have no non-manifold edges");
        CHECK(quality.vertexLinkNonManifoldVertices == 0u,
              std::string("Three-layer thin-box ") + routeName + " result must have manifold vertex links");
        CHECK(quality.windingConflictEdges == 0u,
              std::string("Three-layer thin-box ") + routeName + " result must not have winding conflicts");
        CHECK(quality.degenerateTriangles == 0u,
              std::string("Three-layer thin-box ") + routeName + " result must have no degenerate triangles");

        if (bake) {
            CHECK(!result.stats.skippedUvAndBake && result.stats.uvChartCount > 0u,
                  "Textured thin source must exercise the real xatlas and bake path");
            const auto& mapping = result.topologyVertexRepresentatives;
            CHECK(mapping.size() == result.model->vertices.size(), "UV topology map must cover every render vertex");
            std::size_t splitVertices = 0u;
            for (std::size_t i = 0u; i < mapping.size(); ++i) {
                CHECK(mapping[i] < mapping.size() && mapping[mapping[i]] == mapping[i],
                      "UV topology representatives must be valid and idempotent");
                const auto& a = result.model->vertices[i].position;
                const auto& b = result.model->vertices[mapping[i]].position;
                CHECK(a.x == b.x && a.y == b.y && a.z == b.z, "UV seam mapping must never move or merge different positions");
                splitVertices += mapping[i] != i ? 1u : 0u;
            }
            CHECK(splitVertices > 0u, "Thin textured regression must contain explicit shading or UV seam copies");
        }
        std::array<float, 3> minLayerZ{FLT_MAX, FLT_MAX, FLT_MAX};
        std::array<float, 3> maxLayerZ{-FLT_MAX, -FLT_MAX, -FLT_MAX};
        std::array<std::size_t, 3> layerVertexCount{};
        for (const Vertex& v : result.model->vertices) {
            std::size_t closestLayer = 0u;
            for (std::size_t layer = 1u; layer < layerCenters.size(); ++layer) {
                if (std::abs(v.position.z - layerCenters[layer]) <
                    std::abs(v.position.z - layerCenters[closestLayer])) {
                    closestLayer = layer;
                }
            }
            minLayerZ[closestLayer] = std::min(minLayerZ[closestLayer], v.position.z);
            maxLayerZ[closestLayer] = std::max(maxLayerZ[closestLayer], v.position.z);
            ++layerVertexCount[closestLayer];
        }
        for (std::size_t layer = 0u; layer < layerCenters.size(); ++layer) {
            CHECK(layerVertexCount[layer] >= 2u,
                  std::string("Three-layer thin-box ") + routeName + " must retain both surfaces in every layer");
            CHECK(maxLayerZ[layer] - minLayerZ[layer] >= 0.009f,
                  std::string("Three-layer thin-box ") + routeName + " must retain each layer's thickness");
        }

        std::cout << "[PASS] Three-layer thin-box " << routeName
                  << " (tris=" << result.stats.outputTriangles
                  << ", quads=" << result.stats.outputQuads
                  << ", open=" << quality.openEdges
                  << ", nm=" << quality.nonManifoldEdges
                  << ", linkNM=" << quality.vertexLinkNonManifoldVertices
                  << ", winding=" << quality.windingConflictEdges
                  << ", degenerate=" << quality.degenerateTriangles << ")\n";
        return 0;
    };

    if (runAndCheck("quad-dominant", OptimizeFaceType::QuadDominant, false) != 0) return 1;
    if (runAndCheck("6Sy triangles", OptimizeFaceType::Triangles, false) != 0) return 1;
    if (runAndCheck("quad-dominant X WorldOrigin symmetry", OptimizeFaceType::QuadDominant, true) != 0) return 1;
    auto texture = std::make_shared<TextureImageData>();
    texture->width = 4; texture->height = 4;
    texture->storage = TextureStorage::Rgba8;
    texture->rgba8.assign(64u, 255u);
    source.materials[0].baseColorTexture = std::move(texture);
    if (runAndCheck("quad-dominant UV seams", OptimizeFaceType::QuadDominant, false, true) != 0) return 1;
    return 0;
}

struct ThinWallBenchmarkReport final {
    std::uint32_t targetTriangles = 0u;
    std::size_t outputQuads = 0u;
    std::size_t remainingTriangles = 0u;
    std::size_t outputTriangles = 0u;
    std::size_t flippedTriangles = 0u;
    double openPercent = 0.0;
    double flippedPercent = 0.0;
    MeshQualityMetrics quality{};
};

int TestThinWallBenchmark(const std::wstring& realPath, const std::filesystem::path& outputDir = {}) {
    ModelData src{};
    std::wstring err;
    CHECK(LoadModelAsset(realPath, src, err) && !src.empty(), "Failed to load thin-wall GLB");
    const ModelTextureSummary sum = AnalyzeModelTextures(src);
    std::cout << "[THIN-WALL INPUT] tris=" << (src.indices.size() / 3u)
              << " verts=" << src.vertices.size()
              << " hasTex=" << int(sum.hasAnyTexture) << "\n";

    if (!outputDir.empty()) {
        std::error_code outputEc;
        std::filesystem::create_directories(outputDir, outputEc);
        CHECK(!outputEc && std::filesystem::is_directory(outputDir),
              "Could not create thin-wall bench output directory");
        for (const std::uint32_t target : {20000u, 50000u}) {
            const std::wstring stem = L"thin_wall_target_" + std::to_wstring(target);
            for (const wchar_t* ext : {L".glb", L".obj"}) {
                CHECK(!std::filesystem::exists(outputDir / (stem + ext)),
                      "Refusing to overwrite an existing thin-wall mesh artifact");
            }
        }
        CHECK(!std::filesystem::exists(outputDir / L"quality.json") &&
              !std::filesystem::exists(outputDir / L"quality.txt"),
              "Refusing to overwrite an existing thin-wall quality report");
    }

    // Build compact input triangle centroid+normal BVH for accurate same-surface flipped-face check
    struct SrcTri final {
        DirectX::XMFLOAT3 a{}, b{}, c{}, cen{}, norm{}, mn{}, mx{};
    };
    struct BvhNode final {
        DirectX::XMFLOAT3 mn{}, mx{};
        std::uint32_t leftOrFirst = 0u, rightOrCount = 0u;
        bool leaf = false;
    };
    std::vector<SrcTri> srcTris;
    const std::size_t rawTc = src.indices.size() / 3u;
    srcTris.reserve(rawTc);
    for (std::size_t t = 0u; t < rawTc; ++t) {
        const auto a = src.vertices[src.indices[t * 3u + 0u]].position;
        const auto b = src.vertices[src.indices[t * 3u + 1u]].position;
        const auto c = src.vertices[src.indices[t * 3u + 2u]].position;
        const float ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z;
        const float vx = c.x - a.x, vy = c.y - a.y, vz = c.z - a.z;
        const float nx = uy * vz - uz * vy;
        const float ny = uz * vx - ux * vz;
        const float nz = ux * vy - uy * vx;
        const float nLen = std::sqrt(nx * nx + ny * ny + nz * nz);
        if (nLen < 1.0e-12f) continue;
        SrcTri st{};
        st.a = a; st.b = b; st.c = c;
        st.cen = {(a.x + b.x + c.x) / 3.0f, (a.y + b.y + c.y) / 3.0f, (a.z + b.z + c.z) / 3.0f};
        st.norm = {nx / nLen, ny / nLen, nz / nLen};
        st.mn = {std::min({a.x, b.x, c.x}), std::min({a.y, b.y, c.y}), std::min({a.z, b.z, c.z})};
        st.mx = {std::max({a.x, b.x, c.x}), std::max({a.y, b.y, c.y}), std::max({a.z, b.z, c.z})};
        srcTris.push_back(st);
    }
    std::vector<BvhNode> nodes;
    nodes.reserve(srcTris.size() * 2u);
    auto boxDistSq = [](const DirectX::XMFLOAT3& p, const DirectX::XMFLOAT3& mn, const DirectX::XMFLOAT3& mx) noexcept {
        float d2 = 0.0f;
        if (p.x < mn.x) { const float d = mn.x - p.x; d2 += d * d; } else if (p.x > mx.x) { const float d = p.x - mx.x; d2 += d * d; }
        if (p.y < mn.y) { const float d = mn.y - p.y; d2 += d * d; } else if (p.y > mx.y) { const float d = p.y - mx.y; d2 += d * d; }
        if (p.z < mn.z) { const float d = mn.z - p.z; d2 += d * d; } else if (p.z > mx.z) { const float d = p.z - mx.z; d2 += d * d; }
        return d2;
    };
    auto buildBvh = [&](auto& self, std::uint32_t begin, std::uint32_t end) -> std::uint32_t {
        const std::uint32_t idx = static_cast<std::uint32_t>(nodes.size());
        nodes.emplace_back();
        DirectX::XMFLOAT3 mn{FLT_MAX, FLT_MAX, FLT_MAX}, mx{-FLT_MAX, -FLT_MAX, -FLT_MAX};
        DirectX::XMFLOAT3 cmn{FLT_MAX, FLT_MAX, FLT_MAX}, cmx{-FLT_MAX, -FLT_MAX, -FLT_MAX};
        for (std::uint32_t i = begin; i < end; ++i) {
            mn = {std::min(mn.x, srcTris[i].mn.x), std::min(mn.y, srcTris[i].mn.y), std::min(mn.z, srcTris[i].mn.z)};
            mx = {std::max(mx.x, srcTris[i].mx.x), std::max(mx.y, srcTris[i].mx.y), std::max(mx.z, srcTris[i].mx.z)};
            cmn = {std::min(cmn.x, srcTris[i].cen.x), std::min(cmn.y, srcTris[i].cen.y), std::min(cmn.z, srcTris[i].cen.z)};
            cmx = {std::max(cmx.x, srcTris[i].cen.x), std::max(cmx.y, srcTris[i].cen.y), std::max(cmx.z, srcTris[i].cen.z)};
        }
        nodes[idx].mn = mn;
        nodes[idx].mx = mx;
        const std::uint32_t cnt = end - begin;
        if (cnt <= 8u) {
            nodes[idx].leftOrFirst = begin;
            nodes[idx].rightOrCount = cnt;
            nodes[idx].leaf = true;
            return idx;
        }
        const float ex = cmx.x - cmn.x, ey = cmx.y - cmn.y, ez = cmx.z - cmn.z;
        const int axis = (ey > ex && ey >= ez) ? 1 : ((ez > ex && ez >= ey) ? 2 : 0);
        const std::uint32_t mid = begin + cnt / 2u;
        std::nth_element(srcTris.begin() + begin, srcTris.begin() + mid, srcTris.begin() + end,
                         [axis](const SrcTri& x, const SrcTri& y) {
                             return axis == 0 ? x.cen.x < y.cen.x : (axis == 1 ? x.cen.y < y.cen.y : x.cen.z < y.cen.z);
                         });
        const std::uint32_t l = self(self, begin, mid);
        const std::uint32_t r = self(self, mid, end);
        nodes[idx].leftOrFirst = l;
        nodes[idx].rightOrCount = r;
        return idx;
    };
    buildBvh(buildBvh, 0u, static_cast<std::uint32_t>(srcTris.size()));

    auto closestPointOnTri = [](const DirectX::XMFLOAT3& p,
                                const DirectX::XMFLOAT3& a,
                                const DirectX::XMFLOAT3& b,
                                const DirectX::XMFLOAT3& c) noexcept -> DirectX::XMFLOAT3 {
        const float abx = b.x - a.x, aby = b.y - a.y, abz = b.z - a.z;
        const float acx = c.x - a.x, acy = c.y - a.y, acz = c.z - a.z;
        const float apx = p.x - a.x, apy = p.y - a.y, apz = p.z - a.z;
        const float d1 = abx * apx + aby * apy + abz * apz;
        const float d2 = acx * apx + acy * apy + acz * apz;
        if (d1 <= 0.0f && d2 <= 0.0f) return a;
        const float bpx = p.x - b.x, bpy = p.y - b.y, bpz = p.z - b.z;
        const float d3 = abx * bpx + aby * bpy + abz * bpz;
        const float d4 = acx * bpx + acy * bpy + acz * bpz;
        if (d3 >= 0.0f && d4 <= d3) return b;
        const float vc = d1 * d4 - d3 * d2;
        if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
            const float v = d1 / (d1 - d3);
            return {a.x + abx * v, a.y + aby * v, a.z + abz * v};
        }
        const float cpx = p.x - c.x, cpy = p.y - c.y, cpz = p.z - c.z;
        const float d5 = abx * cpx + aby * cpy + abz * cpz;
        const float d6 = acx * cpx + acy * cpy + acz * cpz;
        if (d6 >= 0.0f && d5 <= d6) return c;
        const float vb = d5 * d2 - d1 * d6;
        if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
            const float w = d2 / (d2 - d6);
            return {a.x + acx * w, a.y + acy * w, a.z + acz * w};
        }
        const float va = d3 * d6 - d5 * d4;
        if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
            const float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
            return {b.x + (c.x - b.x) * w, b.y + (c.y - b.y) * w, b.z + (c.z - b.z) * w};
        }
        const float denom = 1.0f / (va + vb + vc);
        const float v = vb * denom;
        const float w = vc * denom;
        return {a.x + abx * v + acx * w, a.y + aby * v + acy * w, a.z + abz * v + acz * w};
    };

    auto nearestSrcNorm = [&](const DirectX::XMFLOAT3& q) noexcept {
        float bestD2 = FLT_MAX;
        DirectX::XMFLOAT3 bestN{0.0f, 1.0f, 0.0f};
        std::array<std::uint32_t, 64> stack{};
        std::size_t sp = 0u;
        stack[sp++] = 0u;
        while (sp > 0u) {
            const auto& nd = nodes[stack[--sp]];
            if (boxDistSq(q, nd.mn, nd.mx) >= bestD2) continue;
            if (nd.leaf) {
                for (std::uint32_t k = 0u; k < nd.rightOrCount; ++k) {
                    const auto& st = srcTris[nd.leftOrFirst + k];
                    if (boxDistSq(q, st.mn, st.mx) >= bestD2) continue;
                    const auto cp = closestPointOnTri(q, st.a, st.b, st.c);
                    const float dx = cp.x - q.x, dy = cp.y - q.y, dz = cp.z - q.z;
                    const float d2 = dx * dx + dy * dy + dz * dz;
                    if (d2 < bestD2) { bestD2 = d2; bestN = st.norm; }
                }
            } else {
                const float dl = boxDistSq(q, nodes[nd.leftOrFirst].mn, nodes[nd.leftOrFirst].mx);
                const float dr = boxDistSq(q, nodes[nd.rightOrCount].mn, nodes[nd.rightOrCount].mx);
                if (dl < dr) {
                    if (dr < bestD2 && sp < stack.size()) stack[sp++] = nd.rightOrCount;
                    if (dl < bestD2 && sp < stack.size()) stack[sp++] = nd.leftOrFirst;
                } else {
                    if (dl < bestD2 && sp < stack.size()) stack[sp++] = nd.leftOrFirst;
                    if (dr < bestD2 && sp < stack.size()) stack[sp++] = nd.rightOrCount;
                }
            }
        }
        return bestN;
    };

    bool allOk = true;
    std::vector<ThinWallBenchmarkReport> reports;
    reports.reserve(2u);
    for (const std::uint32_t targetTris : {std::uint32_t{20000u}, std::uint32_t{50000u}}) {
        ModelOptimizeOptions opt = DefaultModelOptimizeOptions(src.indices.size() / 3u, sum);
        opt.faceType = OptimizeFaceType::QuadDominant;
        opt.targetTriangles = targetTris;
        opt.preserveSharpEdges = true;
        opt.sharpAngleDeg = 45.0f;
        opt.enableBake = false;

        OptimizedModelResult res{};
        CHECK(RunModelOptimizePipeline(src, opt, res, err), "Thin-wall benchmark failed");
        const MeshQualityMetrics qm = MeasureMeshQuality(res);
        const double openPct = qm.totalEdges > 0u
            ? 100.0 * static_cast<double>(qm.openEdges) / static_cast<double>(qm.totalEdges)
            : 100.0;

        std::size_t flippedTris = 0u;
        const std::size_t outTc = res.model->indices.size() / 3u;
        for (std::size_t t = 0u; t < outTc; ++t) {
            const auto& a = res.model->vertices[res.model->indices[t * 3u + 0u]].position;
            const auto& b = res.model->vertices[res.model->indices[t * 3u + 1u]].position;
            const auto& c = res.model->vertices[res.model->indices[t * 3u + 2u]].position;
            const float ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z;
            const float vx = c.x - a.x, vy = c.y - a.y, vz = c.z - a.z;
            const float nx = uy * vz - uz * vy;
            const float ny = uz * vx - ux * vz;
            const float nz = ux * vy - uy * vx;
            const DirectX::XMFLOAT3 cen{(a.x + b.x + c.x) / 3.0f, (a.y + b.y + c.y) / 3.0f, (a.z + b.z + c.z) / 3.0f};
            const DirectX::XMFLOAT3 sn = nearestSrcNorm(cen);
            if (nx * sn.x + ny * sn.y + nz * sn.z < 0.0f) ++flippedTris;
        }
        const double flippedPct = outTc > 0u
            ? 100.0 * static_cast<double>(flippedTris) / static_cast<double>(outTc)
            : 100.0;

        if (!outputDir.empty()) {
            const std::wstring stem = L"thin_wall_target_" + std::to_wstring(targetTris);
            const auto glbPath = outputDir / (stem + L".glb");
            const auto objPath = outputDir / (stem + L".obj");
            CHECK(ExportModelToFile(*res.model, nullptr, nullptr, glbPath.wstring(),
                                    ModelExportFormat::Glb, err),
                  "Failed to export thin-wall GLB artifact");
            CHECK(ExportModelToFile(*res.model, &res.quadFaces, &res.triFaces, objPath.wstring(),
                                    ModelExportFormat::Obj, err),
                  "Failed to export thin-wall OBJ artifact");
        }

        reports.push_back({targetTris, res.stats.outputQuads, res.triFaces.size(), outTc,
                           flippedTris, openPct, flippedPct, qm});

        std::cout << "[THIN-WALL target=" << targetTris << "] quads=" << res.stats.outputQuads
                  << " remTris=" << res.triFaces.size()
                  << " outTris=" << res.stats.outputTriangles
                  << " nonManifold=" << qm.nonManifoldEdges
                  << " linkNonManifoldVertices=" << qm.vertexLinkNonManifoldVertices
                  << " smallAreaTris=" << qm.smallAreaTriangles
                  << " degenerateTris=" << qm.degenerateTriangles
                  << " windingConflictEdges=" << qm.windingConflictEdges
                  << " open=" << qm.openEdges << "/" << qm.totalEdges << " (" << openPct << "%)"
                  << " flipped=" << flippedTris << "/" << outTc << " (" << flippedPct << "%)"
                  << " edgeRatio=" << qm.edgeRatio
                  << " ms=" << res.stats.elapsedMs << "\n";
        // Small-area count is diagnostic; only locally degenerate triangles gate this benchmark.
        if (qm.nonManifoldEdges != 0u || qm.vertexLinkNonManifoldVertices != 0u ||
            qm.degenerateTriangles != 0u || qm.windingConflictEdges != 0u ||
            openPct >= 2.0 || flippedPct >= 0.5) {
            std::cerr << "[FAIL] Thin-wall baseline exceeded acceptance limits for target=" << targetTris << "\n";
            allOk = false;
        }
    }

    if (!outputDir.empty()) {
        const auto jsonPath = outputDir / L"quality.json";
        const auto textPath = outputDir / L"quality.txt";
        std::ofstream json(jsonPath, std::ios::binary | std::ios::out);
        std::ofstream textFile(textPath, std::ios::binary | std::ios::out);
        CHECK(json.good() && textFile.good(), "Could not create thin-wall quality reports");

        json << std::setprecision(10)
             << "{\n  \"flipped_metric_note\": \"Output triangle centroid is compared with the nearest source triangle normal; this is a proxy and can be ambiguous between close or opposing sheets.\",\n"
             << "  \"small_area_metric_note\": \"Counts finite triangles with squared double area <= model diagonal^4 * 1e-24; this is a scale diagnostic, not by itself a degeneracy verdict.\",\n"
             << "  \"degenerate_metric_note\": \"Counts invalid indices, non-finite area, or triangles whose squared double area <= maxEdgeLengthSq^2 * 1e-24.\",\n"
             << "  \"targets\": [\n";
        textFile << "Flipped metric: output triangle centroid compared with the nearest source triangle normal. "
                    "This is a proxy and can be ambiguous between close or opposing sheets.\n"
                    "Small-area metric: finite triangles with squared double area <= model diagonal^4 * 1e-24; diagnostic only.\n"
                    "Degenerate metric: invalid indices, non-finite area, or squared double area <= maxEdgeLengthSq^2 * 1e-24.\n";
        for (std::size_t i = 0u; i < reports.size(); ++i) {
            const auto& report = reports[i];
            const auto& qm = report.quality;
            if (i != 0u) json << ",\n";
            json << "    {\"target_triangles\": " << report.targetTriangles
                 << ", \"output_quads\": " << report.outputQuads
                 << ", \"remaining_triangles\": " << report.remainingTriangles
                 << ", \"output_triangles\": " << report.outputTriangles
                 << ", \"non_manifold_edges\": " << qm.nonManifoldEdges
                 << ", \"vertex_link_non_manifold_vertices\": " << qm.vertexLinkNonManifoldVertices
                 << ", \"small_area_triangles\": " << qm.smallAreaTriangles
                 << ", \"degenerate_triangles\": " << qm.degenerateTriangles
                 << ", \"winding_conflict_edges\": " << qm.windingConflictEdges
                 << ", \"open_edges\": " << qm.openEdges
                 << ", \"total_edges\": " << qm.totalEdges
                 << ", \"open_percent\": " << report.openPercent
                 << ", \"nearest_source_normal_flipped_triangles\": " << report.flippedTriangles
                 << ", \"nearest_source_normal_flipped_percent\": " << report.flippedPercent
                 << ", \"median_edge\": " << qm.medianEdge
                 << ", \"max_edge\": " << qm.maxEdge
                 << ", \"edge_ratio\": " << qm.edgeRatio
                 << ", \"mean_min_triangle_angle_degrees\": " << qm.meanMinTriAngleDeg
                 << ", \"glb\": \"thin_wall_target_" << report.targetTriangles << ".glb\""
                 << ", \"obj\": \"thin_wall_target_" << report.targetTriangles << ".obj\"}";

            textFile << "target=" << report.targetTriangles
                     << " quads=" << report.outputQuads
                     << " remainingTris=" << report.remainingTriangles
                     << " outputTris=" << report.outputTriangles
                     << " nonManifoldEdges=" << qm.nonManifoldEdges
                     << " vertexLinkNonManifoldVertices=" << qm.vertexLinkNonManifoldVertices
                     << " smallAreaTriangles=" << qm.smallAreaTriangles
                     << " degenerateTriangles=" << qm.degenerateTriangles
                     << " windingConflictEdges=" << qm.windingConflictEdges
                     << " openEdges=" << qm.openEdges << "/" << qm.totalEdges
                     << " openPercent=" << report.openPercent
                     << " nearestSourceNormalFlipped=" << report.flippedTriangles
                     << "/" << report.outputTriangles
                     << " flippedPercent=" << report.flippedPercent
                     << " medianEdge=" << qm.medianEdge
                     << " maxEdge=" << qm.maxEdge
                     << " edgeRatio=" << qm.edgeRatio
                     << " meanMinTriangleAngleDeg=" << qm.meanMinTriAngleDeg << "\n";
        }
        json << "\n  ]\n}\n";
        CHECK(json.good() && textFile.good(), "Failed while writing thin-wall quality reports");
        std::cout << "[THIN-WALL ARTIFACTS] " << outputDir.string() << "\n";
    }
    if (!allOk) return 1;
    std::cout << "[PASS] Thin-wall baseline benchmark verified\n";
    return 0;
}

#include "model_feature_geometry_tests.inc"

} // namespace

int wmain(int argc, wchar_t** argv) {
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const auto tmpDir = std::filesystem::temp_directory_path() /
        (L"qiewer_model_optimize_tests_" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::create_directories(tmpDir, ec);

    if (argc >= 2 && std::wstring(argv[1]) == L"--quality-glb") {
        const int result = argc == 3 ? TestGlbRetopoQuality(argv[2], false) : 1;
        std::filesystem::remove_all(tmpDir, ec);
        if (SUCCEEDED(coHr)) CoUninitialize();
        return result;
    }
    for (int i=1;i<argc;++i) if(std::wstring(argv[i])==L"--feature-geometry") {
        const int featureResult=TestFeatureGeometryRegressions();
        std::filesystem::remove_all(tmpDir,ec);
        if(SUCCEEDED(coHr)) CoUninitialize();
        return featureResult;
    }
    bool hasBenchOutputDir = false;
    std::filesystem::path relativeBenchOutputDir;
    for (int i = 1; i < argc; ++i) {
        if (std::wstring(argv[i]) != L"--bench-output-dir") continue;
        if (hasBenchOutputDir || i + 1 >= argc || std::wstring(argv[i + 1]).rfind(L"--", 0u) == 0u) {
            std::cerr << "[FAIL] --bench-output-dir requires one relative project path\n";
            if (SUCCEEDED(coHr)) CoUninitialize();
            return 1;
        }
        relativeBenchOutputDir = std::filesystem::path(argv[++i]);
        hasBenchOutputDir = true;
    }

    for (int i = 1; i + 1 < argc; ++i) {
        if (std::wstring(argv[i]) == L"--thin-wall-bench") {
            std::filesystem::path outputDir;
            if (hasBenchOutputDir) {
                if (relativeBenchOutputDir.is_absolute() || relativeBenchOutputDir.has_root_name() ||
                    relativeBenchOutputDir.has_root_directory()) {
                    std::cerr << "[FAIL] Bench output must be a project-relative path\n";
                    std::filesystem::remove_all(tmpDir, ec);
                    if (SUCCEEDED(coHr)) CoUninitialize();
                    return 1;
                }
                for (const auto& component : relativeBenchOutputDir) {
                    if (component == L"..") {
                        std::cerr << "[FAIL] Bench output cannot leave the project directory\n";
                        std::filesystem::remove_all(tmpDir, ec);
                        if (SUCCEEDED(coHr)) CoUninitialize();
                        return 1;
                    }
                }
                const auto first = relativeBenchOutputDir.begin();
                if (first == relativeBenchOutputDir.end() ||
                    (*first != L"test_artifacts" && *first != L"out")) {
                    std::cerr << "[FAIL] Bench output must be under test_artifacts or out\n";
                    std::filesystem::remove_all(tmpDir, ec);
                    if (SUCCEEDED(coHr)) CoUninitialize();
                    return 1;
                }
                const auto projectRoot = std::filesystem::current_path();
                if (!std::filesystem::exists(projectRoot / L"AGENTS.md") ||
                    !std::filesystem::exists(projectRoot / L"external" / L"QiewerAdvancedPreview")) {
                    std::cerr << "[FAIL] Run from the Qiewer project root to write bench artifacts\n";
                    std::filesystem::remove_all(tmpDir, ec);
                    if (SUCCEEDED(coHr)) CoUninitialize();
                    return 1;
                }
                const auto canonicalRoot = std::filesystem::weakly_canonical(projectRoot, ec);
                const auto canonicalOutput = std::filesystem::weakly_canonical(projectRoot / relativeBenchOutputDir, ec);
                const auto outputRelative = canonicalOutput.lexically_relative(canonicalRoot);
                const auto outputFirst = outputRelative.begin();
                if (ec || outputRelative.empty() || outputRelative.is_absolute() ||
                    outputFirst == outputRelative.end() || *outputFirst == L"..") {
                    std::cerr << "[FAIL] Bench output resolves outside the Qiewer project\n";
                    std::filesystem::remove_all(tmpDir, ec);
                    if (SUCCEEDED(coHr)) CoUninitialize();
                    return 1;
                }
                outputDir = canonicalOutput;
            }
            const int brc = TestThinWallBenchmark(argv[i + 1], outputDir);
            std::filesystem::remove_all(tmpDir, ec);
            if (SUCCEEDED(coHr)) CoUninitialize();
            return brc;
        }
    }
    if (hasBenchOutputDir) {
        std::cerr << "[FAIL] --bench-output-dir is only valid with --thin-wall-bench\n";
        std::filesystem::remove_all(tmpDir, ec);
        if (SUCCEEDED(coHr)) CoUninitialize();
        return 1;
    }

    int rc = 0;
    if (TestFeatureGeometryRegressions() != 0) rc = 1;
    if (rc == 0 && TestUntexturedFastPathAndFormats(tmpDir) != 0) rc = 1;
    if (rc == 0 && TestTexturedUnlitTransferAndExport(tmpDir) != 0) rc = 1;
    if (rc == 0 && TestCancellation() != 0) rc = 1;
    if (rc == 0 && TestDynamicRetopoPlanAndGuidance() != 0) rc = 1;
    if (rc == 0 && TestInstantRemeshQuadDominantAndWireframe(tmpDir) != 0) rc = 1;
    if (rc == 0 && TestInstantRemeshUniformTriangles6Sy() != 0) rc = 1;
    if (rc == 0 && TestStage3SkipProtectionAndBakedQuad() != 0) rc = 1;
    if (rc == 0 && TestHardSurfaceCubeAlignment() != 0) rc = 1;
    if (rc == 0 && TestUnimodularRotationSymmetry() != 0) rc = 1;
    if (rc == 0 && TestSymmetryCleanupScaleInvariant() != 0) rc = 1;
    if (rc == 0 && TestMeshQualitySeparatesSmallAreaAndDegenerateTriangles() != 0) rc = 1;
    if (rc == 0 && TestCurvedSourceFacetDeviation() != 0) rc = 1;
    if (rc == 0 && TestThinSurfaceCollapseEmbedding() != 0) rc = 1;
    if (rc == 0 && TestSourceRetopoShadingFans() != 0) rc = 1;
    if (rc == 0 && TestThreeLayerThinBoxRetopo() != 0) rc = 1;
    if (rc == 0 && TestMixedDensitySculptureOnFlatBase() != 0) rc = 1;
    if (rc == 0) {
        // Always exercise export, reload and both optimizers on the same input,
        // regardless of which local models happen to exist on the runner.
        const auto fixture = tmpDir / L"mixed_density.glb";
        std::wstring error;
        if (!ExportModelToFile(MakeMixedDensitySculptureOnPlinth(), nullptr, nullptr,
                               fixture.wstring(), ModelExportFormat::Glb, error)) {
            std::wcerr << L"[FAIL] Cannot export GLB quality fixture: " << error << L"\n";
            rc = 1;
        } else {
            rc = TestGlbRetopoQuality(fixture, true);
        }
    }

    for (int i = 1; rc == 0 && i + 1 < argc; ++i) {
        if (std::wstring(argv[i]) == L"--real-glb") {
            if (TestRealGlb(argv[i + 1], tmpDir) != 0) rc = 1;
        }
    }

    std::filesystem::remove_all(tmpDir, ec);
    if (SUCCEEDED(coHr)) CoUninitialize();
    return rc;
}
