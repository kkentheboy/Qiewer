#include "instant_remesher_internal.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <execution>
#include <limits>
#include <memory>
#include <numeric>
#include <queue>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

using namespace DirectX;

namespace qiewer::preview::optimize::detail {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;
constexpr float kSqrt3Half = 0.86602540378443864676f;

struct Vec3 final {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

inline Vec3 ToVec3(const XMFLOAT3& v) noexcept { return {v.x, v.y, v.z}; }
inline XMFLOAT3 ToXM(const Vec3& v) noexcept { return {v.x, v.y, v.z}; }
inline Vec3 operator+(const Vec3& a, const Vec3& b) noexcept { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 operator-(const Vec3& a, const Vec3& b) noexcept { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 operator*(const Vec3& a, float s) noexcept { return {a.x * s, a.y * s, a.z * s}; }
inline float Dot(const Vec3& a, const Vec3& b) noexcept { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 Cross(const Vec3& a, const Vec3& b) noexcept {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline float LenSq(const Vec3& a) noexcept { return Dot(a, a); }
inline float Len(const Vec3& a) noexcept { return std::sqrt(LenSq(a)); }
inline Vec3 Normalize(const Vec3& a, const Vec3& fallback = {0.0f, 1.0f, 0.0f}) noexcept {
    const float l2 = LenSq(a);
    if (!std::isfinite(l2) || l2 < 1.0e-18f) return fallback;
    const float inv = 1.0f / std::sqrt(l2);
    return {a.x * inv, a.y * inv, a.z * inv};
}
inline Vec3 MinV(const Vec3& a, const Vec3& b) noexcept {
    return {std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)};
}
inline Vec3 MaxV(const Vec3& a, const Vec3& b) noexcept {
    return {std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)};
}
inline Vec3 ProjectTangent(const Vec3& v, const Vec3& n) noexcept {
    return v - n * Dot(v, n);
}

inline std::uint64_t PackUndirected(std::uint32_t a, std::uint32_t b) noexcept {
    const std::uint32_t lo = a < b ? a : b;
    const std::uint32_t hi = a < b ? b : a;
    return (static_cast<std::uint64_t>(lo) << 32u) | static_cast<std::uint64_t>(hi);
}

inline std::uint64_t PackDirected(std::uint32_t a, std::uint32_t b) noexcept {
    return (static_cast<std::uint64_t>(a) << 32u) | static_cast<std::uint64_t>(b);
}

float GetAxisCoord(const Vec3& p, OptimizeSymmetryAxis axis) noexcept {
    switch (axis) {
    case OptimizeSymmetryAxis::X: return p.x;
    case OptimizeSymmetryAxis::Y: return p.y;
    case OptimizeSymmetryAxis::Z: return p.z;
    default: return 0.0f;
    }
}

void SetAxisCoord(Vec3& p, OptimizeSymmetryAxis axis, float val) noexcept {
    switch (axis) {
    case OptimizeSymmetryAxis::X: p.x = val; break;
    case OptimizeSymmetryAxis::Y: p.y = val; break;
    case OptimizeSymmetryAxis::Z: p.z = val; break;
    default: break;
    }
}

Vec3 DeterministicTangentSeed(std::uint32_t idx, const Vec3& n) noexcept {
    const float a = std::sin(static_cast<float>(idx) * 1.6180339f + 0.37f);
    const float b = std::cos(static_cast<float>(idx) * 2.7182818f + 0.73f);
    const float c = std::sin(static_cast<float>(idx) * 3.1415926f + 1.19f);
    const Vec3 t = ProjectTangent({a, b, c}, n);
    if (LenSq(t) > 1.0e-8f) return Normalize(t);
    const Vec3 axis = std::abs(n.y) < 0.9f ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
    return Normalize(Cross(axis, n));
}

// ---- Surface Triangle BVH for Closest-Point Surface Re-Projection ----

struct Aabb final {
    Vec3 mn{FLT_MAX, FLT_MAX, FLT_MAX};
    Vec3 mx{-FLT_MAX, -FLT_MAX, -FLT_MAX};
    void Grow(const Vec3& p) noexcept {
        mn = MinV(mn, p);
        mx = MaxV(mx, p);
    }
    void Grow(const Aabb& b) noexcept {
        mn = MinV(mn, b.mn);
        mx = MaxV(mx, b.mx);
    }
    float DistSqToPoint(const Vec3& p) const noexcept {
        float d2 = 0.0f;
        if (p.x < mn.x) { const float d = mn.x - p.x; d2 += d * d; }
        else if (p.x > mx.x) { const float d = p.x - mx.x; d2 += d * d; }
        if (p.y < mn.y) { const float d = mn.y - p.y; d2 += d * d; }
        else if (p.y > mx.y) { const float d = p.y - mx.y; d2 += d * d; }
        if (p.z < mn.z) { const float d = mn.z - p.z; d2 += d * d; }
        else if (p.z > mx.z) { const float d = p.z - mx.z; d2 += d * d; }
        return d2;
    }
};

Vec3 ClosestPointOnTriangle(const Vec3& p, const Vec3& a, const Vec3& b, const Vec3& c) noexcept {
    const Vec3 ab = b - a;
    const Vec3 ac = c - a;
    const Vec3 ap = p - a;
    const float d1 = Dot(ab, ap);
    const float d2 = Dot(ac, ap);
    if (d1 <= 0.0f && d2 <= 0.0f) return a;

    const Vec3 bp = p - b;
    const float d3 = Dot(ab, bp);
    const float d4 = Dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3) return b;

    const float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
        const float v = d1 / (d1 - d3);
        return a + ab * v;
    }

    const Vec3 cp = p - c;
    const float d5 = Dot(ab, cp);
    const float d6 = Dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6) return c;

    const float vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
        const float w = d2 / (d2 - d6);
        return a + ac * w;
    }

    const float va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
        const float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        return b + (c - b) * w;
    }

    const float denom = 1.0f / (va + vb + vc);
    const float v = vb * denom;
    const float w = vc * denom;
    return a + ab * v + ac * w;
}

class SurfaceBvh final {
public:
    void Build(const std::vector<XMFLOAT3>& positions, const std::vector<std::uint32_t>& indices) {
        tris_.clear();
        nodes_.clear();
        const std::size_t tc = indices.size() / 3u;
        tris_.reserve(tc);
        for (std::size_t t = 0u; t < tc; ++t) {
            const std::uint32_t i0 = indices[t * 3u + 0u];
            const std::uint32_t i1 = indices[t * 3u + 1u];
            const std::uint32_t i2 = indices[t * 3u + 2u];
            if (i0 >= positions.size() || i1 >= positions.size() || i2 >= positions.size()) continue;
            Tri st{};
            st.a = ToVec3(positions[i0]);
            st.b = ToVec3(positions[i1]);
            st.c = ToVec3(positions[i2]);
            st.box.Grow(st.a);
            st.box.Grow(st.b);
            st.box.Grow(st.c);
            st.centroid = (st.a + st.b + st.c) * (1.0f / 3.0f);
            st.normal = Normalize(Cross(st.b - st.a, st.c - st.a));
            tris_.push_back(st);
        }
        if (tris_.empty()) return;
        nodes_.reserve(tris_.size() * 2u);
        BuildNode(0u, static_cast<std::uint32_t>(tris_.size()));
    }

    Vec3 ClosestPoint(const Vec3& query) const noexcept {
        Vec3 dummyNorm{};
        return ClosestPointWithNormal(query, dummyNorm);
    }

    Vec3 ClosestPointWithNormal(const Vec3& query, Vec3& outTriNormal) const noexcept {
        outTriNormal = {0.0f, 1.0f, 0.0f};
        if (nodes_.empty()) return query;
        float bestD2 = FLT_MAX;
        Vec3 bestPt = query;
        Vec3 bestNorm = outTriNormal;
        std::array<std::uint32_t, 64> stack{};
        std::size_t sp = 0u;
        stack[sp++] = 0u;

        while (sp > 0u) {
            const Node& node = nodes_[stack[--sp]];
            if (node.box.DistSqToPoint(query) >= bestD2) continue;
            if (node.isLeaf) {
                for (std::uint32_t k = 0u; k < node.rightOrCount; ++k) {
                    const Tri& t = tris_[node.leftOrFirst + k];
                    if (t.box.DistSqToPoint(query) >= bestD2) continue;
                    const Vec3 cp = ClosestPointOnTriangle(query, t.a, t.b, t.c);
                    const float d2 = LenSq(cp - query);
                    if (d2 < bestD2) {
                        bestD2 = d2;
                        bestPt = cp;
                        bestNorm = t.normal;
                    }
                }
            } else {
                const std::uint32_t lc = node.leftOrFirst;
                const std::uint32_t rc = node.rightOrCount;
                const float dl = nodes_[lc].box.DistSqToPoint(query);
                const float dr = nodes_[rc].box.DistSqToPoint(query);
                if (dl < dr) {
                    if (dr < bestD2 && sp < stack.size()) stack[sp++] = rc;
                    if (dl < bestD2 && sp < stack.size()) stack[sp++] = lc;
                } else {
                    if (dl < bestD2 && sp < stack.size()) stack[sp++] = lc;
                    if (dr < bestD2 && sp < stack.size()) stack[sp++] = rc;
                }
            }
        }
        outTriNormal = bestNorm;
        return bestPt;
    }

    bool ClosestPointNormalAware(
        const Vec3& query,
        const Vec3& refNorm,
        float minDot,
        float maxDistSq,
        Vec3& outPt,
        Vec3& outTriNormal) const noexcept {
        if (nodes_.empty()) return false;
        float bestD2 = maxDistSq;
        bool found = false;
        Vec3 bestPt = query;
        Vec3 bestNorm = refNorm;
        std::array<std::uint32_t, 64> stack{};
        std::size_t sp = 0u;
        stack[sp++] = 0u;

        while (sp > 0u) {
            const Node& node = nodes_[stack[--sp]];
            if (node.box.DistSqToPoint(query) >= bestD2) continue;
            if (node.isLeaf) {
                for (std::uint32_t k = 0u; k < node.rightOrCount; ++k) {
                    const Tri& t = tris_[node.leftOrFirst + k];
                    if (Dot(t.normal, refNorm) < minDot) continue;
                    if (t.box.DistSqToPoint(query) >= bestD2) continue;
                    const Vec3 cp = ClosestPointOnTriangle(query, t.a, t.b, t.c);
                    const float d2 = LenSq(cp - query);
                    if (d2 < bestD2) {
                        bestD2 = d2;
                        bestPt = cp;
                        bestNorm = t.normal;
                        found = true;
                    }
                }
            } else {
                const std::uint32_t lc = node.leftOrFirst;
                const std::uint32_t rc = node.rightOrCount;
                const float dl = nodes_[lc].box.DistSqToPoint(query);
                const float dr = nodes_[rc].box.DistSqToPoint(query);
                if (dl < dr) {
                    if (dr < bestD2 && sp < stack.size()) stack[sp++] = rc;
                    if (dl < bestD2 && sp < stack.size()) stack[sp++] = lc;
                } else {
                    if (dl < bestD2 && sp < stack.size()) stack[sp++] = lc;
                    if (dr < bestD2 && sp < stack.size()) stack[sp++] = rc;
                }
            }
        }
        if (!found) return false;
        outPt = bestPt;
        outTriNormal = bestNorm;
        return true;
    }

private:
    struct Tri final {
        Vec3 a{}, b{}, c{};
        Vec3 centroid{};
        Vec3 normal{0.0f, 1.0f, 0.0f};
        Aabb box{};
    };
    struct Node final {
        Aabb box{};
        std::uint32_t leftOrFirst = 0u;
        std::uint32_t rightOrCount = 0u;
        bool isLeaf = false;
    };

    std::uint32_t BuildNode(std::uint32_t begin, std::uint32_t end) {
        const std::uint32_t nodeIdx = static_cast<std::uint32_t>(nodes_.size());
        nodes_.emplace_back();
        Aabb box{};
        Aabb centBox{};
        for (std::uint32_t i = begin; i < end; ++i) {
            box.Grow(tris_[i].box);
            centBox.Grow(tris_[i].centroid);
        }
        const std::uint32_t count = end - begin;
        if (count <= 6u) {
            nodes_[nodeIdx].box = box;
            nodes_[nodeIdx].leftOrFirst = begin;
            nodes_[nodeIdx].rightOrCount = count;
            nodes_[nodeIdx].isLeaf = true;
            return nodeIdx;
        }
        const Vec3 ext = centBox.mx - centBox.mn;
        int axis = 0;
        if (ext.y > ext.x && ext.y >= ext.z) axis = 1;
        else if (ext.z > ext.x && ext.z >= ext.y) axis = 2;

        auto coord = [axis](const Tri& t) noexcept {
            return axis == 0 ? t.centroid.x : (axis == 1 ? t.centroid.y : t.centroid.z);
        };
        const std::uint32_t mid = begin + count / 2u;
        std::nth_element(tris_.begin() + begin, tris_.begin() + mid, tris_.begin() + end,
                         [&](const Tri& a, const Tri& b) { return coord(a) < coord(b); });

        const std::uint32_t left = BuildNode(begin, mid);
        const std::uint32_t right = BuildNode(mid, end);
        nodes_[nodeIdx].box = box;
        nodes_[nodeIdx].leftOrFirst = left;
        nodes_[nodeIdx].rightOrCount = right;
        nodes_[nodeIdx].isLeaf = false;
        return nodeIdx;
    }

    std::vector<Tri> tris_;
    std::vector<Node> nodes_;
};

// ---- Adaptive Conformal Pre-Subdivision (Section 3.8 Requirement) ----

void AdaptivePreSubdivide(
    std::vector<Vec3>& positions,
    std::vector<std::uint32_t>& indices,
    float maxEdgeLen,
    std::size_t maxVertices,
    bool hasSymmetryPlane,
    OptimizeSymmetryAxis symAxis,
    float symCoord,
    float symSnapEps,
    std::vector<std::uint32_t>& sourceFaceIds) {
    const float maxEdgeSq = maxEdgeLen * maxEdgeLen;
    for (int round = 0; round < 6; ++round) {
        if (positions.size() >= maxVertices) break;

        std::unordered_map<std::uint64_t, std::uint32_t> splitMidpoint;
        const std::size_t tc = indices.size() / 3u;
        for (std::size_t t = 0u; t < tc; ++t) {
            const std::uint32_t v[3] = {
                indices[t * 3u + 0u],
                indices[t * 3u + 1u],
                indices[t * 3u + 2u],
            };
            for (int e = 0; e < 3; ++e) {
                const std::uint32_t a = v[e];
                const std::uint32_t b = v[(e + 1) % 3];
                if (LenSq(positions[a] - positions[b]) > maxEdgeSq) {
                    const std::uint64_t ek = PackUndirected(a, b);
                    if (splitMidpoint.find(ek) == splitMidpoint.end()) {
                        if (positions.size() >= maxVertices) break;
                        Vec3 mid = (positions[a] + positions[b]) * 0.5f;
                        if (hasSymmetryPlane &&
                            std::abs(GetAxisCoord(positions[a], symAxis) - symCoord) <= symSnapEps &&
                            std::abs(GetAxisCoord(positions[b], symAxis) - symCoord) <= symSnapEps) {
                            SetAxisCoord(mid, symAxis, symCoord);
                        }
                        const std::uint32_t midIdx = static_cast<std::uint32_t>(positions.size());
                        positions.push_back(mid);
                        splitMidpoint.emplace(ek, midIdx);
                    }
                }
            }
            if (positions.size() >= maxVertices) break;
        }

        if (splitMidpoint.empty()) break;

        std::vector<std::uint32_t> newSourceFaceIds;
        std::vector<std::uint32_t> newIndices;
        newIndices.reserve(indices.size() * 2u);
        for (std::size_t t = 0u; t < tc; ++t) {
            const std::size_t emittedStart = newIndices.size();
            const std::uint32_t v0 = indices[t * 3u + 0u];
            const std::uint32_t v1 = indices[t * 3u + 1u];
            const std::uint32_t v2 = indices[t * 3u + 2u];

            auto findMid = [&](std::uint32_t a, std::uint32_t b) noexcept -> std::uint32_t {
                const auto it = splitMidpoint.find(PackUndirected(a, b));
                return it != splitMidpoint.end() ? it->second : UINT32_MAX;
            };

            const std::uint32_t m01 = findMid(v0, v1);
            const std::uint32_t m12 = findMid(v1, v2);
            const std::uint32_t m20 = findMid(v2, v0);
            const int mask = (m01 != UINT32_MAX ? 1 : 0) |
                             (m12 != UINT32_MAX ? 2 : 0) |
                             (m20 != UINT32_MAX ? 4 : 0);
            switch (mask) {
            case 0:
                newIndices.insert(newIndices.end(), {v0, v1, v2});
                break;
            case 1:
                newIndices.insert(newIndices.end(), {v0, m01, v2, m01, v1, v2});
                break;
            case 2:
                newIndices.insert(newIndices.end(), {v0, v1, m12, v0, m12, v2});
                break;
            case 4:
                newIndices.insert(newIndices.end(), {v0, v1, m20, m20, v1, v2});
                break;
            case 3: { // m01 & m12
                const float d0 = LenSq(positions[v0] - positions[m12]);
                const float d1 = LenSq(positions[v2] - positions[m01]);
                newIndices.insert(newIndices.end(), {m01, v1, m12});
                if (d0 <= d1) {
                    newIndices.insert(newIndices.end(), {v0, m01, m12, v0, m12, v2});
                } else {
                    newIndices.insert(newIndices.end(), {v0, m01, v2, m01, m12, v2});
                }
                break;
            }
            case 5: { // m01 & m20
                const float d0 = LenSq(positions[v1] - positions[m20]);
                const float d1 = LenSq(positions[v2] - positions[m01]);
                newIndices.insert(newIndices.end(), {v0, m01, m20});
                if (d0 <= d1) {
                    newIndices.insert(newIndices.end(), {m01, v1, m20, m20, v1, v2});
                } else {
                    newIndices.insert(newIndices.end(), {m01, v1, v2, m01, v2, m20});
                }
                break;
            }
            case 6: { // m12 & m20
                const float d0 = LenSq(positions[v0] - positions[m12]);
                const float d1 = LenSq(positions[v1] - positions[m20]);
                newIndices.insert(newIndices.end(), {m20, m12, v2});
                if (d0 <= d1) {
                    newIndices.insert(newIndices.end(), {v0, v1, m12, v0, m12, m20});
                } else {
                    newIndices.insert(newIndices.end(), {v0, v1, m20, m20, v1, m12});
                }
                break;
            }
            case 7:
                newIndices.insert(newIndices.end(), {
                    v0, m01, m20,
                    m01, v1, m12,
                    m20, m12, v2,
                    m01, m12, m20,
                });
                break;
            }
            newSourceFaceIds.insert(newSourceFaceIds.end(), (newIndices.size()-emittedStart)/3u, sourceFaceIds[t]);
        }
        indices = std::move(newIndices);
        sourceFaceIds = std::move(newSourceFaceIds);
    }
}

// ---- Multiresolution Hierarchy & Graph Coloring (Section 3.5) ----

// Boundary-only tangent constraint (open borders and symmetry plane).
// Interior crease edges do NOT lock positions; Section 3.5 crease normals plus
// extrinsic smoothness align to them automatically without freezing the field.
struct BoundaryConstraint final {
    Vec3 tangentDir{};
    bool hasOri = false;
    bool isBoundary = false;
    bool isSymPlane = false;
};

struct GraphLevel final {
    std::uint32_t vCount = 0u;
    std::vector<Vec3> positions;
    std::vector<Vec3> normals;
    std::vector<float> areas;
    std::vector<BoundaryConstraint> constraints;
    std::vector<std::uint32_t> adjOffsets;
    std::vector<std::uint32_t> adjNeighbors;
    std::vector<float> adjWeights;
    std::vector<std::uint32_t> toCoarse;
    std::vector<std::vector<std::uint32_t>> colorGroups;
};

void BuildGraphColoring(GraphLevel& lvl) {
    const std::uint32_t n = lvl.vCount;
    std::vector<std::int32_t> colors(n, -1);
    std::vector<std::uint32_t> stamp(64u, 0u);
    std::uint32_t curStamp = 1u;
    std::int32_t maxColor = 0;

    for (std::uint32_t i = 0u; i < n; ++i) {
        ++curStamp;
        if (curStamp == 0u) {
            std::fill(stamp.begin(), stamp.end(), 0u);
            curStamp = 1u;
        }
        const std::uint32_t beg = lvl.adjOffsets[i];
        const std::uint32_t end = lvl.adjOffsets[i + 1u];
        for (std::uint32_t e = beg; e < end; ++e) {
            const std::int32_t c = colors[lvl.adjNeighbors[e]];
            if (c >= 0) {
                const std::size_t cu = static_cast<std::size_t>(c);
                if (cu >= stamp.size()) stamp.resize(cu + 16u, 0u);
                stamp[cu] = curStamp;
            }
        }
        std::int32_t chosen = 0;
        while (static_cast<std::size_t>(chosen) < stamp.size() &&
               stamp[static_cast<std::size_t>(chosen)] == curStamp) {
            ++chosen;
        }
        colors[i] = chosen;
        if (chosen > maxColor) maxColor = chosen;
    }

    lvl.colorGroups.assign(static_cast<std::size_t>(maxColor + 1), {});
    for (std::uint32_t i = 0u; i < n; ++i) {
        lvl.colorGroups[static_cast<std::size_t>(colors[i])].push_back(i);
    }
}

void BuildHierarchy(GraphLevel&& finest, std::vector<GraphLevel>& levels) {
    levels.clear();
    BuildGraphColoring(finest);
    levels.push_back(std::move(finest));

    for (int depth = 0; depth < 24; ++depth) {
        GraphLevel& fine = levels.back();
        if (fine.vCount <= 8u) break;

        struct EdgeScore final {
            float score = 0.0f;
            std::uint32_t u = 0u;
            std::uint32_t v = 0u;
        };
        std::vector<EdgeScore> edges;
        edges.reserve(fine.adjNeighbors.size() / 2u + 8u);
        for (std::uint32_t i = 0u; i < fine.vCount; ++i) {
            const float ai = std::max(fine.areas[i], 1.0e-12f);
            for (std::uint32_t e = fine.adjOffsets[i]; e < fine.adjOffsets[i + 1u]; ++e) {
                const std::uint32_t j = fine.adjNeighbors[e];
                if (i >= j) continue;
                const float aj = std::max(fine.areas[j], 1.0e-12f);
                const float areaRatio = std::min(ai / aj, aj / ai);
                const float s = Dot(fine.normals[i], fine.normals[j]) * areaRatio;
                if (s > 0.0f) {
                    edges.push_back({s, i, j});
                }
            }
        }
        if (edges.empty()) break;

        std::sort(edges.begin(), edges.end(), [](const EdgeScore& a, const EdgeScore& b) {
            return a.score > b.score;
        });

        std::vector<std::uint32_t> pairOf(fine.vCount, UINT32_MAX);
        std::uint32_t mergedCount = 0u;
        for (const EdgeScore& es : edges) {
            if (pairOf[es.u] == UINT32_MAX && pairOf[es.v] == UINT32_MAX) {
                pairOf[es.u] = es.v;
                pairOf[es.v] = es.u;
                ++mergedCount;
            }
        }
        if (mergedCount == 0u) break;

        GraphLevel coarse{};
        fine.toCoarse.assign(fine.vCount, UINT32_MAX);
        std::vector<std::pair<std::uint32_t, std::uint32_t>> groups;
        groups.reserve(fine.vCount - mergedCount);

        for (std::uint32_t i = 0u; i < fine.vCount; ++i) {
            if (fine.toCoarse[i] != UINT32_MAX) continue;
            const std::uint32_t cid = static_cast<std::uint32_t>(groups.size());
            const std::uint32_t j = pairOf[i];
            fine.toCoarse[i] = cid;
            if (j != UINT32_MAX) {
                fine.toCoarse[j] = cid;
                groups.emplace_back(i, j);
            } else {
                groups.emplace_back(i, UINT32_MAX);
            }
        }

        coarse.vCount = static_cast<std::uint32_t>(groups.size());
        if (coarse.vCount >= fine.vCount ||
            (coarse.vCount > 16u && coarse.vCount > fine.vCount * 98u / 100u)) {
            fine.toCoarse.clear();
            break;
        }

        coarse.positions.resize(coarse.vCount);
        coarse.normals.resize(coarse.vCount);
        coarse.areas.resize(coarse.vCount);
        coarse.constraints.resize(coarse.vCount);

        for (std::uint32_t c = 0u; c < coarse.vCount; ++c) {
            const std::uint32_t i = groups[c].first;
            const std::uint32_t j = groups[c].second;
            if (j == UINT32_MAX) {
                coarse.positions[c] = fine.positions[i];
                coarse.normals[c] = fine.normals[i];
                coarse.areas[c] = fine.areas[i];
                coarse.constraints[c] = fine.constraints[i];
            } else {
                const float ai = std::max(fine.areas[i], 1.0e-12f);
                const float aj = std::max(fine.areas[j], 1.0e-12f);
                const float asum = ai + aj;
                coarse.areas[c] = asum;
                coarse.positions[c] = (fine.positions[i] * ai + fine.positions[j] * aj) * (1.0f / asum);
                coarse.normals[c] = Normalize(fine.normals[i] * ai + fine.normals[j] * aj, fine.normals[i]);

                const BoundaryConstraint& ci = fine.constraints[i];
                const BoundaryConstraint& cj = fine.constraints[j];
                BoundaryConstraint cc{};
                cc.isBoundary = ci.isBoundary || cj.isBoundary;
                cc.isSymPlane = ci.isSymPlane || cj.isSymPlane;
                if (ci.hasOri && cj.hasOri) {
                    const Vec3 dj = Dot(ci.tangentDir, cj.tangentDir) >= 0.0f
                        ? cj.tangentDir
                        : (cj.tangentDir * -1.0f);
                    const Vec3 dsum = ProjectTangent(ci.tangentDir * ai + dj * aj, coarse.normals[c]);
                    if (LenSq(dsum) > 1.0e-10f) {
                        cc.tangentDir = Normalize(dsum);
                        cc.hasOri = true;
                    }
                } else if ((ci.hasOri || cj.hasOri) && Dot(fine.normals[i], fine.normals[j]) > 0.5f) {
                    const BoundaryConstraint& src = ci.hasOri ? ci : cj;
                    const Vec3 dproj = ProjectTangent(src.tangentDir, coarse.normals[c]);
                    if (LenSq(dproj) > 1.0e-10f) {
                        cc.tangentDir = Normalize(dproj);
                        cc.hasOri = true;
                    }
                }
                coarse.constraints[c] = cc;
            }
        }

        // Build coarse CSR adjacency summing edge weights
        std::vector<std::vector<std::pair<std::uint32_t, float>>> buckets(coarse.vCount);
        for (std::uint32_t u = 0u; u < fine.vCount; ++u) {
            const std::uint32_t cu = fine.toCoarse[u];
            for (std::uint32_t e = fine.adjOffsets[u]; e < fine.adjOffsets[u + 1u]; ++e) {
                const std::uint32_t cv = fine.toCoarse[fine.adjNeighbors[e]];
                if (cu == cv) continue;
                buckets[cu].emplace_back(cv, fine.adjWeights[e]);
            }
        }

        coarse.adjOffsets.resize(coarse.vCount + 1u, 0u);
        for (std::uint32_t c = 0u; c < coarse.vCount; ++c) {
            auto& row = buckets[c];
            std::sort(row.begin(), row.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            std::size_t writeIdx = 0u;
            for (std::size_t r = 0u; r < row.size(); ++r) {
                if (writeIdx > 0u && row[writeIdx - 1u].first == row[r].first) {
                    row[writeIdx - 1u].second += row[r].second;
                } else {
                    row[writeIdx++] = row[r];
                }
            }
            row.resize(writeIdx);
            coarse.adjOffsets[c + 1u] = coarse.adjOffsets[c] + static_cast<std::uint32_t>(row.size());
        }
        coarse.adjNeighbors.reserve(coarse.adjOffsets.back());
        coarse.adjWeights.reserve(coarse.adjOffsets.back());
        for (std::uint32_t c = 0u; c < coarse.vCount; ++c) {
            for (const auto& kv : buckets[c]) {
                coarse.adjNeighbors.push_back(kv.first);
                coarse.adjWeights.push_back(kv.second);
            }
        }

        BuildGraphColoring(coarse);
        levels.push_back(std::move(coarse));
    }
}

// ---- Templated 4-Sy / 6-Sy Field Operators (Sections 3.2, 3.3, Appendix) ----

template <int S>
std::pair<Vec3, Vec3> CompatOrientationExtrinsic(
    const Vec3& oi, const Vec3& ni, const Vec3& oj, const Vec3& nj) noexcept;

template <>
inline std::pair<Vec3, Vec3> CompatOrientationExtrinsic<4>(
    const Vec3& oi, const Vec3& ni, const Vec3& oj, const Vec3& nj) noexcept {
    const Vec3 ai[2] = {oi, Cross(ni, oi)};
    const Vec3 aj[2] = {oj, Cross(nj, oj)};
    float bestAbs = -1.0f;
    float bestSigned = 1.0f;
    int bi = 0, bj = 0;
    for (int k = 0; k < 2; ++k) {
        for (int l = 0; l < 2; ++l) {
            const float d = Dot(ai[k], aj[l]);
            const float ad = std::abs(d);
            if (ad > bestAbs) {
                bestAbs = ad;
                bestSigned = d;
                bi = k;
                bj = l;
            }
        }
    }
    return {ai[bi], bestSigned >= 0.0f ? aj[bj] : (aj[bj] * -1.0f)};
}

template <>
inline std::pair<Vec3, Vec3> CompatOrientationExtrinsic<6>(
    const Vec3& oi, const Vec3& ni, const Vec3& oj, const Vec3& nj) noexcept {
    const Vec3 pi = Cross(ni, oi);
    const Vec3 pj = Cross(nj, oj);
    const Vec3 ai[3] = {
        oi,
        oi * 0.5f + pi * kSqrt3Half,
        oi * -0.5f + pi * kSqrt3Half,
    };
    const Vec3 aj[3] = {
        oj,
        oj * 0.5f + pj * kSqrt3Half,
        oj * -0.5f + pj * kSqrt3Half,
    };
    float bestAbs = -1.0f;
    float bestSigned = 1.0f;
    int bi = 0, bj = 0;
    for (int k = 0; k < 3; ++k) {
        for (int l = 0; l < 3; ++l) {
            const float d = Dot(ai[k], aj[l]);
            const float ad = std::abs(d);
            if (ad > bestAbs) {
                bestAbs = ad;
                bestSigned = d;
                bi = k;
                bj = l;
            }
        }
    }
    return {ai[bi], bestSigned >= 0.0f ? aj[bj] : (aj[bj] * -1.0f)};
}

template <int S>
Vec3 ClosestOrientationSymmetry(const Vec3& refO, const Vec3& candDir, const Vec3& n) noexcept {
    if constexpr (S == 4) {
        const Vec3 cands[2] = {candDir, Cross(n, candDir)};
        float bestAbs = -1.0f;
        Vec3 best = candDir;
        for (int k = 0; k < 2; ++k) {
            const float d = Dot(refO, cands[k]);
            if (std::abs(d) > bestAbs) {
                bestAbs = std::abs(d);
                best = d >= 0.0f ? cands[k] : (cands[k] * -1.0f);
            }
        }
        return best;
    } else {
        const Vec3 p = Cross(n, candDir);
        const Vec3 cands[3] = {
            candDir,
            candDir * 0.5f + p * kSqrt3Half,
            candDir * -0.5f + p * kSqrt3Half,
        };
        float bestAbs = -1.0f;
        Vec3 best = candDir;
        for (int k = 0; k < 3; ++k) {
            const float d = Dot(refO, cands[k]);
            if (std::abs(d) > bestAbs) {
                bestAbs = std::abs(d);
                best = d >= 0.0f ? cands[k] : (cands[k] * -1.0f);
            }
        }
        return best;
    }
}

inline Vec3 IntermediatePointQ(
    const Vec3& vi, const Vec3& ni, const Vec3& vj, const Vec3& nj, float rho) noexcept {
    const Vec3 mid = (vi + vj) * 0.5f;
    const float c = Dot(ni, nj);
    if (c < -0.35f || 1.0f - c * c < 1.0e-3f) return mid;
    const float denom = 1.0f - c * c + 1.0e-4f;
    const Vec3 dv = vj - vi;
    const float li = 2.0f * Dot(ni + nj * c, dv) / denom;
    const float lj = 2.0f * Dot(nj + ni * c, dv * -1.0f) / denom;
    Vec3 q = mid - (ni * li + nj * lj) * 0.25f;
    const Vec3 off = q - mid;
    const float maxR = 0.5f * Len(dv) + rho;
    const float off2 = LenSq(off);
    if (!std::isfinite(off2)) return mid;
    if (off2 > maxR * maxR) {
        q = mid + off * (maxR / std::sqrt(off2));
    }
    return q;
}

template <int S>
void LatticeBasis(const Vec3& n, const Vec3& o, float rho, Vec3& e0, Vec3& e1) noexcept {
    e0 = o * rho;
    if constexpr (S == 4) {
        e1 = Cross(n, o) * rho;
    } else {
        const Vec3 perp = Cross(n, o);
        e1 = (o * 0.5f + perp * kSqrt3Half) * rho;
    }
}

template <int S>
void LatticeCoords(const Vec3& n, const Vec3& o, const Vec3& p, const Vec3& target, float rho, float& u, float& v) noexcept {
    const Vec3 d = target - p;
    const float invRho = 1.0f / rho;
    if constexpr (S == 4) {
        u = Dot(d, o) * invRho;
        v = Dot(d, Cross(n, o)) * invRho;
    } else {
        const Vec3 o1 = o * 0.5f + Cross(n, o) * kSqrt3Half;
        const float g1 = Dot(d, o) * invRho;
        const float g2 = Dot(d, o1) * invRho;
        u = (4.0f * g1 - 2.0f * g2) / 3.0f;
        v = (-2.0f * g1 + 4.0f * g2) / 3.0f;
    }
}

template <int S>
Vec3 LatticeRound(const Vec3& n, const Vec3& o, const Vec3& p, const Vec3& target, float rho) noexcept {
    Vec3 e0, e1;
    LatticeBasis<S>(n, o, rho, e0, e1);
    float u = 0.0f, v = 0.0f;
    LatticeCoords<S>(n, o, p, target, rho, u, v);
    if constexpr (S == 4) {
        const int iu = static_cast<int>(std::llround(static_cast<double>(u)));
        const int iv = static_cast<int>(std::llround(static_cast<double>(v)));
        return p + e0 * static_cast<float>(iu) + e1 * static_cast<float>(iv);
    } else {
        const int iu0 = static_cast<int>(std::floor(static_cast<double>(u)));
        const int iv0 = static_cast<int>(std::floor(static_cast<double>(v)));
        float bestD2 = FLT_MAX;
        Vec3 bestPt = p;
        for (int du = 0; du <= 1; ++du) {
            for (int dv = 0; dv <= 1; ++dv) {
                const int cu = iu0 + du;
                const int cv = iv0 + dv;
                const Vec3 cand = p + e0 * static_cast<float>(cu) + e1 * static_cast<float>(cv);
                const float d2 = LenSq(cand - target);
                if (d2 < bestD2) {
                    bestD2 = d2;
                    bestPt = cand;
                }
            }
        }
        return bestPt;
    }
}

template <int S>
int LatticeGridDist(int du, int dv) noexcept {
    if constexpr (S == 4) {
        return std::abs(du) + std::abs(dv);
    } else {
        return std::max({std::abs(du), std::abs(dv), std::abs(du + dv)});
    }
}

template <int S>
std::pair<Vec3, Vec3> CompatPositionExtrinsicWithShifts(
    const Vec3& pi, const Vec3& vi, const Vec3& ni, const Vec3& oi,
    const Vec3& pj, const Vec3& vj, const Vec3& nj, const Vec3& oj,
    float rho,
    std::pair<int, int>& outShiftI,
    std::pair<int, int>& outShiftJ) noexcept {
    const Vec3 q = IntermediatePointQ(vi, ni, vj, nj, rho);

    Vec3 ei0, ei1, ej0, ej1;
    LatticeBasis<S>(ni, oi, rho, ei0, ei1);
    LatticeBasis<S>(nj, oj, rho, ej0, ej1);

    float ui = 0.0f, viCoord = 0.0f, uj = 0.0f, vjCoord = 0.0f;
    LatticeCoords<S>(ni, oi, pi, q, rho, ui, viCoord);
    LatticeCoords<S>(nj, oj, pj, q, rho, uj, vjCoord);

    const int iU0 = static_cast<int>(std::floor(static_cast<double>(ui)));
    const int iV0 = static_cast<int>(std::floor(static_cast<double>(viCoord)));
    const int jU0 = static_cast<int>(std::floor(static_cast<double>(uj)));
    const int jV0 = static_cast<int>(std::floor(static_cast<double>(vjCoord)));

    if constexpr (S == 4) {
        Vec3 candsI[4];
        Vec3 candsJ[4];
        int shiftIU[4], shiftIV[4], shiftJU[4], shiftJV[4];
        for (int du = 0; du <= 1; ++du) {
            for (int dv = 0; dv <= 1; ++dv) {
                const int idx = du * 2 + dv;
                shiftIU[idx] = iU0 + du;
                shiftIV[idx] = iV0 + dv;
                shiftJU[idx] = jU0 + du;
                shiftJV[idx] = jV0 + dv;
                candsI[idx] = pi + ei0 * static_cast<float>(shiftIU[idx]) + ei1 * static_cast<float>(shiftIV[idx]);
                candsJ[idx] = pj + ej0 * static_cast<float>(shiftJU[idx]) + ej1 * static_cast<float>(shiftJV[idx]);
            }
        }

        float bestD2 = FLT_MAX;
        int bestI = 0, bestJ = 0;
        for (int a = 0; a < 4; ++a) {
            for (int b = 0; b < 4; ++b) {
                const float d2 = LenSq(candsI[a] - candsJ[b]);
                if (d2 < bestD2) {
                    bestD2 = d2;
                    bestI = a;
                    bestJ = b;
                }
            }
        }
        outShiftI = {shiftIU[bestI], shiftIV[bestI]};
        outShiftJ = {shiftJU[bestJ], shiftJV[bestJ]};
        return {candsI[bestI], candsJ[bestJ]};
    } else {
        auto findClosestCorner = [&](const Vec3& p, const Vec3& e0, const Vec3& e1, int u0, int v0) noexcept {
            int bestU = u0, bestV = v0;
            float bestD2 = FLT_MAX;
            for (int du = 0; du <= 1; ++du) {
                for (int dv = 0; dv <= 1; ++dv) {
                    const int cu = u0 + du;
                    const int cv = v0 + dv;
                    const Vec3 pt = p + e0 * static_cast<float>(cu) + e1 * static_cast<float>(cv);
                    const float d2 = LenSq(pt - q);
                    if (d2 < bestD2) {
                        bestD2 = d2;
                        bestU = cu;
                        bestV = cv;
                    }
                }
            }
            return std::pair<int, int>{bestU, bestV};
        };

        const auto centerI = findClosestCorner(pi, ei0, ei1, iU0, iV0);
        const auto centerJ = findClosestCorner(pj, ej0, ej1, jU0, jV0);
        constexpr int kHexOffsets[7][2] = {
            {0, 0}, {1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, -1}, {-1, 1}
        };

        Vec3 candsI[7];
        Vec3 candsJ[7];
        int shiftIU[7], shiftIV[7], shiftJU[7], shiftJV[7];
        for (int s = 0; s < 7; ++s) {
            shiftIU[s] = centerI.first + kHexOffsets[s][0];
            shiftIV[s] = centerI.second + kHexOffsets[s][1];
            shiftJU[s] = centerJ.first + kHexOffsets[s][0];
            shiftJV[s] = centerJ.second + kHexOffsets[s][1];
            candsI[s] = pi + ei0 * static_cast<float>(shiftIU[s]) + ei1 * static_cast<float>(shiftIV[s]);
            candsJ[s] = pj + ej0 * static_cast<float>(shiftJU[s]) + ej1 * static_cast<float>(shiftJV[s]);
        }

        float bestD2 = FLT_MAX;
        int bestI = 0, bestJ = 0;
        for (int a = 0; a < 7; ++a) {
            for (int b = 0; b < 7; ++b) {
                const float d2 = LenSq(candsI[a] - candsJ[b]);
                if (d2 < bestD2) {
                    bestD2 = d2;
                    bestI = a;
                    bestJ = b;
                }
            }
        }
        outShiftI = {shiftIU[bestI], shiftIV[bestI]};
        outShiftJ = {shiftJU[bestJ], shiftJV[bestJ]};
        return {candsI[bestI], candsJ[bestJ]};
    }
}

template <int S>
inline std::pair<int, int> UnimodularRotate(int k, int x, int y) noexcept {
    if constexpr (S == 4) {
        switch (k & 3) {
        case 0: return {x, y};
        case 1: return {-y, x};
        case 2: return {-x, -y};
        default: return {y, -x};
        }
    } else {
        switch ((k % 6 + 6) % 6) {
        case 0: return {x, y};
        case 1: return {-y, x + y};
        case 2: return {-x - y, x};
        case 3: return {-x, -y};
        case 4: return {y, -x - y};
        default: return {x + y, -x};
        }
    }
}

template <int S>
inline int BestBasisRotationK(
    const Vec3& na, const Vec3& oa,
    const Vec3& nb, const Vec3& ob) noexcept {
    Vec3 ea0, ea1, eb0, eb1;
    LatticeBasis<S>(na, oa, 1.0f, ea0, ea1);
    LatticeBasis<S>(nb, ob, 1.0f, eb0, eb1);

    int bestK = 0;
    float bestScore = -FLT_MAX;
    for (int k = 0; k < S; ++k) {
        const auto r0 = UnimodularRotate<S>(k, 1, 0);
        const auto r1 = UnimodularRotate<S>(k, 0, 1);
        const Vec3 re0 = ea0 * static_cast<float>(r0.first) + ea1 * static_cast<float>(r0.second);
        const Vec3 re1 = ea0 * static_cast<float>(r1.first) + ea1 * static_cast<float>(r1.second);
        const float score = Dot(re0, eb0) + Dot(re1, eb1);
        if (score > bestScore) {
            bestScore = score;
            bestK = k;
        }
    }
    return bestK;
}

template <int S>
void SolveOrientationHierarchy(
    const std::vector<GraphLevel>& levels,
    std::vector<std::vector<Vec3>>& outLevelOrientations,
    const OptimizeCancelFn& cancelled,
    const OptimizeProgressFn& progress) {
    const int maxLevel = static_cast<int>(levels.size()) - 1;
    outLevelOrientations.assign(levels.size(), {});

    std::vector<Vec3> curO(levels[static_cast<std::size_t>(maxLevel)].vCount);
    for (std::uint32_t i = 0u; i < levels[static_cast<std::size_t>(maxLevel)].vCount; ++i) {
        curO[i] = DeterministicTangentSeed(i, levels[static_cast<std::size_t>(maxLevel)].normals[i]);
    }

    for (int l = maxLevel; l >= 0; --l) {
        if (cancelled && cancelled()) return;
        if (progress) {
            const float frac = 0.12f + 0.33f * (static_cast<float>(maxLevel - l) / static_cast<float>(std::max(1, maxLevel)));
            progress(ModelOptimizeStage::Retopo, frac, L"② 正在求解外在方向场 (Instant Meshes)…");
        }

        const GraphLevel& lvl = levels[static_cast<std::size_t>(l)];
        const int sweeps = (l == 0) ? 10 : 6;
        for (int sweep = 0; sweep < sweeps; ++sweep) {
            if (cancelled && cancelled()) return;
            for (const auto& group : lvl.colorGroups) {
                std::for_each(std::execution::par, group.begin(), group.end(), [&](std::uint32_t i) {
                    const Vec3 n = lvl.normals[i];
                    Vec3 o = curO[i];
                    float wSum = 0.0f;
                    const std::uint32_t beg = lvl.adjOffsets[i];
                    const std::uint32_t end = lvl.adjOffsets[i + 1u];
                    for (std::uint32_t e = beg; e < end; ++e) {
                        const std::uint32_t j = lvl.adjNeighbors[e];
                        const float w = lvl.adjWeights[e];
                        const auto compat = CompatOrientationExtrinsic<S>(o, n, curO[j], lvl.normals[j]);
                        const Vec3 proj = ProjectTangent(compat.first * wSum + compat.second * w, n);
                        if (LenSq(proj) > 1.0e-12f) {
                            o = Normalize(proj, o);
                            wSum += w;
                        }
                    }
                    const BoundaryConstraint& c = lvl.constraints[i];
                    if (c.hasOri) {
                        const Vec3 cDir = Normalize(ProjectTangent(c.tangentDir, n), o);
                        const Vec3 alignedC = ClosestOrientationSymmetry<S>(o, cDir, n);
                        constexpr float kBoundaryOriWeight = 0.85f;
                        const Vec3 blended = ProjectTangent(
                            o * (1.0f - kBoundaryOriWeight) + alignedC * kBoundaryOriWeight, n);
                        if (LenSq(blended) > 1.0e-12f) {
                            o = Normalize(blended, o);
                        }
                    }
                    curO[i] = o;
                });
            }
        }

        outLevelOrientations[static_cast<std::size_t>(l)] = curO;

        if (l > 0) {
            const GraphLevel& finer = levels[static_cast<std::size_t>(l - 1)];
            std::vector<Vec3> nextO(finer.vCount);
            std::vector<std::uint32_t> indices(finer.vCount);
            std::iota(indices.begin(), indices.end(), 0u);
            std::for_each(std::execution::par, indices.begin(), indices.end(), [&](std::uint32_t i) {
                const std::uint32_t cid = finer.toCoarse[i];
                const Vec3 n = finer.normals[i];
                const Vec3 proj = ProjectTangent(curO[cid], n);
                nextO[i] = LenSq(proj) > 1.0e-12f ? Normalize(proj) : DeterministicTangentSeed(i, n);
            });
            curO = std::move(nextO);
        }
    }
}

template <int S>
void SolvePositionHierarchy(
    const std::vector<GraphLevel>& levels,
    const std::vector<std::vector<Vec3>>& levelOrientations,
    float rho,
    bool hasSymmetryPlane,
    OptimizeSymmetryAxis symAxis,
    float symCoord,
    std::vector<Vec3>& outFinestPositions,
    const OptimizeCancelFn& cancelled,
    const OptimizeProgressFn& progress) {
    const int maxLevel = static_cast<int>(levels.size()) - 1;
    std::vector<Vec3> curP = levels[static_cast<std::size_t>(maxLevel)].positions;

    for (int l = maxLevel; l >= 0; --l) {
        if (cancelled && cancelled()) return;
        if (progress) {
            const float frac = 0.45f + 0.35f * (static_cast<float>(maxLevel - l) / static_cast<float>(std::max(1, maxLevel)));
            progress(ModelOptimizeStage::Retopo, frac, L"② 正在求解外在位置场 (Instant Meshes)…");
        }

        const GraphLevel& lvl = levels[static_cast<std::size_t>(l)];
        const auto& lvlO = levelOrientations[static_cast<std::size_t>(l)];
        const int sweeps = (l == 0) ? 12 : 6;

        for (int sweep = 0; sweep < sweeps; ++sweep) {
            if (cancelled && cancelled()) return;
            for (const auto& group : lvl.colorGroups) {
                std::for_each(std::execution::par, group.begin(), group.end(), [&](std::uint32_t i) {
                    const Vec3 vi = lvl.positions[i];
                    const Vec3 ni = lvl.normals[i];
                    const Vec3 oi = lvlO[i];
                    Vec3 p = curP[i];
                    float wSum = 0.0f;

                    const std::uint32_t beg = lvl.adjOffsets[i];
                    const std::uint32_t end = lvl.adjOffsets[i + 1u];
                    for (std::uint32_t e = beg; e < end; ++e) {
                        const std::uint32_t j = lvl.adjNeighbors[e];
                        const float w = lvl.adjWeights[e];
                        std::pair<int, int> dummySi{}, dummySj{};
                        const auto compat = CompatPositionExtrinsicWithShifts<S>(
                            p, vi, ni, oi,
                            curP[j], lvl.positions[j], lvl.normals[j], lvlO[j], rho,
                            dummySi, dummySj);
                        // Exact Jakob et al. Eq. (7) + field.cpp Gauss-Seidel update:
                        p = (compat.first * wSum + compat.second * w) * (1.0f / (wSum + w));
                        p = p - ni * Dot(p - vi, ni);
                        p = LatticeRound<S>(ni, oi, p, vi, rho);
                        wSum += w;
                    }

                    const BoundaryConstraint& c = lvl.constraints[i];
                    if ((c.isBoundary || c.isSymPlane) && c.hasOri) {
                        const Vec3 d = Normalize(ProjectTangent(c.tangentDir, ni), oi);
                        const Vec3 perp = Normalize(Cross(ni, d));
                        const Vec3 projLine = p - perp * Dot(p - vi, perp);
                        constexpr float kBoundaryPosWeight = 0.85f;
                        p = p * (1.0f - kBoundaryPosWeight) + projLine * kBoundaryPosWeight;
                        p = p - ni * Dot(p - vi, ni);
                        p = LatticeRound<S>(ni, oi, p, vi, rho);
                    }

                    if (hasSymmetryPlane && c.isSymPlane) {
                        SetAxisCoord(p, symAxis, symCoord);
                        p = LatticeRound<S>(ni, oi, p, vi, rho);
                    }

                    curP[i] = p;
                });
            }
        }

        if (l > 0) {
            const GraphLevel& finer = levels[static_cast<std::size_t>(l - 1)];
            const auto& finerO = levelOrientations[static_cast<std::size_t>(l - 1)];
            std::vector<Vec3> nextP(finer.vCount);
            std::vector<std::uint32_t> indices(finer.vCount);
            std::iota(indices.begin(), indices.end(), 0u);
            std::for_each(std::execution::par, indices.begin(), indices.end(), [&](std::uint32_t i) {
                const std::uint32_t cid = finer.toCoarse[i];
                const Vec3 vi = finer.positions[i];
                const Vec3 ni = finer.normals[i];
                const Vec3 pc = curP[cid];
                const Vec3 proj = pc - ni * Dot(pc - vi, ni);
                nextP[i] = LatticeRound<S>(ni, finerO[i], proj, vi, rho);
            });
            curP = std::move(nextP);
        }
    }

    outFinestPositions = std::move(curP);
}

// ---- Graph Contraction & Face Extraction (Section 3.8) ----

struct DisjointSet final {
    std::vector<std::uint32_t> parent;
    explicit DisjointSet(std::uint32_t n) : parent(n) {
        std::iota(parent.begin(), parent.end(), 0u);
    }
    std::uint32_t Find(std::uint32_t x) noexcept {
        std::uint32_t r = x;
        while (parent[r] != r) r = parent[r];
        while (parent[x] != r) {
            const std::uint32_t nx = parent[x];
            parent[x] = r;
            x = nx;
        }
        return r;
    }
};

// The thin sidewall is part of the source surface, even when no unit lattice
// jump runs across it. Keep that connectivity while contracting field clusters.
// Link-condition and signed-area checks are performed before every mutation.
struct PrecisePoint final {
    double x = 0.0, y = 0.0, z = 0.0;
    PrecisePoint() = default;
    explicit PrecisePoint(const Vec3& p) : x(p.x), y(p.y), z(p.z) {}
    PrecisePoint(double a, double b, double c) : x(a), y(b), z(c) {}
    PrecisePoint operator-(const PrecisePoint& p) const { return {x - p.x, y - p.y, z - p.z}; }
    PrecisePoint operator+(const PrecisePoint& p) const { return {x + p.x, y + p.y, z + p.z}; }
    PrecisePoint operator*(double s) const { return {x * s, y * s, z * s}; }
};
double PreciseDot(const PrecisePoint& a, const PrecisePoint& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
PrecisePoint PreciseCross(const PrecisePoint& a, const PrecisePoint& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

bool TrianglesOverlapInterior(const std::array<Vec3, 3>& first,
                              const std::array<Vec3, 3>& second, double epsilon) {
    Aabb boxA{}, boxB{};
    for (const auto& p : first) boxA.Grow(p);
    for (const auto& p : second) boxB.Grow(p);
    if (boxA.mx.x < boxB.mn.x || boxB.mx.x < boxA.mn.x ||
        boxA.mx.y < boxB.mn.y || boxB.mx.y < boxA.mn.y ||
        boxA.mx.z < boxB.mn.z || boxB.mx.z < boxA.mn.z) return false;
    std::array<PrecisePoint, 3> a{PrecisePoint(first[0]), PrecisePoint(first[1]), PrecisePoint(first[2])};
    std::array<PrecisePoint, 3> b{PrecisePoint(second[0]), PrecisePoint(second[1]), PrecisePoint(second[2])};
    auto na = PreciseCross(a[1] - a[0], a[2] - a[0]);
    auto nb = PreciseCross(b[1] - b[0], b[2] - b[0]);
    const double la = std::sqrt(PreciseDot(na, na)), lb = std::sqrt(PreciseDot(nb, nb));
    if (la == 0.0 || lb == 0.0) return false;
    na = na * (1.0 / la); nb = nb * (1.0 / lb);
    std::array<double, 3> da{}, db{};
    for (int k = 0; k < 3; ++k) {
        da[k] = PreciseDot(nb, a[k] - b[0]);
        db[k] = PreciseDot(na, b[k] - a[0]);
    }
    const auto [amin, amax] = std::minmax_element(da.begin(), da.end());
    const auto [bmin, bmax] = std::minmax_element(db.begin(), db.end());
    if (*amin > epsilon || *amax < -epsilon || *bmin > epsilon || *bmax < -epsilon) return false;
    const bool coplanar = std::max(std::abs(*amin), std::abs(*amax)) <= epsilon &&
        std::max(std::abs(*bmin), std::abs(*bmax)) <= epsilon;
    if (coplanar) {
        int drop = 0;
        if (std::abs(na.y) > std::abs(na.x)) drop = 1;
        if (std::abs(na.z) > (drop == 0 ? std::abs(na.x) : std::abs(na.y))) drop = 2;
        auto project = [drop](const PrecisePoint& p) -> std::array<double, 2> {
            if (drop == 0) return {p.y, p.z};
            if (drop == 1) return {p.x, p.z};
            return {p.x, p.y};
        };
        std::array<std::array<double, 2>, 3> pa{}, pb{};
        for (int k = 0; k < 3; ++k) { pa[k] = project(a[k]); pb[k] = project(b[k]); }
        for (const auto* triangle : {&pa, &pb}) {
            for (int k = 0; k < 3; ++k) {
                const auto p = (*triangle)[k], q = (*triangle)[(k + 1) % 3];
                const double x = q[1] - p[1], y = p[0] - q[0];
                const double length = std::hypot(x, y);
                if (length == 0.0) continue;
                double lowA = DBL_MAX, highA = -DBL_MAX, lowB = DBL_MAX, highB = -DBL_MAX;
                for (int j = 0; j < 3; ++j) {
                    const double va = (pa[j][0] * x + pa[j][1] * y) / length;
                    const double vb = (pb[j][0] * x + pb[j][1] * y) / length;
                    lowA = std::min(lowA, va); highA = std::max(highA, va);
                    lowB = std::min(lowB, vb); highB = std::max(highB, vb);
                }
                if (std::min(highA, highB) - std::max(lowA, lowB) <= epsilon) return false;
            }
        }
        return true;
    }
    if (*amin >= -epsilon || *amax <= epsilon || *bmin >= -epsilon || *bmax <= epsilon) return false;
    auto direction = PreciseCross(na, nb);
    const double length = std::sqrt(PreciseDot(direction, direction));
    if (length <= 1.0e-12) return false;
    direction = direction * (1.0 / length);
    auto interval = [&](const auto& points, const auto& distances) {
        double low = DBL_MAX, high = -DBL_MAX;
        auto add = [&](const PrecisePoint& p) {
            const double coordinate = PreciseDot(p, direction);
            low = std::min(low, coordinate); high = std::max(high, coordinate);
        };
        for (int k = 0; k < 3; ++k) {
            if (std::abs(distances[k]) <= epsilon) add(points[k]);
            const int j = (k + 1) % 3;
            if ((distances[k] < 0.0) != (distances[j] < 0.0)) {
                const double parameter = distances[k] / (distances[k] - distances[j]);
                add(points[k] + (points[j] - points[k]) * parameter);
            }
        }
        return std::pair<double, double>{low, high};
    };
    const auto ia = interval(a, da), ib = interval(b, db);
    return std::min(ia.second, ib.second) - std::max(ia.first, ib.first) > epsilon;
}

bool FacetSamplesFitSource(const SurfaceBvh& source, const std::array<Vec3, 3>& triangle,
                           const Vec3& reference, float maxSourceError) {
    const std::array<Vec3, 7> samples{
        (triangle[0] + triangle[1] + triangle[2]) * (1.0f / 3.0f),
        (triangle[0] + triangle[1]) * 0.5f, (triangle[1] + triangle[2]) * 0.5f, (triangle[2] + triangle[0]) * 0.5f,
        triangle[0] * 0.5f + (triangle[1] + triangle[2]) * 0.25f,
        triangle[1] * 0.5f + (triangle[2] + triangle[0]) * 0.25f,
        triangle[2] * 0.5f + (triangle[0] + triangle[1]) * 0.25f};
    for (const auto& sample : samples) {
        Vec3 closest{}, normal{};
        if (!source.ClosestPointNormalAware(sample, reference, 0.25f,
                maxSourceError * maxSourceError, closest, normal)) return false;
    }
    return true;
}

#include "remesh_feature_constraints_internal.h"

struct SurfaceContraction final {
    const SurfaceBvh& sourceSurface;
    const std::vector<Vec3>& originalPositions;
    const std::vector<Vec3>& originalNormals;
    const std::vector<std::uint32_t>& originalIndices;
    std::vector<std::array<std::uint32_t, 3>> faces;
    std::vector<Vec3> positions;
    std::vector<Vec3> referenceCross;
    std::vector<std::unordered_set<std::uint32_t>> incident;
    std::vector<std::unordered_set<std::uint32_t>> neighbors;
    std::vector<std::uint8_t> active;
    std::vector<std::uint8_t> boundary;
    std::vector<std::vector<std::uint32_t>> originalIncident;
    std::vector<std::uint32_t> memberNext;
    std::vector<std::uint32_t> memberTail;
    std::array<std::size_t, 6> rejectionCounts{};
    std::unique_ptr<SourceFeatureConstraints> features;
    std::vector<SourceFeatureTag> featureTags;
    bool ready = false;
    std::size_t liveFaces = 0u;
    using Cell = std::array<int, 3>;
    struct CellHash {
        std::size_t operator()(const Cell& c) const noexcept {
            return static_cast<std::size_t>(static_cast<std::uint32_t>(c[0]) * 73856093u) ^
                static_cast<std::size_t>(static_cast<std::uint32_t>(c[1]) * 19349663u) ^
                static_cast<std::size_t>(static_cast<std::uint32_t>(c[2]) * 83492791u);
        }
    };
    Vec3 gridOrigin{};
    float gridScale = 1.0f;
    double intersectionTolerance = 0.0;
    std::unordered_map<Cell, std::vector<std::uint32_t>, CellHash> cells;
    std::vector<std::vector<Cell>> faceCells;
    std::vector<std::uint32_t> broadFaces;
    std::vector<std::uint32_t> querySeen;
    std::uint32_t queryStamp = 0u;
    std::vector<std::uint32_t> sourceSampleSeen;
    std::uint32_t sourceSampleStamp = 0u;

    SurfaceContraction(const GraphLevel& level, const std::vector<std::uint32_t>& indices,
                       const SurfaceBvh& bvh, float rho, const OptimizeCancelFn& cancelled,
                       const InstantRemeshOptions* featureOptions = nullptr,
                       const std::vector<std::uint32_t>* sourceFaceIds = nullptr)
        : sourceSurface(bvh), originalPositions(level.positions), originalNormals(level.normals), originalIndices(indices),
          positions(level.positions), incident(level.vCount), neighbors(level.vCount),
          originalIncident(level.vCount), memberNext(level.vCount, UINT32_MAX), memberTail(level.vCount) {
        std::iota(memberTail.begin(), memberTail.end(), 0u);
        faces.reserve(indices.size() / 3u);
        referenceCross.reserve(indices.size() / 3u);
        for (std::size_t t = 0u; t < indices.size(); t += 3u) {
            if ((t % 12288u) == 0u && cancelled && cancelled()) return;
            const std::array<std::uint32_t, 3> f{indices[t], indices[t + 1u], indices[t + 2u]};
            const auto id = static_cast<std::uint32_t>(faces.size());
            faces.push_back(f);
            referenceCross.push_back(Cross(positions[f[1]] - positions[f[0]], positions[f[2]] - positions[f[0]]));
            for (int k = 0; k < 3; ++k) {
                incident[f[k]].insert(id);
                originalIncident[f[k]].push_back(id);
                neighbors[f[k]].insert(f[(k + 1) % 3]);
                neighbors[f[k]].insert(f[(k + 2) % 3]);
            }
        }
        if (featureOptions) {
            Aabb bounds{}; for (const auto& p : level.positions) bounds.Grow(p);
            features = std::make_unique<SourceFeatureConstraints>(level.positions, indices, Len(bounds.mx-bounds.mn), rho,
                featureOptions->preserveSharpEdges, featureOptions->sharpAngleDeg, featureOptions->preserveBorders, cancelled, sourceFaceIds);
            if (cancelled && cancelled()) return;
            featureTags = features->vertexTags;
        }
        active.assign(faces.size(), 1u);
        liveFaces = faces.size();
        boundary.resize(level.vCount);
        for (std::uint32_t i = 0u; i < level.vCount; ++i) {
            boundary[i] = incident[i].size() < neighbors[i].size() ? 1u : 0u;
        }
        gridOrigin = positions[0];
        gridScale = 1.0f / rho;
        intersectionTolerance = static_cast<double>(rho) * 1.0e-6;
        faceCells.resize(faces.size());
        querySeen.assign(faces.size(), 0u);
        sourceSampleSeen.assign(faces.size(), 0u);
        for (std::uint32_t t = 0u; t < faces.size(); ++t) {
            if ((t % 4096u) == 0u && cancelled && cancelled()) return;
            InsertFace(t);
        }
        ready = true;
    }

    std::array<Vec3, 3> Triangle(std::uint32_t t) const {
        const auto& f = faces[t];
        return {positions[f[0]], positions[f[1]], positions[f[2]]};
    }
    std::pair<Cell, Cell> CellBounds(const std::array<Vec3, 3>& triangle) const {
        Aabb box{};
        for (const auto& p : triangle) box.Grow(p);
        auto cell = [&](const Vec3& p) -> Cell {
            const Vec3 offset = (p - gridOrigin) * gridScale;
            return {static_cast<int>(std::floor(offset.x)), static_cast<int>(std::floor(offset.y)), static_cast<int>(std::floor(offset.z))};
        };
        return {cell(box.mn), cell(box.mx)};
    }
    void InsertFace(std::uint32_t t) {
        const auto [low, high] = CellBounds(Triangle(t));
        const std::int64_t count = static_cast<std::int64_t>(high[0] - low[0] + 1) *
            (high[1] - low[1] + 1) * (high[2] - low[2] + 1);
        if (count > 64) { broadFaces.push_back(t); return; }
        for (int x = low[0]; x <= high[0]; ++x) for (int y = low[1]; y <= high[1]; ++y) {
            for (int z = low[2]; z <= high[2]; ++z) {
                const Cell c{x, y, z};
                cells[c].push_back(t);
                faceCells[t].push_back(c);
            }
        }
    }
    void RemoveFace(std::uint32_t t) {
        if (faceCells[t].empty()) {
            const auto it = std::find(broadFaces.begin(), broadFaces.end(), t);
            if (it != broadFaces.end()) { *it = broadFaces.back(); broadFaces.pop_back(); }
        }
        for (const auto& cell : faceCells[t]) {
            auto& bucket = cells[cell];
            const auto it = std::find(bucket.begin(), bucket.end(), t);
            if (it != bucket.end()) { *it = bucket.back(); bucket.pop_back(); }
        }
        faceCells[t].clear();
    }
    bool IntersectsUnchangedSurface(std::uint32_t u, std::uint32_t v, const std::array<Vec3, 3>& triangle) {
        if (++queryStamp == 0u) { std::fill(querySeen.begin(), querySeen.end(), 0u); ++queryStamp; }
        auto intersects = [&](std::uint32_t t) {
            if (querySeen[t] == queryStamp) return false;
            querySeen[t] = queryStamp;
            const auto& f = faces[t];
            for (const auto w : f) if (w == u || w == v) return false;
            return active[t] && TrianglesOverlapInterior(triangle, Triangle(t), intersectionTolerance);
        };
        for (const auto t : broadFaces) if (intersects(t)) return true;
        const auto [low, high] = CellBounds(triangle);
        for (int x = low[0]; x <= high[0]; ++x) for (int y = low[1]; y <= high[1]; ++y) {
            for (int z = low[2]; z <= high[2]; ++z) {
                const auto it = cells.find(Cell{x, y, z});
                if (it == cells.end()) continue;
                for (const auto t : it->second) if (intersects(t)) return true;
            }
        }
        return false;
    }

    bool ProjectToSourcePatch(std::uint32_t u, std::uint32_t v, const Vec3& query,
                              const Vec3& referenceNormal, float maxDistanceSq, Vec3& result,
                              Vec3* interpolatedNormal = nullptr) const {
        bool found = false;
        std::uint32_t bestFace = 0u;
        float bestDistanceSq = maxDistanceSq;
        for (const auto root : {u, v}) {
            for (auto member = root; member != UINT32_MAX; member = memberNext[member]) {
                for (const auto t : originalIncident[member]) {
                    const Vec3 cr = referenceCross[t];
                    const float length = Len(cr);
                    if (length <= 0.0f || Dot(cr, referenceNormal) < 0.50f * length) continue;
                    const auto a = originalIndices[t * 3u], b = originalIndices[t * 3u + 1u], c = originalIndices[t * 3u + 2u];
                    const Vec3 p = ClosestPointOnTriangle(query, originalPositions[a], originalPositions[b], originalPositions[c]);
                    const float distanceSq = LenSq(p - query);
                    if (distanceSq < bestDistanceSq) {
                        bestDistanceSq = distanceSq;
                        result = p;
                        bestFace = t;
                        found = true;
                    }
                }
            }
        }
        if (found && interpolatedNormal) {
            const auto a = originalIndices[bestFace * 3u], b = originalIndices[bestFace * 3u + 1u], c = originalIndices[bestFace * 3u + 2u];
            const Vec3 e0 = originalPositions[b] - originalPositions[a];
            const Vec3 e1 = originalPositions[c] - originalPositions[a];
            const Vec3 delta = result - originalPositions[a];
            const double d00 = Dot(e0, e0), d01 = Dot(e0, e1), d11 = Dot(e1, e1);
            const double d20 = Dot(delta, e0), d21 = Dot(delta, e1);
            const double denominator = d00 * d11 - d01 * d01;
            if (denominator > 0.0) {
                const float s = static_cast<float>((d11 * d20 - d01 * d21) / denominator);
                const float t = static_cast<float>((d00 * d21 - d01 * d20) / denominator);
                *interpolatedNormal = Normalize(originalNormals[a] * (1.0f - s - t) +
                    originalNormals[b] * s + originalNormals[c] * t, referenceNormal);
            } else {
                *interpolatedNormal = referenceNormal;
            }
        }
        return found;
    }

    bool NormalConeAllows(std::uint32_t u, std::uint32_t v, const Vec3& normal) const {
        for (const auto root : {u, v}) {
            for (auto member = root; member != UINT32_MAX; member = memberNext[member]) {
                if (Dot(originalNormals[member], normal) < kSqrt3Half) return false;
            }
        }
        return true;
    }

    bool LinkAllows(std::uint32_t u, std::uint32_t v) const {
        if (!neighbors[u].count(v)) return false;
        std::vector<std::uint32_t> opposite;
        for (const auto t : incident[u]) {
            const auto& f = faces[t];
            if (f[0] != v && f[1] != v && f[2] != v) continue;
            for (const auto w : f) if (w != u && w != v) opposite.push_back(w);
        }
        if (opposite.empty() || opposite.size() > 2u) return false;
        if (opposite.size() == 2u && boundary[u] && boundary[v]) return false;
        if (opposite.size() == 1u && neighbors[u].size() == 2u && neighbors[v].size() == 2u) return false;
        std::size_t common = 0u;
        for (const auto w : neighbors[u]) {
            if (!neighbors[v].count(w)) continue;
            if (std::find(opposite.begin(), opposite.end(), w) == opposite.end()) return false;
            ++common;
        }
        if (common != opposite.size()) return false;
        // The simplicial link condition includes edges, not only vertices.
        // A shared link edge would turn two surviving faces into duplicates.
        std::vector<std::uint64_t> linkEdges;
        for (const auto t : incident[u]) {
            const auto& f = faces[t];
            if (f[0] == v || f[1] == v || f[2] == v) continue;
            std::uint32_t other[2]{};
            std::size_t count = 0u;
            for (const auto w : f) if (w != u) other[count++] = w;
            if (count == 2u) linkEdges.push_back(PackUndirected(other[0], other[1]));
        }
        for (const auto t : incident[v]) {
            const auto& f = faces[t];
            if (f[0] == u || f[1] == u || f[2] == u) continue;
            std::uint32_t other[2]{};
            std::size_t count = 0u;
            for (const auto w : f) if (w != v) other[count++] = w;
            if (count == 2u && std::find(linkEdges.begin(), linkEdges.end(),
                    PackUndirected(other[0], other[1])) != linkEdges.end()) return false;
        }
        return true;
    }

    bool ConstrainCandidate(std::uint32_t u, std::uint32_t v, Vec3& point) const {
        if (!features) return true;
        SourceFeatureTag merged;
        if (!features->ready || !features->MergeTags(featureTags[u],featureTags[v],merged) ||
            !features->Project(merged,u,v,memberNext,point)) return false;
        for(const auto root:{u,v}) for(const auto neighbor:neighbors[root]) {
            if(neighbor==u || neighbor==v) continue;
            if(!features->EdgeAllows(merged,featureTags[neighbor],point,positions[neighbor])) return false;
        }
        return true;
    }
    void MoveVertex(std::uint32_t vertex,const Vec3& point) {
        for(const auto t:incident[vertex]) RemoveFace(t);
        positions[vertex]=point;
        for(const auto t:incident[vertex]) InsertFace(t);
    }

    double CandidateQuality(std::uint32_t u, std::uint32_t v, const Vec3& point, double* minimumAngle = nullptr) const {
        double minimum = 3.141592653589793, sum = 0.0;
        std::size_t count = 0u;
        for (int ri=0;ri<(u==v?1:2);++ri) for (const auto t : incident[ri==0?u:v]) {
            const auto& face = faces[t];
            bool hasU=false, hasV=false;
            for (const auto w : face) { hasU |= w==u; hasV |= w==v; }
            if (u!=v && hasU && hasV) continue;
            Vec3 p[3]; for (int k=0;k<3;++k) p[k]=(face[k]==u||face[k]==v)?point:positions[face[k]];
            double angle = 3.141592653589793;
            for (int k=0;k<3;++k) {
                const auto a=PrecisePoint(p[(k+1)%3])-PrecisePoint(p[k]);
                const auto b=PrecisePoint(p[(k+2)%3])-PrecisePoint(p[k]);
                const auto cross=PreciseCross(a,b);
                angle=std::min(angle,std::atan2(std::sqrt(PreciseDot(cross,cross)),PreciseDot(a,b)));
            }
            minimum=std::min(minimum,angle);sum+=angle;++count;
        }
        if (minimumAngle) *minimumAngle = count ? minimum : 0.0;
        return count ? minimum*0.35+(sum/count)*0.65 : 0.0;
    }

    double NeighborhoodMinimumAngle(std::uint32_t u, std::uint32_t v) const {
        double minimum=3.14159265358979323846;
        for(const auto root:{u,v}) for(const auto t:incident[root]) {
            const auto q=Triangle(t);
            for(int k=0;k<3;++k) {
                const auto a=PrecisePoint(q[(k+1)%3])-PrecisePoint(q[k]);
                const auto b=PrecisePoint(q[(k+2)%3])-PrecisePoint(q[k]);
                const auto cross=PreciseCross(a,b);
                minimum=std::min(minimum,std::atan2(std::sqrt(PreciseDot(cross,cross)),PreciseDot(a,b)));
            }
        }
        return minimum;
    }

    bool GeometryAllows(std::uint32_t u, std::uint32_t v, const Vec3& p, float maxSourceError = 0.0f) {
        std::vector<std::array<Vec3, 3>> changedTriangles;
        for (int ri=0;ri<(u==v?1:2);++ri) {
            const auto root=ri==0?u:v;
            for (const auto t : incident[root]) {
                const auto& f = faces[t];
                bool hasU = false, hasV = false;
                for (const auto w : f) { hasU |= w == u; hasV |= w == v; }
                if (u!=v && hasU && hasV) continue;
                Vec3 q[3];
                for (int k = 0; k < 3; ++k) q[k] = (f[k] == u || f[k] == v) ? p : positions[f[k]];
                if (maxSourceError > 0.0f) {
                    const float nominalMaxEdge=36.0f*maxSourceError;
                    const auto oldTriangle=Triangle(t);
                    float oldMax=0.0f,newMax=0.0f;
                    for(int k=0;k<3;++k) {
                        oldMax=std::max(oldMax,LenSq(oldTriangle[k]-oldTriangle[(k+1)%3]));
                        newMax=std::max(newMax,LenSq(q[k]-q[(k+1)%3]));
                    }
                    if(newMax>std::max(oldMax,nominalMaxEdge*nominalMaxEdge)) return false;
                }
                const Vec3 cr = Cross(q[1] - q[0], q[2] - q[0]);
                const auto squaredLength = [](const Vec3& value) noexcept {
                    return static_cast<double>(value.x) * value.x +
                        static_cast<double>(value.y) * value.y + static_cast<double>(value.z) * value.z;
                };
                const double cr2 = squaredLength(cr);
                const double ref2 = squaredLength(referenceCross[t]);
                const Vec3& ref = referenceCross[t];
                const double signedArea = static_cast<double>(cr.x) * ref.x +
                    static_cast<double>(cr.y) * ref.y + static_cast<double>(cr.z) * ref.z;
                if (!std::isfinite(cr2) || cr2 <= ref2 * 1.0e-6f ||
                    signedArea <= 0.10 * std::sqrt(cr2 * ref2)) { ++rejectionCounts[0]; return false; }
                Vec3 nearestNormal{};
                sourceSurface.ClosestPointWithNormal((q[0] + q[1] + q[2]) * (1.0f / 3.0f), nearestNormal);
                if (Dot(cr, nearestNormal) <= 0.0f) { ++rejectionCounts[1]; return false; }
                if (maxSourceError > 0.0f) {
                    // Source vertices alone do not bound a coarse chord's
                    // interior deviation on a narrow curved side. Check the
                    // proposed facet in the reverse direction as well.
                    const Vec3 reference = cr * static_cast<float>(1.0 / std::sqrt(cr2));
                    if (!FacetSamplesFitSource(sourceSurface, {q[0], q[1], q[2]}, reference, maxSourceError)) return false;
                }
                changedTriangles.push_back({q[0], q[1], q[2]});
            }
        }
        if (maxSourceError > 0.0f) {
            const float maxDistanceSq = maxSourceError * maxSourceError;
            auto covered = [&](const Vec3& sourcePoint, const Vec3& sourceNormal) {
                for (const auto& triangle : changedTriangles) {
                    const Vec3 cross = Cross(triangle[1] - triangle[0], triangle[2] - triangle[0]);
                    if (Dot(cross, sourceNormal) < 0.25f * Len(cross)) continue;
                    const Vec3 closest = ClosestPointOnTriangle(sourcePoint, triangle[0], triangle[1], triangle[2]);
                    if (LenSq(closest - sourcePoint) <= maxDistanceSq) return true;
                }
                // A source sample may already lie in a neighboring unchanged
                // triangle rather than this contraction's changed one-ring.
                // Measure its distance to the entire proposed local surface.
                auto unchangedCovers = [&](std::uint32_t t) {
                    if (!active[t]) return false;
                    for (const auto w : faces[t]) if (w == u || w == v) return false;
                    const auto triangle = Triangle(t);
                    const Vec3 cross = Cross(triangle[1] - triangle[0], triangle[2] - triangle[0]);
                    if (Dot(cross, sourceNormal) < 0.25f * Len(cross)) return false;
                    const Vec3 closest = ClosestPointOnTriangle(sourcePoint, triangle[0], triangle[1], triangle[2]);
                    return LenSq(closest - sourcePoint) <= maxDistanceSq;
                };
                for (const auto t : broadFaces) if (unchangedCovers(t)) return true;
                const Vec3 offset{maxSourceError, maxSourceError, maxSourceError};
                const auto [low, high] = CellBounds({sourcePoint - offset, sourcePoint, sourcePoint + offset});
                for (int x = low[0]; x <= high[0]; ++x) for (int y = low[1]; y <= high[1]; ++y) {
                    for (int z = low[2]; z <= high[2]; ++z) {
                        const auto it = cells.find(Cell{x, y, z});
                        if (it == cells.end()) continue;
                        for (const auto t : it->second) if (unchangedCovers(t)) return true;
                    }
                }
                return false;
            };
            if (++sourceSampleStamp == 0u) {
                std::fill(sourceSampleSeen.begin(), sourceSampleSeen.end(), 0u); ++sourceSampleStamp;
            }
            for (const auto root : {u, v}) {
                for (auto member = root; member != UINT32_MAX; member = memberNext[member]) {
                    if (!covered(originalPositions[member], originalNormals[member])) { ++rejectionCounts[2]; return false; }
                    for (const auto t : originalIncident[member]) {
                        if (sourceSampleSeen[t] == sourceSampleStamp) continue;
                        sourceSampleSeen[t] = sourceSampleStamp;
                        const auto a = originalIndices[t * 3u], b = originalIndices[t * 3u + 1u], c = originalIndices[t * 3u + 2u];
                        const Vec3 centroid = (originalPositions[a] + originalPositions[b] + originalPositions[c]) * (1.0f / 3.0f);
                        if (!covered(centroid, Normalize(referenceCross[t], originalNormals[member]))) { ++rejectionCounts[3]; return false; }
                    }
                }
            }
        }
        for (std::size_t a = 0u; a < changedTriangles.size(); ++a) {
            if (IntersectsUnchangedSurface(u, v, changedTriangles[a])) { ++rejectionCounts[4]; return false; }
            for (std::size_t b = a + 1u; b < changedTriangles.size(); ++b) {
                if (TrianglesOverlapInterior(changedTriangles[a], changedTriangles[b], intersectionTolerance)) { ++rejectionCounts[5]; return false; }
            }
        }
        return true;
    }

    void Collapse(std::uint32_t u, std::uint32_t v, const Vec3& p) {
        if(features) {
            SourceFeatureTag merged;
            if(!features->MergeTags(featureTags[u],featureTags[v],merged)) throw std::logic_error("Feature merge lost admission");
            featureTags[u]=std::move(merged);
        }
        std::vector<std::uint32_t> affected(incident[u].begin(), incident[u].end());
        affected.insert(affected.end(), incident[v].begin(), incident[v].end());
        std::sort(affected.begin(), affected.end());
        affected.erase(std::unique(affected.begin(), affected.end()), affected.end());
        for (const auto t : affected) RemoveFace(t);
        const std::vector<std::uint32_t> changed(incident[v].begin(), incident[v].end());
        for (const auto t : changed) {
            auto& f = faces[t];
            if (f[0] == u || f[1] == u || f[2] == u) {
                active[t] = 0u;
                --liveFaces;
                for (const auto w : f) incident[w].erase(t);
            } else {
                for (auto& w : f) if (w == v) w = u;
                incident[u].insert(t);
            }
        }
        incident[v].clear();
        for (const auto w : neighbors[v]) {
            neighbors[w].erase(v);
            if (w != u) {
                neighbors[w].insert(u);
                neighbors[u].insert(w);
            }
        }
        neighbors[u].erase(v);
        neighbors[u].erase(u);
        neighbors[v].clear();
        positions[u] = p;
        boundary[u] = boundary[u] || boundary[v];
        memberNext[memberTail[u]] = v;
        memberTail[u] = memberTail[v];
        for (const auto t : affected) if (active[t]) InsertFace(t);
    }
};

#include "remesh_quality_operators_internal.h"

// Keep edge-connected source vertex fans distinct. Ambiguous multi-sheet
// contacts are not paired by spatial proximity or by a normal-only guess.
bool SeparateSourceContacts(std::vector<Vec3>& positions, std::vector<std::uint32_t>& indices,
                            const OptimizeCancelFn& cancelled) {
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> edges;
    for (std::uint32_t i = 0u; i < indices.size(); ++i) {
        if ((i % 4096u) == 0u && cancelled && cancelled()) return false;
        const auto next = i - i % 3u + (i + 1u) % 3u;
        edges[PackUndirected(indices[i], indices[next])].push_back(i);
    }
    DisjointSet corners(static_cast<std::uint32_t>(indices.size()));
    auto join = [&](std::uint32_t a, std::uint32_t b) {
        const auto ra = corners.Find(a), rb = corners.Find(b);
        if (ra != rb) corners.parent[rb] = ra;
    };
    std::size_t visited = 0u;
    for (const auto& entry : edges) {
        if ((visited++ % 4096u) == 0u && cancelled && cancelled()) return false;
        const auto& refs = entry.second;
        if (refs.size() != 2u) continue;
        const auto a = refs[0], b = refs[1];
        const auto an = a - a % 3u + (a + 1u) % 3u;
        const auto bn = b - b % 3u + (b + 1u) % 3u;
        if (indices[a] == indices[bn] && indices[an] == indices[b]) {
            join(a, bn);
            join(an, b);
        }
    }
    std::vector<std::uint32_t> remap(indices.size(), UINT32_MAX);
    std::vector<Vec3> separated;
    separated.reserve(positions.size());
    for (std::uint32_t i = 0u; i < indices.size(); ++i) {
        if ((i % 4096u) == 0u && cancelled && cancelled()) return false;
        const auto root = corners.Find(i);
        if (remap[root] == UINT32_MAX) {
            remap[root] = static_cast<std::uint32_t>(separated.size());
            separated.push_back(positions[indices[i]]);
        }
        indices[i] = remap[root];
    }
    positions = std::move(separated);
    return true;
}

struct FaceKey final {
    std::array<std::uint32_t, 8> verts{};
    std::uint8_t count = 0u;
    bool operator==(const FaceKey& o) const noexcept {
        if (count != o.count) return false;
        for (std::uint8_t i = 0u; i < count; ++i) {
            if (verts[i] != o.verts[i]) return false;
        }
        return true;
    }
};

struct FaceKeyHash final {
    std::size_t operator()(const FaceKey& k) const noexcept {
        std::uint64_t h = 14695981039346656037ull;
        for (std::uint8_t i = 0u; i < k.count; ++i) {
            h ^= static_cast<std::uint64_t>(k.verts[i]);
            h *= 1099511628211ull;
        }
        return static_cast<std::size_t>(h);
    }
};

FaceKey MakeCanonicalFaceKey(const std::vector<std::uint32_t>& loop) noexcept {
    FaceKey fk{};
    fk.count = static_cast<std::uint8_t>(std::min<std::size_t>(loop.size(), fk.verts.size()));
    for (std::uint8_t i = 0u; i < fk.count; ++i) fk.verts[i] = loop[i];
    std::sort(fk.verts.begin(), fk.verts.begin() + fk.count);
    return fk;
}

std::uint32_t PickTightestLeftTurn(
    std::uint32_t prev,
    std::uint32_t cur,
    const std::vector<std::uint32_t>& neighbors,
    const std::vector<Vec3>& outPos,
    const std::vector<Vec3>& outNorm,
    const std::unordered_set<std::uint64_t>& usedHalfEdges) noexcept {
    const Vec3 fwd = Normalize(outPos[cur] - outPos[prev]);
    const Vec3 nEdge = Normalize(outNorm[prev] + outNorm[cur], outNorm[cur]);
    Vec3 left = Cross(nEdge, fwd);
    if (LenSq(left) < 1.0e-12f) {
        const Vec3 axis = std::abs(fwd.y) < 0.9f ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
        left = Normalize(Cross(axis, fwd));
    } else {
        left = Normalize(left);
    }
    const Vec3 back = fwd * -1.0f;

    for (const bool sameSideOnly : {true, false}) {
        float bestAng = FLT_MAX;
        std::uint32_t bestW = UINT32_MAX;
        for (std::uint32_t w : neighbors) {
            if (w == prev) continue;
            if (sameSideOnly && Dot(outNorm[cur], outNorm[w]) < -0.35f) continue;
            if (usedHalfEdges.count(PackDirected(cur, w))) continue;
            const Vec3 eOutRaw = ProjectTangent(outPos[w] - outPos[cur], nEdge);
            const Vec3 eOut = LenSq(eOutRaw) > 1.0e-12f ? Normalize(eOutRaw) : Normalize(outPos[w] - outPos[cur]);
            float ang = std::atan2(Dot(eOut, left), Dot(eOut, back));
            if (ang <= 1.0e-4f) ang += kTwoPi;
            if (ang < bestAng) {
                bestAng = ang;
                bestW = w;
            }
        }
        if (bestW != UINT32_MAX) return bestW;
    }
    return UINT32_MAX;
}

template <int S>
bool ExtractMeshFromFields(
    const GraphLevel& finest,
    const std::vector<std::uint32_t>& sourceIndices,
    const std::vector<std::uint32_t>& sourceFaceIds,
    const std::vector<Vec3>& orientations,
    const std::vector<Vec3>& latticePos,
    const SurfaceBvh& bvh,
    float rho,
    bool doSubdiv,
    std::size_t targetTriangles,
    const InstantRemeshOptions& featureOptions,
    bool isThinWalled,
    bool sourceTopologyEligible,
    bool isDirtyFragmentedMesh,
    bool hasSymmetryPlane,
    OptimizeSymmetryAxis symAxis,
    float symCoord,
    InstantRemeshOutput& out,
    const OptimizeCancelFn& cancelled,
    const OptimizeProgressFn& progress) {
    if (progress) {
        progress(ModelOptimizeStage::Retopo, 0.82f, L"② 正在提取并规整重构网格…");
    }

    const std::uint32_t n = finest.vCount;
    if (n < 4u) return false;
    const bool preserveSourceTopology = sourceTopologyEligible;
    std::unique_ptr<SurfaceContraction> surface;
    if (preserveSourceTopology) surface = std::make_unique<SurfaceContraction>(finest, sourceIndices, bvh, rho, cancelled, &featureOptions, &sourceFaceIds);
    if (surface && !surface->ready) return false;
    if (cancelled && cancelled()) return false;

    struct CollapseEdge final {
        float distSq = 0.0f;
        std::uint32_t u = 0u;
        std::uint32_t v = 0u;
    };
    std::vector<CollapseEdge> blueEdges;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> redEdges;
    blueEdges.reserve(finest.adjNeighbors.size() / 2u);
    redEdges.reserve(finest.adjNeighbors.size() / 2u);

    const float maxBlueLenSq = (0.85f * rho) * (0.85f * rho);
    const float maxRedLenSq = (1.85f * rho) * (1.85f * rho);
    std::size_t blueRejNorm = 0u, redRejNorm = 0u;

    for (std::uint32_t i = 0u; i < n; ++i) {
        const Vec3 vi = finest.positions[i];
        const Vec3 ni = finest.normals[i];
        const Vec3 oi = orientations[i];
        const Vec3 pi = latticePos[i];
        for (std::uint32_t e = finest.adjOffsets[i]; e < finest.adjOffsets[i + 1u]; ++e) {
            const std::uint32_t j = finest.adjNeighbors[e];
            if (i >= j) continue;
            const Vec3 vj = finest.positions[j];
            const Vec3 nj = finest.normals[j];
            const Vec3 oj = orientations[j];
            const Vec3 pj = latticePos[j];

            std::pair<int, int> ti{}, tj{};
            CompatPositionExtrinsicWithShifts<S>(pi, vi, ni, oi, pj, vj, nj, oj, rho, ti, tj);
            const int rotK = BestBasisRotationK<S>(ni, oi, nj, oj);
            const auto rtj = UnimodularRotate<S>(rotK, tj.first, tj.second);
            const int du = ti.first - rtj.first;
            const int dv = ti.second - rtj.second;
            const int gDist = LatticeGridDist<S>(du, dv);
            const float d2 = LenSq(pi - pj);
            const float normDot = Dot(ni, nj);
            if (isDirtyFragmentedMesh) {
                if (gDist == 0 && d2 <= maxBlueLenSq) {
                    blueEdges.push_back({d2, i, j});
                } else if (gDist == 1 && d2 <= maxRedLenSq) {
                    redEdges.emplace_back(i, j);
                }
            } else {
                const float minBlueNormDot = isThinWalled ? 0.35f : -0.35f;
                const float minRedNormDot = isThinWalled ? -0.20f : -0.50f;
                if (gDist == 0 && d2 <= maxBlueLenSq) {
                    if (normDot > minBlueNormDot) {
                        blueEdges.push_back({d2, i, j});
                    } else {
                        ++blueRejNorm;
                    }
                } else if (gDist == 1 && d2 <= maxRedLenSq) {
                    if (normDot > minRedNormDot) {
                        redEdges.emplace_back(i, j);
                    } else {
                        ++redRejNorm;
                    }
                }
            }
        }
    }

    DisjointSet dsu(n);
    std::vector<Aabb> clusterBox(n);
    std::vector<Vec3> clusterNormSum(n);
    std::vector<float> clusterAreaSum(n);
    std::vector<Vec3> clusterPosSum(n);
    std::vector<Vec3> clusterLatticeSum(surface ? n : 0u);
    std::vector<float> clusterLatticeWeight(surface ? n : 0u);
    std::vector<std::uint8_t> clusterSym(n, 0u);
    std::vector<std::uint32_t> clusterCount(n, 1u);
    for (std::uint32_t i = 0u; i < n; ++i) {
        const float areaW = std::max(finest.areas[i], 1.0e-12f);
        clusterBox[i].Grow(finest.positions[i]);
        clusterNormSum[i] = finest.normals[i] * areaW;
        clusterAreaSum[i] = areaW;
        clusterPosSum[i] = finest.positions[i];
        if (surface) {
            const float betaSq = (rho / 3.0f) * (rho / 3.0f);
            const float w = std::exp(-LenSq(latticePos[i] - finest.positions[i]) / betaSq);
            clusterLatticeWeight[i] = w;
            clusterLatticeSum[i] = latticePos[i] * w;
        }
        clusterSym[i] = finest.constraints[i].isSymPlane ? 1u : 0u;
    }
    std::vector<std::unordered_set<std::uint32_t>> redAdj(n);
    for (const auto& re : redEdges) {
        redAdj[re.first].insert(re.second);
        redAdj[re.second].insert(re.first);
    }

    std::sort(blueEdges.begin(), blueEdges.end(), [](const CollapseEdge& a, const CollapseEdge& b) {
        return a.distSq < b.distSq;
    });

    const bool strictThinWall = isThinWalled && !isDirtyFragmentedMesh;
    const float maxCenterDistSq = strictThinWall ? ((1.05f * rho) * (1.05f * rho)) : ((1.15f * rho) * (1.15f * rho));
    const float maxClusterAxisSpan = strictThinWall ? (1.55f * rho) : (1.65f * rho);
    const float maxClusterBoxDiagSq = (1.95f * rho) * (1.95f * rho);
    const float minClusterDot = strictThinWall ? 0.50f : -0.25f;
    const float minNormCoherence = strictThinWall ? 0.75f : 0.50f;
    bool featureCoarsening = false;
    std::size_t dsuCtr = 0u, dsuDot = 0u, dsuCoh = 0u, dsuBox = 0u;
    auto clusterMergeAllowed = [&](std::uint32_t u, std::uint32_t v,
                                   Aabb& box, Vec3& normalSum, float& areaSum) {
        const Vec3 centerU = clusterPosSum[u] * (1.0f / static_cast<float>(clusterCount[u]));
        const Vec3 centerV = clusterPosSum[v] * (1.0f / static_cast<float>(clusterCount[v]));
        const float centerLimit = featureCoarsening ? 4.0f * rho * rho : maxCenterDistSq;
        if (LenSq(centerU - centerV) > centerLimit) { ++dsuCtr; return false; }
        normalSum = clusterNormSum[u] + clusterNormSum[v];
        areaSum = clusterAreaSum[u] + clusterAreaSum[v];
        if (!isDirtyFragmentedMesh || preserveSourceTopology) {
            if (Dot(Normalize(clusterNormSum[u]), Normalize(clusterNormSum[v])) < minClusterDot) {
                ++dsuDot; return false;
            }
            if (Len(normalSum) < minNormCoherence * std::max(areaSum, 1.0e-12f)) {
                ++dsuCoh; return false;
            }
        }
        box = clusterBox[u]; box.Grow(clusterBox[v]);
        const Vec3 extent = box.mx - box.mn;
        const float spanLimit = featureCoarsening ? 4.0f * rho : maxClusterAxisSpan;
        const float diagonalLimit = featureCoarsening ? 25.0f * rho * rho : maxClusterBoxDiagSq;
        if (std::max({extent.x, extent.y, extent.z}) > spanLimit || LenSq(extent) > diagonalLimit) {
            ++dsuBox; return false;
        }
        return true;
    };
    auto surfacePositionAllowed = [&](std::uint32_t u, std::uint32_t v,
                                      const Vec3& normalSum, Vec3& result) {
        const Vec3 reference = Normalize(normalSum);
        if (!surface->NormalConeAllows(u, v, reference) || !surface->LinkAllows(u, v)) return false;
        const float weight = clusterLatticeWeight[u] + clusterLatticeWeight[v];
        const Vec3 latticeTarget = (clusterLatticeSum[u] + clusterLatticeSum[v]) * (1.0f / std::max(weight, 1.0e-12f));
        const Vec3 sourceCenter = (clusterPosSum[u] + clusterPosSum[v]) *
            (1.0f / static_cast<float>(clusterCount[u] + clusterCount[v]));
        const Vec3 edgeCenter = (surface->positions[u] + surface->positions[v]) * 0.5f;
        const std::array<Vec3, 5> candidates{featureCoarsening ? edgeCenter : latticeTarget,
            featureCoarsening ? latticeTarget : edgeCenter, sourceCenter, surface->positions[u], surface->positions[v]};
        const double previousMinimum=surface->NeighborhoodMinimumAngle(u,v);
        std::vector<std::pair<double, Vec3>> proposals;
        for (std::size_t candidate = 0u; candidate < candidates.size(); ++candidate) {
            Vec3 point = candidates[candidate], snap{};
            if (surface->boundary[u] || surface->boundary[v]) {
                if (surface->boundary[u] && surface->boundary[v]) {
                    const Vec3 a = surface->positions[u], edge = surface->positions[v] - a;
                    const float parameter = std::clamp(Dot(point - a, edge) / std::max(LenSq(edge), 1.0e-30f), 0.0f, 1.0f);
                    point = a + edge * parameter;
                } else {
                    point = surface->positions[surface->boundary[u] ? u : v];
                }
            } else if (surface->ProjectToSourcePatch(u, v, point, reference, 0.25f * rho * rho, snap)) {
                point = snap;
            } else if (candidate < 3u) {
                continue;
            }
            if (hasSymmetryPlane && (clusterSym[u] || clusterSym[v])) SetAxisCoord(point, symAxis, symCoord);
            if (hasSymmetryPlane && GetAxisCoord(point, symAxis) < symCoord) continue;
            if (!surface->ConstrainCandidate(u,v,point)) continue;
            if (hasSymmetryPlane && (clusterSym[u] || clusterSym[v])) {
                SetAxisCoord(point,symAxis,symCoord);
                Vec3 check=point;
                if(!surface->ConstrainCandidate(u,v,check) || LenSq(check-point)>rho*rho*1.0e-8f) continue;
            }
            if (hasSymmetryPlane && GetAxisCoord(point,symAxis)<symCoord) continue;
            double minimumAngle=0.0;
            const double quality=surface->CandidateQuality(u,v,point,&minimumAngle);
            // Preserve inherited small angles rather than imposing a fixed
            // floor that would lock a coarse or anisotropic source tessellation.
            const double requiredMinimum=std::min(previousMinimum,20.0*3.14159265358979323846/180.0);
            if(minimumAngle+1.0e-10<requiredMinimum) continue;
            proposals.push_back({quality,point});
        }
        std::stable_sort(proposals.begin(), proposals.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        for (const auto& proposal : proposals) {
            if (surface->GeometryAllows(u, v, proposal.second, 0.05f * rho)) { result = proposal.second; return true; }
        }
        return false;
    };
    auto commitCluster = [&](std::uint32_t u, std::uint32_t v, const Aabb& box,
                             const Vec3& normalSum, float areaSum, const Vec3& point) {
        if (redAdj[u].size() < redAdj[v].size()) std::swap(u, v);
        if (surface) surface->Collapse(u, v, point);
        dsu.parent[v] = u;
        clusterBox[u] = box;
        clusterNormSum[u] = normalSum;
        clusterAreaSum[u] = areaSum;
        clusterPosSum[u] = clusterPosSum[u] + clusterPosSum[v];
        if (surface) {
            clusterLatticeSum[u] = clusterLatticeSum[u] + clusterLatticeSum[v];
            clusterLatticeWeight[u] += clusterLatticeWeight[v];
        }
        clusterSym[u] = clusterSym[u] || clusterSym[v];
        clusterCount[u] += clusterCount[v];
        for (const auto neighbor : redAdj[v]) {
            if (neighbor == u || neighbor == v) continue;
            redAdj[neighbor].erase(v);
            redAdj[neighbor].insert(u);
            redAdj[u].insert(neighbor);
        }
        redAdj[u].erase(v); redAdj[u].erase(u); redAdj[v].clear();
        return u;
    };
    std::size_t visitedBlueEdges = 0u;
    for (const auto& edge : blueEdges) {
        if ((visitedBlueEdges++ % 1024u) == 0u && cancelled && cancelled()) return false;
        const auto u = dsu.Find(edge.u), v = dsu.Find(edge.v);
        if (u == v || redAdj[u].count(v)) continue;
        Aabb box{}; Vec3 normalSum{}, point{}; float areaSum = 0.0f;
        if (!clusterMergeAllowed(u, v, box, normalSum, areaSum)) continue;
        if (surface && !surfacePositionAllowed(u, v, normalSum, point)) continue;
        commitCluster(u, v, box, normalSum, areaSum, point);
    }
    if (cancelled && cancelled()) return false;

    if (surface) {
        // The same source-error, topology, normal-cone and intersection admission
        // allows longer tangential groups on nearly flat patches while keeping
        // narrow curved sides locally dense. The budget never overrides these.
        featureCoarsening = true;
        auto longer = [](const CollapseEdge& a, const CollapseEdge& b) {
            if (a.distSq != b.distSq) return a.distSq > b.distSq;
            if (a.u != b.u) return a.u > b.u;
            return a.v > b.v;
        };
        std::priority_queue<CollapseEdge, std::vector<CollapseEdge>, decltype(longer)> pending(longer);
        const float maxFeatureEdgeSq = 4.0f * rho * rho;
        auto enqueue = [&](std::uint32_t u, std::uint32_t v) {
            const float lengthSq = LenSq(surface->positions[u] - surface->positions[v]);
            if (lengthSq <= maxFeatureEdgeSq) pending.push({lengthSq, std::min(u, v), std::max(u, v)});
        };
        for (std::uint32_t u = 0u; u < n; ++u) {
            if (dsu.Find(u) != u) continue;
            for (const auto v : surface->neighbors[u]) if (u < v) enqueue(u, v);
        }
        std::size_t count = 0u, merged = 0u;
        while (!pending.empty() && surface->liveFaces > targetTriangles) {
            if ((count++ % 256u) == 0u && cancelled && cancelled()) return false;
            const auto edge = pending.top(); pending.pop();
            const auto u = dsu.Find(edge.u), v = dsu.Find(edge.v);
            if (u == v || LenSq(surface->positions[u] - surface->positions[v]) > maxFeatureEdgeSq) continue;
            Aabb box{}; Vec3 normalSum{}, point{}; float areaSum = 0.0f;
            if (!clusterMergeAllowed(u, v, box, normalSum, areaSum) ||
                !surfacePositionAllowed(u, v, normalSum, point)) continue;
            const auto root = commitCluster(u, v, box, normalSum, areaSum, point);
            for (const auto neighbor : surface->neighbors[root]) enqueue(root, neighbor);
            ++merged;
        }
        if (n > 20000u) {
            std::printf("[DIAG-SOURCE featureMerges=%zu liveFaces=%zu target=%zu rej(area=%zu,normal=%zu,member=%zu,centroid=%zu,collision=%zu,pair=%zu)]\n",
                merged, surface->liveFaces, targetTriangles, surface->rejectionCounts[0], surface->rejectionCounts[1],
                surface->rejectionCounts[2], surface->rejectionCounts[3], surface->rejectionCounts[4], surface->rejectionCounts[5]);
            std::fflush(stdout);
        }
    }
    if (cancelled && cancelled()) return false;

    if(surface) {
        for (int qualityRound = 0; qualityRound < 3; ++qualityRound) {
            if (!ImproveRetopoTriangleQuality(*surface, rho, cancelled)) return false;
            for(int iteration=0;iteration<6;++iteration) {
                std::size_t moved=0u;
                for(std::uint32_t u=0u;u<n;++u) {
                    if((u%256u)==0u && cancelled && cancelled()) return false;
                    if(dsu.Find(u)!=u || surface->neighbors[u].empty()) continue;
                    Vec3 mean{}; for(const auto v:surface->neighbors[u]) mean=mean+surface->positions[v];
                    mean=mean*(1.0f/static_cast<float>(surface->neighbors[u].size()));
                    const Vec3 reference=Normalize(clusterNormSum[u]);
                    const Vec3 current=surface->positions[u];
                    const Vec3 tangent=ProjectTangent(mean-current,reference);
                    Vec3 equilateralMean{};
                    for (const auto t : surface->incident[u]) {
                        const auto& face=surface->faces[t];
                        std::uint32_t edge[2]{}; int count=0;
                        for (const auto v : face) if(v!=u) edge[count++]=v;
                        if(count!=2) continue;
                        const Vec3 a=surface->positions[edge[0]], b=surface->positions[edge[1]];
                        const Vec3 midpoint=(a+b)*0.5f, direction=b-a;
                        Vec3 height=ProjectTangent(current-midpoint,Normalize(direction));
                        height=Normalize(ProjectTangent(height,reference));
                        equilateralMean=equilateralMean+midpoint+height*(Len(direction)*kSqrt3Half);
                    }
                    equilateralMean=equilateralMean*(1.0f/static_cast<float>(surface->incident[u].size()));
                    const Vec3 idealTangent=ProjectTangent(equilateralMean-current,reference);
                    std::vector<Vec3> queries{current+tangent*0.25f,current+tangent*0.5f,
                        current+tangent*0.8f,current+idealTangent*0.25f,
                        current+idealTangent*0.5f,current+idealTangent*0.8f};
                    // A centroid alone stalls when unequal edge lengths require a
                    // different tangential move. Sample the local quality gradient.
                    const Vec3 axis=std::abs(reference.x)<0.8f ? Vec3{1,0,0} : Vec3{0,1,0};
                    const Vec3 t0=Normalize(Cross(reference,axis)), t1=Normalize(Cross(reference,t0));
                    const float step=0.05f*rho;
                    const float g0=static_cast<float>(surface->CandidateQuality(u,u,current+t0*step)-
                        surface->CandidateQuality(u,u,current-t0*step));
                    const float g1=static_cast<float>(surface->CandidateQuality(u,u,current+t1*step)-
                        surface->CandidateQuality(u,u,current-t1*step));
                    const Vec3 gradient=Normalize(t0*g0+t1*g1);
                    for(const float fraction:{0.025f,0.05f,0.10f,0.20f}) queries.push_back(current+gradient*(rho*fraction));
                    std::vector<std::pair<double,Vec3>> proposals;
                    const double previousQuality=surface->CandidateQuality(u,u,current);
                    for (const Vec3& query : queries) {
                        Vec3 point{};
                        if(!surface->ProjectToSourcePatch(u,u,query,reference,0.25f*rho*rho,point) ||
                            !surface->ConstrainCandidate(u,u,point)) continue;
                        if(hasSymmetryPlane && clusterSym[u]) {
                            SetAxisCoord(point,symAxis,symCoord);
                            Vec3 check=point;
                            if(!surface->ConstrainCandidate(u,u,check) || LenSq(check-point)>rho*rho*1.0e-8f) continue;
                        }
                        if(hasSymmetryPlane && GetAxisCoord(point,symAxis)<symCoord) continue;
                        const double quality=surface->CandidateQuality(u,u,point);
                        if(quality>previousQuality+1.0e-5) proposals.push_back({quality,point});
                    }
                    std::stable_sort(proposals.begin(),proposals.end(),[](const auto& a,const auto& b){return a.first>b.first;});
                    for(const auto& proposal:proposals) {
                        if(!surface->GeometryAllows(u,u,proposal.second,0.05f*rho)) continue;
                        surface->MoveVertex(u,proposal.second);++moved;break;
                    }
                }
                if(moved==0u) break;
            }
        }
        if (!ImproveRetopoTriangleQuality(*surface, rho, cancelled)) return false;
    }

    // Collect merged vertex clusters (Eq. 8).
    // Keep ALL clusters (never prune by global mean count, which punches holes in sparse flat areas).
    const float beta = std::max(1.0e-5f, rho / 3.0f);
    const float invBetaSq = 1.0f / (beta * beta);
    std::vector<std::uint32_t> rootToCluster(n, UINT32_MAX);
    struct ClusterAccum final {
        std::uint32_t root = 0u;
        Vec3 posSum{};
        Vec3 normSum{};
        float weightSum = 0.0f;
        bool onBorder = false;
        bool onSymPlane = false;
    };
    std::vector<ClusterAccum> clusters;
    const float symTol = rho * 0.15f;

    for (std::uint32_t i = 0u; i < n; ++i) {
        const std::uint32_t r = dsu.Find(i);
        std::uint32_t cid = rootToCluster[r];
        if (cid == UINT32_MAX) {
            cid = static_cast<std::uint32_t>(clusters.size());
            rootToCluster[r] = cid;
            clusters.emplace_back();
            clusters.back().root = r;
        }
        ClusterAccum& cl = clusters[cid];
        const float dist2 = LenSq(latticePos[i] - finest.positions[i]);
        const float w = std::exp(-dist2 * invBetaSq);
        cl.posSum = cl.posSum + latticePos[i] * w;
        cl.normSum = cl.normSum + finest.normals[i] * w;
        cl.weightSum += w;
        if (finest.constraints[i].isSymPlane && hasSymmetryPlane &&
            std::abs(GetAxisCoord(finest.positions[i], symAxis) - symCoord) <= symTol) {
            cl.onSymPlane = true;
        } else if (finest.constraints[i].isBoundary) {
            cl.onBorder = true;
        }
    }

    if (clusters.size() < 4u) return false;

    std::vector<Vec3> outPos(clusters.size());
    std::vector<Vec3> outNorm(clusters.size());
    std::vector<std::uint8_t> alive(clusters.size(), 1u);
    std::vector<std::uint8_t> isSymCluster(clusters.size(), 0u);
    std::vector<std::uint8_t> isBorderCluster(clusters.size(), 0u);

    for (std::size_t c = 0u; c < clusters.size(); ++c) {
        const auto& cl = clusters[c];
        const float invW = cl.weightSum > 1.0e-12f ? (1.0f / cl.weightSum) : 1.0f;
        Vec3 p = cl.posSum * invW;
        if (surface) {
            // Root positions were admitted against every surviving source face.
            // A later unconstrained snap would invalidate that guarantee.
            p = surface->positions[cl.root];
        }
        if (cl.onSymPlane && hasSymmetryPlane) {
            SetAxisCoord(p, symAxis, symCoord);
            isSymCluster[c] = 1u;
        }
        if (cl.onBorder) isBorderCluster[c] = 1u;
        outPos[c] = p;
        outNorm[c] = Normalize(cl.normSum * invW);
    }

    if (strictThinWall && !surface) {
        const float preSnapDistSq = (0.50f * rho) * (0.50f * rho);
        std::vector<std::uint32_t> cIdxList(clusters.size());
        std::iota(cIdxList.begin(), cIdxList.end(), 0u);
        std::for_each(std::execution::par, cIdxList.begin(), cIdxList.end(), [&](std::uint32_t c) {
            Vec3 surfPt{}, surfNorm{};
            if (bvh.ClosestPointNormalAware(outPos[c], outNorm[c], 0.25f, preSnapDistSq, surfPt, surfNorm)) {
                if (isSymCluster[c] && hasSymmetryPlane) {
                    SetAxisCoord(surfPt, symAxis, symCoord);
                }
                outPos[c] = surfPt;
            }
        });
    }

    if (preserveSourceTopology) {
        WorkingMesh quotient{};
        for (const Vec3& p : outPos) quotient.positions.push_back(ToXM(p));
        for (std::size_t c = 0u; c < clusters.size(); ++c) {
            Vec3 point{}, normal = outNorm[c];
            surface->ProjectToSourcePatch(clusters[c].root, clusters[c].root, outPos[c],
                normal, FLT_MAX, point, &normal);
            quotient.normals.push_back(ToXM(normal));
        }
        for (std::size_t t = 0u; t < surface->faces.size(); ++t) {
            if (!surface->active[t]) continue;
            const auto& face = surface->faces[t];
            const std::uint32_t a = rootToCluster[face[0]];
            const std::uint32_t b = rootToCluster[face[1]];
            const std::uint32_t c = rootToCluster[face[2]];
            quotient.indices.insert(quotient.indices.end(), {a, b, c});
        }
        out = {};
        if constexpr (S == 4) {
            BuildQuadDominantTopology(quotient, out.quadFaces, out.triFaces);
        } else {
            for (std::size_t t = 0u; t < quotient.indices.size(); t += 3u) {
                out.triFaces.push_back({quotient.indices[t], quotient.indices[t + 1u], quotient.indices[t + 2u]});
            }
        }
        out.preservedSourceConnectivity = true;
        out.positions = std::move(quotient.positions);
        out.normals = std::move(quotient.normals);
        out.triIndices = std::move(quotient.indices);
        return !out.triIndices.empty();
    }

    // Build undirected adjacency graph G' over clusters (reject freak long edges)
    const float maxOutputEdgeSq = (2.2f * rho) * (2.2f * rho);
    std::vector<std::vector<std::uint32_t>> gAdj(clusters.size());
    for (std::size_t r = 0u; r < n; ++r) {
        if (dsu.parent[r] != r) continue;
        const std::uint32_t cu = rootToCluster[r];
        if (cu == UINT32_MAX || !alive[cu]) continue;
        for (std::uint32_t nbRoot : redAdj[r]) {
            const std::uint32_t nr = dsu.Find(nbRoot);
            if (nr == r) continue;
            const std::uint32_t cv = rootToCluster[nr];
            if (cv == UINT32_MAX || !alive[cv] || cu == cv) continue;
            if (LenSq(outPos[cu] - outPos[cv]) > maxOutputEdgeSq) continue;
            gAdj[cu].push_back(cv);
            gAdj[cv].push_back(cu);
        }
    }

    for (auto& nb : gAdj) {
        std::sort(nb.begin(), nb.end());
        nb.erase(std::unique(nb.begin(), nb.end()), nb.end());
    }

    // Prune degree-0 / degree-1 dead twigs iteratively
    std::vector<std::uint32_t> deg(clusters.size(), 0u);
    std::vector<std::uint32_t> twigQueue;
    for (std::size_t i = 0u; i < clusters.size(); ++i) {
        deg[i] = static_cast<std::uint32_t>(gAdj[i].size());
        if (alive[i] && deg[i] <= 1u) twigQueue.push_back(static_cast<std::uint32_t>(i));
    }
    while (!twigQueue.empty()) {
        const std::uint32_t u = twigQueue.back();
        twigQueue.pop_back();
        if (!alive[u]) continue;
        alive[u] = 0u;
        for (std::uint32_t v : gAdj[u]) {
            if (alive[v] && deg[v] > 0u && --deg[v] <= 1u) {
                twigQueue.push_back(v);
            }
        }
    }
    for (std::size_t i = 0u; i < clusters.size(); ++i) {
        if (!alive[i]) {
            gAdj[i].clear();
            continue;
        }
        gAdj[i].erase(std::remove_if(gAdj[i].begin(), gAdj[i].end(),
                                     [&](std::uint32_t v) { return !alive[v]; }),
                      gAdj[i].end());
    }

    // Edge-local tightest-left-turn face extraction in prioritized length phases
    std::unordered_set<std::uint64_t> usedHalfEdges;
    usedHalfEdges.reserve(clusters.size() * 6u);
    std::unordered_set<FaceKey, FaceKeyHash> seenFaces;
    seenFaces.reserve(clusters.size() * 2u);

    std::vector<std::vector<std::uint32_t>> rawPolys;
    rawPolys.reserve(clusters.size() * 2u);
    std::vector<std::uint32_t> loop;
    loop.reserve(8u);

    std::size_t accVert = 0u, accPv = 0u, accBvh = 0u, accAlign = 0u, hbox = 0u;
    auto acceptLoop = [&](const std::vector<std::uint32_t>& candidate,
                          float minNormalDot,
                          float maxCentroidSurfaceDistSq) -> bool {
        const std::size_t k = candidate.size();
        if (k < 3u || k > 8u) return false;
        Vec3 polyNorm{};
        Vec3 avgVertNorm{};
        Vec3 polyCentroid{};
        const Vec3 p0 = outPos[candidate[0]];
        for (std::size_t r = 0u; r < k; ++r) {
            polyCentroid = polyCentroid + outPos[candidate[r]];
            avgVertNorm = avgVertNorm + outNorm[candidate[r]];
            if (r >= 1u && r + 1u < k) {
                polyNorm = polyNorm + Cross(outPos[candidate[r]] - p0, outPos[candidate[r + 1u]] - p0);
            }
        }
        const float pn2 = LenSq(polyNorm);
        if (!std::isfinite(pn2) || pn2 < 1.0e-14f) return false;
        const Vec3 polyNormUnit = Normalize(polyNorm);
        const Vec3 avgVertNormUnit = Normalize(avgVertNorm);
        const float vertAlign = Dot(polyNormUnit, avgVertNormUnit);
        const float minBaseVertAlign = isDirtyFragmentedMesh ? 0.05f : (strictThinWall ? 0.25f : 0.12f);
        if (vertAlign <= minBaseVertAlign) { ++accVert; return false; }

        if (!isDirtyFragmentedMesh) {
            // Reject inverted polygons where any vertex normal points strongly opposite to polyNormUnit
            for (std::size_t r = 0u; r < k; ++r) {
                if (Dot(polyNormUnit, outNorm[candidate[r]]) < -0.35f) {
                    ++accPv;
                    return false;
                }
            }
        }

        polyCentroid = polyCentroid * (1.0f / static_cast<float>(k));
        Vec3 surfPt{}, surfNorm{};
        float surfAlign = 0.0f;
        if (isDirtyFragmentedMesh) {
            surfPt = bvh.ClosestPointWithNormal(polyCentroid, surfNorm);
            if (LenSq(surfPt - polyCentroid) > maxCentroidSurfaceDistSq) {
                ++accBvh;
                return false;
            }
            surfAlign = std::abs(Dot(polyNormUnit, surfNorm));
        } else if (!strictThinWall) {
            if (!bvh.ClosestPointNormalAware(
                    polyCentroid, polyNormUnit, 0.15f, maxCentroidSurfaceDistSq, surfPt, surfNorm)) {
                ++accBvh;
                return false;
            }
            surfAlign = Dot(polyNormUnit, surfNorm);
        } else {
            surfPt = bvh.ClosestPointWithNormal(polyCentroid, surfNorm);
            if (LenSq(surfPt - polyCentroid) > maxCentroidSurfaceDistSq) {
                ++accBvh;
                return false;
            }
            surfAlign = Dot(polyNormUnit, surfNorm);
            if (surfAlign <= 0.05f) {
                ++accBvh;
                return false;
            }
            auto checkTriNearestOutward = [&](const Vec3& ta, const Vec3& tb, const Vec3& tc) -> bool {
                const Vec3 cr = Cross(tb - ta, tc - ta);
                if (LenSq(cr) < 1.0e-14f) return false;
                const Vec3 tn = Normalize(cr);
                if (Dot(tn, polyNormUnit) <= 0.05f) return false;
                Vec3 sn{};
                bvh.ClosestPointWithNormal((ta + tb + tc) * (1.0f / 3.0f), sn);
                return Dot(tn, sn) > 0.0f;
            };
            if (k == 4u) {
                const Vec3& q0 = outPos[candidate[0]];
                const Vec3& q1 = outPos[candidate[1]];
                const Vec3& q2 = outPos[candidate[2]];
                const Vec3& q3 = outPos[candidate[3]];
                const float d02 = std::min(
                    Dot(Normalize(Cross(q1 - q0, q2 - q0)), polyNormUnit),
                    Dot(Normalize(Cross(q2 - q0, q3 - q0)), polyNormUnit));
                const float d13 = std::min(
                    Dot(Normalize(Cross(q2 - q1, q3 - q1)), polyNormUnit),
                    Dot(Normalize(Cross(q3 - q1, q0 - q1)), polyNormUnit));
                const bool ok4 = (d13 > d02)
                    ? (checkTriNearestOutward(q1, q2, q3) && checkTriNearestOutward(q1, q3, q0))
                    : (checkTriNearestOutward(q0, q1, q2) && checkTriNearestOutward(q0, q2, q3));
                if (!ok4) {
                    ++accBvh;
                    return false;
                }
            } else if (k == 5u) {
                bool ok5 = false;
                for (std::size_t r = 0u; r < 5u; ++r) {
                    const Vec3& pa = outPos[candidate[r]];
                    const Vec3& pb = outPos[candidate[(r + 1u) % 5u]];
                    const Vec3& pc = outPos[candidate[(r + 2u) % 5u]];
                    const Vec3& pd = outPos[candidate[(r + 3u) % 5u]];
                    const Vec3& pe = outPos[candidate[(r + 4u) % 5u]];
                    if (!checkTriNearestOutward(pa, pb, pc)) continue;
                    const float qdAD = std::min(
                        Dot(Normalize(Cross(pc - pa, pd - pa)), polyNormUnit),
                        Dot(Normalize(Cross(pd - pa, pe - pa)), polyNormUnit));
                    const float qdCE = std::min(
                        Dot(Normalize(Cross(pd - pc, pe - pc)), polyNormUnit),
                        Dot(Normalize(Cross(pe - pc, pa - pc)), polyNormUnit));
                    if (std::max(qdAD, qdCE) <= 0.05f) continue;
                    const bool qOk = (qdCE > qdAD)
                        ? (checkTriNearestOutward(pc, pd, pe) && checkTriNearestOutward(pc, pe, pa))
                        : (checkTriNearestOutward(pa, pc, pd) && checkTriNearestOutward(pa, pd, pe));
                    if (qOk) {
                        ok5 = true;
                        break;
                    }
                }
                if (!ok5) {
                    ++accBvh;
                    return false;
                }
            }
        }
        if (vertAlign <= minNormalDot && surfAlign <= 0.35f) {
            ++accAlign;
            return false;
        }

        for (std::size_t r = 0u; r < k; ++r) {
            if (usedHalfEdges.count(PackDirected(candidate[r], candidate[(r + 1u) % k]))) {
                return false;
            }
        }
        const FaceKey fk = MakeCanonicalFaceKey(candidate);
        if (!seenFaces.insert(fk).second) return false;

        for (std::size_t r = 0u; r < k; ++r) {
            usedHalfEdges.insert(PackDirected(candidate[r], candidate[(r + 1u) % k]));
        }
        return true;
    };

    const std::array<std::size_t, 2> phases = (S == 6)
        ? std::array<std::size_t, 2>{3u, 4u}
        : std::array<std::size_t, 2>{4u, 5u};
    const float regDistFactor = isDirtyFragmentedMesh ? 1.35f : (strictThinWall ? 0.85f : 1.15f);
    const float maxRegularCentroidDistSq = (regDistFactor * rho) * (regDistFactor * rho);

    const std::uint32_t origClusterCount = static_cast<std::uint32_t>(clusters.size());
    for (const std::size_t maxLoopLen : phases) {
        for (std::uint32_t u = 0u; u < origClusterCount; ++u) {
            if (!alive[u]) continue;
            for (std::uint32_t v : gAdj[u]) {
                if (usedHalfEdges.count(PackDirected(u, v))) continue;

                loop.clear();
                loop.push_back(u);
                std::uint32_t prev = u;
                std::uint32_t cur = v;
                bool closed = false;

                for (std::size_t step = 0u; step < maxLoopLen; ++step) {
                    if (cur == u) {
                        closed = (loop.size() >= 3u);
                        break;
                    }
                    if (std::find(loop.begin(), loop.end(), cur) != loop.end()) break;
                    loop.push_back(cur);

                    const std::uint32_t nxt = PickTightestLeftTurn(
                        prev, cur, gAdj[cur], outPos, outNorm, usedHalfEdges);
                    if (nxt == UINT32_MAX) break;
                    prev = cur;
                    cur = nxt;
                }

                if (!closed || loop.size() < 3u || loop.size() > maxLoopLen) continue;
                if (acceptLoop(loop, 0.25f, maxRegularCentroidDistSq)) {
                    rawPolys.push_back(loop);
                }
            }
        }
    }

    // Small interior hole closing pass (3..8 edges whose reverse half-edges already belong to faces)
    const float maxHoleEdgeSq = (2.2f * rho) * (2.2f * rho);
    const float holeDistFactor = isDirtyFragmentedMesh ? 1.15f : (strictThinWall ? 0.75f : 0.95f);
    const float maxHoleCentroidDistSq = (holeDistFactor * rho) * (holeDistFactor * rho);
    std::vector<std::uint32_t> boundaryCands;
    for (std::uint32_t u = 0u; u < origClusterCount; ++u) {
        if (!alive[u]) continue;
        for (std::uint32_t v : gAdj[u]) {
            if (usedHalfEdges.count(PackDirected(u, v))) continue;
            if (!usedHalfEdges.count(PackDirected(v, u))) continue;

            loop.clear();
            loop.push_back(u);
            std::uint32_t prev = u;
            std::uint32_t cur = v;
            bool closed = false;

            for (std::size_t step = 0u; step < 8u; ++step) {
                if (cur == u) {
                    closed = (loop.size() >= 3u);
                    break;
                }
                if (std::find(loop.begin(), loop.end(), cur) != loop.end()) break;
                loop.push_back(cur);

                // Collect all boundary continuation candidates and pick by tightest left turn
                boundaryCands.clear();
                for (std::uint32_t w : gAdj[cur]) {
                    if (w == prev) continue;
                    if (!usedHalfEdges.count(PackDirected(cur, w)) &&
                        usedHalfEdges.count(PackDirected(w, cur))) {
                        boundaryCands.push_back(w);
                    }
                }
                const std::uint32_t nxt = !boundaryCands.empty()
                    ? PickTightestLeftTurn(prev, cur, boundaryCands, outPos, outNorm, usedHalfEdges)
                    : PickTightestLeftTurn(prev, cur, gAdj[cur], outPos, outNorm, usedHalfEdges);
                if (nxt == UINT32_MAX || LenSq(outPos[nxt] - outPos[cur]) > maxHoleEdgeSq) break;
                prev = cur;
                cur = nxt;
            }

            if (!closed || loop.size() < 3u || loop.size() > 8u) continue;
            Aabb holeBox{};
            for (std::uint32_t vi : loop) holeBox.Grow(outPos[vi]);
            const Vec3 he = holeBox.mx - holeBox.mn;
            if (std::max({he.x, he.y, he.z}) > 3.0f * rho) { ++hbox; continue; }

            Vec3 fanCentroid{};
            Vec3 fanAvgN{};
            bool fanReady = (loop.size() <= 5u);
            if (!fanReady) {
                Vec3 polyNorm{};
                const Vec3& p0 = outPos[loop[0]];
                for (std::size_t r = 0u; r < loop.size(); ++r) {
                    fanCentroid = fanCentroid + outPos[loop[r]];
                    fanAvgN = fanAvgN + outNorm[loop[r]];
                    if (r >= 1u && r + 1u < loop.size()) {
                        polyNorm = polyNorm + Cross(outPos[loop[r]] - p0, outPos[loop[r + 1u]] - p0);
                    }
                }
                const float pn2 = LenSq(polyNorm);
                if (!std::isfinite(pn2) || pn2 < 1.0e-14f) continue;
                const Vec3 polyNormUnit = Normalize(polyNorm);
                fanCentroid = fanCentroid * (1.0f / static_cast<float>(loop.size()));
                if (strictThinWall) {
                    Vec3 surfPt{}, surfNorm{};
                    const float cSnapDistSq = (0.50f * rho) * (0.50f * rho);
                    if (bvh.ClosestPointNormalAware(fanCentroid, Normalize(fanAvgN), 0.25f, cSnapDistSq, surfPt, surfNorm)) {
                        fanCentroid = surfPt;
                    }
                }
                fanReady = true;
                for (std::size_t r = 0u; r < loop.size(); ++r) {
                    const Vec3& pa = outPos[loop[r]];
                    const Vec3& pb = outPos[loop[(r + 1u) % loop.size()]];
                    const Vec3 triCr = Cross(pb - pa, fanCentroid - pa);
                    if (LenSq(triCr) < 1.0e-14f) {
                        fanReady = false;
                        break;
                    }
                    const Vec3 triN = Normalize(triCr);
                    if (Dot(triN, polyNormUnit) <= 0.05f) {
                        fanReady = false;
                        break;
                    }
                    if (strictThinWall) {
                        Vec3 sn{};
                        bvh.ClosestPointWithNormal((pa + pb + fanCentroid) * (1.0f / 3.0f), sn);
                        if (Dot(triN, sn) < 0.0f) {
                            fanReady = false;
                            break;
                        }
                    }
                }
                if (!fanReady) continue;
            }

            if (!acceptLoop(loop, 0.30f, maxHoleCentroidDistSq)) continue;

            if (loop.size() <= 5u) {
                rawPolys.push_back(loop);
            } else {
                // Split 6..8-gon hole cleanly using a hole centroid vertex so no new chord
                // ever collides with an existing edge in the mesh!
                const std::uint32_t cIdx = static_cast<std::uint32_t>(outPos.size());
                outPos.push_back(fanCentroid);
                outNorm.push_back(Normalize(fanAvgN));
                isSymCluster.push_back(0u);
                isBorderCluster.push_back(0u);
                for (std::size_t r = 0u; r < loop.size(); ++r) {
                    rawPolys.push_back({loop[r], loop[(r + 1u) % loop.size()], cIdx});
                }
            }
        }
    }

    // Post-phase open-boundary & rim-crest zipper pass (bridge thin-wall front/back/crest gaps)
    std::size_t rimWavesAdded = 0u, rimRingsAdded = 0u, rimRemOpen = 0u, rimNoCycle = 0u, rimLifted = 0u;
    std::size_t rimRejBox = 0u, rimRejVert = 0u, rimRejSubTri = 0u, rimRejAlign = 0u;
    {
        std::vector<std::uint8_t> usedInAnyFace(origClusterCount, 0u);
        std::vector<std::uint8_t> onOpenBoundary(origClusterCount, 0u);
        for (const std::uint64_t key : usedHalfEdges) {
            const std::uint32_t a = static_cast<std::uint32_t>(key >> 32u);
            const std::uint32_t b = static_cast<std::uint32_t>(key & 0xFFFFFFFFu);
            if (a < origClusterCount) usedInAnyFace[a] = 1u;
            if (b < origClusterCount) usedInAnyFace[b] = 1u;
            if (!usedHalfEdges.count(PackDirected(b, a))) {
                if (a < origClusterCount) onOpenBoundary[a] = 1u;
                if (b < origClusterCount) onOpenBoundary[b] = 1u;
            }
        }

        std::vector<std::uint8_t> eligibleForRim(origClusterCount, 0u);
        for (std::uint32_t c = 0u; c < origClusterCount; ++c) {
            if (onOpenBoundary[c] != 0u || usedInAnyFace[c] == 0u) {
                eligibleForRim[c] = 1u;
            }
        }

        const float maxRimEdgeSq = (2.5f * rho) * (2.5f * rho);
        std::vector<std::vector<std::uint32_t>> rimAdj(origClusterCount);
        auto addRimEdge = [&](std::uint32_t cu, std::uint32_t cv) {
            if (cu >= origClusterCount || cv >= origClusterCount || cu == cv) return;
            if (!eligibleForRim[cu] || !eligibleForRim[cv]) return;
            if (LenSq(outPos[cu] - outPos[cv]) > maxRimEdgeSq) return;
            rimAdj[cu].push_back(cv);
            rimAdj[cv].push_back(cu);
        };

        for (const std::uint64_t key : usedHalfEdges) {
            const std::uint32_t a = static_cast<std::uint32_t>(key >> 32u);
            const std::uint32_t b = static_cast<std::uint32_t>(key & 0xFFFFFFFFu);
            if (a < origClusterCount && b < origClusterCount && a != b &&
                !usedHalfEdges.count(PackDirected(b, a))) {
                rimAdj[a].push_back(b);
                rimAdj[b].push_back(a);
            }
        }
        for (std::uint32_t i = 0u; i < n; ++i) {
            const std::uint32_t cu = rootToCluster[dsu.Find(i)];
            if (cu >= origClusterCount || !eligibleForRim[cu]) continue;
            for (std::uint32_t e = finest.adjOffsets[i]; e < finest.adjOffsets[i + 1u]; ++e) {
                const std::uint32_t j = finest.adjNeighbors[e];
                if (i >= j) continue;
                const std::uint32_t cv = rootToCluster[dsu.Find(j)];
                addRimEdge(cu, cv);
            }
        }
        for (auto& nb : rimAdj) {
            std::sort(nb.begin(), nb.end());
            nb.erase(std::unique(nb.begin(), nb.end()), nb.end());
        }

        auto checkSubTri = [&](const Vec3& pA,
                               const Vec3& pB,
                               const Vec3& pC,
                               const Vec3& polyNormUnit,
                               float& outAlignSum,
                               std::size_t& outTriCount) -> bool {
            const Vec3 cr = Cross(pB - pA, pC - pA);
            if (LenSq(cr) < 1.0e-14f) return false;
            const Vec3 triN = Normalize(cr);
            if (Dot(triN, polyNormUnit) <= 0.05f) return false;
            if constexpr (S == 6) {
                const Vec3 eAB = Normalize(pB - pA);
                const Vec3 eAC = Normalize(pC - pA);
                const Vec3 eBC = Normalize(pC - pB);
                if (std::max({Dot(eAB, eAC), -Dot(eAB, eBC), Dot(eAC, eBC)}) > 0.985f) {
                    return false;
                }
            }
            const Vec3 triCen = (pA + pB + pC) * (1.0f / 3.0f);
            Vec3 surfNorm{};
            float align = 0.0f;
            if (isDirtyFragmentedMesh) {
                const Vec3 surfPt = bvh.ClosestPointWithNormal(triCen, surfNorm);
                if (LenSq(surfPt - triCen) > maxHoleCentroidDistSq) return false;
                align = std::abs(Dot(triN, surfNorm));
                if (align < 0.25f) return false;
            } else if (!strictThinWall) {
                Vec3 surfPt{};
                if (!bvh.ClosestPointNormalAware(
                        triCen, triN, 0.15f, maxHoleCentroidDistSq, surfPt, surfNorm)) {
                    return false;
                }
                align = Dot(triN, surfNorm);
            } else {
                const Vec3 surfPt = bvh.ClosestPointWithNormal(triCen, surfNorm);
                if (LenSq(surfPt - triCen) > maxHoleCentroidDistSq) return false;
                align = Dot(triN, surfNorm);
                if (align <= 0.02f) return false;
            }
            outAlignSum += align;
            ++outTriCount;
            return true;
        };

        auto evalRimLoop = [&](const std::vector<std::uint32_t>& cand,
                               float& outScore,
                               bool& outUseApexLift,
                               Vec3& outApexPos) -> bool {
            outUseApexLift = false;
            outApexPos = Vec3{};
            const std::size_t k = cand.size();
            if (k < 3u || k > 8u) return false;
            for (std::size_t r = 0u; r < k; ++r) {
                if (usedHalfEdges.count(PackDirected(cand[r], cand[(r + 1u) % k]))) return false;
            }
            if (seenFaces.count(MakeCanonicalFaceKey(cand))) return false;

            std::size_t matchedBoundaryEdges = 0u;
            for (std::size_t r = 0u; r < k; ++r) {
                if (usedHalfEdges.count(PackDirected(cand[(r + 1u) % k], cand[r]))) {
                    ++matchedBoundaryEdges;
                }
            }
            if (strictThinWall && matchedBoundaryEdges * 2u < k) {
                return false;
            }

            const Vec3 p0 = outPos[cand[0]];
            Vec3 polyNorm{};
            Vec3 avgVertNorm{};
            Vec3 polyCentroid{};
            Aabb holeBox{};
            float perim = 0.0f;
            for (std::size_t r = 0u; r < k; ++r) {
                const std::uint32_t a = cand[r];
                const std::uint32_t b = cand[(r + 1u) % k];
                polyCentroid = polyCentroid + outPos[a];
                avgVertNorm = avgVertNorm + outNorm[a];
                holeBox.Grow(outPos[a]);
                perim += Len(outPos[b] - outPos[a]);
                if (r >= 1u && r + 1u < k) {
                    polyNorm = polyNorm + Cross(outPos[cand[r]] - p0, outPos[cand[r + 1u]] - p0);
                }
            }
            const float pn2 = LenSq(polyNorm);
            if (!std::isfinite(pn2) || pn2 < 1.0e-14f) { ++rimRejBox; return false; }
            const Vec3 he = holeBox.mx - holeBox.mn;
            if (std::max({he.x, he.y, he.z}) > 3.0f * rho) { ++rimRejBox; return false; }

            const Vec3 polyNormUnit = Normalize(polyNorm);
            const float normCoherence = Len(avgVertNorm) / static_cast<float>(k);
            const float vertAlign = Dot(polyNormUnit, Normalize(avgVertNorm));
            if (isDirtyFragmentedMesh) {
                if (vertAlign <= 0.05f) { ++rimRejVert; return false; }
            } else if (normCoherence >= 0.65f && vertAlign <= 0.05f) {
                ++rimRejVert;
                return false;
            }

            polyCentroid = polyCentroid * (1.0f / static_cast<float>(k));
            outApexPos = polyCentroid;
            float alignSum = 0.0f;
            std::size_t triCountCheck = 0u;
            bool flatOk = true;

            if (k == 3u) {
                if (!checkSubTri(outPos[cand[0]], outPos[cand[1]], outPos[cand[2]], polyNormUnit, alignSum, triCountCheck)) {
                    flatOk = false;
                }
            } else if (k == 4u) {
                const Vec3& q0 = outPos[cand[0]];
                const Vec3& q1 = outPos[cand[1]];
                const Vec3& q2 = outPos[cand[2]];
                const Vec3& q3 = outPos[cand[3]];
                const float diag02 = std::min(
                    Dot(Normalize(Cross(q1 - q0, q2 - q0)), polyNormUnit),
                    Dot(Normalize(Cross(q2 - q0, q3 - q0)), polyNormUnit));
                const float diag13 = std::min(
                    Dot(Normalize(Cross(q2 - q1, q3 - q1)), polyNormUnit),
                    Dot(Normalize(Cross(q3 - q1, q0 - q1)), polyNormUnit));
                if (std::max(diag02, diag13) <= 0.05f) {
                    flatOk = false;
                } else if (diag13 > diag02) {
                    if (!checkSubTri(q1, q2, q3, polyNormUnit, alignSum, triCountCheck) ||
                        !checkSubTri(q1, q3, q0, polyNormUnit, alignSum, triCountCheck)) {
                        flatOk = false;
                    }
                } else {
                    if (!checkSubTri(q0, q1, q2, polyNormUnit, alignSum, triCountCheck) ||
                        !checkSubTri(q0, q2, q3, polyNormUnit, alignSum, triCountCheck)) {
                        flatOk = false;
                    }
                }
            } else if (k == 5u && S != 6) {
                bool ok5 = false;
                for (std::size_t r = 0u; r < 5u; ++r) {
                    const Vec3& pa = outPos[cand[r]];
                    const Vec3& pb = outPos[cand[(r + 1u) % 5u]];
                    const Vec3& pc = outPos[cand[(r + 2u) % 5u]];
                    const Vec3& pd = outPos[cand[(r + 3u) % 5u]];
                    const Vec3& pe = outPos[cand[(r + 4u) % 5u]];
                    float dSum = 0.0f;
                    std::size_t dCnt = 0u;
                    if (!checkSubTri(pa, pb, pc, polyNormUnit, dSum, dCnt)) continue;
                    const float qdAD = std::min(
                        Dot(Normalize(Cross(pc - pa, pd - pa)), polyNormUnit),
                        Dot(Normalize(Cross(pd - pa, pe - pa)), polyNormUnit));
                    const float qdCE = std::min(
                        Dot(Normalize(Cross(pd - pc, pe - pc)), polyNormUnit),
                        Dot(Normalize(Cross(pe - pc, pa - pc)), polyNormUnit));
                    if (std::max(qdAD, qdCE) <= 0.05f) continue;
                    const bool qOk = (qdCE > qdAD)
                        ? (checkSubTri(pc, pd, pe, polyNormUnit, dSum, dCnt) &&
                           checkSubTri(pc, pe, pa, polyNormUnit, dSum, dCnt))
                        : (checkSubTri(pa, pc, pd, polyNormUnit, dSum, dCnt) &&
                           checkSubTri(pa, pd, pe, polyNormUnit, dSum, dCnt));
                    if (qOk) {
                        alignSum = dSum;
                        triCountCheck = dCnt;
                        ok5 = true;
                        break;
                    }
                }
                if (!ok5) {
                    alignSum = 0.0f;
                    triCountCheck = 0u;
                    bool fanOk = true;
                    for (std::size_t r = 0u; r < 5u; ++r) {
                        if (!checkSubTri(outPos[cand[r]], outPos[cand[(r + 1u) % 5u]], polyCentroid,
                                         polyNormUnit, alignSum, triCountCheck)) {
                            fanOk = false;
                            break;
                        }
                    }
                    if (!fanOk) flatOk = false;
                }
            } else {
                for (std::size_t r = 0u; r < k; ++r) {
                    if (!checkSubTri(outPos[cand[r]], outPos[cand[(r + 1u) % k]], polyCentroid,
                                     polyNormUnit, alignSum, triCountCheck)) {
                        flatOk = false;
                        break;
                    }
                }
            }

            if (!flatOk && strictThinWall && normCoherence < 0.65f) {
                Vec3 apexPt{}, apexNorm{};
                if (bvh.ClosestPointNormalAware(
                        polyCentroid, polyNormUnit, 0.35f, maxHoleCentroidDistSq, apexPt, apexNorm)) {
                    float liftAlignSum = 0.0f;
                    std::size_t liftTriCount = 0u;
                    bool liftOk = true;
                    for (std::size_t r = 0u; r < k; ++r) {
                        if (!checkSubTri(outPos[cand[r]], outPos[cand[(r + 1u) % k]], apexPt,
                                         polyNormUnit, liftAlignSum, liftTriCount)) {
                            liftOk = false;
                            break;
                        }
                    }
                    if (liftOk && liftTriCount == k) {
                        flatOk = true;
                        outUseApexLift = true;
                        outApexPos = apexPt;
                        alignSum = liftAlignSum;
                        triCountCheck = liftTriCount;
                    }
                }
            }

            if (!flatOk || triCountCheck == 0u) { ++rimRejSubTri; return false; }
            const float avgSurfAlign = alignSum / static_cast<float>(triCountCheck);
            const float minSurfAlign = strictThinWall
                ? ((normCoherence < 0.35f) ? 0.15f : 0.20f)
                : ((normCoherence < 0.35f) ? 0.35f : 0.25f);
            if (avgSurfAlign < minSurfAlign) { ++rimRejAlign; return false; }

            outScore = static_cast<float>(matchedBoundaryEdges) * 2.0f +
                       avgSurfAlign * 1.5f -
                       (perim / (static_cast<float>(k) * rho));
            return true;
        };

        auto commitRimPoly = [&](const std::vector<std::uint32_t>& polyToCommit,
                                 bool useApexLift,
                                 const Vec3& apexPos) {
            const std::size_t k = polyToCommit.size();
            for (std::size_t r = 0u; r < k; ++r) {
                usedHalfEdges.insert(PackDirected(polyToCommit[r], polyToCommit[(r + 1u) % k]));
            }
            seenFaces.insert(MakeCanonicalFaceKey(polyToCommit));
            if (useApexLift) ++rimLifted;
            if (!useApexLift && (k <= 4u || (S != 6 && k == 5u))) {
                rawPolys.push_back(polyToCommit);
            } else {
                const std::uint32_t cIdx = static_cast<std::uint32_t>(outPos.size());
                Vec3 centerPos{};
                Vec3 avgN{};
                for (std::uint32_t vi : polyToCommit) {
                    centerPos = centerPos + outPos[vi];
                    avgN = avgN + outNorm[vi];
                }
                const Vec3 avgNUnit = Normalize(avgN);
                if (useApexLift) {
                    centerPos = apexPos;
                } else {
                    centerPos = centerPos * (1.0f / static_cast<float>(k));
                    if (strictThinWall) {
                        Vec3 surfPt{}, surfNorm{};
                        const float cSnapDistSq = (0.50f * rho) * (0.50f * rho);
                        if (bvh.ClosestPointNormalAware(centerPos, avgNUnit, 0.25f, cSnapDistSq, surfPt, surfNorm)) {
                            bool fanOk = true;
                            for (std::size_t r = 0u; r < k; ++r) {
                                const Vec3& pa = outPos[polyToCommit[r]];
                                const Vec3& pb = outPos[polyToCommit[(r + 1u) % k]];
                                const Vec3 cr = Cross(pb - pa, surfPt - pa);
                                if (LenSq(cr) < 1.0e-14f) {
                                    fanOk = false;
                                    break;
                                }
                                Vec3 sn{};
                                bvh.ClosestPointWithNormal((pa + pb + surfPt) * (1.0f / 3.0f), sn);
                                if (Dot(Normalize(cr), sn) < 0.0f) {
                                    fanOk = false;
                                    break;
                                }
                            }
                            if (fanOk) centerPos = surfPt;
                        }
                    }
                }
                outPos.push_back(centerPos);
                outNorm.push_back(avgNUnit);
                isSymCluster.push_back(0u);
                isBorderCluster.push_back(useApexLift ? 1u : 0u);
                for (std::size_t r = 0u; r < k; ++r) {
                    rawPolys.push_back({polyToCommit[r], polyToCommit[(r + 1u) % k], cIdx});
                }
            }
        };

        const std::vector<std::size_t> rimLens = (S == 6)
            ? std::vector<std::size_t>{3u, 4u}
            : std::vector<std::size_t>{4u, 3u, 5u, 6u};
        std::vector<std::pair<std::uint32_t, std::uint32_t>> openEdges;
        std::vector<std::uint32_t> dfsPath;
        dfsPath.reserve(6u);
        std::vector<std::uint32_t> bestLoop;
        std::vector<std::uint32_t> candLoop;
        candLoop.reserve(6u);
        std::vector<int> vertTouchWave(origClusterCount, 0);
        int curWave = 0;

        auto runZipperWaves = [&](int numWaves) {
            for (int w = 0; w < numWaves; ++w) {
                std::size_t addedThisWave = 0u;
                for (const std::size_t targetLen : rimLens) {
                    openEdges.clear();
                    for (const std::uint64_t key : usedHalfEdges) {
                        const std::uint32_t v = static_cast<std::uint32_t>(key >> 32u);
                        const std::uint32_t u = static_cast<std::uint32_t>(key & 0xFFFFFFFFu);
                        if (u < origClusterCount && v < origClusterCount && u != v &&
                            !usedHalfEdges.count(PackDirected(u, v))) {
                            openEdges.emplace_back(u, v);
                        }
                    }
                    std::sort(openEdges.begin(), openEdges.end());
                    openEdges.erase(std::unique(openEdges.begin(), openEdges.end()), openEdges.end());

                    for (const auto& oe : openEdges) {
                        const std::uint32_t u = oe.first;
                        const std::uint32_t v = oe.second;
                        if (curWave > 0 && vertTouchWave[u] < curWave && vertTouchWave[v] < curWave) {
                            continue;
                        }
                        if (usedHalfEdges.count(PackDirected(u, v))) continue;

                        bestLoop.clear();
                        float bestScore = -FLT_MAX;
                        bool bestApexLift = false;
                        Vec3 bestApexPos{};
                        std::size_t evalBudget = 48u;

                        if (targetLen == 3u) {
                            for (std::uint32_t nw : rimAdj[v]) {
                                if (evalBudget == 0u) break;
                                if (nw == u || nw == v) continue;
                                if (usedHalfEdges.count(PackDirected(v, nw)) ||
                                    usedHalfEdges.count(PackDirected(nw, u))) {
                                    continue;
                                }
                                if (!std::binary_search(rimAdj[u].begin(), rimAdj[u].end(), nw)) continue;
                                --evalBudget;
                                candLoop = {u, v, nw};
                                float score = -FLT_MAX;
                                bool useLift = false;
                                Vec3 apexPos{};
                                if (evalRimLoop(candLoop, score, useLift, apexPos) && score > bestScore) {
                                    bestScore = score;
                                    bestLoop = candLoop;
                                    bestApexLift = useLift;
                                    bestApexPos = apexPos;
                                }
                            }
                        } else if (targetLen == 4u) {
                            for (std::uint32_t w1 : rimAdj[v]) {
                                if (evalBudget == 0u) break;
                                if (w1 == u || w1 == v || usedHalfEdges.count(PackDirected(v, w1))) continue;
                                for (std::uint32_t w2 : rimAdj[w1]) {
                                    if (evalBudget == 0u) break;
                                    if (w2 == u || w2 == v || w2 == w1) continue;
                                    if (usedHalfEdges.count(PackDirected(w1, w2)) ||
                                        usedHalfEdges.count(PackDirected(w2, u))) {
                                        continue;
                                    }
                                    if (!std::binary_search(rimAdj[u].begin(), rimAdj[u].end(), w2)) continue;
                                    --evalBudget;
                                    candLoop = {u, v, w1, w2};
                                    float score = -FLT_MAX;
                                    bool useLift = false;
                                    Vec3 apexPos{};
                                    if (evalRimLoop(candLoop, score, useLift, apexPos) && score > bestScore) {
                                        bestScore = score;
                                        bestLoop = candLoop;
                                        bestApexLift = useLift;
                                        bestApexPos = apexPos;
                                    }
                                }
                            }
                        } else {
                            dfsPath.clear();
                            dfsPath.push_back(u);
                            dfsPath.push_back(v);
                            auto searchCycle = [&](auto& self) -> void {
                                if (evalBudget == 0u) return;
                                const std::uint32_t cur = dfsPath.back();
                                if (dfsPath.size() + 1u == targetLen) {
                                    for (std::uint32_t nxt : rimAdj[cur]) {
                                        if (evalBudget == 0u) break;
                                        if (nxt == u ||
                                            std::find(dfsPath.begin(), dfsPath.end(), nxt) != dfsPath.end()) {
                                            continue;
                                        }
                                        if (usedHalfEdges.count(PackDirected(cur, nxt)) ||
                                            usedHalfEdges.count(PackDirected(nxt, u))) {
                                            continue;
                                        }
                                        if (!std::binary_search(rimAdj[u].begin(), rimAdj[u].end(), nxt)) {
                                            continue;
                                        }
                                        --evalBudget;
                                        dfsPath.push_back(nxt);
                                        float score = -FLT_MAX;
                                        bool useLift = false;
                                        Vec3 apexPos{};
                                        if (evalRimLoop(dfsPath, score, useLift, apexPos) && score > bestScore) {
                                            bestScore = score;
                                            bestLoop = dfsPath;
                                            bestApexLift = useLift;
                                            bestApexPos = apexPos;
                                        }
                                        dfsPath.pop_back();
                                    }
                                    return;
                                }
                                for (std::uint32_t nxt : rimAdj[cur]) {
                                    if (evalBudget == 0u) break;
                                    if (nxt == u ||
                                        std::find(dfsPath.begin(), dfsPath.end(), nxt) != dfsPath.end()) {
                                        continue;
                                    }
                                    if (usedHalfEdges.count(PackDirected(cur, nxt))) continue;
                                    dfsPath.push_back(nxt);
                                    self(self);
                                    dfsPath.pop_back();
                                }
                            };
                            searchCycle(searchCycle);
                        }

                        if (!bestLoop.empty()) {
                            commitRimPoly(bestLoop, bestApexLift, bestApexPos);
                            for (std::uint32_t vi : bestLoop) {
                                if (vi < origClusterCount) vertTouchWave[vi] = curWave + 1;
                            }
                            ++addedThisWave;
                            ++rimWavesAdded;
                        } else if (evalBudget == 48u) {
                            ++rimNoCycle;
                        }
                    }
                }
                ++curWave;
                if (addedThisWave == 0u) break;
            }
        };

        runZipperWaves(4);

        // Pure Open-Boundary Ring Closer (length 3..8 loops strictly along remaining open edges)
        std::vector<std::vector<std::uint32_t>> openOut(origClusterCount);
        std::vector<std::uint32_t> openCands;
        for (int ringPass = 0; ringPass < 3; ++ringPass) {
            for (auto& nb : openOut) nb.clear();
            openEdges.clear();
            for (const std::uint64_t key : usedHalfEdges) {
                const std::uint32_t v = static_cast<std::uint32_t>(key >> 32u);
                const std::uint32_t u = static_cast<std::uint32_t>(key & 0xFFFFFFFFu);
                if (u < origClusterCount && v < origClusterCount && u != v &&
                    !usedHalfEdges.count(PackDirected(u, v))) {
                    openOut[u].push_back(v);
                    openEdges.emplace_back(u, v);
                }
            }
            std::sort(openEdges.begin(), openEdges.end());
            openEdges.erase(std::unique(openEdges.begin(), openEdges.end()), openEdges.end());

            std::size_t addedThisRingPass = 0u;
            for (const auto& oe : openEdges) {
                const std::uint32_t u = oe.first;
                const std::uint32_t v = oe.second;
                if (usedHalfEdges.count(PackDirected(u, v))) continue;

                loop.clear();
                loop.push_back(u);
                std::uint32_t prev = u;
                std::uint32_t cur = v;
                bool closed = false;

                for (std::size_t step = 0u; step < 8u; ++step) {
                    if (cur == u) {
                        closed = (loop.size() >= 3u);
                        break;
                    }
                    if (std::find(loop.begin(), loop.end(), cur) != loop.end()) break;
                    loop.push_back(cur);

                    openCands.clear();
                    for (std::uint32_t w : openOut[cur]) {
                        if (w != prev && !usedHalfEdges.count(PackDirected(cur, w))) {
                            openCands.push_back(w);
                        }
                    }
                    if (openCands.empty()) break;
                    const std::uint32_t nxt = (openCands.size() == 1u)
                        ? openCands[0]
                        : PickTightestLeftTurn(prev, cur, openCands, outPos, outNorm, usedHalfEdges);
                    if (nxt == UINT32_MAX) break;
                    prev = cur;
                    cur = nxt;
                }

                if (closed && loop.size() >= 3u && loop.size() <= 8u) {
                    float score = -FLT_MAX;
                    bool useLift = false;
                    Vec3 apexPos{};
                    if (evalRimLoop(loop, score, useLift, apexPos)) {
                        commitRimPoly(loop, useLift, apexPos);
                        ++rimRingsAdded;
                        ++addedThisRingPass;
                    }
                }
            }
            if (addedThisRingPass == 0u) break;
        }

        for (const std::uint64_t key : usedHalfEdges) {
            const std::uint32_t a = static_cast<std::uint32_t>(key >> 32u);
            const std::uint32_t b = static_cast<std::uint32_t>(key & 0xFFFFFFFFu);
            if (!usedHalfEdges.count(PackDirected(b, a))) ++rimRemOpen;
        }
    }

    if (n > 20000u) {
        std::printf(
            "[DIAG-RIM wavesAdded=%zu ringsAdded=%zu lifted=%zu remOpen=%zu noCyc=%zu rej(box=%zu,vert=%zu,sub=%zu,align=%zu)]\n",
            rimWavesAdded, rimRingsAdded, rimLifted, rimRemOpen, rimNoCycle,
            rimRejBox, rimRejVert, rimRejSubTri, rimRejAlign);
    }

    if (n > 20000u) {
        std::printf(
            "[DIAG-EX S=%d blue=%zu(rejN=%zu) red=%zu(rejN=%zu) dsuRej(ctr=%zu,dot=%zu,coh=%zu,box=%zu) cl=%zu polys=%zu accRej(vert=%zu,pv=%zu,bvh=%zu,align=%zu,hbox=%zu)]\n",
            S, blueEdges.size(), blueRejNorm, redEdges.size(), redRejNorm,
            dsuCtr, dsuDot, dsuCoh, dsuBox,
            clusters.size(), rawPolys.size(),
            accVert, accPv, accBvh, accAlign, hbox);
        std::fflush(stdout);
    }
    if (rawPolys.size() < 4u) return false;

    // Compact used vertices before post-processing
    std::vector<std::uint32_t> remap(outPos.size(), UINT32_MAX);
    std::vector<Vec3> verts;
    std::vector<Vec3> vertNorms;
    std::vector<std::uint8_t> vertSym;
    std::vector<std::uint8_t> vertBorder;
    verts.reserve(outPos.size());
    vertNorms.reserve(outPos.size());
    vertSym.reserve(outPos.size());
    vertBorder.reserve(outPos.size());

    for (auto& poly : rawPolys) {
        for (std::uint32_t& vi : poly) {
            if (remap[vi] == UINT32_MAX) {
                remap[vi] = static_cast<std::uint32_t>(verts.size());
                verts.push_back(outPos[vi]);
                vertNorms.push_back(outNorm[vi]);
                vertSym.push_back(isSymCluster[vi]);
                vertBorder.push_back(isBorderCluster[vi]);
            }
            vi = remap[vi];
        }
    }

    // Mark open boundary edges in extracted polygon mesh so border vertices stay pinned during relaxation
    {
        std::unordered_map<std::uint64_t, std::uint32_t> polyEdgeCounts;
        polyEdgeCounts.reserve(rawPolys.size() * 4u);
        for (const auto& poly : rawPolys) {
            for (std::size_t r = 0u; r < poly.size(); ++r) {
                ++polyEdgeCounts[PackUndirected(poly[r], poly[(r + 1u) % poly.size()])];
            }
        }
        for (const auto& kv : polyEdgeCounts) {
            if (kv.second == 1u) {
                const std::uint32_t a = static_cast<std::uint32_t>(kv.first >> 32u);
                const std::uint32_t b = static_cast<std::uint32_t>(kv.first & 0xFFFFFFFFu);
                vertBorder[a] = 1u;
                vertBorder[b] = 1u;
            }
        }
    }

    const float maxSnapDist = strictThinWall ? (0.35f * rho) : (0.50f * rho);
    auto projectVerticesToSurface = [&](std::vector<Vec3>& pts,
                                        const std::vector<Vec3>& refNorms,
                                        const std::vector<std::uint8_t>& symMask) {
        const float maxSnapSq = maxSnapDist * maxSnapDist;
        std::vector<std::uint32_t> idxs(pts.size());
        std::iota(idxs.begin(), idxs.end(), 0u);
        std::for_each(std::execution::par, idxs.begin(), idxs.end(), [&](std::uint32_t i) {
            const Vec3 refN = refNorms[i];
            Vec3 surfPt{}, surfNorm{};
            Vec3 p = pts[i];
            if (bvh.ClosestPointNormalAware(p, refN, 0.25f, maxSnapSq, surfPt, surfNorm)) {
                p = surfPt;
            } else if (!strictThinWall) {
                const Vec3 rawPt = bvh.ClosestPointWithNormal(p, surfNorm);
                if (Dot(surfNorm, refN) >= 0.0f) {
                    const Vec3 d = rawPt - p;
                    const float d2 = LenSq(d);
                    if (d2 <= maxSnapSq) {
                        p = rawPt;
                    } else if (d2 > 1.0e-18f) {
                        p = p + d * (maxSnapDist / std::sqrt(d2));
                    }
                }
            }
            if (hasSymmetryPlane && symMask[i]) {
                SetAxisCoord(p, symAxis, symCoord);
            }
            pts[i] = p;
        });
    };

    auto recomputeVertexNormals = [&](const std::vector<std::array<std::uint32_t, 4>>& quads,
                                      const std::vector<std::array<std::uint32_t, 3>>& tris,
                                      std::vector<Vec3>& normsOut) {
        normsOut.assign(verts.size(), Vec3{});
        for (const auto& q : quads) {
            const Vec3 fn = Cross(verts[q[2]] - verts[q[0]], verts[q[3]] - verts[q[1]]);
            for (int e = 0; e < 4; ++e) normsOut[q[e]] = normsOut[q[e]] + fn;
        }
        for (const auto& tf : tris) {
            const Vec3 fn = Cross(verts[tf[1]] - verts[tf[0]], verts[tf[2]] - verts[tf[0]]);
            for (int e = 0; e < 3; ++e) normsOut[tf[e]] = normsOut[tf[e]] + fn;
        }
        for (std::size_t i = 0u; i < verts.size(); ++i) {
            const Vec3 fallback = i < vertNorms.size() ? vertNorms[i] : Vec3{0.0f, 1.0f, 0.0f};
            normsOut[i] = Normalize(normsOut[i], fallback);
        }
    };

    auto relaxAndProject = [&](const std::vector<std::array<std::uint32_t, 4>>& quads,
                               const std::vector<std::array<std::uint32_t, 3>>& tris,
                               int passes,
                               float baseAlpha) {
        std::vector<std::vector<std::uint32_t>> adj(verts.size());
        for (const auto& q : quads) {
            for (int e = 0; e < 4; ++e) {
                const std::uint32_t a = q[e];
                const std::uint32_t b = q[(e + 1) % 4];
                adj[a].push_back(b);
                adj[b].push_back(a);
            }
        }
        for (const auto& tf : tris) {
            for (int e = 0; e < 3; ++e) {
                const std::uint32_t a = tf[e];
                const std::uint32_t b = tf[(e + 1) % 3];
                adj[a].push_back(b);
                adj[b].push_back(a);
            }
        }
        std::vector<Vec3> preVerts;
        std::vector<Vec3> nextVerts(verts.size());
        std::vector<Vec3> curNorms;
        std::vector<Vec3> preQuadNorm(quads.size());
        std::vector<Vec3> preTriNorm(tris.size());
        std::vector<std::uint8_t> preQuadSurfOk(quads.size(), 0u);
        std::vector<std::uint8_t> preTriSurfOk(tris.size(), 0u);
        std::vector<std::uint8_t> revertVert(verts.size(), 0u);

        auto triMatchesNearestSrc = [&](const Vec3& p0, const Vec3& p1, const Vec3& p2) -> bool {
            const Vec3 cr = Cross(p1 - p0, p2 - p0);
            if (LenSq(cr) < 1.0e-14f) return false;
            Vec3 sn{};
            bvh.ClosestPointWithNormal((p0 + p1 + p2) * (1.0f / 3.0f), sn);
            return Dot(Normalize(cr), sn) >= 0.0f;
        };
        auto quadMatchesNearestSrc = [&](const std::array<std::uint32_t, 4>& q, const Vec3& refN, auto&& posFn) -> bool {
            const Vec3& p0 = posFn(q[0]);
            const Vec3& p1 = posFn(q[1]);
            const Vec3& p2 = posFn(q[2]);
            const Vec3& p3 = posFn(q[3]);
            const float d02 = std::min(
                Dot(Normalize(Cross(p1 - p0, p2 - p0)), refN),
                Dot(Normalize(Cross(p2 - p0, p3 - p0)), refN));
            const float d13 = std::min(
                Dot(Normalize(Cross(p2 - p1, p3 - p1)), refN),
                Dot(Normalize(Cross(p3 - p1, p0 - p1)), refN));
            if (d13 > d02) {
                return triMatchesNearestSrc(p1, p2, p3) && triMatchesNearestSrc(p1, p3, p0);
            }
            return triMatchesNearestSrc(p0, p1, p2) && triMatchesNearestSrc(p0, p2, p3);
        };

        for (int pass = 0; pass < passes; ++pass) {
            preVerts = verts;
            auto prePosFn = [&](std::uint32_t idx) noexcept -> const Vec3& { return preVerts[idx]; };
            for (std::size_t qi = 0u; qi < quads.size(); ++qi) {
                const auto& q = quads[qi];
                preQuadNorm[qi] = Normalize(Cross(preVerts[q[2]] - preVerts[q[0]], preVerts[q[3]] - preVerts[q[1]]));
                if (strictThinWall) {
                    preQuadSurfOk[qi] = quadMatchesNearestSrc(q, preQuadNorm[qi], prePosFn) ? 1u : 0u;
                }
            }
            for (std::size_t ti = 0u; ti < tris.size(); ++ti) {
                const auto& tf = tris[ti];
                preTriNorm[ti] = Normalize(Cross(preVerts[tf[1]] - preVerts[tf[0]], preVerts[tf[2]] - preVerts[tf[0]]));
                if (strictThinWall) {
                    preTriSurfOk[ti] = triMatchesNearestSrc(preVerts[tf[0]], preVerts[tf[1]], preVerts[tf[2]]) ? 1u : 0u;
                }
            }

            recomputeVertexNormals(quads, tris, curNorms);
            nextVerts.resize(verts.size());
            for (std::size_t i = 0u; i < verts.size(); ++i) {
                if (vertBorder[i] || vertSym[i] || adj[i].empty()) {
                    nextVerts[i] = verts[i];
                    continue;
                }
                Vec3 avgPos{};
                float dotSum = 0.0f;
                for (std::uint32_t nb : adj[i]) {
                    avgPos = avgPos + verts[nb];
                    dotSum += Dot(curNorms[i], curNorms[nb]);
                }
                const float invDeg = 1.0f / static_cast<float>(adj[i].size());
                avgPos = avgPos * invDeg;
                const float avgNbDot = dotSum * invDeg;
                if (avgNbDot < 0.70f) {
                    const Vec3 tangDelta = ProjectTangent(avgPos - verts[i], curNorms[i]);
                    nextVerts[i] = verts[i] + tangDelta * (baseAlpha * 0.15f);
                } else {
                    nextVerts[i] = verts[i] + (avgPos - verts[i]) * baseAlpha;
                }
            }
            verts.swap(nextVerts);
            recomputeVertexNormals(quads, tris, curNorms);
            projectVerticesToSurface(verts, curNorms, vertSym);

            std::fill(revertVert.begin(), revertVert.end(), std::uint8_t{0});
            auto curPos = [&](std::uint32_t idx) noexcept -> const Vec3& {
                return revertVert[idx] ? preVerts[idx] : verts[idx];
            };
            for (int fix = 0; fix < 3; ++fix) {
                bool changed = false;
                for (std::size_t qi = 0u; qi < quads.size(); ++qi) {
                    const auto& q = quads[qi];
                    const Vec3& p0 = curPos(q[0]);
                    const Vec3& p1 = curPos(q[1]);
                    const Vec3& p2 = curPos(q[2]);
                    const Vec3& p3 = curPos(q[3]);
                    const Vec3& refN = preQuadNorm[qi];
                    const float s02 = std::min(
                        Dot(Normalize(Cross(p1 - p0, p2 - p0)), refN),
                        Dot(Normalize(Cross(p2 - p0, p3 - p0)), refN));
                    const float s13 = std::min(
                        Dot(Normalize(Cross(p2 - p1, p3 - p1)), refN),
                        Dot(Normalize(Cross(p3 - p1, p0 - p1)), refN));
                    bool bad = (std::max(s02, s13) <= 0.15f);
                    if (!bad && strictThinWall && preQuadSurfOk[qi]) {
                        const Vec3 newQuadN = Normalize(Cross(p2 - p0, p3 - p1));
                        bad = !quadMatchesNearestSrc(q, newQuadN, curPos);
                    }
                    if (bad) {
                        for (int e = 0; e < 4; ++e) {
                            if (!revertVert[q[e]]) {
                                revertVert[q[e]] = 1u;
                                changed = true;
                            }
                        }
                    }
                }
                for (std::size_t ti = 0u; ti < tris.size(); ++ti) {
                    const auto& tf = tris[ti];
                    const Vec3& p0 = curPos(tf[0]);
                    const Vec3& p1 = curPos(tf[1]);
                    const Vec3& p2 = curPos(tf[2]);
                    bool bad = (Dot(Normalize(Cross(p1 - p0, p2 - p0)), preTriNorm[ti]) <= 0.15f);
                    if (!bad && strictThinWall && preTriSurfOk[ti]) {
                        bad = !triMatchesNearestSrc(p0, p1, p2);
                    }
                    if (bad) {
                        for (int e = 0; e < 3; ++e) {
                            if (!revertVert[tf[e]]) {
                                revertVert[tf[e]] = 1u;
                                changed = true;
                            }
                        }
                    }
                }
                if (!changed) break;
            }
            for (std::size_t i = 0u; i < verts.size(); ++i) {
                if (revertVert[i]) verts[i] = preVerts[i];
            }
        }
    };

    auto orientAndEmitQuads = [&]() {
        out.triIndices.reserve(out.quadFaces.size() * 6u + out.triFaces.size() * 3u);
        for (auto& q : out.quadFaces) {
            const Vec3& p0 = verts[q[0]];
            const Vec3& p1 = verts[q[1]];
            const Vec3& p2 = verts[q[2]];
            const Vec3& p3 = verts[q[3]];
            const Vec3 quadN = Normalize(Cross(p2 - p0, p3 - p1));
            const float s02 = std::min(
                Dot(Normalize(Cross(p1 - p0, p2 - p0)), quadN),
                Dot(Normalize(Cross(p2 - p0, p3 - p0)), quadN));
            const float s13 = std::min(
                Dot(Normalize(Cross(p2 - p1, p3 - p1)), quadN),
                Dot(Normalize(Cross(p3 - p1, p0 - p1)), quadN));
            if (s13 > s02) {
                q = {q[1], q[2], q[3], q[0]};
            }
            out.triIndices.insert(out.triIndices.end(), {q[0], q[1], q[2], q[0], q[2], q[3]});
        }
    };

    out = {};
    if constexpr (S == 6) {
        // Uniform triangle mesh (6-Sy)
        std::unordered_set<std::uint64_t> existingEdges;
        existingEdges.reserve(rawPolys.size() * 2u);
        for (const auto& poly : rawPolys) {
            for (std::size_t r = 0u; r < poly.size(); ++r) {
                existingEdges.insert(PackUndirected(poly[r], poly[(r + 1u) % poly.size()]));
            }
        }
        out.triFaces.reserve(rawPolys.size() + 16u);
        for (const auto& poly : rawPolys) {
            if (poly.size() == 3u) {
                out.triFaces.push_back({poly[0], poly[1], poly[2]});
            } else if (poly.size() == 4u) {
                const bool diag02Free = !existingEdges.count(PackUndirected(poly[0], poly[2]));
                const bool diag13Free = !existingEdges.count(PackUndirected(poly[1], poly[3]));
                const float d02 = LenSq(verts[poly[0]] - verts[poly[2]]);
                const float d13 = LenSq(verts[poly[1]] - verts[poly[3]]);
                if (diag02Free && (!diag13Free || d02 <= d13)) {
                    existingEdges.insert(PackUndirected(poly[0], poly[2]));
                    out.triFaces.push_back({poly[0], poly[1], poly[2]});
                    out.triFaces.push_back({poly[0], poly[2], poly[3]});
                } else if (diag13Free) {
                    existingEdges.insert(PackUndirected(poly[1], poly[3]));
                    out.triFaces.push_back({poly[0], poly[1], poly[3]});
                    out.triFaces.push_back({poly[1], poly[2], poly[3]});
                } else {
                    // Both diagonals already exist as edges in the graph: split via center vertex
                    const std::uint32_t cId = static_cast<std::uint32_t>(verts.size());
                    const Vec3 cp = (verts[poly[0]] + verts[poly[1]] + verts[poly[2]] + verts[poly[3]]) * 0.25f;
                    const Vec3 cn = Normalize(vertNorms[poly[0]] + vertNorms[poly[1]] + vertNorms[poly[2]] + vertNorms[poly[3]]);
                    verts.push_back(cp);
                    vertNorms.push_back(cn);
                    vertSym.push_back(0u);
                    vertBorder.push_back(0u);
                    for (int r = 0; r < 4; ++r) {
                        out.triFaces.push_back({poly[r], poly[(r + 1) % 4], cId});
                    }
                }
            }
        }

        relaxAndProject({}, out.triFaces, 2, 0.35f);

        out.triIndices.reserve(out.triFaces.size() * 3u);
        for (const auto& tf : out.triFaces) {
            out.triIndices.insert(out.triIndices.end(), {tf[0], tf[1], tf[2]});
        }
    } else if (doSubdiv) {
        // 4-Sy Pure Quad via 1-step quad subdivision (Section 3.6 / Figure 1)
        out.usedPureQuadSubdivision = true;
        projectVerticesToSurface(verts, vertNorms, vertSym);

        std::unordered_map<std::uint64_t, std::uint32_t> edgeMidVert;
        edgeMidVert.reserve(rawPolys.size() * 2u);

        auto getEdgeMid = [&](std::uint32_t a, std::uint32_t b) -> std::uint32_t {
            const std::uint64_t ek = PackUndirected(a, b);
            auto it = edgeMidVert.find(ek);
            if (it != edgeMidVert.end()) return it->second;
            Vec3 mp = (verts[a] + verts[b]) * 0.5f;
            const Vec3 mn = Normalize(vertNorms[a] + vertNorms[b]);
            const std::uint8_t isSym = (vertSym[a] && vertSym[b]) ? 1u : 0u;
            const std::uint8_t isBnd = (vertBorder[a] && vertBorder[b]) ? 1u : 0u;
            if (isSym && hasSymmetryPlane) SetAxisCoord(mp, symAxis, symCoord);
            const std::uint32_t id = static_cast<std::uint32_t>(verts.size());
            verts.push_back(mp);
            vertNorms.push_back(mn);
            vertSym.push_back(isSym);
            vertBorder.push_back(isBnd);
            edgeMidVert.emplace(ek, id);
            return id;
        };

        out.quadFaces.reserve(rawPolys.size() * 4u);
        for (const auto& poly : rawPolys) {
            const std::size_t k = poly.size();
            Vec3 centroid{};
            Vec3 avgN{};
            for (std::uint32_t vi : poly) {
                centroid = centroid + verts[vi];
                avgN = avgN + vertNorms[vi];
            }
            centroid = centroid * (1.0f / static_cast<float>(k));
            const std::uint32_t cId = static_cast<std::uint32_t>(verts.size());
            verts.push_back(centroid);
            vertNorms.push_back(Normalize(avgN));
            vertSym.push_back(0u);
            vertBorder.push_back(0u);

            std::array<std::uint32_t, 5> mids{};
            for (std::size_t r = 0u; r < k; ++r) {
                mids[r] = getEdgeMid(poly[r], poly[(r + 1u) % k]);
            }
            for (std::size_t r = 0u; r < k; ++r) {
                const std::uint32_t prevMid = mids[(r + k - 1u) % k];
                out.quadFaces.push_back({poly[r], mids[r], cId, prevMid});
            }
        }

        relaxAndProject(out.quadFaces, {}, 1, 0.30f);

        orientAndEmitQuads();
    } else {
        // Direct 4-Sy Quad-Dominant (thin-walled areaRatio > 2.0 or very low face counts < 64 quads)
        std::unordered_set<std::uint64_t> existingEdges;
        existingEdges.reserve(rawPolys.size() * 3u);
        for (const auto& poly : rawPolys) {
            for (std::size_t r = 0u; r < poly.size(); ++r) {
                existingEdges.insert(PackUndirected(poly[r], poly[(r + 1u) % poly.size()]));
            }
        }
        for (const auto& poly : rawPolys) {
            if (poly.size() == 4u) {
                out.quadFaces.push_back({poly[0], poly[1], poly[2], poly[3]});
            } else if (poly.size() == 3u) {
                out.triFaces.push_back({poly[0], poly[1], poly[2]});
            } else if (poly.size() == 5u) {
                Vec3 polyN{};
                const Vec3& q0 = verts[poly[0]];
                for (std::size_t r = 1u; r <= 3u; ++r) {
                    polyN = polyN + Cross(verts[poly[r]] - q0, verts[poly[r + 1u]] - q0);
                }
                polyN = Normalize(polyN);
                std::size_t bestSurfR = 5u;
                float bestSurfD2 = FLT_MAX;
                std::size_t bestR = 5u;
                float bestD2 = FLT_MAX;
                for (std::size_t r = 0u; r < 5u; ++r) {
                    const std::uint32_t a = poly[r];
                    const std::uint32_t b = poly[(r + 1u) % 5u];
                    const std::uint32_t c = poly[(r + 2u) % 5u];
                    const std::uint32_t d = poly[(r + 3u) % 5u];
                    const std::uint32_t e = poly[(r + 4u) % 5u];
                    const std::uint64_t diagKey = PackUndirected(a, c);
                    if (existingEdges.count(diagKey)) continue;
                    const float nTri = Dot(Normalize(Cross(verts[b] - verts[a], verts[c] - verts[a])), polyN);
                    const float nQuad = Dot(Normalize(Cross(verts[d] - verts[a], verts[e] - verts[c])), polyN);
                    if (nTri <= 0.05f || nQuad <= 0.05f) continue;
                    const float d2 = LenSq(verts[a] - verts[c]);
                    if (d2 < bestD2) {
                        bestD2 = d2;
                        bestR = r;
                    }
                    if (strictThinWall) {
                        auto check5Tri = [&](const Vec3& ta, const Vec3& tb, const Vec3& tc) -> bool {
                            const Vec3 cr = Cross(tb - ta, tc - ta);
                            if (LenSq(cr) < 1.0e-14f) return false;
                            Vec3 sn{};
                            bvh.ClosestPointWithNormal((ta + tb + tc) * (1.0f / 3.0f), sn);
                            return Dot(Normalize(cr), sn) >= 0.0f;
                        };
                        const Vec3 quadN = Normalize(Cross(verts[d] - verts[a], verts[e] - verts[c]));
                        const float qdAD = std::min(
                            Dot(Normalize(Cross(verts[c] - verts[a], verts[d] - verts[a])), quadN),
                            Dot(Normalize(Cross(verts[d] - verts[a], verts[e] - verts[a])), quadN));
                        const float qdCE = std::min(
                            Dot(Normalize(Cross(verts[d] - verts[c], verts[e] - verts[c])), quadN),
                            Dot(Normalize(Cross(verts[e] - verts[c], verts[a] - verts[c])), quadN));
                        const bool quadOk = (qdCE > qdAD)
                            ? (check5Tri(verts[c], verts[d], verts[e]) && check5Tri(verts[c], verts[e], verts[a]))
                            : (check5Tri(verts[a], verts[c], verts[d]) && check5Tri(verts[a], verts[d], verts[e]));
                        if (check5Tri(verts[a], verts[b], verts[c]) && quadOk && d2 < bestSurfD2) {
                            bestSurfD2 = d2;
                            bestSurfR = r;
                        }
                    }
                }
                if (bestSurfR < 5u) bestR = bestSurfR;
                if (bestR < 5u) {
                    const std::uint32_t a = poly[bestR];
                    const std::uint32_t b = poly[(bestR + 1u) % 5u];
                    const std::uint32_t c = poly[(bestR + 2u) % 5u];
                    const std::uint32_t d = poly[(bestR + 3u) % 5u];
                    const std::uint32_t e = poly[(bestR + 4u) % 5u];
                    existingEdges.insert(PackUndirected(a, c));
                    out.triFaces.push_back({a, b, c});
                    out.quadFaces.push_back({a, c, d, e});
                } else {
                    const std::uint32_t cId = static_cast<std::uint32_t>(verts.size());
                    Vec3 cp{}, cn{};
                    for (std::uint32_t vi : poly) {
                        cp = cp + verts[vi];
                        cn = cn + vertNorms[vi];
                    }
                    verts.push_back(cp * 0.2f);
                    vertNorms.push_back(Normalize(cn));
                    vertSym.push_back(0u);
                    vertBorder.push_back(0u);
                    for (std::size_t r = 0u; r < 5u; ++r) {
                        out.triFaces.push_back({poly[r], poly[(r + 1u) % 5u], cId});
                    }
                }
            }
        }
        relaxAndProject(out.quadFaces, out.triFaces, 1, 0.25f);
        orientAndEmitQuads();
        for (const auto& tf : out.triFaces) {
            out.triIndices.insert(out.triIndices.end(), {tf[0], tf[1], tf[2]});
        }
    }

    if (out.triIndices.size() < 12u) return false;

    out.positions.resize(verts.size());
    out.normals.assign(verts.size(), XMFLOAT3{0.0f, 0.0f, 0.0f});
    for (std::size_t i = 0u; i < verts.size(); ++i) {
        out.positions[i] = ToXM(verts[i]);
    }
    const std::size_t tc = out.triIndices.size() / 3u;
    std::vector<Vec3> normAcc(verts.size(), Vec3{});
    for (std::size_t t = 0u; t < tc; ++t) {
        const std::uint32_t i0 = out.triIndices[t * 3u + 0u];
        const std::uint32_t i1 = out.triIndices[t * 3u + 1u];
        const std::uint32_t i2 = out.triIndices[t * 3u + 2u];
        const Vec3 fn = Cross(verts[i1] - verts[i0], verts[i2] - verts[i0]);
        normAcc[i0] = normAcc[i0] + fn;
        normAcc[i1] = normAcc[i1] + fn;
        normAcc[i2] = normAcc[i2] + fn;
    }
    for (std::size_t i = 0u; i < verts.size(); ++i) {
        out.normals[i] = ToXM(Normalize(normAcc[i]));
    }
    return true;
}

bool SourceTopologyIsEligible(const std::vector<Vec3>& positions,
                              const std::vector<std::uint32_t>& indices,
                              bool preserveBorders, const OptimizeCancelFn& cancelled) {
    if (indices.empty() || indices.size() % 3u != 0u) return false;
    struct Edge final { std::uint32_t first = 0u, count = 0u; };
    std::unordered_map<std::uint64_t, Edge> edges;
    DisjointSet corners(static_cast<std::uint32_t>(indices.size()));
    auto join = [&](std::uint32_t a, std::uint32_t b) {
        a = corners.Find(a); b = corners.Find(b);
        if (a != b) corners.parent[b] = a;
    };
    for (std::uint32_t t = 0u; t < indices.size(); t += 3u) {
        if ((t % 12288u) == 0u && cancelled && cancelled()) return false;
        const auto a = indices[t], b = indices[t + 1u], c = indices[t + 2u];
        if (a >= positions.size() || b >= positions.size() || c >= positions.size() || a == b || a == c || b == c) return false;
        const PrecisePoint p(positions[a]), q(positions[b]), r(positions[c]);
        const auto ab = q - p, ac = r - p, bc = r - q;
        const auto cr = PreciseCross(ab, ac);
        const double areaSq = PreciseDot(cr, cr);
        const double longestSq = std::max({PreciseDot(ab, ab), PreciseDot(ac, ac), PreciseDot(bc, bc)});
        if (!std::isfinite(areaSq) || areaSq <= longestSq * longestSq * 1.0e-24) return false;
        for (std::uint32_t k = 0u; k < 3u; ++k) {
            const auto corner = t + k, next = t + (k + 1u) % 3u;
            auto& edge = edges[PackUndirected(indices[corner], indices[next])];
            if (edge.count == 0u) edge.first = corner;
            if (++edge.count > 2u) return false;
            if (edge.count == 2u) {
                const auto other = edge.first, otherNext = other - other % 3u + (other + 1u) % 3u;
                if (indices[corner] != indices[otherNext] || indices[next] != indices[other]) return false;
                join(corner, otherNext); join(next, other);
            }
        }
    }
    if (!preserveBorders) for (const auto& edge : edges) if (edge.second.count != 2u) return false;
    std::vector<std::uint32_t> fan(positions.size(), UINT32_MAX);
    for (std::uint32_t corner = 0u; corner < indices.size(); ++corner) {
        const auto vertex = indices[corner], root = corners.Find(corner);
        if (fan[vertex] == UINT32_MAX) fan[vertex] = root;
        else if (fan[vertex] != root) return false;
    }
    return true;
}

template <int S>
bool RunInstantRemeshImpl(
    const WorkingMesh& input,
    const InstantRemeshOptions& options,
    InstantRemeshOutput& out,
    const OptimizeCancelFn& cancelled,
    const OptimizeProgressFn& progress) {
    if (input.positions.empty() || input.indices.size() < 3u) return false;
    if (cancelled && cancelled()) return false;

    const float diag = ComputeBoundingDiagonal(input.positions);
    std::vector<Vec3> workPos;
    workPos.reserve(input.positions.size());
    for (const auto& p : input.positions) workPos.push_back(ToVec3(p));
    std::vector<std::uint32_t> workIdx = input.indices;
    if (!SeparateSourceContacts(workPos, workIdx, cancelled)) return false;
    const bool sourceTopologyEligible = SourceTopologyIsEligible(workPos, workIdx, options.preserveBorders, cancelled);
    if (cancelled && cancelled()) return false;
    double totalArea = 0.0;
    const std::size_t rawTriCount = input.indices.size() / 3u;
    for (std::size_t t = 0u; t < rawTriCount; ++t) {
        const Vec3 a = ToVec3(input.positions[input.indices[t * 3u + 0u]]);
        const Vec3 b = ToVec3(input.positions[input.indices[t * 3u + 1u]]);
        const Vec3 c = ToVec3(input.positions[input.indices[t * 3u + 2u]]);
        totalArea += 0.5 * static_cast<double>(Len(Cross(b - a, c - a)));
    }
    if (totalArea <= 1.0e-12) return false;

    Vec3 minP = ToVec3(input.positions[0]);
    Vec3 maxP = minP;
    for (const auto& p : input.positions) {
        const Vec3 vp = ToVec3(p);
        minP = MinV(minP, vp);
        maxP = MaxV(maxP, vp);
    }
    const double dx = std::max(0.0, static_cast<double>(maxP.x - minP.x));
    const double dy = std::max(0.0, static_cast<double>(maxP.y - minP.y));
    const double dz = std::max(0.0, static_cast<double>(maxP.z - minP.z));
    const double bboxArea = 2.0 * (dx * dy + dy * dz + dz * dx);
    const double areaRatio = totalArea / std::max(bboxArea, 1.0e-12);
    const bool isThinWalled = (areaRatio > 2.0);

    bool doSubdiv = false;
    double rhoD = 0.0;
    if constexpr (S == 4) {
        const std::size_t targetQuads = std::max<std::size_t>(4u, options.targetTriangles / 2u);
        doSubdiv = options.pureQuadSubdivision && !sourceTopologyEligible && !isThinWalled && targetQuads >= 64u;
        const std::size_t solveQuads = doSubdiv ? std::max<std::size_t>(16u, targetQuads / 4u) : targetQuads;
        rhoD = std::sqrt(totalArea / static_cast<double>(solveQuads));
    } else {
        const std::size_t solveTris = std::max<std::size_t>(8u, options.targetTriangles);
        rhoD = std::sqrt((4.0 * totalArea) / (std::sqrt(3.0) * static_cast<double>(solveTris)));
    }
    const float rho = std::clamp(static_cast<float>(rhoD), diag * 1.0e-4f, diag * 0.45f);

    if (progress) {
        progress(ModelOptimizeStage::Retopo, 0.06f, L"② 正在构建多分辨率图层级 (Instant Meshes)…");
    }

    SurfaceBvh bvh;
    bvh.Build(input.positions, input.indices);

    const std::size_t maxVertBudget = std::clamp<std::size_t>(
        std::max(input.positions.size() * 4u, options.targetTriangles * 10u),
        24000u, 900000u);
    const float symSnapEps = diag * 5.0e-4f;
    std::vector<std::uint32_t> sourceFaceIds(workIdx.size()/3u);
    std::iota(sourceFaceIds.begin(),sourceFaceIds.end(),0u);
    AdaptivePreSubdivide(
        workPos, workIdx, rho * 0.70f, maxVertBudget,
        options.hasSymmetryPlane, options.symmetryAxis, options.symmetryPlaneCoord, symSnapEps, sourceFaceIds);

    if (cancelled && cancelled()) return false;

    // Build finest GraphLevel: face normals, dual areas, Section 3.5 crease normals,
    // boundary-only tangent constraints, CSR adjacency
    const std::uint32_t vCount = static_cast<std::uint32_t>(workPos.size());
    const std::size_t triCount = workIdx.size() / 3u;

    GraphLevel finest{};
    finest.vCount = vCount;
    finest.positions = std::move(workPos);
    finest.normals.assign(vCount, Vec3{});
    finest.areas.assign(vCount, 0.0f);
    finest.constraints.resize(vCount);

    std::vector<Vec3> faceNormals(triCount);
    std::vector<std::uint32_t> bestFaceIdx(vCount, UINT32_MAX);
    std::vector<float> bestFaceArea(vCount, -1.0f);

    std::unordered_map<std::uint64_t, std::pair<std::uint32_t, std::uint32_t>> edgeFacePair;
    std::unordered_map<std::uint64_t, std::uint32_t> edgeCounts;
    std::unordered_set<std::uint64_t> seenDirectedEdges;
    edgeFacePair.reserve(triCount * 2u);
    edgeCounts.reserve(triCount * 2u);
    seenDirectedEdges.reserve(triCount * 3u);
    std::size_t windingConflictEdges = 0u;

    for (std::size_t t = 0u; t < triCount; ++t) {
        const std::uint32_t i0 = workIdx[t * 3u + 0u];
        const std::uint32_t i1 = workIdx[t * 3u + 1u];
        const std::uint32_t i2 = workIdx[t * 3u + 2u];
        const Vec3& p0 = finest.positions[i0];
        const Vec3& p1 = finest.positions[i1];
        const Vec3& p2 = finest.positions[i2];
        const Vec3 cr = Cross(p1 - p0, p2 - p0);
        const float dblArea = Len(cr);
        const float area = 0.5f * dblArea;
        const Vec3 fn = dblArea > 1.0e-12f ? (cr * (1.0f / dblArea)) : Vec3{0.0f, 1.0f, 0.0f};
        faceNormals[t] = fn;

        const float thirdArea = std::max(area / 3.0f, 1.0e-12f);
        const std::uint32_t triV[3] = {i0, i1, i2};
        for (int k = 0; k < 3; ++k) {
            const std::uint32_t vi = triV[k];
            const std::uint32_t va = triV[(k + 1) % 3];
            const std::uint32_t vb = triV[(k + 2) % 3];
            const Vec3 ea = Normalize(finest.positions[va] - finest.positions[vi]);
            const Vec3 eb = Normalize(finest.positions[vb] - finest.positions[vi]);
            const float angle = std::acos(std::clamp(Dot(ea, eb), -1.0f, 1.0f));
            finest.normals[vi] = finest.normals[vi] + fn * (angle > 1.0e-5f ? angle : 1.0e-5f);
            finest.areas[vi] += thirdArea;
            if (area > bestFaceArea[vi]) {
                bestFaceArea[vi] = area;
                bestFaceIdx[vi] = static_cast<std::uint32_t>(t);
            }

            if (!seenDirectedEdges.insert(PackDirected(vi, va)).second) {
                ++windingConflictEdges;
            }
            const std::uint64_t ek = PackUndirected(vi, va);
            const std::uint32_t cnt = ++edgeCounts[ek];
            if (cnt == 1u) edgeFacePair[ek] = {static_cast<std::uint32_t>(t), UINT32_MAX};
            else if (cnt == 2u) edgeFacePair[ek].second = static_cast<std::uint32_t>(t);
        }
    }

    for (std::uint32_t i = 0u; i < vCount; ++i) {
        finest.normals[i] = Normalize(finest.normals[i]);
        if (finest.areas[i] <= 1.0e-12f) finest.areas[i] = 1.0e-12f;
    }

    const float cosSharp = std::cos(std::clamp(options.sharpAngleDeg, 10.0f, 175.0f) * (kPi / 180.0f));
    struct BoundaryAccum final {
        Vec3 dirSum{};
        Vec3 refDir{};
        std::uint32_t count = 0u;
        bool sharpCorner = false;
        bool isBoundary = false;
        bool isSymPlane = false;
    };
    std::vector<BoundaryAccum> bAcc(vCount);
    std::vector<std::uint8_t> onCrease(vCount, 0u);
    std::vector<std::vector<std::uint32_t>> rawAdj(vCount);

    auto addBoundaryEdge = [&](std::uint32_t a, std::uint32_t b, bool isBnd, bool isSym) {
        const Vec3 dir = Normalize(finest.positions[b] - finest.positions[a]);
        for (std::uint32_t vi : {a, b}) {
            BoundaryAccum& ba = bAcc[vi];
            if (ba.count == 0u) {
                ba.refDir = dir;
                ba.dirSum = dir;
            } else {
                const float d = Dot(ba.refDir, dir);
                if (std::abs(d) < 0.72f) ba.sharpCorner = true;
                ba.dirSum = ba.dirSum + (d >= 0.0f ? dir : (dir * -1.0f));
            }
            ba.isBoundary = ba.isBoundary || isBnd;
            ba.isSymPlane = ba.isSymPlane || isSym;
            ++ba.count;
        }
    };

    std::size_t openEdgeCount = 0u;
    std::size_t nonManifoldEdgeCount = 0u;
    std::vector<std::uint8_t> nonManifoldVert(vCount, 0u);
    for (const auto& kv : edgeCounts) {
        if (kv.second == 1u) {
            ++openEdgeCount;
        } else if (kv.second > 2u) {
            ++nonManifoldEdgeCount;
            const std::uint32_t a = static_cast<std::uint32_t>(kv.first >> 32u);
            const std::uint32_t b = static_cast<std::uint32_t>(kv.first & 0xFFFFFFFFu);
            if (a < vCount) nonManifoldVert[a] = 1u;
            if (b < vCount) nonManifoldVert[b] = 1u;
        }
    }
    const std::size_t totalEdges = edgeCounts.size();
    const float openRatio = totalEdges > 0u
        ? static_cast<float>(openEdgeCount) / static_cast<float>(totalEdges)
        : 0.0f;
    const float nonManifoldRatio = totalEdges > 0u
        ? static_cast<float>(nonManifoldEdgeCount) / static_cast<float>(totalEdges)
        : 0.0f;
    const float windingConflictRatio = totalEdges > 0u
        ? static_cast<float>(windingConflictEdges) / static_cast<float>(totalEdges)
        : 0.0f;
    const bool isDirtyFragmentedMesh = totalEdges >= 500u &&
        (windingConflictRatio > 0.002f || nonManifoldRatio > 0.002f || openRatio > 0.08f);
    if (vCount > 20000u) {
        std::printf(
            "[DIAG-IN S=%d inV=%zu workV=%u rho=%.5f areaRatio=%.3f thin=%d subdiv=%d open=%zu/%zu nm=%zu wconf=%zu dirty=%d source=%d]\n",
            S, input.positions.size(), vCount, rho, areaRatio, int(isThinWalled), int(doSubdiv),
            openEdgeCount, totalEdges, nonManifoldEdgeCount, windingConflictEdges, int(isDirtyFragmentedMesh), int(sourceTopologyEligible));
        std::fflush(stdout);
    }
    const bool effectivePreserveBorders = options.preserveBorders;
    const bool effectivePreserveSharp = options.preserveSharpEdges && !isDirtyFragmentedMesh && !isThinWalled;

    for (const auto& kv : edgeCounts) {
        const std::uint32_t a = static_cast<std::uint32_t>(kv.first >> 32u);
        const std::uint32_t b = static_cast<std::uint32_t>(kv.first & 0xFFFFFFFFu);
        if (a == b) continue;
        rawAdj[a].push_back(b);
        rawAdj[b].push_back(a);

        const bool isSymEdge = options.hasSymmetryPlane &&
            std::abs(GetAxisCoord(finest.positions[a], options.symmetryAxis) - options.symmetryPlaneCoord) <= symSnapEps &&
            std::abs(GetAxisCoord(finest.positions[b], options.symmetryAxis) - options.symmetryPlaneCoord) <= symSnapEps;
        const bool isOpenBorder = (kv.second == 1u);
        const bool touchesNonManifold = (nonManifoldVert[a] != 0u || nonManifoldVert[b] != 0u);

        if (isSymEdge) {
            addBoundaryEdge(a, b, false, true);
        } else if (effectivePreserveBorders && isOpenBorder && !touchesNonManifold) {
            addBoundaryEdge(a, b, true, false);
        } else if (effectivePreserveSharp && kv.second == 2u && !touchesNonManifold) {
            const auto fp = edgeFacePair[kv.first];
            if (fp.first < triCount && fp.second < triCount) {
                const float dotFn = Dot(faceNormals[fp.first], faceNormals[fp.second]);
                if (dotFn < cosSharp && dotFn > -0.85f) {
                    onCrease[a] = 1u;
                    onCrease[b] = 1u;
                }
            }
        }
    }

    // Section 3.5 crease normal rule + finalize boundary-only tangent constraints
    for (std::uint32_t i = 0u; i < vCount; ++i) {
        if (onCrease[i] && bestFaceIdx[i] < triCount) {
            finest.normals[i] = faceNormals[bestFaceIdx[i]];
        }
        const BoundaryAccum& ba = bAcc[i];
        if (ba.count > 0u) {
            BoundaryConstraint& bc = finest.constraints[i];
            bc.isBoundary = ba.isBoundary;
            bc.isSymPlane = ba.isSymPlane;
            const Vec3 proj = ProjectTangent(ba.dirSum, finest.normals[i]);
            if (!ba.sharpCorner && LenSq(proj) > 1.0e-10f) {
                bc.tangentDir = Normalize(proj);
                bc.hasOri = true;
            }
        }
    }

    // Build finest CSR adjacency (uniform weight = 1.0f)
    finest.adjOffsets.resize(vCount + 1u, 0u);
    for (std::uint32_t i = 0u; i < vCount; ++i) {
        auto& nb = rawAdj[i];
        std::sort(nb.begin(), nb.end());
        nb.erase(std::unique(nb.begin(), nb.end()), nb.end());
        finest.adjOffsets[i + 1u] = finest.adjOffsets[i] + static_cast<std::uint32_t>(nb.size());
    }
    finest.adjNeighbors.reserve(finest.adjOffsets.back());
    finest.adjWeights.assign(finest.adjOffsets.back(), 1.0f);
    for (std::uint32_t i = 0u; i < vCount; ++i) {
        for (std::uint32_t nb : rawAdj[i]) finest.adjNeighbors.push_back(nb);
    }

    std::vector<GraphLevel> levels;
    BuildHierarchy(std::move(finest), levels);
    if (cancelled && cancelled()) return false;

    std::vector<std::vector<Vec3>> levelOrientations;
    SolveOrientationHierarchy<S>(levels, levelOrientations, cancelled, progress);
    if (cancelled && cancelled()) return false;

    std::vector<Vec3> latticePos;
    SolvePositionHierarchy<S>(
        levels, levelOrientations, rho,
        options.hasSymmetryPlane, options.symmetryAxis, options.symmetryPlaneCoord,
        latticePos, cancelled, progress);
    if (cancelled && cancelled()) return false;

    return ExtractMeshFromFields<S>(
        levels[0], workIdx, sourceFaceIds, levelOrientations[0], latticePos, bvh, rho, doSubdiv, options.targetTriangles, options,
        isThinWalled, sourceTopologyEligible, isDirtyFragmentedMesh,
        options.hasSymmetryPlane, options.symmetryAxis, options.symmetryPlaneCoord,
        out, cancelled, progress);
}

} // namespace

bool RebuildSourceRetopoShading(WorkingMesh& mesh,
    std::vector<std::array<std::uint32_t, 4>>& quads,
    std::vector<std::array<std::uint32_t, 3>>& triangles,
    bool preserveSharpEdges, float sharpAngleDeg, std::vector<std::uint32_t>& topologyRepresentatives,
    const OptimizeCancelFn& cancelled) {
    // Shading seams duplicate corners only; positions and embedded triangles
    // remain exactly the admitted surface. Quad diagonals stay in one fan.
    const auto cornerCount = static_cast<std::uint32_t>(mesh.indices.size());
    if (cornerCount == 0u) return true;
    DisjointSet fans(cornerCount);
    auto join = [&](std::uint32_t a, std::uint32_t b) {
        a = fans.Find(a); b = fans.Find(b);
        if (a != b) fans.parent[b] = a;
    };
    const auto unit = [](const Vec3& value) {
        const double length = std::sqrt(static_cast<double>(value.x) * value.x +
            static_cast<double>(value.y) * value.y + static_cast<double>(value.z) * value.z);
        return length > 0.0 ? Vec3{static_cast<float>(value.x / length), static_cast<float>(value.y / length),
            static_cast<float>(value.z / length)} : Vec3{0.0f, 1.0f, 0.0f};
    };
    std::vector<Vec3> faceNormals(cornerCount / 3u);
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> edges;
    for (std::uint32_t t = 0u; t < cornerCount; t += 3u) {
        if ((t % 12288u) == 0u && cancelled && cancelled()) return false;
        const Vec3 a = ToVec3(mesh.positions[mesh.indices[t]]);
        const Vec3 b = ToVec3(mesh.positions[mesh.indices[t + 1u]]);
        const Vec3 c = ToVec3(mesh.positions[mesh.indices[t + 2u]]);
        faceNormals[t / 3u] = unit(Cross(b - a, c - a));
        for (std::uint32_t k = 0u; k < 3u; ++k) {
            edges[PackUndirected(mesh.indices[t + k], mesh.indices[t + (k + 1u) % 3u])].push_back(t + k);
        }
    }
    for (std::uint32_t q = 0u; q < quads.size(); ++q) {
        join(q * 6u, q * 6u + 3u);
        join(q * 6u + 2u, q * 6u + 4u);
    }
    const float cosine = preserveSharpEdges ? std::cos(std::clamp(sharpAngleDeg, 10.0f, 175.0f) * kPi / 180.0f) : -1.0f;
    std::size_t visited = 0u;
    for (const auto& entry : edges) {
        if ((visited++ % 4096u) == 0u && cancelled && cancelled()) return false;
        if (entry.second.size() != 2u) continue;
        const auto a = entry.second[0], b = entry.second[1];
        const auto an = a - a % 3u + (a + 1u) % 3u;
        const auto bn = b - b % 3u + (b + 1u) % 3u;
        if (mesh.indices[a] != mesh.indices[bn] || mesh.indices[an] != mesh.indices[b] ||
            Dot(faceNormals[a / 3u], faceNormals[b / 3u]) < cosine) continue;
        join(a, bn); join(an, b);
    }
    std::vector<Vec3> sums(cornerCount), firstNormal(cornerCount);
    std::vector<std::uint8_t> seen(cornerCount, 0u), planar(cornerCount, 1u);
    std::vector<std::uint32_t> groupCount(mesh.positions.size(), 0u);
    for (std::uint32_t i = 0u; i < cornerCount; ++i) {
        if ((i % 4096u) == 0u && cancelled && cancelled()) return false;
        const auto root = fans.Find(i), t = i - i % 3u, k = i % 3u;
        const Vec3 p = ToVec3(mesh.positions[mesh.indices[i]]);
        const Vec3 a = unit(ToVec3(mesh.positions[mesh.indices[t + (k + 1u) % 3u]]) - p);
        const Vec3 b = unit(ToVec3(mesh.positions[mesh.indices[t + (k + 2u) % 3u]]) - p);
        const float angle = std::atan2(Len(Cross(a, b)), std::clamp(Dot(a, b), -1.0f, 1.0f));
        sums[root] = sums[root] + faceNormals[t / 3u] * angle;
        if (!seen[root]) { seen[root] = 1u; firstNormal[root] = faceNormals[t / 3u]; ++groupCount[mesh.indices[i]]; }
        else if (Dot(firstNormal[root], faceNormals[t / 3u]) < 0.99999f) planar[root] = 0u;
    }
    std::vector<XMFLOAT3> positions, normals;
    std::vector<std::uint32_t> mapped(cornerCount, UINT32_MAX);
    positions.reserve(mesh.positions.size()); normals.reserve(mesh.positions.size());
    std::vector<std::uint32_t> firstVertex(mesh.positions.size(), UINT32_MAX);
    topologyRepresentatives.clear();
    for (std::uint32_t i = 0u; i < cornerCount; ++i) {
        if ((i % 4096u) == 0u && cancelled && cancelled()) return false;
        const auto root = fans.Find(i), source = mesh.indices[i];
        if (mapped[root] == UINT32_MAX) {
            mapped[root] = static_cast<std::uint32_t>(positions.size());
            if (firstVertex[source] == UINT32_MAX) firstVertex[source] = mapped[root];
            topologyRepresentatives.push_back(firstVertex[source]);
            positions.push_back(mesh.positions[source]);
            normals.push_back(planar[root] || groupCount[source] > 1u ? ToXM(unit(sums[root])) : mesh.normals[source]);
        }
        mesh.indices[i] = mapped[root];
    }
    mesh.positions = std::move(positions); mesh.normals = std::move(normals);
    for (std::uint32_t q = 0u; q < quads.size(); ++q) {
        const auto i = q * 6u;
        quads[q] = {mesh.indices[i], mesh.indices[i + 1u], mesh.indices[i + 2u], mesh.indices[i + 5u]};
    }
    const auto start = quads.size() * 6u;
    for (std::size_t t = 0u; t < triangles.size(); ++t) {
        const auto i = start + t * 3u;
        triangles[t] = {mesh.indices[i], mesh.indices[i + 1u], mesh.indices[i + 2u]};
    }
    return true;
}

bool InstantRemeshFacetFitsSource(const WorkingMesh& source,
                                 const std::array<XMFLOAT3, 3>& triangle, float maxSourceError) {
    SurfaceBvh bvh;
    bvh.Build(source.positions, source.indices);
    const std::array<Vec3, 3> q{ToVec3(triangle[0]), ToVec3(triangle[1]), ToVec3(triangle[2])};
    const Vec3 cross = Cross(q[1] - q[0], q[2] - q[0]);
    const double squared = static_cast<double>(cross.x) * cross.x +
        static_cast<double>(cross.y) * cross.y + static_cast<double>(cross.z) * cross.z;
    if (squared <= 0.0 || maxSourceError <= 0.0f) return false;
    return FacetSamplesFitSource(bvh, q, cross * static_cast<float>(1.0 / std::sqrt(squared)), maxSourceError);
}

bool InstantRemeshCollapsePreservesEmbedding(
    const WorkingMesh& mesh, std::uint32_t first, std::uint32_t second,
    XMFLOAT3 candidate, float rho) {
    if (first >= mesh.positions.size() || second >= mesh.positions.size() ||
        first == second || mesh.indices.size() < 3u || rho <= 0.0f) return false;
    GraphLevel level{};
    level.vCount = static_cast<std::uint32_t>(mesh.positions.size());
    for (const auto& p : mesh.positions) level.positions.push_back(ToVec3(p));
    level.normals.assign(level.vCount, Vec3{0.0f, 0.0f, 1.0f});
    SurfaceBvh bvh;
    bvh.Build(mesh.positions, mesh.indices);
    SurfaceContraction contraction(level, mesh.indices, bvh, rho, {});
    return contraction.ready && contraction.LinkAllows(first, second) &&
        contraction.GeometryAllows(first, second, ToVec3(candidate));
}

bool InstantRemeshImproveQualityForTesting(
    WorkingMesh& mesh, float rho, const OptimizeCancelFn& cancelled) {
    if (mesh.positions.empty() || mesh.indices.size() < 3u || mesh.indices.size() % 3u != 0u ||
        !std::isfinite(rho) || rho <= 0.0f ||
        mesh.positions.size() > static_cast<std::size_t>(UINT32_MAX)) return false;
    for (const std::uint32_t index : mesh.indices) {
        if (index >= mesh.positions.size()) return false;
    }

    GraphLevel level{};
    level.vCount = static_cast<std::uint32_t>(mesh.positions.size());
    level.positions.reserve(mesh.positions.size());
    for (const XMFLOAT3& position : mesh.positions) level.positions.push_back(ToVec3(position));
    level.normals.assign(level.vCount, Vec3{});
    for (std::size_t t = 0u; t < mesh.indices.size(); t += 3u) {
        const std::uint32_t a = mesh.indices[t], b = mesh.indices[t + 1u], c = mesh.indices[t + 2u];
        const Vec3 cross = Cross(level.positions[b] - level.positions[a], level.positions[c] - level.positions[a]);
        level.normals[a] = level.normals[a] + cross;
        level.normals[b] = level.normals[b] + cross;
        level.normals[c] = level.normals[c] + cross;
    }
    for (Vec3& normal : level.normals) normal = Normalize(normal, Vec3{0.0f, 0.0f, 1.0f});

    SurfaceBvh bvh;
    bvh.Build(mesh.positions, mesh.indices);
    SurfaceContraction surface(level, mesh.indices, bvh, rho, cancelled);
    if (!surface.ready || !ImproveRetopoTriangleQuality(surface, rho, cancelled) ||
        (cancelled && cancelled())) return false;

    std::vector<XMFLOAT3> positions;
    positions.reserve(surface.positions.size());
    for (const Vec3& position : surface.positions) positions.push_back(ToXM(position));
    std::vector<std::uint32_t> indices;
    indices.reserve(surface.liveFaces * 3u);
    for (std::uint32_t t = 0u; t < surface.faces.size(); ++t) {
        if (!surface.active[t]) continue;
        indices.insert(indices.end(), surface.faces[t].begin(), surface.faces[t].end());
    }
    if (indices.size() != surface.liveFaces * 3u || (cancelled && cancelled())) return false;
    mesh.positions.swap(positions);
    mesh.indices.swap(indices);
    InvalidateSourceCorrespondence(mesh);
    return true;
}

bool RunInstantRemesh(
    const WorkingMesh& input,
    const InstantRemeshOptions& options,
    InstantRemeshOutput& out,
    const OptimizeCancelFn& cancelled,
    const OptimizeProgressFn& progress) {
    if (options.symmetry == 6) {
        return RunInstantRemeshImpl<6>(input, options, out, cancelled, progress);
    }
    return RunInstantRemeshImpl<4>(input, options, out, cancelled, progress);
}

void MirrorAndWeldQuadTopology(
    WorkingMesh& mesh,
    std::vector<std::array<std::uint32_t, 4>>& quadFaces,
    std::vector<std::array<std::uint32_t, 3>>& triFaces,
    OptimizeSymmetryAxis axis,
    float planeCoord) {
    if (axis == OptimizeSymmetryAxis::None || mesh.positions.empty()) return;

    const float diag = ComputeBoundingDiagonal(mesh.positions);
    const float snapEps = diag * 5.0e-4f;
    const std::size_t origV = mesh.positions.size();
    std::vector<std::uint32_t> mirrorMap(origV, UINT32_MAX);

    mesh.positions.reserve(origV * 2u);
    mesh.normals.reserve(origV * 2u);

    for (std::size_t i = 0u; i < origV; ++i) {
        const XMFLOAT3 p = mesh.positions[i];
        const float c = GetAxisCoord(ToVec3(p), axis);
        if (std::abs(c - planeCoord) <= snapEps) {
            Vec3 vp = ToVec3(p);
            SetAxisCoord(vp, axis, planeCoord);
            mesh.positions[i] = ToXM(vp);
            mirrorMap[i] = static_cast<std::uint32_t>(i);
        } else {
            Vec3 vp = ToVec3(p);
            SetAxisCoord(vp, axis, 2.0f * planeCoord - c);
            Vec3 vn = i < mesh.normals.size() ? ToVec3(mesh.normals[i]) : Vec3{0.0f, 1.0f, 0.0f};
            SetAxisCoord(vn, axis, -GetAxisCoord(vn, axis));
            const std::uint32_t ni = static_cast<std::uint32_t>(mesh.positions.size());
            mesh.positions.push_back(ToXM(vp));
            mesh.normals.push_back(ToXM(Normalize(vn)));
            mirrorMap[i] = ni;
        }
    }

    const std::size_t origQuads = quadFaces.size();
    quadFaces.reserve(origQuads * 2u);
    for (std::size_t q = 0u; q < origQuads; ++q) {
        const auto& src = quadFaces[q];
        quadFaces.push_back({
            mirrorMap[src[0]],
            mirrorMap[src[3]],
            mirrorMap[src[2]],
            mirrorMap[src[1]],
        });
    }

    const std::size_t origTris = triFaces.size();
    triFaces.reserve(origTris * 2u);
    for (std::size_t t = 0u; t < origTris; ++t) {
        const auto& src = triFaces[t];
        triFaces.push_back({
            mirrorMap[src[0]],
            mirrorMap[src[2]],
            mirrorMap[src[1]],
        });
    }

    mesh.indices.clear();
    mesh.indices.reserve(quadFaces.size() * 6u + triFaces.size() * 3u);
    for (const auto& q : quadFaces) {
        mesh.indices.insert(mesh.indices.end(), {q[0], q[1], q[2], q[0], q[2], q[3]});
    }
    for (const auto& tf : triFaces) {
        mesh.indices.insert(mesh.indices.end(), {tf[0], tf[1], tf[2]});
    }
    mesh.triMaterials.assign(mesh.indices.size() / 3u, 0u);
    mesh.uvs.clear();
    mesh.hasValidUvs = false;
    // Reflected geometry needs an independent mapping to the original sheet.
    InvalidateSourceCorrespondence(mesh);
    RecomputeSmoothNormals(mesh);
}

namespace {

template <int S>
int ComputeEdgeGridDistImpl(
    XMFLOAT3 pi, XMFLOAT3 vi, XMFLOAT3 ni, XMFLOAT3 oi,
    XMFLOAT3 pj, XMFLOAT3 vj, XMFLOAT3 nj, XMFLOAT3 oj,
    float rho) noexcept {
    const Vec3 vpi = ToVec3(pi), vvi = ToVec3(vi), vni = Normalize(ToVec3(ni)), voi = Normalize(ToVec3(oi));
    const Vec3 vpj = ToVec3(pj), vvj = ToVec3(vj), vnj = Normalize(ToVec3(nj)), voj = Normalize(ToVec3(oj));
    std::pair<int, int> ti{}, tj{};
    CompatPositionExtrinsicWithShifts<S>(vpi, vvi, vni, voi, vpj, vvj, vnj, voj, rho, ti, tj);
    const int rotK = BestBasisRotationK<S>(vni, voi, vnj, voj);
    const auto rtj = UnimodularRotate<S>(rotK, tj.first, tj.second);
    return LatticeGridDist<S>(ti.first - rtj.first, ti.second - rtj.second);
}

} // namespace

int ComputeInstantRemeshEdgeGridDist(
    int symmetry,
    DirectX::XMFLOAT3 pi, DirectX::XMFLOAT3 vi, DirectX::XMFLOAT3 ni, DirectX::XMFLOAT3 oi,
    DirectX::XMFLOAT3 pj, DirectX::XMFLOAT3 vj, DirectX::XMFLOAT3 nj, DirectX::XMFLOAT3 oj,
    float rho) {
    if (symmetry == 6) {
        return ComputeEdgeGridDistImpl<6>(pi, vi, ni, oi, pj, vj, nj, oj, rho);
    }
    return ComputeEdgeGridDistImpl<4>(pi, vi, ni, oi, pj, vj, nj, oj, rho);
}

} // namespace qiewer::preview::optimize::detail
