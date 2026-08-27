from pathlib import Path
import json

ROOT = Path(__file__).resolve().parents[1]
TASKS = json.loads((ROOT / ".vscode/tasks.json").read_text(encoding="utf-8-sig"))
BATCH = (ROOT / "tools/vscode_build.bat").read_text(encoding="utf-8-sig")
MAIN = (ROOT / "src/main.cpp").read_text(encoding="utf-8-sig")
SETTINGS_H = (ROOT / "src/settings.h").read_text(encoding="utf-8-sig")
SETTINGS_CPP = (
    (ROOT / "src/settings.cpp").read_text(encoding="utf-8-sig") +
    (ROOT / "src/settings_persistence.cpp").read_text(encoding="utf-8-sig")
)
CMAKE = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8-sig")


build_defaults = [task for task in TASKS["tasks"] if task.get("group", {}).get("kind") == "build" and task.get("group", {}).get("isDefault")]
assert len(build_defaults) == 1
assert build_defaults[0]["label"] == "Qiewer: Build + Installer"
assert build_defaults[0]["args"] == ["build-package"]
assert 'if /I "%ACTION%"=="build-package" goto :do_build_package' in BATCH
bp_start = BATCH.index("\n:do_build_package\n")
bp_end = BATCH.index("\n:do_package\n", bp_start)
bp = BATCH[bp_start:bp_end]
assert 'call :force_close_all_qiewer' in bp
assert 'call :remove_vscode_build_dir' in bp
assert 'call :do_package' in bp
assert 'call :do_release' not in bp
assert 'QiewerCoreTests' not in bp and 'ctest' not in bp.lower()

assert 'double toolbarAutoHideSeconds = 0.25;' in SETTINGS_H
assert 'L"ToolbarAutoHideSeconds", L"0.25"' in SETTINGS_CPP
assert 'std::round(state.edited.toolbarAutoHideSeconds * 100.0) / 100.0' in SETTINGS_CPP
assert 'swprintf_s(buffer, L"%.2f", value);' in SETTINGS_CPP
assert 'defaultsRevision < 520' in SETTINGS_CPP
assert 'settings.toolbarAutoHideSeconds = 0.25;' in SETTINGS_CPP

start = MAIN.index('bool ToolbarRevealZoneContainsPoint')
end = MAIN.index('void CancelToolbarAutoHideIdleTimer', start)
zone = MAIN[start:end]
assert 'const float revealWidth = baseWidth * 1.10f;' in zone
assert 'clientHeight * 0.32f, UiF(220.0f), UiF(420.0f)) * 0.60f;' in zone
assert 'horizontalPadding' not in zone

print('PASS: v4.5.97 Ctrl+Shift+B installer + 250ms toolbar + resized reveal zone contract')
