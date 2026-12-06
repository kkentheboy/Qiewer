namespace qw = detail::quadwild;
constexpr double kQuadWildTestPi = 3.141592653589793238462643383279502884;

ModelData QuadWildTrackedModel(
    const std::vector<DirectX::XMFLOAT3>& positions,
    const std::vector<std::uint32_t>& indices);

bool QuadWildBuildSourceMesh(
    const std::vector<DirectX::XMFLOAT3>& positions,
    const std::vector<std::uint32_t>& indices,
    detail::WorkingMesh& output,
    std::wstring& error) {
    return detail::BuildSourceTrackedWorkingMesh(
        QuadWildTrackedModel(positions, indices), output, error);
}

ModelData QuadWildTrackedModel(
    const std::vector<DirectX::XMFLOAT3>& positions,
    const std::vector<std::uint32_t>& indices) {
    ModelData model{};
    model.vertices.reserve(positions.size());
    for (const auto& p : positions) {
        model.vertices.push_back(SourceProvenanceVertex(p, {0.0f, 0.0f}, {0.0f, 0.0f}));
    }
    model.indices = indices;
    model.materials.resize(1u);
    if (!indices.empty()) model.submeshes.push_back({0u, static_cast<std::uint32_t>(indices.size()), 0u, {}});
    return model;
}

bool QuadWildNear(double a, double b, double eps = 1.0e-8) {
    return std::isfinite(a) && std::isfinite(b) && std::abs(a - b) <= eps;
}

double QuadWildDot(const qw::Point3& a, const qw::Point3& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

qw::Point3 QuadWildSub(const qw::Point3& a, const qw::Point3& b) {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}

qw::Point3 QuadWildCross(const qw::Point3& a, const qw::Point3& b) {
    return {a[1] * b[2] - a[2] * b[1],
            a[2] * b[0] - a[0] * b[2],
            a[0] * b[1] - a[1] * b[0]};
}

qw::Point3 QuadWildPoint(const DirectX::XMFLOAT3& p) {
    return {p.x, p.y, p.z};
}

std::uint64_t QuadWildEdgeKey(std::uint32_t a, std::uint32_t b) {
    const auto lo = std::min(a, b);
    const auto hi = std::max(a, b);
    return (static_cast<std::uint64_t>(lo) << 32u) | hi;
}

const qw::Halfedge* QuadWildFindHalfedge(const qw::Topology& topology,
                                          std::uint32_t from,
                                          std::uint32_t to) {
    for (const auto& edge : topology.halfedges) {
        if (edge.from == from && edge.to == to) return &edge;
    }
    return nullptr;
}

bool QuadWildFeatureAligned(const qw::FieldResult& field, const qw::Halfedge& edge,
                             double tolerance = 2.0e-5) {
    if (edge.face >= field.angles.size() || edge.face >= field.topology.frames.size() ||
        edge.from >= field.mesh.positions.size() || edge.to >= field.mesh.positions.size()) return false;
    const auto& frame = field.topology.frames[edge.face];
    auto tangent = QuadWildSub(QuadWildPoint(field.mesh.positions[edge.to]),
                               QuadWildPoint(field.mesh.positions[edge.from]));
    const double length2 = QuadWildDot(tangent, tangent);
    if (!(length2 > 1.0e-20) || !std::isfinite(length2)) return false;
    const double invLength = 1.0 / std::sqrt(length2);
    for (double& v : tangent) v *= invLength;
    const double beta = std::atan2(QuadWildDot(tangent, frame.axisV),
                                   QuadWildDot(tangent, frame.axisU));
    const double delta = field.angles[edge.face] - beta;
    return std::cos(4.0 * delta) > 1.0 - tolerance &&
           std::abs(std::sin(4.0 * delta)) < tolerance;
}

bool QuadWildOutputSentinel(const qw::Topology& topology) {
    return topology.componentCount == 91u && topology.halfedges.size() == 1u &&
           topology.halfedges[0].from == 17u && topology.frames.size() == 1u &&
           topology.frames[0].area == 19.0 && topology.vertexFans.size() == 1u &&
           topology.vertexFans[0] == std::vector<std::uint32_t>({23u}) &&
           topology.boundaryVertices == std::vector<std::uint8_t>({1u}) &&
           topology.faceComponents == std::vector<std::uint32_t>({29u});
}

qw::Topology QuadWildTopologySentinel() {
    qw::Topology out{};
    qw::Halfedge edge{};
    edge.from = 17u;
    out.halfedges.push_back(edge);
    qw::FaceFrame frame{};
    frame.area = 19.0;
    out.frames.push_back(frame);
    out.vertexFans.push_back({23u});
    out.boundaryVertices = {1u};
    out.faceComponents = {29u};
    out.componentCount = 91u;
    return out;
}

int TestQuadWildTopologyRegressions() {
    const std::vector<DirectX::XMFLOAT3> square = {
        {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f},
        {1.0f, 1.0f, 0.0f}, {0.0f, 1.0f, 0.0f},
    };
    detail::WorkingMesh manifold{};
    qw::FieldOptions options{};
    qw::Topology topology{};
    std::wstring error;
    CHECK(QuadWildBuildSourceMesh(square, {0u, 1u, 2u, 0u, 2u, 3u}, manifold, error),
          "Manifold fixture must have valid per-face P1 provenance before topology validation");
    CHECK(qw::BuildTopology(manifold, options, topology, error),
          "Index-manifold square must build a valid oriented halfedge topology");
    CHECK(topology.frames.size() == 2u && topology.halfedges.size() == 6u &&
          topology.componentCount == 1u && topology.faceComponents == std::vector<std::uint32_t>({0u, 0u}),
          "Adjacent triangles must remain one connected index-topology component");
    CHECK(topology.vertexFans.size() == 4u && topology.boundaryVertices.size() == 4u &&
          std::all_of(topology.boundaryVertices.begin(), topology.boundaryVertices.end(),
                      [](std::uint8_t v) { return v != 0u; }),
          "The four square corners must be boundary vertices with face fans");
    std::uint32_t fanFaceEntries = 0u;
    for (const auto& fan : topology.vertexFans) {
        CHECK(!fan.empty(), "Every used square vertex must have an oriented face fan");
        fanFaceEntries += static_cast<std::uint32_t>(fan.size());
    }
    CHECK(fanFaceEntries == 6u,
          "Every triangle corner must appear in exactly one square vertex fan");
    std::uint32_t twinHalfedges = 0u;
    std::uint32_t openHalfedges = 0u;
    for (std::uint32_t i = 0u; i < topology.halfedges.size(); ++i) {
        const auto& edge = topology.halfedges[i];
        if (edge.twin == UINT32_MAX) {
            ++openHalfedges;
            continue;
        }
        ++twinHalfedges;
        CHECK(edge.twin < topology.halfedges.size() &&
              topology.halfedges[edge.twin].twin == i &&
              topology.halfedges[edge.twin].from == edge.to &&
              topology.halfedges[edge.twin].to == edge.from,
              "Twins must be reciprocal and reverse the shared source-index edge");
    }
    CHECK(twinHalfedges == 2u && openHalfedges == 4u,
          "A triangulated square has one shared diagonal and four boundary edges");
    CHECK(QuadWildFindHalfedge(topology, 2u, 0u) &&
          QuadWildFindHalfedge(topology, 2u, 0u)->twin != UINT32_MAX,
          "The diagonal twin must be established from shared indices");

    detail::WorkingMesh bowtie{};
    CHECK(QuadWildBuildSourceMesh(
              {{0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f},
               {-1.0f, 0.0f, 0.0f}, {0.0f, -1.0f, 0.0f}},
              {0u, 1u, 2u, 0u, 3u, 4u}, bowtie, error),
          "Vertex-bowtie face records must pass P1 validation before link validation");
    topology = QuadWildTopologySentinel();
    error.clear();
    CHECK(!qw::BuildTopology(bowtie, options, topology, error) && !error.empty(),
          "Two disconnected face fans touching only at one index must reject as a vertex bow-tie");
    CHECK(QuadWildOutputSentinel(topology),
          "Rejected vertex-bowtie topology must leave the prior output untouched");

    detail::WorkingMesh sameDirection{};
    CHECK(QuadWildBuildSourceMesh(
              {{0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f},
               {0.0f, -1.0f, 0.0f}},
              {0u, 1u, 2u, 0u, 1u, 3u}, sameDirection, error),
          "Same-direction edge fixture must pass P1 validation before topology validation");
    CHECK(!qw::BuildTopology(sameDirection, options, topology, error),
          "Two faces using a shared edge in the same direction must reject");

    detail::WorkingMesh duplicate{};
    CHECK(QuadWildBuildSourceMesh(
              {{0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}},
              {0u, 1u, 2u, 0u, 2u, 1u}, duplicate, error),
          "Duplicate reversed triangle fixture must pass P1 validation before duplicate-face detection");
    CHECK(!qw::BuildTopology(duplicate, options, topology, error),
          "A reversed duplicate face must reject even when each edge has an opposite halfedge");

    constexpr float gap = 1.0e-7f;
    detail::WorkingMesh closeSheets{};
    CHECK(QuadWildBuildSourceMesh(
              {{0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 0.0f}, {0.0f, 1.0f, 0.0f},
               {0.0f, 0.0f, gap}, {1.0f, 0.0f, gap}, {1.0f, 1.0f, gap}, {0.0f, 1.0f, gap}},
              {0u, 1u, 2u, 0u, 2u, 3u, 4u, 5u, 6u, 4u, 6u, 7u}, closeSheets, error),
          "Close disconnected sheets must retain independent P1 source faces before topology validation");
    CHECK(qw::BuildTopology(closeSheets, options, topology, error),
          "Geometrically close sheets with disjoint indices must remain valid");
    CHECK(topology.componentCount == 2u && topology.faceComponents.size() == 4u &&
          topology.faceComponents[0] == topology.faceComponents[1] &&
          topology.faceComponents[2] == topology.faceComponents[3] &&
          topology.faceComponents[0] != topology.faceComponents[2],
          "Nearby disconnected sheets must not merge into one component");
    CHECK(topology.halfedges.size() == 12u &&
          QuadWildFindHalfedge(topology, 2u, 0u) && QuadWildFindHalfedge(topology, 2u, 0u)->twin != UINT32_MAX &&
          QuadWildFindHalfedge(topology, 6u, 4u) && QuadWildFindHalfedge(topology, 6u, 4u)->twin != UINT32_MAX &&
          QuadWildFindHalfedge(topology, 2u, 4u) == nullptr,
          "Only shared index pairs may create halfedge twins across these close sheets");

    topology = QuadWildTopologySentinel();
    const OptimizeCancelFn cancelled = [] { return true; };
    CHECK(!qw::BuildTopology(manifold, options, topology, error, cancelled) &&
          QuadWildOutputSentinel(topology),
          "Topology cancellation must return false without publishing a partial result");
    std::cout << "[PASS] QuadWild topology rejects malformed index fans and preserves close disconnected sheets\n";
    return 0;
}

int TestQuadWildFieldRegressions() {
    const std::vector<DirectX::XMFLOAT3> square = {
        {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f},
        {1.0f, 1.0f, 0.0f}, {0.0f, 1.0f, 0.0f},
    };
    detail::WorkingMesh plane{};
    std::wstring error;
    CHECK(QuadWildBuildSourceMesh(square, {0u, 1u, 2u, 0u, 2u, 3u}, plane, error),
          "Planar field fixture must retain valid source correspondence");
    qw::FieldOptions dirichletOptions{};
    dirichletOptions.preserveBorders = true;
    dirichletOptions.preserveSharpEdges = true;
    qw::FieldResult dirichlet{};
    CHECK(qw::SolveCrossField(plane, dirichletOptions, dirichlet, error),
          "A planar sheet with boundary Dirichlet edges must solve");
    CHECK(dirichlet.topology.componentCount == 1u && dirichlet.topology.frames.size() == 2u &&
          dirichlet.unitValues.size() == 2u && dirichlet.angles.size() == 2u &&
          dirichlet.constrainedFaces.size() == 2u,
          "Planar boundary solve must publish one frame, angle and field value per source face");
    CHECK(dirichlet.gaugeCount == 0u &&
          std::all_of(dirichlet.constrainedFaces.begin(), dirichlet.constrainedFaces.end(),
                      [](std::uint8_t value) { return value != 0u; }),
          "Boundary Dirichlet data fixes the planar component without an extra gauge");
    for (std::size_t face = 0u; face < dirichlet.unitValues.size(); ++face) {
        CHECK(std::isfinite(dirichlet.angles[face]) &&
              std::abs(std::abs(dirichlet.unitValues[face]) - 1.0) < 1.0e-8,
              "Every solved cross-field value must be finite and unit length");
        const auto& frame = dirichlet.topology.frames[face];
        CHECK(std::abs(std::sqrt(QuadWildDot(frame.normal, frame.normal)) - 1.0) < 1.0e-8 &&
              std::abs(std::sqrt(QuadWildDot(frame.axisU, frame.axisU)) - 1.0) < 1.0e-8 &&
              std::abs(std::sqrt(QuadWildDot(frame.axisV, frame.axisV)) - 1.0) < 1.0e-8 &&
              std::abs(QuadWildDot(frame.normal, frame.axisU)) < 1.0e-8 &&
              std::abs(QuadWildDot(frame.normal, frame.axisV)) < 1.0e-8 &&
              QuadWildDot(QuadWildCross(frame.axisU, frame.axisV), frame.normal) > 1.0 - 1.0e-8 &&
              QuadWildNear(frame.area, 0.5, 1.0e-9),
              "Source face frames must be right-handed, orthonormal and match triangle area");
    }
    std::uint32_t boundaryFeatures = 0u;
    for (const auto& edge : dirichlet.topology.halfedges) {
        if (!edge.feature) continue;
        ++boundaryFeatures;
        CHECK(edge.twin == UINT32_MAX && QuadWildFeatureAligned(dirichlet, edge),
              "Planar Dirichlet boundary field must align to each feature tangent");
    }
    CHECK(boundaryFeatures == 4u,
          "The square's four true boundary edges must provide the Dirichlet constraints");

    constexpr float zGap = 1.0e-7f;
    detail::WorkingMesh twoPlanes{};
    CHECK(QuadWildBuildSourceMesh(
              {{0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 0.0f}, {0.0f, 1.0f, 0.0f},
               {0.0f, 0.0f, zGap}, {1.0f, 0.0f, zGap}, {1.0f, 1.0f, zGap}, {0.0f, 1.0f, zGap}},
              {0u, 1u, 2u, 0u, 2u, 3u, 4u, 5u, 6u, 4u, 6u, 7u}, twoPlanes, error),
          "Featureless disconnected field fixture must retain independent source face identities");
    qw::FieldOptions freeOptions{};
    freeOptions.preserveBorders = false;
    freeOptions.preserveSharpEdges = false;
    qw::FieldResult freeField{};
    CHECK(qw::SolveCrossField(twoPlanes, freeOptions, freeField, error),
          "Two unfeatured planar components must each receive an independent gauge");
    CHECK(freeField.topology.componentCount == 2u && freeField.gaugeCount == 2u &&
          freeField.unitValues.size() == 4u,
          "One gauge per disconnected featureless component is required");
    for (const auto value : freeField.unitValues) {
        CHECK(std::isfinite(value.real()) && std::isfinite(value.imag()) &&
              std::abs(std::abs(value) - 1.0) < 1.0e-8,
              "Featureless components still publish unit complex field values");
    }
    CHECK(std::none_of(freeField.topology.halfedges.begin(), freeField.topology.halfedges.end(),
                       [](const qw::Halfedge& edge) { return edge.feature; }),
          "Disabling border and sharp constraints must leave the planar components featureless");

    const std::vector<DirectX::XMFLOAT3> cubePositions = {
        {-1.0f, -1.0f, -1.0f}, {1.0f, -1.0f, -1.0f},
        {1.0f, 1.0f, -1.0f}, {-1.0f, 1.0f, -1.0f},
        {-1.0f, -1.0f, 1.0f}, {1.0f, -1.0f, 1.0f},
        {1.0f, 1.0f, 1.0f}, {-1.0f, 1.0f, 1.0f},
    };
    const std::vector<std::uint32_t> cubeIndices = {
        4u, 5u, 6u, 4u, 6u, 7u, 0u, 2u, 1u, 0u, 3u, 2u,
        1u, 2u, 6u, 1u, 6u, 5u, 0u, 4u, 7u, 0u, 7u, 3u,
        3u, 7u, 6u, 3u, 6u, 2u, 0u, 1u, 5u, 0u, 5u, 4u,
    };
    detail::WorkingMesh trackedCube{};
    CHECK(detail::BuildSourceTrackedWorkingMesh(QuadWildTrackedModel(cubePositions, cubeIndices),
                                                trackedCube, error),
          "Closed cube source fixture must retain its original triangle correspondence");
    qw::FieldOptions cubeOptions{};
    cubeOptions.preserveBorders = false;
    cubeOptions.preserveSharpEdges = true;
    cubeOptions.sharpAngleDeg = 45.0;
    qw::FieldResult cubeField{};
    CHECK(qw::SolveCrossField(trackedCube, cubeOptions, cubeField, error),
          "A source-tracked hard cube must solve with edge feature constraints");
    CHECK(detail::ValidateSourceCorrespondence(cubeField.mesh, error),
          "Field output on the unsplit cube must retain valid P1 barycentric source maps");
    CHECK(cubeField.quarterIndices.size() == 8u &&
          std::all_of(cubeField.quarterIndices.begin(), cubeField.quarterIndices.end(),
                      [](int index) { return index == 1; }) &&
          [&] {
              int total = 0;
              for (const int index : cubeField.quarterIndices) total += index;
              return total == 8;
          }(),
          "The eight +90-degree cube corners must each carry +1 and satisfy the closed-surface index sum");
    std::uint32_t cubeFeatureHalfedges = 0u;
    for (const auto& edge : cubeField.topology.halfedges) {
        if (!edge.feature) continue;
        ++cubeFeatureHalfedges;
        CHECK(QuadWildFeatureAligned(cubeField, edge),
              "The source-frame cross field must align with every hard-cube feature tangent");
    }
    CHECK(cubeFeatureHalfedges == 24u,
          "Each of twelve physical cube creases must be represented by two feature halfedges");

    const DirectX::XMFLOAT3 a{0.0f, 0.0f, 0.0f};
    const DirectX::XMFLOAT3 b{2.0f, 0.0f, 0.0f};
    const DirectX::XMFLOAT3 c{0.5f, 1.5f, 0.0f};
    const DirectX::XMFLOAT3 d{1.0f, -1.0f, 2.0f};
    const DirectX::XMFLOAT3 e{-0.5f, 1.5f, 2.0f};
    const std::vector<DirectX::XMFLOAT3> creasePositions = {a, b, c, d, e};
    const std::vector<std::uint32_t> creaseIndices = {0u, 1u, 2u, 1u, 0u, 3u, 0u, 2u, 4u};
    detail::WorkingMesh trackedCrease{};
    CHECK(detail::BuildSourceTrackedWorkingMesh(QuadWildTrackedModel(creasePositions, creaseIndices),
                                                trackedCrease, error),
          "Two-feature source triangle fixture must build with valid original barycentrics");
    qw::FieldOptions creaseOptions{};
    creaseOptions.preserveBorders = false;
    creaseOptions.preserveSharpEdges = true;
    creaseOptions.sharpAngleDeg = 30.0;
    qw::FieldResult creaseField{};
    CHECK(qw::SolveCrossField(trackedCrease, creaseOptions, creaseField, error),
          "A face with two incompatible feature directions must split and solve");
    CHECK(creaseField.splitFaces == 1u && creaseField.mesh.indices.size() / 3u == 5u &&
          creaseField.unitValues.size() == 5u && creaseField.angles.size() == 5u &&
          detail::ValidateSourceCorrespondence(creaseField.mesh, error),
          "Centroid splitting must retain legal P1 barycentrics on every emitted source subface");
    for (const auto value : creaseField.unitValues) {
        CHECK(std::isfinite(value.real()) && std::isfinite(value.imag()) &&
              std::abs(std::abs(value) - 1.0) < 1.0e-8,
              "Every centroid-split source face must receive a unit cross-field value");
    }
    bool retainedAB = false;
    bool retainedAC = false;
    for (std::size_t face = 0u; face < creaseField.mesh.sourceCorners.size(); ++face) {
        const auto& refs = creaseField.mesh.sourceCorners[face];
        const bool isCentralSourceFace =
            refs[0].state == detail::SourceRefState::Source && refs[1].state == detail::SourceRefState::Source &&
            refs[2].state == detail::SourceRefState::Source &&
            refs[0].sourceFaceId == 0u && refs[1].sourceFaceId == 0u && refs[2].sourceFaceId == 0u;
        if (!isCentralSourceFace) continue;
        for (const auto& ref : refs) {
            CHECK(ref.bary[0] >= -1.0e-10 && ref.bary[1] >= -1.0e-10 && ref.bary[2] >= -1.0e-10 &&
                  QuadWildNear(ref.bary[0] + ref.bary[1] + ref.bary[2], 1.0, 1.0e-9),
                  "Every split source corner must remain inside its original triangle barycentric domain");
        }
        for (const auto& edge : creaseField.topology.halfedges) {
            if (!edge.feature || edge.face != face) continue;
            CHECK(QuadWildFeatureAligned(creaseField, edge),
                  "Centroid split must preserve the source-frame constraint on every feature edge");
            const auto& p0 = creaseField.mesh.positions[edge.from];
            const auto& p1 = creaseField.mesh.positions[edge.to];
            const auto sameSegment = [&](const DirectX::XMFLOAT3& x, const DirectX::XMFLOAT3& y) {
                const auto matches = [](const DirectX::XMFLOAT3& p, const DirectX::XMFLOAT3& q) {
                    return std::abs(p.x - q.x) < 1.0e-6f &&
                           std::abs(p.y - q.y) < 1.0e-6f &&
                           std::abs(p.z - q.z) < 1.0e-6f;
                };
                return (matches(p0, x) && matches(p1, y)) || (matches(p0, y) && matches(p1, x));
            };
            retainedAB = retainedAB || sameSegment(a, b);
            retainedAC = retainedAC || sameSegment(a, c);
        }
    }
    CHECK(retainedAB && retainedAC,
          "The two distinct non-90-degree source feature constraints must both survive the centroid split");

    qw::FieldResult cancelledField{};
    cancelledField.gaugeCount = 73u;
    cancelledField.angles = {0.125};
    cancelledField.unitValues = {{0.25, 0.75}};
    cancelledField.mesh.indices = {8u, 9u, 10u};
    const OptimizeCancelFn cancelled = [] { return true; };
    CHECK(!qw::SolveCrossField(plane, dirichletOptions, cancelledField, error, cancelled) &&
          cancelledField.gaugeCount == 73u && cancelledField.angles == std::vector<double>({0.125}) &&
          cancelledField.unitValues == std::vector<std::complex<double>>({{0.25, 0.75}}) &&
          cancelledField.mesh.indices == std::vector<std::uint32_t>({8u, 9u, 10u}),
          "Cancelled field solving must return false without replacing caller output");
    std::cout << "[PASS] QuadWild fields satisfy planar Dirichlet, component gauge, source-frame and index regressions\n";
    return 0;
}

double QuadWildCross2(const qw::Point2& a, const qw::Point2& b, const qw::Point2& c) {
    return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
}

double QuadWildPolygonArea(const std::vector<qw::Point2>& points) {
    double twice = 0.0;
    for (std::size_t i = 0u; i < points.size(); ++i) {
        const auto& a = points[i];
        const auto& b = points[(i + 1u) % points.size()];
        twice += a[0] * b[1] - a[1] * b[0];
    }
    return 0.5 * twice;
}

bool QuadWildOnSegment(const qw::Point2& a, const qw::Point2& b, const qw::Point2& p) {
    return std::abs(QuadWildCross2(a, b, p)) < 1.0e-10 &&
           p[0] >= std::min(a[0], b[0]) - 1.0e-10 && p[0] <= std::max(a[0], b[0]) + 1.0e-10 &&
           p[1] >= std::min(a[1], b[1]) - 1.0e-10 && p[1] <= std::max(a[1], b[1]) + 1.0e-10;
}

bool QuadWildSegmentsIntersect(const qw::Point2& a, const qw::Point2& b,
                               const qw::Point2& c, const qw::Point2& d) {
    const double abC = QuadWildCross2(a, b, c), abD = QuadWildCross2(a, b, d);
    const double cdA = QuadWildCross2(c, d, a), cdB = QuadWildCross2(c, d, b);
    if (((abC > 1.0e-10 && abD < -1.0e-10) || (abC < -1.0e-10 && abD > 1.0e-10)) &&
        ((cdA > 1.0e-10 && cdB < -1.0e-10) || (cdA < -1.0e-10 && cdB > 1.0e-10))) return true;
    return (std::abs(abC) <= 1.0e-10 && QuadWildOnSegment(a, b, c)) ||
           (std::abs(abD) <= 1.0e-10 && QuadWildOnSegment(a, b, d)) ||
           (std::abs(cdA) <= 1.0e-10 && QuadWildOnSegment(c, d, a)) ||
           (std::abs(cdB) <= 1.0e-10 && QuadWildOnSegment(c, d, b));
}

int QuadWildCheckTemplate(const std::vector<std::uint32_t>& sideSegments,
                          const std::vector<std::uint32_t>& sectors,
                          std::uint32_t expectedCenterValence,
                          std::uint32_t maxVertices,
                          double expectedDomainArea,
                          bool checkCenter) {
    qw::PatchTemplate patch{};
    std::wstring error;
    CHECK(qw::BuildPatchTemplate(sideSegments, sectors, maxVertices, patch, error),
          "Valid integer patch template must build");
    CHECK(patch.points.size() <= maxVertices && patch.boundarySides.size() == sideSegments.size() &&
          patch.points.size() >= sideSegments.size(),
          "Template output must respect its point budget and expose one boundary polyline per source side");
    std::vector<qw::Point2> domain;
    domain.reserve(sideSegments.size());
    for (std::size_t side = 0u; side < sideSegments.size(); ++side) {
        const auto& boundary = patch.boundarySides[side];
        CHECK(boundary.size() == static_cast<std::size_t>(sideSegments[side]) + 1u &&
              boundary.size() >= 2u && boundary.front() != boundary.back(),
              "Each boundary side must contain exactly its requested intervals and distinct endpoints");
        CHECK(boundary.back() == patch.boundarySides[(side + 1u) % sideSegments.size()].front(),
              "Successive CCW boundary polylines must meet at their corner endpoint");
        const auto corner = boundary.front();
        const auto nextCorner = patch.boundarySides[(side + 1u) % sideSegments.size()].front();
        CHECK(corner < patch.points.size() && nextCorner < patch.points.size(),
              "Every source-domain boundary corner must reference an emitted point");
        domain.push_back(patch.points[corner]);
        for (std::size_t i = 0u; i < boundary.size(); ++i) {
            const auto index = boundary[i];
            CHECK(index < patch.points.size() &&
                  std::isfinite(patch.points[index][0]) && std::isfinite(patch.points[index][1]),
                  "Boundary indices and coordinates must be valid and finite");
            const double t = static_cast<double>(i) / static_cast<double>(sideSegments[side]);
            const double x = patch.points[corner][0] +
                             (patch.points[nextCorner][0] - patch.points[corner][0]) * t;
            const double y = patch.points[corner][1] +
                             (patch.points[nextCorner][1] - patch.points[corner][1]) * t;
            CHECK(QuadWildNear(patch.points[index][0], x, 1.0e-9) &&
                  QuadWildNear(patch.points[index][1], y, 1.0e-9),
                  "Boundary subdivisions must linearly cover the source polygon edge");
        }
    }
    const double domainArea = QuadWildPolygonArea(domain);
    CHECK(domainArea > 0.0 && QuadWildNear(domainArea, expectedDomainArea, 1.0e-7),
          "Boundary must enclose the expected normalized source-domain area");
    for (const auto& point : patch.points) {
        for (std::size_t i = 0u; i < domain.size(); ++i) {
            CHECK(QuadWildCross2(domain[i], domain[(i + 1u) % domain.size()], point) >= -1.0e-8,
                  "Every generated template point must stay inside the convex source domain");
        }
    }

    std::unordered_map<std::uint64_t, std::uint32_t> uses;
    std::unordered_set<std::uint64_t> boundaryEdges;
    std::uint32_t boundaryEdgeCount = 0u;
    for (const auto& side : patch.boundarySides) {
        for (std::size_t i = 1u; i < side.size(); ++i) {
            const auto key = QuadWildEdgeKey(side[i - 1u], side[i]);
            CHECK(boundaryEdges.insert(key).second,
                  "A source boundary segment may appear only once around the domain");
            ++boundaryEdgeCount;
        }
    }
    double quadAreaSum = 0.0;
    for (const auto& quad : patch.quads) {
        std::unordered_set<std::uint32_t> unique(quad.begin(), quad.end());
        CHECK(unique.size() == 4u,
              "Every integer template cell must have four distinct vertex indices");
        std::vector<qw::Point2> corners;
        corners.reserve(4u);
        for (const auto index : quad) {
            CHECK(index < patch.points.size(), "Quad index must address an emitted point");
            corners.push_back(patch.points[index]);
        }
        const double area = QuadWildPolygonArea(corners);
        CHECK(area > 1.0e-12,
              "Every emitted quad must have positive CCW area");
        for (std::size_t i = 0u; i < 4u; ++i) {
            CHECK(QuadWildCross2(corners[i], corners[(i + 1u) % 4u],
                                 corners[(i + 2u) % 4u]) >= -1.0e-9,
                  "A template quad must be convex; the fan center cannot create a concave cell");
            ++uses[QuadWildEdgeKey(quad[i], quad[(i + 1u) % 4u])];
        }
        quadAreaSum += area;
    }
    CHECK(!patch.quads.empty() && QuadWildNear(quadAreaSum, domainArea, 1.0e-7),
          "Positive quad areas must cover the entire normalized source domain");
    std::uint32_t requestedBoundaryEdges = 0u;
    for (const auto count : sideSegments) requestedBoundaryEdges += count;
    CHECK(boundaryEdgeCount == requestedBoundaryEdges,
          "The boundary edge count must equal the requested source intervals");
    for (const auto& [edge, useCount] : uses) {
        CHECK(boundaryEdges.count(edge) != 0u ? useCount == 1u : useCount == 2u,
              "Every boundary edge must be used once and every interior edge twice");
    }
    for (const auto edge : boundaryEdges) {
        CHECK(uses.count(edge) == 1u && uses.at(edge) == 1u,
              "Every source boundary edge must be present in exactly one quad");
    }
    std::vector<std::uint64_t> usedEdges;
    usedEdges.reserve(uses.size());
    for (const auto& [key, ignored] : uses) {
        (void)ignored;
        usedEdges.push_back(key);
    }
    for (std::size_t i = 0u; i < usedEdges.size(); ++i) {
        const auto a0 = static_cast<std::uint32_t>(usedEdges[i] >> 32u);
        const auto a1 = static_cast<std::uint32_t>(usedEdges[i] & 0xffffffffu);
        for (std::size_t j = i + 1u; j < usedEdges.size(); ++j) {
            const auto b0 = static_cast<std::uint32_t>(usedEdges[j] >> 32u);
            const auto b1 = static_cast<std::uint32_t>(usedEdges[j] & 0xffffffffu);
            if (a0 == b0 || a0 == b1 || a1 == b0 || a1 == b1) continue;
            CHECK(!QuadWildSegmentsIntersect(patch.points[a0], patch.points[a1],
                                             patch.points[b0], patch.points[b1]),
                  "Distinct template edges may not cross in the source domain");
        }
    }
    if (checkCenter) {
        qw::Point2 expectedCenter{0.0, 0.0};
        for (std::size_t i = 0u; i < domain.size(); ++i) {
            expectedCenter[0] += 0.5 * (domain[i][0] + domain[(i + 1u) % domain.size()][0]);
            expectedCenter[1] += 0.5 * (domain[i][1] + domain[(i + 1u) % domain.size()][1]);
        }
        expectedCenter[0] /= static_cast<double>(domain.size());
        expectedCenter[1] /= static_cast<double>(domain.size());
        std::uint32_t center = UINT32_MAX;
        for (std::uint32_t i = 0u; i < patch.points.size(); ++i) {
            const double dx = patch.points[i][0] - expectedCenter[0];
            const double dy = patch.points[i][1] - expectedCenter[1];
            if (dx * dx + dy * dy < 1.0e-14) center = i;
        }
        CHECK(center != UINT32_MAX,
              "Fan center must equal the average of the source polygon side midpoints");
        std::unordered_set<std::uint32_t> centerNeighbors;
        for (const auto& [edge, ignored] : uses) {
            (void)ignored;
            const auto a = static_cast<std::uint32_t>(edge >> 32u);
            const auto b = static_cast<std::uint32_t>(edge & 0xffffffffu);
            if (a == center) centerNeighbors.insert(b);
            if (b == center) centerNeighbors.insert(a);
        }
        CHECK(centerNeighbors.size() == expectedCenterValence,
              "Fan center must have the valence of the polygon source domain");
    }
    return 0;
}

qw::SubdivisionProblem QuadWildFixedPatchProblem(
    const std::vector<std::uint32_t>& sideCounts,
    const std::vector<std::vector<qw::OrientedArc>>& sides) {
    qw::SubdivisionProblem problem{};
    problem.targetEdgeLength = 1.0;
    for (const auto count : sideCounts) {
        qw::ArcTarget arc{};
        arc.length = static_cast<double>(count);
        arc.weight = 1.0;
        arc.minSegments = count;
        arc.maxSegments = count;
        problem.arcs.push_back(arc);
    }
    qw::PatchSides patch{};
    patch.sides = sides;
    problem.patches.push_back(std::move(patch));
    return problem;
}

int QuadWildExpectSubdivisionFailure(const qw::SubdivisionProblem& problem,
                                    qw::SubdivisionOptions options,
                                    OptimizeCancelFn cancelled,
                                    const char* reason) {
    qw::SubdivisionResult out{};
    out.arcSegments = {71u, 73u};
    out.patchSectors = {{17u, 19u}};
    out.objective = 23.5;
    std::wstring error;
    CHECK(!qw::SolveSubdivisions(problem, options, out, error, cancelled) &&
          out.arcSegments == std::vector<std::uint32_t>({71u, 73u}) &&
          out.patchSectors == std::vector<std::vector<std::uint32_t>>({{17u, 19u}}) &&
          out.objective == 23.5,
          reason);
    return 0;
}

qw::SubdivisionProblem QuadWildFanProblem(const std::vector<std::uint32_t>& sectors) {
    std::vector<std::uint32_t> sideCounts(sectors.size());
    for (std::size_t i = 0u; i < sectors.size(); ++i) {
        sideCounts[i] = sectors[i] + sectors[(i + 2u) % sectors.size()];
    }
    std::vector<std::vector<qw::OrientedArc>> sides(sectors.size());
    for (std::uint32_t i = 0u; i < sides.size(); ++i) sides[i].push_back({i, false});
    return QuadWildFixedPatchProblem(sideCounts, sides);
}

int TestQuadWildTemplateRegressions() {
    CHECK(QuadWildCheckTemplate({3u, 2u, 3u, 2u}, {}, 0u, 128u, 1.0, false) == 0,
          "Four-sided regular grid template must satisfy integer boundary and area topology");
    CHECK(QuadWildCheckTemplate({2u, 2u, 2u}, {1u, 1u, 1u}, 3u, 128u,
                                0.5 * 3.0 * std::sin(2.0 * kQuadWildTestPi / 3.0), true) == 0,
          "Three-sided integer fan template must cover the unit circumradius source domain");
    CHECK(QuadWildCheckTemplate({2u, 2u, 2u, 2u, 2u}, {1u, 1u, 1u, 1u, 1u}, 5u, 256u,
                                0.5 * 5.0 * std::sin(2.0 * kQuadWildTestPi / 5.0), true) == 0,
          "Five-sided integer fan template must have a five-valent center and complete area");
    CHECK(QuadWildCheckTemplate({2u, 2u, 2u, 2u, 2u, 2u}, {1u, 1u, 1u, 1u, 1u, 1u}, 6u, 256u,
                                0.5 * 6.0 * std::sin(2.0 * kQuadWildTestPi / 6.0), true) == 0,
          "Six-sided integer fan template must have a six-valent center and complete area");

    const std::vector<std::uint32_t> unevenSectors = {1u, 1u, 1u, 1u, 17u};
    std::vector<std::uint32_t> unevenSides(unevenSectors.size());
    for (std::size_t i = 0u; i < unevenSectors.size(); ++i) {
        unevenSides[i] = unevenSectors[i] + unevenSectors[(i + 2u) % unevenSectors.size()];
    }
    CHECK(QuadWildCheckTemplate(unevenSides, unevenSectors, 0u, 2048u,
                                0.5 * 5.0 * std::sin(2.0 * kQuadWildTestPi / 5.0), false) == 0,
          "Highly uneven fan sectors must still keep every quad convex and cover the source polygon");

    qw::PatchTemplate out{};
    out.points = {{42.0, 43.0}};
    out.quads = {{{7u, 8u, 9u, 10u}}};
    out.boundarySides = {{11u, 12u}};
    const std::array<std::uint32_t, 4> sentinelQuad = {7u, 8u, 9u, 10u};
    const auto cancelled = [] { return true; };
    std::wstring error;
    CHECK(!qw::BuildPatchTemplate({2u, 2u, 2u}, {1u, 1u, 1u}, 128u, out, error, cancelled) &&
          out.points == std::vector<qw::Point2>({{42.0, 43.0}}) &&
          out.quads.size() == 1u && out.quads[0] == sentinelQuad &&
          out.boundarySides == std::vector<std::vector<std::uint32_t>>({{11u, 12u}}),
          "Cancelled template building must return false without replacing the output");
    out = {};
    out.points = {{42.0, 43.0}};
    CHECK(!qw::BuildPatchTemplate({2u, 2u, 2u}, {1u, 1u, 1u}, 1u, out, error) &&
          out.points == std::vector<qw::Point2>({{42.0, 43.0}}),
          "Template vertex-budget failure must preserve the old output");
    CHECK(!qw::BuildPatchTemplate({0u, 2u, 2u}, {1u, 1u, 1u}, 128u, out, error) &&
          out.points == std::vector<qw::Point2>({{42.0, 43.0}}),
          "Invalid template intervals must fail without replacing the old output");
    std::cout << "[PASS] QuadWild integer templates satisfy edge incidence, convexity, center valence and area coverage\n";
    return 0;
}

int TestQuadWildSubdivisionRegressions() {
    std::wstring error;
    qw::SubdivisionProblem weightedOpposites{};
    weightedOpposites.targetEdgeLength = 1.0;
    const std::array<double, 4> targetSegments = {2.0, 2.0, 4.0, 4.0};
    const std::array<double, 4> arcWeights = {1.0, 3.0, 3.0, 1.0};
    for (std::size_t i = 0u; i < targetSegments.size(); ++i) {
        qw::ArcTarget arc{};
        arc.length = targetSegments[i];
        arc.weight = arcWeights[i];
        arc.minSegments = 1u;
        arc.maxSegments = 5u;
        weightedOpposites.arcs.push_back(arc);
    }
    qw::PatchSides weightedPatch{};
    weightedPatch.sides = {{{0u, false}}, {{1u, false}}, {{2u, false}}, {{3u, false}}};
    weightedOpposites.patches.push_back(weightedPatch);

    double enumeratedBest = std::numeric_limits<double>::infinity();
    for (std::uint32_t side0 = 1u; side0 <= 5u; ++side0) {
        for (std::uint32_t side1 = 1u; side1 <= 5u; ++side1) {
            const double candidate =
                arcWeights[0] * std::abs(static_cast<double>(side0) - targetSegments[0]) +
                arcWeights[2] * std::abs(static_cast<double>(side0) - targetSegments[2]) +
                arcWeights[1] * std::abs(static_cast<double>(side1) - targetSegments[1]) +
                arcWeights[3] * std::abs(static_cast<double>(side1) - targetSegments[3]);
            enumeratedBest = std::min(enumeratedBest, candidate);
        }
    }
    CHECK(QuadWildNear(enumeratedBest, 4.0, 1.0e-12),
          "Independent enumeration of the 1..5 opposing-side assignments must find objective 4");
    qw::SubdivisionResult weightedResult{};
    CHECK(qw::SolveSubdivisions(weightedOpposites, {}, weightedResult, error),
          "Free opposite-side arcs with conflicting weighted targets must optimize");
    CHECK(weightedResult.arcSegments.size() == 4u &&
          weightedResult.patchSectors.size() == 1u && weightedResult.patchSectors[0].empty() &&
          weightedResult.arcSegments[0] == weightedResult.arcSegments[2] &&
          weightedResult.arcSegments[1] == weightedResult.arcSegments[3] &&
          std::all_of(weightedResult.arcSegments.begin(), weightedResult.arcSegments.end(),
                      [](std::uint32_t count) { return count >= 1u && count <= 5u; }),
          "Optimizer counts must satisfy opposite-side equality within the enumerated domain");
    double independentlyMeasuredObjective = 0.0;
    for (std::size_t i = 0u; i < weightedResult.arcSegments.size(); ++i) {
        independentlyMeasuredObjective += arcWeights[i] *
            std::abs(static_cast<double>(weightedResult.arcSegments[i]) - targetSegments[i]);
    }
    CHECK(QuadWildNear(independentlyMeasuredObjective, enumeratedBest, 1.0e-7) &&
          QuadWildNear(weightedResult.objective, enumeratedBest, 1.0e-7),
          "Returned counts and reported weighted L1 objective must attain the independent enumeration optimum");

    qw::SubdivisionProblem shared{};
    shared.targetEdgeLength = 1.0;
    for (const std::uint32_t count : {3u, 2u, 3u, 2u, 3u, 4u, 4u}) {
        qw::ArcTarget arc{};
        arc.length = static_cast<double>(count);
        arc.minSegments = count;
        arc.maxSegments = count;
        shared.arcs.push_back(arc);
    }
    qw::PatchSides first{};
    first.sides = {{{0u, false}}, {{1u, false}}, {{2u, false}}, {{3u, false}}};
    qw::PatchSides second{};
    second.sides = {{{4u, false}}, {{5u, false}}, {{0u, true}}, {{6u, false}}};
    shared.patches = {first, second};
    qw::SubdivisionResult sharedResult{};
    CHECK(qw::SolveSubdivisions(shared, {}, sharedResult, error),
          "Two four-sided patches sharing one canonical arc must solve as a single global problem");
    CHECK(sharedResult.arcSegments.size() == 7u && sharedResult.arcSegments[0] == 3u &&
          sharedResult.arcSegments[2] == sharedResult.arcSegments[0] &&
          sharedResult.arcSegments[4] == sharedResult.arcSegments[0] &&
          sharedResult.patchSectors.size() == 2u &&
          sharedResult.patchSectors[0].empty() && sharedResult.patchSectors[1].empty(),
          "The shared arc must have one canonical segment count used by both patches");
    auto sharedConflict = shared;
    sharedConflict.arcs[4].minSegments = sharedConflict.arcs[4].maxSegments = 4u;
    CHECK(QuadWildExpectSubdivisionFailure(sharedConflict, {}, {},
          "Two patches may not assign different counts to one canonical shared arc") == 0,
          "Conflicting constraints on a shared global arc must preserve output");

    auto tSide = QuadWildFixedPatchProblem(
        {1u, 2u, 3u, 4u, 4u},
        {{{0u, false}, {1u, true}}, {{3u, false}}, {{2u, false}}, {{4u, false}}});
    qw::SubdivisionResult tSideResult{};
    CHECK(qw::SolveSubdivisions(tSide, {}, tSideResult, error),
          "A T-junction logical side made of two canonical subarcs must solve");
    CHECK(tSideResult.arcSegments.size() == 5u &&
          tSideResult.arcSegments[0] + tSideResult.arcSegments[1] == tSideResult.arcSegments[2] &&
          tSideResult.arcSegments[3] == tSideResult.arcSegments[4],
          "Logical T-side interval count must equal the sum of its oriented subarc counts");

    const std::vector<std::uint32_t> sectors3 = {1u, 2u, 3u};
    const auto fan3 = QuadWildFanProblem(sectors3);
    qw::SubdivisionResult fan3Result{};
    CHECK(qw::SolveSubdivisions(fan3, {}, fan3Result, error) &&
          fan3Result.patchSectors.size() == 1u && fan3Result.patchSectors[0] == sectors3,
          "Three-sided physical edge counts must satisfy s_i = x_i + x_(i+2)");
    const std::vector<std::uint32_t> sectors5 = {1u, 2u, 3u, 4u, 5u};
    const auto fan5 = QuadWildFanProblem(sectors5);
    qw::SubdivisionResult fan5Result{};
    CHECK(qw::SolveSubdivisions(fan5, {}, fan5Result, error) &&
          fan5Result.patchSectors.size() == 1u && fan5Result.patchSectors[0] == sectors5,
          "Five-sided physical edge counts must satisfy s_i = x_i + x_(i+2)");

    auto infeasibleFive = QuadWildFanProblem({1u, 1u, 1u, 1u, 1u});
    infeasibleFive.arcs[0].minSegments = infeasibleFive.arcs[0].maxSegments = 1u;
    infeasibleFive.arcs[1].minSegments = infeasibleFive.arcs[1].maxSegments = 1u;
    infeasibleFive.arcs[2].minSegments = infeasibleFive.arcs[2].maxSegments = 1u;
    infeasibleFive.arcs[3].minSegments = infeasibleFive.arcs[3].maxSegments = 1u;
    infeasibleFive.arcs[4].minSegments = infeasibleFive.arcs[4].maxSegments = 2u;
    qw::SubdivisionOptions defaultOptions{};
    CHECK(QuadWildExpectSubdivisionFailure(infeasibleFive, defaultOptions, {},
          "Fixed five-side [1,1,1,1,2] must be infeasible when each fan sector has a positive integer width") == 0,
          "Infeasible fixed 5-fan must preserve output");

    auto inconsistentFour = QuadWildFixedPatchProblem(
        {2u, 3u, 4u, 3u},
        {{{0u, false}}, {{1u, false}}, {{2u, false}}, {{3u, false}}});
    CHECK(QuadWildExpectSubdivisionFailure(inconsistentFour, defaultOptions, {},
          "Opposite logical sides of a regular four-sided patch must have equal counts") == 0,
          "Four-sided opposite-count inconsistency must preserve output");

    auto budgetProblem = QuadWildFixedPatchProblem(
        {4u, 2u, 4u, 2u},
        {{{0u, false}}, {{1u, false}}, {{2u, false}}, {{3u, false}}});
    qw::SubdivisionOptions tooSmall{};
    tooSmall.maxArcSegments = 3u;
    CHECK(QuadWildExpectSubdivisionFailure(budgetProblem, tooSmall, {},
          "Arc-segment budget below a fixed required count must fail atomically") == 0,
          "Subdivision budget failure must preserve output");
    qw::SubdivisionOptions tooFewVariables{};
    tooFewVariables.maxVariables = 3u;
    CHECK(QuadWildExpectSubdivisionFailure(budgetProblem, tooFewVariables, {},
          "Four canonical arcs must reject a variable budget of three without publishing") == 0,
          "Subdivision maxVariables budget failure must preserve output");
    qw::SubdivisionOptions tooFewRows{};
    tooFewRows.maxRows = 13u; // Eight deviation rows plus six patch rows need 14.
    CHECK(QuadWildExpectSubdivisionFailure(budgetProblem, tooFewRows, {},
          "A row budget must bound constraints independently of integer columns") == 0,
          "Subdivision row-budget failure must preserve output");
    qw::SubdivisionOptions tooFewEntries{};
    tooFewEntries.maxNonzeros = 23u; // 16 deviation entries plus eight side entries.
    CHECK(QuadWildExpectSubdivisionFailure(budgetProblem, tooFewEntries, {},
          "Matrix-entry budget must reject before allocating the sparse model") == 0,
          "Subdivision matrix-budget failure must preserve output");
    auto reusedPatches = budgetProblem;
    reusedPatches.patches.resize(20u, budgetProblem.patches[0]);
    qw::SubdivisionOptions reusedBudget{};
    reusedBudget.maxRows = 100u;
    CHECK(QuadWildExpectSubdivisionFailure(reusedPatches, reusedBudget, {},
          "Reusing four canonical arcs cannot evade the independent patch-row budget") == 0,
          "Repeated-patch row-budget failure must preserve output");
    qw::SubdivisionOptions exactBudget{};
    exactBudget.maxVariables = 8u;
    exactBudget.maxRows = 14u;
    exactBudget.maxNonzeros = 24u;
    qw::SubdivisionResult exactBudgetResult{};
    CHECK(qw::SolveSubdivisions(budgetProblem, exactBudget, exactBudgetResult, error),
          "A model fitting its exact column, row and entry budgets must still solve");

    auto invalidProblem = budgetProblem;
    invalidProblem.targetEdgeLength = 0.0;
    CHECK(QuadWildExpectSubdivisionFailure(invalidProblem, defaultOptions, {},
          "A nonpositive subdivision target length must reject without publishing") == 0,
          "Invalid subdivision input must preserve output");
    auto zeroLengthArc = budgetProblem;
    zeroLengthArc.arcs[0].length = 0.0;
    CHECK(QuadWildExpectSubdivisionFailure(zeroLengthArc, defaultOptions, {},
          "A canonical arc with zero geometric length must reject without publishing") == 0,
          "Zero-length arc input must preserve output");
    const OptimizeCancelFn cancelled = [] { return true; };
    CHECK(QuadWildExpectSubdivisionFailure(budgetProblem, defaultOptions, cancelled,
          "Subdivision cancellation must return false without publishing a partial result") == 0,
          "Cancelled subdivision must preserve output");
    std::cout << "[PASS] QuadWild global subdivision enforces shared arcs, logical sides and physical fan formulas\n";
    return 0;
}

int TestQuadWildCoreRegressions() {
    if (TestQuadWildTopologyRegressions() != 0) return 1;
    if (TestQuadWildFieldRegressions() != 0) return 1;
    if (TestQuadWildTemplateRegressions() != 0) return 1;
    if (TestQuadWildSubdivisionRegressions() != 0) return 1;
    return 0;
}
