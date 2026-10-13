#!/usr/bin/env python3
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / "src" / "main.cpp").read_text(encoding="utf-8-sig").replace("\r\n", "\n")
RECIPE = (ROOT / "src" / "recipe_save_runtime.h").read_text(encoding="utf-8-sig").replace("\r\n", "\n")
GATE = (ROOT / "src" / "operation_gate.h").read_text(encoding="utf-8-sig") + (ROOT / "src" / "operation_gate.cpp").read_text(encoding="utf-8-sig")

assert "closeAfterPendingSaves_" not in MAIN
assert "ArmCloseAfterPendingRecipeSaves(" in MAIN
assert "ArmDrainPostAction(" in RECIPE
assert "TakeDrainPostActionIfDrained(" in RECIPE
assert "CloseDrainPending" in GATE

if "case VK_DELETE:" in MAIN:
    start = MAIN.index("case VK_DELETE:")
    end = MAIN.index("case VK_ESCAPE:", start)
    keyboard = MAIN[start:end]
    assert "CanDelete().allowed" in keyboard
    assert "recipeSave_.PendingCount()" not in keyboard
    assert "activeFileCommitCount_" not in keyboard
else:
    assert "CanDelete().allowed" in MAIN
    assert "ResolveDeleteTarget" in MAIN

start = MAIN.index("fasticc::ToolbarPresentationSpec BuildToolbarPresentationSpec()") if "fasticc::ToolbarPresentationSpec BuildToolbarPresentationSpec()" in MAIN else MAIN.index("void UpdateToolbarState()")
end = MAIN.index("void UpdateSequencePositionControls(", start)
toolbar = MAIN[start:end]
assert ("canMutateImage = operationGate.CanMutateImage().allowed" in toolbar or "canMutate = operationGate.CanMutateImage().allowed" in toolbar)
assert "operationGate.CanEnterEdit().allowed" in toolbar

start = MAIN.index("bool EnterEditWorkspace(bool quickOverlay = false)")
end = MAIN.index("void HandleEditWorkspacePrepareTerminal(", start)
entry = MAIN[start:end]
assert entry.index("CanEnterEdit()") < entry.index("EnterPsdQuickEdit()")
assert entry.index("CanEnterEdit()") < entry.index("EnterAiElementEdit()")

print("PASS: architecture bypass audit contract")
