#include "edit_workspace_runtime.h"
#include "file_identity.h"
#include <cassert>
#include <filesystem>
#include <fstream>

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

    // D2 Verification: QueryFileIdentity on existing file populates stable ID,
    // reuses supplied LogicalPathKey, and keeps non-empty normalizedPath without weakly_canonical.
    const auto fixture = std::filesystem::path(fasticc::FullPath(L".")) / L"test_artifacts" / L"d2-identity-test.txt";
    std::filesystem::create_directories(fixture.parent_path());
    { std::ofstream out(fixture); out << "test identity content"; }
    const auto selfKey = fasticc::MakeLogicalPathKey(fixture.wstring(), fasticc::FullPath(L"."));
    const auto queriedSelf = fasticc::QueryFileIdentity(fixture.wstring(), true, &selfKey);
    assert(queriedSelf.valid);
    assert(!queriedSelf.normalizedPath.empty());
    assert(queriedSelf.logicalPathKey == selfKey);
    if (queriedSelf.hasStableFileId) {
        assert(queriedSelf.fileIndex != 0u);
        assert(queriedSelf.volumeSerialNumber != 0u);
    }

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
