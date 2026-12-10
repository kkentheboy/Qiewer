#include "edit_workspace_runtime.h"
#include "annotation_geometry.h"
#include "file_identity.h"
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>

int main() {
    {
        using namespace fasticc::annotation_geometry;
        using P = fasticc::RedactPoint;
        const auto annotationNearlyEqual = [](float a, float b) { return std::fabs(a-b) < 0.0001f; };
        const std::vector<P> line{{0.1f,0.1f},{0.9f,0.9f}};
        assert(BrushHit(line, P{0.5f,0.5f}, 800, 400, 5));
        assert(!BrushHit(line, P{0.2f,0.8f}, 800, 400, 5));
        const std::vector<P> dot{{0.5f,0.5f}};
        assert(BrushHit(dot, P{0.505f,0.5f}, 800, 400, 5));
        assert(!BrushHit(dot, P{0.51f,0.5f}, 800, 400, 5));
        assert(BrushHit(dot, P{0.5f,0.51f}, 800, 400, 5));
        assert(!BrushHit(std::vector<P>{}, P{0.5f,0.5f}, 800, 400, 5));
        const std::vector<P> rectangle{{0.7f,0.6f},{0.2f,0.1f}};
        assert(RectangleHit(rectangle, P{0.4f,0.3f}));
        assert(!RectangleHit(rectangle, P{0.8f,0.3f}));
        assert(!RectangleHit(dot, P{0.5f,0.5f}));
        const std::vector<P> concave{{0.1f,0.1f},{0.9f,0.1f},{0.9f,0.3f},
            {0.3f,0.3f},{0.3f,0.9f},{0.1f,0.9f}};
        assert(LassoHit(concave, P{0.2f,0.7f}, 800, 400, 1));
        assert(!LassoHit(concave, P{0.7f,0.7f}, 800, 400, 1));
        assert(LassoHit(concave, P{0.1f,0.6f}, 800, 400, 1));
        assert(!LassoHit(line, P{0.5f,0.5f}, 800, 400, 1));
        const std::vector<P> crossed{{0.1f,0.1f},{0.9f,0.9f},{0.1f,0.9f},{0.9f,0.1f}};
        assert(LassoHit(crossed, P{0.5f,0.2f}, 800, 400, 1));
        assert(!LassoHit(crossed, P{0.2f,0.5f}, 800, 400, 1));
        std::vector<P> out;
        Translate(line, out, 1.0f, -1.0f);
        const auto moved = PointBounds(out);
        assert(annotationNearlyEqual(moved.Width(), 0.8f) && annotationNearlyEqual(moved.Height(), 0.8f));
        assert(annotationNearlyEqual(moved.right, 1.0f) && annotationNearlyEqual(moved.top, 0.0f));
        Translate(concave, out, -1.0f, 1.0f);
        for (std::size_t i = 1; i < out.size(); ++i) {
            assert(annotationNearlyEqual(out[i].u-out[0].u, concave[i].u-concave[0].u));
            assert(annotationNearlyEqual(out[i].v-out[0].v, concave[i].v-concave[0].v));
        }
        Translate(concave, out, 0, 0);
        assert(annotationNearlyEqual(out[0].u, concave[0].u) && annotationNearlyEqual(out[0].v, concave[0].v));
        const auto b = PointBounds(rectangle);
        const unsigned handles[]{Left|Top, Top, Right|Top, Right, Right|Bottom, Bottom, Left|Bottom, Left};
        for (const unsigned handle : handles) {
            const float du = (handle & Left) ? -0.05f : 0.05f;
            const float dv = (handle & Top) ? -0.05f : 0.05f;
            const auto resized = ResizeBounds(b, handle, du, dv);
            Resize(rectangle, out, b, resized);
            const auto actual = PointBounds(out);
            assert(annotationNearlyEqual(actual.left,resized.left) && annotationNearlyEqual(actual.right,resized.right));
            assert(annotationNearlyEqual(actual.top,resized.top) && annotationNearlyEqual(actual.bottom,resized.bottom));
            assert((handle & (Left|Right)) ? actual.Width() > b.Width() : annotationNearlyEqual(actual.Width(),b.Width()));
            assert((handle & (Top|Bottom)) ? actual.Height() > b.Height() : annotationNearlyEqual(actual.Height(),b.Height()));
            assert(annotationNearlyEqual((handle & Left) ? actual.right : actual.left, (handle & Left) ? b.right : b.left));
            assert(annotationNearlyEqual((handle & Top) ? actual.bottom : actual.top, (handle & Top) ? b.bottom : b.top));
        }
        const auto minimum = ResizeBounds(b, Left|Top, 2.0f, 2.0f);
        assert(minimum.Width() > 0 && minimum.Height() > 0);
        const auto clamped = ResizeBounds(b, Right|Bottom, 2.0f, 2.0f);
        assert(annotationNearlyEqual(clamped.right,1.0f) && annotationNearlyEqual(clamped.bottom,1.0f));
        const auto dotBounds = ExpandBounds(PointBounds(dot), 0.01f, 0.02f);
        const auto resizedDot = ResizeBounds(dotBounds, Right|Bottom, 0.05f, 0.05f);
        Resize(dot, out, dotBounds, resizedDot);
        assert(out[0].u > dot[0].u && out[0].v > dot[0].v);
        // Object eraser geometry: crossing between sparse samples, concave gap,
        // reversed rectangles, a dot, and anisotropic pixel distances.
        const std::vector<P> sweep{{0.5f, 0.0f}, {0.5f, 1.0f}};
        const std::vector<P> horizontal{{0.2f, 0.5f}, {0.8f, 0.5f}};
        assert(SweptPolylineHit(sweep, horizontal, 800, 400, 0.5f));
        assert(SweptPolylineHit(std::vector<P>{{0.5f, 0.5f}}, dot, 800, 400, 0.5f));
        assert(!SweptPolylineHit(std::vector<P>{{0.51f, 0.5f}}, dot, 800, 400, 5.0f));
        assert(SweptPolylineHit(std::vector<P>{{0.5f, 0.51f}}, dot, 800, 400, 5.0f));
        assert(!SweptPolylineHit(std::vector<P>{}, dot, 800, 400, 5.0f));
        assert(SweptRectangleHit(sweep, rectangle, 800, 400, 0.5f));
        assert(!SweptRectangleHit(std::vector<P>{{0.8f, 0.8f}}, rectangle, 800, 400, 1.0f));
        assert(SweptPolygonHit(sweep, concave, 800, 400, 0.5f));
        assert(!SweptPolygonHit(std::vector<P>{{0.6f, 0.6f}, {0.8f, 0.8f}}, concave, 800, 400, 1.0f));
        assert(SweptPolygonHit(std::vector<P>{{0.2f, 0.7f}}, concave, 800, 400, 0.5f));
        assert(SweptPolylineHit(horizontal, std::vector<P>{{0.4f, 0.5f}, {0.6f, 0.5f}}, 800, 400, 0.5f));
        assert(!SweptPolylineHit(horizontal, std::vector<P>{{0.9f, 0.5f}, {1.0f, 0.5f}}, 800, 400, 0.5f));
        assert(!DragThresholdExceeded(P{100, 100}, P{102, 101}, 4.0f));
        assert(!DragThresholdExceeded(P{100, 100}, P{103, 102}, 4.0f));
        assert(DragThresholdExceeded(P{100, 100}, P{104, 100}, 4.0f));
        assert(DragThresholdExceeded(P{100, 100}, P{97, 97}, 4.0f));
        TranslateWithRadius(line, out, 1.0f, -1.0f, 0.04f, 0.08f);
        const auto radiusMoved = PointBounds(out);
        assert(annotationNearlyEqual(radiusMoved.right, 0.96f));
        assert(annotationNearlyEqual(radiusMoved.top, 0.08f));
        assert(annotationNearlyEqual(radiusMoved.Width(), 0.8f));
        assert(annotationNearlyEqual(radiusMoved.Height(), 0.8f));
        const std::vector<P> clipped{{0.01f, 0.2f}, {0.1f, 0.3f}};
        TranslateWithRadius(clipped, out, 0, 0, 0.05f, 0.05f);
        assert(annotationNearlyEqual(out.front().u, clipped.front().u));
        TranslateWithRadius(clipped, out, -0.5f, 0, 0.05f, 0.05f);
        assert(annotationNearlyEqual(out.front().u, clipped.front().u));
        TranslateWithRadius(clipped, out, 0.1f, 0, 0.05f, 0.05f);
        assert(annotationNearlyEqual(out.front().u, 0.11f));
        TranslateWithRadius(line, out, 1.0f, 1.0f, 0.3f, 0.3f);
        const auto tooLarge = PointBounds(out);
        assert(annotationNearlyEqual(tooLarge.Width(), 0.8f) && annotationNearlyEqual(tooLarge.Height(), 0.8f));
        assert(annotationNearlyEqual(tooLarge.right, 1.0f) && annotationNearlyEqual(tooLarge.bottom, 1.0f));
        const auto screenHandles = LayoutResizeHandles({49,49,51,51}, {0,0,100,100}, 14);
        assert(screenHandles.size() == 8);
        for (std::size_t i = 0; i < screenHandles.size(); ++i) {
            assert(HitResizeHandle(screenHandles, screenHandles[i].x, screenHandles[i].y, 6) == screenHandles[i].direction);
            for (std::size_t j = 0; j < i; ++j)
                assert(std::hypot(screenHandles[i].x-screenHandles[j].x, screenHandles[i].y-screenHandles[j].y) >= 13.99f);
        }
        const auto edgeHandles = LayoutResizeHandles({0,0,1,1}, {0,0,100,100}, 14);
        assert(edgeHandles.size() == 8 && edgeHandles.front().x == 0 && edgeHandles.front().y == 0);
        assert(LayoutResizeHandles({0,0,1,1}, {0,0,20,20}, 14).empty());
        assert(LayoutResizeHandles({49,49,51,51}, {0,0,100,100}, 14, true, false).size() == 2);
        assert(LayoutResizeHandles({49,49,51,51}, {0,0,100,100}, 14, false, false).empty());
        assert(HitResizeHandle(screenHandles, 0, 0, 6) == None);
        const float nanValue=std::numeric_limits<float>::quiet_NaN();
        const float infinity=std::numeric_limits<float>::infinity();
        assert(!ValidResizeDirection(Left|Right) && !ValidResizeDirection(Top|Bottom));
        assert(!ValidResizeDirection(16u) && ValidResizeDirection(Left|Top));
        assert(LayoutResizeHandles({nanValue,0,1,1},{0,0,100,100},14).empty());
        assert(LayoutResizeHandles({2,0,1,1},{0,0,100,100},14).empty());
        assert(LayoutResizeHandles({49,1,51,2},{0,0,100,3},14,true,false).size()==2u);
        assert(LayoutResizeHandles({1,49,2,51},{0,0,3,100},14,false,true).size()==2u);
        assert(LayoutResizeHandles({1,1,2,2},{0,0,3,100},14,true,false).empty());
        assert(HitResizeHandle(screenHandles,screenHandles[0].x,screenHandles[0].y,-6)==None);
        assert(HitResizeHandle(screenHandles,nanValue,0,6)==None);
        assert(HitResizeHandle(screenHandles,0,0,infinity)==None);
        assert(HitResizeHandle({{Left|Right,0,0},{Top,1,0}},0,0,2)==Top);
        const Bounds resizeStart{0.2f,0.2f,0.8f,0.8f};
        const auto padded = ResizeBoundsWithPadding(resizeStart, Right|Bottom, 1, 1, 0.05f, 0.1f, 0.01f, 0.01f);
        assert(annotationNearlyEqual(padded.right,0.95f) && annotationNearlyEqual(padded.bottom,0.9f));
        assert(padded.left == resizeStart.left && padded.top == resizeStart.top);
        for (const auto invalid : {
            ResizeBoundsWithPadding(resizeStart,Left|Right,1,0,0,0,.01f,.01f),
            ResizeBoundsWithPadding(resizeStart,Left,nanValue,0,0,0,.01f,.01f),
            ResizeBoundsWithPadding(resizeStart,Top,0,1,infinity,0,.01f,.01f)}) {
            assert(invalid.left==resizeStart.left && invalid.right==resizeStart.right &&
                invalid.top==resizeStart.top && invalid.bottom==resizeStart.bottom);
        }
        const auto tiny = ResizeBoundsWithPadding(resizeStart, Left|Top, 1, 1, 0, 0, 0.01f, 0.02f);
        assert(tiny.Width() > 0 && tiny.Height() > 0);
        const Bounds clippedResize{0.01f,0.01f,0.8f,0.8f};
        const auto noJump = ResizeBoundsWithPadding(clippedResize, Left|Top, 0, 0, 0.1f, 0.1f, 0.01f, 0.01f);
        assert(noJump.left == clippedResize.left && noJump.top == clippedResize.top);
        const auto noWorse = ResizeBoundsWithPadding(clippedResize, Left|Top, -1, -1, 0.1f, 0.1f, 0.01f, 0.01f);
        assert(noWorse.left == clippedResize.left && noWorse.top == clippedResize.top);
        assert(ParseEraserDiameter(L"001",3,12)==1);
        assert(ParseEraserDiameter(L"200",3,12)==200);
        assert(ParseEraserDiameter(L"999",3,12)==200);
        assert(ParseEraserDiameter(L"0",1,12)==1);
        assert(ParseEraserDiameter(L"12a",3,16)==16);
        assert(ParseEraserDiameter(L"",0,12)==12);
        assert(annotationNearlyEqual(ResizeDotRadius(0.5f,0.5f,100,100,100,0.05f,Right,0.05f,0),0.10f));
        assert(annotationNearlyEqual(ResizeDotRadius(0.5f,0.5f,100,100,100,0.05f,Right,-1,0),0.005f));
        assert(annotationNearlyEqual(ResizeDotRadius(0.03f,0.5f,100,100,100,0.05f,Right,1,0),0.05f));
        assert(annotationNearlyEqual(ResizeDotRadius(0.5f,0.5f,100,100,100,0.05f,Left|Top,-0.05f,-0.05f),0.10f));
        const auto oriented=SeparateResizeHandles({{Left,49,49},{Right,51,51}}, {0,0,100,100},14);
        assert(oriented.size()==2 && oriented[0].direction==Left && oriented[1].direction==Right);
        assert(std::hypot(oriented[0].x-oriented[1].x,oriented[0].y-oriented[1].y)>13.99f);
        assert(SeparateResizeHandles({{Left,1,1},{Right,2,2}},{0,0,100,100},14).empty());
        assert(SeparateResizeHandles({{Left,49,49},{Right,nanValue,51}},{0,0,100,100},14).empty());
        assert(SeparateResizeHandles({{Left,49,49},{Left,51,51}},{0,0,100,100},14).empty());
        assert(SeparateResizeHandles({{Left,49,49},{Right,51,51}},{0,0,100,100},infinity).empty());
        assert(SeparateResizeHandles({{Left,49,49},{Right,49,49}},{0,0,100,100},14).empty());
        assert(SeparateResizeHandles({{Left,49,49},{Right,51,51}},{0,0,100,100},14).size()==2u);
        assert(ResizeDotRadius(.5f,.5f,100,100,100,.05f,Left|Right,1,0)==.05f);
        assert(ResizeDotRadius(.5f,.5f,100,100,100,.05f,Right,nanValue,0)==.05f);
        // A one-pixel brush rounds to a discrete centre, not a continuous capsule.
        const std::vector<P> rasterDot{{0.49f,0.49f}};
        assert(RasterBrushSweepHit(std::vector<P>{{0.5f,0.5f}}, rasterDot, 11, 11, 0, 0.0f));
        assert(!RasterBrushSweepHit(std::vector<P>{{0.4f,0.5f}}, rasterDot, 11, 11, 0, 0.5f));
        assert(RasterBrushSweepHit(std::vector<P>{{0.0f,0.5f},{1.0f,0.5f}}, rasterDot, 11, 11, 0, 0.0f));
        assert(!RasterBrushSweepHit(std::vector<P>{{0.0f,0.4f},{1.0f,0.4f}}, rasterDot, 11, 11, 0, 0.5f));
        assert(RasterBrushSweepHit(std::vector<P>{{0.0f,0.5f}}, std::vector<P>{{0.0f,0.5f}}, 1, 11, 0, 0.0f));
        assert(!RasterBrushSweepHit(std::vector<P>{{0.0f,0.5f}}, rasterDot, 0, 11, 0, 0.5f));
        std::cout << "Annotation geometry tests passed\n";
    }
    fasticc::EditWorkspaceRuntime runtime;
    assert(!runtime.Active());

    runtime.BeginWorkspace(nullptr, L"image.png", {});
    fasticc::EditRecipe recipe{};
    recipe.revision = 7u;
    runtime.ReplaceRecipe(recipe);
    runtime.NextRecipePreviewGeneration();

    assert(runtime.Active());
    assert(runtime.SourcePath() == L"image.png");
    assert(runtime.Recipe().revision == 7u);
    assert(runtime.CurrentRecipePreviewGeneration() == 1u);

    fasticc::FileIdentityRecord fallbackA{};
    fallbackA.valid = true;
    fallbackA.fileSize = 123u;
    fallbackA.normalizedPath = L"c:\\a.jpg";
    fasticc::FileIdentityRecord fallbackB = fallbackA;
    fallbackB.normalizedPath = L"c:\\b.jpg";
    assert(!fasticc::SameFileIdentity(fallbackA, fallbackB));
    fallbackB.normalizedPath = fallbackA.normalizedPath;
    assert(fasticc::SameFileIdentity(fallbackA, fallbackB));
    assert(fasticc::FileIdentityFingerprintString(fallbackA).find("path:") == 0u);

    // Mixed stable/fallback identity must match on normalized path when size and lastWrite match
    fallbackA.hasStableFileId = true;
    fallbackA.volumeSerialNumber = 42u;
    fallbackA.fileIndex = 100u;
    fallbackB.hasStableFileId = false;
    fallbackB.volumeSerialNumber = 0u;
    fallbackB.fileIndex = 0u;
    assert(fasticc::SameFileIdentity(fallbackA, fallbackB));
    assert(fasticc::SameFileIdentity(fallbackB, fallbackA));

    // Two stable identities must never fall back to matching path/size/mtime.
    fasticc::FileIdentityRecord stableReplacement = fallbackA;
    stableReplacement.hasStableFileId = true;
    stableReplacement.volumeSerialNumber = 42u;
    stableReplacement.fileIndex = 101u;
    fallbackB = stableReplacement;
    fallbackB.fileIndex = 102u;
    assert(fallbackB.normalizedPath == stableReplacement.normalizedPath);
    assert(fallbackB.fileSize == stableReplacement.fileSize);
    assert(CompareFileTime(&fallbackB.lastWrite, &stableReplacement.lastWrite) == 0);
    assert(!fasticc::SameFileIdentity(stableReplacement, fallbackB));

    // Fallback normalization must reuse the captured path policy rather than
    // applying an unconditional process-locale case fold. Unknown and
    // Sensitive are exact; only an explicitly Insensitive key may alias case.
    assert(fasticc::NormalizeFallbackPath(
               L"C:\\QiewerIdentityCaseProbe\\Upper\\Image.JPG") !=
           fasticc::NormalizeFallbackPath(
               L"c:\\qieweridentitycaseprobe\\upper\\image.jpg"));
    assert(fasticc::NormalizeFallbackPath(
               L"C:\\QiewerIdentityCaseProbe\\Upper\\Image.JPG",
               fasticc::PathCasePolicy::Insensitive) ==
           fasticc::NormalizeFallbackPath(
               L"c:\\qieweridentitycaseprobe\\upper\\image.jpg",
               fasticc::PathCasePolicy::Insensitive));
    assert(fasticc::NormalizeFallbackPath(
               L"C:\\QiewerIdentityCaseProbe\\Upper\\Image.JPG",
               fasticc::PathCasePolicy::Sensitive) !=
           fasticc::NormalizeFallbackPath(
               L"c:\\qieweridentitycaseprobe\\upper\\image.jpg",
               fasticc::PathCasePolicy::Sensitive));

    const auto sensitiveUpper = fasticc::MakeLogicalPathKey(
        L"C:\\QiewerIdentityCaseProbe\\Upper\\Image.JPG", L"C:\\",
        fasticc::PathCasePolicy::Sensitive);
    const auto sensitiveLower = fasticc::MakeLogicalPathKey(
        L"c:\\qieweridentitycaseprobe\\upper\\image.jpg", L"C:\\",
        fasticc::PathCasePolicy::Sensitive);
    const auto unknownUpper = fasticc::MakeLogicalPathKey(
        L"C:\\QiewerIdentityCaseProbe\\Upper\\Image.JPG", L"C:\\",
        fasticc::PathCasePolicy::Unknown);
    const auto unknownLower = fasticc::MakeLogicalPathKey(
        L"c:\\qieweridentitycaseprobe\\upper\\image.jpg", L"C:\\",
        fasticc::PathCasePolicy::Unknown);
    const auto insensitiveUpper = fasticc::MakeLogicalPathKey(
        L"C:\\QiewerIdentityCaseProbe\\Upper\\Image.JPG", L"C:\\",
        fasticc::PathCasePolicy::Insensitive);
    const auto insensitiveLower = fasticc::MakeLogicalPathKey(
        L"c:\\qieweridentitycaseprobe\\upper\\image.jpg", L"C:\\",
        fasticc::PathCasePolicy::Insensitive);
    assert(!sensitiveUpper.empty() && !sensitiveLower.empty());
    assert(!unknownUpper.empty() && !unknownLower.empty());
    assert(!insensitiveUpper.empty() && !insensitiveLower.empty());

    const auto MakeFallback = [](const fasticc::LogicalPathKey& key) {
        fasticc::FileIdentityRecord identity;
        identity.valid = true;
        identity.fileSize = 123u;
        identity.logicalPathKey = key;
        identity.normalizedPath = key.DisplayPath();
        return identity;
    };
    assert(!fasticc::SameFileIdentity(
        MakeFallback(sensitiveUpper), MakeFallback(sensitiveLower)));
    assert(!fasticc::SameFileIdentity(
        MakeFallback(unknownUpper), MakeFallback(unknownLower)));
    assert(fasticc::SameFileIdentity(
        MakeFallback(insensitiveUpper), MakeFallback(insensitiveLower)));
    auto insensitiveWithoutKey = MakeFallback(insensitiveLower);
    insensitiveWithoutKey.logicalPathKey.clear();
    assert(!fasticc::SameFileIdentity(
        MakeFallback(insensitiveUpper), insensitiveWithoutKey));
    assert(!fasticc::SameFileIdentity(
        MakeFallback(insensitiveLower), MakeFallback(sensitiveLower)));

    // A captured insensitive key also governs a mixed stable/fallback check;
    // the comparison itself must not reopen or stat either path.
    auto mixedStable = MakeFallback(insensitiveUpper);
    mixedStable.hasStableFileId = true;
    mixedStable.volumeSerialNumber = 42u;
    mixedStable.fileIndex = 100u;
    const auto mixedFallback = MakeFallback(insensitiveLower);
    assert(fasticc::SameFileIdentity(mixedStable, mixedFallback));

    auto sensitiveStable = MakeFallback(sensitiveUpper);
    sensitiveStable.hasStableFileId = true;
    sensitiveStable.volumeSerialNumber = 42u;
    sensitiveStable.fileIndex = 100u;
    assert(!fasticc::SameFileIdentity(
        sensitiveStable, MakeFallback(sensitiveLower)));

    // D2: stable-ID queries keep the normal path cheap, and a later mixed
    // stable/fallback comparison reuses the captured logical key without
    // reopening or stat'ing either path.
    const auto identityFixture = std::filesystem::path(fasticc::FullPath(L".")) /
        L"test_artifacts" / L"d2-identity.txt";
    std::filesystem::create_directories(identityFixture.parent_path());
    { std::ofstream out(identityFixture, std::ios::binary | std::ios::trunc); out << "stage4-d2"; }
    const auto fixtureKey = fasticc::MakeLogicalPathKey(identityFixture.wstring(), fasticc::FullPath(L"."));
    const auto stableIdentity = fasticc::QueryFileIdentity(identityFixture.wstring(), true, &fixtureKey);
    assert(stableIdentity.valid);
    assert(stableIdentity.logicalPathKey == fixtureKey);
    if (stableIdentity.hasStableFileId) {
        assert(!stableIdentity.normalizedPath.empty());
        assert(!stableIdentity.normalizedPathCanonical);
        fasticc::FileIdentityRecord fallbackIdentity = stableIdentity;
        fallbackIdentity.hasStableFileId = false;
        fallbackIdentity.volumeSerialNumber = 0u;
        fallbackIdentity.fileIndex = 0u;
        fallbackIdentity.normalizedPath = fasticc::NormalizeFallbackPath(identityFixture.wstring());
        fallbackIdentity.normalizedPathCanonical = true;
        assert(fasticc::SameFileIdentity(stableIdentity, fallbackIdentity));
        assert(fasticc::SameFileIdentity(fallbackIdentity, stableIdentity));

        // Compatibility: callers that construct a fallback record without the
        // logical key or canonical-authority flag must still get exact path
        // comparison without an additional filesystem query.
        fallbackIdentity.logicalPathKey.clear();
        fallbackIdentity.normalizedPath = identityFixture.wstring();
        fallbackIdentity.normalizedPathCanonical = false;
        assert(fasticc::SameFileIdentity(stableIdentity, fallbackIdentity));
        assert(fasticc::SameFileIdentity(fallbackIdentity, stableIdentity));
    }

    // Non-gating timing evidence: report the stable query and the canonical
    // fallback cost separately instead of asserting a machine-specific threshold.
    constexpr int kIdentityIterations = 96;
    const auto queryStart = std::chrono::steady_clock::now();
    for (int i = 0; i < kIdentityIterations; ++i) {
        const auto measured = fasticc::QueryFileIdentity(identityFixture.wstring(), true, &fixtureKey);
        assert(measured.valid);
    }
    const auto queryUs = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - queryStart).count();
    const auto fallbackStart = std::chrono::steady_clock::now();
    for (int i = 0; i < kIdentityIterations; ++i) {
        assert(!fasticc::NormalizeFallbackPath(identityFixture.wstring()).empty());
    }
    const auto fallbackUs = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - fallbackStart).count();
    std::cout << "D2_IDENTITY_BENCH queries=" << kIdentityIterations
              << " stable_query_us=" << queryUs
              << " canonical_fallback_us=" << fallbackUs << '\n';

    // C2: EnsureRasterEditSession initializes session without workspace active mode
    fasticc::EditWorkspaceRuntime quickRuntime;
    assert(!quickRuntime.Active());
    assert(!quickRuntime.HasActiveSession());

    auto dummyImg = std::make_shared<fasticc::DecodedImage>();
    dummyImg->width = 200u;
    dummyImg->height = 100u;
    quickRuntime.EnsureRasterEditSession(dummyImg, L"c:\\quick.png", fallbackA);
    assert(!quickRuntime.Active()); // Workspace mode NOT active
    assert(quickRuntime.HasActiveSession()); // But session is active!
    assert(quickRuntime.Session().SourceWidth() == 200u);
    assert(quickRuntime.Session().SourceHeight() == 100u);

    // Quick edit mutation
    quickRuntime.Session().State().crop.flipHorizontal = true;

    // Subsequent BeginWorkspace for same source reuses the active session!
    quickRuntime.BeginWorkspace(dummyImg, L"c:\\quick.png", fallbackA);
    assert(quickRuntime.Active());
    assert(quickRuntime.HasActiveSession());
    assert(quickRuntime.Session().State().crop.flipHorizontal == true); // Quick Flip preserved!

    // ResetWorkspace cleanly clears both workspace and session
    quickRuntime.ResetWorkspace();
    assert(!quickRuntime.Active());
    assert(!quickRuntime.HasActiveSession());

    return 0;
}
