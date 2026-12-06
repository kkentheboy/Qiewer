#include "quadwild_core_internal.h"

#include <Eigen/IterativeLinearSolvers>
#include <Eigen/Sparse>

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <queue>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace qiewer::preview::optimize::detail::quadwild {
namespace {

constexpr std::uint32_t kInvalid = UINT32_MAX;
constexpr double kPi = 3.141592653589793238462643383279502884;
constexpr double kTwoPi = 2.0 * kPi;
constexpr double kAreaRelativeTolerance = 1.0e-24;
constexpr double kFanIndexTolerance = 1.0e-5;
constexpr double kFieldMagnitudeTolerance = 1.0e-10;
constexpr std::size_t kCancelCheckStride = 1024u;

using Complex = std::complex<double>;
using SparseMatrix = Eigen::SparseMatrix<Complex, Eigen::ColMajor, Eigen::Index>;
using Triplet = Eigen::Triplet<Complex, Eigen::Index>;

std::uint64_t PackUndirectedEdge(std::uint32_t a, std::uint32_t b) noexcept {
    const std::uint32_t lo = std::min(a, b);
    const std::uint32_t hi = std::max(a, b);
    return (static_cast<std::uint64_t>(lo) << 32u) | static_cast<std::uint64_t>(hi);
}

Point3 ToPoint3(const DirectX::XMFLOAT3& p) noexcept {
    return {static_cast<double>(p.x), static_cast<double>(p.y), static_cast<double>(p.z)};
}

Point3 Subtract(const Point3& a, const Point3& b) noexcept {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}

Point3 Cross(const Point3& a, const Point3& b) noexcept {
    return {a[1] * b[2] - a[2] * b[1],
            a[2] * b[0] - a[0] * b[2],
            a[0] * b[1] - a[1] * b[0]};
}

double Dot(const Point3& a, const Point3& b) noexcept {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

Point3 Scale(const Point3& p, double s) noexcept {
    return {p[0] * s, p[1] * s, p[2] * s};
}

double LengthSquared(const Point3& p) noexcept {
    return Dot(p, p);
}

double Length(const Point3& p) noexcept {
    return std::sqrt(LengthSquared(p));
}

bool IsFinite(const Point3& p) noexcept {
    return std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]);
}

double WrapPeriod(double angle, double period) noexcept {
    if (!std::isfinite(angle) || !std::isfinite(period) || period <= 0.0) return angle;
    return angle - period * std::floor((angle + 0.5 * period) / period);
}

bool IsCancelled(const OptimizeCancelFn& cancelled) {
    return cancelled && cancelled();
}

void EmitProgress(const OptimizeProgressFn& progress, double fraction, const wchar_t* label) {
    if (!progress) return;
    progress(ModelOptimizeStage::Retopo,
             static_cast<float>(std::clamp(fraction, 0.0, 1.0)), label);
}

bool BuildFaceFrame(const WorkingMesh& mesh, std::uint32_t face,
                    FaceFrame& output, std::wstring& error) {
    const std::size_t base = static_cast<std::size_t>(face) * 3u;
    const std::uint32_t vertexIds[3]{
        mesh.indices[base], mesh.indices[base + 1u], mesh.indices[base + 2u]};
    const Point3 p[3]{
        ToPoint3(mesh.positions[vertexIds[0]]),
        ToPoint3(mesh.positions[vertexIds[1]]),
        ToPoint3(mesh.positions[vertexIds[2]])};
    const Point3 e01 = Subtract(p[1], p[0]);
    const Point3 e12 = Subtract(p[2], p[1]);
    const Point3 e20 = Subtract(p[0], p[2]);
    const double edgeSq[3]{LengthSquared(e01), LengthSquared(e12), LengthSquared(e20)};
    const double longestSq = std::max({edgeSq[0], edgeSq[1], edgeSq[2]});
    const Point3 rawNormal = Cross(e01, Subtract(p[2], p[0]));
    const double normalSq = LengthSquared(rawNormal);
    if (!std::isfinite(longestSq) || longestSq <= 0.0 ||
        !std::isfinite(normalSq) ||
        normalSq <= longestSq * longestSq * kAreaRelativeTolerance) {
        error = L"QuadWild 拓扑包含零面积或数值退化三角形。";
        return false;
    }

    const double normalLength = std::sqrt(normalSq);
    const Point3 normal = Scale(rawNormal, 1.0 / normalLength);
    const Point3 directedEdges[3]{e01, e12, e20};
    const std::size_t longestEdge = static_cast<std::size_t>(
        std::max_element(edgeSq, edgeSq + 3) - edgeSq);
    const Point3 axisU = Scale(directedEdges[longestEdge], 1.0 / std::sqrt(longestSq));
    const Point3 axisV = Cross(normal, axisU);
    const double axisVSq = LengthSquared(axisV);
    if (!IsFinite(normal) || !IsFinite(axisU) || !IsFinite(axisV) ||
        !std::isfinite(axisVSq) || axisVSq < 0.999999) {
        error = L"QuadWild 无法为源三角形建立稳定的局部切平面。";
        return false;
    }

    output.normal = normal;
    output.axisU = axisU;
    output.axisV = axisV;
    output.area = 0.5 * normalLength;
    return std::isfinite(output.area) && output.area > 0.0;
}

double EdgeAngleInFrame(const FaceFrame& frame, const Point3& edgeDirection) noexcept {
    return std::atan2(Dot(edgeDirection, frame.axisV), Dot(edgeDirection, frame.axisU));
}

bool ValidateTrackedInput(const WorkingMesh& mesh, const FieldOptions& options,
                          std::uint32_t& outFaceCount, std::wstring& error,
                          const OptimizeCancelFn& cancelled) {
    if (IsCancelled(cancelled)) {
        error = L"QuadWild topology 构建已取消。";
        return false;
    }
    if (mesh.indices.empty() || mesh.indices.size() % 3u != 0u) {
        error = L"QuadWild 输入不是完整的索引三角形网格。";
        return false;
    }
    const std::size_t faceCount = mesh.indices.size() / 3u;
    if (options.maxFaces == 0u || faceCount > options.maxFaces ||
        faceCount > static_cast<std::size_t>(UINT32_MAX / 3u) ||
        mesh.positions.size() > static_cast<std::size_t>(UINT32_MAX)) {
        error = L"QuadWild 输入超过拓扑面数或索引表示预算。";
        return false;
    }
    if (options.preserveSharpEdges &&
        (!std::isfinite(options.sharpAngleDeg) || options.sharpAngleDeg < 0.0 || options.sharpAngleDeg > 180.0)) {
        error = L"QuadWild sharp-angle 参数必须位于 0 到 180 度之间。";
        return false;
    }
    std::wstring correspondenceError;
    if (!ValidateSourceCorrespondence(mesh, correspondenceError)) {
        error = L"QuadWild 需要有效的源表面对应：" + correspondenceError;
        return false;
    }
    if (IsCancelled(cancelled)) {
        error = L"QuadWild topology 构建已取消。";
        return false;
    }
    for (const DirectX::XMFLOAT3& p : mesh.positions) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
            error = L"QuadWild 当前网格包含非有限顶点坐标。";
            return false;
        }
    }
    outFaceCount = static_cast<std::uint32_t>(faceCount);
    return true;
}

} // namespace

bool BuildTopology(const WorkingMesh& mesh, const FieldOptions& options,
                   Topology& output, std::wstring& error,
                   const OptimizeCancelFn& cancelled) {
    error.clear();
    std::uint32_t faceCount = 0u;
    if (!ValidateTrackedInput(mesh, options, faceCount, error, cancelled)) return false;

    Topology candidate{};
    candidate.halfedges.resize(mesh.indices.size());
    candidate.frames.resize(faceCount);
    candidate.vertexFans.resize(mesh.positions.size());
    candidate.boundaryVertices.assign(mesh.positions.size(), 0u);
    candidate.faceComponents.assign(faceCount, kInvalid);

    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> edgeUses;
    edgeUses.reserve(static_cast<std::size_t>(faceCount) * 2u);
    std::set<std::array<std::uint32_t, 3>> uniqueFaces;

    for (std::uint32_t face = 0u; face < faceCount; ++face) {
        if ((face % kCancelCheckStride) == 0u && IsCancelled(cancelled)) {
            error = L"QuadWild topology 构建已取消。";
            return false;
        }
        const std::size_t base = static_cast<std::size_t>(face) * 3u;
        std::array<std::uint32_t, 3> vertices{
            mesh.indices[base], mesh.indices[base + 1u], mesh.indices[base + 2u]};
        if (vertices[0] >= mesh.positions.size() || vertices[1] >= mesh.positions.size() ||
            vertices[2] >= mesh.positions.size()) {
            error = L"QuadWild 输入包含越界顶点索引。";
            return false;
        }
        if (vertices[0] == vertices[1] || vertices[1] == vertices[2] || vertices[2] == vertices[0]) {
            error = L"QuadWild 输入包含重复顶点索引三角形。";
            return false;
        }
        std::sort(vertices.begin(), vertices.end());
        if (!uniqueFaces.insert(vertices).second) {
            error = L"QuadWild 输入包含重复三角面（不区分绕序）。";
            return false;
        }

        if (!BuildFaceFrame(mesh, face, candidate.frames[face], error)) return false;

        for (std::uint32_t corner = 0u; corner < 3u; ++corner) {
            const std::uint32_t halfedgeId = static_cast<std::uint32_t>(base + corner);
            Halfedge& halfedge = candidate.halfedges[halfedgeId];
            halfedge.from = mesh.indices[base + corner];
            halfedge.to = mesh.indices[base + ((corner + 1u) % 3u)];
            halfedge.face = face;
            halfedge.next = static_cast<std::uint32_t>(base + ((corner + 1u) % 3u));
            edgeUses[PackUndirectedEdge(halfedge.from, halfedge.to)].push_back(halfedgeId);
        }
    }

    std::vector<std::uint32_t> boundaryEdgeCount(mesh.positions.size(), 0u);
    std::size_t processedEdges = 0u;
    for (const auto& entry : edgeUses) {
        if ((processedEdges++ % kCancelCheckStride) == 0u && IsCancelled(cancelled)) {
            error = L"QuadWild halfedge 配对已取消。";
            return false;
        }
        const auto& uses = entry.second;
        if (uses.size() == 1u) {
            Halfedge& h = candidate.halfedges[uses.front()];
            h.feature = options.preserveBorders;
            candidate.boundaryVertices[h.from] = 1u;
            candidate.boundaryVertices[h.to] = 1u;
            ++boundaryEdgeCount[h.from];
            ++boundaryEdgeCount[h.to];
            continue;
        }
        if (uses.size() != 2u) {
            error = L"QuadWild 拒绝关联三个或更多三角面的非流形边。";
            return false;
        }

        Halfedge& first = candidate.halfedges[uses[0]];
        Halfedge& second = candidate.halfedges[uses[1]];
        if (first.from != second.to || first.to != second.from) {
            error = L"QuadWild 拒绝同向共享边；源拓扑绕序必须一致。";
            return false;
        }
        first.twin = uses[1];
        second.twin = uses[0];

        const FaceFrame& frame0 = candidate.frames[first.face];
        const FaceFrame& frame1 = candidate.frames[second.face];
        const Point3 edgeDirection = Subtract(
            ToPoint3(mesh.positions[std::min(first.from, first.to)]),
            ToPoint3(mesh.positions[std::max(first.from, first.to)]));
        const double edgeSq = LengthSquared(edgeDirection);
        if (!std::isfinite(edgeSq) || edgeSq <= 0.0) {
            error = L"QuadWild 拓扑包含零长度共享边。";
            return false;
        }
        const Point3 canonicalDirection = Scale(edgeDirection, 1.0 / std::sqrt(edgeSq));
        const double edgeAngle0 = EdgeAngleInFrame(frame0, canonicalDirection);
        const double edgeAngle1 = EdgeAngleInFrame(frame1, canonicalDirection);
        const double transport = WrapPeriod(edgeAngle1 - edgeAngle0, kTwoPi);
        if (!std::isfinite(transport)) {
            error = L"QuadWild 无法计算共享边的内蕴 frame transport。";
            return false;
        }
        first.transportToTwin = transport;
        second.transportToTwin = -transport;

        if (options.preserveSharpEdges) {
            const double normalDot = std::clamp(Dot(frame0.normal, frame1.normal), -1.0, 1.0);
            const double dihedral = std::acos(normalDot) * (180.0 / kPi);
            const bool sharp = dihedral > options.sharpAngleDeg;
            first.feature = sharp;
            second.feature = sharp;
        }
    }

    std::vector<std::vector<std::uint32_t>> outgoingAtVertex(mesh.positions.size());
    for (std::uint32_t h = 0u; h < candidate.halfedges.size(); ++h) {
        if ((h % kCancelCheckStride) == 0u && IsCancelled(cancelled)) {
            error = L"QuadWild vertex fan 构建已取消。";
            return false;
        }
        const Halfedge& halfedge = candidate.halfedges[h];
        outgoingAtVertex[halfedge.from].push_back(h);
    }

    for (std::uint32_t vertex = 0u; vertex < mesh.positions.size(); ++vertex) {
        if ((vertex % kCancelCheckStride) == 0u && IsCancelled(cancelled)) {
            error = L"QuadWild vertex fan 验证已取消。";
            return false;
        }
        const auto& outgoing = outgoingAtVertex[vertex];
        if (outgoing.empty()) continue; // Unreferenced storage vertices have no mesh fan.

        const bool isBoundary = candidate.boundaryVertices[vertex] != 0u;
        if ((isBoundary && boundaryEdgeCount[vertex] != 2u) ||
            (!isBoundary && boundaryEdgeCount[vertex] != 0u)) {
            error = L"QuadWild 顶点 fan 的边界端点数量不是单路径或单环。";
            return false;
        }

        std::unordered_map<std::uint32_t, std::uint32_t> nextFace;
        std::unordered_map<std::uint32_t, std::uint32_t> indegree;
        nextFace.reserve(outgoing.size());
        indegree.reserve(outgoing.size());
        std::uint32_t openEnds = 0u;
        std::uint32_t startFace = kInvalid;
        for (const std::uint32_t h : outgoing) {
            const Halfedge& outgoingHalfedge = candidate.halfedges[h];
            const std::uint32_t incomingId = static_cast<std::uint32_t>(h - (h % 3u) + ((h % 3u + 2u) % 3u));
            const std::uint32_t twin = candidate.halfedges[incomingId].twin;
            if (twin == kInvalid) {
                ++openEnds;
                continue;
            }
            const std::uint32_t next = candidate.halfedges[twin].face;
            if (next == outgoingHalfedge.face ||
                !nextFace.emplace(outgoingHalfedge.face, next).second) {
                error = L"QuadWild 顶点 fan 含重复或自邻接面。";
                return false;
            }
            if (++indegree[next] > 1u) {
                error = L"QuadWild 顶点 fan 含分叉邻接。";
                return false;
            }
        }

        if (isBoundary) {
            if (openEnds != 1u) {
                error = L"QuadWild 边界顶点 fan 不是一条开放路径。";
                return false;
            }
            for (const std::uint32_t h : outgoing) {
                const std::uint32_t face = candidate.halfedges[h].face;
                if (indegree.find(face) == indegree.end()) {
                    if (startFace != kInvalid) {
                        error = L"QuadWild 边界顶点 fan 有多个路径起点。";
                        return false;
                    }
                    startFace = face;
                }
            }
            if (startFace == kInvalid) {
                error = L"QuadWild 边界顶点 fan 缺少路径起点。";
                return false;
            }
        } else {
            if (openEnds != 0u || nextFace.size() != outgoing.size() ||
                indegree.size() != outgoing.size()) {
                error = L"QuadWild 内部顶点 fan 不是闭合单环。";
                return false;
            }
            startFace = candidate.halfedges[outgoing.front()].face;
        }

        auto& fan = candidate.vertexFans[vertex];
        fan.reserve(outgoing.size());
        std::unordered_set<std::uint32_t> visitedFaces;
        visitedFaces.reserve(outgoing.size());
        std::uint32_t current = startFace;
        while (current != kInvalid && visitedFaces.insert(current).second) {
            fan.push_back(current);
            const auto next = nextFace.find(current);
            current = next == nextFace.end() ? kInvalid : next->second;
            if (fan.size() > outgoing.size()) {
                error = L"QuadWild vertex fan 遍历超过邻接预算。";
                return false;
            }
        }
        if (fan.size() != outgoing.size() || (isBoundary && current != kInvalid) ||
            (!isBoundary && current != startFace)) {
            error = L"QuadWild 顶点包含多个不连通的 face fan。";
            return false;
        }
    }

    std::queue<std::uint32_t> faceQueue;
    for (std::uint32_t seed = 0u; seed < faceCount; ++seed) {
        if (candidate.faceComponents[seed] != kInvalid) continue;
        const std::uint32_t component = candidate.componentCount++;
        candidate.faceComponents[seed] = component;
        faceQueue.push(seed);
        while (!faceQueue.empty()) {
            if (IsCancelled(cancelled)) {
                error = L"QuadWild component 构建已取消。";
                return false;
            }
            const std::uint32_t face = faceQueue.front();
            faceQueue.pop();
            const std::uint32_t base = face * 3u;
            for (std::uint32_t corner = 0u; corner < 3u; ++corner) {
                const std::uint32_t twin = candidate.halfedges[base + corner].twin;
                if (twin == kInvalid) continue;
                const std::uint32_t neighbor = candidate.halfedges[twin].face;
                if (candidate.faceComponents[neighbor] == kInvalid) {
                    candidate.faceComponents[neighbor] = component;
                    faceQueue.push(neighbor);
                }
            }
        }
    }

    if (IsCancelled(cancelled)) {
        error = L"QuadWild topology 构建已取消。";
        return false;
    }
    output = std::move(candidate);
    return true;
}

namespace {

struct FeatureConstraints final {
    std::vector<Complex> values;
    std::vector<std::uint8_t> present;
    std::vector<std::uint8_t> incompatible;
};

bool CollectFeatureConstraints(const WorkingMesh& mesh, const Topology& topology,
                               FeatureConstraints& output, std::wstring& error,
                               const OptimizeCancelFn& cancelled) {
    const std::size_t faceCount = topology.frames.size();
    FeatureConstraints candidate{};
    candidate.values.assign(faceCount, Complex{});
    candidate.present.assign(faceCount, 0u);
    candidate.incompatible.assign(faceCount, 0u);
    for (std::size_t h = 0u; h < topology.halfedges.size(); ++h) {
        if ((h % kCancelCheckStride) == 0u && IsCancelled(cancelled)) {
            error = L"QuadWild feature Dirichlet 构建已取消。";
            return false;
        }
        const Halfedge& halfedge = topology.halfedges[h];
        if (!halfedge.feature) continue;
        const Point3 edge = Subtract(ToPoint3(mesh.positions[halfedge.to]),
                                     ToPoint3(mesh.positions[halfedge.from]));
        const double edgeLength = Length(edge);
        if (!std::isfinite(edgeLength) || edgeLength <= 0.0) {
            error = L"QuadWild feature edge 长度无效。";
            return false;
        }
        const Point3 edgeDirection = Scale(edge, 1.0 / edgeLength);
        const double tangentAngle = EdgeAngleInFrame(topology.frames[halfedge.face], edgeDirection);
        const Complex value = std::polar(1.0, 4.0 * tangentAngle);
        const std::uint32_t face = halfedge.face;
        if (!candidate.present[face]) {
            candidate.present[face] = 1u;
            candidate.values[face] = value;
        } else if (std::abs(candidate.values[face] - value) > 1.0e-6) {
            candidate.incompatible[face] = 1u;
        }
    }
    output = std::move(candidate);
    return true;
}

bool SplitIncompatibleFeatureFaces(WorkingMesh& mesh, const Topology& topology,
                                   const FieldOptions& options,
                                   std::uint32_t& outSplitCount,
                                   std::wstring& error,
                                   const OptimizeCancelFn& cancelled) {
    outSplitCount = 0u;
    FeatureConstraints featureConstraints{};
    if (!CollectFeatureConstraints(mesh, topology, featureConstraints, error, cancelled)) return false;
    std::vector<std::uint32_t> facesToSplit;
    for (std::uint32_t face = 0u; face < featureConstraints.incompatible.size(); ++face) {
        if ((face % kCancelCheckStride) == 0u && IsCancelled(cancelled)) {
            error = L"QuadWild feature split 计划已取消。";
            return false;
        }
        if (featureConstraints.incompatible[face]) facesToSplit.push_back(face);
    }
    if (facesToSplit.empty()) return true;

    const std::size_t originalFaceCount = mesh.indices.size() / 3u;
    const std::size_t newFaceCount = originalFaceCount + facesToSplit.size() * 2u;
    const std::size_t newVertexCount = mesh.positions.size() + facesToSplit.size();
    if (newFaceCount > options.maxFaces ||
        newFaceCount > static_cast<std::size_t>(UINT32_MAX / 3u) ||
        newVertexCount > static_cast<std::size_t>(UINT32_MAX)) {
        error = L"QuadWild feature centroid split 超过面数或顶点索引预算。";
        return false;
    }
    if ((!mesh.normals.empty() && mesh.normals.size() != mesh.positions.size()) ||
        (!mesh.uvs.empty() && mesh.uvs.size() != mesh.positions.size()) ||
        (!mesh.vertexLocks.empty() && mesh.vertexLocks.size() != mesh.positions.size())) {
        error = L"QuadWild source-tracked split 的顶点属性数量不一致。";
        return false;
    }

    std::vector<std::uint8_t> splitFace(originalFaceCount, 0u);
    for (std::size_t i = 0u; i < facesToSplit.size(); ++i) {
        if ((i % kCancelCheckStride) == 0u && IsCancelled(cancelled)) {
            error = L"QuadWild feature split 计划已取消。";
            return false;
        }
        splitFace[facesToSplit[i]] = 1u;
    }

    // The caller passes its private candidate mesh. Move only the changing
    // triangle streams aside; the public FieldResult remains untouched until
    // SolveCrossField's final commit.
    std::vector<std::uint32_t> oldIndices = std::move(mesh.indices);
    std::vector<std::uint32_t> oldMaterials = std::move(mesh.triMaterials);
    std::vector<std::array<SourceCornerRef, 3>> oldSourceCorners = std::move(mesh.sourceCorners);
    mesh.indices.clear();
    mesh.triMaterials.clear();
    mesh.sourceCorners.clear();
    mesh.indices.reserve(newFaceCount * 3u);
    mesh.triMaterials.reserve(newFaceCount);
    mesh.sourceCorners.reserve(newFaceCount);
    mesh.positions.reserve(newVertexCount);
    if (!mesh.normals.empty()) mesh.normals.reserve(newVertexCount);
    if (!mesh.uvs.empty()) mesh.uvs.reserve(newVertexCount);
    if (!mesh.vertexLocks.empty()) mesh.vertexLocks.reserve(newVertexCount);

    auto appendFace = [&](const std::array<std::uint32_t, 3>& indices,
                          const std::array<SourceCornerRef, 3>& refs,
                          std::uint32_t material) {
        mesh.indices.insert(mesh.indices.end(), indices.begin(), indices.end());
        mesh.sourceCorners.push_back(refs);
        mesh.triMaterials.push_back(material);
    };

    for (std::uint32_t face = 0u; face < originalFaceCount; ++face) {
        if ((face % kCancelCheckStride) == 0u && IsCancelled(cancelled)) {
            error = L"QuadWild feature centroid split 已取消。";
            return false;
        }
        const std::size_t base = static_cast<std::size_t>(face) * 3u;
        const std::array<std::uint32_t, 3> indices{
            oldIndices[base], oldIndices[base + 1u], oldIndices[base + 2u]};
        const std::array<SourceCornerRef, 3> refs = oldSourceCorners[face];
        const std::uint32_t material = oldMaterials[face];
        if (!splitFace[face]) {
            appendFace(indices, refs, material);
            continue;
        }

        const auto& p0 = mesh.positions[indices[0]];
        const auto& p1 = mesh.positions[indices[1]];
        const auto& p2 = mesh.positions[indices[2]];
        const DirectX::XMFLOAT3 center{
            static_cast<float>((static_cast<double>(p0.x) + p1.x + p2.x) / 3.0),
            static_cast<float>((static_cast<double>(p0.y) + p1.y + p2.y) / 3.0),
            static_cast<float>((static_cast<double>(p0.z) + p1.z + p2.z) / 3.0)};
        if (!std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(center.z)) {
            error = L"QuadWild source-face centroid 产生非有限坐标。";
            return false;
        }
        if (refs[0].state != SourceRefState::Source ||
            refs[1].state != SourceRefState::Source ||
            refs[2].state != SourceRefState::Source ||
            refs[0].sourceFaceId != refs[1].sourceFaceId ||
            refs[0].sourceFaceId != refs[2].sourceFaceId) {
            error = L"QuadWild 不能对缺少单一源面对应的 feature triangle 做 centroid split。";
            return false;
        }
        SourceCornerRef centerRef{};
        centerRef.sourceFaceId = refs[0].sourceFaceId;
        centerRef.state = SourceRefState::Source;
        for (std::size_t coordinate = 0u; coordinate < 3u; ++coordinate) {
            centerRef.bary[coordinate] =
                (refs[0].bary[coordinate] + refs[1].bary[coordinate] + refs[2].bary[coordinate]) / 3.0;
        }

        const std::uint32_t centerIndex = static_cast<std::uint32_t>(mesh.positions.size());
        mesh.positions.push_back(center);
        if (!mesh.normals.empty()) {
            const auto& n0 = mesh.normals[indices[0]];
            const auto& n1 = mesh.normals[indices[1]];
            const auto& n2 = mesh.normals[indices[2]];
            Point3 sum{static_cast<double>(n0.x) + n1.x + n2.x,
                       static_cast<double>(n0.y) + n1.y + n2.y,
                       static_cast<double>(n0.z) + n1.z + n2.z};
            const double length = Length(sum);
            if (std::isfinite(length) && length > 1.0e-20) sum = Scale(sum, 1.0 / length);
            else sum = ToPoint3(n0);
            mesh.normals.push_back({static_cast<float>(sum[0]), static_cast<float>(sum[1]),
                                    static_cast<float>(sum[2])});
        }
        if (!mesh.uvs.empty()) {
            const auto& uv0 = mesh.uvs[indices[0]];
            const auto& uv1 = mesh.uvs[indices[1]];
            const auto& uv2 = mesh.uvs[indices[2]];
            mesh.uvs.push_back({
                static_cast<float>((static_cast<double>(uv0.x) + uv1.x + uv2.x) / 3.0),
                static_cast<float>((static_cast<double>(uv0.y) + uv1.y + uv2.y) / 3.0)});
        }
        if (!mesh.vertexLocks.empty()) {
            // This is a new interior point with no inherited vertex identity.
            // Feature constraints are reconstructed from the split halfedges.
            mesh.vertexLocks.push_back(std::uint8_t{0u});
        }

        appendFace({indices[0], indices[1], centerIndex}, {refs[0], refs[1], centerRef}, material);
        appendFace({indices[1], indices[2], centerIndex}, {refs[1], refs[2], centerRef}, material);
        appendFace({indices[2], indices[0], centerIndex}, {refs[2], refs[0], centerRef}, material);
    }

    std::wstring correspondenceError;
    if (!ValidateSourceCorrespondence(mesh, correspondenceError)) {
        error = L"QuadWild centroid split 未保留源面对应：" + correspondenceError;
        return false;
    }
    if (IsCancelled(cancelled)) {
        error = L"QuadWild feature centroid split 已取消。";
        return false;
    }
    outSplitCount = static_cast<std::uint32_t>(facesToSplit.size());
    return true;
}

bool ComputeQuarterIndices(const WorkingMesh& mesh, const Topology& topology,
                           const std::vector<double>& angles,
                           std::vector<int>& output, std::wstring& error,
                           const OptimizeCancelFn& cancelled) {
    if (angles.size() != topology.frames.size()) {
        error = L"QuadWild quarter-index 输入角度数量不匹配。";
        return false;
    }
    std::vector<int> candidate(mesh.positions.size(), 0);
    constexpr double period = 0.5 * kPi;
    for (std::uint32_t vertex = 0u; vertex < topology.vertexFans.size(); ++vertex) {
        if ((vertex % kCancelCheckStride) == 0u && IsCancelled(cancelled)) {
            error = L"QuadWild quarter-index 累计已取消。";
            return false;
        }
        const auto& fan = topology.vertexFans[vertex];
        if (fan.empty() || topology.boundaryVertices[vertex]) continue;
        if (fan.size() < 3u) {
            error = L"QuadWild 内部 vertex fan 少于三个面，无法计算曲率指数。";
            return false;
        }

        double angleSum = 0.0;
        double wrappedFieldTurn = 0.0;
        for (std::size_t i = 0u; i < fan.size(); ++i) {
            const std::uint32_t face = fan[i];
            const std::uint32_t nextFace = fan[(i + 1u) % fan.size()];
            if (face >= angles.size() || nextFace >= angles.size() ||
                !std::isfinite(angles[face]) || !std::isfinite(angles[nextFace])) {
                error = L"QuadWild quarter-index fan 引用了无效面角。";
                return false;
            }
            const std::uint32_t base = face * 3u;
            std::uint32_t corner = kInvalid;
            for (std::uint32_t c = 0u; c < 3u; ++c) {
                if (topology.halfedges[base + c].from == vertex) {
                    corner = c;
                    break;
                }
            }
            if (corner == kInvalid) {
                error = L"QuadWild oriented fan 面不包含当前顶点。";
                return false;
            }
            const std::uint32_t incoming = base + ((corner + 2u) % 3u);
            const std::uint32_t twin = topology.halfedges[incoming].twin;
            if (twin == kInvalid || topology.halfedges[twin].face != nextFace) {
                error = L"QuadWild oriented interior fan 的相邻面次序与 halfedge 不一致。";
                return false;
            }
            const double kappa = topology.halfedges[incoming].transportToTwin;
            wrappedFieldTurn += WrapPeriod(angles[nextFace] - angles[face] - kappa, period);

            const std::size_t faceBase = static_cast<std::size_t>(face) * 3u;
            const std::uint32_t nextVertex = mesh.indices[faceBase + ((corner + 1u) % 3u)];
            const std::uint32_t previousVertex = mesh.indices[faceBase + ((corner + 2u) % 3u)];
            const Point3 center = ToPoint3(mesh.positions[vertex]);
            const Point3 first = Subtract(ToPoint3(mesh.positions[nextVertex]), center);
            const Point3 second = Subtract(ToPoint3(mesh.positions[previousVertex]), center);
            const double firstLength = Length(first);
            const double secondLength = Length(second);
            if (!std::isfinite(firstLength) || !std::isfinite(secondLength) ||
                firstLength <= 0.0 || secondLength <= 0.0) {
                error = L"QuadWild 内部顶点的角度扇包含零长度边。";
                return false;
            }
            const double cosine = std::clamp(Dot(first, second) / (firstLength * secondLength), -1.0, 1.0);
            angleSum += std::acos(cosine);
        }

        const double gaussianCurvature = kTwoPi - angleSum;
        const double quarterValue = (wrappedFieldTurn + gaussianCurvature) / period;
        if (!std::isfinite(quarterValue) ||
            quarterValue < static_cast<double>(std::numeric_limits<int>::min()) ||
            quarterValue > static_cast<double>(std::numeric_limits<int>::max())) {
            error = L"QuadWild quarter-index 超出可表示范围。";
            return false;
        }
        const long rounded = std::lround(quarterValue);
        if (std::abs(quarterValue - static_cast<double>(rounded)) > kFanIndexTolerance) {
            error = L"QuadWild cross-field fan 的曲率补偿指数不是整数。";
            return false;
        }
        candidate[vertex] = static_cast<int>(rounded);
    }
    output = std::move(candidate);
    return true;
}

} // namespace

bool SolveCrossField(const WorkingMesh& mesh, const FieldOptions& options,
                     FieldResult& output, std::wstring& error,
                     const OptimizeCancelFn& cancelled,
                     const OptimizeProgressFn& progress) {
    error.clear();
    if (IsCancelled(cancelled)) {
        error = L"QuadWild cross-field 求解已取消。";
        return false;
    }
    if (options.maxIterations == 0u || !std::isfinite(options.relativeResidual) ||
        options.relativeResidual <= 0.0 || options.relativeResidual >= 1.0) {
        error = L"QuadWild cross-field 迭代预算或相对残差阈值无效。";
        return false;
    }

    Topology topology{};
    EmitProgress(progress, 0.02, L"QuadWild：验证源面拓扑…");
    if (!BuildTopology(mesh, options, topology, error, cancelled)) return false;
    WorkingMesh candidateMesh = mesh;

    std::uint32_t splitFaces = 0u;
    if (!SplitIncompatibleFeatureFaces(candidateMesh, topology, options, splitFaces,
                                       error, cancelled)) return false;
    if (splitFaces > 0u) {
        EmitProgress(progress, 0.08, L"QuadWild：分离互不兼容的 feature Dirichlet…");
        Topology splitTopology{};
        if (!BuildTopology(candidateMesh, options, splitTopology, error, cancelled)) return false;
        topology = std::move(splitTopology);
    }
    if (IsCancelled(cancelled)) {
        error = L"QuadWild cross-field 求解已取消。";
        return false;
    }

    FeatureConstraints featureConstraints{};
    if (!CollectFeatureConstraints(candidateMesh, topology, featureConstraints,
                                   error, cancelled)) return false;
    const std::size_t faceCount = topology.frames.size();
    std::vector<Complex> fixedValues(faceCount, Complex{});
    std::vector<std::uint8_t> fixedMask(faceCount, 0u);
    std::vector<std::uint8_t> componentHasFeature(topology.componentCount, 0u);
    for (std::size_t face = 0u; face < faceCount; ++face) {
        if (featureConstraints.incompatible[face]) {
            error = L"QuadWild centroid split 后仍有不兼容的 face-local feature 约束。";
            return false;
        }
        if (!featureConstraints.present[face]) continue;
        fixedMask[face] = 1u;
        fixedValues[face] = featureConstraints.values[face];
        componentHasFeature[topology.faceComponents[face]] = 1u;
    }

    std::vector<std::uint32_t> firstFace(topology.componentCount, kInvalid);
    for (std::uint32_t face = 0u; face < faceCount; ++face) {
        const std::uint32_t component = topology.faceComponents[face];
        if (firstFace[component] == kInvalid) firstFace[component] = face;
    }
    std::uint32_t gaugeCount = 0u;
    for (std::uint32_t component = 0u; component < topology.componentCount; ++component) {
        if (componentHasFeature[component]) continue;
        if (firstFace[component] == kInvalid) {
            error = L"QuadWild component 缺少 gauge pin 候选面。";
            return false;
        }
        const std::uint32_t gaugeFace = firstFace[component];
        fixedMask[gaugeFace] = 1u;
        fixedValues[gaugeFace] = Complex(1.0, 0.0);
        ++gaugeCount;
    }

    std::vector<std::uint32_t> unknownIndex(faceCount, kInvalid);
    std::uint32_t unknownCount = 0u;
    for (std::uint32_t face = 0u; face < faceCount; ++face) {
        if (!fixedMask[face]) unknownIndex[face] = unknownCount++;
    }
    if (unknownCount > static_cast<std::uint64_t>(std::numeric_limits<Eigen::Index>::max())) {
        error = L"QuadWild cross-field 未知数超过 Eigen 索引预算。";
        return false;
    }

    Eigen::VectorXcd rhs = Eigen::VectorXcd::Zero(static_cast<Eigen::Index>(unknownCount));
    std::vector<double> diagonal(unknownCount, 0.0);
    std::vector<Triplet> triplets;
    triplets.reserve(topology.halfedges.size() * 2u);
    std::size_t processed = 0u;
    for (std::uint32_t h = 0u; h < topology.halfedges.size(); ++h) {
        if ((h % kCancelCheckStride) == 0u && IsCancelled(cancelled)) {
            error = L"QuadWild connection Laplacian 组装已取消。";
            return false;
        }
        const Halfedge& halfedge = topology.halfedges[h];
        if (halfedge.twin == kInvalid || h > halfedge.twin) continue;
        if ((processed++ % kCancelCheckStride) == 0u && IsCancelled(cancelled)) {
            error = L"QuadWild connection Laplacian 组装已取消。";
            return false;
        }
        const std::uint32_t first = halfedge.face;
        const std::uint32_t second = topology.halfedges[halfedge.twin].face;
        const std::uint32_t rowFirst = unknownIndex[first];
        const std::uint32_t rowSecond = unknownIndex[second];
        const Complex transport = std::polar(1.0, 4.0 * halfedge.transportToTwin);
        constexpr double weight = 1.0;

        if (rowFirst != kInvalid) diagonal[rowFirst] += weight;
        if (rowSecond != kInvalid) diagonal[rowSecond] += weight;
        if (rowFirst != kInvalid && rowSecond != kInvalid) {
            triplets.emplace_back(static_cast<Eigen::Index>(rowFirst),
                                  static_cast<Eigen::Index>(rowSecond), -weight * std::conj(transport));
            triplets.emplace_back(static_cast<Eigen::Index>(rowSecond),
                                  static_cast<Eigen::Index>(rowFirst), -weight * transport);
        } else if (rowFirst != kInvalid) {
            rhs[static_cast<Eigen::Index>(rowFirst)] +=
                weight * std::conj(transport) * fixedValues[second];
        } else if (rowSecond != kInvalid) {
            rhs[static_cast<Eigen::Index>(rowSecond)] +=
                weight * transport * fixedValues[first];
        }
    }

    SparseMatrix matrix(static_cast<Eigen::Index>(unknownCount),
                        static_cast<Eigen::Index>(unknownCount));
    for (std::uint32_t row = 0u; row < unknownCount; ++row) {
        if (!std::isfinite(diagonal[row]) || diagonal[row] <= 0.0) {
            error = L"QuadWild connection Laplacian 含未锚定的零对角未知数。";
            return false;
        }
        triplets.emplace_back(static_cast<Eigen::Index>(row), static_cast<Eigen::Index>(row),
                              Complex(diagonal[row], 0.0));
    }
    matrix.setFromTriplets(triplets.begin(), triplets.end(),
                           [](const Complex& a, const Complex& b) { return a + b; });
    matrix.makeCompressed();

    Eigen::VectorXcd rawSolution = Eigen::VectorXcd::Zero(static_cast<Eigen::Index>(unknownCount));
    std::uint32_t iterations = 0u;
    double residual = 0.0;
    if (unknownCount > 0u) {
        using Solver = Eigen::ConjugateGradient<
            SparseMatrix, Eigen::Lower | Eigen::Upper, Eigen::DiagonalPreconditioner<Complex>>;
        Solver solver;
        solver.setTolerance(options.relativeResidual);
        solver.compute(matrix);
        if (solver.info() != Eigen::Success) {
            error = L"QuadWild connection Laplacian 预条件器初始化失败。";
            return false;
        }
        const double rhsNorm = rhs.norm();
        bool converged = false;
        while (iterations < options.maxIterations) {
            if (IsCancelled(cancelled)) {
                error = L"QuadWild cross-field CG 已取消。";
                return false;
            }
            const std::uint32_t block = std::min<std::uint32_t>(32u, options.maxIterations - iterations);
            solver.setMaxIterations(static_cast<int>(block));
            rawSolution = solver.solveWithGuess(rhs, rawSolution);
            const Eigen::Index blockIterations = solver.iterations();
            if (blockIterations < 0 || blockIterations > static_cast<Eigen::Index>(block) ||
                solver.info() == Eigen::NumericalIssue ||
                solver.info() == Eigen::InvalidInput) {
                error = L"QuadWild complex CG 遇到数值错误。";
                return false;
            }
            if (blockIterations > 0) iterations += static_cast<std::uint32_t>(blockIterations);
            const Eigen::VectorXcd linearResidual = matrix * rawSolution - rhs;
            const double residualNorm = linearResidual.norm();
            residual = rhsNorm > 0.0 ? residualNorm / rhsNorm : residualNorm;
            if (!std::isfinite(residual) || !rawSolution.allFinite()) {
                error = L"QuadWild cross-field CG 产生非有限解或残差。";
                return false;
            }
            if (residual <= options.relativeResidual) {
                converged = true;
                break;
            }
            if (blockIterations == 0) {
                error = L"QuadWild cross-field CG 未能推进到残差阈值。";
                return false;
            }
            EmitProgress(progress, 0.12 + 0.62 *
                (static_cast<double>(iterations) / options.maxIterations),
                L"QuadWild：求解受约束 4-RoSy connection field…");
        }
        if (!converged || residual > options.relativeResidual) {
            error = L"QuadWild cross-field CG 达到最大迭代预算但残差仍超限。";
            return false;
        }
    }

    FieldResult candidate{};
    candidate.mesh = std::move(candidateMesh);
    candidate.topology = std::move(topology);
    candidate.gaugeCount = gaugeCount;
    candidate.splitFaces = splitFaces;
    candidate.iterations = iterations;
    candidate.residual = residual;
    candidate.constrainedFaces = fixedMask;
    candidate.unitValues.resize(faceCount);
    candidate.angles.resize(faceCount);
    for (std::uint32_t face = 0u; face < faceCount; ++face) {
        if ((face % kCancelCheckStride) == 0u && IsCancelled(cancelled)) {
            error = L"QuadWild cross-field 归一化已取消。";
            return false;
        }
        Complex value{};
        if (fixedMask[face]) {
            value = fixedValues[face];
        } else {
            const std::uint32_t row = unknownIndex[face];
            if (row == kInvalid) {
                error = L"QuadWild field face 缺少 fixed 值或未知数映射。";
                return false;
            }
            value = rawSolution[static_cast<Eigen::Index>(row)];
            const double magnitude = std::abs(value);
            if (!std::isfinite(magnitude) || magnitude <= kFieldMagnitudeTolerance) {
                error = L"QuadWild connection solve 在 face 上产生近零 4-RoSy 值。";
                return false;
            }
            value /= magnitude;
        }
        const double magnitude = std::abs(value);
        if (!std::isfinite(magnitude) || std::abs(magnitude - 1.0) > 1.0e-8) {
            error = L"QuadWild unit cross-field 值未能保持单位模。";
            return false;
        }
        candidate.unitValues[face] = value;
        candidate.angles[face] = std::arg(value) * 0.25;
    }

    if (!ComputeQuarterIndices(candidate.mesh, candidate.topology, candidate.angles,
                               candidate.quarterIndices, error, cancelled)) return false;
    if (IsCancelled(cancelled)) {
        error = L"QuadWild cross-field 求解已取消。";
        return false;
    }
    EmitProgress(progress, 0.80, L"QuadWild：field 与 vertex indices 已验证。");
    output = std::move(candidate);
    return true;
}

} // namespace qiewer::preview::optimize::detail::quadwild
