from pathlib import Path
import re

from viewer_app_source import (
    configured_viewer_app_slices,
    read_main_cpp,
    read_source_fragment,
    read_viewer_app_main_body,
)

ROOT = Path(__file__).resolve().parents[1]
MAIN = read_main_cpp(ROOT)
CMAKE = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
FRAGMENTS = ['src/viewer_app_chrome.inc', 'src/viewer_app_clipboard.inc', 'src/viewer_app_edit.inc', 'src/viewer_app_pdf.inc', 'src/viewer_app_sequence.inc']

texts = {path: read_source_fragment(path, ROOT) for path in FRAGMENTS}
for path in FRAGMENTS:
    assert path in CMAKE, f"ViewerApp fragment missing from CMake source list: {path}"
    assert f'#include "{Path(path).name}"' in MAIN, f"ViewerApp fragment not included by main.cpp: {path}"
assert "HEADER_FILE_ONLY TRUE" in CMAKE, "ViewerApp fragments must remain private implementation fragments"

slices = {}
for path in configured_viewer_app_slices(ROOT):
    include_line = f'#include "{path.name}"'
    if (ROOT / path).exists() or include_line in MAIN:
        assert MAIN.splitlines().count(include_line) == 1, f"Expected one ViewerApp include: {path}"
        slices[path] = read_source_fragment(path, ROOT)

moved = []
signatures = {}
for path, text in texts.items():
    lines = text.splitlines()
    names = re.findall(r"^// PR01_MOVED: ([A-Za-z_][A-Za-z0-9_]*)$", text, re.MULTILINE)
    assert names, f"ViewerApp fragment has no moved-symbol markers: {path}"
    for name in names:
        marker = f"// PR01_MOVED: {name}"
        positions = [index for index, line in enumerate(lines) if line.strip() == marker]
        assert len(positions) == 1, f"moved marker count for {name} is {len(positions)}"
        index = positions[0] + 1
        while index < len(lines) and not lines[index].strip():
            index += 1
        assert index < len(lines), f"moved definition missing after marker: {name}"
        signature = lines[index].strip()
        assert re.search(rf"\b{re.escape(name)}\s*\(", signature), f"definition signature missing after marker: {name}"
        assert name not in signatures, f"duplicate moved method marker: {name}"
        signatures[name] = signature
        moved.append((name, path))

assert len(moved) >= 24, f"physical split too small: only {len(moved)} moved methods"
assert len({path for _, path in moved}) >= 3, "ViewerApp split must cover at least three responsibility groups"

main_lines = {line.strip() for line in MAIN.splitlines()}
for name, path in moved:
    signature = signatures[name]
    assert signature not in main_lines, f"moved ViewerApp definition still lives in main.cpp: {name}"
    count = sum(
        1
        for text in (*texts.values(), *slices.values())
        for line in text.splitlines()
        if line.strip() == signature
    )
    assert count == 1, f"moved ViewerApp definition signature count is {count}: {name}"

joined = "\n".join((*texts.values(), *slices.values()))
paint_unit = "src/ui/editor_inspector_paint.cpp"
paint_source = (ROOT / paint_unit).read_text(encoding="utf-8")
assert paint_unit in CMAKE, "Inspector paint unit is missing from the Qiewer build"
assert '#include "ui/editor_inspector_paint.h"' in MAIN
assert "fasticc::DrawEditorInspectorCards(" in read_viewer_app_main_body(ROOT)
assert "void DrawEditorInspectorCards(" in paint_source
for owner in (
    "fasticc::ViewerPipelineRuntime viewerPipeline_;",
    "fasticc::CompareSessionRuntime compareSession_;",
    "fasticc::PdfSessionRuntime pdfRuntime_;",
    "fasticc::EditWorkspaceRuntime editWorkspaceRuntime_;",
    "fasticc::RecipeSaveRuntime recipeSave_;",
):
    assert owner in MAIN, f"runtime owner moved out of ViewerApp: {owner}"
    assert owner not in joined, f"runtime owner duplicated into ViewerApp fragment: {owner}"
    assert owner not in paint_source, f"runtime owner duplicated into Inspector painting: {owner}"

for forbidden in ("ViewerController", "ApplicationController"):
    assert forbidden not in joined, f"forbidden replacement controller introduced: {forbidden}"

for temporary in (
    ROOT / ".github" / "workflows" / "pr01-audit.yml",
    ROOT / ".github" / "workflows" / "pr01-transform.yml",
    ROOT / "tools" / "pr01_split_viewer_app.py",
):
    assert not temporary.exists(), f"temporary PR01 tooling leaked into product tree: {temporary.relative_to(ROOT)}"

print(f"PASS: ViewerApp physical split contract ({len(moved)} methods / {len(texts)} responsibility fragments)")
