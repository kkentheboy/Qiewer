#!/usr/bin/env python3
from pathlib import Path

path = Path(__file__).with_name("pr00_retire_compare_versions.py")
s = path.read_text(encoding="utf-8")

start = s.index("def locate_function(text: str, name: str):")
end = s.index("\ndef remove_function", start)
new_locator = '''def locate_function(text: str, name: str):
    # Only consider lines where the requested name appears after a plausible C++
    # return type/qualifier. Continuation lines from multiline expressions are
    # explicitly rejected so ordinary Compare control flow cannot be removed.
    pattern = re.compile(
        r"(?m)^[ \\t]*[^\\n;{}]*\\b" + re.escape(name) + r"[ \\t]*\\("
    )
    for m in pattern.finditer(text):
        line = m.group(0)
        prefix = line[:line.rfind(name)].strip()
        if not prefix or prefix.startswith(("if ", "for ", "while ", "switch ", "return ", "else ")):
            continue
        # Function definitions may contain namespaces/templates/pointer or reference
        # declarators, but not expression operators/member access from a call site.
        if "." in prefix or "->" in prefix or any(token in prefix for token in ("=", "!", "&&", "||", "?", "+", "/", "%")):
            continue
        name_pos = text.find(name, m.start(), m.end())
        paren = text.find("(", name_pos)
        pend = matching(text, paren, "(", ")")
        cursor = pend + 1
        while cursor < len(text) and text[cursor].isspace(): cursor += 1
        brace = text.find("{", cursor, min(len(text), cursor + 500))
        semi = text.find(";", cursor, min(len(text), cursor + 500))
        if brace < 0 or (semi >= 0 and semi < brace):
            continue
        line_start = m.start()
        end = matching(text, brace, "{", "}") + 1
        while end < len(text) and text[end] in " \\t\\r": end += 1
        if end < len(text) and text[end] == "\\n": end += 1
        return line_start, end
    return None


def replace_calls(text: str, name: str, replacement: str) -> str:
    pattern = re.compile(r"\\b" + re.escape(name) + r"\\s*\\(")
    cursor = 0
    while True:
        m = pattern.search(text, cursor)
        if not m: break
        paren = text.find("(", m.start())
        pend = matching(text, paren, "(", ")")
        text = text[:m.start()] + replacement + text[pend + 1:]
        cursor = m.start() + len(replacement)
    return text
'''
s = s[:start] + new_locator + s[end:]

s = s.replace(
    'runtime = remove_lines_containing(runtime, ("versionItems_", "versionStripActive_"))',
    'runtime = runtime.replace("    std::vector<CompareVersionItem> versionItems_;\\n", "")\n'
    'runtime = runtime.replace("    bool versionStripActive_=false, directRecallSession_=false, recallValid_=false;", "    bool directRecallSession_=false, recallValid_=false;")'
)

s = s.replace(
    'main = main.replace("CompareVersionStripRoleBadge", "ComparePaneRoleBadge")',
    'main = main.replace("CompareVersionStripRoleBadge", "ComparePaneRoleBadge")\n'
    'main = main.replace("CompareVersionStripAnyRoleForPath", "CompareAnyRoleForPath")\n'
    'main = main.replace("CompareVersionStripPendingRoleForPath", "ComparePendingRoleForPath")'
)

s = s.replace(
    '"CompareVersionStripCellRect", "CompareVersionStripAnyRoleForPath", "CompareVersionStripVisibleRoleForPath",\n'
    '    "CompareVersionStripPendingRoleForPath", "CompareVersionStripContainsPoint", "QueueCompareVersionStripPrefetch",',
    '"CompareVersionStripCellRect", "CompareVersionStripVisibleRoleForPath",\n'
    '    "CompareVersionStripContainsPoint", "CompareVersionStripRevealZoneContainsPoint",\n'
    '    "CompareVersionStripStationaryHoldZoneContainsPoint", "QueueCompareVersionStripPrefetch",'
)

needle = 'for name in strip_functions:\n    main = remove_function(main, name, required=False)\n'
insert = needle + '''

# Strip helpers that survive only as call sites are replaced by neutral expressions.
for name in (
    "CompareVersionStripVisible", "CompareVersionStripContainsPoint",
    "CompareVersionStripRevealZoneContainsPoint", "CompareVersionStripStationaryHoldZoneContainsPoint",
    "HandleCompareVersionStripWheel", "BeginCompareVersionStripInteraction",
    "UpdateCompareVersionStripMouseMove", "EndCompareVersionStripInteraction",
):
    main = replace_calls(main, name, "false")
for name in ("CompareVersionStripRect", "CompareVersionStripBaseRect"):
    main = replace_calls(main, name, "D2D1::RectF()")
for name in (
    "InvalidateCompareVersionStripRect", "InvalidateCompareVersionStripVisuals",
    "QueueCompareVersionStripPrefetch", "ClearCompareVersionStrip",
    "RefreshCompareVersionStripAfterPaneLoad", "RemovePathFromCompareVersionStrip",
    "CancelCompareVersionStripPointerInteraction", "DrawCompareVersionStrip",
    "RebuildCompareVersionStrip",
):
    main = replace_calls(main, name, "(void)0")
'''
if needle not in s:
    raise SystemExit("strip function loop marker not found")
s = s.replace(needle, insert, 1)

start2 = s.index('main = remove_lines_containing(main, (\n    "ClearCompareVersionStrip();"')
end2 = s.index('))\n\n# Help/product copy', start2) + 3
s = s[:start2] + s[end2:]

path.write_text(s, encoding="utf-8")
print("PR00 transform parser fix applied")
