from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
header_path = ROOT / "src" / "edit_workspace_runtime.h"
cpp_path = ROOT / "src" / "edit_workspace_runtime.cpp"

header = header_path.read_text(encoding="utf-8")
needle = "    void ReapFinishedRecipePreviewWorkers();\n    void CancelRecipePreviewSynchronousIo();"
replacement = "    void ReapFinishedRecipePreviewWorkers();\n    void CancelRecipePreviewSynchronousIo();\n    void JoinRecipePreviewWorkers();"
assert needle in header, "PR02 fixup: edit runtime worker API marker missing"
header = header.replace(needle, replacement, 1)
header_path.write_text(header, encoding="utf-8", newline="\n")

cpp = cpp_path.read_text(encoding="utf-8")
needle = "void EditWorkspaceRuntime::SetWindowAlive(bool alive) {"
implementation = """void EditWorkspaceRuntime::JoinRecipePreviewWorkers() {
    for (std::thread& worker : recipePreviewThreads_) {
        if (worker.joinable()) worker.join();
    }
    recipePreviewThreads_.clear();
}

"""
assert needle in cpp, "PR02 fixup: edit runtime implementation marker missing"
cpp = cpp.replace(needle, implementation + needle, 1)
cpp_path.write_text(cpp, encoding="utf-8", newline="\n")

print("PASS: PR02 recipe-preview join behavior added")
