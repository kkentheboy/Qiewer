#!/usr/bin/env python3
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
MAIN_PATH = ROOT / "src" / "main.cpp"
RUNTIME_PATH = ROOT / "src" / "compare_session_runtime.h"
SETTINGS_PATH = ROOT / "src" / "settings.cpp"
VERSION_CONTRACT = ROOT / "tools" / "test_compare_version_strip_contract.py"
FAMILY_CONTRACT = ROOT / "tools" / "test_compare_family_navigation_contract.py"


def matching(text: str, start: int, opening: str, closing: str) -> int:
    assert text[start] == opening
    depth = 0
    i = start
    in_string = False
    in_char = False
    escape = False
    line_comment = False
    block_comment = False
    while i < len(text):
        ch = text[i]
        nx = text[i + 1] if i + 1 < len(text) else ""
        if line_comment:
            if ch == "\n": line_comment = False
            i += 1; continue
        if block_comment:
            if ch == "*" and nx == "/": block_comment = False; i += 2; continue
            i += 1; continue
        if in_string:
            if escape: escape = False
            elif ch == "\\": escape = True
            elif ch == '"': in_string = False
            i += 1; continue
        if in_char:
            if escape: escape = False
            elif ch == "\\": escape = True
            elif ch == "'": in_char = False
            i += 1; continue
        if ch == "/" and nx == "/": line_comment = True; i += 2; continue
        if ch == "/" and nx == "*": block_comment = True; i += 2; continue
        if ch == '"': in_string = True; i += 1; continue
        if ch == "'": in_char = True; i += 1; continue
        if ch == opening: depth += 1
        elif ch == closing:
            depth -= 1
            if depth == 0: return i
        i += 1
    raise RuntimeError(f"unmatched {opening} at {start}")


def locate_function(text: str, name: str):
    for m in re.finditer(r"\b" + re.escape(name) + r"\s*\(", text):
        paren = text.find("(", m.start())
        try:
            pend = matching(text, paren, "(", ")")
        except RuntimeError:
            continue
        cursor = pend + 1
        while cursor < len(text) and text[cursor].isspace(): cursor += 1
        # consume common trailing qualifiers / return clauses until { or ;
        brace = text.find("{", cursor, min(len(text), cursor + 500))
        semi = text.find(";", cursor, min(len(text), cursor + 500))
        if brace < 0 or (semi >= 0 and semi < brace):
            continue
        line_start = text.rfind("\n", 0, m.start()) + 1
        # Include a preceding return-type line only when the name line starts with qualifiers,
        # otherwise the normal definition starts on this line.
        end = matching(text, brace, "{", "}") + 1
        while end < len(text) and text[end] in " \t\r": end += 1
        if end < len(text) and text[end] == "\n": end += 1
        return line_start, end
    return None


def remove_function(text: str, name: str, required: bool = True) -> str:
    found = locate_function(text, name)
    if not found:
        if required: raise RuntimeError(f"function not found: {name}")
        return text
    start, end = found
    return text[:start] + text[end:]


def replace_function(text: str, name: str, replacement: str) -> str:
    found = locate_function(text, name)
    if not found: raise RuntimeError(f"function not found for replacement: {name}")
    start, end = found
    indent = re.match(r"[ \t]*", text[start:]).group(0)
    repl = "\n".join(indent + line if line else line for line in replacement.strip("\n").splitlines()) + "\n"
    return text[:start] + repl + text[end:]


def remove_struct(text: str, name: str) -> str:
    m = re.search(r"(?m)^[ \t]*struct\s+" + re.escape(name) + r"\s*\{", text)
    if not m: raise RuntimeError(f"struct not found: {name}")
    brace = text.find("{", m.start())
    end = matching(text, brace, "{", "}") + 1
    while end < len(text) and text[end].isspace() and text[end] != "\n": end += 1
    if end < len(text) and text[end] == ";": end += 1
    if end < len(text) and text[end] == "\n": end += 1
    return text[:m.start()] + text[end:]


def remove_case(text: str, label: str) -> str:
    m = re.search(r"(?m)^\s*case\s+" + re.escape(label) + r"\s*:\s*$", text)
    if not m: return text
    indent = re.match(r"\s*", m.group(0)).group(0)
    nxt = re.search(r"(?m)^" + re.escape(indent) + r"(?:case\s+[^:]+:|default\s*:)", text[m.end():])
    if not nxt: raise RuntimeError(f"next case not found after {label}")
    end = m.end() + nxt.start()
    return text[:m.start()] + text[end:]


def remove_lines_containing(text: str, needles) -> str:
    out = []
    for line in text.splitlines(keepends=True):
        if any(n in line for n in needles):
            continue
        out.append(line)
    return "".join(out)


def show_banned(text: str, name: str, tokens):
    hits = []
    for no, line in enumerate(text.splitlines(), 1):
        if any(token in line for token in tokens):
            hits.append((no, line.strip()))
    if hits:
        print(f"BANNED TOKENS REMAIN in {name}:")
        for no, line in hits[:80]: print(f"  {no}: {line}")
    return hits


main = MAIN_PATH.read_text(encoding="utf-8")
runtime = RUNTIME_PATH.read_text(encoding="utf-8")
settings = SETTINGS_PATH.read_text(encoding="utf-8")

# Runtime: the version display collection is retired. Explicit family navigation remains.
runtime = remove_struct(runtime, "CompareVersionItem")
for name in ("VersionItems", "VersionStripActive", "ClearVersionItems", "CommitVersionItems"):
    runtime = remove_function(runtime, name)
runtime = remove_lines_containing(runtime, ("versionItems_", "versionStripActive_"))

# main.cpp: keep a neutral A/B/C/D badge helper, but remove the version-strip UI and its interaction/prefetch authority.
main = main.replace("CompareVersionStripRoleBadge", "ComparePaneRoleBadge")
main = remove_lines_containing(main, (
    "using fasticc::CompareVersionItem;",
    "kCompareVersionStripStripHeight",
))
strip_functions = (
    "CompareVersionStripVisible", "CompareVersionStripBaseRect", "CompareVersionStripRect",
    "CompareVersionStripCellSize", "InvalidateCompareVersionStripRect", "InvalidateCompareVersionStripVisuals",
    "CompareVersionStripSlotCount", "CompareVersionStripWindowStart", "CompareVersionStripIndexFromPoint",
    "CompareVersionStripCellRect", "CompareVersionStripAnyRoleForPath", "CompareVersionStripVisibleRoleForPath",
    "CompareVersionStripPendingRoleForPath", "CompareVersionStripContainsPoint", "QueueCompareVersionStripPrefetch",
    "CancelCompareVersionStripPointerInteraction", "ClearCompareVersionStrip", "RefreshCompareVersionStripAfterPaneLoad",
    "RemovePathFromCompareVersionStrip", "ActivateCompareVersionItemInPane", "HandleCompareVersionStripWheel",
    "BeginCompareVersionStripInteraction", "UpdateCompareVersionStripMouseMove", "EndCompareVersionStripInteraction",
    "DrawCompareVersionStrip", "RebuildCompareVersionStrip", "CompareVersionDisplayLabel",
)
for name in strip_functions:
    main = remove_function(main, name, required=False)

# Pane filename labels remain, but are derived only from that pane's current filename/path.
main = replace_function(main, "CompareRuleSuffixForFilename", r'''
std::wstring CompareRuleSuffixForFilename(const std::wstring& filename) const {
    if (filename.empty()) return {};
    const auto descriptor = fasticc::DescribeCompareFamilyPath(filename);
    if (!descriptor.explicitVariant) return {};
    if (!descriptor.variantLabel.empty()) return descriptor.variantLabel;
    return descriptor.variantKey;
}
''')

# Convert the role badge block from family/strip-gated display to current-pane suffix display.
marker = "const auto familyDescriptor =\n                        fasticc::DescribeCompareFamilyPath(compareSession_.PanePath()[index]);"
pos = main.find(marker)
if pos < 0:
    raise RuntimeError("compare pane role-label marker not found")
block_start = main.rfind("                if (workspaceMode_ == WorkspaceMode::Compare) {", 0, pos)
if block_start < 0: raise RuntimeError("compare pane role-label if block not found")
brace = main.find("{", block_start)
block_end = matching(main, brace, "{", "}") + 1
replacement = '''                if (workspaceMode_ == WorkspaceMode::Compare) {
                    const std::wstring paneLetter = ComparePaneRoleBadge(visualRole);
                    const std::wstring suffix = CompareRuleSuffixForFilename(compareSession_.PanePath()[index]);
                    role = suffix.empty() ? paneLetter : paneLetter + L"_" + suffix;
                }'''
main = main[:block_start] + replacement + main[block_end:]

# Strip-only residual call sites are intentionally removed or simplified. The static scan below
# will stop before commit if a structural/multiline call still survives.
main = main.replace("if (CompareVersionStripVisible()) InvalidateCompareVersionStripVisuals();", "")
main = main.replace("if (CompareVersionStripVisible()) DrawCompareVersionStrip();", "")
main = main.replace("if (CompareVersionStripVisible()) moveAbove(CompareVersionStripRect());", "")
main = main.replace(" || CompareVersionStripContainsPoint(x, y)", "")
main = main.replace(" || CompareVersionStripContainsPoint(clientPoint.x, clientPoint.y)", "")
main = main.replace(" || CompareVersionStripContainsPoint(point.x, point.y)", "")
main = main.replace(" && !CompareVersionStripVisible()", "")
main = main.replace(" && CompareVersionStripVisible()", " && false")
main = remove_lines_containing(main, (
    "ClearCompareVersionStrip();", "InvalidateCompareVersionStripVisuals();",
    "QueueCompareVersionStripPrefetch();", "RefreshCompareVersionStripAfterPaneLoad(",
    "RemovePathFromCompareVersionStrip(", "CancelCompareVersionStripPointerInteraction(",
    "compareVersionStripPressedIndex_", "compareVersionStripDragging_", "compareVersionStripHoverIndex_",
    "compareVersionStripSelectedIndex_", "compareVersionStripCenterIndex_", "compareVersionStripPressPoint_",
    "compareVersionStripDragPoint_",
))

# Help/product copy: remove automatic pairing and version-strip claims while preserving ordinary Compare guidance.
old_help = (
    '    L"• 进入对比：保留当前图片，并按智能原图组匹配同源版本；优先识别 __00_original / __01_v72 这类编号版本，也兼容 a / a_1 / a_final。\\r\\n"\n'
    '    L"• 任务栏右键 Qiewer 可把资源管理器中的图片追加到当前对比的空分栏；对比最多显示 4 个分栏。\\r\\n"\n'
    '    L"• Ctrl + ← / →——直接切换上一张原图组 / 下一张原图组，例如从 a / a_1 / a_final 一次跳到 b 组，再自动匹配 b 的同组版本。\\r\\n"\n'
)
new_help = (
    '    L"• 进入对比：保留当前图片；不会自动扫描或关联同目录的其他版本。\\r\\n"\n'
    '    L"• 任务栏右键 Qiewer 可把资源管理器中的图片追加到当前对比的空分栏；对比最多显示 4 个分栏。\\r\\n"\n'
    '    L"• Ctrl + ← / →——执行显式成组导航；只在按键时按当前分栏关系寻找对应图片，不建立或保存版本集合。\\r\\n"\n'
)
if old_help not in settings: raise RuntimeError("old Compare help intro not found")
settings = settings.replace(old_help, new_help, 1)
strip_help = (
    '    L"版本展示区\\r\\n"\n'
    '    L"• 只有识别到同一原图的版本对比时才显示；底部工具栏上方列出当前原图组的全部图片版本，不保存临时会话素材。\\r\\n"\n'
    '    L"• 无版本后缀的文件显示为“原图”；其他项目显示识别到的版本后缀。\\r\\n"\n'
    '    L"• 把版本展示区缩略图拖到目标分栏并松开——替换该分栏；单击只选中，不更换分栏内容。\\r\\n"\n'
)
if strip_help not in settings: raise RuntimeError("version strip help block not found")
settings = settings.replace(strip_help, "", 1)
settings = settings.replace(
    '    L"• 收藏夹与版本展示区职责独立；版本展示区只在版本对比时出现，不保存或累积收藏素材。\\r\\n\\r\\n"',
    '    L"• 收藏夹只保存用户主动加入的临时图片，不会从 Compare 自动收集同源文件。\\r\\n\\r\\n"', 1)
settings = settings.replace(
    '    L"• 对比：按住 H——黑红差异热力图，松开恢复；Ctrl+← / Ctrl+→——上一张原图组 / 下一张原图组；裁剪旋转时 Shift——15° 吸附。模式内确认 / 退出类安全键保持固定。\\r\\n";',
    '    L"• 对比：按住 H——黑红差异热力图，松开恢复；Ctrl+← / Ctrl+→——显式成组导航；裁剪旋转时 Shift——15° 吸附。模式内确认 / 退出类安全键保持固定。\\r\\n";', 1)

# Replace old contracts with retirement contracts. They intentionally allow explicit on-demand family navigation,
# but prohibit automatic version collections/display/prefetch and require current-pane-only suffix labels.
VERSION_CONTRACT.write_text(r'''#!/usr/bin/env python3
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / "src/main.cpp").read_text(encoding="utf-8")
RUNTIME = (ROOT / "src/compare_session_runtime.h").read_text(encoding="utf-8")
SETTINGS = (ROOT / "src/settings.cpp").read_text(encoding="utf-8")
THUMBNAIL = (ROOT / "thumbnail/QiewerThumbnail.cpp").read_text(encoding="utf-8")

fail=[]
def need(ok,msg):
    if not ok: fail.append(msg)

for token in (
    "CompareVersionStrip", "CompareVersionItem", "VersionItems()", "VersionStripActive()",
    "QueueCompareVersionStripPrefetch", "RebuildCompareVersionStrip",
):
    need(token not in MAIN and token not in RUNTIME, f"retired automatic version-display authority remains: {token}")
for text in ("版本展示区", "智能原图组"):
    need(text not in SETTINGS, f"retired automatic version-group help remains: {text}")
need("std::wstring CompareRuleSuffixForFilename(const std::wstring& filename) const" in MAIN,
     "current-pane suffix label helper missing")
need("DescribeCompareFamilyPath(filename)" in MAIN,
     "pane suffix is not derived from the current filename itself")
need("PrefixRuleActive()" not in MAIN[MAIN.index("std::wstring CompareRuleSuffixForFilename"):MAIN.index("struct CompareFilenamePresentation")],
     "pane suffix still depends on a version-group activation state")
need("role = suffix.empty() ? paneLetter : paneLetter + L\"_\" + suffix;" in MAIN,
     "compare pane badge no longer exposes its own filename suffix")
need("constexpr std::size_t kStartupCompareMaximumItems = 4u;" in MAIN,
     "ordinary startup Compare is not limited to four visible panes")
need("paths.size() < 4u" in THUMBNAIL, "Explorer Compare no longer respects the four-pane bound")
for token in ("ComparePoolItem", "comparePoolItems_", "comparePoolSession_", "对比临时区"):
    need(token not in MAIN and token not in SETTINGS, f"retired hidden compare pool returned: {token}")

if fail:
    print("COMPARE VERSION RETIREMENT CONTRACT FAILED")
    for item in fail: print("-", item)
    sys.exit(1)
print("COMPARE VERSION RETIREMENT CONTRACT PASS")
''', encoding="utf-8")

FAMILY_CONTRACT.write_text(r'''#!/usr/bin/env python3
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / 'src/main.cpp').read_text(encoding='utf-8')
FAMILY = (ROOT / 'src/compare_family.cpp').read_text(encoding='utf-8')
SETTINGS = (ROOT / 'src/settings.cpp').read_text(encoding='utf-8')
fail=[]
def need(ok,msg):
    if not ok: fail.append(msg)

# Explicit Ctrl+arrow navigation remains an on-demand Compare action. It must not own a persistent version strip.
need('NavigateCompareFamily(key == VK_LEFT ? -1 : 1);' in MAIN,
     'explicit Ctrl+arrow grouped navigation was unintentionally removed')
need('void NavigateSingleComparePane(int direction)' in MAIN,
     'ordinary single-pane navigation missing')
need('CompareVersionStrip' not in MAIN and 'VersionItems()' not in MAIN,
     'explicit navigation is still coupled to retired version-display state')
need('DescribeCompareFamilyPath(filename)' in MAIN,
     'pane filename suffix is not derived locally from the current pane filename')
need('PrefixRuleActive()' not in MAIN[MAIN.index('std::wstring CompareRuleSuffixForFilename'):MAIN.index('struct CompareFilenamePresentation')],
     'pane label still requires family activation')
need('不建立或保存版本集合' in SETTINGS,
     'help does not state that explicit grouped navigation creates no persistent version collection')

if fail:
    print('COMPARE FAMILY NAVIGATION CONTRACT FAILED')
    for item in fail: print('-', item)
    sys.exit(1)
print('COMPARE FAMILY NAVIGATION CONTRACT PASS')
''', encoding="utf-8")

MAIN_PATH.write_text(main, encoding="utf-8")
RUNTIME_PATH.write_text(runtime, encoding="utf-8")
SETTINGS_PATH.write_text(settings, encoding="utf-8")

# Fail before any commit if structural residue remains. The workflow log becomes the next exact cleanup list.
banned = ("CompareVersionStrip", "CompareVersionItem", "VersionItems()", "VersionStripActive()")
hits = []
hits += show_banned(main, "src/main.cpp", banned)
hits += show_banned(runtime, "src/compare_session_runtime.h", banned)
if hits:
    sys.exit(2)
print("PR00 deterministic cleanup transform completed")
