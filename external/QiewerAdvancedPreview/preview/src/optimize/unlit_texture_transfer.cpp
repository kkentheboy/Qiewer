#include "unlit_texture_transfer_internal.h"
#include "mesh_cleanup_internal.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <execution>
#include <limits>
#include <memory>
#include <numeric>
#include <vector>

using namespace DirectX;

namespace qiewer::preview::optimize::detail {

namespace {

struct Vec3 final {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

inline Vec3 ToVec3(const XMFLOAT3& v) noexcept { return {v.x, v.y, v.z}; }
inline Vec3 operator+(const Vec3& a, const Vec3& b) noexcept { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 operator-(const Vec3& a, const Vec3& b) noexcept { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 operator*(const Vec3& a, float s) noexcept { return {a.x * s, a.y * s, a.z * s}; }
inline float Dot(const Vec3& a, const Vec3& b) noexcept { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 Cross(const Vec3& a, const Vec3& b) noexcept {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline float LenSq(const Vec3& a) noexcept { return Dot(a, a); }
inline Vec3 Normalize(const Vec3& a) noexcept {
    const float l2 = LenSq(a);
    if (l2 < 1.0e-18f) return {0.0f, 1.0f, 0.0f};
    const float inv = 1.0f / std::sqrt(l2);
    return {a.x * inv, a.y * inv, a.z * inv};
}
inline Vec3 MinV(const Vec3& a, const Vec3& b) noexcept {
    return {std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)};
}
inline Vec3 MaxV(const Vec3& a, const Vec3& b) noexcept {
    return {std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)};
}
inline float AxisV(const Vec3& v, int axis) noexcept {
    return axis == 0 ? v.x : (axis == 1 ? v.y : v.z);
}

struct Aabb final {
    Vec3 mn{FLT_MAX, FLT_MAX, FLT_MAX};
    Vec3 mx{-FLT_MAX, -FLT_MAX, -FLT_MAX};
    void Grow(const Vec3& p) noexcept { mn = MinV(mn, p); mx = MaxV(mx, p); }
    void Grow(const Aabb& b) noexcept { mn = MinV(mn, b.mn); mx = MaxV(mx, b.mx); }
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
    bool IntersectRay(const Vec3& orig, const Vec3& invDir, float tMin, float tMax) const noexcept {
        for (int a = 0; a < 3; ++a) {
            const float o = AxisV(orig, a);
            const float inv = AxisV(invDir, a);
            float t0 = (AxisV(mn, a) - o) * inv;
            float t1 = (AxisV(mx, a) - o) * inv;
            if (t0 > t1) std::swap(t0, t1);
            tMin = std::max(tMin, t0);
            tMax = std::min(tMax, t1);
            if (tMax < tMin) return false;
        }
        return true;
    }
};

struct SourceTri final {
    std::uint32_t i0 = 0u;
    std::uint32_t i1 = 0u;
    std::uint32_t i2 = 0u;
    std::uint32_t materialIndex = 0u;
    Vec3 p0{}, p1{}, p2{};
    Vec3 faceNormal{};
    Vec3 centroid{};
    Aabb box{};
};

struct BvhNode final {
    Aabb box{};
    std::uint32_t leftOrFirst = 0u;
    std::uint32_t rightOrCount = 0u; // if isLeaf: tri count; else: right child index
    bool isLeaf = false;
};

struct HitInfo final {
    std::uint32_t triIdx = UINT32_MAX;
    float u = 0.0f; // barycentric weight for p1
    float v = 0.0f; // barycentric weight for p2
    float dist = FLT_MAX;
    bool hit = false;
};

class TriangleBvh final {
public:
    void Build(const ModelData& source) {
        tris_.clear();
        nodes_.clear();

        auto pushTri = [&](std::uint32_t i0, std::uint32_t i1, std::uint32_t i2, std::uint32_t matIdx) {
            if (i0 >= source.vertices.size() || i1 >= source.vertices.size() || i2 >= source.vertices.size()) return;
            SourceTri t{};
            t.i0 = i0; t.i1 = i1; t.i2 = i2;
            t.materialIndex = matIdx;
            t.p0 = ToVec3(source.vertices[i0].position);
            t.p1 = ToVec3(source.vertices[i1].position);
            t.p2 = ToVec3(source.vertices[i2].position);
            t.faceNormal = Normalize(Cross(t.p1 - t.p0, t.p2 - t.p0));
            t.centroid = (t.p0 + t.p1 + t.p2) * (1.0f / 3.0f);
            t.box.Grow(t.p0); t.box.Grow(t.p1); t.box.Grow(t.p2);
            tris_.push_back(t);
        };

        if (!source.submeshes.empty()) {
            tris_.reserve(source.indices.size() / 3u);
            for (const auto& sm : source.submeshes) {
                const std::size_t end = std::min<std::size_t>(
                    source.indices.size(), static_cast<std::size_t>(sm.indexStart) + sm.indexCount);
                for (std::size_t i = sm.indexStart; i + 2u < end; i += 3u) {
                    pushTri(source.indices[i], source.indices[i + 1u], source.indices[i + 2u], sm.materialIndex);
                }
            }
        } else {
            tris_.reserve(source.indices.size() / 3u);
            for (std::size_t i = 0; i + 2u < source.indices.size(); i += 3u) {
                pushTri(source.indices[i], source.indices[i + 1u], source.indices[i + 2u], 0u);
            }
        }

        if (tris_.empty()) return;
        nodes_.reserve(tris_.size() * 2u);
        BuildRecursive(0u, static_cast<std::uint32_t>(tris_.size()));
    }

    const SourceTri& Tri(std::uint32_t idx) const noexcept { return tris_[idx]; }
    bool Empty() const noexcept { return nodes_.empty(); }

    // Cast bidirectional ray from `origin` along `+dir` and `-dir` within `maxDist`.
    // When `requireSameFacing` is true, rejects triangles facing away from `dir`
    // (dot(faceNormal, dir) < minNormalDot) so thin cloth front faces never grab
    // back faces or opposite folds.
    HitInfo RaycastBidirectional(
        const Vec3& origin,
        const Vec3& dir,
        float maxDist,
        bool requireSameFacing,
        float minNormalDot) const noexcept {
        HitInfo best{};
        if (nodes_.empty()) return best;

        auto castOne = [&](const Vec3& rayDir) {
            const Vec3 invDir{
                std::abs(rayDir.x) > 1.0e-12f ? (1.0f / rayDir.x) : 1.0e12f,
                std::abs(rayDir.y) > 1.0e-12f ? (1.0f / rayDir.y) : 1.0e12f,
                std::abs(rayDir.z) > 1.0e-12f ? (1.0f / rayDir.z) : 1.0e12f,
            };
            std::uint32_t stack[64];
            int sp = 0;
            stack[sp++] = 0u;
            while (sp > 0) {
                const BvhNode& node = nodes_[stack[--sp]];
                if (!node.box.IntersectRay(origin, invDir, 0.0f, std::min(maxDist, best.dist))) continue;
                if (node.isLeaf) {
                    const std::uint32_t end = node.leftOrFirst + node.rightOrCount;
                    for (std::uint32_t ti = node.leftOrFirst; ti < end; ++ti) {
                        const SourceTri& tri = tris_[ti];
                        if (requireSameFacing && Dot(tri.faceNormal, dir) < minNormalDot) continue;
                        // Moller-Trumbore ray-triangle intersection
                        const Vec3 e1 = tri.p1 - tri.p0;
                        const Vec3 e2 = tri.p2 - tri.p0;
                        const Vec3 pvec = Cross(rayDir, e2);
                        const float det = Dot(e1, pvec);
                        if (std::abs(det) < 1.0e-12f) continue;
                        const float invDet = 1.0f / det;
                        const Vec3 tvec = origin - tri.p0;
                        const float u = Dot(tvec, pvec) * invDet;
                        if (u < -1.0e-5f || u > 1.0f + 1.0e-5f) continue;
                        const Vec3 qvec = Cross(tvec, e1);
                        const float v = Dot(rayDir, qvec) * invDet;
                        if (v < -1.0e-5f || u + v > 1.0f + 1.0e-5f) continue;
                        const float t = Dot(e2, qvec) * invDet;
                        if (t >= 0.0f && t < best.dist && t <= maxDist) {
                            best.hit = true;
                            best.triIdx = ti;
                            best.u = std::clamp(u, 0.0f, 1.0f);
                            best.v = std::clamp(v, 0.0f, 1.0f - best.u);
                            best.dist = t;
                        }
                    }
                } else if (sp + 2 <= 64) {
                    stack[sp++] = node.rightOrCount;
                    stack[sp++] = node.leftOrFirst;
                }
            }
        };

        castOne(dir);
        castOne(dir * -1.0f);
        return best;
    }

    // Closest point on triangle fallback (guarantees zero black miss holes).
    HitInfo ClosestPoint(
        const Vec3& p,
        const Vec3& preferDir,
        bool requireSameFacing,
        float minNormalDot,
        float maxDistSq = FLT_MAX) const noexcept {
        HitInfo best{};
        if (nodes_.empty()) return best;
        float bestDistSq = maxDistSq;

        struct StackItem final {
            std::uint32_t nodeIdx;
            float boxDistSq;
        };
        StackItem stack[64];
        int sp = 0;
        stack[sp++] = {0u, nodes_[0].box.DistSqToPoint(p)};

        while (sp > 0) {
            const StackItem item = stack[--sp];
            if (item.boxDistSq >= bestDistSq) continue;
            const BvhNode& node = nodes_[item.nodeIdx];
            if (node.isLeaf) {
                const std::uint32_t end = node.leftOrFirst + node.rightOrCount;
                for (std::uint32_t ti = node.leftOrFirst; ti < end; ++ti) {
                    const SourceTri& tri = tris_[ti];
                    if (requireSameFacing && Dot(tri.faceNormal, preferDir) < minNormalDot) continue;
                    float u = 0.0f, v = 0.0f;
                    const float d2 = ClosestPointOnTriangle(p, tri.p0, tri.p1, tri.p2, u, v);
                    if (d2 < bestDistSq) {
                        bestDistSq = d2;
                        best.hit = true;
                        best.triIdx = ti;
                        best.u = u;
                        best.v = v;
                        best.dist = std::sqrt(d2);
                    }
                }
            } else if (sp + 2 <= 64) {
                const std::uint32_t left = node.leftOrFirst;
                const std::uint32_t right = node.rightOrCount;
                const float dl = nodes_[left].box.DistSqToPoint(p);
                const float dr = nodes_[right].box.DistSqToPoint(p);
                // Push farther child first so nearer child pops first for tighter pruning
                if (dl < dr) {
                    if (dr < bestDistSq) stack[sp++] = {right, dr};
                    if (dl < bestDistSq) stack[sp++] = {left, dl};
                } else {
                    if (dl < bestDistSq) stack[sp++] = {left, dl};
                    if (dr < bestDistSq) stack[sp++] = {right, dr};
                }
            }
        }
        return best;
    }

private:
    static float ClosestPointOnTriangle(
        const Vec3& p, const Vec3& a, const Vec3& b, const Vec3& c,
        float& outU, float& outV) noexcept {
        // Real-Time Collision Detection (Christer Ericson) Voronoi region projection
        const Vec3 ab = b - a;
        const Vec3 ac = c - a;
        const Vec3 ap = p - a;
        const float d1 = Dot(ab, ap);
        const float d2 = Dot(ac, ap);
        if (d1 <= 0.0f && d2 <= 0.0f) { outU = 0.0f; outV = 0.0f; return LenSq(p - a); }

        const Vec3 bp = p - b;
        const float d3 = Dot(ab, bp);
        const float d4 = Dot(ac, bp);
        if (d3 >= 0.0f && d4 <= d3) { outU = 1.0f; outV = 0.0f; return LenSq(p - b); }

        const float vc = d1 * d4 - d3 * d2;
        if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
            const float denom = d1 - d3;
            outU = denom > 1.0e-12f ? (d1 / denom) : 0.0f;
            outV = 0.0f;
            return LenSq(p - (a + ab * outU));
        }

        const Vec3 cp = p - c;
        const float d5 = Dot(ab, cp);
        const float d6 = Dot(ac, cp);
        if (d6 >= 0.0f && d5 <= d6) { outU = 0.0f; outV = 1.0f; return LenSq(p - c); }

        const float vb = d5 * d2 - d1 * d6;
        if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
            const float denom = d2 - d6;
            outU = 0.0f;
            outV = denom > 1.0e-12f ? (d2 / denom) : 0.0f;
            return LenSq(p - (a + ac * outV));
        }

        const float va = d3 * d6 - d5 * d4;
        if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
            const float denom = (d4 - d3) + (d5 - d6);
            const float w = denom > 1.0e-12f ? ((d4 - d3) / denom) : 0.0f;
            outU = 1.0f - w;
            outV = w;
            return LenSq(p - (b + (c - b) * w));
        }

        const float denom = 1.0f / std::max(va + vb + vc, 1.0e-12f);
        outU = vb * denom;
        outV = vc * denom;
        return LenSq(p - (a + ab * outU + ac * outV));
    }

    std::uint32_t BuildRecursive(std::uint32_t first, std::uint32_t count) {
        const std::uint32_t nodeIdx = static_cast<std::uint32_t>(nodes_.size());
        nodes_.push_back({});

        Aabb box{};
        Aabb centBox{};
        for (std::uint32_t i = first; i < first + count; ++i) {
            box.Grow(tris_[i].box);
            centBox.Grow(tris_[i].centroid);
        }
        nodes_[nodeIdx].box = box;

        if (count <= 4u) {
            nodes_[nodeIdx].leftOrFirst = first;
            nodes_[nodeIdx].rightOrCount = count;
            nodes_[nodeIdx].isLeaf = true;
            return nodeIdx;
        }

        const Vec3 ext = centBox.mx - centBox.mn;
        int axis = 0;
        if (ext.y > ext.x) axis = 1;
        if (ext.z > AxisV(ext, axis)) axis = 2;
        if (AxisV(ext, axis) < 1.0e-9f) {
            nodes_[nodeIdx].leftOrFirst = first;
            nodes_[nodeIdx].rightOrCount = count;
            nodes_[nodeIdx].isLeaf = true;
            return nodeIdx;
        }

        const float splitPos = 0.5f * (AxisV(centBox.mn, axis) + AxisV(centBox.mx, axis));
        auto midIt = std::partition(
            tris_.begin() + first,
            tris_.begin() + first + count,
            [&](const SourceTri& t) { return AxisV(t.centroid, axis) < splitPos; });
        std::uint32_t leftCount = static_cast<std::uint32_t>(midIt - (tris_.begin() + first));
        if (leftCount == 0u || leftCount == count) {
            leftCount = count / 2u;
            std::nth_element(
                tris_.begin() + first,
                tris_.begin() + first + leftCount,
                tris_.begin() + first + count,
                [&](const SourceTri& a, const SourceTri& b) {
                    return AxisV(a.centroid, axis) < AxisV(b.centroid, axis);
                });
        }

        const std::uint32_t leftChild = BuildRecursive(first, leftCount);
        const std::uint32_t rightChild = BuildRecursive(first + leftCount, count - leftCount);
        nodes_[nodeIdx].leftOrFirst = leftChild;
        nodes_[nodeIdx].rightOrCount = rightChild;
        nodes_[nodeIdx].isLeaf = false;
        return nodeIdx;
    }

    std::vector<SourceTri> tris_;
    std::vector<BvhNode> nodes_;
};

inline float ApplyWrap(float c, TextureWrap wrap) noexcept {
    if (!std::isfinite(c)) return 0.0f;
    switch (wrap) {
    case TextureWrap::Clamp:
        return std::clamp(c, 0.0f, 1.0f);
    case TextureWrap::Mirror: {
        const float f = std::floor(c);
        const float frac = c - f;
        const int ip = static_cast<int>(f);
        return (ip & 1) ? (1.0f - frac) : frac;
    }
    case TextureWrap::Repeat:
    default: {
        const float r = c - std::floor(c);
        return r < 0.0f ? (r + 1.0f) : r;
    }
    }
}

inline void TransformUv(const XMFLOAT2& uv0, const XMFLOAT2& uv1,
                        const TextureSamplingData& sp, float& outU, float& outV) noexcept {
    const XMFLOAT2& base = (sp.texCoord == 1u) ? uv1 : uv0;
    const float sx = base.x * sp.scale.x;
    const float sy = base.y * sp.scale.y;
    if (std::abs(sp.rotation) > 1.0e-6f) {
        const float cs = std::cos(sp.rotation);
        const float sn = std::sin(sp.rotation);
        outU = ApplyWrap(sx * cs - sy * sn + sp.offset.x, sp.wrapU);
        outV = ApplyWrap(sx * sn + sy * cs + sp.offset.y, sp.wrapV);
    } else {
        outU = ApplyWrap(sx + sp.offset.x, sp.wrapU);
        outV = ApplyWrap(sy + sp.offset.y, sp.wrapV);
    }
}

// Pure raw RGBA8 bilinear texture sample (returns 0..255 float per channel, ZERO gamma/lighting).
inline std::array<float, 4> SampleTextureRgba8(
    const TextureImageData& tex,
    float u,
    float v,
    TextureFilter filter) noexcept {
    if (tex.width <= 0 || tex.height <= 0 || tex.storage != TextureStorage::Rgba8 ||
        tex.rgba8.size() < static_cast<std::size_t>(tex.width) * static_cast<std::size_t>(tex.height) * 4u) {
        return {255.0f, 255.0f, 255.0f, 255.0f};
    }
    const int w = tex.width;
    const int h = tex.height;
    const auto fetch = [&](int x, int y) -> std::array<float, 4> {
        const int cx = std::clamp(x, 0, w - 1);
        const int cy = std::clamp(y, 0, h - 1);
        const std::size_t off = (static_cast<std::size_t>(cy) * static_cast<std::size_t>(w) +
                                 static_cast<std::size_t>(cx)) * 4u;
        return {
            static_cast<float>(tex.rgba8[off + 0u]),
            static_cast<float>(tex.rgba8[off + 1u]),
            static_cast<float>(tex.rgba8[off + 2u]),
            static_cast<float>(tex.rgba8[off + 3u]),
        };
    };

    if (filter == TextureFilter::Nearest) {
        const int ix = static_cast<int>(std::floor(u * static_cast<float>(w)));
        const int iy = static_cast<int>(std::floor(v * static_cast<float>(h)));
        return fetch(ix, iy);
    }

    const float fx = u * static_cast<float>(w) - 0.5f;
    const float fy = v * static_cast<float>(h) - 0.5f;
    const int x0 = static_cast<int>(std::floor(fx));
    const int y0 = static_cast<int>(std::floor(fy));
    const float tx = fx - static_cast<float>(x0);
    const float ty = fy - static_cast<float>(y0);
    const auto c00 = fetch(x0, y0);
    const auto c10 = fetch(x0 + 1, y0);
    const auto c01 = fetch(x0, y0 + 1);
    const auto c11 = fetch(x0 + 1, y0 + 1);

    std::array<float, 4> out{};
    for (int k = 0; k < 4; ++k) {
        const float top = c00[k] * (1.0f - tx) + c10[k] * tx;
        const float bot = c01[k] * (1.0f - tx) + c11[k] * tx;
        out[k] = top * (1.0f - ty) + bot * ty;
    }
    return out;
}

inline std::uint8_t FloatToU8(float v) noexcept {
    return static_cast<std::uint8_t>(std::clamp(std::lround(v), 0l, 255l));
}

// Iterative 8-neighbor edge padding (dilation) prevents dark/transparent mipmap seams along UV borders.
void DilateEdgePadding(
    std::vector<std::uint8_t>& rgba,
    const std::vector<std::uint8_t>& validMask,
    int width,
    int height,
    std::uint32_t paddingPx,
    const OptimizeCancelFn& cancelled) {
    if (paddingPx == 0u || width <= 0 || height <= 0) return;
    const std::size_t pixelCount = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    if (rgba.size() < pixelCount * 4u || validMask.size() < pixelCount) return;

    std::vector<std::uint8_t> maskA = validMask;
    std::vector<std::uint8_t> maskB(pixelCount, 0u);
    std::vector<std::uint8_t> dst = rgba;

    const std::uint32_t passes = std::min<std::uint32_t>(paddingPx, 64u);
    for (std::uint32_t pass = 0u; pass < passes; ++pass) {
        if (cancelled && cancelled()) return;
        bool anyFilled = false;
        maskB = maskA;
        for (int y = 0; y < height; ++y) {
            const std::size_t row = static_cast<std::size_t>(y) * static_cast<std::size_t>(width);
            for (int x = 0; x < width; ++x) {
                const std::size_t idx = row + static_cast<std::size_t>(x);
                if (maskA[idx]) continue;

                int sumR = 0, sumG = 0, sumB = 0, sumA = 0, count = 0;
                const int y0 = std::max(0, y - 1);
                const int y1 = std::min(height - 1, y + 1);
                const int x0 = std::max(0, x - 1);
                const int x1 = std::min(width - 1, x + 1);
                for (int ny = y0; ny <= y1; ++ny) {
                    const std::size_t nrow = static_cast<std::size_t>(ny) * static_cast<std::size_t>(width);
                    for (int nx = x0; nx <= x1; ++nx) {
                        const std::size_t nidx = nrow + static_cast<std::size_t>(nx);
                        if (!maskA[nidx]) continue;
                        const std::size_t o = nidx * 4u;
                        sumR += rgba[o + 0u];
                        sumG += rgba[o + 1u];
                        sumB += rgba[o + 2u];
                        sumA += rgba[o + 3u];
                        ++count;
                    }
                }
                if (count > 0) {
                    const std::size_t o = idx * 4u;
                    dst[o + 0u] = static_cast<std::uint8_t>(sumR / count);
                    dst[o + 1u] = static_cast<std::uint8_t>(sumG / count);
                    dst[o + 2u] = static_cast<std::uint8_t>(sumB / count);
                    dst[o + 3u] = static_cast<std::uint8_t>(sumA / count);
                    maskB[idx] = 1u;
                    anyFilled = true;
                }
            }
        }
        rgba.swap(dst);
        maskA.swap(maskB);
        if (!anyFilled) break;
    }
}

std::uint32_t ChooseTargetTextureEdge(const ModelTextureSummary& summary, const ModelOptimizeOptions& options) noexcept {
    std::uint32_t edge = options.targetTextureSize;
    if (edge == 0u) {
        edge = summary.maxTextureEdge > 0u ? summary.maxTextureEdge : 2048u;
    }
    if (edge <= 512u) return 512u;
    if (edge <= 1024u) return 1024u;
    if (edge <= 2048u) return 2048u;
    return 4096u;
}

} // namespace

bool TransferTexturesUnlit(
    const ModelData& sourceHigh,
    ModelData& targetLow,
    const ModelTextureSummary& summary,
    const ModelOptimizeOptions& options,
    std::uint32_t& outBakedWidth,
    std::uint32_t& outBakedHeight,
    std::wstring& error,
    const OptimizeCancelFn& cancelled,
    const OptimizeProgressFn& progress) {
    outBakedWidth = 0u;
    outBakedHeight = 0u;

    if (sourceHigh.empty() || targetLow.empty()) {
        error = L"贴图迁移失败：源模型或目标模型为空。";
        return false;
    }

    const std::uint32_t texEdge = ChooseTargetTextureEdge(summary, options);
    const int texW = static_cast<int>(texEdge);
    const int texH = static_cast<int>(texEdge);
    const std::size_t pixelCount = static_cast<std::size_t>(texW) * static_cast<std::size_t>(texH);

    const bool doBase = options.bakeBaseColor && summary.HasChannel(kTexChannelBaseColor);
    const bool doMR = options.bakeMetallicRoughness &&
                      (summary.HasChannel(kTexChannelRoughness) || summary.HasChannel(kTexChannelMetallic));
    const bool doAo = options.bakeAo && summary.HasChannel(kTexChannelAo);
    const bool doOpacity = options.bakeOpacity && summary.HasChannel(kTexChannelOpacity);
    const bool doNormal = options.bakeNormal;

    if (!doBase && !doMR && !doAo && !doOpacity && !doNormal) {
        return true;
    }

    if (progress) progress(ModelOptimizeStage::TextureBake, 0.05f, L"正在构建原模型空间加速结构 (BVH)…");
    TriangleBvh bvh;
    bvh.Build(sourceHigh);
    if (bvh.Empty()) {
        error = L"贴图迁移失败：无法为原模型构建 BVH。";
        return false;
    }
    if (cancelled && cancelled()) {
        error = L"用户已取消优化。";
        return false;
    }

    // Compute source bounding diagonal for adaptive ray distance bounds
    const Vec3 bmin = ToVec3(sourceHigh.boundsMin);
    const Vec3 bmax = ToVec3(sourceHigh.boundsMax);
    const float diag = std::max(1.0e-4f, std::sqrt(LenSq(bmax - bmin)));

    // Prepare output texture buffers (initialized to neutral defaults)
    auto makeTex = [&](std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a, const wchar_t* label) {
        auto t = std::make_shared<TextureImageData>();
        t->width = texW;
        t->height = texH;
        t->storage = TextureStorage::Rgba8;
        t->sourceLabel = label;
        t->rgba8.resize(pixelCount * 4u);
        for (std::size_t i = 0; i < pixelCount; ++i) {
            t->rgba8[i * 4u + 0u] = r;
            t->rgba8[i * 4u + 1u] = g;
            t->rgba8[i * 4u + 2u] = b;
            t->rgba8[i * 4u + 3u] = a;
        }
        return t;
    };

    TextureImagePtr bakedBase = doBase ? makeTex(0u, 0u, 0u, 255u, L"BakedBaseColor") : nullptr;
    // Packed MetallicRoughness (glTF standard: R=AO or 255, G=Roughness, B=Metallic, A=255)
    TextureImagePtr bakedMR = (doMR || doAo) ? makeTex(255u, 140u, 0u, 255u, L"BakedMetallicRoughness") : nullptr;
    TextureImagePtr bakedNormal = doNormal ? makeTex(128u, 128u, 255u, 255u, L"BakedNormal") : nullptr;
    TextureImagePtr bakedOpacity = doOpacity ? makeTex(255u, 255u, 255u, 255u, L"BakedOpacity") : nullptr;
    std::vector<std::uint8_t> validMask(pixelCount, 0u);

    // Precompute low-poly UV triangle bounding boxes for fast scanline tile binning
    struct TargetTri final {
        std::uint32_t i0 = 0u;
        std::uint32_t i1 = 0u;
        std::uint32_t i2 = 0u;
        float u0 = 0.0f, v0 = 0.0f;
        float u1 = 0.0f, v1 = 0.0f;
        float u2 = 0.0f, v2 = 0.0f;
        float invArea2 = 0.0f;
        float localRayMax = 0.0f;
        int minX = 0, maxX = -1, minY = 0, maxY = -1;
    };

    const std::size_t lowTriCount = targetLow.indices.size() / 3u;
    std::vector<TargetTri> targetTris;
    targetTris.reserve(lowTriCount);

    constexpr int kBandHeight = 64;
    const int numBands = (texH + kBandHeight - 1) / kBandHeight;
    std::vector<std::vector<std::uint32_t>> bandTris(static_cast<std::size_t>(numBands));

    for (std::size_t t = 0; t < lowTriCount; ++t) {
        const std::uint32_t i0 = targetLow.indices[t * 3u + 0u];
        const std::uint32_t i1 = targetLow.indices[t * 3u + 1u];
        const std::uint32_t i2 = targetLow.indices[t * 3u + 2u];
        if (i0 >= targetLow.vertices.size() || i1 >= targetLow.vertices.size() || i2 >= targetLow.vertices.size()) continue;
        const Vertex& va = targetLow.vertices[i0];
        const Vertex& vb = targetLow.vertices[i1];
        const Vertex& vc = targetLow.vertices[i2];

        TargetTri tt{};
        tt.i0 = i0; tt.i1 = i1; tt.i2 = i2;
        tt.u0 = va.uv0.x * static_cast<float>(texW); tt.v0 = va.uv0.y * static_cast<float>(texH);
        tt.u1 = vb.uv0.x * static_cast<float>(texW); tt.v1 = vb.uv0.y * static_cast<float>(texH);
        tt.u2 = vc.uv0.x * static_cast<float>(texW); tt.v2 = vc.uv0.y * static_cast<float>(texH);
        const float area2 = (tt.u1 - tt.u0) * (tt.v2 - tt.v0) - (tt.u2 - tt.u0) * (tt.v1 - tt.v0);
        if (std::abs(area2) < 1.0e-8f) continue;
        tt.invArea2 = 1.0f / area2;

        // Adaptive ray max distance based on local low-poly edge length (prevents piercing thin double-sided cloth!)
        const float e0 = std::sqrt(LenSq(ToVec3(vb.position) - ToVec3(va.position)));
        const float e1 = std::sqrt(LenSq(ToVec3(vc.position) - ToVec3(vb.position)));
        const float e2 = std::sqrt(LenSq(ToVec3(va.position) - ToVec3(vc.position)));
        const float avgEdge = (e0 + e1 + e2) * (1.0f / 3.0f);
        tt.localRayMax = std::clamp(avgEdge * 0.65f, diag * 0.0012f, diag * 0.012f);

        tt.minX = std::clamp(static_cast<int>(std::floor(std::min({tt.u0, tt.u1, tt.u2}))), 0, texW - 1);
        tt.maxX = std::clamp(static_cast<int>(std::ceil(std::max({tt.u0, tt.u1, tt.u2}))), 0, texW - 1);
        tt.minY = std::clamp(static_cast<int>(std::floor(std::min({tt.v0, tt.v1, tt.v2}))), 0, texH - 1);
        tt.maxY = std::clamp(static_cast<int>(std::ceil(std::max({tt.v0, tt.v1, tt.v2}))), 0, texH - 1);
        if (tt.minX > tt.maxX || tt.minY > tt.maxY) continue;

        const std::uint32_t id = static_cast<std::uint32_t>(targetTris.size());
        targetTris.push_back(tt);
        const int b0 = tt.minY / kBandHeight;
        const int b1 = tt.maxY / kBandHeight;
        for (int b = b0; b <= b1; ++b) {
            bandTris[static_cast<std::size_t>(b)].push_back(id);
        }
    }

    if (progress) progress(ModelOptimizeStage::TextureBake, 0.15f, L"正在无光影迁移 PBR 贴图通道…");

    std::atomic<int> doneBands{0};
    std::atomic<bool> cancelFlag{false};

    const bool useAntiBleed = options.antiBleedNormalFilter;
    std::vector<int> bandIndices(static_cast<std::size_t>(std::max(0, numBands)));
    std::iota(bandIndices.begin(), bandIndices.end(), 0);

    // Execute band rasterization via C++17 parallel algorithm (OS threadpool) so
    // PreviewCore never owns or schedules raw threads directly.
    std::for_each(std::execution::par, bandIndices.begin(), bandIndices.end(), [&](int band) {
            if (cancelFlag.load(std::memory_order_relaxed)) return;
            if (cancelled && cancelled()) {
                cancelFlag.store(true, std::memory_order_relaxed);
                return;
            }

            const int bandY0 = band * kBandHeight;
            const int bandY1 = std::min(texH - 1, bandY0 + kBandHeight - 1);
            const auto& triList = bandTris[static_cast<std::size_t>(band)];

            for (std::uint32_t tid : triList) {
                const TargetTri& tt = targetTris[tid];
                const Vertex& va = targetLow.vertices[tt.i0];
                const Vertex& vb = targetLow.vertices[tt.i1];
                const Vertex& vc = targetLow.vertices[tt.i2];

                const Vec3 pA = ToVec3(va.position), pB = ToVec3(vb.position), pC = ToVec3(vc.position);
                const Vec3 nA = ToVec3(va.normal),   nB = ToVec3(vb.normal),   nC = ToVec3(vc.normal);
                const Vec3 tA{va.tangent.x, va.tangent.y, va.tangent.z};
                const Vec3 tB{vb.tangent.x, vb.tangent.y, vb.tangent.z};
                const Vec3 tC{vc.tangent.x, vc.tangent.y, vc.tangent.z};
                const float hand = va.tangent.w < 0.0f ? -1.0f : 1.0f;

                const int yStart = std::max(bandY0, tt.minY);
                const int yEnd = std::min(bandY1, tt.maxY);

                for (int y = yStart; y <= yEnd; ++y) {
                    const float py = static_cast<float>(y) + 0.5f;
                    const std::size_t rowOff = static_cast<std::size_t>(y) * static_cast<std::size_t>(texW);
                    for (int x = tt.minX; x <= tt.maxX; ++x) {
                        const float px = static_cast<float>(x) + 0.5f;
                        const float w0 = ((tt.u1 - px) * (tt.v2 - py) - (tt.u2 - px) * (tt.v1 - py)) * tt.invArea2;
                        const float w1 = ((tt.u2 - px) * (tt.v0 - py) - (tt.u0 - px) * (tt.v2 - py)) * tt.invArea2;
                        const float w2 = 1.0f - w0 - w1;
                        if (w0 < -1.0e-4f || w1 < -1.0e-4f || w2 < -1.0e-4f) continue;

                        const std::size_t pidx = rowOff + static_cast<std::size_t>(x);
                        if (validMask[pidx]) continue;

                        const float cw0 = std::clamp(w0, 0.0f, 1.0f);
                        const float cw1 = std::clamp(w1, 0.0f, 1.0f);
                        const float cw2 = std::max(0.0f, 1.0f - cw0 - cw1);

                        const Vec3 lowPos = pA * cw0 + pB * cw1 + pC * cw2;
                        const Vec3 lowN = Normalize(nA * cw0 + nB * cw1 + nC * cw2);

                        // Stage 1: Anti-bleed normal-aligned short bidirectional raycast
                        HitInfo hit = bvh.RaycastBidirectional(lowPos, lowN, tt.localRayMax, useAntiBleed, 0.2f);
                        // Stage 2: Closest point fallback preferring same-facing triangles
                        if (!hit.hit && useAntiBleed) {
                            hit = bvh.ClosestPoint(lowPos, lowN, true, 0.1f, tt.localRayMax * tt.localRayMax * 9.0f);
                        }
                        // Stage 3: Unconstrained closest point fallback (guarantees filled holes never turn black!)
                        if (!hit.hit) {
                            hit = bvh.ClosestPoint(lowPos, lowN, false, -1.0f);
                        }
                        if (!hit.hit) continue;

                        const SourceTri& st = bvh.Tri(hit.triIdx);
                        const Vertex& sa = sourceHigh.vertices[st.i0];
                        const Vertex& sb = sourceHigh.vertices[st.i1];
                        const Vertex& sc = sourceHigh.vertices[st.i2];
                        const float bu = hit.u;
                        const float bv = hit.v;
                        const float bw = 1.0f - bu - bv;

                        const XMFLOAT2 srcUv0{
                            sa.uv0.x * bw + sb.uv0.x * bu + sc.uv0.x * bv,
                            sa.uv0.y * bw + sb.uv0.y * bu + sc.uv0.y * bv,
                        };
                        const XMFLOAT2 srcUv1{
                            sa.uv1.x * bw + sb.uv1.x * bu + sc.uv1.x * bv,
                            sa.uv1.y * bw + sb.uv1.y * bu + sc.uv1.y * bv,
                        };

                        const std::uint32_t matIdx = st.materialIndex < sourceHigh.materials.size()
                            ? st.materialIndex : 0u;
                        const MaterialData& smat = sourceHigh.materials[matIdx];
                        const std::size_t outOff = pidx * 4u;

                        // 1. BaseColor: pure unlit sRGB pixel transfer (or material baseColor factor)
                        if (bakedBase) {
                            if (smat.baseColorTexture && !smat.baseColorTexture->empty() &&
                                smat.baseColorTexture->storage == TextureStorage::Rgba8) {
                                float u = 0.0f, v = 0.0f;
                                TransformUv(srcUv0, srcUv1, smat.baseColorSampling, u, v);
                                const auto c = SampleTextureRgba8(*smat.baseColorTexture, u, v, smat.baseColorSampling.filter);
                                bakedBase->rgba8[outOff + 0u] = FloatToU8(c[0]);
                                bakedBase->rgba8[outOff + 1u] = FloatToU8(c[1]);
                                bakedBase->rgba8[outOff + 2u] = FloatToU8(c[2]);
                                bakedBase->rgba8[outOff + 3u] = FloatToU8(c[3]);
                            } else {
                                // Convert linear scalar material factor -> sRGB byte
                                auto linToSrgb = [](float x) -> std::uint8_t {
                                    x = std::clamp(x, 0.0f, 1.0f);
                                    const float s = x <= 0.0031308f ? x * 12.92f : 1.055f * std::pow(x, 1.0f / 2.4f) - 0.055f;
                                    return FloatToU8(s * 255.0f);
                                };
                                bakedBase->rgba8[outOff + 0u] = linToSrgb(smat.baseColor.x);
                                bakedBase->rgba8[outOff + 1u] = linToSrgb(smat.baseColor.y);
                                bakedBase->rgba8[outOff + 2u] = linToSrgb(smat.baseColor.z);
                                bakedBase->rgba8[outOff + 3u] = FloatToU8(smat.baseColor.w * 255.0f);
                            }
                        }

                        // 2. MetallicRoughness (+ AO packed in R): pure linear unlit transfer
                        if (bakedMR) {
                            float aoVal = smat.ao * 255.0f;
                            if (doAo && smat.aoTexture && !smat.aoTexture->empty() &&
                                smat.aoTexture->storage == TextureStorage::Rgba8) {
                                float u = 0.0f, v = 0.0f;
                                TransformUv(srcUv0, srcUv1, smat.aoSampling, u, v);
                                const auto c = SampleTextureRgba8(*smat.aoTexture, u, v, smat.aoSampling.filter);
                                aoVal = c[std::min<int>(3, smat.aoSampling.channel)];
                            }
                            float roughVal = smat.roughness * 255.0f;
                            if (doMR && smat.roughnessTexture && !smat.roughnessTexture->empty() &&
                                smat.roughnessTexture->storage == TextureStorage::Rgba8) {
                                float u = 0.0f, v = 0.0f;
                                TransformUv(srcUv0, srcUv1, smat.roughnessSampling, u, v);
                                const auto c = SampleTextureRgba8(*smat.roughnessTexture, u, v, smat.roughnessSampling.filter);
                                roughVal = c[std::min<int>(3, smat.roughnessSampling.channel)];
                            }
                            float metalVal = smat.metallic * 255.0f;
                            if (doMR && smat.metallicTexture && !smat.metallicTexture->empty() &&
                                smat.metallicTexture->storage == TextureStorage::Rgba8) {
                                float u = 0.0f, v = 0.0f;
                                TransformUv(srcUv0, srcUv1, smat.metallicSampling, u, v);
                                const auto c = SampleTextureRgba8(*smat.metallicTexture, u, v, smat.metallicSampling.filter);
                                metalVal = c[std::min<int>(3, smat.metallicSampling.channel)];
                            }
                            bakedMR->rgba8[outOff + 0u] = FloatToU8(aoVal);
                            bakedMR->rgba8[outOff + 1u] = FloatToU8(roughVal);
                            bakedMR->rgba8[outOff + 2u] = FloatToU8(metalVal);
                            bakedMR->rgba8[outOff + 3u] = 255u;
                        }

                        // 3. Opacity: pure unlit linear transfer
                        if (bakedOpacity) {
                            float opVal = smat.opacity * 255.0f;
                            if (smat.opacityTexture && !smat.opacityTexture->empty() &&
                                smat.opacityTexture->storage == TextureStorage::Rgba8) {
                                float u = 0.0f, v = 0.0f;
                                TransformUv(srcUv0, srcUv1, smat.opacitySampling, u, v);
                                const auto c = SampleTextureRgba8(*smat.opacityTexture, u, v, smat.opacitySampling.filter);
                                opVal = c[std::min<int>(3, smat.opacitySampling.channel)];
                            }
                            const std::uint8_t opByte = FloatToU8(opVal);
                            bakedOpacity->rgba8[outOff + 0u] = opByte;
                            bakedOpacity->rgba8[outOff + 1u] = opByte;
                            bakedOpacity->rgba8[outOff + 2u] = opByte;
                            bakedOpacity->rgba8[outOff + 3u] = 255u;
                        }

                        // 4. Tangent-space Normal Map: captures BOTH high-poly geometry detail AND source normal map
                        if (bakedNormal) {
                            Vec3 highN = Normalize(ToVec3(sa.normal) * bw + ToVec3(sb.normal) * bu + ToVec3(sc.normal) * bv);
                            if (smat.normalTexture && !smat.normalTexture->empty() &&
                                smat.normalTexture->storage == TextureStorage::Rgba8) {
                                float u = 0.0f, v = 0.0f;
                                TransformUv(srcUv0, srcUv1, smat.normalSampling, u, v);
                                const auto c = SampleTextureRgba8(*smat.normalTexture, u, v, smat.normalSampling.filter);
                                Vec3 nt{
                                    (c[0] / 255.0f) * 2.0f - 1.0f,
                                    (c[1] / 255.0f) * 2.0f - 1.0f,
                                    (c[2] / 255.0f) * 2.0f - 1.0f,
                                };
                                nt.x *= smat.normalScale;
                                nt.y *= smat.normalScale * smat.normalYSign;
                                nt = Normalize(nt);

                                Vec3 srcT = Vec3{sa.tangent.x, sa.tangent.y, sa.tangent.z} * bw +
                                            Vec3{sb.tangent.x, sb.tangent.y, sb.tangent.z} * bu +
                                            Vec3{sc.tangent.x, sc.tangent.y, sc.tangent.z} * bv;
                                srcT = srcT - highN * Dot(highN, srcT);
                                if (LenSq(srcT) > 1.0e-10f) {
                                    srcT = Normalize(srcT);
                                    const float srcHand = sa.tangent.w < 0.0f ? -1.0f : 1.0f;
                                    const Vec3 srcB = Normalize(Cross(highN, srcT)) * srcHand;
                                    highN = Normalize(srcT * nt.x + srcB * nt.y + highN * nt.z);
                                }
                            }

                            // Project world-space `highN` into low-poly tangent space (matches preview_renderer.cpp:174-177)
                            Vec3 lowT = tA * cw0 + tB * cw1 + tC * cw2;
                            lowT = lowT - lowN * Dot(lowN, lowT);
                            if (LenSq(lowT) < 1.0e-10f) {
                                const Vec3 axis = std::abs(lowN.y) < 0.9f ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
                                lowT = Normalize(Cross(axis, lowN));
                            } else {
                                lowT = Normalize(lowT);
                            }
                            const Vec3 lowB = Normalize(Cross(lowN, lowT)) * hand;

                            const float tx = Dot(highN, lowT);
                            const float ty = Dot(highN, lowB);
                            const float tz = Dot(highN, lowN);
                            const Vec3 enc = Normalize(Vec3{tx, ty, std::max(tz, 0.01f)});
                            bakedNormal->rgba8[outOff + 0u] = FloatToU8((enc.x * 0.5f + 0.5f) * 255.0f);
                            bakedNormal->rgba8[outOff + 1u] = FloatToU8((enc.y * 0.5f + 0.5f) * 255.0f);
                            bakedNormal->rgba8[outOff + 2u] = FloatToU8((enc.z * 0.5f + 0.5f) * 255.0f);
                            bakedNormal->rgba8[outOff + 3u] = 255u;
                        }

                        validMask[pidx] = 1u;
                    }
                }
            }

            const int finished = doneBands.fetch_add(1, std::memory_order_relaxed) + 1;
            if (progress && (finished == numBands || (finished & 3) == 0)) {
                const float frac = 0.15f + 0.65f * (static_cast<float>(finished) / static_cast<float>(numBands));
                progress(ModelOptimizeStage::TextureBake, frac, L"正在无光影迁移 PBR 贴图通道…");
            }
    });

    if (cancelFlag.load(std::memory_order_relaxed) || (cancelled && cancelled())) {
        error = L"用户已取消优化。";
        return false;
    }

    if (progress) progress(ModelOptimizeStage::TextureBake, 0.85f, L"正在执行贴图边缘外扩 (Edge Padding)…");
    if (bakedBase) DilateEdgePadding(bakedBase->rgba8, validMask, texW, texH, options.edgePaddingPx, cancelled);
    if (bakedMR) DilateEdgePadding(bakedMR->rgba8, validMask, texW, texH, options.edgePaddingPx, cancelled);
    if (bakedNormal) DilateEdgePadding(bakedNormal->rgba8, validMask, texW, texH, options.edgePaddingPx, cancelled);
    if (bakedOpacity) DilateEdgePadding(bakedOpacity->rgba8, validMask, texW, texH, options.edgePaddingPx, cancelled);

    if (cancelled && cancelled()) {
        error = L"用户已取消优化。";
        return false;
    }

    // Bind unified clean PBR material to targetLow (pick the active material referenced by sourceHigh)
    MaterialData dstMat{};
    std::size_t primaryMatIdx = 0u;
    if (!sourceHigh.submeshes.empty() && sourceHigh.submeshes[0].materialIndex < sourceHigh.materials.size()) {
        primaryMatIdx = sourceHigh.submeshes[0].materialIndex;
    } else if (sourceHigh.materials.size() > 1u &&
               (!sourceHigh.materials[0].baseColorTexture && sourceHigh.materials[1].baseColorTexture)) {
        primaryMatIdx = 1u;
    }
    if (primaryMatIdx < sourceHigh.materials.size()) {
        const MaterialData& sm0 = sourceHigh.materials[primaryMatIdx];
        dstMat.alphaMode = sm0.alphaMode;
        dstMat.alphaCutoff = sm0.alphaCutoff;
        dstMat.doubleSided = sm0.doubleSided;
        dstMat.baseColor = doBase ? XMFLOAT4{1.0f, 1.0f, 1.0f, 1.0f} : sm0.baseColor;
        dstMat.roughness = doMR ? 1.0f : sm0.roughness;
        dstMat.metallic = doMR ? 1.0f : sm0.metallic;
        dstMat.ao = doAo ? 1.0f : sm0.ao;
        dstMat.opacity = doOpacity ? 1.0f : sm0.opacity;
    }
    dstMat.normalScale = 1.0f;
    dstMat.normalYSign = 1.0f;

    dstMat.baseColorTexture = bakedBase;
    dstMat.normalTexture = bakedNormal;
    if (bakedMR) {
        if (doMR) {
            dstMat.roughnessTexture = bakedMR;
            dstMat.roughnessSampling.channel = 1u; // Green
            dstMat.metallicTexture = bakedMR;
            dstMat.metallicSampling.channel = 2u;  // Blue
        }
        if (doAo) {
            dstMat.aoTexture = bakedMR;
            dstMat.aoSampling.channel = 0u;        // Red
        }
    }
    dstMat.opacityTexture = bakedOpacity;

    targetLow.materials.clear();
    targetLow.materials.push_back(std::move(dstMat));
    targetLow.submeshes.clear();
    targetLow.submeshes.push_back({0u, static_cast<std::uint32_t>(targetLow.indices.size()), 0u, {}});

    outBakedWidth = texEdge;
    outBakedHeight = texEdge;
    if (progress) progress(ModelOptimizeStage::TextureBake, 1.0f, L"贴图迁移完成");
    return true;
}

} // namespace qiewer::preview::optimize::detail
