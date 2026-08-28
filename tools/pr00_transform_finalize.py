#!/usr/bin/env python3
from pathlib import Path
import re
import sys

root = Path(__file__).resolve().parents[1]
main_path = root / "src" / "main.cpp"
text = main_path.read_text(encoding="utf-8")

# Compatibility cleanup only: an older transform parser could leave this exact
# malformed retired helper behind. A clean transform leaves zero residues; one is
# safe to remove here. Multiple residues mean the transform is not trustworthy.
pattern = re.compile(
    r'(?ms)^[ \t]*bool\s+false\s+const\s+noexcept\s*\{\s*'
    r'return\s+compareSession_\.PrefixRuleActive\(\)\s*&&\s*'
    r'compareSession_\.VersionStripActive\(\)\s*&&\s*'
    r'workspaceMode_\s*==\s*WorkspaceMode::Compare\s*&&\s*'
    r'compareSession_\.VersionItems\(\)\.size\(\)\s*>=\s*2u;\s*\}\s*'
)
all_matches = list(pattern.finditer(text))
if len(all_matches) > 1:
    print(f"PR00 finalize found multiple retired visibility residues: {len(all_matches)}")
    sys.exit(2)
if all_matches:
    text = pattern.sub('', text, count=1)
    print("PR00 finalize removed legacy visibility residue")
else:
    print("PR00 finalize: clean transform required no residue fallback")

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
