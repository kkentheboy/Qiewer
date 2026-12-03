struct FeatureGeometryObliqueBoxFixture final {
    ModelData model;
    std::array<DirectX::XMFLOAT3, 3> planeAxes{};
    std::array<DirectX::XMFLOAT3, 8> corners{};
    double diagonal = 0.0;
};

double FeatureGeometryDot(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b) {
    return static_cast<double>(a.x) * b.x +
           static_cast<double>(a.y) * b.y +
           static_cast<double>(a.z) * b.z;
}

double FeatureGeometryLength(const DirectX::XMFLOAT3& p) {
    return std::sqrt(static_cast<double>(p.x) * p.x +
                     static_cast<double>(p.y) * p.y +
                     static_cast<double>(p.z) * p.z);
}

double FeatureGeometryDistance(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b) {
    return FeatureGeometryLength({a.x - b.x, a.y - b.y, a.z - b.z});
}

double FeatureGeometryPlaneResidual(
    const DirectX::XMFLOAT3& point,
    const DirectX::XMFLOAT3& outwardNormal) {
    return std::abs(FeatureGeometryDot(point, outwardNormal) - 1.0);
}

double FeatureGeometryPointSegmentDistance(
    const DirectX::XMFLOAT3& point,
    const DirectX::XMFLOAT3& start,
    const DirectX::XMFLOAT3& end,
    double* outParameter = nullptr) {
    const double dx = static_cast<double>(end.x) - start.x;
    const double dy = static_cast<double>(end.y) - start.y;
    const double dz = static_cast<double>(end.z) - start.z;
    const double lengthSquared = dx * dx + dy * dy + dz * dz;
    if (lengthSquared <= 0.0) return FeatureGeometryDistance(point, start);
    const double px = static_cast<double>(point.x) - start.x;
    const double py = static_cast<double>(point.y) - start.y;
    const double pz = static_cast<double>(point.z) - start.z;
    const double parameter = std::clamp((px * dx + py * dy + pz * dz) / lengthSquared, 0.0, 1.0);
    if (outParameter) *outParameter = parameter;
    const DirectX::XMFLOAT3 closest{
        static_cast<float>(start.x + parameter * dx),
        static_cast<float>(start.y + parameter * dy),
        static_cast<float>(start.z + parameter * dz)};
    return FeatureGeometryDistance(point, closest);
}

DirectX::XMFLOAT3 FeatureGeometryRotate(
    const DirectX::XMFLOAT3& point,
    const double rotation[3][3]) {
    return {
        static_cast<float>(rotation[0][0] * point.x + rotation[0][1] * point.y + rotation[0][2] * point.z),
        static_cast<float>(rotation[1][0] * point.x + rotation[1][1] * point.y + rotation[1][2] * point.z),
        static_cast<float>(rotation[2][0] * point.x + rotation[2][1] * point.y + rotation[2][2] * point.z)};
}

DirectX::XMFLOAT3 FeatureGeometryFromLocal(
    const FeatureGeometryObliqueBoxFixture& fixture,
    const DirectX::XMFLOAT3& point) {
    return {
        fixture.planeAxes[0].x * point.x + fixture.planeAxes[1].x * point.y + fixture.planeAxes[2].x * point.z,
        fixture.planeAxes[0].y * point.x + fixture.planeAxes[1].y * point.y + fixture.planeAxes[2].y * point.z,
        fixture.planeAxes[0].z * point.x + fixture.planeAxes[1].z * point.y + fixture.planeAxes[2].z * point.z};
}

int FeatureGeometryTestSourceCircleRecognition() {
    constexpr std::size_t kCirclePoints = 32u;
    constexpr double kCircleRadius = 0.8;
    const DirectX::XMFLOAT3 circleCenter{2.0f, -3.0f, 0.5f};
    std::vector<DirectX::XMFLOAT3> circle;
    circle.reserve(kCirclePoints);
    for (std::size_t i = 0u; i < kCirclePoints; ++i) {
        const double angle = 2.0 * static_cast<double>(kPi) * i / kCirclePoints;
        circle.push_back({
            circleCenter.x + static_cast<float>(kCircleRadius * std::cos(angle)),
            circleCenter.y + static_cast<float>(kCircleRadius * std::sin(angle)),
            circleCenter.z});
    }

    detail::SourceCircleFit fit{};
    CHECK(detail::FitSourceCircle(circle, 1.0e-4f, 1.0e-3f, fit),
          "An ordered closed 32-point circle must pass source-circle recognition");
    CHECK(FeatureGeometryDistance(circleCenter, fit.center) <= 1.0e-5 &&
          std::abs(static_cast<double>(fit.radius) - kCircleRadius) <= 1.0e-5,
          "Source-circle fit must recover the expected center and radius");
    CHECK(std::abs(std::abs(fit.normal.z) - 1.0f) <= 1.0e-5f,
          "Source-circle fit must recover the circle plane normal");

    std::vector<DirectX::XMFLOAT3> ellipse;
    std::vector<DirectX::XMFLOAT3> openArc;
    ellipse.reserve(kCirclePoints);
    openArc.reserve(kCirclePoints / 2u);
    for (std::size_t i = 0u; i < kCirclePoints; ++i) {
        const double angle = 2.0 * static_cast<double>(kPi) * i / kCirclePoints;
        ellipse.push_back({
            static_cast<float>(std::cos(angle)),
            static_cast<float>(1.08 * std::sin(angle)),
            0.0f});
        if (i < kCirclePoints / 2u) {
            openArc.push_back({
                static_cast<float>(std::cos(angle)),
                static_cast<float>(std::sin(angle)),
                0.0f});
        }
    }
    CHECK(!detail::FitSourceCircle(ellipse, 1.0e-4f, 1.0e-3f, fit),
          "An ellipse with 8% axis mismatch must not pass a 0.1% circle-fit tolerance");
    CHECK(!detail::FitSourceCircle(openArc, 1.0e-4f, 1.0e-3f, fit),
          "An open circular arc must not pass closed-loop circle recognition");

    std::vector<DirectX::XMFLOAT3> warped = circle;
    warped[kCirclePoints / 4u].z += 0.005f;
    CHECK(!detail::FitSourceCircle(warped, 1.0e-4f, 1.0e-3f, fit),
          "A nonplanar circular loop must not pass source-circle recognition");

    std::vector<DirectX::XMFLOAT3> backtracking = circle;
    for (std::size_t i = kCirclePoints - 2u; i > 0u; --i) {
        backtracking.push_back(circle[i]);
    }
    CHECK(!detail::FitSourceCircle(backtracking, 1.0e-4f, 1.0e-3f, fit),
          "A backtracking vertex order must not pass closed-loop circle recognition");
    return 0;
}

FeatureGeometryObliqueBoxFixture FeatureGeometryMakeObliqueBox() {
    FeatureGeometryObliqueBoxFixture fixture{};
    fixture.model = MakeSubdividedCube(8);
    fixture.model.sourcePath = L"feature_geometry_oblique_box.obj";

    const double inverseAxisLength = 1.0 / std::sqrt(14.0);
    const double ax = inverseAxisLength;
    const double ay = 2.0 * inverseAxisLength;
    const double az = 3.0 * inverseAxisLength;
    const double angle = 0.57;
    const double cosine = std::cos(angle);
    const double sine = std::sin(angle);
    const double oneMinusCosine = 1.0 - cosine;
    const double rotation[3][3] = {
        {cosine + oneMinusCosine * ax * ax,
         oneMinusCosine * ax * ay - sine * az,
         oneMinusCosine * ax * az + sine * ay},
        {oneMinusCosine * ay * ax + sine * az,
         cosine + oneMinusCosine * ay * ay,
         oneMinusCosine * ay * az - sine * ax},
        {oneMinusCosine * az * ax - sine * ay,
         oneMinusCosine * az * ay + sine * ax,
         cosine + oneMinusCosine * az * az},
    };

    for (std::size_t axis = 0u; axis < 3u; ++axis) {
        fixture.planeAxes[axis] = {
            static_cast<float>(rotation[0][axis]),
            static_cast<float>(rotation[1][axis]),
            static_cast<float>(rotation[2][axis])};
    }
    for (Vertex& vertex : fixture.model.vertices) {
        vertex.position = FeatureGeometryRotate(vertex.position, rotation);
        vertex.normal = FeatureGeometryRotate(vertex.normal, rotation);
    }

    fixture.model.boundsMin = {FLT_MAX, FLT_MAX, FLT_MAX};
    fixture.model.boundsMax = {-FLT_MAX, -FLT_MAX, -FLT_MAX};
    for (const Vertex& vertex : fixture.model.vertices) {
        fixture.model.boundsMin.x = std::min(fixture.model.boundsMin.x, vertex.position.x);
        fixture.model.boundsMin.y = std::min(fixture.model.boundsMin.y, vertex.position.y);
        fixture.model.boundsMin.z = std::min(fixture.model.boundsMin.z, vertex.position.z);
        fixture.model.boundsMax.x = std::max(fixture.model.boundsMax.x, vertex.position.x);
        fixture.model.boundsMax.y = std::max(fixture.model.boundsMax.y, vertex.position.y);
        fixture.model.boundsMax.z = std::max(fixture.model.boundsMax.z, vertex.position.z);
    }
    fixture.diagonal = FeatureGeometryDistance(fixture.model.boundsMin, fixture.model.boundsMax);

    std::size_t cornerIndex = 0u;
    for (int sx : {-1, 1}) {
        for (int sy : {-1, 1}) {
            for (int sz : {-1, 1}) {
                fixture.corners[cornerIndex++] = FeatureGeometryRotate(
                    {static_cast<float>(sx), static_cast<float>(sy), static_cast<float>(sz)}, rotation);
            }
        }
    }
    return fixture;
}

ModelData FeatureGeometryMakeAnnularCylinder(std::uint32_t segments, bool openPlanarAnnulus) {
    constexpr double kOuterRadius = 1.0;
    constexpr double kInnerRadius = 0.45;
    constexpr double kHalfHeight = 0.05;
    ModelData model{};
    model.sourcePath = openPlanarAnnulus
        ? L"feature_geometry_open_annulus.obj"
        : L"feature_geometry_closed_annular_cylinder.obj";
    model.formatLabel = L"OBJ";

    if (openPlanarAnnulus) {
        model.vertices.reserve(static_cast<std::size_t>(segments) * 2u);
        for (std::uint32_t i = 0u; i < segments; ++i) {
            const double angle = 2.0 * static_cast<double>(kPi) * i / segments;
            const float x = static_cast<float>(kOuterRadius * std::cos(angle));
            const float y = static_cast<float>(kOuterRadius * std::sin(angle));
            Vertex outer{};
            outer.position = {x, y, 0.0f};
            outer.normal = {0.0f, 0.0f, 1.0f};
            outer.uv0 = {static_cast<float>(i) / segments, 1.0f};
            outer.uv1 = outer.uv0;
            model.vertices.push_back(outer);
            Vertex inner{};
            inner.position = {x * static_cast<float>(kInnerRadius), y * static_cast<float>(kInnerRadius), 0.0f};
            inner.normal = {0.0f, 0.0f, 1.0f};
            inner.uv0 = {static_cast<float>(i) / segments, 0.0f};
            inner.uv1 = inner.uv0;
            model.vertices.push_back(inner);
        }
        model.indices.reserve(static_cast<std::size_t>(segments) * 6u);
        for (std::uint32_t i = 0u; i < segments; ++i) {
            const std::uint32_t next = (i + 1u) % segments;
            const std::uint32_t outerA = i * 2u;
            const std::uint32_t innerA = outerA + 1u;
            const std::uint32_t outerB = next * 2u;
            const std::uint32_t innerB = outerB + 1u;
            model.indices.insert(model.indices.end(), {outerA, outerB, innerB, outerA, innerB, innerA});
        }
        model.boundsMin = {-1.0f, -1.0f, 0.0f};
        model.boundsMax = {1.0f, 1.0f, 0.0f};
    } else {
        model.vertices.reserve(static_cast<std::size_t>(segments) * 4u);
        for (std::uint32_t i = 0u; i < segments; ++i) {
            const double angle = 2.0 * static_cast<double>(kPi) * i / segments;
            const float x = static_cast<float>(kOuterRadius * std::cos(angle));
            const float y = static_cast<float>(kOuterRadius * std::sin(angle));
            const float innerX = x * static_cast<float>(kInnerRadius);
            const float innerY = y * static_cast<float>(kInnerRadius);
            Vertex outerTop{};
            outerTop.position = {x, y, static_cast<float>(kHalfHeight)};
            outerTop.normal = {x, y, 0.0f};
            outerTop.uv0 = {static_cast<float>(i) / segments, 1.0f};
            outerTop.uv1 = outerTop.uv0;
            model.vertices.push_back(outerTop);
            Vertex innerTop{};
            innerTop.position = {innerX, innerY, static_cast<float>(kHalfHeight)};
            innerTop.normal = {-x, -y, 0.0f};
            innerTop.uv0 = {static_cast<float>(i) / segments, 0.0f};
            innerTop.uv1 = innerTop.uv0;
            model.vertices.push_back(innerTop);
            Vertex outerBottom = outerTop;
            outerBottom.position.z = static_cast<float>(-kHalfHeight);
            model.vertices.push_back(outerBottom);
            Vertex innerBottom = innerTop;
            innerBottom.position.z = static_cast<float>(-kHalfHeight);
            model.vertices.push_back(innerBottom);
        }
        model.indices.reserve(static_cast<std::size_t>(segments) * 24u);
        for (std::uint32_t i = 0u; i < segments; ++i) {
            const std::uint32_t next = (i + 1u) % segments;
            const std::uint32_t outerTopA = i * 4u;
            const std::uint32_t innerTopA = outerTopA + 1u;
            const std::uint32_t outerBottomA = outerTopA + 2u;
            const std::uint32_t innerBottomA = outerTopA + 3u;
            const std::uint32_t outerTopB = next * 4u;
            const std::uint32_t innerTopB = outerTopB + 1u;
            const std::uint32_t outerBottomB = outerTopB + 2u;
            const std::uint32_t innerBottomB = outerTopB + 3u;
            model.indices.insert(model.indices.end(), {
                outerTopA, outerTopB, innerTopB, outerTopA, innerTopB, innerTopA,
                outerBottomA, innerBottomA, innerBottomB, outerBottomA, innerBottomB, outerBottomB,
                outerBottomA, outerBottomB, outerTopB, outerBottomA, outerTopB, outerTopA,
                innerBottomA, innerTopA, innerTopB, innerBottomA, innerTopB, innerBottomB});
        }
        model.boundsMin = {-1.0f, -1.0f, static_cast<float>(-kHalfHeight)};
        model.boundsMax = {1.0f, 1.0f, static_cast<float>(kHalfHeight)};
    }

    model.materials.push_back({});
    model.submeshes.push_back({0u, static_cast<std::uint32_t>(model.indices.size()), 0u, {}});
    return model;
}

ModelData FeatureGeometryMakeEllipticalCylinder() {
    ModelData model = FeatureGeometryMakeAnnularCylinder(256u, false);
    model.sourcePath = L"feature_geometry_elliptical_annular_cylinder.obj";
    constexpr float kYScale = 1.08f;
    for (Vertex& vertex : model.vertices) {
        vertex.position.y *= kYScale;
        vertex.normal.y /= kYScale;
        const double normalLength = FeatureGeometryLength(vertex.normal);
        if (normalLength > 0.0) {
            vertex.normal.x = static_cast<float>(vertex.normal.x / normalLength);
            vertex.normal.y = static_cast<float>(vertex.normal.y / normalLength);
            vertex.normal.z = static_cast<float>(vertex.normal.z / normalLength);
        }
    }
    model.boundsMin.y *= kYScale;
    model.boundsMax.y *= kYScale;
    return model;
}

std::uint32_t FeatureGeometryTopologyIndex(const OptimizedModelResult& result, std::uint32_t index) {
    if (result.topologyVertexRepresentatives.empty() ||
        index >= result.topologyVertexRepresentatives.size()) {
        return index;
    }
    return result.topologyVertexRepresentatives[index];
}

std::uint64_t FeatureGeometryPackEdge(std::uint32_t a, std::uint32_t b) {
    const std::uint32_t lo = std::min(a, b);
    const std::uint32_t hi = std::max(a, b);
    return (static_cast<std::uint64_t>(lo) << 32u) | hi;
}

struct FeatureGeometryTopologySummary final {
    std::size_t usedVertices = 0u;
    std::size_t edges = 0u;
    std::size_t faces = 0u;
    std::size_t openEdges = 0u;
    std::size_t boundaryLoops = 0u;
    std::int64_t eulerCharacteristic = 0;
    bool boundaryVerticesHaveDegreeTwo = true;
};

FeatureGeometryTopologySummary FeatureGeometryAnalyzeTopology(const OptimizedModelResult& result) {
    FeatureGeometryTopologySummary summary{};
    if (!result.model) return summary;
    std::unordered_set<std::uint32_t> usedVertices;
    std::unordered_map<std::uint64_t, std::size_t> edgeCounts;
    const auto& indices = result.model->indices;
    for (std::size_t i = 0u; i + 2u < indices.size(); i += 3u) {
        std::uint32_t face[3] = {
            FeatureGeometryTopologyIndex(result, indices[i]),
            FeatureGeometryTopologyIndex(result, indices[i + 1u]),
            FeatureGeometryTopologyIndex(result, indices[i + 2u])};
        if (face[0] >= result.model->vertices.size() ||
            face[1] >= result.model->vertices.size() ||
            face[2] >= result.model->vertices.size()) {
            continue;
        }
        ++summary.faces;
        for (std::uint32_t vertex : face) usedVertices.insert(vertex);
        for (int edge = 0; edge < 3; ++edge) {
            ++edgeCounts[FeatureGeometryPackEdge(face[edge], face[(edge + 1) % 3])];
        }
    }
    summary.usedVertices = usedVertices.size();
    summary.edges = edgeCounts.size();
    summary.eulerCharacteristic =
        static_cast<std::int64_t>(summary.usedVertices) -
        static_cast<std::int64_t>(summary.edges) +
        static_cast<std::int64_t>(summary.faces);

    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> boundaryAdjacency;
    for (const auto& edge : edgeCounts) {
        if (edge.second != 1u) continue;
        ++summary.openEdges;
        const std::uint32_t a = static_cast<std::uint32_t>(edge.first >> 32u);
        const std::uint32_t b = static_cast<std::uint32_t>(edge.first & 0xffffffffu);
        boundaryAdjacency[a].push_back(b);
        boundaryAdjacency[b].push_back(a);
    }
    std::unordered_set<std::uint32_t> visited;
    for (const auto& vertex : boundaryAdjacency) {
        if (vertex.second.size() != 2u) summary.boundaryVerticesHaveDegreeTwo = false;
        if (!visited.insert(vertex.first).second) continue;
        ++summary.boundaryLoops;
        std::vector<std::uint32_t> pending{vertex.first};
        while (!pending.empty()) {
            const std::uint32_t current = pending.back();
            pending.pop_back();
            for (std::uint32_t next : boundaryAdjacency[current]) {
                if (visited.insert(next).second) pending.push_back(next);
            }
        }
    }
    return summary;
}

struct FeatureGeometryRingSummary final {
    std::size_t vertices = 0u;
    std::size_t connectedSegments = 0u;
    double maxRadialError = 0.0;
    double maxPlaneResidual = 0.0;
    double maxAngularGap = 0.0;
    std::array<bool, 4> quadrants{};
};

FeatureGeometryRingSummary FeatureGeometryMeasureRing(
    const OptimizedModelResult& result,
    double centerZ,
    double radius,
    double broadPlaneTolerance,
    double broadRadialTolerance) {
    FeatureGeometryRingSummary summary{};
    if (!result.model) return summary;
    std::unordered_map<std::uint32_t, DirectX::XMFLOAT3> ringPoints;
    for (std::size_t i = 0u; i < result.model->vertices.size(); ++i) {
        const std::uint32_t canonical = FeatureGeometryTopologyIndex(result, static_cast<std::uint32_t>(i));
        if (canonical >= result.model->vertices.size()) continue;
        const DirectX::XMFLOAT3 point = result.model->vertices[canonical].position;
        const double radial = std::sqrt(static_cast<double>(point.x) * point.x +
                                        static_cast<double>(point.y) * point.y);
        if (std::abs(static_cast<double>(point.z) - centerZ) <= broadPlaneTolerance &&
            std::abs(radial - radius) <= broadRadialTolerance) {
            ringPoints.emplace(canonical, point);
        }
    }

    std::vector<std::pair<double, std::uint32_t>> angularVertices;
    angularVertices.reserve(ringPoints.size());
    for (const auto& item : ringPoints) {
        const DirectX::XMFLOAT3& point = item.second;
        const double radial = std::sqrt(static_cast<double>(point.x) * point.x +
                                        static_cast<double>(point.y) * point.y);
        summary.maxRadialError = std::max(summary.maxRadialError, std::abs(radial - radius));
        summary.maxPlaneResidual = std::max(summary.maxPlaneResidual, std::abs(static_cast<double>(point.z) - centerZ));
        double angle = std::atan2(static_cast<double>(point.y), static_cast<double>(point.x));
        if (angle < 0.0) angle += 2.0 * static_cast<double>(kPi);
        const std::size_t quadrant = std::min<std::size_t>(
            3u, static_cast<std::size_t>(angle / (0.5 * static_cast<double>(kPi))));
        summary.quadrants[quadrant] = true;
        angularVertices.emplace_back(angle, item.first);
    }
    std::sort(angularVertices.begin(), angularVertices.end());

    std::vector<std::pair<double, std::uint32_t>> distinctAngles;
    distinctAngles.reserve(angularVertices.size());
    for (const auto& vertex : angularVertices) {
        if (distinctAngles.empty() || vertex.first - distinctAngles.back().first > 1.0e-7) {
            distinctAngles.push_back(vertex);
        }
    }
    if (distinctAngles.size() > 1u &&
        distinctAngles.front().first + 2.0 * static_cast<double>(kPi) -
            distinctAngles.back().first <= 1.0e-7) {
        distinctAngles.pop_back();
    }
    summary.vertices = distinctAngles.size();
    if (distinctAngles.size() > 1u) {
        for (std::size_t i = 0u; i < distinctAngles.size(); ++i) {
            const double nextAngle = i + 1u < distinctAngles.size()
                ? distinctAngles[i + 1u].first
                : distinctAngles.front().first + 2.0 * static_cast<double>(kPi);
            summary.maxAngularGap = std::max(summary.maxAngularGap, nextAngle - distinctAngles[i].first);
        }
    } else {
        summary.maxAngularGap = 2.0 * static_cast<double>(kPi);
    }

    std::unordered_set<std::uint64_t> outputEdges;
    const auto& indices = result.model->indices;
    for (std::size_t i = 0u; i + 2u < indices.size(); i += 3u) {
        const std::uint32_t face[3] = {
            FeatureGeometryTopologyIndex(result, indices[i]),
            FeatureGeometryTopologyIndex(result, indices[i + 1u]),
            FeatureGeometryTopologyIndex(result, indices[i + 2u])};
        for (int edge = 0; edge < 3; ++edge) {
            outputEdges.insert(FeatureGeometryPackEdge(face[edge], face[(edge + 1) % 3]));
        }
    }
    for (std::size_t i = 0u; i < distinctAngles.size(); ++i) {
        const std::uint32_t a = distinctAngles[i].second;
        const std::uint32_t b = distinctAngles[(i + 1u) % distinctAngles.size()].second;
        if (outputEdges.find(FeatureGeometryPackEdge(a, b)) != outputEdges.end()) {
            ++summary.connectedSegments;
        }
    }
    return summary;
}

int FeatureGeometryTestCleanupPreservesCircularHoleAndFillsSmallBreak() {
    constexpr std::uint32_t kSegments = 32u;
    constexpr float kRadius = 0.05f;
    constexpr float kHeight = 2.0f;
    detail::WorkingMesh cylinder{};
    for (std::uint32_t i = 0u; i < kSegments; ++i) {
        const double angle = 2.0 * static_cast<double>(kPi) * i / kSegments;
        const float x = kRadius * static_cast<float>(std::cos(angle));
        const float y = kRadius * static_cast<float>(std::sin(angle));
        cylinder.positions.push_back({x, y, 0.0f});
        cylinder.positions.push_back({x, y, kHeight});
    }
    std::vector<DirectX::XMFLOAT3> circleLoop;
    circleLoop.reserve(kSegments);
    for (std::uint32_t i = 0u; i < kSegments; ++i) {
        const std::uint32_t bottom = 2u * i;
        const std::uint32_t nextBottom = 2u * ((i + 1u) % kSegments);
        const std::uint32_t top = bottom + 1u;
        const std::uint32_t nextTop = nextBottom + 1u;
        cylinder.indices.insert(cylinder.indices.end(),
                                {bottom, nextBottom, nextTop, bottom, nextTop, top});
        circleLoop.push_back(cylinder.positions[bottom]);
    }
    const float maxPerimeter = detail::ComputeBoundingDiagonal(cylinder.positions) * 0.25f;
    detail::SourceCircleFit circleFit{};
    CHECK(detail::FitSourceCircle(circleLoop, maxPerimeter * 4.0e-6f, 1.0e-3f, circleFit),
          "Tiny circular boundary fixture must meet the production high-confidence fit");

    ModelOptimizeOptions options{};
    options.enableCleanup = true;
    options.weldVertices = false;
    options.cleanDegenerate = false;
    options.unifyNormals = false;
    options.fillSmallHoles = true;
    options.removeTinyIslands = false;
    options.taubinSmooth = false;
    options.enableRetopo = true;
    options.preserveBorders = true;
    const std::size_t circleIndexCount = cylinder.indices.size();
    detail::CleanupResult circleStats{};
    detail::CleanupWorkingMesh(cylinder, options, false, circleStats);
    CHECK(circleStats.filledHoleTriangles == 0u,
          "fillSmallHoles=true must preserve high-confidence tiny circular openings");
    CHECK(cylinder.indices.size() == circleIndexCount,
          "Preserving a circular opening must leave both cylinder boundary loops intact");

    detail::WorkingMesh squareAnnulus{};
    squareAnnulus.positions = {
        {-1.0f, -1.0f, 0.0f}, {1.0f, -1.0f, 0.0f},
        {1.0f, 1.0f, 0.0f}, {-1.0f, 1.0f, 0.0f},
        {-0.05f, -0.05f, 0.0f}, {0.05f, -0.05f, 0.0f},
        {0.05f, 0.05f, 0.0f}, {-0.05f, 0.05f, 0.0f},
    };
    for (std::uint32_t i = 0u; i < 4u; ++i) {
        const std::uint32_t next = (i + 1u) % 4u;
        const std::uint32_t inner = 4u + i;
        const std::uint32_t nextInner = 4u + next;
        squareAnnulus.indices.insert(squareAnnulus.indices.end(),
                                     {i, next, nextInner, i, nextInner, inner});
    }
    std::vector<DirectX::XMFLOAT3> squareLoop(
        squareAnnulus.positions.begin() + 4, squareAnnulus.positions.end());
    CHECK(!detail::FitSourceCircle(squareLoop, 1.0e-5f, 1.0e-3f, circleFit),
          "Square boundary fixture must not be classified as a circular opening");
    const std::size_t squareIndexCount = squareAnnulus.indices.size();
    detail::CleanupResult squareStats{};
    detail::CleanupWorkingMesh(squareAnnulus, options, false, squareStats);
    CHECK(squareStats.filledHoleTriangles == 2u,
          "fillSmallHoles=true must repair a small noncircular four-edge break");
    CHECK(squareAnnulus.indices.size() == squareIndexCount + 6u,
          "Repairing a four-edge break must add exactly its two cap triangles");

    std::cout << "[PASS] Cleanup preserves a tiny circular opening and fills a small square break\n";
    return 0;
}

int FeatureGeometryTestExactWeldKeepsNearbyClosedThinSurfacesSeparate() {
    detail::WorkingMesh mesh{};
    constexpr float kThickness = 4.0e-6f;
    constexpr float kGap = 4.0e-6f;
    const std::array<std::array<std::uint32_t, 3>, 12> boxTriangles{{
        {{0u, 2u, 1u}}, {{0u, 3u, 2u}}, {{4u, 5u, 6u}}, {{4u, 6u, 7u}},
        {{0u, 1u, 5u}}, {{0u, 5u, 4u}}, {{1u, 2u, 6u}}, {{1u, 6u, 5u}},
        {{2u, 3u, 7u}}, {{2u, 7u, 6u}}, {{3u, 0u, 4u}}, {{3u, 4u, 7u}},
    }};
    auto appendExplodedBox = [&](float z0, float z1) {
        const std::array<DirectX::XMFLOAT3, 8> corners{{
            {0.0f, 0.0f, z0}, {1.0f, 0.0f, z0},
            {1.0f, 1.0f, z0}, {0.0f, 1.0f, z0},
            {0.0f, 0.0f, z1}, {1.0f, 0.0f, z1},
            {1.0f, 1.0f, z1}, {0.0f, 1.0f, z1},
        }};
        for (const auto& triangle : boxTriangles) {
            for (const std::uint32_t corner : triangle) {
                mesh.indices.push_back(static_cast<std::uint32_t>(mesh.positions.size()));
                mesh.positions.push_back(corners[corner]);
            }
        }
    };
    appendExplodedBox(0.0f, kThickness);
    appendExplodedBox(kThickness + kGap, 2.0f * kThickness + kGap);

    const float weldEpsilon = detail::ComputeBoundingDiagonal(mesh.positions) * 1.0e-5f;
    CHECK(kThickness < weldEpsilon && kGap < weldEpsilon,
          "Thin-wall fixture thickness and inter-surface gap must be below proximity-weld epsilon");

    ModelOptimizeOptions options{};
    options.enableCleanup = true;
    options.weldVertices = true;
    options.cleanDegenerate = false;
    options.unifyNormals = false;
    options.fillSmallHoles = false;
    options.removeTinyIslands = false;
    options.taubinSmooth = false;
    detail::CleanupResult stats{};
    detail::CleanupWorkingMesh(mesh, options, false, stats);

    CHECK(stats.weldedVertices == 56u,
          "Exact-first weld must merge duplicate triangle corners without proximity welding the thin shells");
    CHECK(mesh.positions.size() == 16u,
          "Both nearby closed boxes must retain their eight distinct vertices");
    CHECK(mesh.indices.size() == 72u,
          "Exact-first weld must retain all 24 source triangles");

    struct EdgeUse final { std::uint32_t count = 0u; int orientation = 0; };
    auto packEdge = [](std::uint32_t a, std::uint32_t b) {
        const std::uint32_t lo = std::min(a, b);
        const std::uint32_t hi = std::max(a, b);
        return (static_cast<std::uint64_t>(lo) << 32u) | hi;
    };
    std::unordered_map<std::uint64_t, EdgeUse> edges;
    std::vector<std::uint32_t> parent(mesh.positions.size());
    for (std::uint32_t i = 0u; i < parent.size(); ++i) parent[i] = i;
    auto findRoot = [&](std::uint32_t vertex) {
        std::uint32_t root = vertex;
        while (parent[root] != root) root = parent[root];
        while (parent[vertex] != vertex) {
            const std::uint32_t next = parent[vertex];
            parent[vertex] = root;
            vertex = next;
        }
        return root;
    };
    auto unite = [&](std::uint32_t a, std::uint32_t b) {
        a = findRoot(a);
        b = findRoot(b);
        if (a != b) parent[b] = a;
    };
    for (std::size_t i = 0u; i + 2u < mesh.indices.size(); i += 3u) {
        const std::uint32_t triangle[3] = {mesh.indices[i], mesh.indices[i + 1u], mesh.indices[i + 2u]};
        for (int edge = 0; edge < 3; ++edge) {
            const std::uint32_t from = triangle[edge];
            const std::uint32_t to = triangle[(edge + 1) % 3];
            auto& use = edges[packEdge(from, to)];
            ++use.count;
            use.orientation += from < to ? 1 : -1;
            unite(from, to);
        }
    }
    for (const auto& entry : edges) {
        CHECK(entry.second.count == 2u && entry.second.orientation == 0,
              "Each independent closed thin surface must keep its manifold edge pair");
    }
    std::unordered_set<std::uint32_t> components;
    for (std::uint32_t vertex = 0u; vertex < parent.size(); ++vertex) {
        components.insert(findRoot(vertex));
    }
    CHECK(components.size() == 2u,
          "Nearby closed thin surfaces must remain separate connected components");

    std::cout << "[PASS] Exact-first welding keeps adjacent closed thin surfaces separate\n";
    return 0;
}

int FeatureGeometryTestQualityFlipChecksEachCandidateFaceAndCancellation() {
    auto makeBaseMesh = [] {
        detail::WorkingMesh mesh{};
        mesh.positions = {{0.0f, 0.0f, 0.0f}, {2.0f, 0.0f, 0.0f},
                          {1.0f, 0.1f, 0.0f}, {1.0f, -1.0f, 0.0f}};
        mesh.normals.assign(mesh.positions.size(), {0.0f, 0.0f, 1.0f});
        mesh.indices = {0u, 1u, 2u, 1u, 0u, 3u};
        return mesh;
    };
    auto meanMinAngle = [](const detail::WorkingMesh& mesh) {
        auto angleAt = [](const DirectX::XMFLOAT3& origin,
                          const DirectX::XMFLOAT3& first,
                          const DirectX::XMFLOAT3& second) {
            const double ax = static_cast<double>(first.x) - origin.x;
            const double ay = static_cast<double>(first.y) - origin.y;
            const double az = static_cast<double>(first.z) - origin.z;
            const double bx = static_cast<double>(second.x) - origin.x;
            const double by = static_cast<double>(second.y) - origin.y;
            const double bz = static_cast<double>(second.z) - origin.z;
            const double la = std::sqrt(ax * ax + ay * ay + az * az);
            const double lb = std::sqrt(bx * bx + by * by + bz * bz);
            if (la <= 1.0e-12 || lb <= 1.0e-12) return 0.0;
            const double cosine = std::clamp((ax * bx + ay * by + az * bz) / (la * lb), -1.0, 1.0);
            return std::acos(cosine) * (180.0 / static_cast<double>(kPi));
        };
        double sum = 0.0;
        std::size_t count = 0u;
        for (std::size_t i = 0u; i + 2u < mesh.indices.size(); i += 3u) {
            const auto& a = mesh.positions[mesh.indices[i + 0u]];
            const auto& b = mesh.positions[mesh.indices[i + 1u]];
            const auto& c = mesh.positions[mesh.indices[i + 2u]];
            sum += std::min({angleAt(a, b, c), angleAt(b, c, a), angleAt(c, a, b)});
            ++count;
        }
        return count == 0u ? 0.0 : sum / static_cast<double>(count);
    };
    auto hasEdge = [](const detail::WorkingMesh& mesh, std::uint32_t first, std::uint32_t second) {
        const std::uint64_t wanted = FeatureGeometryPackEdge(first, second);
        for (std::size_t i = 0u; i + 2u < mesh.indices.size(); i += 3u) {
            for (int edge = 0; edge < 3; ++edge) {
                if (FeatureGeometryPackEdge(mesh.indices[i + static_cast<std::size_t>(edge)],
                                            mesh.indices[i + static_cast<std::size_t>((edge + 1) % 3)]) == wanted) {
                    return true;
                }
            }
        }
        return false;
    };

    detail::WorkingMesh unblocked = makeBaseMesh();
    const double beforeAngle = meanMinAngle(unblocked);
    CHECK(detail::InstantRemeshImproveQualityForTesting(unblocked, 10.0f, {}),
          "Unobstructed quality pass must complete");
    const double afterAngle = meanMinAngle(unblocked);
    CHECK(unblocked.indices.size() == 6u && hasEdge(unblocked, 2u, 3u) && !hasEdge(unblocked, 0u, 1u),
          "Unobstructed quality pass must replace the poor 0-1 diagonal with 2-3");
    CHECK(afterAngle > beforeAngle + 10.0,
          "The admitted 2-2 flip must materially improve mean minimum triangle angle");

    detail::WorkingMesh obstructed = makeBaseMesh();
    obstructed.positions.insert(obstructed.positions.end(), {
        {1.55f, -0.20f, 0.0f}, {1.75f, -0.18f, 0.0f}, {1.65f, -0.35f, 0.0f}});
    obstructed.normals.resize(obstructed.positions.size(), {0.0f, 0.0f, 1.0f});
    obstructed.indices.insert(obstructed.indices.end(), {4u, 5u, 6u});
    const std::vector<std::uint32_t> originalIndices = obstructed.indices;
    CHECK(detail::InstantRemeshImproveQualityForTesting(obstructed, 10.0f, {}),
          "Obstructed quality pass must complete after rejecting the candidate flip");
    CHECK(obstructed.indices.size() == 9u && obstructed.indices == originalIndices &&
          hasEdge(obstructed, 0u, 1u) && !hasEdge(obstructed, 2u, 3u),
          "A coplanar obstacle inside only the new second face must reject the entire flip");

    detail::WorkingMesh cancelled = makeBaseMesh();
    const auto originalPositions = cancelled.positions;
    const auto originalNormals = cancelled.normals;
    const auto cancelledIndices = cancelled.indices;
    const OptimizeCancelFn cancelImmediately = [] { return true; };
    CHECK(!detail::InstantRemeshImproveQualityForTesting(cancelled, 10.0f, cancelImmediately),
          "Quality operator must report cancellation before committing changes");
    CHECK(cancelled.indices == cancelledIndices && cancelled.positions.size() == originalPositions.size() &&
          cancelled.normals.size() == originalNormals.size(),
          "Cancellation must leave the quality-pass mesh unchanged");
    for (std::size_t i = 0u; i < cancelled.positions.size(); ++i) {
        const auto& before = originalPositions[i];
        const auto& after = cancelled.positions[i];
        CHECK(before.x == after.x && before.y == after.y && before.z == after.z,
              "Cancellation must not partially move any quality-pass vertex");
        const auto& beforeNormal = originalNormals[i];
        const auto& afterNormal = cancelled.normals[i];
        CHECK(beforeNormal.x == afterNormal.x && beforeNormal.y == afterNormal.y &&
              beforeNormal.z == afterNormal.z,
              "Cancellation must not partially update quality-pass normals");
    }

    std::cout << "[PASS] Quality flip checks both replacement faces and cancellation atomicity\n";
    return 0;
}

int TestFeatureGeometryRegressions() {
    if (FeatureGeometryTestSourceCircleRecognition() != 0) return 1;
    if (FeatureGeometryTestCleanupPreservesCircularHoleAndFillsSmallBreak() != 0) return 1;
    if (FeatureGeometryTestExactWeldKeepsNearbyClosedThinSurfacesSeparate() != 0) return 1;
    if (FeatureGeometryTestQualityFlipChecksEachCandidateFaceAndCancellation() != 0) return 1;
    const FeatureGeometryObliqueBoxFixture box = FeatureGeometryMakeObliqueBox();
    const std::array<OptimizeFaceType, 2> faceTypes{
        OptimizeFaceType::Triangles, OptimizeFaceType::QuadDominant};
    const char* faceTypeNames[2] = {"triangles", "quad-dominant"};

    for (std::size_t mode = 0u; mode < faceTypes.size(); ++mode) {
        ModelOptimizeOptions options = DefaultModelOptimizeOptions(
            static_cast<std::uint32_t>(box.model.indices.size() / 3u),
            AnalyzeModelTextures(box.model));
        options.faceType = faceTypes[mode];
        options.targetTriangles = 900u;
        options.enableBake = false;
        options.fillSmallHoles = false;
        options.preserveSharpEdges = true;
        options.sharpAngleDeg = 45.0f;
        options.preserveBorders = true;

        OptimizedModelResult result{};
        std::wstring error;
        CHECK(RunModelOptimizePipeline(box.model, options, result, error),
              std::string("Oblique box ") + faceTypeNames[mode] + " retopo failed");
        CHECK(result.model && !result.model->indices.empty(),
              std::string("Oblique box ") + faceTypeNames[mode] + " must emit triangle geometry");
        if (faceTypes[mode] == OptimizeFaceType::QuadDominant) {
            CHECK(result.stats.usedQuadDominant,
                  "Oblique box must exercise the quad-dominant pipeline route");
        }

        const MeshQualityMetrics quality = MeasureMeshQuality(result);
        CHECK(quality.openEdges == 0u, "Oblique box must remain closed");
        CHECK(quality.nonManifoldEdges == 0u, "Oblique box must have no non-manifold edges");
        CHECK(quality.vertexLinkNonManifoldVertices == 0u, "Oblique box must have manifold vertex links");
        CHECK(quality.windingConflictEdges == 0u, "Oblique box must have consistent triangle winding");
        CHECK(quality.degenerateTriangles == 0u, "Oblique box must have no degenerate triangles");

        const double planeTolerance = box.diagonal * 1.0e-6;
        const double cornerTolerance = box.diagonal * 1.0e-5;
        for (const DirectX::XMFLOAT3& corner : box.corners) {
            double nearest = std::numeric_limits<double>::max();
            for (const Vertex& vertex : result.model->vertices) {
                nearest = std::min(nearest, FeatureGeometryDistance(corner, vertex.position));
            }
            CHECK(nearest <= cornerTolerance,
                  std::string("Oblique box ") + faceTypeNames[mode] +
                  " must retain all eight hard corners near their source positions");
        }

        const auto& indices = result.model->indices;
        CHECK(indices.size() % 3u == 0u, "Oblique box output must be a triangle index list");
        for (std::size_t i = 0u; i + 2u < indices.size(); i += 3u) {
            const DirectX::XMFLOAT3& p0 = result.model->vertices[indices[i + 0u]].position;
            const DirectX::XMFLOAT3& p1 = result.model->vertices[indices[i + 1u]].position;
            const DirectX::XMFLOAT3& p2 = result.model->vertices[indices[i + 2u]].position;
            const DirectX::XMFLOAT3 edgeA{p1.x - p0.x, p1.y - p0.y, p1.z - p0.z};
            const DirectX::XMFLOAT3 edgeB{p2.x - p0.x, p2.y - p0.y, p2.z - p0.z};
            const DirectX::XMFLOAT3 geometricNormal{
                edgeA.y * edgeB.z - edgeA.z * edgeB.y,
                edgeA.z * edgeB.x - edgeA.x * edgeB.z,
                edgeA.x * edgeB.y - edgeA.y * edgeB.x};
            const double normalLength = FeatureGeometryLength(geometricNormal);
            bool liesOnOneSourcePlane = false;
            for (std::size_t axis = 0u; axis < 3u; ++axis) {
                for (int sign : {-1, 1}) {
                    const DirectX::XMFLOAT3 planeNormal{
                        box.planeAxes[axis].x * static_cast<float>(sign),
                        box.planeAxes[axis].y * static_cast<float>(sign),
                        box.planeAxes[axis].z * static_cast<float>(sign)};
                    if (FeatureGeometryPlaneResidual(p0, planeNormal) > planeTolerance ||
                        FeatureGeometryPlaneResidual(p1, planeNormal) > planeTolerance ||
                        FeatureGeometryPlaneResidual(p2, planeNormal) > planeTolerance) {
                        continue;
                    }
                    const double alignment = normalLength > 0.0
                        ? std::abs(FeatureGeometryDot(geometricNormal, planeNormal)) / normalLength
                        : 0.0;
                    if (alignment >= 1.0 - 1.0e-6) liesOnOneSourcePlane = true;
                }
            }
            CHECK(liesOnOneSourcePlane,
                  std::string("Oblique box ") + faceTypeNames[mode] +
                  " output triangles must stay on one known source plane with aligned geometric normals");
        }

        for (int varyingAxis = 0; varyingAxis < 3; ++varyingAxis) {
            const int fixedA = (varyingAxis + 1) % 3;
            const int fixedB = (varyingAxis + 2) % 3;
            for (int signA : {-1, 1}) {
                for (int signB : {-1, 1}) {
                    float startLocal[3] = {};
                    float endLocal[3] = {};
                    startLocal[fixedA] = endLocal[fixedA] = static_cast<float>(signA);
                    startLocal[fixedB] = endLocal[fixedB] = static_cast<float>(signB);
                    startLocal[varyingAxis] = -1.0f;
                    endLocal[varyingAxis] = 1.0f;
                    const DirectX::XMFLOAT3 start = FeatureGeometryFromLocal(
                        box, {startLocal[0], startLocal[1], startLocal[2]});
                    const DirectX::XMFLOAT3 end = FeatureGeometryFromLocal(
                        box, {endLocal[0], endLocal[1], endLocal[2]});
                    const DirectX::XMFLOAT3 planeNormalA{
                        box.planeAxes[fixedA].x * static_cast<float>(signA),
                        box.planeAxes[fixedA].y * static_cast<float>(signA),
                        box.planeAxes[fixedA].z * static_cast<float>(signA)};
                    const DirectX::XMFLOAT3 planeNormalB{
                        box.planeAxes[fixedB].x * static_cast<float>(signB),
                        box.planeAxes[fixedB].y * static_cast<float>(signB),
                        box.planeAxes[fixedB].z * static_cast<float>(signB)};
                    std::vector<std::uint64_t> creaseEdges;
                    for (std::size_t tri = 0u; tri + 2u < indices.size(); tri += 3u) {
                        for (int edge = 0; edge < 3; ++edge) {
                            const std::uint32_t a = FeatureGeometryTopologyIndex(
                                result, indices[tri + static_cast<std::size_t>(edge)]);
                            const std::uint32_t b = FeatureGeometryTopologyIndex(
                                result, indices[tri + static_cast<std::size_t>((edge + 1) % 3)]);
                            if (a >= result.model->vertices.size() || b >= result.model->vertices.size()) continue;
                            const DirectX::XMFLOAT3& pa = result.model->vertices[a].position;
                            const DirectX::XMFLOAT3& pb = result.model->vertices[b].position;
                            double parameterA = 0.0;
                            double parameterB = 0.0;
                            if (FeatureGeometryPointSegmentDistance(pa, start, end, &parameterA) > planeTolerance ||
                                FeatureGeometryPointSegmentDistance(pb, start, end, &parameterB) > planeTolerance ||
                                parameterA < 0.0 || parameterA > 1.0 ||
                                parameterB < 0.0 || parameterB > 1.0) {
                                continue;
                            }
                            CHECK(FeatureGeometryPlaneResidual(pa, planeNormalA) <= planeTolerance &&
                                  FeatureGeometryPlaneResidual(pa, planeNormalB) <= planeTolerance &&
                                  FeatureGeometryPlaneResidual(pb, planeNormalA) <= planeTolerance &&
                                  FeatureGeometryPlaneResidual(pb, planeNormalB) <= planeTolerance,
                                  "Retained sharp-crease edges must lie on both intersecting source planes");
                            creaseEdges.push_back(FeatureGeometryPackEdge(a, b));
                        }
                    }
                    std::sort(creaseEdges.begin(), creaseEdges.end());
                    creaseEdges.erase(std::unique(creaseEdges.begin(), creaseEdges.end()), creaseEdges.end());
                    double creaseCoverage = 0.0;
                    for (std::uint64_t edge : creaseEdges) {
                        const std::uint32_t a = static_cast<std::uint32_t>(edge >> 32u);
                        const std::uint32_t b = static_cast<std::uint32_t>(edge & 0xffffffffu);
                        creaseCoverage += FeatureGeometryDistance(
                            result.model->vertices[a].position,
                            result.model->vertices[b].position);
                    }
                    if (creaseEdges.empty() || creaseCoverage < 2.0 - box.diagonal * 1.0e-5) {
                        std::cout << "[FEATURE-CREASE] mode=" << faceTypeNames[mode] << " axis=" << varyingAxis
                                  << " signs=" << signA << "," << signB << " segments=" << creaseEdges.size()
                                  << " coverage=" << std::setprecision(12) << creaseCoverage << " tolerance=" << planeTolerance << "\n";
                    }
                    CHECK(!creaseEdges.empty() &&
                          creaseCoverage >= 2.0 - box.diagonal * 1.0e-5,
                          std::string("Oblique box ") + faceTypeNames[mode] +
                          " must retain each sharp crease along its source plane intersection");
                }
            }
        }

        std::cout << "[PASS] Feature geometry oblique box " << faceTypeNames[mode]
                  << " (tris=" << result.stats.outputTriangles
                  << ", quads=" << result.stats.outputQuads << ")\n";
    }

    auto runClosedCylinder = [&](OptimizeFaceType faceType, const char* faceTypeName) -> int {
        ModelData source = FeatureGeometryMakeAnnularCylinder(256u, false);
        ModelOptimizeOptions options = DefaultModelOptimizeOptions(
            static_cast<std::uint32_t>(source.indices.size() / 3u),
            AnalyzeModelTextures(source));
        options.faceType = faceType;
        options.targetTriangles = 1200u;
        options.enableBake = false;
        options.fillSmallHoles = false;
        options.preserveSharpEdges = true;
        options.sharpAngleDeg = 45.0f;
        options.preserveBorders = true;

        OptimizedModelResult result{};
        std::wstring error;
        CHECK(RunModelOptimizePipeline(source, options, result, error),
              std::string("Closed annular cylinder ") + faceTypeName + " retopo failed");
        CHECK(result.model && !result.model->indices.empty(),
              "Closed annular cylinder must emit triangle geometry");
        if (faceType == OptimizeFaceType::QuadDominant) {
            CHECK(result.stats.usedQuadDominant,
                  "Closed annular cylinder must exercise the quad-dominant pipeline route");
        }
        const MeshQualityMetrics quality = MeasureMeshQuality(result);
        CHECK(quality.openEdges == 0u, "Closed annular cylinder must remain closed");
        CHECK(quality.nonManifoldEdges == 0u, "Closed annular cylinder must have no non-manifold edges");
        CHECK(quality.vertexLinkNonManifoldVertices == 0u,
              "Closed annular cylinder must have manifold vertex links");
        CHECK(quality.windingConflictEdges == 0u,
              "Closed annular cylinder must have consistent triangle winding");
        CHECK(quality.degenerateTriangles == 0u,
              "Closed annular cylinder must have no degenerate triangles");
        const FeatureGeometryTopologySummary topology = FeatureGeometryAnalyzeTopology(result);
        CHECK(topology.eulerCharacteristic == 0,
              "Closed annular cylinder must retain its tunnel (Euler characteristic 0)");
        CHECK(topology.openEdges == 0u, "Closed annular cylinder boundary analysis must be closed");

        constexpr double halfHeight = 0.05;
        constexpr double outerRadius = 1.0;
        constexpr double innerRadius = 0.45;
        const double diagonal = std::sqrt(2.0 + 2.0 + 4.0 * halfHeight * halfHeight);
        const double planeTolerance = diagonal * 1.0e-6;
        const auto checkRim = [&](double z, double radius, const char* rimName) -> int {
            const FeatureGeometryRingSummary ring = FeatureGeometryMeasureRing(
                result, z, radius, 0.1 * halfHeight, 0.01 * radius);
            CHECK(ring.vertices >= 16u && ring.connectedSegments >= 16u,
                  std::string("Annular cylinder ") + faceTypeName + " must preserve at least 16 connected segments on " + rimName);
            CHECK(ring.maxRadialError < 0.005 * radius,
                  std::string("Annular cylinder ") + faceTypeName + " rim radial error must stay below 0.5% on " + rimName);
            CHECK(ring.maxPlaneResidual <= planeTolerance,
                  std::string("Annular cylinder ") + faceTypeName + " rim must remain on its source height plane: " + rimName);
            CHECK(ring.maxAngularGap <= (2.0 * static_cast<double>(kPi) / 16.0) + 1.0e-3,
                  std::string("Annular cylinder ") + faceTypeName + " rim segments must cover the full circle: " + rimName);
            CHECK(ring.quadrants[0] && ring.quadrants[1] && ring.quadrants[2] && ring.quadrants[3],
                  std::string("Annular cylinder ") + faceTypeName + " rim must cover all quadrants: " + rimName);
            return 0;
        };
        if (checkRim(halfHeight, outerRadius, "top outer rim") != 0) return 1;
        if (checkRim(halfHeight, innerRadius, "top inner rim") != 0) return 1;
        if (checkRim(-halfHeight, outerRadius, "bottom outer rim") != 0) return 1;
        if (checkRim(-halfHeight, innerRadius, "bottom inner rim") != 0) return 1;

        std::cout << "[PASS] Feature geometry closed annular cylinder " << faceTypeName
                  << " (tris=" << result.stats.outputTriangles
                  << ", quads=" << result.stats.outputQuads << ")\n";
        return 0;
    };

    auto runEllipticalCylinder = [&](OptimizeFaceType faceType, const char* faceTypeName) -> int {
        ModelData source = FeatureGeometryMakeEllipticalCylinder();
        ModelOptimizeOptions options = DefaultModelOptimizeOptions(
            static_cast<std::uint32_t>(source.indices.size() / 3u),
            AnalyzeModelTextures(source));
        options.faceType = faceType;
        options.targetTriangles = 1200u;
        options.enableBake = false;
        options.fillSmallHoles = false;
        options.preserveSharpEdges = true;
        options.sharpAngleDeg = 45.0f;
        options.preserveBorders = true;

        OptimizedModelResult result{};
        std::wstring error;
        CHECK(RunModelOptimizePipeline(source, options, result, error),
              std::string("Elliptical annular cylinder ") + faceTypeName + " retopo failed");
        CHECK(result.model && !result.model->indices.empty(),
              "Elliptical annular cylinder must emit triangle geometry");
        if (faceType == OptimizeFaceType::QuadDominant) {
            CHECK(result.stats.usedQuadDominant,
                  "Elliptical annular cylinder must exercise the quad-dominant pipeline route");
        }
        const MeshQualityMetrics quality = MeasureMeshQuality(result);
        CHECK(quality.openEdges == 0u, "Elliptical annular cylinder must remain closed");
        CHECK(quality.nonManifoldEdges == 0u, "Elliptical annular cylinder must have no non-manifold edges");
        CHECK(quality.vertexLinkNonManifoldVertices == 0u,
              "Elliptical annular cylinder must have manifold vertex links");
        CHECK(quality.windingConflictEdges == 0u,
              "Elliptical annular cylinder must have consistent triangle winding");
        CHECK(quality.degenerateTriangles == 0u,
              "Elliptical annular cylinder must have no degenerate triangles");
        const FeatureGeometryTopologySummary topology = FeatureGeometryAnalyzeTopology(result);
        CHECK(topology.eulerCharacteristic == 0,
              "Elliptical annular cylinder must retain its inner tunnel");

        const double sourceBoundedTolerance =
            FeatureGeometryDistance(source.boundsMin, source.boundsMax) * 0.005;
        std::array<DirectX::XMFLOAT3, 16> sourceEllipseLandmarks{};
        std::size_t landmark = 0u;
        const std::array<float, 2> rimHeights{-0.05f, 0.05f};
        for (float z : rimHeights) {
            sourceEllipseLandmarks[landmark++] = {1.0f, 0.0f, z};
            sourceEllipseLandmarks[landmark++] = {-1.0f, 0.0f, z};
            sourceEllipseLandmarks[landmark++] = {0.0f, 1.08f, z};
            sourceEllipseLandmarks[landmark++] = {0.0f, -1.08f, z};
            sourceEllipseLandmarks[landmark++] = {0.45f, 0.0f, z};
            sourceEllipseLandmarks[landmark++] = {-0.45f, 0.0f, z};
            sourceEllipseLandmarks[landmark++] = {0.0f, 0.486f, z};
            sourceEllipseLandmarks[landmark++] = {0.0f, -0.486f, z};
        }
        double minX = std::numeric_limits<double>::max();
        double maxX = -std::numeric_limits<double>::max();
        double minY = std::numeric_limits<double>::max();
        double maxY = -std::numeric_limits<double>::max();
        for (const Vertex& vertex : result.model->vertices) {
            minX = std::min(minX, static_cast<double>(vertex.position.x));
            maxX = std::max(maxX, static_cast<double>(vertex.position.x));
            minY = std::min(minY, static_cast<double>(vertex.position.y));
            maxY = std::max(maxY, static_cast<double>(vertex.position.y));
        }
        CHECK(std::abs(minX + 1.0) <= sourceBoundedTolerance &&
              std::abs(maxX - 1.0) <= sourceBoundedTolerance &&
              std::abs(minY + 1.08) <= sourceBoundedTolerance &&
              std::abs(maxY - 1.08) <= sourceBoundedTolerance,
              std::string("Elliptical annular cylinder ") + faceTypeName +
              " extents must stay within source-bounded error");
        const double outputXRadius = (maxX - minX) * 0.5;
        const double outputYRadius = (maxY - minY) * 0.5;
        CHECK(outputYRadius > outputXRadius * 1.04,
              "An elliptical source rim must remain observably elliptical rather than be forced to a circle");
        for (const DirectX::XMFLOAT3& expected : sourceEllipseLandmarks) {
            double nearest = std::numeric_limits<double>::max();
            const double sourceRadius = std::abs(expected.x) > 0.0f ? std::abs(expected.x) : std::abs(expected.y) / 1.08;
            const auto& indices = result.model->indices;
            for(std::size_t i=0u;i<indices.size();i+=3u) for(int k=0;k<3;++k) {
                const auto& a=result.model->vertices[indices[i+k]].position;
                const auto& b=result.model->vertices[indices[i+(k+1)%3]].position;
                const double ra=std::hypot(a.x,static_cast<double>(a.y)/1.08);
                const double rb=std::hypot(b.x,static_cast<double>(b.y)/1.08);
                if(std::abs(a.z-expected.z)>1.0e-5 || std::abs(b.z-expected.z)>1.0e-5 ||
                    std::abs(ra-sourceRadius)>sourceBoundedTolerance || std::abs(rb-sourceRadius)>sourceBoundedTolerance) continue;
                nearest=std::min(nearest,FeatureGeometryPointSegmentDistance(expected,a,b));
            }
            CHECK(nearest <= sourceBoundedTolerance,
                  "Elliptical rim geometry must remain near its source extrema without requiring a vertex at a particular angle");
        }

        std::cout << "[PASS] Feature geometry elliptical annular cylinder " << faceTypeName
                  << " (tris=" << result.stats.outputTriangles
                  << ", quads=" << result.stats.outputQuads << ")\n";
        return 0;
    };

    auto runOpenAnnulus = [&](OptimizeFaceType faceType, const char* faceTypeName) -> int {
        ModelData source = FeatureGeometryMakeAnnularCylinder(256u, true);
        ModelOptimizeOptions options = DefaultModelOptimizeOptions(
            static_cast<std::uint32_t>(source.indices.size() / 3u),
            AnalyzeModelTextures(source));
        options.faceType = faceType;
        options.targetTriangles = 500u;
        options.enableBake = false;
        options.fillSmallHoles = false;
        options.preserveSharpEdges = true;
        options.sharpAngleDeg = 45.0f;
        options.preserveBorders = true;

        OptimizedModelResult result{};
        std::wstring error;
        CHECK(RunModelOptimizePipeline(source, options, result, error),
              std::string("Open annulus ") + faceTypeName + " retopo failed");
        CHECK(result.model && !result.model->indices.empty(),
              "Open annulus must emit triangle geometry");
        if (faceType == OptimizeFaceType::QuadDominant) {
            CHECK(result.stats.usedQuadDominant,
                  "Open annulus must exercise the quad-dominant pipeline route");
        }

        const MeshQualityMetrics quality = MeasureMeshQuality(result);
        CHECK(quality.openEdges > 0u, "Open annulus must retain boundary edges");
        CHECK(quality.nonManifoldEdges == 0u, "Open annulus must have no non-manifold edges");
        CHECK(quality.vertexLinkNonManifoldVertices == 0u,
              "Open annulus must have manifold boundary vertex links");
        CHECK(quality.windingConflictEdges == 0u,
              "Open annulus must have consistent triangle winding");
        CHECK(quality.degenerateTriangles == 0u,
              "Open annulus must have no degenerate triangles");

        const FeatureGeometryTopologySummary topology = FeatureGeometryAnalyzeTopology(result);
        CHECK(topology.boundaryLoops == 2u && topology.boundaryVerticesHaveDegreeTwo,
              std::string("Open annulus ") + faceTypeName +
              " must retain its two boundary loops without filling the inner hole");
        CHECK(topology.eulerCharacteristic == 0,
              "Open annulus must retain annulus topology (Euler characteristic 0)");
        CHECK(topology.openEdges == quality.openEdges,
              "Open annulus boundary-loop analysis must match the mesh quality edge count");

        constexpr double innerRadius = 0.45;
        constexpr double outerRadius = 1.0;
        const double planeTolerance = std::sqrt(6.0) * 1.0e-6;
        for (const Vertex& vertex : result.model->vertices) {
            const double radius = std::sqrt(
                static_cast<double>(vertex.position.x) * vertex.position.x +
                static_cast<double>(vertex.position.y) * vertex.position.y);
            CHECK(std::abs(static_cast<double>(vertex.position.z)) <= planeTolerance,
                  "Open annulus output must remain on its source plane");
            CHECK(radius >= innerRadius - planeTolerance && radius <= outerRadius + planeTolerance,
                  "Open annulus must not add a cap through the hole or outside the source rim");
        }
        const FeatureGeometryRingSummary innerRing = FeatureGeometryMeasureRing(
            result, 0.0, innerRadius, 0.001, 0.01 * innerRadius);
        const FeatureGeometryRingSummary outerRing = FeatureGeometryMeasureRing(
            result, 0.0, outerRadius, 0.001, 0.01 * outerRadius);
        const std::array<const FeatureGeometryRingSummary*, 2> rings{&innerRing, &outerRing};
        for (const FeatureGeometryRingSummary* ring : rings) {
            CHECK(ring->vertices >= 16u && ring->connectedSegments >= 16u,
                  "Open annulus must retain at least 16 connected segments on each boundary loop");
            CHECK(ring->maxRadialError < 0.005 * (ring == &innerRing ? innerRadius : outerRadius),
                  "Open annulus boundary radii must remain within 0.5% of source circles");
            CHECK(ring->maxPlaneResidual <= planeTolerance,
                  "Open annulus boundary loops must remain coplanar");
            CHECK(ring->maxAngularGap <= (2.0 * static_cast<double>(kPi) / 16.0) + 1.0e-3,
                  "Open annulus boundary loops must cover every circular sector");
            CHECK(ring->quadrants[0] && ring->quadrants[1] && ring->quadrants[2] && ring->quadrants[3],
                  "Open annulus boundary loops must cover all quadrants");
        }

        std::cout << "[PASS] Feature geometry open annulus " << faceTypeName
                  << " (open=" << quality.openEdges
                  << ", boundaryLoops=" << topology.boundaryLoops << ")\n";
        return 0;
    };

    for (std::size_t mode = 0u; mode < faceTypes.size(); ++mode) {
        if (runClosedCylinder(faceTypes[mode], faceTypeNames[mode]) != 0) return 1;
        if (runEllipticalCylinder(faceTypes[mode], faceTypeNames[mode]) != 0) return 1;
        if (runOpenAnnulus(faceTypes[mode], faceTypeNames[mode]) != 0) return 1;
    }
    return 0;
}
