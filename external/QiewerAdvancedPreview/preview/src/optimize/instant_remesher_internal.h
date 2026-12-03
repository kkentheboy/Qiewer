#pragma once

#include "mesh_cleanup_internal.h"

#include <array>
#include <cstdint>
#include <vector>

namespace qiewer::preview::optimize::detail {

struct InstantRemeshOptions final {
    int symmetry = 4;                     // 4 = pure/dominant quad (4-Sy), 6 = uniform triangle (6-Sy)
    std::size_t targetTriangles = 10000u; // Target triangle budget (4-Sy targets targetTriangles / 2 quads)
    bool pureQuadSubdivision = true;      // When symmetry==4 and targetQuads>=64: solve at 1/4 res + 1-step quad subdivision
    bool preserveSharpEdges = true;
    float sharpAngleDeg = 45.0f;
    bool preserveBorders = true;
    bool hasSymmetryPlane = false;
    OptimizeSymmetryAxis symmetryAxis = OptimizeSymmetryAxis::None;
    float symmetryPlaneCoord = 0.0f;
};

struct InstantRemeshOutput final {
    std::vector<DirectX::XMFLOAT3> positions;
    std::vector<DirectX::XMFLOAT3> normals;
    std::vector<std::uint32_t> triIndices;                 // Triangulated indices (quads emit 2 adjacent tris: q0,q1,q2 and q0,q2,q3)
    std::vector<std::array<std::uint32_t, 4>> quadFaces;   // Populated when symmetry == 4
    std::vector<std::array<std::uint32_t, 3>> triFaces;    // Remaining tris (or all tris when symmetry == 6)
    bool usedPureQuadSubdivision = false;
    bool preservedSourceConnectivity = false;
};

// Run unified 4-Sy / 6-Sy Instant Field-Aligned Remeshing (Jakob et al. 2015) on a cleaned WorkingMesh.
// Operates purely on 3D geometry (ignoring input UVs so field alignment remains parameter-free and global).
// Returns false on cancellation or if extraction fails to produce a valid mesh (caller may fall back to QEM).
bool RunInstantRemesh(
    const WorkingMesh& input,
    const InstantRemeshOptions& options,
    InstantRemeshOutput& out,
    const OptimizeCancelFn& cancelled = {},
    const OptimizeProgressFn& progress = {});

// Mirror a positive-half InstantRemeshOutput across `planeCoord` along `axis`,
// welding vertices on the symmetry plane and reversing winding while preserving
// exact quadFaces/triFaces pairing and triIndices ordering.
void MirrorAndWeldQuadTopology(
    WorkingMesh& mesh,
    std::vector<std::array<std::uint32_t, 4>>& quadFaces,
    std::vector<std::array<std::uint32_t, 3>>& triFaces,
    OptimizeSymmetryAxis axis,
    float planeCoord);

// Test hook exposing CompatPositionExtrinsicWithShifts + BestBasisRotationK + UnimodularRotate + LatticeGridDist.
int ComputeInstantRemeshEdgeGridDist(
    int symmetry,
    DirectX::XMFLOAT3 pi, DirectX::XMFLOAT3 vi, DirectX::XMFLOAT3 ni, DirectX::XMFLOAT3 oi,
    DirectX::XMFLOAT3 pj, DirectX::XMFLOAT3 vj, DirectX::XMFLOAT3 nj, DirectX::XMFLOAT3 oj,
    float rho);

// Rebuild planar/crease corner shading without changing the admitted triangles.
bool RebuildSourceRetopoShading(WorkingMesh& mesh,
    std::vector<std::array<std::uint32_t, 4>>& quads,
    std::vector<std::array<std::uint32_t, 3>>& triangles,
    bool preserveSharpEdges, float sharpAngleDeg, std::vector<std::uint32_t>& topologyRepresentatives,
    const OptimizeCancelFn& cancelled = {});

// Test seam for the source-connectivity collapse admission used by thin surfaces.
bool InstantRemeshCollapsePreservesEmbedding(
    const WorkingMesh& mesh, std::uint32_t first, std::uint32_t second,
    DirectX::XMFLOAT3 candidate, float rho);

// Test seam for the production constrained 2-to-2 triangle quality operator.
bool InstantRemeshImproveQualityForTesting(
    WorkingMesh& mesh, float rho, const OptimizeCancelFn& cancelled = {});

// Test seam for interior chord deviation: on-source vertices do not certify a facet.
bool InstantRemeshFacetFitsSource(const WorkingMesh& source,
    const std::array<DirectX::XMFLOAT3, 3>& triangle, float maxSourceError);

} // namespace qiewer::preview::optimize::detail
