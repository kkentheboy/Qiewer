// This header is included inside instant_remesher.cpp's anonymous namespace,
// after Vec3 and its math helpers. Keep it private to that translation unit.

struct SourceFeatureTag final {
    std::vector<std::uint32_t> planes;
    std::vector<std::uint32_t> curves;
    std::uint32_t pinned = UINT32_MAX;
};

struct SourceFeatureConstraints final {
    struct Plane final {
        Vec3 normal{};
        Vec3 point{};
    };

    enum class CurveKind : std::uint8_t { Sharp, Boundary };

    struct Curve final {
        CurveKind kind = CurveKind::Sharp;
        std::vector<std::uint32_t> vertices;
        bool closed = false;
        bool circleValid = false;
        Vec3 circleCenter{};
        Vec3 circleNormal{};
        Vec3 circleAxisU{};
        Vec3 circleAxisV{};
        float circleRadius = 0.0f;
        float circleTolerance = 0.0f;
    };

    struct CurveSegment final {
        std::uint32_t curve = UINT32_MAX;
        std::uint32_t a = UINT32_MAX;
        std::uint32_t b = UINT32_MAX;
    };

    struct EdgeRecord final {
        std::uint32_t a = UINT32_MAX;
        std::uint32_t b = UINT32_MAX;
        std::uint32_t face0 = UINT32_MAX;
        std::uint32_t face1 = UINT32_MAX;
        std::uint32_t count = 0u;
        bool forward0 = false;
        bool forward1 = false;
    };

    bool ready = false;
    std::vector<SourceFeatureTag> vertexTags;

    SourceFeatureConstraints(const std::vector<Vec3>& positions,
        const std::vector<std::uint32_t>& indices, float diag, float rho,
        bool preserveSharpEdges, float sharpAngleDeg, bool preserveBorders,
        const OptimizeCancelFn& cancelled,
        const std::vector<std::uint32_t>* sourceFaceIds = nullptr) {
        if (positions.size() > static_cast<std::size_t>(UINT32_MAX) ||
            indices.empty() || indices.size() % 3u != 0u ||
            (sourceFaceIds && sourceFaceIds->size()!=indices.size()/3u) ||
            !std::isfinite(diag) || diag <= 0.0f ||
            !std::isfinite(rho) || rho <= 0.0f) return;

        sourcePositions_ = positions;
        vertexTags.resize(positions.size());
        vertexCurveSegments_.resize(positions.size());
        planeTolerance_ = diag * 1.0e-6f;
        curveTolerance_ = std::max(planeTolerance_, rho * 1.0e-4f);
        maxCandidateMoveSq_ = (0.50f * rho) * (0.50f * rho);
        if (!std::isfinite(planeTolerance_) || planeTolerance_ <= 0.0f ||
            !std::isfinite(maxCandidateMoveSq_) || maxCandidateMoveSq_ <= 0.0f ||
            !std::isfinite(sharpAngleDeg)) return;
        sharpAngleDeg_ = std::clamp(sharpAngleDeg, 10.0f, 175.0f);
        const float sharpCosine = std::cos(sharpAngleDeg_ * (kPi / 180.0f));

        for (const Vec3& p : positions) {
            if (!IsFinite(p)) return;
        }
        if (!BuildFacesAndEdges(indices, cancelled)) return;
        if (!BuildPlanarRegions(indices, rho, sharpCosine, cancelled, sourceFaceIds)) return;
        if (preserveBorders && !BuildCurves(CurveKind::Boundary, cancelled)) return;
        if (preserveSharpEdges && !BuildCurves(CurveKind::Sharp, cancelled)) return;
        for (auto& tag : vertexTags) {
            SortUnique(tag.planes);
            SortUnique(tag.curves);
        }
        for (std::size_t i = 0u; i < vertexTags.size(); ++i) {
            if (vertexTags[i].curves.size() > 1u && vertexTags[i].pinned == UINT32_MAX) {
                vertexTags[i].pinned = static_cast<std::uint32_t>(i);
            }
        }
        ready = !(cancelled && cancelled());
    }

    bool MergeTags(const SourceFeatureTag& a, const SourceFeatureTag& b,
        SourceFeatureTag& out) const {
        if (!ready) return false;
        if (a.pinned != UINT32_MAX && b.pinned != UINT32_MAX && a.pinned != b.pinned) return false;

        out = {};
        out.pinned = a.pinned != UINT32_MAX ? a.pinned : b.pinned;
        out.planes = a.planes;
        out.planes.insert(out.planes.end(), b.planes.begin(), b.planes.end());
        SortUnique(out.planes);

        if (a.curves.empty()) {
            out.curves = b.curves;
        } else if (b.curves.empty()) {
            out.curves = a.curves;
        } else {
            std::vector<std::uint32_t> common;
            for (const std::uint32_t curve : a.curves) {
                if (std::binary_search(b.curves.begin(), b.curves.end(), curve)) {
                    common.push_back(curve);
                }
            }
            if (common.empty()) return false;
            if (out.pinned != UINT32_MAX) {
                out.curves = a.curves;
                out.curves.insert(out.curves.end(), b.curves.begin(), b.curves.end());
                SortUnique(out.curves);
            } else {
                out.curves = std::move(common);
            }
        }
        return true;
    }

    // Produces a candidate constrained to its verified source features. The caller
    // must run the existing link, cone, signed-area, source-error and collision
    // checks after this method; this method never admits or commits a collapse.
    bool Project(const SourceFeatureTag& merged, std::uint32_t u, std::uint32_t v,
        const std::vector<std::uint32_t>& memberNext, Vec3& point) const {
        if (!ready || u >= sourcePositions_.size() || v >= sourcePositions_.size() ||
            memberNext.size() != sourcePositions_.size() || !IsFinite(point)) return false;
        const Vec3 unconstrained = point;

        std::vector<std::uint32_t> localSegments;
        std::uint32_t curveId = UINT32_MAX;
        if (merged.pinned != UINT32_MAX) {
            if (merged.pinned >= sourcePositions_.size()) return false;
            point = sourcePositions_[merged.pinned];
        } else if (!merged.curves.empty()) {
            if (merged.curves.size() != 1u) return false;
            curveId = merged.curves.front();
            if (curveId >= curves_.size()) return false;
            AppendMemberSegments(u, v, memberNext, curveId, localSegments);
            SortUnique(localSegments);
            if (localSegments.empty()) return false;
            if (!ProjectToLocalCurve(curves_[curveId], localSegments, unconstrained, point)) return false;
        }

        if (!ProjectToPlanes(merged.planes, point)) return false;
        if (!AllPlaneResidualsFit(merged.planes, point, planeTolerance_ * 2.0f)) return false;
        if (curveId != UINT32_MAX &&
            !PointFitsLocalCurve(curves_[curveId], localSegments, point, curveTolerance_)) return false;
        const float moveSq = LenSq(point - unconstrained);
        if (!std::isfinite(moveSq) || moveSq > maxCandidateMoveSq_) return false;
        return IsFinite(point);
    }

    // This is intentionally not collapse admission: unrelated feature/pin tags
    // can still be joined by valid surface edges. Only a shared, verified circle
    // chain receives the additional chord-midpoint roundness bound.
    bool EdgeAllows(const SourceFeatureTag& a, const SourceFeatureTag& b,
        const Vec3& p, const Vec3& q) const {
        if (!ready || !IsFinite(p) || !IsFinite(q)) return false;
        if (a.curves.empty() || b.curves.empty()) return true;

        for (const std::uint32_t curveId : a.curves) {
            if (!std::binary_search(b.curves.begin(), b.curves.end(), curveId)) continue;
            if (curveId >= curves_.size()) return false;
            const Curve& curve = curves_[curveId];
            if (!curve.circleValid) continue;
            const float radius = curve.circleRadius;
            const float radialLimit = std::max(curve.circleTolerance, planeTolerance_ * 2.0f);
            const Vec3 midpoint = (p + q) * 0.5f;
            if (std::abs(Dot(p - curve.circleCenter, curve.circleNormal)) > radialLimit ||
                std::abs(Dot(q - curve.circleCenter, curve.circleNormal)) > radialLimit ||
                std::abs(Dot(midpoint - curve.circleCenter, curve.circleNormal)) > radialLimit) return false;
            const float rp = Len(ProjectTangent(p - curve.circleCenter, curve.circleNormal));
            const float rq = Len(ProjectTangent(q - curve.circleCenter, curve.circleNormal));
            const float rm = Len(ProjectTangent(midpoint - curve.circleCenter, curve.circleNormal));
            if (!std::isfinite(rp) || !std::isfinite(rq) || !std::isfinite(rm) ||
                std::abs(rp - radius) > radialLimit || std::abs(rq - radius) > radialLimit ||
                std::abs(rm - radius) > 0.01f * radius) return false;
        }
        return true;
    }

private:
    std::vector<Vec3> sourcePositions_;
    std::vector<Vec3> faceNormals_;
    std::vector<std::uint8_t> validFaces_;
    std::unordered_map<std::uint64_t, EdgeRecord> edgeLookup_;
    std::vector<Plane> planes_;
    std::vector<Curve> curves_;
    std::vector<CurveSegment> curveSegments_;
    std::vector<std::vector<std::uint32_t>> vertexCurveSegments_;
    float planeTolerance_ = 0.0f;
    float curveTolerance_ = 0.0f;
    float maxCandidateMoveSq_ = 0.0f;
    float sharpAngleDeg_ = 45.0f;
    double sourceArea_ = 0.0;

    static bool IsFinite(const Vec3& p) noexcept {
        return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
    }

    template <typename T>
    static void SortUnique(std::vector<T>& values) {
        std::sort(values.begin(), values.end());
        values.erase(std::unique(values.begin(), values.end()), values.end());
    }

    bool BuildFacesAndEdges(const std::vector<std::uint32_t>& indices,
        const OptimizeCancelFn& cancelled) {
        const std::size_t faceCount = indices.size() / 3u;
        if (faceCount > static_cast<std::size_t>(UINT32_MAX)) return false;
        faceNormals_.assign(faceCount, Vec3{});
        validFaces_.assign(faceCount, 0u);
        edgeLookup_.reserve(faceCount * 2u);

        for (std::size_t t = 0u; t < faceCount; ++t) {
            if ((t % 4096u) == 0u && cancelled && cancelled()) return false;
            const std::uint32_t i0 = indices[t * 3u + 0u];
            const std::uint32_t i1 = indices[t * 3u + 1u];
            const std::uint32_t i2 = indices[t * 3u + 2u];
            if (i0 >= sourcePositions_.size() || i1 >= sourcePositions_.size() || i2 >= sourcePositions_.size()) return false;
            const Vec3 cross = Cross(sourcePositions_[i1] - sourcePositions_[i0],
                sourcePositions_[i2] - sourcePositions_[i0]);
            const float crossLength = Len(cross);
            if (std::isfinite(crossLength)) sourceArea_ += 0.5 * static_cast<double>(crossLength);
            if (std::isfinite(crossLength) && crossLength > 1.0e-12f) {
                faceNormals_[t] = cross * (1.0f / crossLength);
                validFaces_[t] = 1u;
            }
            const std::uint32_t face = static_cast<std::uint32_t>(t);
            const std::uint32_t verts[3] = {i0, i1, i2};
            for (std::size_t k = 0u; k < 3u; ++k) {
                const std::uint32_t from = verts[k];
                const std::uint32_t to = verts[(k + 1u) % 3u];
                const std::uint32_t lo = std::min(from, to);
                const std::uint32_t hi = std::max(from, to);
                EdgeRecord& edge = edgeLookup_[PackUndirected(from, to)];
                if (edge.count == 0u) {
                    edge.a = lo; edge.b = hi; edge.face0 = face; edge.forward0 = from == lo;
                } else if (edge.count == 1u) {
                    edge.face1 = face; edge.forward1 = from == lo;
                }
                ++edge.count;
            }
        }
        return !(cancelled && cancelled());
    }

    bool BuildPlanarRegions(const std::vector<std::uint32_t>& indices,
        float rho, float sharpCosine, const OptimizeCancelFn& cancelled,
        const std::vector<std::uint32_t>* sourceFaceIds) {
        const std::size_t faceCount = faceNormals_.size();
        const std::uint32_t faceCount32 = static_cast<std::uint32_t>(faceCount);
        std::vector<std::uint8_t> visited(faceCount, 0u);
        std::vector<std::uint32_t> stack;
        std::vector<std::uint32_t> patch;
        std::vector<std::uint32_t> patchVertices;
        const float normalCosine = std::cos(kPi / 180.0f);
        std::size_t work = 0u;

        for (std::uint32_t seed = 0u; seed < faceCount32; ++seed) {
            if (visited[seed] || !validFaces_[seed]) continue;
            if ((work++ % 4096u) == 0u && cancelled && cancelled()) return false;
            const Vec3 seedNormal = faceNormals_[seed];
            const std::uint32_t seedVertex = indices[static_cast<std::size_t>(seed) * 3u];
            const Vec3 seedPoint = sourcePositions_[seedVertex];
            stack.clear(); patch.clear();
            stack.push_back(seed); visited[seed] = 1u;
            while (!stack.empty()) {
                const std::uint32_t face = stack.back(); stack.pop_back();
                patch.push_back(face);
                if ((work++ % 4096u) == 0u && cancelled && cancelled()) return false;
                const std::size_t base = static_cast<std::size_t>(face) * 3u;
                const std::uint32_t verts[3] = {indices[base], indices[base + 1u], indices[base + 2u]};
                for (std::size_t k = 0u; k < 3u; ++k) {
                    const auto edgeIt = edgeLookup_.find(PackUndirected(verts[k], verts[(k + 1u) % 3u]));
                    if (edgeIt == edgeLookup_.end() || edgeIt->second.count != 2u) continue;
                    const EdgeRecord& edge = edgeIt->second;
                    const std::uint32_t other = edge.face0 == face ? edge.face1 : edge.face0;
                    if (other >= faceCount || visited[other] || !validFaces_[other]) continue;
                    if (Dot(faceNormals_[other], seedNormal) < normalCosine) continue;
                    const std::size_t otherBase = static_cast<std::size_t>(other) * 3u;
                    bool fitsSeedPlane = true;
                    for (std::size_t q = 0u; q < 3u; ++q) {
                        const float residual = Dot(seedNormal, sourcePositions_[indices[otherBase + q]] - seedPoint);
                        if (!std::isfinite(residual) || std::abs(residual) > planeTolerance_) {
                            fitsSeedPlane = false; break;
                        }
                    }
                    if (!fitsSeedPlane) continue;
                    visited[other] = 1u;
                    stack.push_back(other);
                }
            }

            if (patch.empty()) continue;
            patchVertices.clear();
            std::array<double,3> normalSum{};
            double areaSum = 0.0;
            for (std::size_t i = 0u; i < patch.size(); ++i) {
                if ((i % 4096u) == 0u && cancelled && cancelled()) return false;
                const std::uint32_t face = patch[i];
                const std::size_t base = static_cast<std::size_t>(face) * 3u;
                patchVertices.insert(patchVertices.end(), {indices[base], indices[base + 1u], indices[base + 2u]});
                const Vec3& n = faceNormals_[face];
                const float sign = Dot(n, seedNormal) >= 0.0f ? 1.0f : -1.0f;
                const PrecisePoint p(sourcePositions_[indices[base]]);
                const auto cross = PreciseCross(PrecisePoint(sourcePositions_[indices[base + 1u]]) - p,
                    PrecisePoint(sourcePositions_[indices[base + 2u]]) - p);
                normalSum[0] += cross.x * sign; normalSum[1] += cross.y * sign; normalSum[2] += cross.z * sign;
                areaSum += 0.5 * std::sqrt(PreciseDot(cross,cross));
            }
            SortUnique(patchVertices);
            if (patchVertices.size() < 3u || !std::isfinite(areaSum) ||
                areaSum < 0.20 * static_cast<double>(rho) * rho) continue;
            const double normalLength=std::sqrt(normalSum[0]*normalSum[0]+normalSum[1]*normalSum[1]+normalSum[2]*normalSum[2]);
            if(!std::isfinite(normalLength) || normalLength<=0.0) continue;
            const Vec3 normal{static_cast<float>(normalSum[0]/normalLength),static_cast<float>(normalSum[1]/normalLength),
                static_cast<float>(normalSum[2]/normalLength)};
            std::array<double,3> centerSum{};
            for(const auto vertex:patchVertices) {
                centerSum[0]+=sourcePositions_[vertex].x;centerSum[1]+=sourcePositions_[vertex].y;centerSum[2]+=sourcePositions_[vertex].z;
            }
            const double count=static_cast<double>(patchVertices.size());
            const Vec3 centroid{static_cast<float>(centerSum[0]/count),static_cast<float>(centerSum[1]/count),
                static_cast<float>(centerSum[2]/count)};
            if(!IsFinite(centroid)) continue;
            bool residualsFit = true;
            for (const std::uint32_t vertex : patchVertices) {
                const float residual = Dot(normal, sourcePositions_[vertex] - centroid);
                if (!std::isfinite(residual) || std::abs(residual) > planeTolerance_) {
                    residualsFit = false; break;
                }
            }
            if (!residualsFit) continue;
            for (const std::uint32_t face : patch) {
                if (Dot(faceNormals_[face], normal) < normalCosine) { residualsFit = false; break; }
            }
            if (!residualsFit) continue;

            const bool hasWideSupport = PlaneHasWideSupport(patchVertices, centroid, normal, rho, cancelled);
            if (cancelled && cancelled()) return false;
            const bool boundarySupported = PlaneBoundarySupport(patch, indices, sharpCosine, cancelled);
            if (cancelled && cancelled()) return false;
            if (!hasWideSupport && !boundarySupported) continue;
            // A few coplanar facets on a smooth tessellated surface are not
            // evidence of a semantic planar region. Require broad support
            // across source triangles or a substantial source-area share,
            // unless the patch is bounded by verified geometric features.
            if (!boundarySupported && areaSum < sourceArea_ * 0.01) {
                std::unordered_set<std::uint32_t> sourceSupport;
                for (const auto face : patch) {
                    sourceSupport.insert(sourceFaceIds ? (*sourceFaceIds)[face] : face);
                    if (sourceSupport.size() >= 8u) break;
                }
                if (sourceSupport.size() < 8u) continue;
            }

            if (planes_.size() >= static_cast<std::size_t>(UINT32_MAX)) return false;
            const std::uint32_t planeId = static_cast<std::uint32_t>(planes_.size());
            planes_.push_back({normal, centroid});
            for (const std::uint32_t vertex : patchVertices) vertexTags[vertex].planes.push_back(planeId);
        }
        return !(cancelled && cancelled());
    }

    bool PlaneHasWideSupport(const std::vector<std::uint32_t>& vertices,
        const Vec3& center, const Vec3& normal, float rho,
        const OptimizeCancelFn& cancelled) const {
        Vec3 tangent{};
        std::size_t work = 0u;
        for (const std::uint32_t vertex : vertices) {
            if ((work++ % 4096u) == 0u && cancelled && cancelled()) return false;
            tangent = ProjectTangent(sourcePositions_[vertex] - center, normal);
            if (LenSq(tangent) > 1.0e-12f) break;
        }
        if (LenSq(tangent) <= 1.0e-12f) return false;
        const Vec3 supportU = Normalize(tangent);
        const Vec3 supportV = Normalize(Cross(normal, supportU));
        double xx = 0.0, xy = 0.0, yy = 0.0;
        work = 0u;
        for (const std::uint32_t vertex : vertices) {
            if ((work++ % 4096u) == 0u && cancelled && cancelled()) return false;
            const Vec3 d = sourcePositions_[vertex] - center;
            const double x = Dot(d, supportU), y = Dot(d, supportV);
            xx += x * x; xy += x * y; yy += y * y;
        }
        const double count = static_cast<double>(vertices.size());
        xx /= count; xy /= count; yy /= count;
        const double discriminant = std::sqrt(std::max(0.0, (xx - yy) * (xx - yy) + 4.0 * xy * xy));
        const double minEigenvalue = std::max(0.0, 0.5 * (xx + yy - discriminant));
        return minEigenvalue >= 0.01 * static_cast<double>(rho) * rho;
    }

    bool PlaneBoundarySupport(const std::vector<std::uint32_t>& patch,
        const std::vector<std::uint32_t>& indices, float sharpCosine,
        const OptimizeCancelFn& cancelled) const {
        std::vector<std::uint32_t> patchIds = patch;
        SortUnique(patchIds);
        double totalLength = 0.0, supportedLength = 0.0;
        std::size_t work = 0u;
        for (const std::uint32_t face : patch) {
            if ((work++ % 4096u) == 0u && cancelled && cancelled()) return false;
            const std::size_t base = static_cast<std::size_t>(face) * 3u;
            const std::uint32_t verts[3] = {indices[base], indices[base + 1u], indices[base + 2u]};
            for (std::size_t k = 0u; k < 3u; ++k) {
                const std::uint32_t a = verts[k], b = verts[(k + 1u) % 3u];
                const auto it = edgeLookup_.find(PackUndirected(a, b));
                if (it == edgeLookup_.end()) continue;
                const EdgeRecord& edge = it->second;
                const std::uint32_t neighbor = edge.face0 == face ? edge.face1 : edge.face0;
                const bool otherInPatch = edge.count == 2u &&
                    std::binary_search(patchIds.begin(), patchIds.end(), neighbor);
                if (otherInPatch) continue;
                const float length = Len(sourcePositions_[a] - sourcePositions_[b]);
                if (!std::isfinite(length) || length <= 0.0f) continue;
                totalLength += length;
                const bool physicalOpen = edge.count == 1u;
                const bool hardTransition = edge.count == 2u && neighbor < faceNormals_.size() &&
                    validFaces_[neighbor] && Dot(faceNormals_[face], faceNormals_[neighbor]) <= sharpCosine;
                if (physicalOpen || hardTransition) supportedLength += length;
            }
        }
        return totalLength > 0.0 && supportedLength >= 0.95 * totalLength;
    }

    bool BuildCurves(CurveKind kind, const OptimizeCancelFn& cancelled) {
        std::vector<EdgeRecord> featureEdges;
        featureEdges.reserve(edgeLookup_.size() / 8u + 1u);
        std::size_t work = 0u;
        for (const auto& entry : edgeLookup_) {
            if ((work++ % 4096u) == 0u && cancelled && cancelled()) return false;
            const EdgeRecord& edge = entry.second;
            bool include = false;
            if (kind == CurveKind::Boundary) {
                include = edge.count == 1u;
            } else if (edge.count == 2u && edge.face0 < faceNormals_.size() && edge.face1 < faceNormals_.size() &&
                validFaces_[edge.face0] && validFaces_[edge.face1] && edge.forward0 != edge.forward1) {
                const float threshold = std::cos(sharpAngleDeg_ * (kPi / 180.0f));
                include = Dot(faceNormals_[edge.face0], faceNormals_[edge.face1]) <= threshold;
            }
            if (include) featureEdges.push_back(edge);
        }
        std::sort(featureEdges.begin(), featureEdges.end(), [](const EdgeRecord& a, const EdgeRecord& b) {
            return a.a != b.a ? a.a < b.a : a.b < b.b;
        });

        std::vector<std::vector<std::uint32_t>> incident(sourcePositions_.size());
        if (featureEdges.size() > static_cast<std::size_t>(UINT32_MAX)) return false;
        for (std::size_t e = 0u; e < featureEdges.size(); ++e) {
            const std::uint32_t edgeId = static_cast<std::uint32_t>(e);
            incident[featureEdges[e].a].push_back(edgeId);
            incident[featureEdges[e].b].push_back(edgeId);
        }
        std::vector<std::uint8_t> used(featureEdges.size(), 0u);
        std::vector<std::uint32_t> starts;
        starts.reserve(sourcePositions_.size());
        for (std::size_t vertex = 0u; vertex < incident.size(); ++vertex) {
            if (incident[vertex].size() != 2u && !incident[vertex].empty()) {
                starts.push_back(static_cast<std::uint32_t>(vertex));
            }
        }
        for (const std::uint32_t start : starts) {
            for (const std::uint32_t edgeId : incident[start]) {
                if (used[edgeId]) continue;
                if ((work++ % 4096u) == 0u && cancelled && cancelled()) return false;
                if (!AddCurveChain(kind, start, edgeId, featureEdges, incident, used, cancelled, work)) return false;
            }
        }
        for (std::size_t edge = 0u; edge < featureEdges.size(); ++edge) {
            const std::uint32_t edgeId = static_cast<std::uint32_t>(edge);
            if (used[edge]) continue;
            if ((work++ % 4096u) == 0u && cancelled && cancelled()) return false;
            const std::uint32_t start = std::min(featureEdges[edgeId].a, featureEdges[edgeId].b);
            if (!AddCurveChain(kind, start, edgeId, featureEdges, incident, used, cancelled, work)) return false;
        }
        return !(cancelled && cancelled());
    }

    bool AddCurveChain(CurveKind kind, std::uint32_t start, std::uint32_t firstEdge,
        const std::vector<EdgeRecord>& edges,
        const std::vector<std::vector<std::uint32_t>>& incident,
        std::vector<std::uint8_t>& used, const OptimizeCancelFn& cancelled,
        std::size_t& work) {
        Curve curve{};
        curve.kind = kind;
        std::uint32_t current = start;
        std::uint32_t edgeId = firstEdge;
        curve.vertices.push_back(start);
        for (std::size_t steps = 0u; steps <= edges.size(); ++steps) {
            if ((work++ % 4096u) == 0u && cancelled && cancelled()) return false;
            if (used[edgeId]) break;
            used[edgeId] = 1u;
            const EdgeRecord& edge = edges[edgeId];
            const std::uint32_t next = edge.a == current ? edge.b : edge.a;
            if (next == start) { curve.closed = true; break; }
            curve.vertices.push_back(next);
            if (incident[next].size() != 2u) break;
            const std::uint32_t nextEdge = incident[next][0] == edgeId ? incident[next][1] : incident[next][0];
            if (used[nextEdge]) break;
            current = next;
            edgeId = nextEdge;
        }
        if (curve.vertices.size() < 2u) return true;

        if (curves_.size() >= static_cast<std::size_t>(UINT32_MAX)) return false;
        const std::uint32_t curveId = static_cast<std::uint32_t>(curves_.size());
        curves_.push_back(std::move(curve));
        Curve& stored = curves_.back();
        for (const std::uint32_t vertex : stored.vertices) {
            vertexTags[vertex].curves.push_back(curveId);
            if (incident[vertex].size() != 2u) {
                if (vertexTags[vertex].pinned == UINT32_MAX) vertexTags[vertex].pinned = vertex;
                else if (vertexTags[vertex].pinned != vertex) vertexTags[vertex].pinned = UINT32_MAX;
            }
        }
        const std::size_t segmentCount = stored.closed ? stored.vertices.size() : stored.vertices.size() - 1u;
        for (std::size_t i = 0u; i < segmentCount; ++i) {
            const std::uint32_t a = stored.vertices[i];
            const std::uint32_t b = stored.vertices[(i + 1u) % stored.vertices.size()];
            if (curveSegments_.size() >= static_cast<std::size_t>(UINT32_MAX)) return false;
            const std::uint32_t segmentId = static_cast<std::uint32_t>(curveSegments_.size());
            curveSegments_.push_back({curveId, a, b});
            vertexCurveSegments_[a].push_back(segmentId);
            vertexCurveSegments_[b].push_back(segmentId);
        }
        if (stored.closed && !TryFitCircle(stored, cancelled) && cancelled && cancelled()) return false;
        return true;
    }

    bool TryFitCircle(Curve& curve, const OptimizeCancelFn& cancelled) const {
        if (curve.vertices.size() < 8u) return false;
        std::vector<XMFLOAT3> orderedPoints;
        orderedPoints.reserve(curve.vertices.size());
        for (std::size_t i = 0u; i < curve.vertices.size(); ++i) {
            if ((i % 4096u) == 0u && cancelled && cancelled()) return false;
            orderedPoints.push_back(ToXM(sourcePositions_[curve.vertices[i]]));
        }
        SourceCircleFit fit{};
        if (!FitSourceCircle(orderedPoints, planeTolerance_, 1.0e-3f, fit)) return false;
        if (cancelled && cancelled()) return false;
        const Vec3 fittedCenter = ToVec3(fit.center);
        const Vec3 normal = Normalize(ToVec3(fit.normal));
        const float radius = fit.radius;
        if (!IsFinite(fittedCenter) || !IsFinite(normal) || !std::isfinite(radius) || radius <= 0.0f) return false;
        const float radialTolerance = std::max(planeTolerance_, radius * 1.0e-3f);
        Vec3 radial = ProjectTangent(sourcePositions_[curve.vertices.front()] - fittedCenter, normal);
        if (!IsFinite(radial) || LenSq(radial) <= 1.0e-12f) return false;
        const Vec3 fittedU = Normalize(radial);
        const Vec3 fittedV = Normalize(Cross(normal, fittedU));
        curve.circleValid = true;
        curve.circleCenter = fittedCenter;
        curve.circleNormal = normal;
        curve.circleAxisU = fittedU;
        curve.circleAxisV = fittedV;
        curve.circleRadius = radius;
        curve.circleTolerance = radialTolerance;
        return true;
    }

    void AppendMemberSegments(std::uint32_t u, std::uint32_t v,
        const std::vector<std::uint32_t>& memberNext, std::uint32_t curveId,
        std::vector<std::uint32_t>& out) const {
        auto appendRoot = [&](std::uint32_t root) {
            std::uint32_t member = root;
            for (std::size_t steps = 0u; member != UINT32_MAX && steps < sourcePositions_.size(); ++steps) {
                if (member >= vertexCurveSegments_.size()) break;
                for (const std::uint32_t segmentId : vertexCurveSegments_[member]) {
                    if (segmentId < curveSegments_.size() && curveSegments_[segmentId].curve == curveId) out.push_back(segmentId);
                }
                member = memberNext[member];
            }
        };
        appendRoot(u); appendRoot(v);
    }

    static Vec3 ClosestPointOnSegment(const Vec3& p, const Vec3& a, const Vec3& b) noexcept {
        const Vec3 edge = b - a;
        const float denominator = LenSq(edge);
        if (!std::isfinite(denominator) || denominator <= 1.0e-20f) return a;
        const float t = std::clamp(Dot(p - a, edge) / denominator, 0.0f, 1.0f);
        return a + edge * t;
    }

    static float CircleAngle(const Curve& curve, const Vec3& p) noexcept {
        const Vec3 d = p - curve.circleCenter;
        return std::atan2(Dot(d, curve.circleAxisV), Dot(d, curve.circleAxisU));
    }

    Vec3 ClosestCirclePointOnSegment(const Curve& curve, const CurveSegment& segment,
        const Vec3& query) const {
        const float a = CircleAngle(curve, sourcePositions_[segment.a]);
        const float b = CircleAngle(curve, sourcePositions_[segment.b]);
        const float q = CircleAngle(curve, query);
        const float delta = std::atan2(std::sin(b - a), std::cos(b - a));
        const float offset = std::atan2(std::sin(q - a), std::cos(q - a));
        const float t = std::abs(delta) > 1.0e-7f ? std::clamp(offset / delta, 0.0f, 1.0f) : 0.0f;
        const float angle = a + delta * t;
        return curve.circleCenter + curve.circleAxisU * (curve.circleRadius * std::cos(angle)) +
            curve.circleAxisV * (curve.circleRadius * std::sin(angle));
    }

    bool ProjectToLocalCurve(const Curve& curve, const std::vector<std::uint32_t>& segments,
        const Vec3& query, Vec3& result) const {
        float bestDistanceSq = std::numeric_limits<float>::infinity();
        bool found = false;
        for (const std::uint32_t id : segments) {
            if (id >= curveSegments_.size()) continue;
            const CurveSegment& segment = curveSegments_[id];
            if (segment.curve >= curves_.size()) continue;
            const Vec3 candidate = curve.circleValid
                ? ClosestCirclePointOnSegment(curve, segment, query)
                : ClosestPointOnSegment(query, sourcePositions_[segment.a], sourcePositions_[segment.b]);
            const float distanceSq = LenSq(candidate - query);
            if (std::isfinite(distanceSq) && distanceSq < bestDistanceSq) {
                bestDistanceSq = distanceSq; result = candidate; found = true;
            }
        }
        return found && bestDistanceSq <= maxCandidateMoveSq_;
    }

    bool PointFitsLocalCurve(const Curve& curve, const std::vector<std::uint32_t>& segments,
        const Vec3& point, float tolerance) const {
        float bestDistanceSq = std::numeric_limits<float>::infinity();
        for (const std::uint32_t id : segments) {
            if (id >= curveSegments_.size()) continue;
            const CurveSegment& segment = curveSegments_[id];
            const Vec3 nearest = curve.circleValid
                ? ClosestCirclePointOnSegment(curve, segment, point)
                : ClosestPointOnSegment(point, sourcePositions_[segment.a], sourcePositions_[segment.b]);
            bestDistanceSq = std::min(bestDistanceSq, LenSq(nearest - point));
        }
        if (curve.circleValid) {
            const Vec3 radial = point - curve.circleCenter;
            return std::isfinite(bestDistanceSq) && bestDistanceSq <= tolerance * tolerance &&
                std::abs(Dot(radial, curve.circleNormal)) <= tolerance &&
                std::abs(Len(ProjectTangent(radial, curve.circleNormal)) - curve.circleRadius) <= tolerance;
        }
        return std::isfinite(bestDistanceSq) && bestDistanceSq <= tolerance * tolerance;
    }

    bool ProjectToPlanes(const std::vector<std::uint32_t>& planeIds, Vec3& point) const {
        if (planeIds.empty()) return IsFinite(point);
        const Vec3 origin = point;
        std::vector<const Plane*> independent;
        independent.reserve(3u);
        for (const std::uint32_t id : planeIds) {
            if (id >= planes_.size()) return false;
            const Plane& plane = planes_[id];
            if (independent.empty()) { independent.push_back(&plane); continue; }
            if (independent.size() == 1u) {
                const float crossSq = LenSq(Cross(independent[0]->normal, plane.normal));
                if (crossSq <= 1.0e-8f) {
                    if (std::abs(Dot(independent[0]->normal, plane.point - independent[0]->point)) > planeTolerance_ * 2.0f) return false;
                    continue;
                }
                independent.push_back(&plane); continue;
            }
            if (independent.size() == 2u) {
                const Vec3 lineDirection = Cross(independent[0]->normal, independent[1]->normal);
                const float denom = Dot(plane.normal, Normalize(lineDirection));
                if (std::abs(denom) > 1.0e-4f) independent.push_back(&plane);
            }
        }

        if (independent.size() == 1u) {
            const Plane& a = *independent[0];
            point = origin - a.normal * Dot(a.normal, origin - a.point);
        } else if (independent.size() == 2u) {
            const Plane& a = *independent[0]; const Plane& b = *independent[1];
            const Vec3 direction = Cross(a.normal, b.normal);
            const float denom = LenSq(direction);
            if (!std::isfinite(denom) || denom <= 1.0e-8f) return false;
            const float rhsA = -Dot(a.normal, origin - a.point);
            const float rhsB = -Dot(b.normal, origin - b.point);
            const Vec3 delta = (Cross(b.normal, direction) * rhsA +
                Cross(direction, a.normal) * rhsB) * (1.0f / denom);
            point = origin + delta;
        } else {
            const Plane& a = *independent[0]; const Plane& b = *independent[1]; const Plane& c = *independent[2];
            const Vec3 bc = Cross(b.normal, c.normal);
            const float determinant = Dot(a.normal, bc);
            if (!std::isfinite(determinant) || std::abs(determinant) <= 1.0e-5f) return false;
            const float rhsA = -Dot(a.normal, origin - a.point);
            const float rhsB = -Dot(b.normal, origin - b.point);
            const float rhsC = -Dot(c.normal, origin - c.point);
            point = origin + (bc * rhsA + Cross(c.normal, a.normal) * rhsB +
                Cross(a.normal, b.normal) * rhsC) * (1.0f / determinant);
        }
        return IsFinite(point);
    }

    bool AllPlaneResidualsFit(const std::vector<std::uint32_t>& planeIds,
        const Vec3& point, float tolerance) const {
        for (const std::uint32_t id : planeIds) {
            if (id >= planes_.size()) return false;
            const float residual = Dot(planes_[id].normal, point - planes_[id].point);
            if (!std::isfinite(residual) || std::abs(residual) > tolerance) return false;
        }
        return true;
    }
};
