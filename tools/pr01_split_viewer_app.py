from __future__ import annotations

from pathlib import Path
import json
import re

ROOT = Path(__file__).resolve().parents[1]
MAIN_PATH = ROOT / "src" / "main.cpp"
CMAKE_PATH = ROOT / "CMakeLists.txt"
TOOLS_DIR = ROOT / "tools"
DOC_PATH = ROOT / "docs" / "VIEWER_APP_RESPONSIBILITY_MAP.md"
CONTRACT_PATH = ROOT / "tools" / "test_viewer_app_physical_split_contract.py"
SELF = Path(__file__).resolve()

GROUPS = {
    "chrome": [
        "ContextPopupItemAtPoint", "ContextPopupItemRect", "InvalidateContextPopupItem",
        "ContextPopupContentHeight", "CloseContextPopup", "ShowRoundedContextPopup",
        "SubclassToolbarButton", "SetHoveredButton", "RecreateTimelineTextFormat",
        "Ui", "UiF", "ApplyToolbarFonts", "RecreateToolbarFonts", "CreateOwnerButton",
        "AddToolbarTooltip", "CreateToolbarTooltips", "UpdateTooltipText",
        "RefreshContextTooltips", "CreateToolbarButtons", "ToolbarPanelBaseRect",
        "ToolbarPanelRect", "ToolbarAutoHideEasedProgress", "ToolbarVisuallyRevealed",
        "ToolbarAutoHideEligible", "ToolbarCursorAutoHideEligible",
        "ToolbarInteractionOwnsFocusOrCapture", "ToolbarRevealZoneContainsPoint",
        "ToolbarStationaryHoldZoneContainsPoint", "CancelToolbarAutoHideIdleTimer",
        "ScheduleToolbarAutoHideAfterIdle", "HandleToolbarAutoHideIdleTimer",
    ],
    "edit": [
        "UpdateRedactControlText", "ShowRedactFillMenu", "RedactBrushRadiusFromSlider",
        "SetRedactBrushDiameterPercent", "RedactBrushPercentFromSliderX", "SetRedactTool",
        "EnsureRedactBrushPreviewPoint", "BeginRedactBrushSizeScrub",
        "UpdateRedactBrushSizeScrub", "EndRedactBrushSizeScrub", "EnsureRedactControls",
        "EnsureEditorWorkspaceControls", "EditorToolRailRect", "EditorToolRailAnimatedRect",
        "EditorOptionDesiredWidthDip", "EditorOptionPanelRect", "EditorHistoryPanelRect",
        "EditHistoryMaximumScroll", "HandleEditHistoryClick", "HandleEditHistoryWheel",
        "EditorChromeContainsPoint",
    ],
    "pdf": [
        "CommitPdfPageEdit", "RevertPdfPageEdit", "EnsurePdfControls",
        "PdfSelectionOptionPanelRect", "PdfSearchPanelRect", "DrawPdfWorkspaceChrome",
        "PdfToolbarUsesTwoRows",
    ],
    "sequence": [
        "EnsureSequenceControls", "SequenceActive", "SequencePlaying", "CurrentSourceIsGif",
        "SequenceUsesEmbeddedAnimation", "EmbeddedAnimationFrameStartMs",
        "ResetEmbeddedAnimationSequenceState", "SameSequenceFrames",
        "PathBelongsToRetainedSequence", "RefreshSequenceAvailability",
        "InvalidateRetainedSequenceCacheIfUnrelated", "CurrentToolbarHeight",
    ],
    "compare": ["EnsureCompareControls"],
}

FRAGMENT_PATHS = {
    group: ROOT / "src" / f"viewer_app_{group}.inc" for group in GROUPS
}


def mask_cpp(text: str) -> str:
    out = list(text)
    n = len(text)
    i = 0

    def blank(a: int, b: int) -> None:
        for j in range(a, b):
            if out[j] != "\n":
                out[j] = " "

    while i < n:
        if text.startswith("//", i):
            end = text.find("\n", i + 2)
            if end < 0:
                end = n
            blank(i, end)
            i = end
            continue
        if text.startswith("/*", i):
            end = text.find("*/", i + 2)
            end = n if end < 0 else end + 2
            blank(i, end)
            i = end
            continue

        raw = re.match(r'(?:u8|u|U|L)?R"([^\s()\\]{0,16})\(', text[i:])
        if raw:
            delim = raw.group(1)
            start_len = raw.end()
            terminator = ")" + delim + '"'
            end = text.find(terminator, i + start_len)
            end = n if end < 0 else end + len(terminator)
            blank(i, end)
            i = end
            continue

        if text[i] in ('"', "'"):
            quote = text[i]
            start = i
            i += 1
            escaped = False
            while i < n:
                ch = text[i]
                if escaped:
                    escaped = False
                elif ch == "\\":
                    escaped = True
                elif ch == quote:
                    i += 1
                    break
                i += 1
            blank(start, i)
            continue
        i += 1
    return "".join(out)


def find_matching(masked: str, opening: int, left: str, right: str) -> int:
    if opening < 0 or opening >= len(masked) or masked[opening] != left:
        raise RuntimeError(f"invalid {left} opening at {opening}")
    depth = 0
    for pos in range(opening, len(masked)):
        ch = masked[pos]
        if ch == left:
            depth += 1
        elif ch == right:
            depth -= 1
            if depth == 0:
                return pos
    raise RuntimeError(f"unmatched {left} at {opening}")


def viewer_class_bounds(text: str) -> tuple[int, int]:
    masked = mask_cpp(text)
    marker = "class ViewerApp {"
    start = masked.find(marker)
    if start < 0:
        raise RuntimeError("class ViewerApp not found")
    if masked.find(marker, start + 1) >= 0:
        raise RuntimeError("multiple ViewerApp class definitions found")
    brace = masked.find("{", start, start + len(marker) + 4)
    close = find_matching(masked, brace, "{", "}")
    tail = masked[close + 1:close + 8]
    if ";" not in tail:
        raise RuntimeError("ViewerApp class closing semicolon not found")
    return start, close


def method_definition_span(text: str, name: str) -> tuple[int, int] | None:
    class_start, class_close = viewer_class_bounds(text)
    masked = mask_cpp(text)
    pattern = re.compile(rf"(?m)^    [^\n{{}};]*\b{re.escape(name)}\s*\(")
    spans: list[tuple[int, int]] = []
    for match in pattern.finditer(masked, class_start, class_close):
        line_start = match.start()
        line_end = masked.find("\n", line_start)
        if line_end < 0:
            line_end = class_close
        line = masked[line_start:line_end]
        name_pos = line.find(name)
        prefix = line[:name_pos]
        # Strict member-definition guard. Calls/expressions are not candidates.
        if any(token in prefix for token in (".", "->", "=", "!", "&&", "||", "?")):
            continue
        open_paren = masked.find("(", line_start + name_pos + len(name), class_close)
        if open_paren < 0:
            continue
        close_paren = find_matching(masked, open_paren, "(", ")")
        cursor = close_paren + 1
        while cursor < class_close and masked[cursor].isspace():
            cursor += 1
        while cursor < class_close and masked[cursor] not in "{;":
            cursor += 1
        if cursor >= class_close or masked[cursor] == ";":
            continue
        body_close = find_matching(masked, cursor, "{", "}")
        end = body_close + 1
        while end < len(text) and text[end] in " \t":
            end += 1
        if end < len(text) and text[end] == "\r":
            end += 1
        if end < len(text) and text[end] == "\n":
            end += 1
        spans.append((line_start, end))
    if not spans:
        return None
    if len(spans) != 1:
        raise RuntimeError(f"{name}: expected exactly one inline definition, found {len(spans)}")
    return spans[0]


def referenced_by_existing_contract(name: str) -> bool:
    token = re.compile(rf"\b{re.escape(name)}\b")
    for path in TOOLS_DIR.rglob("*.py"):
        if path.resolve() == SELF or path == CONTRACT_PATH:
            continue
        try:
            body = path.read_text(encoding="utf-8")
        except UnicodeDecodeError:
            continue
        if token.search(body):
            return True
    return False


def add_cmake_fragments(cmake: str, fragment_relpaths: list[str]) -> str:
    source_anchor = "    add_executable(Qiewer WIN32\n        src/main.cpp\n"
    if source_anchor not in cmake:
        raise RuntimeError("Qiewer add_executable source anchor not found")

    prop_block = (
        "    # PR01: ViewerApp remains one composition-root class. These files are private\n"
        "    # implementation fragments included inside the class, not independent owners/TUs.\n"
        "    set_source_files_properties(\n"
        + "".join(f"        {path}\n" for path in fragment_relpaths)
        + "        PROPERTIES HEADER_FILE_ONLY TRUE)\n\n"
    )
    cmake = cmake.replace("    add_executable(Qiewer WIN32\n", prop_block + "    add_executable(Qiewer WIN32\n", 1)
    cmake = cmake.replace(
        source_anchor,
        "    add_executable(Qiewer WIN32\n        src/main.cpp\n"
        + "".join(f"        {path}\n" for path in fragment_relpaths),
        1,
    )

    test_anchor = (
        "    add_test(NAME QiewerArchitectureOwnershipContract\n"
        "        COMMAND \"${Python3_EXECUTABLE}\" \"${CMAKE_CURRENT_SOURCE_DIR}/tools/test_architecture_ownership_contract.py\")\n"
    )
    if test_anchor not in cmake:
        raise RuntimeError("architecture test anchor not found")
    new_test = (
        test_anchor
        + "    add_test(NAME QiewerViewerAppPhysicalSplitContract\n"
        + "        COMMAND \"${Python3_EXECUTABLE}\" \"${CMAKE_CURRENT_SOURCE_DIR}/tools/test_viewer_app_physical_split_contract.py\")\n"
    )
    return cmake.replace(test_anchor, new_test, 1)


def write_contract(fragment_relpaths: list[str]) -> None:
    rel_json = json.dumps(fragment_relpaths, ensure_ascii=False)
    contract = f'''from pathlib import Path\nimport re\n\nROOT = Path(__file__).resolve().parents[1]\nMAIN = (ROOT / "src" / "main.cpp").read_text(encoding="utf-8")\nCMAKE = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")\nFRAGMENTS = {rel_json}\n\ntexts = {{path: (ROOT / path).read_text(encoding="utf-8") for path in FRAGMENTS}}\nfor path in FRAGMENTS:\n    assert path in CMAKE, f"ViewerApp fragment missing from CMake source list: {{path}}"\n    assert f'#include "{{Path(path).name}}"' in MAIN, f"ViewerApp fragment not included by main.cpp: {{path}}"\nassert "HEADER_FILE_ONLY TRUE" in CMAKE, "ViewerApp fragments must not become independent translation units"\n\nmoved = []\nfor path, text in texts.items():\n    names = re.findall(r"^// PR01_MOVED: ([A-Za-z_][A-Za-z0-9_]*)$", text, re.MULTILINE)\n    assert names, f"ViewerApp fragment has no moved-symbol markers: {{path}}"\n    moved.extend((name, path) for name in names)\n\nassert len(moved) >= 24, f"physical split too small: only {{len(moved)}} moved methods"\nassert len({{path for _, path in moved}}) >= 3, "ViewerApp split must cover at least three responsibility groups"\nassert len({{name for name, _ in moved}}) == len(moved), "duplicate moved method marker"\n\ndef definition_like_count(text: str, name: str) -> int:\n    pattern = re.compile(rf"(?m)^    [^\\n{{}};]*\\b{{re.escape(name)}}\\s*\\(")\n    return len(pattern.findall(text))\n\njoined = "\\n".join(texts.values())\nfor name, path in moved:\n    assert definition_like_count(MAIN, name) == 0, f"moved ViewerApp definition still lives in main.cpp: {{name}}"\n    count = sum(definition_like_count(text, name) for text in texts.values())\n    assert count == 1, f"moved ViewerApp definition count is {{count}}: {{name}}"\n\n# Authority/state stays in the composition root; PR01 is implementation movement only.\nfor owner in (\n    "fasticc::ViewerPipelineRuntime viewerPipeline_;",\n    "fasticc::CompareSessionRuntime compareSession_;",\n    "fasticc::PdfSessionRuntime pdfRuntime_;",\n    "fasticc::EditWorkspaceRuntime editWorkspaceRuntime_;",\n    "fasticc::RecipeSaveRuntime recipeSave_;",\n):\n    assert owner in MAIN, f"runtime owner moved out of ViewerApp: {{owner}}"\n    assert owner not in joined, f"runtime owner duplicated into ViewerApp fragment: {{owner}}"\n\nfor forbidden in ("ViewerController", "ApplicationController"):\n    assert forbidden not in joined, f"forbidden replacement controller introduced: {{forbidden}}"\n\nfor temporary in (\n    ROOT / ".github" / "workflows" / "pr01-audit.yml",\n    ROOT / ".github" / "workflows" / "pr01-transform.yml",\n    ROOT / "tools" / "pr01_split_viewer_app.py",\n):\n    assert not temporary.exists(), f"temporary PR01 tooling leaked into product tree: {{temporary.relative_to(ROOT)}}"\n\nprint(f"PASS: ViewerApp physical split contract ({{len(moved)}} methods / {{len(texts)}} responsibility fragments)")\n'''
    CONTRACT_PATH.write_text(contract, encoding="utf-8")


def main() -> None:
    original = MAIN_PATH.read_text(encoding="utf-8")
    original_line_count = original.count("\n") + 1

    selected: dict[str, list[tuple[str, tuple[int, int]]]] = {}
    skipped_contract: list[str] = []
    missing: list[str] = []
    for group, names in GROUPS.items():
        for name in names:
            if referenced_by_existing_contract(name):
                skipped_contract.append(name)
                continue
            span = method_definition_span(original, name)
            if span is None:
                missing.append(name)
                continue
            selected.setdefault(group, []).append((name, span))

    total = sum(len(items) for items in selected.values())
    if total < 24:
        raise RuntimeError(
            f"not enough contract-safe ViewerApp methods for physical split: {total}; "
            f"contract-skipped={len(skipped_contract)} missing={missing}"
        )
    if len(selected) < 3:
        raise RuntimeError(f"physical split covers only {len(selected)} responsibility groups")

    # Verify no overlapping spans, then remove exact definitions from bottom to top.
    all_items: list[tuple[int, int, str, str]] = []
    for group, items in selected.items():
        for name, (start, end) in items:
            all_items.append((start, end, group, name))
    all_items.sort()
    for left, right in zip(all_items, all_items[1:]):
        if left[1] > right[0]:
            raise RuntimeError(f"overlapping method spans: {left[3]} / {right[3]}")

    fragments: dict[str, list[tuple[int, str, str]]] = {group: [] for group in selected}
    for start, end, group, name in all_items:
        fragments[group].append((start, name, original[start:end].rstrip() + "\n"))

    transformed = original
    for start, end, _, _ in sorted(all_items, reverse=True):
        transformed = transformed[:start] + transformed[end:]

    # Append the private implementation fragments at the end of the same class.
    _, class_close = viewer_class_bounds(transformed)
    fragment_names = [f"viewer_app_{group}.inc" for group in selected]
    include_block = (
        "\n    // PR01 physical split: implementation-only responsibility fragments.\n"
        "    // ViewerApp remains the same Win32 composition root and owns no new authority.\n"
        "private:\n"
        + "".join(f'#include "{name}"\n' for name in fragment_names)
        + "\n"
    )
    transformed = transformed[:class_close] + include_block + transformed[class_close:]
    MAIN_PATH.write_text(transformed, encoding="utf-8")

    for group, items in fragments.items():
        path = FRAGMENT_PATHS[group]
        lines = [
            "// PR01 ViewerApp physical split: private implementation fragment.",
            "// Included inside class ViewerApp; this file is not an independent translation unit.",
            "",
        ]
        for _, name, body in sorted(items):
            lines.append(f"// PR01_MOVED: {name}")
            lines.append(body.rstrip())
            lines.append("")
        path.write_text("\n".join(lines).rstrip() + "\n", encoding="utf-8")

    fragment_relpaths = [f"src/viewer_app_{group}.inc" for group in selected]
    cmake = CMAKE_PATH.read_text(encoding="utf-8")
    CMAKE_PATH.write_text(add_cmake_fragments(cmake, fragment_relpaths), encoding="utf-8")
    write_contract(fragment_relpaths)

    new_line_count = transformed.count("\n") + 1
    doc_lines = [
        "# ViewerApp Responsibility Map — PR01",
        "",
        "PR01 is a pure physical split. `ViewerApp` remains the single Win32 composition root; runtime/session owners and all mutable state remain where they were.",
        "",
        f"- Baseline `src/main.cpp`: {original_line_count} lines",
        f"- Split `src/main.cpp`: {new_line_count} lines",
        f"- Moved inline methods: {total}",
        f"- Responsibility fragments: {len(selected)}",
        "",
        "The `.inc` files are intentionally private implementation fragments included inside `class ViewerApp`. They are marked `HEADER_FILE_ONLY` in CMake and do not create a second translation-unit owner, controller, cache, scheduler, document, or runtime authority.",
        "",
    ]
    for group, items in selected.items():
        doc_lines.append(f"## {group}")
        doc_lines.append("")
        doc_lines.append(f"`src/viewer_app_{group}.inc`")
        doc_lines.append("")
        for name, _ in items:
            doc_lines.append(f"- `{name}`")
        doc_lines.append("")
    doc_lines.extend([
        "## Deliberately not moved",
        "",
        "Methods directly named by existing source/static contracts were left in `main.cpp` in this PR to keep the diff structural and avoid rewriting unrelated contracts merely for file location. They can be revisited only if a later architecture task explicitly requires it.",
        "",
        f"Contract-referenced candidates left in place: {len(skipped_contract)}.",
    ])
    DOC_PATH.write_text("\n".join(doc_lines) + "\n", encoding="utf-8")

    # Final same-source verification before any compiler time is spent.
    final_main = MAIN_PATH.read_text(encoding="utf-8")
    for group, items in selected.items():
        fragment_text = FRAGMENT_PATHS[group].read_text(encoding="utf-8")
        for name, _ in items:
            if method_definition_span(final_main, name) is not None:
                raise RuntimeError(f"moved definition remained in main.cpp: {name}")
            if not re.search(rf"(?m)^    [^\n{{}};]*\b{re.escape(name)}\s*\(", fragment_text):
                raise RuntimeError(f"moved definition missing from fragment: {group}/{name}")

    print(f"PR01_SPLIT_METHODS={total}")
    print(f"PR01_SPLIT_GROUPS={','.join(selected)}")
    print(f"PR01_MAIN_LINES_BEFORE={original_line_count}")
    print(f"PR01_MAIN_LINES_AFTER={new_line_count}")
    print(f"PR01_CONTRACT_REFERENCED_SKIPPED={len(skipped_contract)}")
    if missing:
        print("PR01_OPTIONAL_CANDIDATES_NOT_FOUND=" + ",".join(missing))


if __name__ == "__main__":
    main()
