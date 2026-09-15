#include "edit_workspace_runtime.h"
#include "file_identity.h"
#include <cassert>

int main() {
    fasticc::EditWorkspaceRuntime runtime;
    assert(!runtime.Active());

    runtime.BeginWorkspace(nullptr, L"image.png", {});
    fasticc::EditRecipe recipe{};
    recipe.revision = 7u;
    runtime.ReplaceRecipe(recipe);
    runtime.NextRecipePreviewGeneration();
    runtime.RequestExitAfterSave();

    assert(runtime.Active());
    assert(runtime.SourcePath() == L"image.png");
    assert(runtime.Recipe().revision == 7u);
    assert(runtime.CurrentRecipePreviewGeneration() == 1u);
    assert(runtime.ExitAfterSave());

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
    return 0;
}
