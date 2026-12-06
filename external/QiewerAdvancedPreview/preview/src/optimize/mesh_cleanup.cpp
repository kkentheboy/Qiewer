#include "mesh_cleanup_internal.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <cstddef>
#include <limits>
#include <map>
#include <numeric>
#include <queue>
#include <unordered_map>
#include <unordered_set>

using namespace DirectX;

namespace qiewer::preview::optimize::detail {

namespace {

constexpr float kPi = 3.14159265358979323846f;

inline XMFLOAT3 Sub3(const XMFLOAT3& a, const XMFLOAT3& b) noexcept {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
inline XMFLOAT3 Add3(const XMFLOAT3& a, const XMFLOAT3& b) noexcept {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
inline XMFLOAT3 Mul3(const XMFLOAT3& a, float s) noexcept {
    return {a.x * s, a.y * s, a.z * s};
}
inline XMFLOAT3 Cross3(const XMFLOAT3& a, const XMFLOAT3& b) noexcept {
    return {
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x,
    };
}
inline float Dot3(const XMFLOAT3& a, const XMFLOAT3& b) noexcept {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
inline float LenSq3(const XMFLOAT3& a) noexcept {
    return Dot3(a, a);
}
inline float Len3(const XMFLOAT3& a) noexcept {
    return std::sqrt(LenSq3(a));
}
inline XMFLOAT3 Normalize3(const XMFLOAT3& a) noexcept {
    const float len = Len3(a);
    if (len < 1.0e-12f) return {0.0f, 1.0f, 0.0f};
    const float inv = 1.0f / len;
    return {a.x * inv, a.y * inv, a.z * inv};
}

inline std::uint64_t PackUndirectedEdge(std::uint32_t a, std::uint32_t b) noexcept {
    const std::uint32_t lo = a < b ? a : b;
    const std::uint32_t hi = a < b ? b : a;
    return (static_cast<std::uint64_t>(lo) << 32u) | static_cast<std::uint64_t>(hi);
}

inline std::uint64_t PackDirectedEdge(std::uint32_t a, std::uint32_t b) noexcept {
    return (static_cast<std::uint64_t>(a) << 32u) | static_cast<std::uint64_t>(b);
}

bool HasSourceTracking(const WorkingMesh& mesh) noexcept {
    return static_cast<bool>(mesh.sourceSnapshot);
}

SourceCornerRef MakeNonSourceRef(SourceRefState state) noexcept {
    SourceCornerRef ref{};
    ref.state = state;
    return ref;
}

std::array<SourceCornerRef, 3> MakeNonSourceTriangleRefs(SourceRefState state) noexcept {
    return {{MakeNonSourceRef(state), MakeNonSourceRef(state), MakeNonSourceRef(state)}};
}

SourceCornerRef InterpolateSourceRef(
    const SourceCornerRef& a,
    const SourceCornerRef& b,
    double t) noexcept {
    if (a.state == SourceRefState::Synthetic && b.state == SourceRefState::Synthetic) {
        return MakeNonSourceRef(SourceRefState::Synthetic);
    }
    if (a.state != SourceRefState::Source || b.state != SourceRefState::Source ||
        a.sourceFaceId != b.sourceFaceId || a.sourceFaceId == UINT32_MAX) {
        return MakeNonSourceRef(SourceRefState::Unmapped);
    }
    SourceCornerRef result{};
    result.sourceFaceId = a.sourceFaceId;
    result.state = SourceRefState::Source;
    for (std::size_t i = 0; i < result.bary.size(); ++i) {
        result.bary[i] = a.bary[i] * (1.0 - t) + b.bary[i] * t;
    }
    return result;
}

struct SpatialKey final {
    std::int64_t x = 0;
    std::int64_t y = 0;
    std::int64_t z = 0;
    std::int64_t u = 0;
    std::int64_t v = 0;
    bool operator==(const SpatialKey& o) const noexcept {
        return x == o.x && y == o.y && z == o.z && u == o.u && v == o.v;
    }
};

struct SpatialKeyHash final {
    std::size_t operator()(const SpatialKey& k) const noexcept {
        std::uint64_t h = 14695981039346656037ull;
        auto mix = [&](std::int64_t val) {
            h ^= static_cast<std::uint64_t>(val);
            h *= 1099511628211ull;
        };
        mix(k.x);
        mix(k.y);
        mix(k.z);
        mix(k.u);
        mix(k.v);
        return static_cast<std::size_t>(h);
    }
};

struct TriKey final {
    std::uint32_t a = 0u;
    std::uint32_t b = 0u;
    std::uint32_t c = 0u;
    bool operator==(const TriKey& o) const noexcept {
        return a == o.a && b == o.b && c == o.c;
    }
};

struct TriKeyHash final {
    std::size_t operator()(const TriKey& k) const noexcept {
        std::uint64_t h = static_cast<std::uint64_t>(k.a) * 73856093ull ^
                          static_cast<std::uint64_t>(k.b) * 19349663ull ^
                          static_cast<std::uint64_t>(k.c) * 83492791ull;
        return static_cast<std::size_t>(h);
    }
};

float GetAxis(const XMFLOAT3& p, OptimizeSymmetryAxis axis) noexcept {
    switch (axis) {
    case OptimizeSymmetryAxis::X: return p.x;
    case OptimizeSymmetryAxis::Y: return p.y;
    case OptimizeSymmetryAxis::Z: return p.z;
    default: return 0.0f;
    }
}

void SetAxis(XMFLOAT3& p, OptimizeSymmetryAxis axis, float val) noexcept {
    switch (axis) {
    case OptimizeSymmetryAxis::X: p.x = val; break;
    case OptimizeSymmetryAxis::Y: p.y = val; break;
    case OptimizeSymmetryAxis::Z: p.z = val; break;
    default: break;
    }
}

void CompactUnusedVertices(WorkingMesh& mesh) {
    const std::size_t vCount = mesh.positions.size();
    std::vector<std::uint32_t> remap(vCount, UINT32_MAX);
    std::vector<XMFLOAT3> newPos;
    std::vector<XMFLOAT3> newNorm;
    std::vector<XMFLOAT2> newUv;
    std::vector<std::uint8_t> newLock;
    newPos.reserve(vCount);
    newNorm.reserve(vCount);
    if (!mesh.uvs.empty()) newUv.reserve(vCount);
    if (!mesh.vertexLocks.empty()) newLock.reserve(vCount);

    for (std::uint32_t& idx : mesh.indices) {
        if (idx >= vCount) continue;
        if (remap[idx] == UINT32_MAX) {
            const std::uint32_t next = static_cast<std::uint32_t>(newPos.size());
            remap[idx] = next;
            newPos.push_back(mesh.positions[idx]);
            newNorm.push_back(idx < mesh.normals.size() ? mesh.normals[idx] : XMFLOAT3{0.0f, 1.0f, 0.0f});
            if (!mesh.uvs.empty()) {
                newUv.push_back(idx < mesh.uvs.size() ? mesh.uvs[idx] : XMFLOAT2{0.0f, 0.0f});
            }
            if (!mesh.vertexLocks.empty()) {
                newLock.push_back(idx < mesh.vertexLocks.size() ? mesh.vertexLocks[idx] : 0u);
            }
        }
        idx = remap[idx];
    }

    mesh.positions = std::move(newPos);
    mesh.normals = std::move(newNorm);
    if (!mesh.uvs.empty()) mesh.uvs = std::move(newUv);
    if (!mesh.vertexLocks.empty()) mesh.vertexLocks = std::move(newLock);
}

void WeldVerticesMappedPass(WorkingMesh& mesh, float eps, bool keepUvSeams, std::uint64_t& outWelded,
                            bool exact, const std::vector<std::uint8_t>* boundary = nullptr) {
    if (mesh.positions.empty()) return;
    const float invEps = eps > 1.0e-10f ? (1.0f / eps) : 1.0e5f;
    const std::size_t oldCount = mesh.positions.size();

    std::unordered_map<SpatialKey, std::uint32_t, SpatialKeyHash> table;
    table.reserve(oldCount);
    std::vector<std::uint32_t> remap(oldCount, 0u);
    std::vector<XMFLOAT3> newPos;
    std::vector<XMFLOAT3> newNorm;
    std::vector<XMFLOAT2> newUv;
    std::vector<std::uint8_t> newLock;
    newPos.reserve(oldCount);
    newNorm.reserve(oldCount);
    if (!mesh.uvs.empty()) newUv.reserve(oldCount);
    if (!mesh.vertexLocks.empty()) newLock.reserve(oldCount);

    for (std::size_t i = 0; i < oldCount; ++i) {
        const XMFLOAT3& p = mesh.positions[i];
        SpatialKey key{};
        const auto bits = [](float value) -> std::int64_t {
            if (value == 0.0f) value = 0.0f;
            std::uint32_t result = 0u;
            std::memcpy(&result, &value, sizeof(result));
            return result;
        };
        key.x = exact ? bits(p.x) : static_cast<std::int64_t>(std::llround(static_cast<double>(p.x) * invEps));
        key.y = exact ? bits(p.y) : static_cast<std::int64_t>(std::llround(static_cast<double>(p.y) * invEps));
        key.z = exact ? bits(p.z) : static_cast<std::int64_t>(std::llround(static_cast<double>(p.z) * invEps));
        if (keepUvSeams && i < mesh.uvs.size()) {
            key.u = exact ? bits(mesh.uvs[i].x) : static_cast<std::int64_t>(std::llround(static_cast<double>(mesh.uvs[i].x) * 10000.0));
            key.v = exact ? bits(mesh.uvs[i].y) : static_cast<std::int64_t>(std::llround(static_cast<double>(mesh.uvs[i].y) * 10000.0));
        }
        std::uint32_t target = static_cast<std::uint32_t>(newPos.size());
        bool inserted = true;
        if (!boundary || (*boundary)[i]) {
            const auto entry = table.emplace(key, target);
            target = entry.first->second;
            inserted = entry.second;
            if (!inserted && !exact) {
                const auto delta = Sub3(p, newPos[target]);
                const bool tooFar = Dot3(delta, delta) > eps * eps;
                const bool opposing = i < mesh.normals.size() &&
                    Dot3(Normalize3(mesh.normals[i]), Normalize3(newNorm[target])) < -0.1f;
                if (tooFar || opposing) { target = static_cast<std::uint32_t>(newPos.size()); inserted = true; }
            }
        }
        if (inserted) {
            newPos.push_back(p);
            newNorm.push_back(i < mesh.normals.size() ? mesh.normals[i] : XMFLOAT3{0.0f, 1.0f, 0.0f});
            if (!mesh.uvs.empty()) newUv.push_back(i < mesh.uvs.size() ? mesh.uvs[i] : XMFLOAT2{0.0f, 0.0f});
            if (!mesh.vertexLocks.empty()) newLock.push_back(i < mesh.vertexLocks.size() ? mesh.vertexLocks[i] : 0u);
        } else if (!mesh.vertexLocks.empty() && i < mesh.vertexLocks.size()) {
            newLock[target] = static_cast<std::uint8_t>(newLock[target] | mesh.vertexLocks[i]);
        }
        remap[i] = target;
    }

    for (std::uint32_t& idx : mesh.indices) {
        if (idx < oldCount) idx = remap[idx];
    }

    outWelded += (oldCount >= newPos.size()) ? static_cast<std::uint64_t>(oldCount - newPos.size()) : 0u;
    mesh.positions = std::move(newPos);
    mesh.normals = std::move(newNorm);
    if (!mesh.uvs.empty()) mesh.uvs = std::move(newUv);
    if (!mesh.vertexLocks.empty()) mesh.vertexLocks = std::move(newLock);
}

// Exact duplicate attributes are safe to identify first. Proximity welding
// is only a boundary repair: it must not collapse a face, introduce a bad
// edge or disturb a mesh that is already closed.
void WeldVerticesPass(WorkingMesh& mesh, float eps, bool keepUvSeams, std::uint64_t& outWelded) {
    // Position-only welding cannot prove source-sheet identity. Source-tracked
    // preprocessing preserves topology instead of joining ambiguous vertices.
    if (HasSourceTracking(mesh)) return;
    WeldVerticesMappedPass(mesh, eps, keepUvSeams, outWelded, true);
    struct Connectivity final { std::size_t open = 0u, bad = 0u, collapsed = 0u; };
    auto inspect = [](const WorkingMesh& input, std::vector<std::uint8_t>* boundary) {
        struct Edge final { std::uint32_t count = 0u; int balance = 0; };
        std::unordered_map<std::uint64_t, Edge> edges;
        Connectivity state{};
        if (boundary) boundary->assign(input.positions.size(), 0u);
        for (std::size_t i = 0u; i + 2u < input.indices.size(); i += 3u) {
            const auto a = input.indices[i], b = input.indices[i + 1u], c = input.indices[i + 2u];
            if (a == b || b == c || c == a || a >= input.positions.size() ||
                b >= input.positions.size() || c >= input.positions.size()) { ++state.collapsed; continue; }
            const std::uint32_t corners[3]{a, b, c};
            for (int k = 0; k < 3; ++k) {
                const auto u = corners[k], v = corners[(k + 1) % 3];
                auto& edge = edges[PackUndirectedEdge(u, v)];
                ++edge.count; edge.balance += u < v ? 1 : -1;
            }
        }
        for (const auto& entry : edges) {
            if (entry.second.count == 1u) {
                ++state.open;
                if (boundary) {
                    (*boundary)[static_cast<std::uint32_t>(entry.first >> 32u)] = 1u;
                    (*boundary)[static_cast<std::uint32_t>(entry.first)] = 1u;
                }
            } else if (entry.second.count != 2u || entry.second.balance != 0) ++state.bad;
        }
        return state;
    };
    std::vector<std::uint8_t> boundary;
    const auto before = inspect(mesh, &boundary);
    if (before.open == 0u || before.bad != 0u) return;
    WorkingMesh candidate = mesh;
    std::uint64_t merged = 0u;
    WeldVerticesMappedPass(candidate, eps, keepUvSeams, merged, false, &boundary);
    if (merged == 0u) return;
    const auto after = inspect(candidate, nullptr);
    if (after.bad != 0u || after.collapsed != before.collapsed || after.open >= before.open) return;
    mesh = std::move(candidate);
    outWelded += merged;
}

void CleanDegenerateAndDuplicateTriangles(WorkingMesh& mesh, double minDoubleAreaSq, std::uint64_t& outRemoved) {
    const std::size_t triCount = mesh.indices.size() / 3u;
    const bool sourceTracked = HasSourceTracking(mesh);
    if (sourceTracked && mesh.sourceCorners.size() != triCount) InvalidateSourceCorrespondence(mesh);
    std::vector<std::uint32_t> newIndices;
    std::vector<std::uint32_t> newMats;
    std::vector<std::array<SourceCornerRef, 3>> newSourceCorners;
    newIndices.reserve(mesh.indices.size());
    newMats.reserve(triCount);
    if (sourceTracked) newSourceCorners.reserve(triCount);

    std::unordered_set<TriKey, TriKeyHash> seen;
    seen.reserve(triCount);

    for (std::size_t t = 0; t < triCount; ++t) {
        const std::uint32_t i0 = mesh.indices[t * 3u + 0u];
        const std::uint32_t i1 = mesh.indices[t * 3u + 1u];
        const std::uint32_t i2 = mesh.indices[t * 3u + 2u];
        if (i0 == i1 || i1 == i2 || i2 == i0 ||
            i0 >= mesh.positions.size() || i1 >= mesh.positions.size() || i2 >= mesh.positions.size()) {
            ++outRemoved;
            continue;
        }
        const double e1x = static_cast<double>(mesh.positions[i1].x) - mesh.positions[i0].x;
        const double e1y = static_cast<double>(mesh.positions[i1].y) - mesh.positions[i0].y;
        const double e1z = static_cast<double>(mesh.positions[i1].z) - mesh.positions[i0].z;
        const double e2x = static_cast<double>(mesh.positions[i2].x) - mesh.positions[i0].x;
        const double e2y = static_cast<double>(mesh.positions[i2].y) - mesh.positions[i0].y;
        const double e2z = static_cast<double>(mesh.positions[i2].z) - mesh.positions[i0].z;
        const double cx = e1y * e2z - e1z * e2y;
        const double cy = e1z * e2x - e1x * e2z;
        const double cz = e1x * e2y - e1y * e2x;
        const double doubleAreaSq = cx * cx + cy * cy + cz * cz;
        if (!std::isfinite(doubleAreaSq) || doubleAreaSq <= minDoubleAreaSq) {
            ++outRemoved;
            continue;
        }
        std::uint32_t s[3] = {i0, i1, i2};
        std::sort(s, s + 3);
        TriKey key{s[0], s[1], s[2]};
        if (!seen.insert(key).second) {
            ++outRemoved;
            continue;
        }
        newIndices.push_back(i0);
        newIndices.push_back(i1);
        newIndices.push_back(i2);
        newMats.push_back(t < mesh.triMaterials.size() ? mesh.triMaterials[t] : 0u);
        if (sourceTracked) newSourceCorners.push_back(mesh.sourceCorners[t]);
    }

    mesh.indices = std::move(newIndices);
    mesh.triMaterials = std::move(newMats);
    if (sourceTracked) mesh.sourceCorners = std::move(newSourceCorners);
    CompactUnusedVertices(mesh);
}

void RemoveTinyFloatingIslandsPass(WorkingMesh& mesh, float minAreaRatio, std::uint64_t& outRemovedTris) {
    const std::size_t triCount = mesh.indices.size() / 3u;
    if (triCount < 16u) return;
    const bool sourceTracked = HasSourceTracking(mesh);
    if (sourceTracked && mesh.sourceCorners.size() != triCount) InvalidateSourceCorrespondence(mesh);

    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> edgeTris;
    edgeTris.reserve(triCount * 2u);
    std::vector<double> triArea(triCount, 0.0);
    double totalArea = 0.0;

    for (std::size_t t = 0; t < triCount; ++t) {
        const std::uint32_t i0 = mesh.indices[t * 3u + 0u];
        const std::uint32_t i1 = mesh.indices[t * 3u + 1u];
        const std::uint32_t i2 = mesh.indices[t * 3u + 2u];
        const double area = 0.5 * static_cast<double>(Len3(Cross3(
            Sub3(mesh.positions[i1], mesh.positions[i0]),
            Sub3(mesh.positions[i2], mesh.positions[i0]))));
        triArea[t] = area;
        totalArea += area;
        edgeTris[PackUndirectedEdge(i0, i1)].push_back(static_cast<std::uint32_t>(t));
        edgeTris[PackUndirectedEdge(i1, i2)].push_back(static_cast<std::uint32_t>(t));
        edgeTris[PackUndirectedEdge(i2, i0)].push_back(static_cast<std::uint32_t>(t));
    }
    if (totalArea <= 1.0e-12) return;

    std::vector<std::int32_t> compId(triCount, -1);
    std::vector<double> compArea;
    std::vector<std::uint32_t> compTriCount;
    std::vector<std::uint32_t> stack;
    stack.reserve(1024u);

    for (std::size_t t = 0; t < triCount; ++t) {
        if (compId[t] >= 0) continue;
        const std::int32_t cid = static_cast<std::int32_t>(compArea.size());
        double areaSum = 0.0;
        std::uint32_t count = 0u;
        compId[t] = cid;
        stack.push_back(static_cast<std::uint32_t>(t));
        while (!stack.empty()) {
            const std::uint32_t cur = stack.back();
            stack.pop_back();
            areaSum += triArea[cur];
            ++count;
            const std::uint32_t v[3] = {
                mesh.indices[cur * 3u + 0u],
                mesh.indices[cur * 3u + 1u],
                mesh.indices[cur * 3u + 2u],
            };
            for (int e = 0; e < 3; ++e) {
                const auto it = edgeTris.find(PackUndirectedEdge(v[e], v[(e + 1) % 3]));
                if (it == edgeTris.end()) continue;
                for (std::uint32_t nb : it->second) {
                    if (compId[nb] < 0) {
                        compId[nb] = cid;
                        stack.push_back(nb);
                    }
                }
            }
        }
        compArea.push_back(areaSum);
        compTriCount.push_back(count);
    }

    if (compArea.size() <= 1u) return;

    const std::int32_t largest = static_cast<std::int32_t>(
        std::max_element(compArea.begin(), compArea.end()) - compArea.begin());
    std::vector<std::uint32_t> newIndices;
    std::vector<std::uint32_t> newMats;
    std::vector<std::array<SourceCornerRef, 3>> newSourceCorners;
    newIndices.reserve(mesh.indices.size());
    newMats.reserve(triCount);
    if (sourceTracked) newSourceCorners.reserve(triCount);

    for (std::size_t t = 0; t < triCount; ++t) {
        const std::int32_t cid = compId[t];
        const bool keep = (cid == largest) ||
                          (compArea[static_cast<std::size_t>(cid)] >= totalArea * static_cast<double>(minAreaRatio));
        if (keep) {
            newIndices.push_back(mesh.indices[t * 3u + 0u]);
            newIndices.push_back(mesh.indices[t * 3u + 1u]);
            newIndices.push_back(mesh.indices[t * 3u + 2u]);
            newMats.push_back(t < mesh.triMaterials.size() ? mesh.triMaterials[t] : 0u);
            if (sourceTracked) newSourceCorners.push_back(mesh.sourceCorners[t]);
        } else {
            ++outRemovedTris;
        }
    }

    if (outRemovedTris > 0u) {
        mesh.indices = std::move(newIndices);
        mesh.triMaterials = std::move(newMats);
        if (sourceTracked) mesh.sourceCorners = std::move(newSourceCorners);
        CompactUnusedVertices(mesh);
    }
}

void UnifyWindingPass(WorkingMesh& mesh) {
    const std::size_t triCount = mesh.indices.size() / 3u;
    if (triCount == 0u) return;
    const bool sourceTracked = HasSourceTracking(mesh);
    if (sourceTracked && mesh.sourceCorners.size() != triCount) InvalidateSourceCorrespondence(mesh);
    auto swapTriangleWinding = [&](std::uint32_t tri) {
        std::swap(mesh.indices[static_cast<std::size_t>(tri) * 3u + 1u],
                  mesh.indices[static_cast<std::size_t>(tri) * 3u + 2u]);
        if (sourceTracked) std::swap(mesh.sourceCorners[tri][1], mesh.sourceCorners[tri][2]);
    };

    struct EdgeUse final {
        std::uint32_t tri = 0u;
        std::uint32_t from = 0u;
        std::uint32_t to = 0u;
    };

    std::unordered_map<std::uint64_t, std::vector<EdgeUse>> edgeMap;
    edgeMap.reserve(triCount * 2u);
    for (std::size_t t = 0; t < triCount; ++t) {
        const std::uint32_t v[3] = {
            mesh.indices[t * 3u + 0u],
            mesh.indices[t * 3u + 1u],
            mesh.indices[t * 3u + 2u],
        };
        for (int e = 0; e < 3; ++e) {
            edgeMap[PackUndirectedEdge(v[e], v[(e + 1) % 3])].push_back(
                {static_cast<std::uint32_t>(t), v[e], v[(e + 1) % 3]});
        }
    }

    std::vector<std::uint8_t> visited(triCount, 0u);
    std::vector<std::uint32_t> compTris;
    std::queue<std::uint32_t> q;

    for (std::size_t seed = 0; seed < triCount; ++seed) {
        if (visited[seed]) continue;
        compTris.clear();
        visited[seed] = 1u;
        q.push(static_cast<std::uint32_t>(seed));

        bool closedComponent = true;
        while (!q.empty()) {
            const std::uint32_t cur = q.front();
            q.pop();
            compTris.push_back(cur);
            const std::uint32_t v[3] = {
                mesh.indices[cur * 3u + 0u],
                mesh.indices[cur * 3u + 1u],
                mesh.indices[cur * 3u + 2u],
            };
            for (int e = 0; e < 3; ++e) {
                const auto it = edgeMap.find(PackUndirectedEdge(v[e], v[(e + 1) % 3]));
                if (it == edgeMap.end()) continue;
                if (it->second.size() != 2u) {
                    closedComponent = false;
                    continue;
                }
                for (const EdgeUse& use : it->second) {
                    if (use.tri == cur || visited[use.tri]) continue;
                    // Consistent orientation across a manifold edge requires opposite directed half-edges.
                    const std::uint32_t nv[3] = {
                        mesh.indices[use.tri * 3u + 0u],
                        mesh.indices[use.tri * 3u + 1u],
                        mesh.indices[use.tri * 3u + 2u],
                    };
                    bool sameDir = false;
                    for (int ne = 0; ne < 3; ++ne) {
                        if (nv[ne] == v[e] && nv[(ne + 1) % 3] == v[(e + 1) % 3]) {
                            sameDir = true;
                            break;
                        }
                    }
                    if (sameDir) {
                        swapTriangleWinding(use.tri);
                    }
                    visited[use.tri] = 1u;
                    q.push(use.tri);
                }
            }
        }

        // For closed manifold shells, verify signed volume > 0 so normals point outward.
        if (closedComponent && compTris.size() >= 4u) {
            double signedVol6 = 0.0;
            for (std::uint32_t t : compTris) {
                const XMFLOAT3& p0 = mesh.positions[mesh.indices[t * 3u + 0u]];
                const XMFLOAT3& p1 = mesh.positions[mesh.indices[t * 3u + 1u]];
                const XMFLOAT3& p2 = mesh.positions[mesh.indices[t * 3u + 2u]];
                signedVol6 += static_cast<double>(Dot3(p0, Cross3(p1, p2)));
            }
            if (signedVol6 < -1.0e-9) {
                for (std::uint32_t t : compTris) {
                    swapTriangleWinding(t);
                }
            }
        }
    }
}

void FillSmallHolesPass(WorkingMesh& mesh, float maxPerimeter, std::uint32_t maxSides, std::uint64_t& outFilledTris, bool preserveCircularHoles) {
    const std::size_t triCount = mesh.indices.size() / 3u;
    if (triCount == 0u) return;
    const bool sourceTracked = HasSourceTracking(mesh);
    if (sourceTracked && mesh.sourceCorners.size() != triCount) InvalidateSourceCorrespondence(mesh);

    struct HalfEdgeInfo final {
        std::uint32_t count = 0u;
        std::uint32_t from = 0u;
        std::uint32_t to = 0u;
        std::uint32_t mat = 0u;
    };

    std::unordered_map<std::uint64_t, HalfEdgeInfo> edgeCounts;
    edgeCounts.reserve(triCount * 2u);
    for (std::size_t t = 0; t < triCount; ++t) {
        const std::uint32_t v[3] = {
            mesh.indices[t * 3u + 0u],
            mesh.indices[t * 3u + 1u],
            mesh.indices[t * 3u + 2u],
        };
        const std::uint32_t mat = t < mesh.triMaterials.size() ? mesh.triMaterials[t] : 0u;
        for (int e = 0; e < 3; ++e) {
            auto& info = edgeCounts[PackUndirectedEdge(v[e], v[(e + 1) % 3])];
            ++info.count;
            info.from = v[e];
            info.to = v[(e + 1) % 3];
            info.mat = mat;
        }
    }

    // Boundary half-edge for hole filling goes opposite to existing triangle winding: to -> from.
    std::unordered_map<std::uint32_t, std::pair<std::uint32_t, std::uint32_t>> nextBoundary;
    for (const auto& kv : edgeCounts) {
        if (kv.second.count != 1u) continue;
        // Skip ambiguous non-manifold boundary junctions (multiple outgoing boundary edges)
        if (nextBoundary.find(kv.second.to) != nextBoundary.end()) {
            nextBoundary[kv.second.to] = {UINT32_MAX, 0u};
        } else {
            nextBoundary[kv.second.to] = {kv.second.from, kv.second.mat};
        }
    }

    std::unordered_set<std::uint32_t> visitedVerts;
    for (const auto& kv : nextBoundary) {
        const std::uint32_t start = kv.first;
        if (visitedVerts.count(start) || kv.second.first == UINT32_MAX) continue;

        std::vector<std::uint32_t> loop;
        std::uint32_t mat = kv.second.second;
        std::uint32_t cur = start;
        float perimeter = 0.0f;
        bool closed = false;
        while (loop.size() <= maxSides) {
            if (!visitedVerts.insert(cur).second) {
                closed = (cur == start && loop.size() >= 3u);
                break;
            }
            loop.push_back(cur);
            const auto it = nextBoundary.find(cur);
            if (it == nextBoundary.end() || it->second.first == UINT32_MAX) break;
            const std::uint32_t nxt = it->second.first;
            perimeter += Len3(Sub3(mesh.positions[nxt], mesh.positions[cur]));
            cur = nxt;
            if (cur == start && loop.size() >= 3u) {
                closed = true;
                break;
            }
        }
        if (!closed || loop.size() < 3u || loop.size() > maxSides || perimeter > maxPerimeter) continue;

        if (preserveCircularHoles) {
            std::vector<XMFLOAT3> points;
            for (const auto vertex : loop) points.push_back(mesh.positions[vertex]);
            SourceCircleFit circle{};
            if (FitSourceCircle(points, maxPerimeter * 4.0e-6f, 0.001f, circle)) continue;
        }
        // Minimum-angle greedy ear clipping to fill the hole loop cleanly
        while (loop.size() > 3u) {
            std::size_t bestIdx = 0u;
            float bestScore = -FLT_MAX;
            const std::size_t n = loop.size();
            for (std::size_t i = 0; i < n; ++i) {
                const XMFLOAT3& prev = mesh.positions[loop[(i + n - 1u) % n]];
                const XMFLOAT3& curr = mesh.positions[loop[i]];
                const XMFLOAT3& next = mesh.positions[loop[(i + 1u) % n]];
                const XMFLOAT3 a = Normalize3(Sub3(prev, curr));
                const XMFLOAT3 b = Normalize3(Sub3(next, curr));
                const float cosAngle = Dot3(a, b);
                if (cosAngle > bestScore) {
                    bestScore = cosAngle;
                    bestIdx = i;
                }
            }
            const std::uint32_t i0 = loop[(bestIdx + n - 1u) % n];
            const std::uint32_t i1 = loop[bestIdx];
            const std::uint32_t i2 = loop[(bestIdx + 1u) % n];
            mesh.indices.push_back(i0);
            mesh.indices.push_back(i1);
            mesh.indices.push_back(i2);
            mesh.triMaterials.push_back(mat);
            if (sourceTracked) mesh.sourceCorners.push_back(MakeNonSourceTriangleRefs(SourceRefState::Synthetic));
            ++outFilledTris;
            loop.erase(loop.begin() + static_cast<std::ptrdiff_t>(bestIdx));
        }
        if (loop.size() == 3u) {
            mesh.indices.push_back(loop[0]);
            mesh.indices.push_back(loop[1]);
            mesh.indices.push_back(loop[2]);
            mesh.triMaterials.push_back(mat);
            if (sourceTracked) mesh.sourceCorners.push_back(MakeNonSourceTriangleRefs(SourceRefState::Synthetic));
            ++outFilledTris;
        }
    }
}

void TaubinSmoothPass(WorkingMesh& mesh, std::uint32_t iterations, bool preserveBorders) {
    if (iterations == 0u || mesh.positions.empty() || mesh.indices.size() < 3u) return;
    const bool sourceTracked = HasSourceTracking(mesh);
    std::vector<XMFLOAT3> sourcePositionsBefore;
    if (sourceTracked) {
        sourcePositionsBefore = mesh.positions;
        if (mesh.sourceCorners.size() != mesh.indices.size() / 3u) InvalidateSourceCorrespondence(mesh);
    }
    const std::size_t vCount = mesh.positions.size();
    const std::size_t triCount = mesh.indices.size() / 3u;

    std::vector<std::vector<std::uint32_t>> adj(vCount);
    std::unordered_map<std::uint64_t, std::uint32_t> edgeCount;
    edgeCount.reserve(triCount * 2u);
    for (std::size_t t = 0; t < triCount; ++t) {
        const std::uint32_t v[3] = {
            mesh.indices[t * 3u + 0u],
            mesh.indices[t * 3u + 1u],
            mesh.indices[t * 3u + 2u],
        };
        for (int e = 0; e < 3; ++e) {
            const std::uint32_t a = v[e];
            const std::uint32_t b = v[(e + 1) % 3];
            adj[a].push_back(b);
            adj[b].push_back(a);
            ++edgeCount[PackUndirectedEdge(a, b)];
        }
    }
    for (auto& nb : adj) {
        std::sort(nb.begin(), nb.end());
        nb.erase(std::unique(nb.begin(), nb.end()), nb.end());
    }

    std::vector<std::uint8_t> pinned(vCount, 0u);
    if (preserveBorders) {
        for (const auto& kv : edgeCount) {
            if (kv.second == 1u) {
                pinned[static_cast<std::uint32_t>(kv.first >> 32u)] = 1u;
                pinned[static_cast<std::uint32_t>(kv.first & 0xFFFFFFFFu)] = 1u;
            }
        }
    }

    std::vector<XMFLOAT3> nextPos(vCount);
    auto step = [&](float factor) {
        for (std::size_t i = 0; i < vCount; ++i) {
            if (pinned[i] || adj[i].empty()) {
                nextPos[i] = mesh.positions[i];
                continue;
            }
            XMFLOAT3 avg{0.0f, 0.0f, 0.0f};
            for (std::uint32_t nb : adj[i]) avg = Add3(avg, mesh.positions[nb]);
            avg = Mul3(avg, 1.0f / static_cast<float>(adj[i].size()));
            const XMFLOAT3 delta = Sub3(avg, mesh.positions[i]);
            nextPos[i] = Add3(mesh.positions[i], Mul3(delta, factor));
        }
        mesh.positions.swap(nextPos);
    };

    const std::uint32_t clampedIters = std::min<std::uint32_t>(iterations, 10u);
    for (std::uint32_t it = 0; it < clampedIters; ++it) {
        step(0.5f);    // shrink pass (lambda)
        step(-0.53f);  // inflate pass (mu) -> volume-preserving Taubin filter
    }
    if (sourceTracked) {
        std::vector<std::uint8_t> moved(vCount, 0u);
        for (std::size_t i = 0; i < vCount; ++i) {
            const auto& before = sourcePositionsBefore[i];
            const auto& after = mesh.positions[i];
            moved[i] = (before.x != after.x || before.y != after.y || before.z != after.z) ? 1u : 0u;
        }
        for (std::size_t tri = 0; tri < mesh.sourceCorners.size(); ++tri) {
            for (std::size_t corner = 0; corner < 3u; ++corner) {
                const std::uint32_t vertex = mesh.indices[tri * 3u + corner];
                if (vertex < moved.size() && moved[vertex] &&
                    mesh.sourceCorners[tri][corner].state == SourceRefState::Source) {
                    mesh.sourceCorners[tri][corner] = SourceCornerRef{};
                }
            }
        }
    }
}

} // namespace

bool FitSourceCircle(const std::vector<XMFLOAT3>& points, float planeTolerance,
                     float relativeRadialTolerance, SourceCircleFit& out) {
    out = {};
    if (points.size() < 8u || !std::isfinite(planeTolerance) || planeTolerance <= 0.0f ||
        !std::isfinite(relativeRadialTolerance) || relativeRadialTolerance <= 0.0f) return false;
    using Point = std::array<double, 3>;
    const auto subtract = [](const Point& a, const Point& b) -> Point { return {a[0]-b[0], a[1]-b[1], a[2]-b[2]}; };
    const auto dot = [](const Point& a, const Point& b) { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; };
    const auto cross = [](const Point& a, const Point& b) -> Point {
        return {a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0]};
    };
    Point mean{};
    std::vector<Point> vertices;
    vertices.reserve(points.size());
    for (const auto& p : points) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
        vertices.push_back({p.x, p.y, p.z});
        for (int k=0;k<3;++k) mean[k] += vertices.back()[k] / points.size();
    }
    Point normal{};
    double scaleSq = 0.0;
    for (std::size_t i=0;i<vertices.size();++i) {
        const auto a=subtract(vertices[i],mean), b=subtract(vertices[(i+1u)%vertices.size()],mean);
        const auto c=cross(a,b);
        for(int k=0;k<3;++k) normal[k]+=c[k];
        scaleSq += dot(a,a) / vertices.size();
    }
    const double length=std::sqrt(dot(normal,normal));
    if (!(scaleSq > 0.0) || !std::isfinite(length) || length <= scaleSq*1.0e-6) return false;
    for(auto& value:normal) value/=length;
    Point axis=subtract(vertices[0],mean);
    const double axial=dot(axis,normal);
    for(int k=0;k<3;++k) axis[k]-=normal[k]*axial;
    const double axisLength=std::sqrt(dot(axis,axis));
    if (axisLength <= std::sqrt(scaleSq)*1.0e-6) return false;
    for(auto& value:axis) value/=axisLength;
    const auto second=cross(normal,axis);
    const double scale=std::sqrt(scaleSq);
    double system[3][4]{};
    std::vector<std::array<double,2>> projected;
    projected.reserve(vertices.size());
    for(const auto& p:vertices) {
        const auto delta=subtract(p,mean);
        if (std::abs(dot(delta,normal)) > planeTolerance) return false;
        const double x=dot(delta,axis)/scale, y=dot(delta,second)/scale;
        projected.push_back({x,y});
        const double row[3]{x,y,1.0}, value=x*x+y*y;
        for(int a=0;a<3;++a) {
            for(int b=0;b<3;++b) system[a][b]+=row[a]*row[b];
            system[a][3]+=row[a]*value;
        }
    }
    for(int column=0;column<3;++column) {
        int pivot=column;
        for(int row=column+1;row<3;++row) if(std::abs(system[row][column])>std::abs(system[pivot][column])) pivot=row;
        if(std::abs(system[pivot][column]) <= points.size()*1.0e-12) return false;
        if(pivot!=column) for(int k=column;k<4;++k) std::swap(system[pivot][k],system[column][k]);
        const double divisor=system[column][column];
        for(int k=column;k<4;++k) system[column][k]/=divisor;
        for(int row=0;row<3;++row) if(row!=column) {
            const double multiplier=system[row][column];
            for(int k=column;k<4;++k) system[row][k]-=multiplier*system[column][k];
        }
    }
    const double cx=system[0][3]*0.5, cy=system[1][3]*0.5;
    const double radiusSq=system[2][3]+cx*cx+cy*cy;
    if (!(radiusSq > 0.0) || !std::isfinite(radiusSq)) return false;
    const double radius=std::sqrt(radiusSq)*scale;
    if(radius <= planeTolerance*4.0) return false;
    double winding=0.0;
    int direction=0;
    std::size_t steps=0u;
    for(std::size_t i=0;i<projected.size();++i) {
        const auto a=projected[i], b=projected[(i+1u)%projected.size()];
        if(std::abs(std::hypot(a[0]-cx,a[1]-cy)*scale-radius)>radius*relativeRadialTolerance) return false;
        const double turn=std::atan2((a[0]-cx)*(b[1]-cy)-(a[1]-cy)*(b[0]-cx),
                                     (a[0]-cx)*(b[0]-cx)+(a[1]-cy)*(b[1]-cy));
        if(std::abs(turn)<1.0e-8) continue;
        if(std::abs(turn)>1.5707963267948966+1.0e-6) return false;
        const int sign=turn>0.0?1:-1;
        if(direction!=0 && direction!=sign) return false;
        direction=sign; winding+=turn; ++steps;
    }
    if(steps<8u || std::abs(std::abs(winding)-6.2831853071795865)>1.0e-4) return false;
    Point center=mean;
    for(int k=0;k<3;++k) center[k]+=scale*(axis[k]*cx+second[k]*cy);
    out.center={static_cast<float>(center[0]),static_cast<float>(center[1]),static_cast<float>(center[2])};
    out.normal={static_cast<float>(normal[0]),static_cast<float>(normal[1]),static_cast<float>(normal[2])};
    out.radius=static_cast<float>(radius);
    return std::isfinite(out.radius);
}

float ComputeBoundingDiagonal(const std::vector<XMFLOAT3>& positions,
                              XMFLOAT3* outMin,
                              XMFLOAT3* outMax) noexcept {
    if (positions.empty()) {
        if (outMin) *outMin = {};
        if (outMax) *outMax = {};
        return 1.0f;
    }
    XMFLOAT3 mn{FLT_MAX, FLT_MAX, FLT_MAX};
    XMFLOAT3 mx{-FLT_MAX, -FLT_MAX, -FLT_MAX};
    for (const auto& p : positions) {
        mn.x = std::min(mn.x, p.x); mn.y = std::min(mn.y, p.y); mn.z = std::min(mn.z, p.z);
        mx.x = std::max(mx.x, p.x); mx.y = std::max(mx.y, p.y); mx.z = std::max(mx.z, p.z);
    }
    if (outMin) *outMin = mn;
    if (outMax) *outMax = mx;
    const float diag = Len3(Sub3(mx, mn));
    return diag > 1.0e-6f ? diag : 1.0f;
}

namespace {

std::array<SourceCornerRef, 3> MakeSourceTriangleRefs(std::uint32_t sourceFaceId) {
    return {{
        SourceCornerRef{sourceFaceId, {1.0, 0.0, 0.0}, SourceRefState::Source},
        SourceCornerRef{sourceFaceId, {0.0, 1.0, 0.0}, SourceRefState::Source},
        SourceCornerRef{sourceFaceId, {0.0, 0.0, 1.0}, SourceRefState::Source},
    }};
}

WorkingMesh BuildWorkingMeshImpl(
    const ModelData& source,
    bool trackSourceRefs) {
    WorkingMesh mesh{};
    const std::size_t vCount = source.vertices.size();
    mesh.positions.resize(vCount);
    mesh.normals.resize(vCount);
    mesh.uvs.resize(vCount);
    bool anyNonZeroUv = false;
    for (std::size_t i = 0; i < vCount; ++i) {
        mesh.positions[i] = source.vertices[i].position;
        mesh.normals[i] = source.vertices[i].normal;
        mesh.uvs[i] = source.vertices[i].uv0;
        if (std::abs(mesh.uvs[i].x) > 1.0e-6f || std::abs(mesh.uvs[i].y) > 1.0e-6f) {
            anyNonZeroUv = true;
        }
    }
    mesh.hasValidUvs = anyNonZeroUv;

    if (!source.submeshes.empty()) {
        mesh.indices.reserve(source.indices.size());
        mesh.triMaterials.reserve(source.indices.size() / 3u);
        for (const auto& sm : source.submeshes) {
            const std::size_t start = static_cast<std::size_t>(sm.indexStart);
            const std::size_t end = std::min<std::size_t>(source.indices.size(), start + sm.indexCount);
            for (std::size_t i = start; i + 2u < end; i += 3u) {
                mesh.indices.push_back(source.indices[i + 0u]);
                mesh.indices.push_back(source.indices[i + 1u]);
                mesh.indices.push_back(source.indices[i + 2u]);
                mesh.triMaterials.push_back(sm.materialIndex);
                if (trackSourceRefs) mesh.sourceCorners.push_back(MakeSourceTriangleRefs(static_cast<std::uint32_t>(i / 3u)));
            }
        }
    } else {
        const std::size_t triCount = source.indices.size() / 3u;
        mesh.indices.assign(source.indices.begin(), source.indices.begin() + static_cast<std::ptrdiff_t>(triCount * 3u));
        mesh.triMaterials.assign(triCount, 0u);
        if (trackSourceRefs) {
            mesh.sourceCorners.reserve(triCount);
            for (std::size_t t = 0; t < triCount; ++t) {
                mesh.sourceCorners.push_back(MakeSourceTriangleRefs(static_cast<std::uint32_t>(t)));
            }
        }
    }
    return mesh;
}

bool ValidateSourceModelForTracking(
    const ModelData& source,
    std::vector<std::uint32_t>& outTriMaterials,
    std::wstring& error) {
    if (source.vertices.empty() || source.indices.empty()) {
        error = L"源模型没有可追溯的顶点或三角形。";
        return false;
    }
    if (source.indices.size() % 3u != 0u) {
        error = L"源索引数量不是完整三角形。";
        return false;
    }
    if (source.vertices.size() > static_cast<std::size_t>(UINT32_MAX) ||
        source.indices.size() / 3u > static_cast<std::size_t>(UINT32_MAX)) {
        error = L"源顶点或三角形数量超过溯源 ID 可表达范围。";
        return false;
    }
    for (std::size_t i = 0; i < source.vertices.size(); ++i) {
        const auto& p = source.vertices[i].position;
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
            error = L"源顶点包含非有限坐标，无法建立表面溯源。";
            return false;
        }
    }
    for (const std::uint32_t index : source.indices) {
        if (index >= source.vertices.size()) {
            error = L"源索引越过顶点表，无法建立表面溯源。";
            return false;
        }
    }

    const std::size_t triCount = source.indices.size() / 3u;
    outTriMaterials.assign(triCount, UINT32_MAX);
    if (source.submeshes.empty()) {
        std::fill(outTriMaterials.begin(), outTriMaterials.end(), 0u);
        return true;
    }

    for (const auto& submesh : source.submeshes) {
        const std::size_t start = static_cast<std::size_t>(submesh.indexStart);
        const std::size_t count = static_cast<std::size_t>(submesh.indexCount);
        if ((start % 3u) != 0u || (count % 3u) != 0u ||
            start > source.indices.size() || count > source.indices.size() - start) {
            error = L"源子网格范围未按完整三角形对齐或越界。";
            return false;
        }
        if ((!source.materials.empty() && submesh.materialIndex >= source.materials.size()) ||
            (source.materials.empty() && submesh.materialIndex != 0u)) {
            error = L"源子网格引用了不存在的材质。";
            return false;
        }
        const std::size_t firstFace = start / 3u;
        const std::size_t faceEnd = (start + count) / 3u;
        for (std::size_t face = firstFace; face < faceEnd; ++face) {
            if (outTriMaterials[face] != UINT32_MAX) {
                error = L"源子网格范围重叠，无法确定原始面的材质归属。";
                return false;
            }
            outTriMaterials[face] = submesh.materialIndex;
        }
    }
    if (std::find(outTriMaterials.begin(), outTriMaterials.end(), UINT32_MAX) != outTriMaterials.end()) {
        error = L"有源三角形未归属到任何子网格材质。";
        return false;
    }
    return true;
}

} // namespace

WorkingMesh BuildWorkingMeshFromModel(const ModelData& source) {
    return BuildWorkingMeshImpl(source, false);
}

bool BuildSourceTrackedWorkingMesh(
    const ModelData& source,
    WorkingMesh& outMesh,
    std::wstring& error) {
    error.clear();
    std::vector<std::uint32_t> sourceTriMaterials;
    if (!ValidateSourceModelForTracking(source, sourceTriMaterials, error)) return false;

    WorkingMesh candidate = BuildWorkingMeshImpl(source, true);
    if (candidate.indices.size() != source.indices.size() ||
        candidate.sourceCorners.size() != candidate.indices.size() / 3u ||
        candidate.triMaterials.size() != candidate.indices.size() / 3u) {
        error = L"源子网格遍历未完整保留每个源三角形。";
        return false;
    }

    auto snapshot = std::make_shared<SourceSurfaceSnapshot>();
    snapshot->vertices = source.vertices;
    snapshot->indices = source.indices;
    snapshot->triMaterials = std::move(sourceTriMaterials);
    candidate.sourceSnapshot = std::move(snapshot);

    if (!ValidateSourceCorrespondence(candidate, error)) return false;
    outMesh = std::move(candidate);
    return true;
}

bool ValidateSourceCorrespondence(const WorkingMesh& mesh, std::wstring& error) {
    error.clear();
    if (!mesh.sourceSnapshot) {
        error = L"工作网格未启用源表面溯源。";
        return false;
    }
    const auto& source = *mesh.sourceSnapshot;
    if (mesh.indices.size() % 3u != 0u ||
        mesh.sourceCorners.size() != mesh.indices.size() / 3u ||
        mesh.triMaterials.size() != mesh.indices.size() / 3u) {
        error = L"源表面溯源数量与当前三角形不一致。";
        return false;
    }
    if (source.indices.empty() || source.indices.size() % 3u != 0u ||
        source.vertices.size() > static_cast<std::size_t>(UINT32_MAX) ||
        source.indices.size() / 3u > static_cast<std::size_t>(UINT32_MAX) ||
        source.triMaterials.size() != source.indices.size() / 3u) {
        error = L"不可变源面表的索引或材质数量无效。";
        return false;
    }

    for (const auto& vertex : source.vertices) {
        const auto& p = vertex.position;
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
            error = L"不可变源顶点表包含非有限坐标。";
            return false;
        }
    }
    for (const std::uint32_t index : source.indices) {
        if (index >= source.vertices.size()) {
            error = L"不可变源面表包含越界顶点索引。";
            return false;
        }
    }
    constexpr double kBaryTolerance = 1.0e-12;

    auto coordinateTolerance = [](float actual, double termMagnitude) {
        const float up = std::nextafter(actual, std::numeric_limits<float>::infinity());
        const float down = std::nextafter(actual, -std::numeric_limits<float>::infinity());
        double ulp = 0.0;
        if (std::isfinite(up)) ulp = std::max(ulp, std::abs(static_cast<double>(up) - actual));
        if (std::isfinite(down)) ulp = std::max(ulp, std::abs(static_cast<double>(actual) - down));
        const double doubleInterpolationError =
            termMagnitude * std::numeric_limits<double>::epsilon() * 16.0;
        return ulp * 2.0 + doubleInterpolationError;
    };

    for (std::size_t tri = 0; tri < mesh.sourceCorners.size(); ++tri) {
        const auto& refs = mesh.sourceCorners[tri];
        if (refs[0].state != SourceRefState::Source ||
            refs[1].state != SourceRefState::Source ||
            refs[2].state != SourceRefState::Source) {
            error = L"源表面溯源包含 Synthetic 或 Unmapped 面角。";
            return false;
        }
        const std::uint32_t sourceFaceId = refs[0].sourceFaceId;
        if (sourceFaceId == UINT32_MAX || sourceFaceId >= source.indices.size() / 3u ||
            refs[1].sourceFaceId != sourceFaceId || refs[2].sourceFaceId != sourceFaceId) {
            error = L"预处理三角形的三个面角没有共同的有效原始源面。";
            return false;
        }
        if (mesh.triMaterials[tri] != source.triMaterials[sourceFaceId]) {
            error = L"当前三角形材质与其原始源面材质不一致。";
            return false;
        }
        const std::size_t sourceBase = static_cast<std::size_t>(sourceFaceId) * 3u;
        const std::uint32_t sourceVertexIds[3]{
            source.indices[sourceBase], source.indices[sourceBase + 1u], source.indices[sourceBase + 2u]};
        for (int corner = 0; corner < 3; ++corner) {
            const auto& ref = refs[corner];
            double barySum = 0.0;
            for (const double weight : ref.bary) {
                if (!std::isfinite(weight) || weight < -kBaryTolerance || weight > 1.0 + kBaryTolerance) {
                    error = L"源重心坐标包含非有限值或超出三角形范围。";
                    return false;
                }
                barySum += weight;
            }
            if (std::abs(barySum - 1.0) > kBaryTolerance) {
                error = L"源重心坐标之和不为 1。";
                return false;
            }
            const std::size_t meshCorner = tri * 3u + static_cast<std::size_t>(corner);
            const std::uint32_t meshVertexId = mesh.indices[meshCorner];
            if (meshVertexId >= mesh.positions.size()) {
                error = L"当前网格面角索引越界，无法校验源表面对应。";
                return false;
            }
            const auto& p0 = source.vertices[sourceVertexIds[0]].position;
            const auto& p1 = source.vertices[sourceVertexIds[1]].position;
            const auto& p2 = source.vertices[sourceVertexIds[2]].position;
            const double x = ref.bary[0] * p0.x + ref.bary[1] * p1.x + ref.bary[2] * p2.x;
            const double y = ref.bary[0] * p0.y + ref.bary[1] * p1.y + ref.bary[2] * p2.y;
            const double z = ref.bary[0] * p0.z + ref.bary[1] * p1.z + ref.bary[2] * p2.z;
            const auto& current = mesh.positions[meshVertexId];
            const double ex = x - current.x, ey = y - current.y, ez = z - current.z;
            const double tolX = coordinateTolerance(current.x,
                std::abs(ref.bary[0] * p0.x) + std::abs(ref.bary[1] * p1.x) + std::abs(ref.bary[2] * p2.x));
            const double tolY = coordinateTolerance(current.y,
                std::abs(ref.bary[0] * p0.y) + std::abs(ref.bary[1] * p1.y) + std::abs(ref.bary[2] * p2.y));
            const double tolZ = coordinateTolerance(current.z,
                std::abs(ref.bary[0] * p0.z) + std::abs(ref.bary[1] * p1.z) + std::abs(ref.bary[2] * p2.z));
            if (!std::isfinite(current.x) || !std::isfinite(current.y) || !std::isfinite(current.z) ||
                std::abs(ex) > tolX || std::abs(ey) > tolY || std::abs(ez) > tolZ) {
                error = L"当前顶点位置与记录的源面重心对应不一致。";
                return false;
            }
        }
    }
    return true;
}

void InvalidateSourceCorrespondence(WorkingMesh& mesh) {
    if (!mesh.sourceSnapshot && mesh.sourceCorners.empty()) return;
    const std::size_t triCount = mesh.indices.size() / 3u;
    const std::array<SourceCornerRef, 3> invalid{{
        SourceCornerRef{}, SourceCornerRef{}, SourceCornerRef{}}};
    mesh.sourceCorners.assign(triCount, invalid);
}

void CleanupWorkingMesh(
    WorkingMesh& mesh,
    const ModelOptimizeOptions& options,
    bool keepUvSeamsSeparated,
    CleanupResult& outStats,
    const OptimizeCancelFn& cancelled) {
    outStats = {};
    if (!options.enableCleanup || mesh.positions.empty() || mesh.indices.size() < 3u) return;

    const float diag = ComputeBoundingDiagonal(mesh.positions);

    if (options.weldVertices) {
        if (cancelled && cancelled()) return;
        if (HasSourceTracking(mesh)) {
            // Strict tracking keeps original topology rather than welding
            // vertices by a position bucket that cannot prove sheet identity.
            outStats.sourceWeldSkipped = true;
        } else {
            WeldVerticesPass(mesh, diag * 1.0e-5f, keepUvSeamsSeparated, outStats.weldedVertices);
        }
    }
    if (options.cleanDegenerate) {
        if (cancelled && cancelled()) return;
        const double minDoubleArea = static_cast<double>(diag) * static_cast<double>(diag) * 1.0e-12;
        CleanDegenerateAndDuplicateTriangles(mesh, minDoubleArea * minDoubleArea, outStats.removedDegenerateTriangles);
    }
    if (options.removeTinyIslands) {
        if (cancelled && cancelled()) return;
        RemoveTinyFloatingIslandsPass(mesh, 0.0005f, outStats.removedIslandTriangles);
    }
    if (options.unifyNormals) {
        if (cancelled && cancelled()) return;
        UnifyWindingPass(mesh);
    }
    if (options.fillSmallHoles) {
        if (cancelled && cancelled()) return;
        FillSmallHolesPass(mesh, diag * 0.25f, 64u, outStats.filledHoleTriangles, options.enableRetopo && options.preserveBorders);
    }
    if (options.taubinSmooth) {
        if (cancelled && cancelled()) return;
        TaubinSmoothPass(mesh, options.taubinIterations, options.preserveBorders);
    }
}

bool SliceMeshForSymmetry(
    WorkingMesh& mesh,
    OptimizeSymmetryAxis axis,
    OptimizeSymmetryCenter centerMode,
    float& outPlaneCoord) {
    if (axis == OptimizeSymmetryAxis::None || mesh.positions.empty() || mesh.indices.size() < 3u) {
        return false;
    }

    const bool sourceTracked = HasSourceTracking(mesh);
    if (sourceTracked &&
        (mesh.indices.size() % 3u != 0u || mesh.normals.size() != mesh.positions.size() ||
         (!mesh.uvs.empty() && mesh.uvs.size() != mesh.positions.size()) ||
         std::any_of(mesh.indices.begin(), mesh.indices.end(), [&](std::uint32_t index) {
             return index >= mesh.positions.size();
         }))) return false;
    XMFLOAT3 bmin{}, bmax{};
    const float diag = ComputeBoundingDiagonal(mesh.positions, &bmin, &bmax);
    if (sourceTracked) {
        const double plane = centerMode == OptimizeSymmetryCenter::BoundsCenter
            ? (static_cast<double>(GetAxis(bmin, axis)) + GetAxis(bmax, axis)) * 0.5
            : 0.0;
        outPlaneCoord = static_cast<float>(plane);
    } else {
        const XMFLOAT3 center = Mul3(Add3(bmin, bmax), 0.5f);
        outPlaneCoord = centerMode == OptimizeSymmetryCenter::BoundsCenter
            ? GetAxis(center, axis)
            : 0.0f;
    }

    const std::size_t triCount = mesh.indices.size() / 3u;
    if (sourceTracked && mesh.sourceCorners.size() != triCount) InvalidateSourceCorrespondence(mesh);
    const float snapEps = sourceTracked ? 0.0f : diag * 1.0e-4f;
    std::vector<XMFLOAT3> newPos = mesh.positions;
    std::vector<XMFLOAT3> newNorm = mesh.normals;
    std::vector<XMFLOAT2> newUv = mesh.uvs;
    std::vector<std::uint8_t> newLock(mesh.positions.size(), 0u);
    std::vector<std::uint32_t> newIndices;
    std::vector<std::uint32_t> newMats;
    std::vector<std::array<SourceCornerRef, 3>> newSourceCorners;
    std::unordered_map<std::uint64_t, std::uint32_t> trackedCutVertices;
    newIndices.reserve(mesh.indices.size() / 2u + 64u);
    newMats.reserve(mesh.triMaterials.size() / 2u + 64u);
    if (sourceTracked) newSourceCorners.reserve(triCount * 2u);

    auto getOrClipEdge = [&](std::uint32_t ia, std::uint32_t ib, float da, float db) -> std::uint32_t {
        const float denom = da - db;
        const float t = std::abs(denom) > 1.0e-12f ? std::clamp(da / denom, 0.0f, 1.0f) : 0.5f;
        XMFLOAT3 p = Add3(Mul3(newPos[ia], 1.0f - t), Mul3(newPos[ib], t));
        SetAxis(p, axis, outPlaneCoord);
        const XMFLOAT3 n = Normalize3(Add3(Mul3(newNorm[ia], 1.0f - t), Mul3(newNorm[ib], t)));
        const std::uint32_t nid = static_cast<std::uint32_t>(newPos.size());
        newPos.push_back(p);
        newNorm.push_back(n);
        if (!newUv.empty()) {
            const XMFLOAT2 uv{
                newUv[ia].x * (1.0f - t) + newUv[ib].x * t,
                newUv[ia].y * (1.0f - t) + newUv[ib].y * t,
            };
            newUv.push_back(uv);
        }
        newLock.push_back(1u); // Lock cut vertex strictly onto the symmetry plane
        return nid;
    };

    auto getOrClipTrackedEdge = [&](std::uint32_t ia, std::uint32_t ib,
                                    double& tFromA, bool& validT) -> std::uint32_t {
        const double da = static_cast<double>(GetAxis(newPos[ia], axis)) - outPlaneCoord;
        const double db = static_cast<double>(GetAxis(newPos[ib], axis)) - outPlaneCoord;
        if (da == 0.0) { tFromA = 0.0; validT = true; return ia; }
        if (db == 0.0) { tFromA = 1.0; validT = true; return ib; }

        const std::uint32_t low = std::min(ia, ib);
        const std::uint32_t high = std::max(ia, ib);
        const std::uint64_t edgeKey = PackUndirectedEdge(low, high);
        const double dLow = static_cast<double>(GetAxis(newPos[low], axis)) - outPlaneCoord;
        const double dHigh = static_cast<double>(GetAxis(newPos[high], axis)) - outPlaneCoord;
        const double denominator = dLow - dHigh;
        double tLow = denominator != 0.0 ? dLow / denominator : 0.5;
        validT = denominator != 0.0 && std::isfinite(tLow);
        if (!validT) tLow = 0.5;
        tLow = std::clamp(tLow, 0.0, 1.0);
        tFromA = ia == low ? tLow : 1.0 - tLow;

        const auto found = trackedCutVertices.find(edgeKey);
        if (found != trackedCutVertices.end()) return found->second;

        const auto& p0 = newPos[low];
        const auto& p1 = newPos[high];
        XMFLOAT3 p{
            static_cast<float>(static_cast<double>(p0.x) * (1.0 - tLow) + static_cast<double>(p1.x) * tLow),
            static_cast<float>(static_cast<double>(p0.y) * (1.0 - tLow) + static_cast<double>(p1.y) * tLow),
            static_cast<float>(static_cast<double>(p0.z) * (1.0 - tLow) + static_cast<double>(p1.z) * tLow),
        };
        SetAxis(p, axis, outPlaneCoord);
        const auto& n0 = newNorm[low];
        const auto& n1 = newNorm[high];
        const XMFLOAT3 n{
            static_cast<float>(static_cast<double>(n0.x) * (1.0 - tLow) + static_cast<double>(n1.x) * tLow),
            static_cast<float>(static_cast<double>(n0.y) * (1.0 - tLow) + static_cast<double>(n1.y) * tLow),
            static_cast<float>(static_cast<double>(n0.z) * (1.0 - tLow) + static_cast<double>(n1.z) * tLow),
        };
        const std::uint32_t nid = static_cast<std::uint32_t>(newPos.size());
        newPos.push_back(p);
        newNorm.push_back(Normalize3(n));
        if (!newUv.empty()) {
            const auto& uv0 = newUv[low];
            const auto& uv1 = newUv[high];
            newUv.push_back({
                static_cast<float>(static_cast<double>(uv0.x) * (1.0 - tLow) + static_cast<double>(uv1.x) * tLow),
                static_cast<float>(static_cast<double>(uv0.y) * (1.0 - tLow) + static_cast<double>(uv1.y) * tLow),
            });
        }
        newLock.push_back(1u);
        trackedCutVertices.emplace(edgeKey, nid);
        return nid;
    };

    auto appendTriangle = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c,
                              const std::array<SourceCornerRef, 3>& refs, std::uint32_t mat) {
        newIndices.insert(newIndices.end(), {a, b, c});
        newMats.push_back(mat);
        if (sourceTracked) newSourceCorners.push_back(refs);
    };

    for (std::size_t t = 0; t < triCount; ++t) {
        const std::uint32_t vi[3] = {
            mesh.indices[t * 3u + 0u],
            mesh.indices[t * 3u + 1u],
            mesh.indices[t * 3u + 2u],
        };
        const std::array<SourceCornerRef, 3> refs = sourceTracked
            ? mesh.sourceCorners[t]
            : std::array<SourceCornerRef, 3>{};
        const std::uint32_t mat = t < mesh.triMaterials.size() ? mesh.triMaterials[t] : 0u;
        float d[3];
        int posCount = 0;
        for (int k = 0; k < 3; ++k) {
            d[k] = GetAxis(newPos[vi[k]], axis) - outPlaneCoord;
            if (std::abs(d[k]) <= snapEps) {
                d[k] = 0.0f;
                SetAxis(newPos[vi[k]], axis, outPlaneCoord);
                newLock[vi[k]] = 1u;
            }
            if (d[k] >= 0.0f) ++posCount;
        }
        if (posCount == 0) continue;
        if (posCount == 3) {
            appendTriangle(vi[0], vi[1], vi[2], refs, mat);
            continue;
        }
        if (posCount == 1) {
            int pIdx = (d[0] >= 0.0f) ? 0 : ((d[1] >= 0.0f) ? 1 : 2);
            const int n1 = (pIdx + 1) % 3;
            const int n2 = (pIdx + 2) % 3;
            std::uint32_t c1 = 0u, c2 = 0u;
            double t1 = 0.0, t2 = 0.0;
            bool validT1 = true, validT2 = true;
            if (sourceTracked) {
                c1 = getOrClipTrackedEdge(vi[pIdx], vi[n1], t1, validT1);
                c2 = getOrClipTrackedEdge(vi[pIdx], vi[n2], t2, validT2);
            } else {
                c1 = getOrClipEdge(vi[pIdx], vi[n1], d[pIdx], d[n1]);
                c2 = getOrClipEdge(vi[pIdx], vi[n2], d[pIdx], d[n2]);
            }
            auto ref1 = sourceTracked ? InterpolateSourceRef(refs[pIdx], refs[n1], t1) : SourceCornerRef{};
            auto ref2 = sourceTracked ? InterpolateSourceRef(refs[pIdx], refs[n2], t2) : SourceCornerRef{};
            if (sourceTracked && !validT1) ref1 = MakeNonSourceRef(SourceRefState::Unmapped);
            if (sourceTracked && !validT2) ref2 = MakeNonSourceRef(SourceRefState::Unmapped);
            appendTriangle(vi[pIdx], c1, c2, {refs[pIdx], ref1, ref2}, mat);
        } else {
            // posCount == 2: clip the single negative vertex into 2 triangles
            int negIdx = (d[0] < 0.0f) ? 0 : ((d[1] < 0.0f) ? 1 : 2);
            const int p1 = (negIdx + 1) % 3;
            const int p2 = (negIdx + 2) % 3;
            std::uint32_t c1 = 0u, c2 = 0u;
            double t1 = 0.0, t2 = 0.0;
            bool validT1 = true, validT2 = true;
            if (sourceTracked) {
                c1 = getOrClipTrackedEdge(vi[p1], vi[negIdx], t1, validT1);
                c2 = getOrClipTrackedEdge(vi[p2], vi[negIdx], t2, validT2);
            } else {
                c1 = getOrClipEdge(vi[p1], vi[negIdx], d[p1], d[negIdx]);
                c2 = getOrClipEdge(vi[p2], vi[negIdx], d[p2], d[negIdx]);
            }
            auto refC1 = sourceTracked ? InterpolateSourceRef(refs[p1], refs[negIdx], t1) : SourceCornerRef{};
            auto refC2 = sourceTracked ? InterpolateSourceRef(refs[p2], refs[negIdx], t2) : SourceCornerRef{};
            if (sourceTracked && !validT1) refC1 = MakeNonSourceRef(SourceRefState::Unmapped);
            if (sourceTracked && !validT2) refC2 = MakeNonSourceRef(SourceRefState::Unmapped);
            appendTriangle(vi[p1], vi[p2], c2, {refs[p1], refs[p2], refC2}, mat);
            appendTriangle(vi[p1], c2, c1, {refs[p1], refC2, refC1}, mat);
        }
    }

    if (newIndices.size() < 3u) return false;

    mesh.positions = std::move(newPos);
    mesh.normals = std::move(newNorm);
    mesh.uvs = std::move(newUv);
    mesh.vertexLocks = std::move(newLock);
    mesh.indices = std::move(newIndices);
    mesh.triMaterials = std::move(newMats);
    if (sourceTracked) mesh.sourceCorners = std::move(newSourceCorners);

    std::uint64_t dummyWeld = 0u;
    std::uint64_t dummyDeg = 0u;
    if (!sourceTracked) WeldVerticesPass(mesh, diag * 1.0e-5f, false, dummyWeld);
    if (sourceTracked) {
        // The tracked path uses only the exact zero-area check here. A remote
        // unreferenced vertex must not make the size threshold erase a valid
        // local cut triangle.
        CleanDegenerateAndDuplicateTriangles(mesh, 0.0, dummyDeg);
    } else {
        const double minDoubleArea = static_cast<double>(diag) * static_cast<double>(diag) * 1.0e-12;
        CleanDegenerateAndDuplicateTriangles(mesh, minDoubleArea * minDoubleArea, dummyDeg);
    }
    return !mesh.indices.empty();
}

void MirrorAndWeldSymmetryMesh(
    WorkingMesh& mesh,
    OptimizeSymmetryAxis axis,
    float planeCoord) {
    if (axis == OptimizeSymmetryAxis::None || mesh.positions.empty() || mesh.indices.size() < 3u) return;

    const bool sourceTracked = HasSourceTracking(mesh);
    const float diag = ComputeBoundingDiagonal(mesh.positions);
    const std::size_t origV = mesh.positions.size();
    const std::size_t origTriCount = mesh.indices.size() / 3u;
    if (sourceTracked && mesh.sourceCorners.size() != origTriCount) InvalidateSourceCorrespondence(mesh);

    mesh.positions.reserve(origV * 2u);
    mesh.normals.reserve(origV * 2u);
    if (!mesh.uvs.empty()) mesh.uvs.reserve(origV * 2u);
    mesh.indices.reserve(origTriCount * 6u);
    mesh.triMaterials.reserve(origTriCount * 2u);
    if (sourceTracked) mesh.sourceCorners.reserve(origTriCount * 2u);

    for (std::size_t i = 0; i < origV; ++i) {
        XMFLOAT3 p = mesh.positions[i];
        const float v = GetAxis(p, axis);
        SetAxis(p, axis, 2.0f * planeCoord - v);
        mesh.positions.push_back(p);

        XMFLOAT3 n = i < mesh.normals.size() ? mesh.normals[i] : XMFLOAT3{0.0f, 1.0f, 0.0f};
        SetAxis(n, axis, -GetAxis(n, axis));
        mesh.normals.push_back(n);

        if (!mesh.uvs.empty()) mesh.uvs.push_back(mesh.uvs[i]);
    }

    for (std::size_t t = 0; t < origTriCount; ++t) {
        const std::uint32_t i0 = mesh.indices[t * 3u + 0u] + static_cast<std::uint32_t>(origV);
        const std::uint32_t i1 = mesh.indices[t * 3u + 1u] + static_cast<std::uint32_t>(origV);
        const std::uint32_t i2 = mesh.indices[t * 3u + 2u] + static_cast<std::uint32_t>(origV);
        // Flip winding on mirrored side to preserve outward orientation
        mesh.indices.push_back(i0);
        mesh.indices.push_back(i2);
        mesh.indices.push_back(i1);
        mesh.triMaterials.push_back(t < mesh.triMaterials.size() ? mesh.triMaterials[t] : 0u);
        if (sourceTracked) mesh.sourceCorners.push_back(MakeNonSourceTriangleRefs(SourceRefState::Unmapped));
    }

    mesh.vertexLocks.clear();
    std::uint64_t dummyWeld = 0u;
    std::uint64_t dummyDeg = 0u;
    if (!sourceTracked) WeldVerticesPass(mesh, diag * 1.0e-5f, false, dummyWeld);
    const double minDoubleArea = static_cast<double>(diag) * static_cast<double>(diag) * 1.0e-12;
    CleanDegenerateAndDuplicateTriangles(mesh, minDoubleArea * minDoubleArea, dummyDeg);
}

void ComputeSimplificationVertexLocks(
    WorkingMesh& mesh,
    bool preserveSharpEdges,
    float sharpAngleDeg,
    bool preserveBorders) {
    const std::size_t vCount = mesh.positions.size();
    const std::size_t triCount = mesh.indices.size() / 3u;
    if (mesh.vertexLocks.size() != vCount) {
        mesh.vertexLocks.assign(vCount, 0u);
    }
    if (!preserveSharpEdges && !preserveBorders) return;

    std::vector<XMFLOAT3> faceNormals(triCount);
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> edgeTris;
    edgeTris.reserve(triCount * 2u);

    for (std::size_t t = 0; t < triCount; ++t) {
        const std::uint32_t i0 = mesh.indices[t * 3u + 0u];
        const std::uint32_t i1 = mesh.indices[t * 3u + 1u];
        const std::uint32_t i2 = mesh.indices[t * 3u + 2u];
        faceNormals[t] = Normalize3(Cross3(
            Sub3(mesh.positions[i1], mesh.positions[i0]),
            Sub3(mesh.positions[i2], mesh.positions[i0])));
        edgeTris[PackUndirectedEdge(i0, i1)].push_back(static_cast<std::uint32_t>(t));
        edgeTris[PackUndirectedEdge(i1, i2)].push_back(static_cast<std::uint32_t>(t));
        edgeTris[PackUndirectedEdge(i2, i0)].push_back(static_cast<std::uint32_t>(t));
    }

    const float cosSharp = std::cos(std::clamp(sharpAngleDeg, 10.0f, 175.0f) * (kPi / 180.0f));
    std::vector<std::uint32_t> sharpEdgeDegree(vCount, 0u);

    for (const auto& kv : edgeTris) {
        const std::uint32_t a = static_cast<std::uint32_t>(kv.first >> 32u);
        const std::uint32_t b = static_cast<std::uint32_t>(kv.first & 0xFFFFFFFFu);
        const auto& tris = kv.second;
        if (preserveBorders && tris.size() == 1u) {
            mesh.vertexLocks[a] = 1u;
            mesh.vertexLocks[b] = 1u;
            continue;
        }
        if (preserveSharpEdges && tris.size() == 2u) {
            const std::uint32_t t0 = tris[0];
            const std::uint32_t t1 = tris[1];
            const bool matBoundary =
                t0 < mesh.triMaterials.size() && t1 < mesh.triMaterials.size() &&
                mesh.triMaterials[t0] != mesh.triMaterials[t1];
            const float d = Dot3(faceNormals[t0], faceNormals[t1]);
            if (matBoundary || d < cosSharp) {
                ++sharpEdgeDegree[a];
                ++sharpEdgeDegree[b];
            }
        }
    }

    // Lock corner vertices where 3+ sharp creases meet (locking every vertex along a
    // sharp edge would prevent simplifying long straight bevels; locking corners +
    // letting QEM preserve plane intersections keeps hard edges crisp while reducing).
    if (preserveSharpEdges) {
        for (std::size_t i = 0; i < vCount; ++i) {
            if (sharpEdgeDegree[i] >= 3u) {
                mesh.vertexLocks[i] = 1u;
            }
        }
    }
}

void RecomputeSmoothNormals(WorkingMesh& mesh) {
    const std::size_t vCount = mesh.positions.size();
    const std::size_t triCount = mesh.indices.size() / 3u;
    mesh.normals.assign(vCount, XMFLOAT3{0.0f, 0.0f, 0.0f});

    for (std::size_t t = 0; t < triCount; ++t) {
        const std::uint32_t i0 = mesh.indices[t * 3u + 0u];
        const std::uint32_t i1 = mesh.indices[t * 3u + 1u];
        const std::uint32_t i2 = mesh.indices[t * 3u + 2u];
        if (i0 >= vCount || i1 >= vCount || i2 >= vCount) continue;
        // Area-weighted face normal (Cross product length = 2 * area)
        const XMFLOAT3 fn = Cross3(
            Sub3(mesh.positions[i1], mesh.positions[i0]),
            Sub3(mesh.positions[i2], mesh.positions[i0]));
        mesh.normals[i0] = Add3(mesh.normals[i0], fn);
        mesh.normals[i1] = Add3(mesh.normals[i1], fn);
        mesh.normals[i2] = Add3(mesh.normals[i2], fn);
    }
    for (auto& n : mesh.normals) {
        n = Normalize3(n);
    }
}

void BuildQuadDominantTopology(
    WorkingMesh& mesh,
    std::vector<std::array<std::uint32_t, 4>>& outQuads,
    std::vector<std::array<std::uint32_t, 3>>& outTris,
    float maxDihedralDeg) {
    outQuads.clear();
    outTris.clear();

    const std::size_t triCount = mesh.indices.size() / 3u;
    if (triCount == 0u) return;

    struct AdjRef final {
        std::uint32_t tri = 0u;
        std::uint32_t opp = 0u;
        std::uint32_t e0 = 0u;
        std::uint32_t e1 = 0u;
    };

    std::vector<XMFLOAT3> faceNormals(triCount);
    std::unordered_map<std::uint64_t, std::vector<AdjRef>> edgeMap;
    edgeMap.reserve(triCount * 2u);

    for (std::size_t t = 0; t < triCount; ++t) {
        const std::uint32_t v[3] = {
            mesh.indices[t * 3u + 0u],
            mesh.indices[t * 3u + 1u],
            mesh.indices[t * 3u + 2u],
        };
        faceNormals[t] = Normalize3(Cross3(
            Sub3(mesh.positions[v[1]], mesh.positions[v[0]]),
            Sub3(mesh.positions[v[2]], mesh.positions[v[0]])));
        for (int e = 0; e < 3; ++e) {
            const std::uint32_t a = v[e];
            const std::uint32_t b = v[(e + 1) % 3];
            const std::uint32_t opp = v[(e + 2) % 3];
            edgeMap[PackUndirectedEdge(a, b)].push_back({static_cast<std::uint32_t>(t), opp, a, b});
        }
    }

    const float cosLimit = std::cos(std::clamp(maxDihedralDeg, 5.0f, 80.0f) * (kPi / 180.0f));

    struct QuadCandidate final {
        float score = 0.0f;
        std::uint32_t t0 = 0u;
        std::uint32_t t1 = 0u;
        std::array<std::uint32_t, 4> q{};
    };
    std::vector<QuadCandidate> candidates;
    candidates.reserve(triCount);

    for (const auto& kv : edgeMap) {
        if (kv.second.size() != 2u) continue;
        const AdjRef& r0 = kv.second[0];
        const AdjRef& r1 = kv.second[1];
        if (r0.tri == r1.tri) continue;
        const std::uint32_t m0 = r0.tri < mesh.triMaterials.size() ? mesh.triMaterials[r0.tri] : 0u;
        const std::uint32_t m1 = r1.tri < mesh.triMaterials.size() ? mesh.triMaterials[r1.tri] : 0u;
        if (m0 != m1) continue;
        // Require consistent opposing half-edges for manifold quad orientation
        if (r0.e0 != r1.e1 || r0.e1 != r1.e0) continue;

        const float dotN = Dot3(faceNormals[r0.tri], faceNormals[r1.tri]);
        if (dotN < cosLimit) continue;

        // Quad winding: r0.e0 -> r1.opp -> r0.e1 -> r0.opp
        const std::array<std::uint32_t, 4> q = {r0.e0, r1.opp, r0.e1, r0.opp};
        if (q[1] == q[3]) continue;

        const XMFLOAT3& p0 = mesh.positions[q[0]];
        const XMFLOAT3& p1 = mesh.positions[q[1]];
        const XMFLOAT3& p2 = mesh.positions[q[2]];
        const XMFLOAT3& p3 = mesh.positions[q[3]];
        const XMFLOAT3 avgN = Normalize3(Add3(faceNormals[r0.tri], faceNormals[r1.tri]));

        // Verify convexity & reasonable interior angles (all corners < ~155 deg)
        bool convex = true;
        float minCornerScore = 1.0f;
        const XMFLOAT3 pts[4] = {p0, p1, p2, p3};
        for (int k = 0; k < 4; ++k) {
            const XMFLOAT3 ePrev = Normalize3(Sub3(pts[(k + 3) % 4], pts[k]));
            const XMFLOAT3 eNext = Normalize3(Sub3(pts[(k + 1) % 4], pts[k]));
            const XMFLOAT3 c = Cross3(eNext, ePrev);
            if (Dot3(c, avgN) <= 0.05f) {
                convex = false;
                break;
            }
            const float ortho = 1.0f - std::abs(Dot3(ePrev, eNext)); // 1.0 = perfect 90 deg
            minCornerScore = std::min(minCornerScore, ortho);
        }
        if (!convex || minCornerScore < 0.15f) continue;

        // Prefer flat, rectangular quads
        const float score = dotN * 0.65f + minCornerScore * 0.35f;
        candidates.push_back({score, r0.tri, r1.tri, q});
    }

    std::sort(candidates.begin(), candidates.end(), [](const QuadCandidate& a, const QuadCandidate& b) {
        return a.score > b.score;
    });

    std::vector<std::uint8_t> used(triCount, 0u);
    std::vector<std::uint32_t> newIndices;
    std::vector<std::uint32_t> newMats;
    newIndices.reserve(mesh.indices.size());
    newMats.reserve(triCount);

    for (const auto& c : candidates) {
        if (used[c.t0] || used[c.t1]) continue;
        used[c.t0] = 1u;
        used[c.t1] = 1u;
        outQuads.push_back(c.q);
        const std::uint32_t mat = c.t0 < mesh.triMaterials.size() ? mesh.triMaterials[c.t0] : 0u;
        // Split quad consistently along diagonal (q0, q2)
        newIndices.insert(newIndices.end(), {c.q[0], c.q[1], c.q[2], c.q[0], c.q[2], c.q[3]});
        newMats.push_back(mat);
        newMats.push_back(mat);
    }

    for (std::size_t t = 0; t < triCount; ++t) {
        if (used[t]) continue;
        const std::uint32_t i0 = mesh.indices[t * 3u + 0u];
        const std::uint32_t i1 = mesh.indices[t * 3u + 1u];
        const std::uint32_t i2 = mesh.indices[t * 3u + 2u];
        outTris.push_back({i0, i1, i2});
        newIndices.insert(newIndices.end(), {i0, i1, i2});
        newMats.push_back(t < mesh.triMaterials.size() ? mesh.triMaterials[t] : 0u);
    }

    mesh.indices = std::move(newIndices);
    mesh.triMaterials = std::move(newMats);
    if (HasSourceTracking(mesh) && !outQuads.empty()) {
        // Legacy quad pairing can combine source faces without constructing
        // the patch-local remap required by strict retopology.
        InvalidateSourceCorrespondence(mesh);
    }
}

void ComputeModelBoundsAndTangents(ModelData& model) {
    if (model.vertices.empty()) {
        model.boundsMin = {};
        model.boundsMax = {};
        return;
    }
    XMFLOAT3 mn{FLT_MAX, FLT_MAX, FLT_MAX};
    XMFLOAT3 mx{-FLT_MAX, -FLT_MAX, -FLT_MAX};
    for (const auto& v : model.vertices) {
        mn.x = std::min(mn.x, v.position.x); mn.y = std::min(mn.y, v.position.y); mn.z = std::min(mn.z, v.position.z);
        mx.x = std::max(mx.x, v.position.x); mx.y = std::max(mx.y, v.position.y); mx.z = std::max(mx.z, v.position.z);
    }
    model.boundsMin = mn;
    model.boundsMax = mx;
    if (model.materials.empty()) model.materials.push_back({});
    if (model.submeshes.empty() && !model.indices.empty()) {
        model.submeshes.push_back({0u, static_cast<std::uint32_t>(model.indices.size()), 0u, {}});
    }
    for (auto& sm : model.submeshes) {
        XMVECTOR sum = XMVectorZero();
        std::uint64_t count = 0u;
        const std::size_t endIx = std::min<std::size_t>(
            model.indices.size(), static_cast<std::size_t>(sm.indexStart) + sm.indexCount);
        for (std::size_t ii = sm.indexStart; ii < endIx; ++ii) {
            const std::uint32_t vi = model.indices[ii];
            if (vi >= model.vertices.size()) continue;
            sum = XMVectorAdd(sum, XMLoadFloat3(&model.vertices[vi].position));
            ++count;
        }
        if (count > 0u) XMStoreFloat3(&sm.center, XMVectorScale(sum, 1.0f / static_cast<float>(count)));
    }

    // MikkTSpace-compatible tangent basis (matches asset_loaders.cpp:115-151)
    std::vector<XMFLOAT3> tan1(model.vertices.size(), {});
    std::vector<XMFLOAT3> tan2(model.vertices.size(), {});
    for (std::size_t ii = 0; ii + 2u < model.indices.size(); ii += 3u) {
        const std::uint32_t i0 = model.indices[ii + 0u];
        const std::uint32_t i1 = model.indices[ii + 1u];
        const std::uint32_t i2 = model.indices[ii + 2u];
        if (i0 >= model.vertices.size() || i1 >= model.vertices.size() || i2 >= model.vertices.size()) continue;
        const Vertex& a = model.vertices[i0];
        const Vertex& b = model.vertices[i1];
        const Vertex& c = model.vertices[i2];
        const float x1 = b.position.x - a.position.x, x2 = c.position.x - a.position.x;
        const float y1 = b.position.y - a.position.y, y2 = c.position.y - a.position.y;
        const float z1 = b.position.z - a.position.z, z2 = c.position.z - a.position.z;
        const float s1 = b.uv0.x - a.uv0.x, s2 = c.uv0.x - a.uv0.x;
        const float t1 = b.uv0.y - a.uv0.y, t2 = c.uv0.y - a.uv0.y;
        const float det = s1 * t2 - s2 * t1;
        if (std::abs(det) < 1.0e-12f) continue;
        const float r = 1.0f / det;
        const XMFLOAT3 sdir{(t2 * x1 - t1 * x2) * r, (t2 * y1 - t1 * y2) * r, (t2 * z1 - t1 * z2) * r};
        const XMFLOAT3 tdir{(s1 * x2 - s2 * x1) * r, (s1 * y2 - s2 * y1) * r, (s1 * z2 - s2 * z1) * r};
        for (std::uint32_t ix : {i0, i1, i2}) {
            tan1[ix] = Add3(tan1[ix], sdir);
            tan2[ix] = Add3(tan2[ix], tdir);
        }
    }
    for (std::size_t i = 0; i < model.vertices.size(); ++i) {
        const XMVECTOR n = XMLoadFloat3(&model.vertices[i].normal);
        XMVECTOR t = XMLoadFloat3(&tan1[i]);
        if (XMVectorGetX(XMVector3LengthSq(t)) < 1.0e-16f) {
            const XMVECTOR axis = std::abs(model.vertices[i].normal.y) < 0.95f
                ? XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f)
                : XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f);
            t = XMVector3Normalize(XMVector3Cross(axis, n));
        } else {
            t = XMVector3Normalize(XMVectorSubtract(t, XMVectorScale(n, XMVectorGetX(XMVector3Dot(n, t)))));
        }
        const XMVECTOR b = XMVector3Cross(n, t);
        const float hand = XMVectorGetX(XMVector3Dot(b, XMLoadFloat3(&tan2[i]))) < 0.0f ? -1.0f : 1.0f;
        XMFLOAT3 tf{};
        XMStoreFloat3(&tf, t);
        model.vertices[i].tangent = {tf.x, tf.y, tf.z, hand};
    }
}

} // namespace qiewer::preview::optimize::detail
