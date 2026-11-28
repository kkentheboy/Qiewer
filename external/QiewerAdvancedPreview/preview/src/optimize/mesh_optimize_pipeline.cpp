#include <qiewer_preview/optimize/model_optimize_pipeline.h>

#include "mesh_cleanup_internal.h"
#include "unlit_texture_transfer_internal.h"

#include <meshoptimizer.h>
#include <xatlas.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <unordered_map>
#include <vector>

using namespace DirectX;

namespace qiewer::preview::optimize {

namespace {

bool IsCancelled(const OptimizeCancelFn& cancelled) {
    return cancelled && cancelled();
}

void EmitProgress(const OptimizeProgressFn& cb, ModelOptimizeStage stage, float frac, const wchar_t* label) {
    if (cb) cb(stage, std::clamp(frac, 0.0f, 1.0f), label);
}

struct XatlasProgressContext final {
    OptimizeCancelFn cancel;
    OptimizeProgressFn progress;
};

bool XatlasProgressCallback(xatlas::ProgressCategory category, int progress, void* userData) {
    auto* ctx = static_cast<XatlasProgressContext*>(userData);
    if (!ctx) return true;
    if (ctx->cancel && ctx->cancel()) return false;
    if (ctx->progress) {
        const float base = (category == xatlas::ProgressCategory::PackCharts) ? 0.65f : 0.1f;
        const float span = (category == xatlas::ProgressCategory::PackCharts) ? 0.35f : 0.55f;
        const float frac = base + span * (static_cast<float>(std::clamp(progress, 0, 100)) / 100.0f);
        ctx->progress(ModelOptimizeStage::UvUnwrap, frac, L"正在自动展开整洁 UV (xatlas)…");
    }
    return true;
}

bool SimplifyWorkingMesh(
    detail::WorkingMesh& mesh,
    std::size_t targetIndexCount,
    bool preserveUvAttributes,
    bool lockMarkedVertices,
    const OptimizeCancelFn& cancelled) {
    if (mesh.positions.empty() || mesh.indices.size() < 6u) return true;
    if (targetIndexCount >= mesh.indices.size()) return true;
    if (IsCancelled(cancelled)) return false;

    const std::size_t vCount = mesh.positions.size();
    const std::size_t iCount = mesh.indices.size();
    targetIndexCount = std::max<std::size_t>(12u, (targetIndexCount / 3u) * 3u);

    std::vector<unsigned int> dstIndices(iCount);
    const unsigned int opts = lockMarkedVertices ? meshopt_SimplifyLockBorder : 0u;
    float resultError = 0.0f;
    std::size_t simplifiedCount = 0u;

    if (preserveUvAttributes && mesh.hasValidUvs && mesh.uvs.size() == vCount) {
        // Pack UV0 as 2 float attributes so QEM respects existing clean UV layout
        std::vector<float> attrs(vCount * 2u);
        for (std::size_t i = 0; i < vCount; ++i) {
            attrs[i * 2u + 0u] = mesh.uvs[i].x;
            attrs[i * 2u + 1u] = mesh.uvs[i].y;
        }
        const float attrWeights[2] = {0.5f, 0.5f};
        const unsigned char* locks =
            (lockMarkedVertices && mesh.vertexLocks.size() == vCount) ? mesh.vertexLocks.data() : nullptr;

        simplifiedCount = meshopt_simplifyWithAttributes(
            dstIndices.data(),
            mesh.indices.data(),
            iCount,
            &mesh.positions[0].x,
            vCount,
            sizeof(XMFLOAT3),
            attrs.data(),
            sizeof(float) * 2u,
            attrWeights,
            2u,
            locks,
            targetIndexCount,
            0.25f, // generous max error so user target triangle count is reached cleanly
            opts,
            &resultError);
    } else {
        const unsigned char* locks =
            (lockMarkedVertices && mesh.vertexLocks.size() == vCount) ? mesh.vertexLocks.data() : nullptr;
        if (locks) {
            simplifiedCount = meshopt_simplifyWithAttributes(
                dstIndices.data(),
                mesh.indices.data(),
                iCount,
                &mesh.positions[0].x,
                vCount,
                sizeof(XMFLOAT3),
                nullptr,
                0u,
                nullptr,
                0u,
                locks,
                targetIndexCount,
                0.25f,
                opts,
                &resultError);
        } else {
            simplifiedCount = meshopt_simplify(
                dstIndices.data(),
                mesh.indices.data(),
                iCount,
                &mesh.positions[0].x,
                vCount,
                sizeof(XMFLOAT3),
                targetIndexCount,
                0.25f,
                opts,
                &resultError);
        }

        // If strict border/sharp locks prevented approaching target count, relax error slightly
        if (simplifiedCount > targetIndexCount * 3u / 2u && simplifiedCount < iCount) {
            const std::size_t sloppyTarget = targetIndexCount;
            const std::size_t retryCount = meshopt_simplify(
                dstIndices.data(),
                mesh.indices.data(),
                iCount,
                &mesh.positions[0].x,
                vCount,
                sizeof(XMFLOAT3),
                sloppyTarget,
                0.6f,
                0u,
                &resultError);
            if (retryCount >= 12u && retryCount < simplifiedCount) {
                simplifiedCount = retryCount;
            }
        }
    }

    if (simplifiedCount < 3u) return true;
    dstIndices.resize(simplifiedCount);

    // Compact vertices referenced by dstIndices
    std::vector<std::uint32_t> remap(vCount, UINT32_MAX);
    std::vector<XMFLOAT3> newPos;
    std::vector<XMFLOAT3> newNorm;
    std::vector<XMFLOAT2> newUv;
    newPos.reserve(vCount);
    newNorm.reserve(vCount);
    if (!mesh.uvs.empty()) newUv.reserve(vCount);

    for (unsigned int& idx : dstIndices) {
        if (remap[idx] == UINT32_MAX) {
            const std::uint32_t next = static_cast<std::uint32_t>(newPos.size());
            remap[idx] = next;
            newPos.push_back(mesh.positions[idx]);
            newNorm.push_back(idx < mesh.normals.size() ? mesh.normals[idx] : XMFLOAT3{0.0f, 1.0f, 0.0f});
            if (!mesh.uvs.empty()) newUv.push_back(idx < mesh.uvs.size() ? mesh.uvs[idx] : XMFLOAT2{0.0f, 0.0f});
        }
        idx = remap[idx];
    }

    mesh.positions = std::move(newPos);
    mesh.normals = std::move(newNorm);
    if (!mesh.uvs.empty()) mesh.uvs = std::move(newUv);
    mesh.indices.assign(dstIndices.begin(), dstIndices.end());
    mesh.triMaterials.assign(mesh.indices.size() / 3u, 0u);
    mesh.vertexLocks.clear();
    return true;
}

bool UnwrapWithXatlas(
    detail::WorkingMesh& mesh,
    std::uint32_t targetTexSize,
    std::uint32_t paddingPx,
    ModelData& outModel,
    std::uint32_t& outChartCount,
    std::wstring& error,
    const OptimizeCancelFn& cancelled,
    const OptimizeProgressFn& progress) {
    outChartCount = 0u;
    if (mesh.positions.empty() || mesh.indices.size() < 3u) {
        error = L"UV 展开失败：网格为空。";
        return false;
    }

    xatlas::Atlas* atlas = xatlas::Create();
    if (!atlas) {
        error = L"UV 展开失败：无法创建 xatlas 实例。";
        return false;
    }

    XatlasProgressContext pctx{cancelled, progress};
    xatlas::SetProgressCallback(atlas, XatlasProgressCallback, &pctx);

    xatlas::MeshDecl decl{};
    decl.vertexCount = static_cast<std::uint32_t>(mesh.positions.size());
    decl.vertexPositionData = mesh.positions.data();
    decl.vertexPositionStride = sizeof(XMFLOAT3);
    if (mesh.normals.size() == mesh.positions.size()) {
        decl.vertexNormalData = mesh.normals.data();
        decl.vertexNormalStride = sizeof(XMFLOAT3);
    }
    decl.indexCount = static_cast<std::uint32_t>(mesh.indices.size());
    decl.indexData = mesh.indices.data();
    decl.indexFormat = xatlas::IndexFormat::UInt32;

    const xatlas::AddMeshError addErr = xatlas::AddMesh(atlas, decl, 1u);
    if (addErr != xatlas::AddMeshError::Success) {
        xatlas::Destroy(atlas);
        error = L"UV 展开失败：xatlas 添加网格出错。";
        return false;
    }

    xatlas::ChartOptions chartOpts{};
    chartOpts.maxChartArea = 0.0f;
    chartOpts.maxBoundaryLength = 0.0f;
    chartOpts.normalDeviationWeight = 1.2f;
    chartOpts.roundnessWeight = 0.01f;
    chartOpts.straightnessWeight = 4.0f;
    chartOpts.normalSeamWeight = 2.0f;
    chartOpts.textureSeamWeight = 0.5f;
    chartOpts.maxCost = 6.0f;
    chartOpts.maxIterations = 1u;

    xatlas::PackOptions packOpts{};
    packOpts.resolution = targetTexSize > 0u ? std::clamp(targetTexSize, 512u, 4096u) : 2048u;
    packOpts.padding = std::clamp(paddingPx / 2u, 2u, 16u);
    packOpts.bilinear = true;
    packOpts.blockAlign = false;
    packOpts.bruteForce = false;

    xatlas::Generate(atlas, chartOpts, packOpts);

    if (IsCancelled(cancelled)) {
        xatlas::Destroy(atlas);
        error = L"用户已取消优化。";
        return false;
    }
    if (atlas->meshCount == 0u || atlas->width == 0u || atlas->height == 0u) {
        xatlas::Destroy(atlas);
        error = L"UV 展开失败：xatlas 未生成有效 UV 图集。";
        return false;
    }

    const xatlas::Mesh& xm = atlas->meshes[0];
    outChartCount = xm.chartCount;
    const float invW = 1.0f / static_cast<float>(atlas->width);
    const float invH = 1.0f / static_cast<float>(atlas->height);

    outModel.vertices.resize(xm.vertexCount);
    for (std::uint32_t i = 0u; i < xm.vertexCount; ++i) {
        const xatlas::Vertex& xv = xm.vertexArray[i];
        const std::uint32_t srcIdx = xv.xref < mesh.positions.size() ? xv.xref : 0u;
        Vertex v{};
        v.position = mesh.positions[srcIdx];
        v.normal = srcIdx < mesh.normals.size() ? mesh.normals[srcIdx] : XMFLOAT3{0.0f, 1.0f, 0.0f};
        v.uv0 = {xv.uv[0] * invW, xv.uv[1] * invH};
        v.uv1 = v.uv0;
        outModel.vertices[i] = v;
    }
    outModel.indices.assign(xm.indexArray, xm.indexArray + xm.indexCount);
    xatlas::Destroy(atlas);
    return true;
}

} // namespace

bool RunModelOptimizePipeline(
    const ModelData& source,
    const ModelOptimizeOptions& options,
    OptimizedModelResult& outResult,
    std::wstring& error,
    const OptimizeCancelFn& cancelled,
    const OptimizeProgressFn& progress) {
    const auto tStart = std::chrono::steady_clock::now();
    outResult = {};
    error.clear();

    if (source.empty()) {
        error = L"输入 3D 模型为空，无法执行优化。";
        return false;
    }
    if (IsCancelled(cancelled)) {
        error = L"用户已取消优化。";
        return false;
    }

    const ModelTextureSummary texSummary = AnalyzeModelTextures(source);
    outResult.textureSummary = texSummary;
    outResult.stats.inputVertices = source.vertices.size();
    outResult.stats.inputTriangles = source.indices.size() / 3u;

    const bool hasTextures = (texSummary.hasAnyTexture != 0u);
    const bool runUvAndBake = hasTextures && options.enableBake &&
                              (options.uvStrategy == OptimizeUvStrategy::RebuildAndBake);
    const bool preserveOriginalUv = hasTextures &&
                                    (!options.enableBake || options.uvStrategy == OptimizeUvStrategy::PreserveOriginalUv);
    outResult.stats.skippedUvAndBake = !runUvAndBake;

    // Build working copy (source stays completely read-only as High-Poly baking reference!)
    EmitProgress(progress, ModelOptimizeStage::Cleanup, 0.05f, L"正在读取并准备网格拓扑…");
    detail::WorkingMesh work = detail::BuildWorkingMeshFromModel(source);

    // =========================================================================
    // Stage 1: Mesh Cleanup
    // =========================================================================
    if (options.enableCleanup) {
        EmitProgress(progress, ModelOptimizeStage::Cleanup, 0.35f, L"① 正在焊接重复顶点并清理拓扑…");
        detail::CleanupResult cstats{};
        detail::CleanupWorkingMesh(work, options, preserveOriginalUv, cstats, cancelled);
        outResult.stats.weldedVertices = cstats.weldedVertices;
        outResult.stats.removedDegenerateTriangles = cstats.removedDegenerateTriangles;
        outResult.stats.filledHoleTriangles = cstats.filledHoleTriangles;
        outResult.stats.removedIslandTriangles = cstats.removedIslandTriangles;
        if (IsCancelled(cancelled)) {
            error = L"用户已取消优化。";
            return false;
        }
    }

    // =========================================================================
    // Stage 2: Retopology / Curvature-Adaptive Decimation + Symmetry + Quad
    // =========================================================================
    bool usedSymmetry = false;
    float symmetryPlaneCoord = 0.0f;
    if (options.enableRetopo) {
        EmitProgress(progress, ModelOptimizeStage::Retopo, 0.1f, L"② 正在分析曲率特征与对称轴…");

        if (options.symmetryAxis != OptimizeSymmetryAxis::None && !preserveOriginalUv) {
            usedSymmetry = detail::SliceMeshForSymmetry(
                work, options.symmetryAxis, options.symmetryCenter, symmetryPlaneCoord);
        }

        const std::size_t currentTris = work.indices.size() / 3u;
        std::size_t targetTris = currentTris;
        if (options.useRatio) {
            const float ratio = std::clamp(options.targetRatio, 0.01f, 1.0f);
            targetTris = std::max<std::size_t>(4u, static_cast<std::size_t>(std::llround(
                static_cast<double>(outResult.stats.inputTriangles) * ratio)));
        } else {
            targetTris = std::max<std::size_t>(4u, static_cast<std::size_t>(options.targetTriangles));
        }
        if (usedSymmetry) {
            targetTris = std::max<std::size_t>(4u, targetTris / 2u);
        }

        detail::ComputeSimplificationVertexLocks(
            work, options.preserveSharpEdges, options.sharpAngleDeg, options.preserveBorders);

        EmitProgress(progress, ModelOptimizeStage::Retopo, 0.45f, L"② 正在执行曲率自适应减面…");
        const bool needLocks = usedSymmetry || options.preserveSharpEdges || options.preserveBorders;
        if (!SimplifyWorkingMesh(work, targetTris * 3u, preserveOriginalUv, needLocks, cancelled)) {
            error = L"用户已取消优化。";
            return false;
        }

        if (usedSymmetry) {
            EmitProgress(progress, ModelOptimizeStage::Retopo, 0.75f, L"② 正在镜像缝合对称网格…");
            detail::MirrorAndWeldSymmetryMesh(work, options.symmetryAxis, symmetryPlaneCoord);
        }
        outResult.stats.usedSymmetry = usedSymmetry;
    }

    detail::RecomputeSmoothNormals(work);

    // Optional Quad-Dominant conversion (retains exact vertices/silhouette, 0 holes)
    const bool buildQuads = options.enableRetopo && (options.faceType == OptimizeFaceType::QuadDominant);
    if (buildQuads) {
        EmitProgress(progress, ModelOptimizeStage::Retopo, 0.9f, L"② 正在整理四边形主导拓扑…");
        detail::BuildQuadDominantTopology(work, outResult.quadFaces, outResult.triFaces, 38.0f);
        outResult.stats.usedQuadDominant = true;
    } else {
        const std::size_t tc = work.indices.size() / 3u;
        outResult.triFaces.reserve(tc);
        for (std::size_t t = 0; t < tc; ++t) {
            outResult.triFaces.push_back({
                work.indices[t * 3u + 0u],
                work.indices[t * 3u + 1u],
                work.indices[t * 3u + 2u],
            });
        }
    }

    if (IsCancelled(cancelled)) {
        error = L"用户已取消优化。";
        return false;
    }

    // =========================================================================
    // Stage 3: Auto UV Unwrap & Pure Unlit Texture Transfer (SKIPPED IF UNTEXTURED!)
    // =========================================================================
    auto outModel = std::make_shared<ModelData>();
    outModel->sourcePath = source.sourcePath;
    outModel->formatLabel = source.formatLabel;
    outModel->materialSetName = source.materialSetName;
    outModel->materialPreview = source.materialPreview;

    if (runUvAndBake) {
        EmitProgress(progress, ModelOptimizeStage::UvUnwrap, 0.05f, L"③ 正在自动展开整洁 UV (xatlas)…");
        const std::uint32_t texTarget = options.targetTextureSize > 0u
            ? options.targetTextureSize
            : (texSummary.maxTextureEdge > 0u ? std::min<std::uint32_t>(texSummary.maxTextureEdge, 4096u) : 2048u);

        if (!UnwrapWithXatlas(
                work, texTarget, options.edgePaddingPx, *outModel,
                outResult.stats.uvChartCount, error, cancelled, progress)) {
            return false;
        }

        // Preserve quad topology mapping after xatlas splits seam vertices:
        // xatlas keeps triangle ordering 1:1 with work.indices!
        if (buildQuads && outModel->indices.size() == work.indices.size()) {
            const std::size_t qCount = outResult.quadFaces.size();
            outResult.quadFaces.clear();
            outResult.quadFaces.reserve(qCount);
            for (std::size_t q = 0; q < qCount; ++q) {
                // First triangle of quad: (q0, q1, q2); second triangle: (q0, q2, q3)
                const std::size_t base = q * 6u;
                outResult.quadFaces.push_back({
                    outModel->indices[base + 0u],
                    outModel->indices[base + 1u],
                    outModel->indices[base + 2u],
                    outModel->indices[base + 5u],
                });
            }
            outResult.triFaces.clear();
            for (std::size_t idx = qCount * 6u; idx + 2u < outModel->indices.size(); idx += 3u) {
                outResult.triFaces.push_back({
                    outModel->indices[idx + 0u],
                    outModel->indices[idx + 1u],
                    outModel->indices[idx + 2u],
                });
            }
        }

        detail::ComputeModelBoundsAndTangents(*outModel);

        if (!detail::TransferTexturesUnlit(
                source, *outModel, texSummary, options,
                outResult.stats.bakedTextureWidth, outResult.stats.bakedTextureHeight,
                error, cancelled, progress)) {
            return false;
        }
    } else {
        // Untextured Fast Path OR Preserve-Original-UV Path
        outModel->vertices.resize(work.positions.size());
        for (std::size_t i = 0; i < work.positions.size(); ++i) {
            Vertex v{};
            v.position = work.positions[i];
            v.normal = i < work.normals.size() ? work.normals[i] : XMFLOAT3{0.0f, 1.0f, 0.0f};
            if (preserveOriginalUv && i < work.uvs.size()) {
                v.uv0 = work.uvs[i];
                v.uv1 = work.uvs[i];
            }
            outModel->vertices[i] = v;
        }
        outModel->indices = std::move(work.indices);
        outModel->materials = source.materials;
        if (outModel->materials.empty()) outModel->materials.push_back({});
        outModel->submeshes.clear();
        outModel->submeshes.push_back({0u, static_cast<std::uint32_t>(outModel->indices.size()), 0u, {}});
        detail::ComputeModelBoundsAndTangents(*outModel);
    }

    // Optimize vertex cache order when purely triangles (quad mode keeps adjacent quad pairs intact)
    if (!buildQuads && !outModel->indices.empty() && !outModel->vertices.empty()) {
        std::vector<unsigned int> optIdx(outModel->indices.size());
        meshopt_optimizeVertexCache(
            optIdx.data(), outModel->indices.data(), outModel->indices.size(), outModel->vertices.size());
        outModel->indices.assign(optIdx.begin(), optIdx.end());
    }

    // Populate accurate face counts for Model3D HUD
    outModel->sourceFaces.quads = static_cast<std::uint64_t>(outResult.quadFaces.size());
    outModel->sourceFaces.triangles = buildQuads
        ? static_cast<std::uint64_t>(outResult.triFaces.size())
        : static_cast<std::uint64_t>(outModel->indices.size() / 3u);
    outModel->sourceFaces.ngons = 0u;

    outResult.stats.outputVertices = outModel->vertices.size();
    outResult.stats.outputTriangles = outModel->indices.size() / 3u;
    outResult.stats.outputQuads = outResult.quadFaces.size();
    outResult.stats.elapsedMs = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - tStart).count());
    outResult.model = std::move(outModel);

    EmitProgress(progress, ModelOptimizeStage::Finalize, 1.0f, L"模型优化完成");
    return true;
}

} // namespace qiewer::preview::optimize
