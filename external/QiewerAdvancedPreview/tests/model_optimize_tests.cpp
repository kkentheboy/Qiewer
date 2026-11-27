#include <qiewer_preview/asset_loaders.h>
#include <qiewer_preview/optimize/model_exporter.h>
#include <qiewer_preview/optimize/model_optimize_pipeline.h>

#include <Windows.h>
#include <objbase.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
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

int TestRealGlb(const std::wstring& realPath, const std::filesystem::path& /*tmpDir*/) {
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

    const auto outGlb = std::filesystem::path(L"c:\\Users\\Ken\\Desktop\\Qiewer\\test_artifacts\\retopo_poc\\real_cpp_optimized.glb");
    std::error_code mkEc;
    std::filesystem::create_directories(outGlb.parent_path(), mkEc);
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

} // namespace

int wmain(int argc, wchar_t** argv) {
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const auto tmpDir = std::filesystem::temp_directory_path() / L"qiewer_model_optimize_tests";
    std::error_code ec;
    std::filesystem::create_directories(tmpDir, ec);

    int rc = 0;
    if (TestUntexturedFastPathAndFormats(tmpDir) != 0) rc = 1;
    if (rc == 0 && TestTexturedUnlitTransferAndExport(tmpDir) != 0) rc = 1;
    if (rc == 0 && TestCancellation() != 0) rc = 1;
    if (rc == 0 && TestDynamicRetopoPlanAndGuidance() != 0) rc = 1;

    for (int i = 1; rc == 0 && i + 1 < argc; ++i) {
        if (std::wstring(argv[i]) == L"--real-glb") {
            if (TestRealGlb(argv[i + 1], tmpDir) != 0) rc = 1;
        }
    }

    std::filesystem::remove_all(tmpDir, ec);
    if (SUCCEEDED(coHr)) CoUninitialize();
    return rc;
}
