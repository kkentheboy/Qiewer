#include "edit_workspace_runtime.h"
#include "file_identity.h"
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>

int main() {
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

    // NormalizeFallbackPath case-folding check
    assert(fasticc::NormalizeFallbackPath(L"C:\\Test\\Image.JPG") ==
           fasticc::NormalizeFallbackPath(L"c:\\test\\image.jpg"));

    // D2: stable-ID queries keep the normal path cheap, but a later mixed
    // stable/fallback comparison still canonicalizes reliably on demand.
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
        // new canonical-authority flag must still get reliable path comparison.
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
