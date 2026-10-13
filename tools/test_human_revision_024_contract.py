#!/usr/bin/env python3
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / "src" / "main.cpp").read_text(encoding="utf-8-sig").replace("\r\n", "\n")
RECIPE = (ROOT / "src" / "recipe_save_runtime.h").read_text(encoding="utf-8-sig").replace("\r\n", "\n")
GATE = (ROOT / "src" / "operation_gate.cpp").read_text(encoding="utf-8-sig")

assert "closeAfterPendingSaves_" not in MAIN
assert "ArmCloseAfterPendingRecipeSaves(" in MAIN
assert "ArmDrainPostAction(" in RECIPE
assert "TakeDrainPostActionIfDrained(" in RECIPE
assert "CloseDrainPending" in GATE

if "case VK_DELETE:" in MAIN:
    keyboard = MAIN[MAIN.index("case VK_DELETE:"):MAIN.index("case VK_ESCAPE:", MAIN.index("case VK_DELETE:"))]
    assert "CanDelete().allowed" in keyboard
    for old in ("recipeSave_.PendingCount()", "activeFileCommitCount_", "imageLoad_.IsForegroundActive()"):
        assert old not in keyboard
else:
    assert "CanDelete().allowed" in MAIN
    assert "ResolveDeleteTarget" in MAIN

start = MAIN.index("fasticc::ToolbarPresentationSpec BuildToolbarPresentationSpec()") if "fasticc::ToolbarPresentationSpec BuildToolbarPresentationSpec()" in MAIN else MAIN.index("void UpdateToolbarState()")
end = MAIN.index("void UpdateSequencePositionControls(", start)
toolbar = MAIN[start:end]
assert ("canMutateImage = operationGate.CanMutateImage().allowed" in toolbar or "canMutate = operationGate.CanMutateImage().allowed" in toolbar)
assert "operationGate.CanEnterEdit().allowed" in toolbar
assert "structuredEdit =" not in toolbar

entry = MAIN[MAIN.index("bool EnterEditWorkspace(bool quickOverlay = false)"):MAIN.index("void HandleEditWorkspacePrepareTerminal(", MAIN.index("bool EnterEditWorkspace(bool quickOverlay = false)"))]
assert entry.index("CanEnterEdit()") < entry.index("EnterPsdQuickEdit()")
assert entry.index("CanEnterEdit()") < entry.index("EnterAiElementEdit()")

print("PASS: Human Revision 024 architecture bypass closure contract")
