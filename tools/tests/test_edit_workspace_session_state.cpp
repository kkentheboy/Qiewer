#include "edit_workspace_runtime.h"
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
    return 0;
}
