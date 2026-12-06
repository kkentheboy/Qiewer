Vertex SourceProvenanceVertex(
    const DirectX::XMFLOAT3& position,
    const DirectX::XMFLOAT2& uv0,
    const DirectX::XMFLOAT2& uv1,
    const DirectX::XMFLOAT3& normal = {0.0f, 0.0f, 1.0f}) {
    Vertex vertex{};
    vertex.position = position;
    vertex.normal = normal;
    vertex.uv0 = uv0;
    vertex.uv1 = uv1;
    return vertex;
}

ModelData MakeSourceProvenanceReorderedSeamModel() {
    ModelData model{};
    model.sourcePath = L"source_provenance_reordered_seam.obj";
    model.formatLabel = L"OBJ";
    model.vertices = {
        SourceProvenanceVertex({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f}, {0.10f, 0.20f}),
        SourceProvenanceVertex({1.0f, 0.0f, 0.0f}, {1.0f, 0.0f}, {0.30f, 0.40f}),
        SourceProvenanceVertex({1.0f, 1.0f, 0.0f}, {1.0f, 1.0f}, {0.50f, 0.60f}),
        SourceProvenanceVertex({0.0f, 0.0f, 0.0f}, {0.17f, 0.31f}, {0.73f, 0.21f}),
        SourceProvenanceVertex({1.0f, 1.0f, 0.0f}, {0.69f, 0.83f}, {0.91f, 0.12f}),
        SourceProvenanceVertex({0.0f, 1.0f, 0.0f}, {0.0f, 1.0f}, {0.62f, 0.94f}),
    };
    model.indices = {0u, 1u, 2u, 3u, 4u, 5u};
    model.materials.resize(2u);
    // The source face order is A, B, while submesh traversal emits B, A.
    model.submeshes = {{3u, 3u, 1u, {}}, {0u, 3u, 0u, {}}};
    model.boundsMin = {0.0f, 0.0f, 0.0f};
    model.boundsMax = {1.0f, 1.0f, 0.0f};
    return model;
}

bool SourceProvenanceNear(double a, double b, double tolerance) {
    return std::isfinite(a) && std::isfinite(b) && std::abs(a - b) <= tolerance;
}

bool SourceProvenanceCornerMatchesInput(
    const ModelData& original,
    const detail::WorkingMesh& mesh,
    std::size_t tri,
    std::size_t corner,
    double tolerance = 1.0e-6) {
    if (!mesh.sourceSnapshot || tri >= mesh.sourceCorners.size() || corner >= 3u) return false;
    const auto& ref = mesh.sourceCorners[tri][corner];
    if (ref.state != detail::SourceRefState::Source) return false;
    const std::size_t sourceBase = static_cast<std::size_t>(ref.sourceFaceId) * 3u;
    if (sourceBase + 2u >= original.indices.size()) return false;
    const std::uint32_t outputVertex = mesh.indices[tri * 3u + corner];
    if (outputVertex >= mesh.positions.size()) return false;

    double weightSum = 0.0;
    double x = 0.0, y = 0.0, z = 0.0;
    for (std::size_t k = 0u; k < 3u; ++k) {
        const double weight = ref.bary[k];
        if (!std::isfinite(weight) || weight < -1.0e-8 || weight > 1.0 + 1.0e-8) return false;
        const std::uint32_t sourceVertex = original.indices[sourceBase + k];
        if (sourceVertex >= original.vertices.size()) return false;
        weightSum += weight;
        x += weight * original.vertices[sourceVertex].position.x;
        y += weight * original.vertices[sourceVertex].position.y;
        z += weight * original.vertices[sourceVertex].position.z;
    }
    if (!SourceProvenanceNear(weightSum, 1.0, 1.0e-8)) return false;
    const auto& position = mesh.positions[outputVertex];
    return SourceProvenanceNear(x, position.x, tolerance) &&
           SourceProvenanceNear(y, position.y, tolerance) &&
           SourceProvenanceNear(z, position.z, tolerance);
}

bool SourceProvenanceAllSourceCornersMatchInput(
    const ModelData& original,
    const detail::WorkingMesh& mesh) {
    if (!mesh.sourceSnapshot || mesh.sourceCorners.size() != mesh.indices.size() / 3u) return false;
    for (std::size_t tri = 0u; tri < mesh.sourceCorners.size(); ++tri) {
        const auto faceId = mesh.sourceCorners[tri][0].sourceFaceId;
        for (std::size_t corner = 0u; corner < 3u; ++corner) {
            if (mesh.sourceCorners[tri][corner].sourceFaceId != faceId ||
                !SourceProvenanceCornerMatchesInput(original, mesh, tri, corner)) return false;
        }
    }
    return true;
}

int SourceProvenanceExpectBuildFailure(const ModelData& malformed) {
    detail::WorkingMesh output{};
    output.positions = {{19.0f, 23.0f, 29.0f}};
    output.normals = {{31.0f, 37.0f, 41.0f}};
    output.uvs = {{0.2f, 0.7f}};
    output.indices = {0u, 0u, 0u};
    output.triMaterials = {43u};
    output.vertexLocks = {1u};
    output.hasValidUvs = true;
    output.sourceCorners.resize(1u);
    const auto snapshot = std::make_shared<detail::SourceSurfaceSnapshot>();
    output.sourceSnapshot = snapshot;
    std::wstring error;
    CHECK(!detail::BuildSourceTrackedWorkingMesh(malformed, output, error),
          "Malformed source input must be rejected by the strict tracked builder");
    CHECK(!error.empty(), "Strict tracked builder must explain malformed source input");
    CHECK(output.positions.size() == 1u && output.positions[0].x == 19.0f &&
          output.positions[0].y == 23.0f && output.positions[0].z == 29.0f &&
          output.normals.size() == 1u && output.normals[0].x == 31.0f &&
          output.uvs.size() == 1u && output.uvs[0].y == 0.7f &&
          output.indices == std::vector<std::uint32_t>({0u, 0u, 0u}) &&
          output.triMaterials == std::vector<std::uint32_t>({43u}) &&
          output.vertexLocks == std::vector<std::uint8_t>({1u}) &&
          output.hasValidUvs && output.sourceSnapshot == snapshot && output.sourceCorners.size() == 1u,
          "Failed tracked build must leave the caller's WorkingMesh unchanged");
    return 0;
}

int TestSourceProvenanceBuilderAndSubmeshOrder() {
    ModelData source = MakeSourceProvenanceReorderedSeamModel();
    const ModelData original = source;
    detail::WorkingMesh mesh{};
    std::wstring error;
    CHECK(detail::BuildSourceTrackedWorkingMesh(source, mesh, error),
          "Strict tracked builder must accept complete reordered submeshes");
    CHECK(mesh.sourceSnapshot && mesh.sourceCorners.size() == 2u,
          "Tracked builder must publish the immutable source snapshot and one corner triplet per face");
    CHECK(mesh.indices == std::vector<std::uint32_t>({3u, 4u, 5u, 0u, 1u, 2u}),
          "Working faces must retain submesh traversal order");
    CHECK(mesh.triMaterials == std::vector<std::uint32_t>({1u, 0u}),
          "Working material assignment must follow the reordered submeshes");
    CHECK(mesh.sourceSnapshot->vertices.size() == original.vertices.size() &&
          mesh.sourceSnapshot->indices == original.indices &&
          mesh.sourceSnapshot->triMaterials == std::vector<std::uint32_t>({0u, 1u}),
          "Source snapshot must preserve raw source face order and source material ownership");
    for (std::size_t i = 0u; i < original.vertices.size(); ++i) {
        const auto& before = original.vertices[i];
        const auto& saved = mesh.sourceSnapshot->vertices[i];
        CHECK(saved.position.x == before.position.x && saved.position.y == before.position.y &&
              saved.position.z == before.position.z && saved.uv0.x == before.uv0.x &&
              saved.uv0.y == before.uv0.y && saved.uv1.x == before.uv1.x &&
              saved.uv1.y == before.uv1.y,
              "Source snapshot must retain original position, UV0, and UV1 values");
    }

    CHECK(mesh.sourceCorners[0][0].sourceFaceId == 1u &&
          mesh.sourceCorners[1][0].sourceFaceId == 0u,
          "Per-corner source face IDs must survive source submesh reordering");
    CHECK(SourceProvenanceAllSourceCornersMatchInput(original, mesh),
          "Initial source barycentrics must independently reconstruct the input corner positions");
    CHECK(detail::ValidateSourceCorrespondence(mesh, error),
          "Tracked builder output must satisfy the P1 source correspondence contract");

    // The duplicated diagonal positions retain distinct UV0/UV1 and material owners.
    CHECK(mesh.uvs[mesh.indices[0]].x != mesh.uvs[mesh.indices[3]].x ||
          mesh.uvs[mesh.indices[0]].y != mesh.uvs[mesh.indices[3]].y,
          "UV0 seam corners must not be averaged during source tracking");
    const auto& sourceFaceOne = mesh.sourceSnapshot->triMaterials[1u];
    CHECK(sourceFaceOne == mesh.triMaterials[0] && mesh.triMaterials[1] == 0u,
          "Per-triangle source references must retain material identity across a seam");
    for (std::size_t tri = 0u; tri < mesh.sourceCorners.size(); ++tri) {
        const std::uint32_t sourceFace = mesh.sourceCorners[tri][0].sourceFaceId;
        for (std::size_t corner = 0u; corner < 3u; ++corner) {
            const auto& ref = mesh.sourceCorners[tri][corner];
            CHECK(ref.state == detail::SourceRefState::Source && ref.sourceFaceId == sourceFace,
                  "Every corner of an original working face must reference the same source face");
            const std::size_t srcBase = static_cast<std::size_t>(sourceFace) * 3u;
            double uv1x = 0.0, uv1y = 0.0;
            for (std::size_t k = 0u; k < 3u; ++k) {
                const auto& uv1 = original.vertices[original.indices[srcBase + k]].uv1;
                uv1x += ref.bary[k] * uv1.x;
                uv1y += ref.bary[k] * uv1.y;
            }
            const std::uint32_t outputVertex = mesh.indices[tri * 3u + corner];
            const auto& expectedUv0 = original.vertices[original.indices[srcBase + corner]].uv0;
            CHECK(mesh.uvs[outputVertex].x == expectedUv0.x && mesh.uvs[outputVertex].y == expectedUv0.y,
                  "Working UV0 corners must remain attached to their source corner");
            const std::uint32_t sourceVertex = original.indices[srcBase + corner];
            CHECK(SourceProvenanceNear(uv1x, original.vertices[sourceVertex].uv1.x, 1.0e-8) &&
                  SourceProvenanceNear(uv1y, original.vertices[sourceVertex].uv1.y, 1.0e-8),
                  "Per-corner source references must recover UV1 without averaging a seam");
        }
    }

    const auto savedPosition = mesh.sourceSnapshot->vertices[0].position;
    const auto savedUv1 = mesh.sourceSnapshot->vertices[0].uv1;
    source.vertices[0].position = {71.0f, 73.0f, 79.0f};
    source.vertices[0].uv1 = {0.91f, 0.93f};
    CHECK(mesh.sourceSnapshot->vertices[0].position.x == savedPosition.x &&
          mesh.sourceSnapshot->vertices[0].position.y == savedPosition.y &&
          mesh.sourceSnapshot->vertices[0].position.z == savedPosition.z &&
          mesh.sourceSnapshot->vertices[0].uv1.x == savedUv1.x &&
          mesh.sourceSnapshot->vertices[0].uv1.y == savedUv1.y,
          "The source snapshot must be independent of later ModelData mutation");

    ModelData defaultMaterial = original;
    defaultMaterial.submeshes.clear();
    detail::WorkingMesh defaultMaterialMesh{};
    CHECK(detail::BuildSourceTrackedWorkingMesh(defaultMaterial, defaultMaterialMesh, error),
          "Tracked builder must accept a source without submeshes");
    CHECK(defaultMaterialMesh.triMaterials == std::vector<std::uint32_t>({0u, 0u}),
          "A source without submeshes must use default material zero");

    std::cout << "[PASS] Source tracking preserves raw face order, UV0/UV1 seams, and material identity\n";
    return 0;
}

int TestSourceProvenanceCleanupAndSymmetry() {
    ModelData source{};
    source.sourcePath = L"source_provenance_winding.obj";
    source.vertices = {
        SourceProvenanceVertex({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f}, {0.0f, 0.0f}),
        SourceProvenanceVertex({1.0f, 0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 0.0f}),
        SourceProvenanceVertex({1.0f, 1.0f, 0.0f}, {1.0f, 1.0f}, {1.0f, 1.0f}),
        SourceProvenanceVertex({0.0f, 1.0f, 0.0f}, {0.0f, 1.0f}, {0.0f, 1.0f}),
        SourceProvenanceVertex({2.0f, 0.0f, 0.0f}, {2.0f, 0.0f}, {2.0f, 0.0f}),
        SourceProvenanceVertex({2.0f, 0.0f, 0.0f}, {2.0f, 0.0f}, {2.0f, 0.0f}),
    };
    source.indices = {0u, 1u, 2u, 0u, 3u, 2u, 4u, 4u, 5u};
    source.materials.resize(8u);
    source.submeshes = {{0u, 9u, 7u, {}}};
    const ModelData original = source;

    detail::WorkingMesh cleaned{};
    std::wstring error;
    CHECK(detail::BuildSourceTrackedWorkingMesh(source, cleaned, error),
          "Tracked builder must accept the winding/deletion fixture");
    ModelOptimizeOptions options{};
    options.weldVertices = false;
    options.cleanDegenerate = true;
    options.removeTinyIslands = false;
    options.unifyNormals = true;
    options.fillSmallHoles = false;
    options.taubinSmooth = false;
    detail::CleanupResult stats{};
    detail::CleanupWorkingMesh(cleaned, options, false, stats);
    CHECK(stats.removedDegenerateTriangles == 1u && cleaned.indices.size() == 6u &&
          cleaned.sourceCorners.size() == 2u,
          "Degenerate-face deletion must filter indices and source-corner sidecars together");
    CHECK(SourceProvenanceAllSourceCornersMatchInput(original, cleaned),
          "Winding repair and compaction must preserve each corner's original barycentric geometry");
    CHECK(detail::ValidateSourceCorrespondence(cleaned, error),
          "Deleted and rewound source triangles must remain valid P1 subtriangles");
    for (std::size_t tri = 0u; tri < cleaned.sourceCorners.size(); ++tri) {
        const std::uint32_t a = cleaned.indices[tri * 3u + 0u];
        const std::uint32_t b = cleaned.indices[tri * 3u + 1u];
        const std::uint32_t c = cleaned.indices[tri * 3u + 2u];
        const auto& pa = cleaned.positions[a];
        const auto& pb = cleaned.positions[b];
        const auto& pc = cleaned.positions[c];
        const double signedZ = (static_cast<double>(pb.x) - pa.x) * (static_cast<double>(pc.y) - pa.y) -
                               (static_cast<double>(pb.y) - pa.y) * (static_cast<double>(pc.x) - pa.x);
        CHECK(signedZ > 0.0, "UnifyWinding must repair the reversed source triangle");
    }

    ModelData sliceSource{};
    sliceSource.sourcePath = L"source_provenance_symmetry_slice.obj";
    sliceSource.vertices = {
        SourceProvenanceVertex({-1.0f, 0.0f, 0.0f}, {0.0f, 0.0f}, {0.1f, 0.2f}),
        SourceProvenanceVertex({1.0f, 0.0f, 0.0f}, {1.0f, 0.0f}, {0.3f, 0.4f}),
        SourceProvenanceVertex({1.0f, 1.0f, 0.0f}, {1.0f, 1.0f}, {0.5f, 0.6f}),
    };
    sliceSource.indices = {0u, 1u, 2u};
    sliceSource.submeshes = {{0u, 3u, 0u, {}}};
    const ModelData originalSlice = sliceSource;
    detail::WorkingMesh sliced{};
    CHECK(detail::BuildSourceTrackedWorkingMesh(sliceSource, sliced, error),
          "Tracked builder must accept the symmetry slice fixture");
    float planeCoord = 123.0f;
    CHECK(detail::SliceMeshForSymmetry(sliced, OptimizeSymmetryAxis::X,
                                       OptimizeSymmetryCenter::WorldOrigin, planeCoord),
          "Symmetry slice must keep the source triangle's positive half");
    CHECK(planeCoord == 0.0f && sliced.indices.size() == 6u && sliced.sourceCorners.size() == 2u,
          "Clipping one source triangle across the plane must create two tracked subtriangles");
    CHECK(SourceProvenanceAllSourceCornersMatchInput(originalSlice, sliced),
          "Slice-created points must reconstruct from the original source triangle barycentrics");
    CHECK(detail::ValidateSourceCorrespondence(sliced, error),
          "Clipped source triangles must satisfy P1 correspondence validation");

    bool foundFirstCut = false;
    bool foundSecondCut = false;
    for (std::size_t tri = 0u; tri < sliced.sourceCorners.size(); ++tri) {
        for (std::size_t corner = 0u; corner < 3u; ++corner) {
            const auto& point = sliced.positions[sliced.indices[tri * 3u + corner]];
            const auto& ref = sliced.sourceCorners[tri][corner];
            if (std::abs(point.x) <= 1.0e-7f && std::abs(point.y) <= 1.0e-7f) {
                foundFirstCut = SourceProvenanceNear(ref.bary[0], 0.5, 1.0e-8) &&
                                SourceProvenanceNear(ref.bary[1], 0.5, 1.0e-8) &&
                                SourceProvenanceNear(ref.bary[2], 0.0, 1.0e-8);
            }
            if (std::abs(point.x) <= 1.0e-7f && std::abs(point.y - 0.5f) <= 1.0e-7f) {
                foundSecondCut = SourceProvenanceNear(ref.bary[0], 0.5, 1.0e-8) &&
                                 SourceProvenanceNear(ref.bary[1], 0.0, 1.0e-8) &&
                                 SourceProvenanceNear(ref.bary[2], 0.5, 1.0e-8);
            }
        }
    }
    CHECK(foundFirstCut && foundSecondCut,
          "New symmetry cut vertices must carry the exact original-edge interpolation weights");

    ModelData sharedEdgeSource{};
    sharedEdgeSource.sourcePath = L"source_provenance_shared_cut_edge.obj";
    sharedEdgeSource.vertices = {
        SourceProvenanceVertex({-1.0f, 0.0f, 0.0f}, {0.0f, 0.0f}, {0.1f, 0.1f}),
        SourceProvenanceVertex({1.0f, 0.0f, 0.0f}, {1.0f, 0.0f}, {0.2f, 0.2f}),
        SourceProvenanceVertex({-1.0f, 1.0f, 0.0f}, {0.0f, 1.0f}, {0.3f, 0.3f}),
        SourceProvenanceVertex({1.0f, 1.0f, 0.0f}, {1.0f, 1.0f}, {0.4f, 0.4f}),
    };
    sharedEdgeSource.indices = {0u, 1u, 2u, 1u, 3u, 2u};
    sharedEdgeSource.materials.resize(2u);
    sharedEdgeSource.submeshes = {{0u, 3u, 0u, {}}, {3u, 3u, 1u, {}}};
    const ModelData originalSharedEdge = sharedEdgeSource;
    detail::WorkingMesh sharedEdge{};
    CHECK(detail::BuildSourceTrackedWorkingMesh(sharedEdgeSource, sharedEdge, error),
          "Tracked builder must accept adjacent source triangles sharing a cut edge");
    float sharedPlane = 0.0f;
    CHECK(detail::SliceMeshForSymmetry(sharedEdge, OptimizeSymmetryAxis::X,
                                       OptimizeSymmetryCenter::WorldOrigin, sharedPlane),
          "Shared-edge source triangles must produce a positive-half slice");
    CHECK(sharedEdge.sourceCorners.size() == 3u &&
          SourceProvenanceAllSourceCornersMatchInput(originalSharedEdge, sharedEdge),
          "Both adjacent source faces must retain independent barycentric maps after slicing");
    CHECK(detail::ValidateSourceCorrespondence(sharedEdge, error),
          "Shared-edge clipped triangles must satisfy the strict per-source-face validator");
    std::uint32_t sharedCutVertex = std::numeric_limits<std::uint32_t>::max();
    bool sourceFaceZeroUsesCut = false;
    bool sourceFaceOneUsesCut = false;
    for (std::size_t tri = 0u; tri < sharedEdge.sourceCorners.size(); ++tri) {
        const std::uint32_t sourceFace = sharedEdge.sourceCorners[tri][0].sourceFaceId;
        for (std::size_t corner = 0u; corner < 3u; ++corner) {
            const std::uint32_t vertex = sharedEdge.indices[tri * 3u + corner];
            const auto& position = sharedEdge.positions[vertex];
            if (std::abs(position.x) > 1.0e-7f || std::abs(position.y - 0.5f) > 1.0e-7f) continue;
            if (sharedCutVertex == std::numeric_limits<std::uint32_t>::max()) {
                sharedCutVertex = vertex;
            } else {
                CHECK(sharedCutVertex == vertex,
                      "Adjacent source triangles must reuse one canonical cut vertex ID on their shared edge");
            }
            sourceFaceZeroUsesCut = sourceFaceZeroUsesCut || sourceFace == 0u;
            sourceFaceOneUsesCut = sourceFaceOneUsesCut || sourceFace == 1u;
        }
    }
    CHECK(sharedCutVertex != std::numeric_limits<std::uint32_t>::max() &&
          sourceFaceZeroUsesCut && sourceFaceOneUsesCut,
          "A shared cut vertex must keep each adjacent source triangle's own face ID");

    ModelData nearPlaneSource{};
    nearPlaneSource.sourcePath = L"source_provenance_near_plane_vertex.obj";
    nearPlaneSource.vertices = {
        SourceProvenanceVertex({1.0e-7f, 0.0f, 0.0f}, {0.0f, 0.0f}, {0.1f, 0.2f}),
        SourceProvenanceVertex({1.0f, 0.5f, 0.0f}, {1.0f, 0.5f}, {0.3f, 0.4f}),
        SourceProvenanceVertex({-1.0f, 0.5f, 0.0f}, {0.0f, 1.0f}, {0.5f, 0.6f}),
    };
    nearPlaneSource.indices = {0u, 1u, 2u};
    nearPlaneSource.submeshes = {{0u, 3u, 0u, {}}};
    const ModelData originalNearPlane = nearPlaneSource;
    detail::WorkingMesh nearPlane{};
    CHECK(detail::BuildSourceTrackedWorkingMesh(nearPlaneSource, nearPlane, error),
          "Tracked builder must accept a source vertex close to, but off, the symmetry plane");
    float nearPlaneCoord = 0.0f;
    CHECK(detail::SliceMeshForSymmetry(nearPlane, OptimizeSymmetryAxis::X,
                                       OptimizeSymmetryCenter::WorldOrigin, nearPlaneCoord),
          "Near-plane source triangle must slice successfully");
    CHECK(detail::ValidateSourceCorrespondence(nearPlane, error),
          "A near-plane source vertex must not be snapped while retaining a source claim");
    bool preservedNearVertex = false;
    for (std::size_t tri = 0u; tri < nearPlane.sourceCorners.size(); ++tri) {
        for (std::size_t corner = 0u; corner < 3u; ++corner) {
            const std::uint32_t vertex = nearPlane.indices[tri * 3u + corner];
            const auto& position = nearPlane.positions[vertex];
            const auto& ref = nearPlane.sourceCorners[tri][corner];
            if (std::abs(position.x - 1.0e-7f) <= 1.0e-12f &&
                std::abs(position.y) <= 1.0e-12f &&
                SourceProvenanceNear(ref.bary[0], 1.0, 1.0e-12) &&
                SourceProvenanceNear(ref.bary[1], 0.0, 1.0e-12) &&
                SourceProvenanceNear(ref.bary[2], 0.0, 1.0e-12)) {
                preservedNearVertex = true;
            }
        }
    }
    CHECK(preservedNearVertex && SourceProvenanceAllSourceCornersMatchInput(originalNearPlane, nearPlane),
          "A source vertex 1e-7 from the plane must retain its original position and unit barycentric weight");

    detail::MirrorAndWeldSymmetryMesh(sliced, OptimizeSymmetryAxis::X, planeCoord);
    CHECK(sliced.sourceCorners.size() == sliced.indices.size() / 3u &&
          sliced.sourceCorners.size() == 4u,
          "Mirroring must append one sidecar triplet for every mirrored triangle");
    CHECK(!detail::ValidateSourceCorrespondence(sliced, error) && !error.empty(),
          "Strict source validation must reject mirrored triangles without original-sheet correspondence");
    std::size_t sourceHalfTriangles = 0u;
    std::size_t mirroredTriangles = 0u;
    for (std::size_t tri = 0u; tri < sliced.sourceCorners.size(); ++tri) {
        const auto& ia = sliced.indices[tri * 3u + 0u];
        const auto& ib = sliced.indices[tri * 3u + 1u];
        const auto& ic = sliced.indices[tri * 3u + 2u];
        const double centerX = (static_cast<double>(sliced.positions[ia].x) +
                                sliced.positions[ib].x + sliced.positions[ic].x) / 3.0;
        const auto expectedState = centerX < 0.0 ? detail::SourceRefState::Unmapped
                                                 : detail::SourceRefState::Source;
        for (std::size_t corner = 0u; corner < 3u; ++corner) {
            const auto& ref = sliced.sourceCorners[tri][corner];
            CHECK(ref.state == expectedState,
                  "Mirrored output must not claim fabricated original-source correspondence");
            if (expectedState == detail::SourceRefState::Source) {
                CHECK(SourceProvenanceCornerMatchesInput(originalSlice, sliced, tri, corner),
                      "Unmirrored source-side triangles must retain their original map");
                ++sourceHalfTriangles;
            } else {
                CHECK(ref.sourceFaceId == std::numeric_limits<std::uint32_t>::max(),
                      "Mirrored sidecars must not invent a source face ID");
                ++mirroredTriangles;
            }
        }
    }
    CHECK(sourceHalfTriangles == 6u && mirroredTriangles == 6u,
          "Both symmetry halves must retain separate per-corner provenance states");
    std::cout << "[PASS] Cleanup, winding repair, and symmetry slicing preserve source barycentrics\n";
    return 0;
}

ModelData MakeSourceProvenanceSmallHoleModel() {
    ModelData model{};
    model.sourcePath = L"source_provenance_small_hole.obj";
    model.vertices = {
        SourceProvenanceVertex({-1.0f, -1.0f, 0.0f}, {-1.0f, -1.0f}, {-1.0f, -1.0f}),
        SourceProvenanceVertex({1.0f, -1.0f, 0.0f}, {1.0f, -1.0f}, {1.0f, -1.0f}),
        SourceProvenanceVertex({1.0f, 1.0f, 0.0f}, {1.0f, 1.0f}, {1.0f, 1.0f}),
        SourceProvenanceVertex({-1.0f, 1.0f, 0.0f}, {-1.0f, 1.0f}, {-1.0f, 1.0f}),
        SourceProvenanceVertex({-0.05f, -0.05f, 0.0f}, {-0.05f, -0.05f}, {-0.05f, -0.05f}),
        SourceProvenanceVertex({0.05f, -0.05f, 0.0f}, {0.05f, -0.05f}, {0.05f, -0.05f}),
        SourceProvenanceVertex({0.05f, 0.05f, 0.0f}, {0.05f, 0.05f}, {0.05f, 0.05f}),
        SourceProvenanceVertex({-0.05f, 0.05f, 0.0f}, {-0.05f, 0.05f}, {-0.05f, 0.05f}),
    };
    for (std::uint32_t i = 0u; i < 4u; ++i) {
        const std::uint32_t next = (i + 1u) % 4u;
        model.indices.insert(model.indices.end(), {i, next, 4u + next, i, 4u + next, 4u + i});
    }
    model.submeshes = {{0u, static_cast<std::uint32_t>(model.indices.size()), 0u, {}}};
    return model;
}

ModelData MakeSourceProvenanceTetrahedron() {
    ModelData model{};
    model.sourcePath = L"source_provenance_smooth_tetra.obj";
    model.vertices = {
        SourceProvenanceVertex({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f}, {0.0f, 0.0f}),
        SourceProvenanceVertex({1.0f, 0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 0.0f}),
        SourceProvenanceVertex({0.0f, 1.0f, 0.0f}, {0.0f, 1.0f}, {0.0f, 1.0f}),
        SourceProvenanceVertex({0.0f, 0.0f, 2.0f}, {0.5f, 0.5f}, {0.5f, 0.5f}),
    };
    model.indices = {0u, 2u, 1u, 0u, 1u, 3u, 1u, 2u, 3u, 2u, 0u, 3u};
    model.submeshes = {{0u, static_cast<std::uint32_t>(model.indices.size()), 0u, {}}};
    return model;
}

int TestSourceProvenanceSyntheticOperations() {
    ModelData holeSource = MakeSourceProvenanceSmallHoleModel();
    const ModelData originalHoleSource = holeSource;
    detail::WorkingMesh hole{};
    std::wstring error;
    CHECK(detail::BuildSourceTrackedWorkingMesh(holeSource, hole, error),
          "Tracked builder must accept the small-hole source");
    ModelOptimizeOptions fillOptions{};
    fillOptions.weldVertices = false;
    fillOptions.cleanDegenerate = false;
    fillOptions.removeTinyIslands = false;
    fillOptions.unifyNormals = false;
    fillOptions.fillSmallHoles = true;
    fillOptions.enableRetopo = true;
    fillOptions.preserveBorders = true;
    fillOptions.taubinSmooth = false;
    detail::CleanupResult fillStats{};
    detail::CleanupWorkingMesh(hole, fillOptions, false, fillStats);
    CHECK(fillStats.filledHoleTriangles == 2u && hole.sourceCorners.size() == 10u,
          "Filling a small boundary loop must append synthetic triangle sidecars");
    CHECK(!detail::ValidateSourceCorrespondence(hole, error) && !error.empty(),
          "Strict source validation must reject a mesh containing synthetic hole-fill faces");
    for (std::size_t tri = 0u; tri < hole.sourceCorners.size(); ++tri) {
        for (std::size_t corner = 0u; corner < 3u; ++corner) {
            const auto& ref = hole.sourceCorners[tri][corner];
            if (tri < originalHoleSource.indices.size() / 3u) {
                CHECK(ref.state == detail::SourceRefState::Source &&
                      SourceProvenanceCornerMatchesInput(originalHoleSource, hole, tri, corner),
                      "Original annulus triangles must retain their source mappings after hole fill");
            } else {
                CHECK(ref.state == detail::SourceRefState::Synthetic &&
                      ref.sourceFaceId == std::numeric_limits<std::uint32_t>::max(),
                      "Hole-fill faces must be marked synthetic without a fabricated source ID");
            }
        }
    }

    ModelData smoothSource = MakeSourceProvenanceTetrahedron();
    detail::WorkingMesh smooth{};
    CHECK(detail::BuildSourceTrackedWorkingMesh(smoothSource, smooth, error),
          "Tracked builder must accept the closed smoothing source");
    const auto originalPositions = smooth.positions;
    ModelOptimizeOptions smoothOptions{};
    smoothOptions.weldVertices = false;
    smoothOptions.cleanDegenerate = false;
    smoothOptions.removeTinyIslands = false;
    smoothOptions.unifyNormals = false;
    smoothOptions.fillSmallHoles = false;
    smoothOptions.taubinSmooth = true;
    smoothOptions.taubinIterations = 1u;
    detail::CleanupResult smoothStats{};
    detail::CleanupWorkingMesh(smooth, smoothOptions, false, smoothStats);
    bool moved = false;
    for (std::size_t i = 0u; i < smooth.positions.size(); ++i) {
        const auto& before = originalPositions[i];
        const auto& after = smooth.positions[i];
        moved = moved || std::abs(before.x - after.x) > 1.0e-5f ||
                          std::abs(before.y - after.y) > 1.0e-5f ||
                          std::abs(before.z - after.z) > 1.0e-5f;
    }
    CHECK(moved, "Taubin fixture must actually move source vertices");
    CHECK(smooth.sourceCorners.size() == smooth.indices.size() / 3u,
          "Smoothing must retain the per-triangle sidecar shape");
    CHECK(!detail::ValidateSourceCorrespondence(smooth, error) && !error.empty(),
          "Strict source validation must reject positions changed by smoothing");
    for (const auto& tri : smooth.sourceCorners) {
        for (const auto& ref : tri) {
            CHECK(ref.state == detail::SourceRefState::Unmapped &&
                  ref.sourceFaceId == std::numeric_limits<std::uint32_t>::max(),
                  "Moved smoothed corners must not retain a fabricated source correspondence");
        }
    }
    std::cout << "[PASS] Hole fill and smoothing use synthetic/unmapped provenance states\n";
    return 0;
}

ModelData MakeSourceProvenanceThinWallModel() {
    ModelData model{};
    model.sourcePath = L"source_provenance_thin_wall.obj";
    constexpr float kHalfGap = 1.0e-6f;
    model.vertices = {
        SourceProvenanceVertex({0.0f, 0.0f, -kHalfGap}, {0.0f, 0.0f}, {0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}),
        SourceProvenanceVertex({1.0f, 0.0f, -kHalfGap}, {1.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}),
        SourceProvenanceVertex({0.0f, 1.0f, -kHalfGap}, {0.0f, 1.0f}, {0.0f, 1.0f}, {0.0f, 0.0f, 1.0f}),
        SourceProvenanceVertex({0.0f, 0.0f, kHalfGap}, {0.0f, 0.0f}, {0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}),
        SourceProvenanceVertex({1.0f, 0.0f, kHalfGap}, {1.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 0.0f, -1.0f}),
        SourceProvenanceVertex({0.0f, 1.0f, kHalfGap}, {0.0f, 1.0f}, {0.0f, 1.0f}, {0.0f, 0.0f, -1.0f}),
    };
    model.indices = {0u, 1u, 2u, 3u, 5u, 4u};
    model.materials.resize(2u);
    model.submeshes = {{0u, 3u, 0u, {}}, {3u, 3u, 1u, {}}};
    return model;
}

bool SourceProvenanceSamePositions(
    const std::vector<DirectX::XMFLOAT3>& a,
    const std::vector<DirectX::XMFLOAT3>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0u; i < a.size(); ++i) {
        if (a[i].x != b[i].x || a[i].y != b[i].y || a[i].z != b[i].z) return false;
    }
    return true;
}

int TestSourceProvenanceValidationThinWallAndLegacyPath() {
    ModelData seam = MakeSourceProvenanceReorderedSeamModel();
    detail::WorkingMesh valid{};
    std::wstring error;
    CHECK(detail::BuildSourceTrackedWorkingMesh(seam, valid, error),
          "Tracked builder must accept a valid source sidecar fixture");

    detail::WorkingMesh nanBary = valid;
    nanBary.sourceCorners[0][0].bary[0] = std::numeric_limits<double>::quiet_NaN();
    CHECK(!detail::ValidateSourceCorrespondence(nanBary, error) && !error.empty(),
          "Correspondence validation must reject non-finite barycentric weights");

    detail::WorkingMesh mixedFaces = valid;
    // The first emitted face is source face 1. Its first corner is also a vertex
    // of source face 0, so this is a geometrically valid but invalid mixed-face map.
    mixedFaces.sourceCorners[0][0].sourceFaceId = 0u;
    mixedFaces.sourceCorners[0][0].bary = {1.0, 0.0, 0.0};
    CHECK(!detail::ValidateSourceCorrespondence(mixedFaces, error) && !error.empty(),
          "Correspondence validation must reject mixed valid source-face IDs within one working triangle");

    detail::WorkingMesh wrongMaterial = valid;
    wrongMaterial.triMaterials[0] = 0u;
    CHECK(!detail::ValidateSourceCorrespondence(wrongMaterial, error) && !error.empty(),
          "Correspondence validation must reject a changed material identity");

    ModelData farUnusedVertex{};
    farUnusedVertex.vertices = {
        SourceProvenanceVertex({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f}, {0.0f, 0.0f}),
        SourceProvenanceVertex({1.0f, 0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 0.0f}),
        SourceProvenanceVertex({0.0f, 1.0f, 0.0f}, {0.0f, 1.0f}, {0.0f, 1.0f}),
        SourceProvenanceVertex({1.0e9f, 1.0e9f, 1.0e9f}, {0.0f, 0.0f}, {0.0f, 0.0f}),
    };
    farUnusedVertex.indices = {0u, 1u, 2u};
    farUnusedVertex.submeshes = {{0u, 3u, 0u, {}}};
    detail::WorkingMesh farVertexMesh{};
    CHECK(detail::BuildSourceTrackedWorkingMesh(farUnusedVertex, farVertexMesh, error),
          "A finite unreferenced source vertex must not prevent tracking the small source face");
    farVertexMesh.positions[farVertexMesh.indices[0]].x += 1.0f;
    CHECK(!detail::ValidateSourceCorrespondence(farVertexMesh, error) && !error.empty(),
          "A distant unused vertex must not inflate correspondence tolerance for a small face");

    const ModelData thinWall = MakeSourceProvenanceThinWallModel();
    detail::WorkingMesh legacy = detail::BuildWorkingMeshFromModel(thinWall);
    CHECK(!legacy.sourceSnapshot && legacy.sourceCorners.empty(),
          "The default legacy builder must leave opt-in provenance disabled");
    detail::WorkingMesh tracked{};
    CHECK(detail::BuildSourceTrackedWorkingMesh(thinWall, tracked, error),
          "Tracked builder must accept the two-layer thin-wall source");
    const auto legacyInitialPositions = legacy.positions;
    const auto legacyInitialIndices = legacy.indices;

    ModelOptimizeOptions cleanup{};
    cleanup.weldVertices = true;
    cleanup.cleanDegenerate = false;
    cleanup.removeTinyIslands = false;
    cleanup.unifyNormals = false;
    cleanup.fillSmallHoles = false;
    cleanup.taubinSmooth = false;
    detail::CleanupResult legacyStats{}, trackedStats{};
    detail::CleanupWorkingMesh(legacy, cleanup, false, legacyStats);
    detail::CleanupWorkingMesh(tracked, cleanup, false, trackedStats);
    CHECK(legacy.positions.size() == 6u && tracked.positions.size() == 6u &&
          legacy.indices.size() == 6u && tracked.indices.size() == 6u,
          "A sub-epsilon opposing thin wall must not cross-layer weld or collapse either face");
    CHECK(legacy.indices == legacyInitialIndices && SourceProvenanceSamePositions(legacy.positions, legacyInitialPositions),
          "Tracking-disabled cleanup must retain its legacy thin-wall geometry and topology");
    CHECK(legacy.indices == tracked.indices && SourceProvenanceSamePositions(legacy.positions, tracked.positions) &&
          legacy.triMaterials == tracked.triMaterials,
          "Opt-in tracking must not alter accepted cleanup geometry when no correspondence is lost");
    CHECK(trackedStats.sourceWeldSkipped && trackedStats.weldedVertices == 0u,
          "Tracked cleanup must report conservative source-weld skipping for thin opposing layers");
    CHECK(!legacyStats.sourceWeldSkipped && legacyStats.weldedVertices == 0u,
          "The tracking-disabled legacy weld path must remain active and report no skipped weld");
    CHECK(!legacy.sourceSnapshot && legacy.sourceCorners.empty(),
          "Legacy cleanup must not allocate or publish source provenance");
    CHECK(SourceProvenanceAllSourceCornersMatchInput(thinWall, tracked),
          "Thin-wall cleanup must preserve each layer's original source triangle mapping");
    CHECK(detail::ValidateSourceCorrespondence(tracked, error),
          "Thin-wall cleanup output must pass independent source correspondence validation");

    // The downstream symmetry-topology helper is outside P1 preprocessing:
    // it keeps the source snapshot for diagnostics but invalidates correspondence.
    detail::WorkingMesh downstream{};
    CHECK(detail::BuildSourceTrackedWorkingMesh(MakeSourceProvenanceReorderedSeamModel(), downstream, error),
          "Tracked builder must provide a source mesh for the downstream boundary check");
    std::vector<std::array<std::uint32_t, 4>> noQuads;
    std::vector<std::array<std::uint32_t, 3>> triFaces;
    for (std::size_t tri = 0u; tri < downstream.indices.size() / 3u; ++tri) {
        triFaces.push_back({downstream.indices[tri * 3u], downstream.indices[tri * 3u + 1u],
                            downstream.indices[tri * 3u + 2u]});
    }
    detail::MirrorAndWeldQuadTopology(downstream, noQuads, triFaces, OptimizeSymmetryAxis::X, 0.0f);
    CHECK(downstream.sourceSnapshot && downstream.sourceCorners.size() == downstream.indices.size() / 3u,
          "Downstream symmetry topology must preserve the immutable snapshot and sidecar shape");
    CHECK(!detail::ValidateSourceCorrespondence(downstream, error) && !error.empty(),
          "P1 validator must reject downstream mirrored topology that no longer maps per face");
    std::cout << "[PASS] Provenance validation rejects malformed maps and preserves thin-wall legacy behavior\n";
    return 0;
}

int TestSourceProvenanceStrictBuilderFailures() {
    const ModelData valid = MakeSourceProvenanceReorderedSeamModel();
    std::vector<ModelData> malformed;

    ModelData nonTriangles = valid;
    nonTriangles.indices.push_back(1u);
    malformed.push_back(std::move(nonTriangles));

    ModelData invalidIndex = valid;
    invalidIndex.indices[2] = static_cast<std::uint32_t>(invalidIndex.vertices.size());
    malformed.push_back(std::move(invalidIndex));

    ModelData nonFinite = valid;
    nonFinite.vertices[2].position.y = std::numeric_limits<float>::infinity();
    malformed.push_back(std::move(nonFinite));

    ModelData uncovered = valid;
    uncovered.submeshes.pop_back();
    malformed.push_back(std::move(uncovered));

    ModelData overlap = valid;
    overlap.submeshes = {{0u, 6u, 0u, {}}, {3u, 3u, 1u, {}}};
    malformed.push_back(std::move(overlap));

    ModelData outOfRange = valid;
    outOfRange.submeshes = {{0u, 9u, 0u, {}}};
    malformed.push_back(std::move(outOfRange));

    ModelData misaligned = valid;
    misaligned.submeshes = {{1u, 3u, 0u, {}}, {3u, 3u, 1u, {}}};
    malformed.push_back(std::move(misaligned));

    ModelData invalidMaterial = valid;
    invalidMaterial.submeshes = {{0u, 3u, 2u, {}}, {3u, 3u, 1u, {}}};
    malformed.push_back(std::move(invalidMaterial));

    for (const auto& input : malformed) {
        if (SourceProvenanceExpectBuildFailure(input) != 0) return 1;
    }
    std::cout << "[PASS] Strict provenance builder rejects malformed input atomically\n";
    return 0;
}

int TestSourceProvenanceRepeatedCutsAndInvalidLayout() {
    ModelData source{};
    source.vertices = {
        SourceProvenanceVertex({-1.0f, -1.0f, 0.0f}, {}, {}),
        SourceProvenanceVertex({1.0f, -1.0f, 0.0f}, {}, {}),
        SourceProvenanceVertex({1.0f, 1.0f, 0.0f}, {}, {}),
        SourceProvenanceVertex({-1.0f, 1.0f, 0.0f}, {}, {}),
    };
    source.indices = {0u, 1u, 2u, 0u, 2u, 3u};
    detail::WorkingMesh mesh{};
    std::wstring error;
    CHECK(detail::BuildSourceTrackedWorkingMesh(source, mesh, error),
          "Shared-edge clipping fixture must have a valid source map");
    detail::WorkingMesh paired = mesh;
    std::vector<std::array<std::uint32_t, 4>> quads;
    std::vector<std::array<std::uint32_t, 3>> triangles;
    detail::BuildQuadDominantTopology(paired, quads, triangles);
    CHECK(quads.size() == 1u && paired.sourceSnapshot &&
          !detail::ValidateSourceCorrespondence(paired, error),
          "Legacy quad pairing must not retain an unsupported cross-source-face map");
    float plane = 0.0f;
    CHECK(detail::SliceMeshForSymmetry(mesh, OptimizeSymmetryAxis::X,
                                      OptimizeSymmetryCenter::WorldOrigin, plane),
          "Both triangles must clip along the same symmetry plane");
    // A second cut composes source barycentrics instead of rebasing source IDs.
    CHECK(detail::SliceMeshForSymmetry(mesh, OptimizeSymmetryAxis::Y,
                                      OptimizeSymmetryCenter::WorldOrigin, plane),
          "An already clipped mesh must support another source-tracked cut");
    CHECK(mesh.indices.size() == 6u && SourceProvenanceAllSourceCornersMatchInput(source, mesh) &&
          detail::ValidateSourceCorrespondence(mesh, error),
          "Repeated clipping must compose the original source references");

    detail::WorkingMesh invalidLayout = mesh;
    invalidLayout.normals.clear();
    const auto before = invalidLayout.indices;
    CHECK(!detail::SliceMeshForSymmetry(invalidLayout, OptimizeSymmetryAxis::Y,
                                       OptimizeSymmetryCenter::WorldOrigin, plane) &&
          invalidLayout.indices == before,
          "Tracked clipping must reject inconsistent attribute buffers before indexing them");
    std::cout << "[PASS] Repeated cuts compose source references and reject invalid attribute buffers\n";
    return 0;
}

int TestSourceProvenanceIslandRemoval() {
    ModelData source{};
    for (std::uint32_t face = 0u; face < 17u; ++face) {
        const float x = static_cast<float>(face) * 2.0f;
        const float edge = face == 5u ? 0.0001f : 1.0f;
        const auto base = static_cast<std::uint32_t>(source.vertices.size());
        source.vertices.push_back(SourceProvenanceVertex({x, 0.0f, 0.0f}, {}, {}));
        source.vertices.push_back(SourceProvenanceVertex({x + edge, 0.0f, 0.0f}, {}, {}));
        source.vertices.push_back(SourceProvenanceVertex({x, edge, 0.0f}, {}, {}));
        source.indices.insert(source.indices.end(), {base, base + 1u, base + 2u});
    }
    detail::WorkingMesh mesh{};
    std::wstring error;
    CHECK(detail::BuildSourceTrackedWorkingMesh(source, mesh, error),
          "Island filtering fixture must retain all original face IDs before cleanup");
    ModelOptimizeOptions options{};
    options.weldVertices = false;
    options.cleanDegenerate = false;
    options.unifyNormals = false;
    options.removeTinyIslands = true;
    detail::CleanupResult stats{};
    detail::CleanupWorkingMesh(mesh, options, false, stats);
    CHECK(stats.removedIslandTriangles == 1u && mesh.sourceCorners.size() == 16u &&
          mesh.indices.size() == 48u,
          "Island deletion must filter triangle corners and compact geometry together");
    for (std::size_t tri = 0u; tri < mesh.sourceCorners.size(); ++tri) {
        const std::uint32_t expected = static_cast<std::uint32_t>(tri < 5u ? tri : tri + 1u);
        CHECK(mesh.sourceCorners[tri][0].sourceFaceId == expected,
              "Removing an interior source ID must not renumber the remaining source faces");
    }
    CHECK(SourceProvenanceAllSourceCornersMatchInput(source, mesh) &&
          detail::ValidateSourceCorrespondence(mesh, error),
          "Island filtering must preserve the retained faces' original source geometry");
    std::cout << "[PASS] Island filtering retains original face IDs through deletion and compaction\n";
    return 0;
}

int TestSourceProvenanceRegressions() {
    if (TestSourceProvenanceBuilderAndSubmeshOrder() != 0) return 1;
    if (TestSourceProvenanceCleanupAndSymmetry() != 0) return 1;
    if (TestSourceProvenanceSyntheticOperations() != 0) return 1;
    if (TestSourceProvenanceValidationThinWallAndLegacyPath() != 0) return 1;
    if (TestSourceProvenanceStrictBuilderFailures() != 0) return 1;
    if (TestSourceProvenanceRepeatedCutsAndInvalidLayout() != 0) return 1;
    if (TestSourceProvenanceIslandRemoval() != 0) return 1;
    return 0;
}
