#!/usr/bin/env python3
from pathlib import Path
import re
import sys

root = Path(__file__).resolve().parents[1]
main_path = root / "src" / "main.cpp"
text = main_path.read_text(encoding="utf-8")

# The transform deliberately rewrites residual call sites after removing retired
# helpers. If the definition locator misses the zero-argument visibility helper,
# that rewrite can leave `bool false const noexcept { ... }`. Remove only the
# exact retired body; any other malformed residue is left for contract/build to catch.
pattern = re.compile(
    r'(?ms)^[ \t]*bool\s+false\s+const\s+noexcept\s*\{\s*'
    r'return\s+compareSession_\.PrefixRuleActive\(\)\s*&&\s*'
    r'compareSession_\.VersionStripActive\(\)\s*&&\s*'
    r'workspaceMode_\s*==\s*WorkspaceMode::Compare\s*&&\s*'
    r'compareSession_\.VersionItems\(\)\.size\(\)\s*>=\s*2u;\s*\}\s*'
)
text, count = pattern.subn('', text, count=1)
if count != 1:
    print(f"PR00 finalize expected exactly one retired visibility residue, found {count}")
    sys.exit(2)

main_path.write_text(text, encoding="utf-8")

banned = ("CompareVersionStrip", "CompareVersionItem", "VersionItems()", "VersionStripActive()")
hits = []
for path in (main_path, root / "src" / "compare_session_runtime.h"):
    for no, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        if any(token in line for token in banned):
            hits.append((path.relative_to(root), no, line.strip()))
if hits:
    print("PR00 FINALIZE BANNED TOKENS REMAIN")
    for path, no, line in hits[:80]:
        print(f"  {path}:{no}: {line}")
    sys.exit(3)

print("PR00 transform finalize PASS")
