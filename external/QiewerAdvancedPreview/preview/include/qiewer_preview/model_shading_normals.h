#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace qiewer::preview::shading {

// Source topology is independent of the GPU vertex deduplication and contains
// only original polygon boundaries (never triangulation diagonals).
enum class Identity : uint8_t { Indexed, IndexedWithSeams, ExactPosition };
enum class Mode : uint8_t { Original, Flat, Smooth, Angle };
enum class Status : uint8_t { Ok, Invalid, Budget, Cancelled };
using Position = std::array<double, 3>;
using ReadVertex = std::function<Position(uint32_t)>;
using Cancel = std::function<bool()>;
struct SourceFace { uint32_t begin, count, instance; };
// Store the full 64-bit identity as two words to avoid the trailing four
// bytes of alignment padding per corner (important for triangle soups).
struct SourceCorner {
    uint32_t geometricVertex = 0;
    uint32_t geometricDomain = 0;
    uint32_t renderIndex = 0;
    constexpr SourceCorner(uint64_t id=0, uint32_t render=0) noexcept
        : geometricVertex(static_cast<uint32_t>(id)), geometricDomain(static_cast<uint32_t>(id>>32u)), renderIndex(render) {}
    constexpr uint64_t GeometricId() const noexcept { return (uint64_t{geometricDomain}<<32u)|geometricVertex; }
};
static_assert(sizeof(SourceCorner)==3*sizeof(uint32_t), "compact source corner storage");
struct SourceTopology {
    Identity identity = Identity::Indexed;
    std::vector<SourceFace> faces;
    std::vector<SourceCorner> corners;
    std::vector<uint32_t> triangleCorners;
};

struct FanLink { uint32_t a, b, c, d; double cosine; };
struct Cache {
    std::vector<Position> faceNormals;
    std::vector<uint32_t> cornerFaces;
    std::vector<double> weights;
    std::vector<FanLink> links;
};
struct CornerNormal { Position normal; uint32_t fan; };

// Functions publish only on success. byteBudget covers CPU scratch and the
// output (including any previous output capacity retained until publication).
// Caller must separately charge immutable inputs, other live resources and GPU.
// The cache belongs to one immutable topology/position payload only.
Status BuildCache(const SourceTopology& source, size_t vertexCount,
                  const ReadVertex& position, size_t byteBudget, Cache& output,
                  const Cancel& cancelled = {});
Status Solve(const SourceTopology& source, const Cache& cache, Mode mode,
             unsigned angleDeg, const ReadVertex& importedNormal,
             size_t byteBudget, std::vector<CornerNormal>& output,
             const Cancel& cancelled = {});

// Geometry-only output. Callers retain every other attribute by copying the
// indicated original render vertex and leave triangle/submesh order unchanged.
using TexCoord = std::array<double, 2>;
using ReadUV = std::function<TexCoord(uint32_t, unsigned)>;
using ReadNormalUVSet = std::function<unsigned(size_t triangleIndex)>;
struct RemappedVertex {
    uint32_t originalRenderIndex;
    Position normal;
    std::array<double, 4> tangent;
};
struct Remap {
    std::vector<RemappedVertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<uint32_t> wireIndices;
};
Status BuildRemap(const SourceTopology& source, const std::vector<CornerNormal>& normals,
                  size_t originalVertexCount, const std::vector<uint32_t>& originalIndices,
                  const std::vector<uint32_t>& originalWireIndices,
                  const ReadVertex& position, const ReadUV& uv, const ReadNormalUVSet& normalUVSet,
                  size_t maxVertices, size_t byteBudget, Remap& output,
                  const Cancel& cancelled = {});

} // namespace qiewer::preview::shading
