from pathlib import Path

from viewer_app_source import read_psd_quick_edit_source, read_source_with_includes, read_viewer_app_main_body


ROOT = Path(__file__).resolve().parents[1]
WINDOW = read_source_with_includes("external/AiElementEdit/src/ai_element_edit_window.cpp", ROOT)
DOCUMENT = (ROOT / "external/AiElementEdit/src/ai_element_document.cpp").read_text(encoding="utf-8")
WORKER = (ROOT / "external/AiElementEdit/src/ai_element_worker.cpp").read_text(encoding="utf-8")
PSD = read_psd_quick_edit_source(ROOT)
MAIN = read_viewer_app_main_body(ROOT)
PSD_TOOL_SWITCH_START = PSD.index("void SetWorkspaceTool(PsdWorkspaceTool tool) {")
PSD_TOOL_SWITCH = PSD[PSD_TOOL_SWITCH_START:PSD.index("void RunPsdLayerRowAction(", PSD_TOOL_SWITCH_START)]


checks = {
    "visible artwork excludes hidden ancestor": ("VisibleArtworkTreeBounds" in WINDOW and
        "if (!ancestor->visible) { effectivelyVisible = false; break; }" in WINDOW),
    "initial view chooses visible artwork with artboard fallback": ("ChooseInitialView" in WINDOW and
        "VisibleArtworkBounds(s)" in WINDOW and "FitBounds(s, artwork)" in WINDOW and
        "FitArtboard(s)" in WINDOW),
    "fit artboard and artwork are explicit actions": all(token in WINDOW for token in (
        'L"内容居中"', 'L"适应内容"', "FitArtboard(*s)", "FitArtwork(*s)")),
    "page switch reselects initial view": "BuildTree(s); SyncAdjustmentControls(s); ChooseInitialView(s);" in WINDOW,
    "selection is located only when outside canvas": "EnsureSelectionVisible" in WINDOW and "selectedRect.left >= canvas.left" in WINDOW,
    "group child export is explicit and visible-only": "BeginExportGroupChildren" in WINDOW and "VisibleDirectChildren" in WINDOW and 'L"导出子项"' in WINDOW,
    "hidden export has explicit error": ("不能导出隐藏或不存在的 AI 元素" in DOCUMENT and
        "!IsEffectivelyVisible(pageIndex, *element)" in DOCUMENT),
    "separate export avoids filename collisions": "UniquePngPath" in WORKER and 'L" (" + std::to_wstring(suffix) + L").png"' in WORKER,
    "ai layout avoids all-child redraw": "RDW_ALLCHILDREN" not in WINDOW and "RDW_NOERASE" in WINDOW,
    "psd layout moves without immediate erase repaint": ("BeginDeferWindowPos" in PSD and
        "DeferWindowPos(deferred, control" in PSD and "SWP_NOREDRAW" in PSD),
    "psd tool switch avoids full workspace invalidation": (
        "Layout(g_hwnd);" in PSD_TOOL_SWITCH and
        "InvalidateRect(g_hwnd" not in PSD_TOOL_SWITCH and
        "RedrawWindow(g_hwnd" not in PSD_TOOL_SWITCH),
    "psd entry avoids erase all-child redraw": (
        "RDW_INVALIDATE | RDW_NOERASE | RDW_UPDATENOW" in MAIN and
        "RDW_ERASE | RDW_ALLCHILDREN" not in MAIN[MAIN.find("void EnterPsdQuickEdit()"):MAIN.find("void ShowImageContextMenu")]
    ),
}

failed = [name for name, value in checks.items() if not value]
if failed:
    raise SystemExit("AI P0 VIEWPORT / EXPORT / FLICKER CONTRACT FAILED\n- " + "\n- ".join(failed))

print("PASS: AI P0 viewport, group export, collision policy, and localized repaint contract")
for name in checks:
    print("- " + name)
