from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
THEME = (ROOT / "src/editor_shell_theme.h").read_text(encoding="utf-8")
AI = (ROOT / "external/AiElementEdit/src/ai_element_edit_window.cpp").read_text(encoding="utf-8")
PSD = (ROOT / "external/PsdQuickEdit/src/psd_quick_edit_window.cpp").read_text(encoding="utf-8")

ai_resize_start = AI.index("void Resize(HWND workspace")
ai_resize = AI[ai_resize_start:AI.index("void SetHostImageRect", ai_resize_start)]


checks = {
    "shared shell owns visual tokens": all(token in THEME for token in (
        "kCanvasColor", "kPanelColor", "kPanelBorderColor", "kTextColor", "kSelectedColor",
        "kTopPanelHeight", "kRailWidth", "kRightPanelMinimumWidth", "kBottomPanelHeight",
        "kControlHeight", "kInputHeight", "kPanelRadius", "kBodyFontLogicalPx")),
    "shared shell owns action slots": "enum class ActionSlot" in THEME and "ActionStrip" in THEME and "ActionSlotX" in THEME,
    "shared shell matches native image editor metrics": all(token in THEME for token in (
        "kTopPanelHeight = 44", "kRailWidth = 94", "kBottomPanelHeight = 44",
        "kPanelRadius = 18", "kButtonRadius = 10")),
    "shared shell owns native image editor button states":
        "ResolveButtonVisual" in THEME and "DrawButtonFrame" in THEME and
        "RGB(190, 125, 61)" in THEME and "RGB(232, 212, 190)" in THEME,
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
    "ai exposes standard view actions": all(token in AI for token in ('L"内容居中"', 'L"适应内容"', 'L"100%"', "ActionSlot::FitArtboard", "ActionSlot::FitArtwork", "ActionSlot::Zoom100")),
    "both editors name common actions through shared slots": all(token in AI for token in ("ActionSlot::Exit", "ActionSlot::Undo", "ActionSlot::Redo", "ActionSlot::Export")) and all(token in PSD for token in ("ActionSlot::Exit", "ActionSlot::Undo", "ActionSlot::Redo", "ActionSlot::Export")),
    "ai layout stays compact and keeps common actions reachable": all(token in AI for token in (
        "const bool compactBottom = availableBottomW < 620",
        "const int preferredBottomW = compactBottom ? 480 : 640",
        "editorshell::AiActionStrip(compactBottom)", "ActionSlot::Export",
        "SetVisible(s.scaleCombo, !compactBottom)",
        "contextActionY", "SetVisible(s.exportGroupChildrenButton, true)",
        "SetVisible(s.photoshopButton, true)", "SetVisible(s.status, false)")),
    "psd 640 layout keeps common actions and hides secondary commands": all(token in PSD for token in (
        "const bool compactBottom = bottomW < 760", "PsdActionStrip(compactBottom)",
        "ActionSlot::Export", "actionStrip.exportWidth", "{g_renderToImageButton, 142, !compactBottom}")),
}

failed = [name for name, value in checks.items() if not value]
if failed:
    raise SystemExit("EDITOR SHELL SHARED CONTRACT FAILED\n- " + "\n- ".join(failed))

print("PASS: shared editor shell tokens, action slots, and compact behavior contract")
for name in checks:
    print("- " + name)
