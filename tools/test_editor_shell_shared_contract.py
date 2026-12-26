from pathlib import Path

from viewer_app_source import read_psd_quick_edit_source, read_source_with_includes

ROOT = Path(__file__).resolve().parents[1]
THEME = (ROOT / "src/editor_shell_theme.h").read_text(encoding="utf-8")
AI = read_source_with_includes("external/AiElementEdit/src/ai_element_edit_window.cpp", ROOT)
PSD = read_psd_quick_edit_source(ROOT)

ai_resize_start = AI.index("void Resize(HWND workspace")
ai_resize = AI[ai_resize_start:AI.index("void SetHostImageRect", ai_resize_start)]


checks = {
    "shared shell owns visual tokens": all(token in THEME for token in (
        "kCanvasColor", "kPanelColor", "kPanelBorderColor", "kTextColor", "kSelectedColor",
        "kTopPanelHeight", "kRailWidth", "kRightPanelMinimumWidth", "kBottomPanelHeight",
        "kControlHeight", "kInputHeight", "kPanelRadius", "kBodyFontLogicalPx")),
    "shared shell owns icons and inspector split": "enum class ToolGlyph" in THEME and "BuildInspectorSplit" in THEME and "DrawHistoryPane" in THEME,
    "shared shell matches native image editor metrics": all(token in THEME for token in (
        "kTopPanelHeight = 44", "kRailWidth = 56", "kInspectorWidth = 320", "kBottomPanelHeight = 0",
        "kPanelRadius = 18", "kButtonRadius = 10")),
    "shared shell owns native image editor button states":
        "ResolveButtonVisual" in THEME and "DrawButtonFrame" in THEME and
        "kToolSelectedFill" in THEME and "kPrimarySubmit" in THEME and "kBrandLightFill" in THEME,
    "ai uses the shared theme": '#include "../../../src/editor_shell_theme.h"' in AI and "editorshell::kPanelColor" in AI,
    "psd uses the shared theme": '#include "../../../src/editor_shell_theme.h"' in PSD and "editorshell::kPanelColor" in PSD,
    "both editors use the shared button renderer":
        "editorshell::ResolveButtonVisual" in AI and "editorshell::DrawButtonFrame" in AI and
        "editorshell::ResolveButtonVisual" in PSD and "editorshell::DrawButtonFrame" in PSD,
    "both editors track owner-button hover":
        "ODS_HOTLIGHT" in AI and "GetCapture() == dis->hwndItem" in AI and
        "ODS_HOTLIGHT" in PSD and "GetCapture() == dis->hwndItem" in PSD,
    "embedded editors are created hidden for atomic host handoff":
        'WS_CHILD | WS_CLIPCHILDREN | WS_TABSTOP' in AI and
        'WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS' in PSD and
        'state.release();\n    SetWindowPos(hwnd' not in AI and
        'SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW' not in ai_resize,
    "psd d2d surface keeps device-pixel layout at high dpi":
        "g_previewD2dTarget->SetDpi(96.0f, 96.0f);" in PSD,
    "ai exposes standard view actions": all(token in AI for token in ('L"内容居中"', 'L"适应内容"', 'L"100%"', "s->fitViewButton,s->fitArtworkButton,s->zoom100Button")),
    "both editors keep session actions at bottom of icon rail and undo/redo in inspector header":
        "s.moreCommandsButton,s.closeButton" in AI and
        "s.undoButton, undoX, headerBtnY" in AI and
        "g_saveOriginalButton,g_saveButton,g_imageExportButton,g_fitViewButton,g_closeButton" in PSD and
        "g_undoButton, undoX, headerBtnY" in PSD,
    "secondary actions remain reachable through native submenus":
        'reinterpret_cast<UINT_PTR>(file)' in AI and 'reinterpret_cast<UINT_PTR>(view)' in AI and
        'reinterpret_cast<UINT_PTR>(file)' in PSD and 'g_saveOriginalButton,g_saveButton,g_imageExportButton' in PSD and
        'g_renderToImageButton,g_containerAdjustButton,g_containerRemoveButton' in PSD,
    "history is a projection of existing owners in the fixed inspector":
        'BuildInspectorSplit' in AI and 'DrawHistoryPane' in AI and 's.historyCursor' in AI and
        'BuildInspectorSplit' in PSD and 'DrawHistoryPane' in PSD and 'g_undoHistory.size()+g_redoHistory.size()+1' in PSD and 'DrawPsdHistoryD2D(hwnd);' in PSD,
    "both editors animate host rectangle to document fit":
        'EntryAnimatedRect' in AI and 'EntryAnimatedRect' in PSD and 'EntryAnimatedRect' in THEME,
    "structured editors paint two sides with a hollow full-height canvas":
        'editorshell::DrawDockedFrame(dc, rc, s.canvasRect)' in AI and
        'editorshell::DrawDockedFrame(dc, client, g_canvasRect)' in PSD and
        's.bottomPanelRect = RECT{};' in AI and 'g_bottomPanelRect = RECT{};' in PSD,

}

failed = [name for name, value in checks.items() if not value]
if failed:
    raise SystemExit("EDITOR SHELL SHARED CONTRACT FAILED\n- " + "\n- ".join(failed))

print("PASS: shared editor shell tokens, action slots, and compact behavior contract")
for name in checks:
    print("- " + name)
