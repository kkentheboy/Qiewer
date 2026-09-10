from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = (ROOT / "installer/qiewer-associations.ps1").read_text(encoding="utf-8-sig")


def function_body(source: str, name: str) -> str:
    match = re.search(rf"function\s+{re.escape(name)}\b[^{{]*\{{", source, re.I | re.S)
    assert match, f"missing {name}"
    start = source.find("{", match.start())
    depth = 0
    for index in range(start, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[start:index + 1]
    raise AssertionError(f"unterminated {name}")


assert re.search(r"ValidateSet\([^)]*Reconcile", SCRIPT, re.I | re.S), "reconcile must be an explicit supported mode"
reconcile = function_body(SCRIPT, "Reconcile-ManagedAssociations")
extension_set = function_body(SCRIPT, "Get-ReconcileExtensionSet")
fast_path = function_body(SCRIPT, "Test-ReconcileFastPath")
marker = function_body(SCRIPT, "Test-ReconcileStateMarkerPresent")
unselected = function_body(SCRIPT, "Reconcile-UnselectedChoice")
apply_choice = function_body(SCRIPT, "Apply-Choice")

assert "Get-DesiredChoiceMap" in reconcile
assert "Get-ReconcileExtensionSet" in reconcile
assert "backupRoot" in extension_set
assert "userChoiceRoot" in extension_set
assert "Test-QiewerProgId" in extension_set
assert "Get-CurrentChoice" in extension_set

# A completed, unchanged selection may skip the expensive full hive scan, but
# only after checking every selected UserChoice and user-class default. Any
# changed selection/default or old state must retain the full reconcile path.
assert "ReconciledDesiredChoices" in SCRIPT
assert "Convert-DesiredChoiceMapToState" in fast_path
assert "return '(none)'" in SCRIPT
assert "Get-CurrentChoice" in fast_path
assert "Get-CurrentClassChoice" in fast_path
assert "Test-ReconcileFastPath $desired" in reconcile
assert reconcile.index("Test-ReconcileFastPath $desired") < reconcile.index("Get-ReconcileExtensionSet $desired")
assert "reconcileStateValue" in marker and "backupRoot" in marker
assert "Test-ReconcileStateMarkerPresent" in extension_set
assert "return @($extensions.Keys)" in extension_set
assert extension_set.index("Test-ReconcileStateMarkerPresent") < extension_set.index("Test-Path -LiteralPath $userChoiceRoot")
assert extension_set.index("Test-ReconcileStateMarkerPresent") < extension_set.index("Test-Path -LiteralPath 'HKCU:\\Software\\Classes'")
# Missing marker still retains legacy discovery for pre-marker installs.
assert "Get-ChildItem -LiteralPath $userChoiceRoot" in extension_set
assert "Get-ChildItem -LiteralPath 'HKCU:\\Software\\Classes'" in extension_set
assert "Save-ReconcileFastPathState $desired" in reconcile
assert "$currentClass = Get-CurrentClassChoice $extension" in reconcile
assert reconcile.index("$currentClass = Get-CurrentClassChoice $extension") < reconcile.index("Capture-ReconcileState $extension")

assert "Test-QiewerProgId" in unselected
assert "Remove-UserChoice" in unselected
assert "Get-BackupState" in unselected
assert "Present" in unselected and "ProgId" in unselected
assert "Set-FTA" in unselected

assert "Save-PreviousChoice" in apply_choice
assert "backupAlreadyExists" in apply_choice
assert "Test-QiewerProgId" in apply_choice
assert "return" in apply_choice

assert "Capture-ReconcileState" in reconcile
assert "Restore-ReconcileState" in reconcile
assert re.search(r"for\s*\(\$index\s*=\s*\$changed\.Count\s*-\s*1", reconcile, re.I)

for guessed in ("Photoshop", "Applications\\Photos", "MSEdge", "AppX"):
    assert guessed not in reconcile + unselected

tail = SCRIPT[SCRIPT.rfind("if ($Mode"):]
assert "Reconcile-ManagedAssociations" in tail
assert "foreach ($extension in (Get-ExtensionList $PsdExtensions))" not in tail

print("PASS: association desired-state reconcile restores/removes only Qiewer-owned legacy choices and preserves explicit third-party defaults")
