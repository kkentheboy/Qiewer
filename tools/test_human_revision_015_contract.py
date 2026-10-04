from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / "src" / "main.cpp").read_text(encoding="utf-8", errors="replace")


def require(text: str, token: str, label: str) -> None:
    if token not in text:
        raise AssertionError(f"missing {label}: {token}")


# Search keeps draft/applied separation, but the accepted idle debounce is now 1 s.
# Enter/magnifier use the same commit authority immediately.
require(MAIN, "kThumbnailSearchDebounceTimerId = 132", "thumbnail search debounce timer id")
require(MAIN, "kThumbnailSearchDebounceMs = 1000u", "1 second search idle delay")
require(MAIN, "void ArmThumbnailSearchDebounce()", "search debounce arm helper")
require(MAIN, "ArmThumbnailSearchDebounce();", "EN_CHANGE debounce arm")
require(MAIN, "if (wParam == kThumbnailSearchDebounceTimerId)", "search debounce timer dispatch")
require(MAIN, "CommitThumbnailSearchQuery();", "shared explicit/debounce commit authority")
require(MAIN, "CancelThumbnailSearchDebounce();", "debounce cancellation on explicit commit/clear/hide")

# Direct-C Esc must bypass generic DeactivateEditorTool recursion. The one-shot
# cancel owns the full workspace exit and retires stale deferred entry authority.
require(MAIN,
        "editActiveTool_ == fasticc::EditTool::CropTransform" if "editActiveTool_ == fasticc::EditTool::CropTransform" in MAIN else "editActiveTool_ == fasticc::EditTool::CropTransform &&\n                    quickEditAction_ == QuickEditAction::Crop",
        "direct-C escape specialization")
require(MAIN, "CancelEditorCrop();", "direct-C cancel transaction")
require(MAIN, "if (quickCrop) {\n            pendingEditWorkspaceRequestPath_.clear();", "quick-crop stale pending clear")
require(MAIN, "Do not render a fresh edit preview", "quick-crop cancel avoids transient edit preview")
require(MAIN,
        "pendingEditWorkspaceRequestPath_.clear();\n        if (!runQueuedCommitUndo) editCommitCoordinator_.Reset();",
        "workspace-exit stale pending clear")

print("PASS: Human Revision 015 contract")
