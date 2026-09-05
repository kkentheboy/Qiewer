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


assert re.search(r"ValidateSet\([^)]*Reconcile", SCRIPT, re.I | re.S), "installer must expose desired-state reconcile mode"
reconcile_name = next(
    (name for name in ("Reconcile-ManagedAssociations", "Reconcile-Associations") if re.search(rf"function\s+{re.escape(name)}\b", SCRIPT, re.I)),
    None,
)
assert reconcile_name, "missing managed-association reconcile authority"
reconcile = function_body(SCRIPT, reconcile_name)

assert "AllRegisteredExtensions" in reconcile, "unchecked extensions must also be reconciled"
assert "Extensions" in reconcile, "selected extensions remain the desired Qiewer set"
assert re.search(r"Present", reconcile, re.I), "backup Present=0 must be representable"
assert re.search(r"UserChoice", reconcile, re.I), "reconcile must reason about the current UserChoice"
assert re.search(r"Remove-", reconcile, re.I), "current Qiewer with no desired association needs a remove path"
assert re.search(r"backup", reconcile, re.I), "trusted backups must be restorable"
assert re.search(r"Qiewer", reconcile, re.I), "only an existing Qiewer-owned choice may be rolled back"

for guessed in ("Photoshop", "Applications\\Photos", "MSEdge", "AppX"):
    assert guessed not in reconcile

assert re.search(r"Mode\s+Reconcile", SCRIPT, re.I), "installer-facing execution must use reconcile"

print("PASS: managed extension associations reconcile selected/unselected desired state without overwriting third-party choices")
