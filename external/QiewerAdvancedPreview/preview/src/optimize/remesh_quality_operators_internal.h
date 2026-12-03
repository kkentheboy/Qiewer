// Included inside instant_remesher.cpp's anonymous namespace after
// SurfaceContraction. This operator only changes connectivity after every
// topology, source-fit, orientation, coverage, and collision check passes.

bool ImproveRetopoTriangleQuality(SurfaceContraction& surface, float rho,
    const OptimizeCancelFn& cancelled) {
    if (!surface.ready || !std::isfinite(rho) || rho <= 0.0f ||
        surface.faces.size() != surface.active.size() ||
        surface.faces.size() != surface.referenceCross.size() ||
        surface.positions.size() != surface.incident.size() ||
        surface.positions.size() != surface.neighbors.size() ||
        surface.querySeen.size() != surface.faces.size() ||
        surface.originalPositions.size() != surface.originalNormals.size() ||
        surface.originalPositions.size() != surface.originalIncident.size() ||
        surface.memberNext.size() != surface.positions.size() ||
        surface.originalPositions.size() != surface.positions.size() ||
        surface.sourceSampleSeen.size() != surface.originalIndices.size() / 3u ||
        surface.originalIndices.size() % 3u != 0u ||
        surface.faceCells.size() != surface.faces.size() ||
        (surface.features && (!surface.features->ready ||
            surface.featureTags.size() != surface.positions.size()))) return false;
    if (cancelled && cancelled()) return false;

    constexpr double kMinAngleGain = 1.0e-8;
    constexpr double kAngleRoundoff = 1.0e-12;
    constexpr float kSharpCosine = 0.7071067811865475244f;
    const float maxSourceError = 0.05f * rho;
    const float maxSourceErrorSq = maxSourceError * maxSourceError;
    const double maxNewDiagonal = std::max(1.8 * static_cast<double>(rho), 0.0);
    if (!std::isfinite(maxSourceError) || maxSourceError <= 0.0f ||
        !std::isfinite(maxSourceErrorSq) || !std::isfinite(maxNewDiagonal)) return false;

    auto finitePoint = [](const Vec3& p) noexcept {
        return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
    };
    auto squaredLength = [](const Vec3& p) noexcept {
        return static_cast<double>(p.x) * p.x +
            static_cast<double>(p.y) * p.y + static_cast<double>(p.z) * p.z;
    };
    auto triangleCross = [&](const std::array<Vec3, 3>& triangle) noexcept {
        return Cross(triangle[1] - triangle[0], triangle[2] - triangle[0]);
    };
    auto minimumAngle = [&](const std::array<Vec3, 3>& triangle, double& result) {
        result = 3.14159265358979323846;
        for (int k = 0; k < 3; ++k) {
            const PrecisePoint a = PrecisePoint(triangle[(k + 1) % 3]) - PrecisePoint(triangle[k]);
            const PrecisePoint b = PrecisePoint(triangle[(k + 2) % 3]) - PrecisePoint(triangle[k]);
            const PrecisePoint cross = PreciseCross(a, b);
            const double crossSq = PreciseDot(cross, cross);
            const double dot = PreciseDot(a, b);
            if (!std::isfinite(crossSq) || !std::isfinite(dot) || crossSq <= 0.0) return false;
            const double angle = std::atan2(std::sqrt(crossSq), dot);
            if (!std::isfinite(angle) || angle <= 0.0) return false;
            result = std::min(result, angle);
        }
        return std::isfinite(result);
    };
    auto stampQuery = [&]() {
        if (++surface.queryStamp == 0u) {
            std::fill(surface.querySeen.begin(), surface.querySeen.end(), 0u);
            ++surface.queryStamp;
        }
        return surface.queryStamp;
    };
    auto faceHasDirectedEdge = [](const std::array<std::uint32_t, 3>& face,
        std::uint32_t from, std::uint32_t to, std::uint32_t& opposite) {
        for (int k = 0; k < 3; ++k) {
            if (face[k] == from && face[(k + 1) % 3] == to) {
                opposite = face[(k + 2) % 3];
                return true;
            }
        }
        return false;
    };
    auto hasSharedCurve = [&](std::uint32_t u, std::uint32_t v) {
        if (!surface.features) return false;
        if (surface.featureTags.size() != surface.positions.size()) return true;
        const auto& a = surface.featureTags[u].curves;
        const auto& b = surface.featureTags[v].curves;
        for (const std::uint32_t curve : a) {
            if (std::binary_search(b.begin(), b.end(), curve)) return true;
        }
        return false;
    };
    auto hasPlaneFeature = [&](std::uint32_t u, std::uint32_t v) {
        if (!surface.features) return false;
        if (surface.featureTags.size() != surface.positions.size()) return true;
        const auto& a = surface.featureTags[u].planes;
        const auto& b = surface.featureTags[v].planes;
        if (a.size() >= 2u || b.size() >= 2u) return true;
        return !a.empty() && !b.empty() && a.front() != b.front();
    };
    auto valencePenalty = [&](std::uint32_t vertex, int degreeDelta) -> int {
        const int degree = static_cast<int>(surface.neighbors[vertex].size()) + degreeDelta;
        const int target = surface.boundary.size() == surface.positions.size() && surface.boundary[vertex] ? 4 : 6;
        return std::abs(degree - target);
    };

    std::size_t edgeWork = 0u;
    std::size_t forwardWork = 0u;
    for (int pass = 0; pass < 4; ++pass) {
        std::vector<std::pair<std::uint32_t, std::uint32_t>> candidates;
        for (std::uint32_t u = 0u; u < surface.neighbors.size(); ++u) {
            if ((edgeWork++ % 256u) == 0u && cancelled && cancelled()) return false;
            for (const std::uint32_t v : surface.neighbors[u]) {
                if (u < v) candidates.emplace_back(u, v);
            }
        }
        std::sort(candidates.begin(), candidates.end());
        bool changed = false;

        for (const auto& edge : candidates) {
            if ((edgeWork++ % 256u) == 0u && cancelled && cancelled()) return false;
            const std::uint32_t u = edge.first, v = edge.second;
            if (u >= surface.positions.size() || v >= surface.positions.size() ||
                !surface.neighbors[u].count(v) || hasSharedCurve(u, v) || hasPlaneFeature(u, v)) continue;

            std::uint32_t forwardFace = UINT32_MAX, reverseFace = UINT32_MAX;
            std::uint32_t w = UINT32_MAX, x = UINT32_MAX;
            std::size_t edgeFaceCount = 0u;
            for (const std::uint32_t t : surface.incident[u]) {
                if (t >= surface.faces.size() || !surface.active[t]) continue;
                const auto& face = surface.faces[t];
                bool hasU = false, hasV = false;
                for (const std::uint32_t vertex : face) { hasU |= vertex == u; hasV |= vertex == v; }
                if (!hasU || !hasV) continue;
                ++edgeFaceCount;
                std::uint32_t opposite = UINT32_MAX;
                if (faceHasDirectedEdge(face, u, v, opposite)) {
                    if (forwardFace != UINT32_MAX) { forwardFace = UINT32_MAX; break; }
                    forwardFace = t; w = opposite;
                } else if (faceHasDirectedEdge(face, v, u, opposite)) {
                    if (reverseFace != UINT32_MAX) { reverseFace = UINT32_MAX; break; }
                    reverseFace = t; x = opposite;
                } else {
                    forwardFace = reverseFace = UINT32_MAX;
                    break;
                }
            }
            if (edgeFaceCount != 2u || forwardFace == UINT32_MAX || reverseFace == UINT32_MAX ||
                forwardFace == reverseFace || w == UINT32_MAX || x == UINT32_MAX ||
                w == x || w == u || w == v || x == u || x == v ||
                !surface.incident[v].count(forwardFace) || !surface.incident[v].count(reverseFace) ||
                surface.neighbors[w].count(x)) continue;

            if (surface.features && !surface.features->EdgeAllows(surface.featureTags[w], surface.featureTags[x],
                    surface.positions[w], surface.positions[x])) continue;

            const auto old0 = surface.faces[forwardFace]; // cyclically (u,v,w)
            const auto old1 = surface.faces[reverseFace]; // cyclically (v,u,x)
            const auto oldTri0 = surface.Triangle(forwardFace);
            const auto oldTri1 = surface.Triangle(reverseFace);
            const std::array<Vec3, 3> newTri0{surface.positions[w], surface.positions[u], surface.positions[x]};
            const std::array<Vec3, 3> newTri1{surface.positions[w], surface.positions[x], surface.positions[v]};
            if (!finitePoint(newTri0[0]) || !finitePoint(newTri0[1]) || !finitePoint(newTri0[2]) ||
                !finitePoint(newTri1[0]) || !finitePoint(newTri1[1]) || !finitePoint(newTri1[2])) continue;

            const Vec3 oldCross0 = triangleCross(oldTri0), oldCross1 = triangleCross(oldTri1);
            const Vec3 newCross0 = triangleCross(newTri0), newCross1 = triangleCross(newTri1);
            const double oldCross02 = squaredLength(oldCross0), oldCross12 = squaredLength(oldCross1);
            const double newCross02 = squaredLength(newCross0), newCross12 = squaredLength(newCross1);
            if (!std::isfinite(oldCross02) || !std::isfinite(oldCross12) ||
                !std::isfinite(newCross02) || !std::isfinite(newCross12) ||
                oldCross02 <= 1.0e-24 || oldCross12 <= 1.0e-24 ||
                newCross02 <= 1.0e-24 || newCross12 <= 1.0e-24) continue;

            const Vec3 oldNormal0 = oldCross0 * (1.0f / Len(oldCross0));
            const Vec3 oldNormal1 = oldCross1 * (1.0f / Len(oldCross1));
            if (!finitePoint(oldNormal0) || !finitePoint(oldNormal1) ||
                Dot(oldNormal0, oldNormal1) < kSharpCosine) continue;

            bool orientationOkay = true;
            const std::uint32_t oldFaceIds[2] = {forwardFace, reverseFace};
            const Vec3 newCrosses[2] = {newCross0, newCross1};
            const double newCrossSq[2] = {newCross02, newCross12};
            for (int newIndex = 0; newIndex < 2; ++newIndex) {
                for (const std::uint32_t oldFaceId : oldFaceIds) {
                    const Vec3& reference = surface.referenceCross[oldFaceId];
                    const double referenceSq = squaredLength(reference);
                    const double signedArea = static_cast<double>(newCrosses[newIndex].x) * reference.x +
                        static_cast<double>(newCrosses[newIndex].y) * reference.y +
                        static_cast<double>(newCrosses[newIndex].z) * reference.z;
                    if (!std::isfinite(referenceSq) || referenceSq <= 1.0e-24 ||
                        newCrossSq[newIndex] <= referenceSq * 1.0e-6 ||
                        !std::isfinite(signedArea) ||
                        signedArea <= 0.10 * std::sqrt(newCrossSq[newIndex] * referenceSq)) {
                        orientationOkay = false; break;
                    }
                }
                if (!orientationOkay) break;
            }
            if (!orientationOkay) continue;

            const double oldDiagonal = std::sqrt(squaredLength(surface.positions[u] - surface.positions[v]));
            const double newDiagonal = std::sqrt(squaredLength(surface.positions[w] - surface.positions[x]));
            if (!std::isfinite(oldDiagonal) || !std::isfinite(newDiagonal) ||
                newDiagonal > std::max(oldDiagonal, maxNewDiagonal)) continue;

            double oldMinAngle0 = 0.0, oldMinAngle1 = 0.0, newMinAngle0 = 0.0, newMinAngle1 = 0.0;
            if (!minimumAngle(oldTri0, oldMinAngle0) || !minimumAngle(oldTri1, oldMinAngle1) ||
                !minimumAngle(newTri0, newMinAngle0) || !minimumAngle(newTri1, newMinAngle1)) continue;
            const double oldMinimum = std::min(oldMinAngle0, oldMinAngle1);
            const double newMinimum = std::min(newMinAngle0, newMinAngle1);
            const int oldValencePenalty = valencePenalty(u, 0) + valencePenalty(v, 0) +
                valencePenalty(w, 0) + valencePenalty(x, 0);
            const int newValencePenalty = valencePenalty(u, -1) + valencePenalty(v, -1) +
                valencePenalty(w, 1) + valencePenalty(x, 1);
            const bool angleImproved = newMinimum > oldMinimum + kMinAngleGain;
            const bool valenceImprovedWithoutAngleLoss = newValencePenalty < oldValencePenalty &&
                newMinimum + kAngleRoundoff >= oldMinimum;
            if (!angleImproved && !valenceImprovedWithoutAngleLoss) continue;

            const std::array<Vec3, 3> newTriangles[2] = {newTri0, newTri1};
            const Vec3 newCrossArray[2] = {newCross0, newCross1};
            bool sourceFitOkay = true;
            for (int i = 0; i < 2; ++i) {
                const Vec3 centroid = (newTriangles[i][0] + newTriangles[i][1] + newTriangles[i][2]) * (1.0f / 3.0f);
                Vec3 nearestNormal{};
                if (!finitePoint(centroid)) { sourceFitOkay = false; break; }
                surface.sourceSurface.ClosestPointWithNormal(centroid, nearestNormal);
                if (!finitePoint(nearestNormal) || Dot(newCrossArray[i], nearestNormal) <= 0.0f) {
                    sourceFitOkay = false; break;
                }
                const Vec3 reference = newCrossArray[i] * static_cast<float>(1.0 / std::sqrt(newCrossSq[i]));
                if (!FacetSamplesFitSource(surface.sourceSurface, newTriangles[i], reference, maxSourceError)) {
                    sourceFitOkay = false; break;
                }
            }
            if (!sourceFitOkay) continue;

            bool interrupted = false;
            auto hasGlobalCollision = [&](const std::array<Vec3, 3>& triangle) {
                // Each proposed facet must visit every possible unchanged facet.
                const std::uint32_t collisionStamp = stampQuery();
                auto overlapsUnchanged = [&](std::uint32_t t, const std::array<Vec3, 3>& triangle) {
                    if (t >= surface.active.size() || !surface.active[t] || t == forwardFace || t == reverseFace ||
                        surface.querySeen[t] == collisionStamp) return false;
                    surface.querySeen[t] = collisionStamp;
                    if ((forwardWork++ % 256u) == 0u && cancelled && cancelled()) { interrupted = true; return false; }
                    return TrianglesOverlapInterior(triangle, surface.Triangle(t), surface.intersectionTolerance);
                };
                for (const std::uint32_t t : surface.broadFaces) {
                    if (overlapsUnchanged(t, triangle)) return true;
                    if (interrupted) return false;
                }
                const auto [low, high] = surface.CellBounds(triangle);
                const std::int64_t cellCount = static_cast<std::int64_t>(high[0] - low[0] + 1) *
                    (high[1] - low[1] + 1) * (high[2] - low[2] + 1);
                if (cellCount > 64) {
                    for (std::uint32_t t = 0u; t < surface.faces.size(); ++t) {
                        if (overlapsUnchanged(t, triangle)) return true;
                        if (interrupted) return false;
                    }
                    return false;
                }
                for (int cx = low[0]; cx <= high[0]; ++cx) for (int cy = low[1]; cy <= high[1]; ++cy) {
                    for (int cz = low[2]; cz <= high[2]; ++cz) {
                        const auto found = surface.cells.find(SurfaceContraction::Cell{cx, cy, cz});
                        if (found == surface.cells.end()) continue;
                        for (const std::uint32_t t : found->second) {
                            if (overlapsUnchanged(t, triangle)) return true;
                            if (interrupted) return false;
                        }
                    }
                }
                return false;
            };
            const bool firstCollision = hasGlobalCollision(newTri0);
            if (interrupted) return false;
            if (firstCollision) continue;
            const bool secondCollision = hasGlobalCollision(newTri1);
            if (interrupted) return false;
            if (secondCollision || TrianglesOverlapInterior(newTri0, newTri1, surface.intersectionTolerance)) continue;
            if (cancelled && cancelled()) return false;

            std::uint32_t coverageStamp = ++surface.sourceSampleStamp;
            if (coverageStamp == 0u) {
                std::fill(surface.sourceSampleSeen.begin(), surface.sourceSampleSeen.end(), 0u);
                coverageStamp = ++surface.sourceSampleStamp;
            }
            bool coverageInterrupted = false;
            auto sampleCovered = [&](const Vec3& sourcePoint, const Vec3& sourceNormal) {
                for (int i = 0; i < 2; ++i) {
                    if (Dot(newCrossArray[i], sourceNormal) < 0.25f * Len(newCrossArray[i])) continue;
                    const Vec3 nearest = ClosestPointOnTriangle(sourcePoint,
                        newTriangles[i][0], newTriangles[i][1], newTriangles[i][2]);
                    if (LenSq(nearest - sourcePoint) <= maxSourceErrorSq) return true;
                }
                const std::uint32_t queryStamp = stampQuery();
                auto unchangedCovers = [&](std::uint32_t t) {
                    if (t >= surface.active.size() || !surface.active[t] || t == forwardFace || t == reverseFace ||
                        surface.querySeen[t] == queryStamp) return false;
                    surface.querySeen[t] = queryStamp;
                    if ((forwardWork++ % 256u) == 0u && cancelled && cancelled()) { coverageInterrupted = true; return false; }
                    const auto triangle = surface.Triangle(t);
                    const Vec3 cross = triangleCross(triangle);
                    const float length = Len(cross);
                    if (!std::isfinite(length) || length <= 0.0f || Dot(cross, sourceNormal) < 0.25f * length) return false;
                    const Vec3 nearest = ClosestPointOnTriangle(sourcePoint, triangle[0], triangle[1], triangle[2]);
                    return LenSq(nearest - sourcePoint) <= maxSourceErrorSq;
                };
                for (const std::uint32_t t : surface.broadFaces) {
                    if (unchangedCovers(t)) return true;
                    if (coverageInterrupted) return false;
                }
                const Vec3 offset{maxSourceError, maxSourceError, maxSourceError};
                const auto [low, high] = surface.CellBounds({sourcePoint - offset, sourcePoint, sourcePoint + offset});
                const std::int64_t cellCount = static_cast<std::int64_t>(high[0] - low[0] + 1) *
                    (high[1] - low[1] + 1) * (high[2] - low[2] + 1);
                if (cellCount > 64) {
                    for (std::uint32_t t = 0u; t < surface.faces.size(); ++t) {
                        if (unchangedCovers(t)) return true;
                        if (coverageInterrupted) return false;
                    }
                    return false;
                }
                for (int cx = low[0]; cx <= high[0]; ++cx) for (int cy = low[1]; cy <= high[1]; ++cy) {
                    for (int cz = low[2]; cz <= high[2]; ++cz) {
                        const auto found = surface.cells.find(SurfaceContraction::Cell{cx, cy, cz});
                        if (found == surface.cells.end()) continue;
                        for (const std::uint32_t t : found->second) {
                            if (unchangedCovers(t)) return true;
                            if (coverageInterrupted) return false;
                        }
                    }
                }
                return false;
            };

            bool coverageOkay = true;
            const std::uint32_t roots[4] = {u, v, w, x};
            for (const std::uint32_t root : roots) {
                for (std::uint32_t member = root, steps = 0u;
                     member != UINT32_MAX && steps < surface.memberNext.size();
                     member = surface.memberNext[member], ++steps) {
                    if (member >= surface.originalPositions.size() || member >= surface.originalNormals.size()) {
                        coverageOkay = false; break;
                    }
                    if ((forwardWork++ % 256u) == 0u && cancelled && cancelled()) {
                        coverageInterrupted = true; coverageOkay = false; break;
                    }
                    if (!sampleCovered(surface.originalPositions[member], surface.originalNormals[member])) {
                        coverageOkay = false; break;
                    }
                    for (const std::uint32_t t : surface.originalIncident[member]) {
                        if (t >= surface.originalIndices.size() / 3u || surface.sourceSampleSeen[t] == coverageStamp) continue;
                        surface.sourceSampleSeen[t] = coverageStamp;
                        const std::uint32_t a = surface.originalIndices[t * 3u + 0u];
                        const std::uint32_t b = surface.originalIndices[t * 3u + 1u];
                        const std::uint32_t c = surface.originalIndices[t * 3u + 2u];
                        if (a >= surface.originalPositions.size() || b >= surface.originalPositions.size() ||
                            c >= surface.originalPositions.size()) { coverageOkay = false; break; }
                        const Vec3 centroid = (surface.originalPositions[a] + surface.originalPositions[b] +
                            surface.originalPositions[c]) * (1.0f / 3.0f);
                        const Vec3 normal = Normalize(surface.referenceCross[t], surface.originalNormals[member]);
                        if (!finitePoint(centroid) || !sampleCovered(centroid, normal)) { coverageOkay = false; break; }
                    }
                    if (!coverageOkay) break;
                }
                if (!coverageOkay) break;
            }
            if (coverageInterrupted) return false;
            if (!coverageOkay) continue;
            if (cancelled && cancelled()) return false;

            // All admission checks are complete; mutate the two faces and their
            // exact local connectivity as one short commit block.
            surface.RemoveFace(forwardFace);
            surface.RemoveFace(reverseFace);
            for (const std::uint32_t vertex : old0) surface.incident[vertex].erase(forwardFace);
            for (const std::uint32_t vertex : old1) surface.incident[vertex].erase(reverseFace);
            surface.faces[forwardFace] = {w, u, x};
            surface.faces[reverseFace] = {w, x, v};
            for (const std::uint32_t vertex : surface.faces[forwardFace]) surface.incident[vertex].insert(forwardFace);
            for (const std::uint32_t vertex : surface.faces[reverseFace]) surface.incident[vertex].insert(reverseFace);
            surface.neighbors[u].erase(v); surface.neighbors[v].erase(u);
            surface.neighbors[w].insert(x); surface.neighbors[x].insert(w);
            surface.InsertFace(forwardFace);
            surface.InsertFace(reverseFace);
            changed = true;
        }
        if (!changed) break;
    }
    return !(cancelled && cancelled());
}
