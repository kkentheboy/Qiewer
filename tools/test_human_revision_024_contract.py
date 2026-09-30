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

keyboard = MAIN[MAIN.index("case VK_DELETE:"):MAIN.index("case VK_ESCAPE:", MAIN.index("case VK_DELETE:"))]
assert "CanDelete().allowed" in keyboard
for old in ("recipeSave_.PendingCount()", "activeFileCommitCount_", "imageLoad_.IsForegroundActive()"):
    assert old not in keyboard

toolbar = MAIN[MAIN.index("void UpdateToolbarState()"):MAIN.index("void UpdateSequencePositionControls(", MAIN.index("void UpdateToolbarState()"))]
assert "canMutateImage = operationGate.CanMutateImage().allowed" in toolbar
assert "operationGate.CanEnterEdit().allowed" in toolbar
assert "structuredEdit =" not in toolbar

entry = MAIN[MAIN.index("bool EnterEditWorkspace()"):MAIN.index("void HandleEditWorkspacePrepareTerminal(", MAIN.index("bool EnterEditWorkspace()"))]
assert entry.index("CanEnterEdit()") < entry.index("EnterPsdQuickEdit()")
assert entry.index("CanEnterEdit()") < entry.index("EnterAiElementEdit()")

print("PASS: Human Revision 024 architecture bypass closure contract")
