#pragma once

#include "../mesh_cleanup_internal.h"

#include <array>
#include <complex>
#include <cstdint>
#include <vector>

// Execution-only numerical helpers for the existing optimize pipeline. All
// state belongs to one task; these types own no Session, scheduling or cache.
namespace qiewer::preview::optimize::detail::quadwild {

using Point2 = std::array<double, 2>;
using Point3 = std::array<double, 3>;

struct FieldOptions final {
    bool preserveSharpEdges = true;
    bool preserveBorders = true;
    double sharpAngleDeg = 45.0;
    std::uint32_t maxFaces = 1000000u;
    std::uint32_t maxIterations = 4096u;
    double relativeResidual = 1.0e-10;
};

struct Halfedge final {
    std::uint32_t from = UINT32_MAX;
    std::uint32_t to = UINT32_MAX;
    std::uint32_t face = UINT32_MAX;
    std::uint32_t next = UINT32_MAX;
    std::uint32_t twin = UINT32_MAX;
    bool feature = false;
    // A direction angle in this face becomes angle + transportToTwin there.
    double transportToTwin = 0.0;
};

struct FaceFrame final {
    Point3 normal{}, axisU{}, axisV{};
    double area = 0.0;
};

struct Topology final {
    std::vector<Halfedge> halfedges;
    std::vector<FaceFrame> frames;
    // Oriented face fan at each vertex; a boundary fan is an open path.
    std::vector<std::vector<std::uint32_t>> vertexFans;
    std::vector<std::uint8_t> boundaryVertices;
    std::vector<std::uint32_t> faceComponents;
    std::uint32_t componentCount = 0u;
};

struct FieldResult final {
    WorkingMesh mesh;
    Topology topology;
    std::vector<std::complex<double>> unitValues;
    std::vector<double> angles;
    // Interior quarter-index: +1 gives three prongs, -1 five. Boundaries use 0.
    std::vector<int> quarterIndices;
    std::vector<std::uint8_t> constrainedFaces;
    std::uint32_t gaugeCount = 0u;
    std::uint32_t splitFaces = 0u;
    std::uint32_t iterations = 0u;
    double residual = 0.0;
};

bool BuildTopology(const WorkingMesh& mesh, const FieldOptions& options,
                   Topology& output, std::wstring& error,
                   const OptimizeCancelFn& cancelled = {});

// Incompatible feature tangents on one face are separated by a source-tracked
// centroid split, never averaged or overwritten. Output publishes only on success.
bool SolveCrossField(const WorkingMesh& mesh, const FieldOptions& options,
                     FieldResult& output, std::wstring& error,
                     const OptimizeCancelFn& cancelled = {},
                     const OptimizeProgressFn& progress = {});

struct OrientedArc final {
    std::uint32_t arc = UINT32_MAX;
    bool reversed = false;
};

struct ArcTarget final {
    double length = 0.0;
    double weight = 1.0;
    std::uint32_t minSegments = 1u;
    // Zero uses the caller's maxArcSegments. Equal min/max fixes a count.
    std::uint32_t maxSegments = 0u;
};

struct PatchSides final {
    // A logical side may contain multiple canonical subarcs at T-junctions.
    std::vector<std::vector<OrientedArc>> sides;
};

struct SubdivisionProblem final {
    std::vector<ArcTarget> arcs;
    std::vector<PatchSides> patches;
    double targetEdgeLength = 1.0;
};

struct SubdivisionOptions final {
    std::uint32_t maxArcSegments = 65536u;
    std::uint32_t maxVariables = 100000u;
    std::uint32_t maxRows = 300000u;
    std::uint32_t maxNonzeros = 1000000u;
    std::uint32_t maxNodes = 100000u;
    double timeLimitSeconds = 10.0;
};

struct SubdivisionResult final {
    std::vector<std::uint32_t> arcSegments;
    // Four-sided regular grids have no sectors. Fan blocks use x_i * x_(i+1),
    // and physical side i has x_i + x_(i+2) intervals (indices modulo n).
    std::vector<std::vector<std::uint32_t>> patchSectors;
    double objective = 0.0;
};

bool SolveSubdivisions(const SubdivisionProblem& problem, const SubdivisionOptions& options,
                       SubdivisionResult& output, std::wstring& error,
                       const OptimizeCancelFn& cancelled = {});

struct PatchTemplate final {
    std::vector<Point2> points;
    std::vector<std::array<std::uint32_t, 4>> quads;
    // Each side follows the polygon CCW and includes both corner endpoints.
    std::vector<std::vector<std::uint32_t>> boundarySides;
};

bool BuildPatchTemplate(const std::vector<std::uint32_t>& sideSegments,
                        const std::vector<std::uint32_t>& sectors,
                        std::uint32_t maxVertices, PatchTemplate& output,
                        std::wstring& error, const OptimizeCancelFn& cancelled = {});

} // namespace qiewer::preview::optimize::detail::quadwild
