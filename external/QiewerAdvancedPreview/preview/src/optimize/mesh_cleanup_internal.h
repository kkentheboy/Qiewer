#pragma once

#include <qiewer_preview/optimize/model_optimize_types.h>

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace qiewer::preview::optimize::detail {

enum class SourceRefState : std::uint8_t {
    Source,
    Synthetic,
    Unmapped,
};

struct SourceCornerRef final {
    std::uint32_t sourceFaceId = UINT32_MAX;
    std::array<double, 3> bary{};
    SourceRefState state = SourceRefState::Unmapped;
};

struct SourceSurfaceSnapshot final {
    // Immutable task-local source authority. sourceFaceId is the raw triangle
    // offset in `indices` divided by three, independent of submesh order.
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<std::uint32_t> triMaterials;
};

struct WorkingMesh final {
    std::vector<DirectX::XMFLOAT3> positions;
    std::vector<DirectX::XMFLOAT3> normals;
    std::vector<DirectX::XMFLOAT2> uvs;
    // Triangle list (3 * triCount indices into positions)
    std::vector<std::uint32_t> indices;
    // Material index per triangle (size == indices.size() / 3)
    std::vector<std::uint32_t> triMaterials;
    // Optional per-vertex lock mask (e.g. symmetry center / border / sharp)
    std::vector<std::uint8_t> vertexLocks;
    bool hasValidUvs = false;
    // Null for all legacy callers. In a source-tracked preprocessing mesh,
    // there is one triple per current triangle; its three corners must map
    // into one original source triangle. This is not the later retopo
    // per-texel / multi-source-triangle correspondence.
    std::shared_ptr<const SourceSurfaceSnapshot> sourceSnapshot;
    std::vector<std::array<SourceCornerRef, 3>> sourceCorners;
};

// A high-confidence fit to an ordered, closed, planar circular feature.
struct SourceCircleFit final {
    DirectX::XMFLOAT3 center{}, normal{};
    float radius = 0.0f;
};
bool FitSourceCircle(const std::vector<DirectX::XMFLOAT3>& points,
                     float planeTolerance, float relativeRadialTolerance, SourceCircleFit& out);

struct CleanupResult final {
    std::uint64_t weldedVertices = 0u;
    std::uint64_t removedDegenerateTriangles = 0u;
    std::uint64_t filledHoleTriangles = 0u;
    std::uint64_t removedIslandTriangles = 0u;
    bool sourceWeldSkipped = false;
};

float ComputeBoundingDiagonal(const std::vector<DirectX::XMFLOAT3>& positions,
                              DirectX::XMFLOAT3* outMin = nullptr,
                              DirectX::XMFLOAT3* outMax = nullptr) noexcept;

WorkingMesh BuildWorkingMeshFromModel(const ModelData& source);
bool BuildSourceTrackedWorkingMesh(const ModelData& source, WorkingMesh& outMesh, std::wstring& error);
bool ValidateSourceCorrespondence(const WorkingMesh& mesh, std::wstring& error);
void InvalidateSourceCorrespondence(WorkingMesh& mesh);

void CleanupWorkingMesh(
    WorkingMesh& mesh,
    const ModelOptimizeOptions& options,
    bool keepUvSeamsSeparated,
    CleanupResult& outStats,
    const OptimizeCancelFn& cancelled = {});

// Slice positive half-space along symmetry axis, locking vertices on the
// symmetry plane so subsequent simplification stays flush to the mirror plane.
bool SliceMeshForSymmetry(
    WorkingMesh& mesh,
    OptimizeSymmetryAxis axis,
    OptimizeSymmetryCenter centerMode,
    float& outPlaneCoord);

// Mirror simplified positive half back across `planeCoord` and weld seam.
void MirrorAndWeldSymmetryMesh(
    WorkingMesh& mesh,
    OptimizeSymmetryAxis axis,
    float planeCoord);

// Mark sharp-feature edges (dihedral > sharpAngleDeg) and open boundary edges
// in `mesh.vertexLocks` for `meshopt_simplify` lock flags.
void ComputeSimplificationVertexLocks(
    WorkingMesh& mesh,
    bool preserveSharpEdges,
    float sharpAngleDeg,
    bool preserveBorders);

void RecomputeSmoothNormals(WorkingMesh& mesh);

// Merge coplanar/smooth triangle pairs into clean quads (preserving exact
// silhouette and zero holes). Outputs quadFaces, remaining triFaces, and
// reorders mesh.indices so every quad emits its 2 triangles adjacently.
void BuildQuadDominantTopology(
    WorkingMesh& mesh,
    std::vector<std::array<std::uint32_t, 4>>& outQuads,
    std::vector<std::array<std::uint32_t, 3>>& outTris,
    float maxDihedralDeg = 38.0f);

void ComputeModelBoundsAndTangents(ModelData& model);

} // namespace qiewer::preview::optimize::detail
