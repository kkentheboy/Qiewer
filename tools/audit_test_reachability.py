#!/usr/bin/env python3
"""Fail when a formal-looking tools/test_*.py has no execution authority.

A test is reachable when another formal test aggregates it, CMake/CTest or a
workflow invokes it, or it is explicitly documented here as a local/manual
machine gate. The manual allow-list is intentionally small and reasoned.
"""
from __future__ import annotations

from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
TOOLS = ROOT / "tools"

MANUAL_GATES = {
    "test_running_image_panel_gui.py": "Bounded two-process in-app card pixel/IPC latency regression using real JPEG/PNG fixtures; requires an interactive Windows desktop and project-local artifacts.",
    "test_raw_jpeg_session_gui.py": "Bounded production pointer/navigation/multi-host regression; requires an interactive Windows desktop and Pillow. Real RAW/JPEG inputs default to the Desktop corpus, with project-local artifacts.",
    "test_all_format_loading.py": "Bounded production Viewer case 15 format decode/cache/pixel/timing checks; --animation-view-only uses case 16 to observe original-pixel defaults through open, playback, cache return and held-key WndProc navigation. Requires an interactive Windows desktop, OpenCV and Pillow. Real local inputs come from the Desktop corpus and are staged in the project.",
    "test_other_path_production.py": "Bounded production publication/editor/async terminal checks; requires a Windows desktop and the existing OpenCV photographic fixtures, with project-local artifacts.",
    "test_stage3_production.py": "Bounded real Viewer handler, quick Session/save and dual PDF caller/shutdown regressions; needs an interactive Windows desktop and Pillow.",
    "test_stage3_resource_routes.py": "Real-format owner-pressure and route-return measurement; needs the local user's corpus and an interactive Windows desktop.",
    "test_user_corpus_browse.py": "Formal local-only user-corpus acceptance; requires the user's image corpus.",
    "test_startup_matrix.py": "Interactive/local startup matrix; requires installed shell/file associations.",
    "test_gui_stress.py": "Interactive GUI stress run; not suitable for ordinary CTest.",
    "test_progressive_draft_delivery.py": "Bounded local Viewer Draft transport/presentation check; requires an interactive Windows desktop and Pillow.",
    "test_input_routing.py": "Bounded production WndProc/Edit/focus input checks with action sinks and project-local fixtures; requires a Windows desktop and Pillow.",
    "test_pr66_settings_gui.py": "Bounded native Settings navigation, viewport, focus and ComboBox checks with project-local fixtures; requires an interactive Windows desktop and Pillow. Run with Qiewer.exe and a new project artifact directory.",
    "test_zoom_stress.py": "Interactive input/zoom stress run; requires a live Viewer window.",
    "test_explorer_icon_registration.py": "Installed-state Windows registry/Explorer acceptance.",
    "test_png_corpus.py": "External PNG corpus acceptance; requires local corpus assets.",
    "test_png_worker.py": "Local PNG worker/corpus diagnostic utility.",
    "test_png_edit_save.py": "Local PNG edit/save corpus acceptance utility.",
    "test_raster_viewport_navigation.py": "Bounded production browse test with real samples and project-local settings.",
    "test_fast_thumbnail_settle.py": "Interactive test exercising Shell cached thumbnail feedback followed by settled raster decode.",
    "test_b2_psd_gpu_cache.py": "Interactive production PSD composite load and return GPU cache verification test.",
    "test_b3_raw_preview_cache.py": "Interactive production RAW preview reuse and return GPU cache verification test.",
    "test_b4_deferred_return_gui.py": "Controlled EXR/HDR/PIC/TGA/DDS return and same-path replacement verification; requires real EXR/HDR corpus paths and a desktop.",
}


def read_text(path: Path) -> str:
    try:
        return path.read_text(encoding="utf-8-sig", errors="replace")
    except OSError:
        return ""


def authority_sources() -> list[Path]:
    sources = [ROOT / "CMakeLists.txt"]
    sources.extend((ROOT / ".github" / "workflows").glob("*.y*ml"))
    sources.extend(TOOLS.glob("*.ps1"))
    sources.extend(TOOLS.glob("*.bat"))
    sources.extend(TOOLS.glob("run_*.py"))
    sources.extend(TOOLS.glob("*validation*.py"))
    # Aggregate tests are a valid authority when they explicitly run another test.
    sources.extend(TOOLS.glob("test_*.py"))
    return [p for p in sources if p.is_file()]


def main() -> int:
    tests = sorted(TOOLS.glob("test_*.py"), key=lambda p: p.name.casefold())
    sources = authority_sources()
    source_contents = [(source, source.resolve(), str(source.relative_to(ROOT)), read_text(source)) for source in sources]
    failures: list[str] = []
    classifications: list[tuple[str, str]] = []

    for test in tests:
        test_resolved = test.resolve()
        references: list[str] = []
        for _, resolved, rel, content in source_contents:
            if resolved == test_resolved:
                continue
            if test.name in content:
                references.append(rel)
        if references:
            kind = "aggregate" if all(ref.startswith("tools/test_") for ref in references) else "registered"
            classifications.append((test.name, f"{kind}: {', '.join(references[:3])}"))
            continue
        reason = MANUAL_GATES.get(test.name)
        if reason:
            classifications.append((test.name, f"manual: {reason}"))
            continue
        failures.append(test.name)

    stale_manual = sorted(set(MANUAL_GATES) - {p.name for p in tests})
    if stale_manual:
        failures.extend(f"stale-manual-entry:{name}" for name in stale_manual)

    if failures:
        print("TEST REACHABILITY AUDIT FAILED")
        for failure in failures:
            print(f"UNREACHABLE|{failure}")
        return 1

    counts = {"registered": 0, "aggregate": 0, "manual": 0}
    for name, detail in classifications:
        key = detail.split(":", 1)[0]
        counts[key] = counts.get(key, 0) + 1
        print(f"REACHABLE|{name}|{detail}")
    print(
        "TEST REACHABILITY AUDIT PASS|"
        f"tests={len(tests)}|registered={counts.get('registered', 0)}|"
        f"aggregate={counts.get('aggregate', 0)}|manual={counts.get('manual', 0)}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
