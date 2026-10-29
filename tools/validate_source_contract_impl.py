from __future__ import annotations

import re
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "src"


def balanced(path: Path) -> list[str]:
    text = path.read_text(encoding="utf-8")
    stack: list[tuple[str, int]] = []
    pairs = {")": "(", "]": "[", "}": "{"}
    state = "code"
    quote = ""
    line = 1
    index = 0
    errors: list[str] = []
    while index < len(text):
        ch = text[index]
        nxt = text[index + 1] if index + 1 < len(text) else ""
        if ch == "\n":
            line += 1
        if state == "code":
            if ch == "/" and nxt == "/":
                state = "line"
                index += 2
                continue
            if ch == "/" and nxt == "*":
                state = "block"
                index += 2
                continue
            if ch in ('"', "'"):
                quote = ch
                state = "string"
                index += 1
                continue
            if ch in "([{":
                stack.append((ch, line))
            elif ch in ")]}:":
                if ch == ":":
                    index += 1
                    continue
                if not stack or stack[-1][0] != pairs[ch]:
                    errors.append(f"line {line}: unmatched {ch}")
                    break
                stack.pop()
        elif state == "line":
            if ch == "\n":
                state = "code"
        elif state == "block":
            if ch == "*" and nxt == "/":
                state = "code"
                index += 2
                continue
        elif state == "string":
            if ch == "\\":
                index += 2
                continue
            if ch == quote:
                state = "code"
        index += 1
    if stack:
        token, token_line = stack[-1]
        errors.append(f"line {token_line}: unclosed {token}")
    if state == "block":
        errors.append("unclosed block comment")
    return errors




def read_text_if_present(path: Path) -> str:
    try:
        return path.read_text(encoding="utf-8")
    except FileNotFoundError:
        return ""

def require_tokens(name: str, text: str, tokens: tuple[str, ...], failures: list[str]) -> None:
    for token in tokens:
        if token not in text:
            failures.append(f"{name}: missing integration token {token}")


def parse_struct_fields(text: str, struct_name: str) -> list[str]:
    match = re.search(rf"struct\s+{re.escape(struct_name)}\s*\{{(.*?)\n\}};", text, re.S)
    if not match:
        return []
    fields: list[str] = []
    for line in match.group(1).splitlines():
        line = line.strip()
        if not line or line.startswith("//") or "(" in line:
            continue
        field = re.search(r"\b([A-Za-z_]\w*)\s*(?:\{[^;]*\}|=[^;]*)?;\s*$", line)
        if field:
            fields.append(field.group(1))
    return fields


def extract_function(text: str, signature: str) -> str:
    start = text.find(signature)
    if start < 0:
        return ""
    # A default argument may itself contain braces (for example
    # ``const std::function<bool()>& shouldCancel = {}``).  Find the opening
    # brace only after the complete parameter list instead of accepting the
    # first brace after the signature.
    parameter_start = text.find("(", start)
    if parameter_start < 0:
        return ""
    parameter_depth = 0
    state = "code"
    quote = ""
    parameter_end = -1
    index = parameter_start
    while index < len(text):
        ch = text[index]
        nxt = text[index + 1] if index + 1 < len(text) else ""
        if state == "code":
            if ch == "/" and nxt == "/":
                state = "line"
                index += 2
                continue
            if ch == "/" and nxt == "*":
                state = "block"
                index += 2
                continue
            if ch in ('"', "'"):
                state = "string"
                quote = ch
            elif ch == "(":
                parameter_depth += 1
            elif ch == ")":
                parameter_depth -= 1
                if parameter_depth == 0:
                    parameter_end = index
                    break
        elif state == "line":
            if ch == "\n":
                state = "code"
        elif state == "block":
            if ch == "*" and nxt == "/":
                state = "code"
                index += 2
                continue
        elif state == "string":
            if ch == "\\":
                index += 2
                continue
            if ch == quote:
                state = "code"
        index += 1
    if parameter_end < 0:
        return ""
    brace = text.find("{", parameter_end)
    if brace < 0:
        return ""
    depth = 0
    state = "code"
    quote = ""
    index = brace
    while index < len(text):
        ch = text[index]
        nxt = text[index + 1] if index + 1 < len(text) else ""
        if state == "code":
            if ch == "/" and nxt == "/":
                state = "line"
                index += 2
                continue
            if ch == "/" and nxt == "*":
                state = "block"
                index += 2
                continue
            if ch in ('"', "'"):
                state = "string"
                quote = ch
            elif ch == "{":
                depth += 1
            elif ch == "}":
                depth -= 1
                if depth == 0:
                    return text[start:index + 1]
        elif state == "line":
            if ch == "\n":
                state = "code"
        elif state == "block":
            if ch == "*" and nxt == "/":
                state = "code"
                index += 2
                continue
        elif state == "string":
            if ch == "\\":
                index += 2
                continue
            if ch == quote:
                state = "code"
        index += 1
    return ""


def main() -> int:
    failures: list[str] = []
    required = {
        "main.cpp", "settings.cpp", "settings.h", "file_scan.cpp", "file_scan.h",
        "raw_worker.cpp", "raw_worker.h", "jpeg_transform.cpp", "jpeg_transform.h",
        "jpeg_fast_decoder.cpp", "jpeg_fast_decoder.h",
        "sequence_runtime.cpp", "sequence_runtime.h", "animation_runtime.cpp",
        "animation_runtime.h", "playback_ticker.cpp", "playback_ticker.h",
        "save_policy.cpp", "save_policy.h", "image_types.h", "auto_optimize.cpp",
        "auto_optimize.h", "editor_integration.cpp", "editor_integration.h",
        "image_scale.cpp", "image_scale.h", "chroma_key.cpp", "chroma_key.h",
        "diagnostics.cpp", "diagnostics.h", "browse_runtime.cpp", "browse_runtime.h",
        "path_utils.cpp", "path_utils.h", "image_format_policy.cpp", "image_format_policy.h",
        "win32_dialogs.cpp", "win32_dialogs.h",
        "settings_persistence.cpp", "settings_persistence.h",
        "file_associations.cpp", "file_associations.h",
        "image_decode.cpp", "image_decode.h", "wic_image_decode.cpp", "wic_image_decode.h",
        "icc_color.cpp", "icc_color.h", "animated_image_decode.cpp", "animated_image_decode.h",
        "embedded_preview_decode.cpp", "embedded_preview_decode.h",
        "ui_async_gate.cpp", "ui_async_gate.h",
        "ui_motion_runtime.cpp", "ui_motion_runtime.h",
        "ui_theme.h",
        "file_identity.cpp", "file_identity.h",
        "atomic_file_writer.cpp", "atomic_file_writer.h",
        "custom_compression.cpp", "custom_compression.h",
        "custom_compression_ui.cpp", "custom_compression_ui.h",
        "tooltip_catalog.cpp", "tooltip_catalog.h", "runtime_tuning.h", "product_policy.h",
        "oklch_preview.cpp", "oklch_preview.h",
    }
    # Similar-photo Selection was removed from the product. Do not reintroduce it as
    # compiled dead code, an orphan UI include, or a stale workspace entry.
    for retired_selection in ("selection_engine.cpp", "selection_engine.h", "selection_ui.inc"):
        if (SRC / retired_selection).exists():
            failures.append(f"retired Selection product source returned: {retired_selection}")

    actual = {item.name for item in SRC.iterdir() if item.is_file()}
    missing = sorted(required - actual)
    if missing:
        failures.append(f"missing source files: {', '.join(missing)}")

    source_paths = sorted(SRC.glob("*.cpp")) + sorted(SRC.glob("*.h")) + sorted(SRC.glob("*.inc"))
    for path in source_paths:
        errors = balanced(path)
        if errors:
            failures.append(f"{path.name}: {'; '.join(errors)}")

    required_root_files = (
        "CMakeLists.txt", "build_release.bat",
        "tools/run_windows_validation.bat", "tools/bootstrap_deps.ps1",
    )
    for relative in required_root_files:
        if not (ROOT / relative).is_file():
            failures.append(f"missing build/validation file: {relative}")
    if (ROOT / "_deps.zip").exists():
        failures.append("_deps.zip must not be shipped; dependencies must already be extracted under project/_deps")

    cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
    wic_image_decode = (SRC / "wic_image_decode.cpp").read_text(encoding="utf-8")
    cmake_modules = (
        "settings.cpp", "file_scan.cpp", "raw_worker.cpp", "jpeg_transform.cpp", "jpeg_fast_decoder.cpp",
        "sequence_runtime.cpp", "animation_runtime.cpp", "playback_ticker.cpp", "ui_motion_runtime.cpp", "file_identity.cpp", "atomic_file_writer.cpp",
        "save_policy.cpp", "auto_optimize.cpp", "editor_integration.cpp",
        "image_scale.cpp", "chroma_key.cpp", "diagnostics.cpp", "browse_runtime.cpp",
        "custom_compression.cpp", "custom_compression_ui.cpp",
        "tooltip_catalog.cpp", "path_utils.cpp", "image_format_policy.cpp", "win32_dialogs.cpp",
        "settings_persistence.cpp", "file_associations.cpp",
        "image_decode.cpp", "wic_image_decode.cpp", "icc_color.cpp",
        "animated_image_decode.cpp", "embedded_preview_decode.cpp", "ui_async_gate.cpp",
        "context_popup_layout.cpp", "toolbar_layout.cpp",
        "viewport_geometry.cpp", "viewport_interaction_route.cpp",
        "split_geometry.cpp")
    for name in cmake_modules:
        if f"src/{name}" not in cmake:
            failures.append(f"CMake missing src/{name}")
    require_tokens("CMake", cmake, (
        "QiewerCoreTests", "QiewerImageDecodeTests", "QiewerIccColorTests",
        "QiewerAnimatedImageDecodeTests", "QiewerEmbeddedPreviewDecodeTests",
        "QiewerUiAsyncGateTests", "QiewerContextPopupLayoutTests",
        "QiewerToolbarLayoutTests",
        "QiewerViewportGeometryTests",
        "QiewerViewportInteractionRouteTests",
        "QiewerSplitGeometryTests",
        "enable_testing()", "add_test(NAME QiewerCoreTests"), failures)
    provider_probe = (ROOT / "tools" / "thumbnail_provider_probe.cpp").read_text(encoding="utf-8")
    registration_probe = (ROOT / "tools" / "thumbnail_registration_probe.cpp").read_text(encoding="utf-8")
    ai_preview_host = (ROOT / "tools" / "ai_preview_host.cpp").read_text(encoding="utf-8")
    require_tokens("isolated thumbnail CTest", cmake, (
        "add_test(NAME QiewerThumbnailProviderProbe COMMAND QiewerThumbnailProviderProbe --isolated-stress)",
        'LABELS "isolated;thumbnail-provider"',
    ), failures)
    if "add_test(NAME QiewerThumbnailRegistrationProbe" in cmake:
        failures.append("CTest must not run the real thumbnail registration probe")
    require_tokens("thumbnail provider system-integration guard", provider_probe, (
        'L"--allow-system-integration"',
        'L"--isolated-stress"',
        "if (!isolated)",
        "return 64;",
    ), failures)
    require_tokens("thumbnail registration system-integration guard", registration_probe, (
        'argc != 2',
        'L"--allow-system-integration"',
        "return 64;",
    ), failures)
    require_tokens("isolated AI preview host", ai_preview_host, (
        "IThumbnailProvider",
        "IInitializeWithFile",
        "IInitializeWithItem",
        "IInitializeWithStream",
        "GetThumbnail",
    ), failures)
    settings_registration = (
        (SRC / "settings.cpp").read_text(encoding="utf-8") +
        (SRC / "settings_persistence.cpp").read_text(encoding="utf-8") +
        (SRC / "file_associations.cpp").read_text(encoding="utf-8")
    )
    if 'RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\\\Qiewer")' in settings_registration:
        failures.append("Open-with removal can delete the installer's association restore backup")
    require_tokens("Open-with removal error handling", settings_registration, (
        "DeleteTreeIfPresent",
        'L"Software\\\\Qiewer\\\\Capabilities"',
        "部分文件关联移除失败",
    ), failures)
    thumbnail_registration = (SRC / "thumbnail_registration.cpp").read_text(encoding="utf-8")
    thumbnail_handler_state = (SRC / "thumbnail_handler_state.cpp").read_text(encoding="utf-8")
    require_tokens("thumbnail handler state machine", thumbnail_handler_state, (
        "EnableThumbnailHandler",
        "RestoreThumbnailHandler",
        "WriteBackup",
        "DeleteBackup",
        "Only remove the backup after the requested state is observable",
    ), failures)
    require_tokens("thumbnail handler registry contract", thumbnail_registration, (
        "Software\\\\Qiewer\\\\ThumbnailBackup",
        "HadPrevious",
        "PreviousHandler",
        "HKEY_CURRENT_USER",
        "GetEffectiveThumbnailHandler",
        "RestoreAllThumbnailFormats",
    ), failures)
    require_tokens("bounded background thumbnail self-check", settings_registration, (
        "StartThumbnailProviderCheck",
        "RunIsolatedThumbnailSelfCheck",
        "kThumbnailSelfCheckTimeoutMs",
        "CREATE_NO_WINDOW",
        "TerminateProcess",
        "kSettingsThumbnailCheckCompleted",
        "QueryThumbnailProviderStatus(false)",
    ), failures)
    if 'L"刷新缩略图缓存"' in settings_registration:
        failures.append("Settings still mislabels SHChangeNotify as clearing the thumbnail cache")
    require_tokens("thumbnail composite fallback self-check", thumbnail_registration, (
        "includeEmbeddedThumbnail",
        "{static_cast<std::uint16_t>(0u), false}",
        "RunThumbnailProviderSelfCheck",
    ), failures)
    thumbnail_provider = (ROOT / "thumbnail" / "QiewerThumbnail.cpp").read_text(encoding="utf-8")
    require_tokens("AI content-first isolated preview fallback", thumbnail_provider, (
        "DecodeAiNativePreview",
        "QiewerAiPreviewHost.exe",
        "JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE",
        "DecodeAiPdfThumbnail",
    ), failures)
    require_tokens("Explorer native Windows image icon handler", thumbnail_provider, (
        "QiewerImageIconHandler",
        "IPersistFile",
        "IExtractIconW",
        "SIID_IMAGEFILES",
        "SHGSI_ICONLOCATION",
        "SHDefExtractIconW",
        "GIL_PERCLASS",
        "kIconClsid",
        "ImageIconHandler",
    ), failures)
    require_tokens("icon handler isolated probe", provider_probe, (
        "CreateIconHandler",
        "RunIconHandlerSmoke",
        "{16u, 16u}",
        "{32u, 16u}",
        "{48u, 16u}",
        "{256u, 32u}",
    ), failures)
    explorer_icon_registration_probe = read_text_if_present(
        ROOT / "tools" / "test_explorer_icon_registration.py")
    require_tokens("installed Explorer icon registration probe", explorer_icon_registration_probe, (
        "ICON_HANDLER_CLSID",
        "Qiewer.Image",
        "Qiewer.PSD",
        "Qiewer.AI",
        "DefaultIcon",
        r"ShellEx\\IconHandler",
        r"Applications\Qiewer.exe\DefaultIcon",
    ), failures)
    require_tokens("AI preview host packaging", cmake +
                   (ROOT / "installer" / "Qiewer.iss").read_text(encoding="utf-8") +
                   read_text_if_present(ROOT / "build_release.bat"), (
        "QiewerAiPreviewHost",
        "QiewerAiPreviewHost.exe",
    ), failures)
    require_tokens("actual 3D model thumbnail host", thumbnail_provider, (
        "QiewerModelPreviewHost.exe",
        "CreateRenderedModelThumbnail",
        "RunModelPreviewHost",
        "DrawModelFormatBadge",
        "JOB_OBJECT_LIMIT_PROCESS_MEMORY",
    ), failures)
    require_tokens("3D model thumbnail host packaging", cmake +
                   (ROOT / "installer" / "Qiewer.iss").read_text(encoding="utf-8") +
                   read_text_if_present(ROOT / "tools" / "vscode_build.bat"), (
        "QiewerModelPreviewHost",
        "QiewerModelPreviewHost.exe",
    ), failures)
    require_tokens("3D realtime model worker packaging", cmake +
                   (ROOT / "installer" / "Qiewer.iss").read_text(encoding="utf-8") +
                   read_text_if_present(ROOT / "build_release_core.bat") +
                   read_text_if_present(ROOT / "tools" / "vscode_build.bat"), (
        "QiewerModelWorker",
        "QiewerModelWorker.exe",
    ), failures)
    installer = (ROOT / "installer" / "Qiewer.iss").read_text(encoding="utf-8")
    require_tokens("installer Explorer icon-handler wiring", installer, (
        '#define IconHandlerClsid "{9D35BC11-E109-43B2-A212-DBB33846FE16}"',
        r'\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "%1"',
        r'\ShellEx\IconHandler"; ValueType: string; ValueName: ""; ValueData: "{#IconHandlerClsidInno}"',
        r'Applications\{#MyAppExeName}\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\{#MyAppExeName},0"',
        "VerifyIconHandlerClass",
        "VerifyIconHandlerBindings",
    ), failures)
    require_tokens("bundled LibRaw full-resolution RAW path",
                   cmake + read_text_if_present(SRC / "raw_worker.cpp") +
                   read_text_if_present(ROOT / "tools" / "bootstrap_deps.ps1"), (
        "LibRaw-0.22.2-Win64.zip",
        "libraw.dll",
        "libraw_open_wfile",
        "libraw_unpack",
        "libraw_dcraw_process",
        "libraw_dcraw_make_mem_image",
        "offsetof(LibRawProcessedImage, dataSize) == 12u",
        "offsetof(LibRawProcessedImage, data) == 16u",
    ), failures)
    if re.search(r"file\s*\(\s*GLOB_RECURSE\s+QIEWER_LIBRAW_DLL_CANDIDATES\s+CONFIGURE_DEPENDS", cmake):
        failures.append("CMake LibRaw scan must not use CONFIGURE_DEPENDS because the dependency directory is populated during configure")
    require_tokens("Explorer multi-select unified Open verb",
                   thumbnail_provider + installer + read_text_if_present(SRC / "main.cpp"), (
        "QiewerOpenDropTarget",
        "LaunchQiewerForShellSelection",
        "QiewerOpen\\DropTarget",
        "--compare-files",
        "ApplyAutoCompareIpcResult",
        "CreateCompareIpcWorkerWindow",
        "kCompareMasterPropertyName",
        'L".avif"',
        'L".webp"',
    ), failures)
    require_tokens("OCR split reading workspace", read_text_if_present(SRC / "ocr" / "ocr_overlay.cpp"), (
        "bool OcrOverlay::BeginWorkspace",
        "kMessageCloseRequested",
        "pending_ ? L\"取消\" : L\"关闭\"",
        "242",
    ), failures)
    require_tokens("OCR split workspace integration", read_text_if_present(SRC / "main.cpp"), (
        "RECT OcrWorkspaceImageRect() const",
        "RECT OcrWorkspacePanelRect() const",
        "StartOcrWorkspace(",
        "PresentOcrResult(content)",
    ), failures)
    require_tokens("installer thumbnail takeover isolation", installer, (
        '#include "..\\version.iss"',
        '#define MyAppVersion QiewerVersion',
        "ChangesAssociations=yes",
        "function RegisterThumbnailProvider: Boolean;",
        "function VerifyThumbnailProviderClass: Boolean;",
        "RunQiewerThumbnailCommand('--thumbnail-takeover-all --no-shell-refresh'",
        "--qiewer-thumbnail-self-check",
        "RasterThumbnailProviderPath",
        "function RestoreThumbnailHandlers: Boolean;",
        "--thumbnail-uninstall",
        "ShellExecAsOriginalUser",
        "ResultCode",
    ), failures)
    for forbidden in ("RestoreAllPreviousAssociations",):
        if forbidden in installer:
            failures.append(f"installer association isolation: forbidden legacy token remains: {forbidden}")
    if (ROOT / "installer" / "qiewer-thumbnails.ps1").exists():
        failures.append("qiewer-thumbnails.ps1 must be removed; C++ owns thumbnail handler state")
    if "RegDeleteKeyIncludingSubkeys(HKCU, 'Software\\Qiewer\\Installer')" in installer:
        failures.append("installer lifecycle can delete thumbnail/default-association restore backups")
    version_source = read_text_if_present(ROOT / "version.iss")
    version_match = re.search(r'#define\s+QiewerVersion\s+"(\d+)\.(\d+)\.(\d+)"', version_source)
    if not version_match:
        failures.append("version.iss does not define QiewerVersion as major.minor.patch")
        expected_version = "0.0.0"
        expected_win_version = "0.0.0.0"
        expected_rc_version = "0,0,0,0"
    else:
        expected_version = ".".join(version_match.groups())
        expected_win_version = expected_version + ".0"
        expected_rc_version = ",".join(version_match.groups()) + ",0"
    if f'set(QIEWER_VERSION "{expected_version}")' not in cmake:
        failures.append(f"CMakeLists.txt version is not synchronized to version.iss ({expected_version})")
    for token in ('QIEWER_VERSION_DEFINE="${QIEWER_VERSION}"', 'QIEWER_VERSION_WIDE=L\\"${QIEWER_VERSION}\\"'):
        if token not in cmake:
            failures.append(f"CMakeLists.txt does not propagate Qiewer version to product code: {token}")
    for label, text, token in (
        ("installer/Qiewer.iss", installer, "MyAppVersion QiewerVersion"),
        ("diagnostics.cpp", (SRC / "diagnostics.cpp").read_text(encoding="utf-8"), "QIEWER_VERSION_WIDE"),
        ("tencent_ocr_client.cpp", (SRC / "ocr" / "tencent_ocr_client.cpp").read_text(encoding="utf-8"), "QIEWER_VERSION_WIDE"),
        ("app.manifest", read_text_if_present(ROOT / "resources" / "app.manifest"), expected_win_version),
        ("app.rc", read_text_if_present(ROOT / "resources" / "app.rc"), expected_rc_version),
    ):
        if token not in text:
            failures.append(f"{label} version is not synchronized to version.iss ({expected_version})")

    manifest_path = ROOT / "resources" / "app.manifest"
    if not manifest_path.is_file():
        failures.append("missing resources/app.manifest")
    else:
        manifest = read_text_if_present(manifest_path)
        require_tokens("app.manifest", manifest, (
            'name="Microsoft.Windows.Common-Controls"',
            'version="6.0.0.0"',
            'publicKeyToken="6595b64144ccf1df"',
        ), failures)
        main_cpp_for_manifest = (SRC / "main.cpp").read_text(encoding="utf-8")
        if "TaskDialogIndirect" in main_cpp_for_manifest and "Microsoft.Windows.Common-Controls" not in manifest:
            failures.append("TaskDialogIndirect requires the Common Controls v6 manifest dependency")
        build_release = read_text_if_present(ROOT / "build_release.bat")
        require_tokens("loader smoke", main_cpp_for_manifest + build_release, (
            "--qiewer-loader-smoke",
            "Qiewer.exe loader smoke test failed",
            "Qiewer.embedded.manifest",
        ), failures)

    settings_ui_cpp = (SRC / "settings.cpp").read_text(encoding="utf-8")
    settings_persistence_cpp = (SRC / "settings_persistence.cpp").read_text(encoding="utf-8")
    file_associations_cpp = (SRC / "file_associations.cpp").read_text(encoding="utf-8")
    settings_cpp = settings_ui_cpp + settings_persistence_cpp + file_associations_cpp
    declaration = re.search(r"std::array<std::wstring_view,\s*(\d+)>\s+kAssociationExtensions", file_associations_cpp)
    block = re.search(r"kAssociationExtensions\s*=\s*\{(.*?)\};", file_associations_cpp, re.S)
    if not declaration or not block:
        failures.append("cannot parse association extension array")
    else:
        declared = int(declaration.group(1))
        actual_count = len(re.findall(r'L"\.[^"]+"', block.group(1)))
        if declared != actual_count:
            failures.append(f"association count mismatch: declared {declared}, found {actual_count}")
        association_exts = set(re.findall(r'L"(\.[^"]+)"', block.group(1)))
        format_policy_cpp = (SRC / "image_format_policy.cpp").read_text(encoding="utf-8")
        catalogue_path = ROOT / "external/QiewerAdvancedPreview/preview/include/qiewer_preview/format_catalogue.h"
        catalogue = read_text_if_present(catalogue_path)
        feature_constants = dict(re.findall(
            r"constexpr FormatFeature (\w+)\s*=\s*(.*?);", catalogue, re.S))

        def catalogue_features(expression: str, visited: frozenset[str] = frozenset()) -> set[str]:
            features = set(re.findall(r"FormatFeature::(\w+)", expression))
            for name in re.findall(r"\b(k[A-Za-z_]\w*)\b", expression):
                if name in visited or name not in feature_constants:
                    raise ValueError(f"unresolved format feature constant: {name}")
                features.update(catalogue_features(feature_constants[name], visited | {name}))
            return features

        entries = re.findall(
            r'\{L"(\.[^"]+)",\s*FormatRoute::\w+,\s*([^}]+)\}', catalogue)
        if not entries or "DescribeFormat" not in format_policy_cpp:
            failures.append("cannot parse shared image format catalogue or missing host adapter")
        else:
            try:
                scan_exts = {extension for extension, expression in entries
                             if "ImageExtension" in catalogue_features(expression)}
            except ValueError as error:
                failures.append(str(error))
                scan_exts = set()
            if association_exts != scan_exts:
                missing = sorted(scan_exts - association_exts)
                extra = sorted(association_exts - scan_exts)
                failures.append(
                    f"association/browser extension sets differ: missing={missing}, extra={extra}")

    settings_h = (SRC / "settings.h").read_text(encoding="utf-8")
    app_fields = parse_struct_fields(settings_h, "AppSettings")
    duplicates = sorted({field for field in app_fields if app_fields.count(field) > 1})
    if duplicates:
        failures.append(f"AppSettings duplicate fields: {', '.join(duplicates)}")
    require_tokens("settings", settings_h + settings_cpp, (
        "overwriteOriginal", "rotateAutoSave",
        "staticImageEditorExecutable", "rawEditorExecutable", "psdEditorExecutable", "aiEditorExecutable",
        "editorAutoDetectionCompleted", "autoFit", "autoSaveEdits", "replaceSourceAfterFormatChange", "lastViewedPath",
        "associationExtensionMask", "kIdAssociationGroupBase", "kAssociationGroupMasks", "文件关联格式",
        "RegisterOpenWithCurrentExecutable", "OpenWindowsDefaultAppsSettings"), failures)

    main_cpp = (SRC / "main.cpp").read_text(encoding="utf-8")
    edit_session_cpp = (SRC / "edit_session.cpp").read_text(encoding="utf-8")
    image_cache_runtime = read_text_if_present(SRC / "image_cache_runtime.h")
    compare_session_runtime = read_text_if_present(SRC / "compare_session_runtime.h")
    pdf_session_runtime = read_text_if_present(SRC / "pdf_session_runtime.h")

    # MSVC-only/full-GUI compile regressions that core tests cannot see.
    if "std::wifstream input(std::filesystem::path(resultPath));" in main_cpp:
        failures.append("MSVC vexing-parse regression in custom PNG worker result reader")
    if "IsRasterImageExtension" in main_cpp:
        failures.append("undefined IsRasterImageExtension reference returned")
    custom_start = extract_function(main_cpp, "void StartCustomCompressionFromCrop(")
    baseline_decl = custom_start.find("std::shared_ptr<DecodedImage> finalBaseline;")
    baseline_use = custom_start.find("if (finalBaseline)")
    if baseline_decl < 0 or baseline_use < 0 or baseline_decl > baseline_use:
        failures.append("custom compression finalBaseline declaration is outside its use scope")
    png_worker = extract_function(main_cpp, "int ViewerApp::RunCustomPngBatchWorker(")
    if "DecodePath(" in png_worker or "DecodeImageFile(" not in png_worker:
        failures.append("static custom PNG worker must decode candidates through DecodeImageFile")
    encode_body = extract_function(main_cpp, "HRESULT EncodeImageToFile(")
    if "const fasticc::AppSettings& saveSettings" in encode_body:
        failures.append("stale unused saveSettings remains in EncodeImageToFile")
    if "std::max(1, client.bottom - client.top)" in settings_cpp:
        failures.append("MSVC LONG/int std::max mismatch remains in settings scrolling")
    if "std::max(1, extent.cx + horizontalPadding)" in main_cpp or \
       "extent.cy + verticalPadding," in extract_function(main_cpp, "bool MeasureOperationMenuItem("):
        failures.append("MSVC LONG/int std::max mismatch remains in operation-menu measurement")
    sequence_cpp = (SRC / "sequence_runtime.cpp").read_text(encoding="utf-8")
    operation_gate_cpp = read_text_if_present(SRC / "operation_gate.cpp")
    sequence_session_h = (SRC / "sequence_session_runtime.h").read_text(encoding="utf-8")
    stale_constants = (
        "kSequencePrefetchCount", "kSequenceInitialBufferFrames",
        "kSequenceResumeBufferFrames", "kSequenceCacheItemLimit", "kMaximumCacheBytes")
    present = [name for name in stale_constants if name in main_cpp]
    if present:
        failures.append(f"stale fixed cache constants remain: {', '.join(present)}")
    require_tokens("main", main_cpp, (
        # Phase 1: shared scheduling/cache/save/undo infrastructure.
        "imageCache_.RecalculateCpuBytes()", "PushUndoSnapshot", "DiscardLatestUndoSnapshotIfImage",
        "ResolveSavePolicy", "CreateUndoBackup", "ReapAuxiliaryThreads",
        # Phase 2: exact-clock sequence playback and two playback modes.
        "PlaybackTicker", "ResolveSequenceClockTarget",
        "BufferedPlayback", "BufferedSequenceFramesAhead",
        # Phase 3: RAW and animation isolation/runtime.
        "DecodeRawPreviewIsolated", "BuildAnimationTimeline",
        "DecodeAnimatedGifWithWic", "DecodeGenericAnimatedFramesWithWic",
        # Phase 4: editing/auto optimize/save.
        "EnterEditWorkspace", "ConfirmCrop",
        "RotateJpegLosslessly", "SaveCurrentEdits", "UndoLastEdit", "RedoLastEdit",
        # Phase 5: comparison/editor/settings integration.
        "ToggleCompareMode", "ShowImageContextMenu", "EditCurrentImage", "LaunchEditor",
        "ShowSettingsDialog", "ScanImageFolder",
        # Phase 6: DPI and compact context-sensitive toolbar.
        "WM_DPICHANGED", "UpdateToolbarState", "kSequenceToolbarHeight",
        # 4.3/current: EditWorkspace-owned auto optimize, absolute sequence cache,
        # antialiased vector glyphs, and current crop/edit integration.
        "EnsureEditorAutoOptimizePlan", "editorAutoStrengthButton_", "editorAutoLuminanceButton_",
        "editorAutoColorButton_", "QueueQuickEditSaveAndExit", "QueueSequencePrefetch",
        "sequenceSession_.AllFramesResident()", "IsSequenceFrameGpuReady",
        "ConfirmEditorCrop",
        # 4.3.2 verification: edit/source identity, rollback, cancellation,
        # display-profile history refresh, and allocation-safe async startup.
        "currentImageMatchesSource_", "imageMatchesSource",
        "RollbackLatestUndoSnapshotIfImage",
        "ReloadForMonitorChange(true)", "new (std::nothrow)",
        "shuttingDown_.load()",
        # 4.4: latest-only RAW navigation, stable sequence-buffer UI, AutoFit,
        # automatic save/format conversion, last-session restore and chroma key.
        "sequenceSession_.UpdateBufferUi(", "ApplyConfiguredInitialView",
        "settings_.autoSaveEdits", "MovePathToRecycleBin", "VerifySavedImageFile",
        "RememberCurrentPathForNextSession", "EnterChromaMode", "StartChromaPreview",
        "ApplyChromaKey", "ChromaBackgroundMode", "TrackPopupMenu"), failures)
    require_tokens("sequence session", sequence_session_h, (
        "ResolveSequencePlaybackMode", "DropFrameWarmup", "RequestPlaybackWarmup",
        "StartBufferedPlayback", "StopPlayback", "ReconcilePlayback"), failures)

    subclass_body = extract_function(main_cpp, "void SubclassToolbarButton(HWND button)")
    for token in (
        "SetPropW", "SetWindowLongPtrW",
        "ToolbarButtonWndProc", "originalButtonProc_",
        "RemovePropW"):
        if token not in subclass_body:
            failures.append(f"toolbar subclass implementation regression: missing {token}")
    create_button_body = extract_function(main_cpp, "HWND CreateOwnerButton(")
    if "SubclassToolbarButton(button)" not in create_button_body:
        failures.append("owner-drawn toolbar buttons are not subclassed")

    tooltip_body = extract_function(main_cpp, "void CreateToolbarTooltips()")
    tooltip_helper = extract_function(main_cpp, "void AddToolbarTooltip(")
    tooltip_catalog = (SRC / "tooltip_catalog.cpp").read_text(encoding="utf-8")
    for token, haystack in (
        ("TOOLTIPS_CLASSW", tooltip_body),
        ("TTM_ADDTOOLW", tooltip_helper),
        ("TooltipId::Chroma", tooltip_body + tooltip_catalog)):
        if token not in haystack:
            failures.append(f"toolbar tooltip regression: missing {token}")
    if "autoOptimizeTooltipText_.c_str()" not in tooltip_body or 'L"自动优化：' not in main_cpp:
        failures.append('toolbar tooltip regression: dynamic auto-optimize tooltip missing')
    create_toolbar = extract_function(main_cpp, "void CreateToolbarButtons()")
    initialize_body = extract_function(main_cpp, "HRESULT Initialize(HINSTANCE instance)")
    deferred_startup_body = extract_function(main_cpp, "case kMessageDeferredStartup:")
    if "CreateToolbarTooltips();" not in initialize_body and "CreateToolbarTooltips();" not in deferred_startup_body:
        # case labels are not regular functions; fall back to the complete source
        # and require the deferred startup message to be the owner of tooltip init.
        if "case kMessageDeferredStartup:" not in main_cpp or "CreateToolbarTooltips();" not in main_cpp:
            failures.append("toolbar tooltip regression: tooltip system is never initialized after hwnd_ is assigned")
    if "CreateToolbarTooltips();" in create_toolbar:
        failures.append("toolbar tooltip regression: tooltip system is initialized before hwnd_ is assigned")
    for token in (
        'settingsButton_ = CreateOwnerButton(L"", kButtonSettings)',
        'sequenceButton_ = CreateOwnerButton(L"", kButtonSequence)',
        'openButton_ = CreateOwnerButton(L"", kButtonOpen)',
        'operationsButton_ = CreateOwnerButton(L"工具", kButtonOperations',
        'autoOptimizeButton_ = CreateOwnerButton(L"编辑", kButtonAutoOptimize'):
        if token not in create_toolbar:
            failures.append(f"toolbar presentation regression: missing {token}")
    for retired in ('compareButton_', 'chromaKeyButton_', 'constexpr UINT kButtonCompare =', 'constexpr UINT kButtonChromaKey =', 'constexpr UINT kButtonCrop =', 'buttons_[4]'):
        if retired in main_cpp:
            failures.append(f"retired hidden toolbar control resurrected: {retired}")
    if 'kOperationCompare' not in main_cpp or 'kEditorToolMask' not in main_cpp:
        failures.append("Compare is no longer reachable through 工具 or 抠像 is missing from 编辑")

    owner_draw = extract_function(main_cpp, "bool DrawOwnerButton(DRAWITEMSTRUCT* item)")
    for token in ("IDC_SIZEWE", "cancelAction", "confirmAction", "transparency checkerboard", "Stronger hover"):
        if token not in main_cpp and token not in owner_draw:
            failures.append(f"hover/chroma UI regression: missing {token}")
    glyph_body = extract_function(main_cpp, "void DrawToolbarGlyph(HDC dc, UINT id")
    for token in ("case kButtonSequence: icon = Icon::Video;", "case kButtonSettings: icon = Icon::Settings;"):
        if token not in glyph_body:
            failures.append(f"toolbar glyph regression: missing {token}")
    chroma_start = extract_function(main_cpp, "void StartChromaPreview(")
    chroma_worker = extract_function(main_cpp, "void StartChromaPreviewWorker(")
    chroma_pipeline = chroma_start + chroma_worker
    if "kMaximumInteractivePreviewEdge" not in chroma_pipeline or "fastPreview" not in chroma_pipeline:
        failures.append("chroma proxy-preview regression")
    if "void DrawCenteredStatusOverlay()" not in main_cpp or "正在生成抠像预览" not in main_cpp:
        failures.append("centered processing overlay regression")
    win32_dialogs_cpp = (SRC / "win32_dialogs.cpp").read_text(encoding="utf-8")
    if ("int ShowCenteredMessageBox(" not in main_cpp or
            win32_dialogs_cpp.count("::MessageBoxW(") != 1 or
            any(token not in win32_dialogs_cpp for token in
                ("WH_CBT", "HCBT_ACTIVATE", "UnhookWindowsHookEx"))):
        failures.append("modal prompt centering regression")
    chroma_cpp = (SRC / "chroma_key.cpp").read_text(encoding="utf-8")
    for token in ("SrgbLinearLut", "CbrtLut", "FastCbrt01"):
        if token not in chroma_cpp:
            failures.append(f"chroma conversion performance regression: missing {token}")

    for module in ("preview_proxy.cpp", "edit_recipe.cpp", "thread_pool.cpp"):
        if not (SRC / module).exists():
            failures.append(f"4.5 architecture module missing: {module}")
    if "kMaximumInteractivePreviewEdge = 2560u" not in (SRC / "preview_proxy.h").read_text(encoding="utf-8"):
        failures.append("2560 interactive proxy cap regression")
    for token in ("QueueRecipeSave", "recipeSave_.BeginSubmission(", "recipeSave_.EnqueueLatest("):
        if token not in main_cpp:
            failures.append(f"background recipe save regression: missing {token}")
    recipe_worker = extract_function(main_cpp, "void StartRecipeSaveWorker()")
    for token in ("recipeSave_.WaitTakeNext()", "latestGenerationToken",
                  "token->load(std::memory_order_acquire) != generation"):
        if token not in recipe_worker:
            failures.append(f"background recipe save latest-only cancellation regression: missing {token}")
    raw_cpp = (SRC / "raw_worker.cpp").read_text(encoding="utf-8")
    # 4.5.9 deliberately removes the old resident RAW server. Embedded JPEGs
    # stay in-process; the rare Shell/vendor fallback is a bounded one-shot job.
    for token in ("--raw-worker", "ExtractEmbeddedRawPreview", "WriteBytesAtomic",
                  "JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE", "JOB_OBJECT_LIMIT_PROCESS_MEMORY"):
        if token not in raw_cpp:
            failures.append(f"bounded RAW fallback regression: missing {token}")
    for forbidden in ("--raw-worker-server", "PersistentRawWorkerClient",
                      "ForegroundRawWorkerClient", "BackgroundRawWorkerClient"):
        if forbidden in raw_cpp:
            failures.append(f"resident RAW worker must stay removed: {forbidden}")
    if "FlushFileBuffers(file);" in raw_cpp:
        failures.append("disposable RAW cache still forces FlushFileBuffers")
    if "rawRasterCompanionPaths" not in (SRC / "file_scan.h").read_text(encoding="utf-8"):
        failures.append("folder scan no longer builds the RAW/raster companion index")
    file_scan_cpp = (SRC / "file_scan.cpp").read_text(encoding="utf-8")
    for token in ("kMaximumExplorerPropertySortFiles", "SortImagePathsNaturally(files)",
                  "GPS_FASTPROPERTIESONLY", "if (shouldCancel && shouldCancel()) return"):
        if token not in file_scan_cpp:
            failures.append(f"large-folder navigation responsiveness regression: missing {token}")
    large_folder_guard = file_scan_cpp.find("if (files.size() > kMaximumExplorerPropertySortFiles)")
    explorer_sort_lookup = file_scan_cpp.find("ReadExplorerSortColumns(directory, columns, shouldCancel)", large_folder_guard)
    if large_folder_guard < 0 or explorer_sort_lookup < 0 or large_folder_guard > explorer_sort_lookup:
        failures.append("large folders must bypass Explorer property sorting before Shell lookup")

    chroma_header = (SRC / "chroma_key.h").read_text(encoding="utf-8")
    recipe_header = (SRC / "edit_recipe.h").read_text(encoding="utf-8")
    for text, label in ((chroma_header, "chroma options"), (recipe_header, "edit recipe")):
        if "connectivityStrictness" not in text:
            failures.append(f"local chroma continuity strictness missing from {label}")
    for token in ("kButtonChromaConnectivityScrub", "ReadChromaConnectivity", "连通限制"):
        if token not in main_cpp:
            failures.append(f"local chroma continuity UI regression: missing {token}")

    for forbidden in ("TRACKBAR_CLASSW", "TBS_VERT", "TBM_GETPOS", "strengthSlider_"):
        if forbidden in main_cpp:
            failures.append(f"native strength slider residue remains: {forbidden}")

    for forbidden in ("kContextOpenWith", "使用其他程序打开"):
        if forbidden in main_cpp:
            failures.append(f"removed Open-With context entry returned: {forbidden}")

    for retired in ("kRawNavigationDebounceTimerId", "DispatchPendingRawNavigation", "PendingRawNavigation"):
        if retired in main_cpp or retired in (SRC / "image_load_runtime.h").read_text(encoding="utf-8"):
            failures.append(f"obsolete RAW-only navigation authority remains: {retired}")

    buffer_ui = extract_function(main_cpp, "void UpdateSequenceBufferUiState()")
    for token in ("IsSequenceFrameGpuReady(sequenceSession_.Cursor())", "BufferedSequenceFramesAhead", "sequenceSession_.UpdateBufferUi("):
        if token not in buffer_ui:
            failures.append(f"stable sequence buffer UI regression: missing {token}")

    chroma_background = extract_function(main_cpp, "void CycleChromaBackground()")
    for token in ("CreatePopupMenu", "TrackPopupMenu", "ChromaBackgroundMode::Transparent", "ChromaBackgroundMode::Red"):
        if token not in chroma_background:
            failures.append(f"chroma background selector regression: missing {token}")

    chroma_start = extract_function(main_cpp, "void StartChromaPreview(")
    chroma_worker = extract_function(main_cpp, "void StartChromaPreviewWorker(")
    chroma_pipeline = chroma_start + chroma_worker
    for token in ("chromaGeneration_", "ApplyChromaKey", "ChromaKeySelectionMode::Local",
                  "BuildChromaKeyDistanceCache", "ChromaKeyDistanceCacheMatches"):
        if token not in chroma_pipeline:
            failures.append(f"chroma async preview regression: missing {token}")
    chroma_confirm = extract_function(main_cpp, "void ConfirmChromaSample(")
    if ("!chromaSessionUsesDocument_" not in chroma_confirm or
            "!editWorkspaceRuntime_.Session().Active()" not in chroma_confirm or
            "SamePath(editWorkspaceRuntime_.SourcePath(), CurrentSourcePath())" not in chroma_confirm or
            "StartChromaPreview(chromaSeedX_, chromaSeedY_, false, false, true)" not in chroma_confirm):
        failures.append("chroma confirmation does not run high-quality edge decontamination")
    chroma_ready = extract_function(main_cpp, "void HandleChromaReady(")
    for token in ("fasticc::MaskState nextMask = sessionState.mask",
                  "BeginChromaStateGroup",
                  "nextMask.AppendChromaOperation",
                  "chromaOperation.chromaSample = result->sample",
                  "chromaOperation.chromaMode = result->selectionMode",
                  "sessionState.mask = std::move(nextMask)",
                  "editWorkspaceRuntime_.Session().Checkpoint(",
                  "dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();",
                  "RefreshEditSessionPreview"):
        if token not in chroma_ready:
            failures.append(f"high-quality Session chroma commit regression: missing {token}")
    if "MaskStateFromRenderedAlpha" in chroma_ready:
        failures.append("high-quality Session chroma commit stores rendered alpha instead of semantic operations")
    for retired in ("editWorkspaceRuntime_.AppendRecipeOperation(operation)",
                    "ApplyConfirmedChromaResult", "EnsureRecipeSource()"):
        if retired in chroma_ready:
            failures.append(f"legacy chroma commit writer remains reachable: {retired}")

    session_render = extract_function(edit_session_cpp, "std::shared_ptr<DecodedImage> RenderEditSession(")
    for token in ("state.mask.chromaOperations", "ApplyEditRecipe(*current, chromaRecipe",
                  "ApplyMaskState(*current, state.mask"):
        if token not in session_render:
            failures.append(f"Session chroma render regression: missing {token}")
    # The renderer now passes a typed result sink to recursive replay, so the
    # call is formatted across lines. Match the call locally while retaining
    # the immutable prior-state requirement instead of depending on one exact
    # whitespace/layout spelling.
    prior_state_replay = re.search(
        r"RenderEditSession\(\s*original,\s*\*state\.renderBaseState",
        session_render,
        flags=re.DOTALL,
    )
    if "state.renderBaseState" not in session_render or not prior_state_replay:
        failures.append("Session Chroma renderer lacks immutable prior-state replay")

    # 4.5.97+ retired the legacy bottom thumbnail strip.  The F-key viewport
    # browser is the canonical thumbnail UI for both normal and Compare workspaces.
    for token in ("kButtonThumbnailList", "ToggleViewportThumbnailBrowserAtCursor",
                  "DrawNormalThumbnailBrowser", "HandleNormalThumbnailBrowserClick",
                  "QueueNormalThumbnailBrowserPrefetch", "ToggleCompareThumbnailBrowser"):
        if token not in main_cpp:
            failures.append(f"viewport thumbnail browser regression: missing {token}")
    if "ComparePaneAtPoint(point.x, point.y)" not in main_cpp or "ToggleCompareThumbnailBrowser(pane)" not in main_cpp:
        failures.append("F thumbnail browser cannot target the compare pane under the cursor")

    # Model3D is a standalone single-file viewer, like PDF. It must not expose
    # a user-facing Exit/Open path or participate in ordinary folder navigation.
    preview_probe_cpp = read_text_if_present(
        ROOT / "external" / "QiewerAdvancedPreview" / "preview" / "src" / "preview_probe.cpp")
    model_toolbar_start = preview_probe_cpp.find("static const std::vector<PreviewToolbarAction> model{")
    model_toolbar_end = preview_probe_cpp.find("static const std::vector<PreviewToolbarAction> hdr{", model_toolbar_start + 1)
    if model_toolbar_start < 0 or model_toolbar_end < 0:
        failures.append("Model3D toolbar profile is missing")
    else:
        model_toolbar = preview_probe_cpp[model_toolbar_start:model_toolbar_end]
        if "PreviewCommand::Exit" in model_toolbar or "PreviewCommand::Open" in model_toolbar:
            failures.append("Model3D toolbar still exposes Exit/Open instead of single-file viewer semantics")
    navigate_model = extract_function(main_cpp, "void Navigate(int direction)")
    if "if (CurrentFileUsesStandaloneViewer()) return;" not in navigate_model:
        failures.append("PDF/Model3D standalone viewers still participate in ordinary Next/Previous folder navigation")
    if ("kButtonPreviewPrevious" in main_cpp or "kButtonPreviewNext" in main_cpp or
            "previewPreviousButton_" in main_cpp or "previewNextButton_" in main_cpp):
        failures.append("stale AdvancedPreview previous/next controls remain")

    if "InstallCrashDiagnostics" not in main_cpp or "AppendDiagnosticLog" not in main_cpp:
        failures.append("RAW/navigation diagnostics are not installed")

    save_current_44 = extract_function(main_cpp, "bool SaveCurrentEdits(const fasticc::ViewerSaveRequest& request = {})")
    for token in ("HasMeaningfulAlpha", "formatConversion", "replaceSourceAfterFormatChange",
                  "MovePathToRecycleBin", "QueueFolderScan"):
        if token not in save_current_44:
            failures.append(f"alpha format-conversion workflow regression: missing {token}")

    overwrite_save = extract_function(main_cpp, "bool SaveImageOverOriginal(")
    if "VerifySavedImageFile(temporary," not in overwrite_save:
        failures.append("overwrite save is not verified against expected dimensions/alpha before replacing the source")

    if "ClearEditHistory();" in save_current_44:
        failures.append("save/format conversion still destroys the existing undo/redo chain")
    if "saveStatusWarning_" not in save_current_44:
        failures.append("format-conversion recycle failure has no non-blocking status")

    try_start_sequence = extract_function(main_cpp, "void TryStartBufferedSequencePlayback()")
    if "sequenceSession_.RequestPlaybackWarmup()" not in try_start_sequence or "sequenceSession_.StartBufferedPlayback" not in try_start_sequence:
        failures.append("sequence warm-up/start behavior is no longer owned by SequenceSessionRuntime")
    if "ShouldFullyBufferBeforeFirstPlayback()" in main_cpp:
        failures.append("sequence first play still waits for an unnecessary full-resident buffer")
    if "InitialSequenceBufferFrames()" not in try_start_sequence or "ResumeSequenceBufferFrames()" not in try_start_sequence:
        failures.append("sequence startup/resume buffering thresholds are not used")
    if "SequenceAvailableFramesAhead()" not in main_cpp:
        failures.append("non-loop sequence buffering is not clamped to reachable frames")
    upload_sequence = extract_function(main_cpp, "size_t UploadSequenceFramesToGpu(")
    if "SequenceCanStayFullyResident()" not in upload_sequence:
        failures.append("GPU uploader cannot progressively fill a fully resident sequence")
    if "sequenceSession_.GpuBudgetBytes()" not in main_cpp:
        failures.append("sequence GPU budget is not frozen during first full-buffer fill")
    if "sequenceSession_.UpdateBufferUi(" not in buffer_ui:
        failures.append("sequence buffer UI state-machine regression: ViewerApp bypasses SequenceSessionRuntime")
    for token in ("ResolveSequenceBufferUiState", "runtimeState_.bufferUi", "buffering_"):
        if token not in sequence_session_h:
            failures.append(f"sequence buffer UI owner regression: missing {token}")

    if "SetTimer(hwnd_, kSequenceTimerId" in main_cpp or re.search(r"\bkSequenceTimerId\b", main_cpp):
        failures.append("old sequence WM_TIMER driver remains")
    for token in ('L"/select,""', '+ L"""'):
        if token in main_cpp:
            failures.append(f"suspicious malformed string literal remains: {token}")

    # Recipe/Proxy refactors retired these helpers. Keep the validator from
    # accidentally protecting dead source just because an old token once existed.
    retired_main_helpers = (
        "IsPreferredRasterExtension", "PreferredRasterRank", "EqualTextInsensitive",
        "ParseUnsignedDigits", "ReleaseThumbnailBitmap", "MakeCroppedImage",
        "SaveCropToDefaultFolder", "HandleOptimizeStrengthChanged",
    )
    for forbidden in retired_main_helpers:
        if forbidden in main_cpp:
            failures.append(f"retired main helper remains: {forbidden}")
    if "EncodeHBitmapPng(" in raw_cpp:
        failures.append("retired raw HBITMAP-to-file encoder remains")
    if re.search(r"\bParseDouble\s*\(", settings_cpp):
        failures.append("retired settings ParseDouble helper remains")

    # 4.5.7 performance/logic regressions.
    auto_cpp = (SRC / "auto_optimize.cpp").read_text(encoding="utf-8")
    preview_cpp = (SRC / "preview_proxy.cpp").read_text(encoding="utf-8")
    preview_h = (SRC / "preview_proxy.h").read_text(encoding="utf-8")
    if ("kMessagePrefetchFailed" not in main_cpp or
            "std::unordered_set<LogicalPathKey> sequenceFailedPaths_" not in image_cache_runtime or
            "RecordPrefetchFailure" not in image_cache_runtime):
        failures.append("sequence prefetch failure state/backoff is missing")
    prefetch_ready = extract_function(main_cpp, "void HandlePrefetchReady()")
    if "HandlePrefetchFailed" in prefetch_ready:
        failures.append("prefetch failure is still routed through the Ready handler")
    queue_sequence = extract_function(main_cpp, "void QueueSequencePrefetch(")
    if ("imageCache_.QueuePrefetchCandidate(" not in queue_sequence or
            "sequenceFailedPaths_.find(request.key)" not in image_cache_runtime):
        failures.append("failed sequence frames can be immediately requeued in the same epoch")
    if "ToneCurveContext" not in auto_cpp or "BuildToneCurveContext(plan)" not in auto_cpp:
        failures.append("auto optimize tone curve is not precomputed once per image")
    if "std::nth_element(upperBegin, upperBegin, values.end())" in auto_cpp:
        failures.append("Percentile still contains the redundant upper nth_element")
    apply_auto = extract_function(auto_cpp, "std::shared_ptr<DecodedImage> ApplyAutoOptimize(")
    if "return BlendImages(source, *full" in apply_auto:
        failures.append("auto optimize strength still performs a second full-image BlendImages pass")
    if "std::make_shared<DecodedImage>(source)" in preview_cpp:
        failures.append("small preview proxy still deep-copies the entire DecodedImage")
    if "bool produceDisplayPixels" not in preview_h or "if (produceDisplayPixels)" not in preview_cpp:
        failures.append("preview display plane is not opt-in")
    recipe_worker = extract_function(main_cpp, "void StartRecipeSaveWorker()")
    if ("recipeSave_.StartWorker(" not in recipe_worker or
            "recipeSave_.WaitTakeNext()" not in recipe_worker):
        failures.append("background recipe saves are not using the dedicated latest-only worker")
    if "recipeSaveComputeMutex_" in main_cpp:
        failures.append("old per-save thread serialization mutex remains")
    if "GetCachedSolidColorBrush" not in main_cpp or "ClearCachedSolidBrushes" not in main_cpp:
        failures.append("fixed Direct2D brushes are not cached with the render target")

    # 4.5.8 browsing-pipeline regressions: current-image proxy work must stay
    # independent from full-resolution upgrades and background prefetch.
    browse_cpp = (SRC / "browse_runtime.cpp").read_text(encoding="utf-8")
    browse_h = (SRC / "browse_runtime.h").read_text(encoding="utf-8")
    for token in ("AdvanceBrowseNavigation", "burstCount"):
        if token not in browse_cpp:
            failures.append(f"browse runtime regression: missing {token}")
    for token in ("BuildSettledWorkingSetOffsets", "FindDirectionalCandidateIndexNoWrap"):
        if token not in browse_h:
            failures.append(f"browse runtime regression: missing {token}")
    for token in ("StartUpgradeWorker", "QueueFullUpgrade", "backgroundUpgrade",
                  "ForegroundPreviewEdge()", "THREAD_PRIORITY_BELOW_NORMAL"):
        if token not in main_cpp:
            failures.append(f"4.5.8 browsing pipeline regression: missing {token}")
    for token in ("CreateDecoderNativeScaledSource", "IWICBitmapSourceTransform"):
        if token not in wic_image_decode:
            failures.append(f"4.5.8 WIC native-scaling regression: missing {token}")
    handle_ready_458 = extract_function(main_cpp, "void HandleAsyncImageReady(")
    if "QueueCurrentDecode(result->path, result->generation, 0u" in handle_ready_458:
        failures.append("foreground proxy still immediately queues a full decode")
    proactive_prefetch = extract_function(main_cpp, "void QueueProactiveFolderPrefetch()")
    if "ForegroundPreviewEdge()" not in proactive_prefetch:
        failures.append("folder prefetch is no longer viewport bounded")
    decode_path_start_458 = main_cpp.find("HRESULT DecodePath(")
    decode_path_458 = main_cpp[decode_path_start_458:decode_path_start_458 + 6500] if decode_path_start_458 >= 0 else ""
    if "!backgroundPrefetch" not in decode_path_458:
        failures.append("background RAW decode can re-enter isolated vendor fallback")
    raw_cpp_458 = (SRC / "raw_worker.cpp").read_text(encoding="utf-8")
    for token in ("NormalizeRawPreviewEdge", "ParseJpegCandidate", "PreviewDisplayRank",
                  "BetterPreviewCandidate", "if (!RawPreviewCancelled(shouldCancel) && !enough())",
                  "scan(0u, std::min(length, kFastHeadBytes))", "ExtractEmbeddedRawPreview"):
        if token not in raw_cpp_458:
            failures.append(f"RAW preview selection/cache regression: missing {token}")

    # 4.5.9 sequence/UI/chroma/navigation regressions.
    for token in ("sequenceSession_.Available()", "RefreshSequenceAvailability",
                  "PathBelongsToRetainedSequence",
                  "kButtonChromaAdd", "kButtonChromaSubtract", "ChromaCombineMode::Subtract"):
        if token not in main_cpp:
            failures.append(f"4.5.9 UI/navigation regression: missing {token}")
    sequence_gated_459 = (
        ("sequenceActive ||" in main_cpp and "normalWorkspace &&" in main_cpp and "sequenceSourceReady && !dirty_" in main_cpp) or
        ("case fasticc::ToolbarLayoutMode::Sequence:" in main_cpp and "add(kButtonSequence);" in main_cpp and
         "sequenceSourceReady && !dirty_" in main_cpp)
    )
    if not sequence_gated_459:
        failures.append("sequence button is not gated by decoded/static current-source readiness while still allowing buffer-mode exit")
    for token in ("BuildNormalThumbnailBrowserLayout", "normalThumbnailBrowserState_.scrollRow",
                  "layout.visibleRows", "layout.visibleCapacity"):
        if token not in main_cpp:
            failures.append(f"adaptive viewport thumbnail browser regression: missing {token}")
    if "RGB(164, 164, 164)" not in main_cpp:
        failures.append("disabled toolbar glyph/text gray regressed")
    settings_header_459 = (SRC / "settings.h").read_text(encoding="utf-8")
    if "autoOptimizeStrength" in settings_header_459:
        failures.append("retired normal-browser auto optimize strength setting remains")
    editor_auto_plan_459 = extract_function(main_cpp, "bool EnsureEditorAutoOptimizePlan()")
    for token in ("autoState.intent = fasticc::AutoOptimizeIntent{true, 0.80f, 1.0f, 1.0f}",
                  "autoState.strength = 0.80f", "autoState.luminanceStrength = 1.0f",
                  "autoState.colorStrength = 1.0f"):
        if token not in editor_auto_plan_459:
            failures.append(f"current EditWorkspace auto optimize default regression: {token}")
    if "RestoreChromaKeySelection" not in chroma_cpp or "ChromaKeyCombineMode" not in recipe_header:
        failures.append("chroma +/- accumulate/subtract implementation is incomplete")
    if "subtractRemoval / currentRemoval" not in chroma_cpp:
        failures.append("soft chroma subtraction no longer performs true mask subtraction")

    # 4.5.10 remaining browsing/shutdown/sequence race fixes.
    cancel_prefetch_4510 = extract_function(
        main_cpp, "void CancelSpeculativePrefetch()")
    # 4.5.119: clearing ownership before CancelSynchronousIo completes allows a
    # new epoch to decode the same path concurrently with the cancelled worker.
    # Either the historical eager-clear contract or the stronger deferred-owner
    # contract is acceptable; the latter requires worker selection to block on
    # ownership from any epoch until the old worker erases it.
    deferred_prefetch_owner = (
        "ResetPrefetchForNewEpoch" in cancel_prefetch_4510 and
        "Preserve in-flight ownership until the cancelled worker unwinds" in image_cache_runtime and
        "prefetchInFlight_.find(item.key) == prefetchInFlight_.end()" in image_cache_runtime
    )
    if not deferred_prefetch_owner:
        failures.append("sequence re-entry can still be blocked by stale prefetch in-flight ownership")
    if "std::unordered_map<LogicalPathKey, PrefetchInFlightState> prefetchInFlight_" not in image_cache_runtime:
        failures.append("prefetch in-flight ownership is not epoch tagged in ImageCacheRuntime")
    else:
        require_tokens("quality-aware prefetch in-flight ownership", image_cache_runtime + main_cpp, (
            "struct PrefetchInFlightState",
            "std::uint64_t epoch = 0",
            "std::uint32_t maximumEdge = 0",
            "bool sequenceProxy = false",
            "PrefetchInFlightSatisfies",
        ), failures)
    if "CancelSynchronousIo" not in main_cpp or "ArmShutdownWatchdog" not in main_cpp:
        failures.append("Windows decoder shutdown/cancellation guard is missing")
    if "TerminateProcess(GetCurrentProcess(), ERROR_TIMEOUT)" in main_cpp:
        failures.append("shutdown watchdog must not terminate the application with active file recovery duties")
    if "TerminateProcess(GetCurrentProcess(), 0u)" in main_cpp:
        failures.append("shutdown watchdog can still fake a successful normal exit")
    load_current_4510 = extract_function(main_cpp, "void LoadCurrent(")
    ready_4510 = extract_function(main_cpp, "void HandleAsyncImageReady(")
    if "ArmCurrentFullUpgrade(1600u)" in load_current_4510 or "ArmCurrentFullUpgrade(1600u)" in ready_4510:
        failures.append("Fit browsing still automatically upgrades viewport proxies to Full")
    if ": 90u;" in load_current_4510:
        failures.append("camera JPEG burst debounce regression")
    start_load_workers_4510 = extract_function(main_cpp, "void StartLoadWorkers()")
    if "constexpr size_t workerCount = 2;" not in start_load_workers_4510:
        failures.append("foreground decoder concurrency is no longer bounded to two load lanes")
    start_prefetch_workers_4510 = extract_function(main_cpp, "void StartPrefetchWorker()")
    if "workerIndex == 0u" not in start_prefetch_workers_4510 or \
            "burstOnlyRasterWorker" not in start_prefetch_workers_4510 or \
            "item.sequenceProxy" not in start_prefetch_workers_4510 or \
            "item.parallelThumbnail" not in start_prefetch_workers_4510:
        failures.append("prefetch lane separation between RAW/general raster/burst raster is missing")
    refresh_sequence = extract_function(main_cpp, "void RefreshSequenceAvailability()")
    if ("sequenceSourceReady" not in main_cpp or "currentImageMatchesSource_;" not in main_cpp or
            "currentImage_->IsAnimated()" not in refresh_sequence or
            "animationSrgbFrames.size() > 1u" not in refresh_sequence):
        failures.append("sequence availability does not require a decoded current source or expose decoded animation frames")
    defaults_revision = re.search(r'DefaultsRevision", L"(\d+)"', settings_cpp)
    if not defaults_revision or int(defaults_revision.group(1)) < 530:
        failures.append("settings defaults revision predates required default migrations")
    for retired_key in ("AutoOptimizeStrength", "AutoOptimizeLuminanceStrength", "AutoOptimizeColorStrength"):
        if retired_key in settings_cpp:
            failures.append(f"retired normal-browser Auto Optimize settings key remains: {retired_key}")
    if "RequestFullForAction" in main_cpp or "PendingFullAction" in main_cpp:
        failures.append("explicit edits still promote the browsing proxy into a Full UI image")
    for token in ("HeavyImageOperationWithinBudget", "无法重新取得完整分辨率源图",
                  "ArmCurrentFullUpgrade(0u, 0u)", "QueueFullUpgrade("):
        if token not in main_cpp:
            failures.append(f"OOM-safe full-quality worker integration missing: {token}")

    # 4.5.11 PSD/chroma/crop/sequence-buffering interaction regressions.
    for token in (
            "ForegroundPreviewEdgeForPath", "DecodePsdComposite", "ReadPsdDimensions",
            "acceptablePsdEdge", "SIIGBF_THUMBNAILONLY",
            "chromaLastCombineMode_", "SequenceBufferingInteractionLocked",
            "IsCommandAllowedDuringSequenceBuffering", "ReevaluateSequenceBufferAfterFpsChange",
            "ResolveSequenceFpsRetarget"):
        if token not in main_cpp and token not in sequence_cpp:
            failures.append(f"4.5.11 regression: missing {token}")
    settings_header = (SRC / "settings.h").read_text(encoding="utf-8")
    if "ChromaLastCombineMode" not in settings_cpp or "chromaLastCombineMode" not in settings_header:
        failures.append("chroma +/- last-mode persistence is missing")
    toolbar_4511 = extract_function(main_cpp, "void UpdateToolbarState()")
    toolbar_spec_4511 = extract_function(main_cpp, "fasticc::ToolbarPresentationSpec BuildToolbarPresentationSpec()")
    if "chromaToolMode_ != ChromaToolMode::None" not in toolbar_4511 and "chromaToolMode_ != ChromaToolMode::None" not in toolbar_spec_4511:
        failures.append("chroma +/- buttons are not disabled until Global/Local is active")
    set_tool_4511 = extract_function(main_cpp, "void SetChromaToolMode(")
    set_combine_4511 = extract_function(main_cpp, "void SetChromaCombineMode(")
    if "HasPendingChromaAction()" not in set_tool_4511 or "请先应用或撤销当前预览" not in set_tool_4511:
        failures.append("switching chroma scope does not protect the pending preview")
    if "CommitPendingChromaPreviewToSession" in set_tool_4511:
        failures.append("switching chroma scope still commits the pending preview implicitly")
    if "HasPendingChromaAction()" not in set_combine_4511:
        failures.append("color-key add/restore switching does not protect the pending preview")
    if "CommitPendingChromaPreviewToSession" in set_combine_4511:
        failures.append("switching chroma combine mode still commits the pending preview implicitly")
    if "chromaCombineMode_ = chromaLastCombineMode_" not in set_tool_4511:
        failures.append("entering Global/Local does not restore the remembered +/- mode")
    handle_key_4511 = extract_function(main_cpp, "void HandleKey(")
    navigate_4511 = extract_function(main_cpp, "void Navigate(int direction)")
    navigate_chroma_locked = "IsChromaMode()" in navigate_4511 or (
        "CanNavigate()" in navigate_4511 and "state_.chromaMode" in operation_gate_cpp)
    handle_key_chroma_locked = (
        "IsChromaMode()" in handle_key_4511 or
        ("ResolveKeyRoute" in handle_key_4511 and "ctx.chromaActive = IsChromaMode()" in main_cpp)
    )
    if not handle_key_chroma_locked or not navigate_chroma_locked:
        failures.append("keyboard/navigation is not locked during chroma sessions")
    if "WM_LBUTTONDBLCLK" not in main_cpp or "CropRectToScreen()" not in main_cpp or \
            "ConfirmCrop();" not in main_cpp:
        failures.append("double-click inside the crop rectangle is not wired to canonical crop confirmation")
    read_fps_4511 = extract_function(main_cpp, "void ReadSequenceFps(")
    retarget_4511 = extract_function(main_cpp, "void ReevaluateSequenceBufferAfterFpsChange()")
    if "imageCache_.PrefetchEpoch()" in read_fps_4511 or "imageCache_.PrefetchEpoch()" in retarget_4511 or \
            "ClearGpuFrameCache" in read_fps_4511 or "ClearGpuFrameCache" in retarget_4511:
        failures.append("FPS retargeting invalidates sequence cache instead of preserving ready frames")
    if "QueueSequencePrefetch(sequenceSession_.Cursor())" not in retarget_4511:
        failures.append("FPS target increase does not queue only the missing sequence tail")
    if "sequenceSession_.ApplyFpsRetargetDecision(decision.ready)" not in retarget_4511 or             "sequenceSession_.BeginFpsRetarget()" not in read_fps_4511:
        failures.append("FPS retargeting behavior is not owned by SequenceSessionRuntime")
    decode_4511_start = main_cpp.find("HRESULT DecodeImageFileLegacy(")
    if decode_4511_start < 0:
        decode_4511_start = main_cpp.find("HRESULT DecodeImageFile(")
    decode_4511_end = main_cpp.find("HRESULT DecodePath(", decode_4511_start)
    decode_image_4511 = main_cpp[decode_4511_start:decode_4511_end] \
        if decode_4511_start >= 0 and decode_4511_end > decode_4511_start else ""
    psd_pos = decode_image_4511.find("if (IsPsdExtension(path))")
    composite_pos = decode_image_4511.find("DecodePsdComposite", psd_pos)
    embedded_pos = decode_image_4511.find("DecodeEmbeddedPreview", psd_pos)
    preview_guard_pos = decode_image_4511.find("if (preferEmbeddedPsdPreview)", psd_pos)
    if psd_pos < 0 or composite_pos < 0 or embedded_pos < 0 or preview_guard_pos < 0 or embedded_pos > composite_pos:
        failures.append("PSD foreground first-paint does not prefer the embedded preview before full composite")
    if "4096u" not in decode_image_4511 or "displayProxy = true" not in decode_image_4511:
        failures.append("PSD high-quality fallback/proxy classification is incomplete")

    decode_start = main_cpp.find("HRESULT DecodeImageFileLegacy(")
    if decode_start < 0:
        decode_start = main_cpp.find("HRESULT DecodeImageFile(")
    decode_end = main_cpp.find("HRESULT DecodePath(", decode_start)
    decode_body = main_cpp[decode_start:decode_end] if decode_start >= 0 and decode_end > decode_start else ""
    direct_wic = decode_body.find("HRESULT hr = DecodeWithWic(")
    sanitize = decode_body.find("BuildJpegWithoutIccFile")
    if direct_wic < 0 or sanitize < 0 or direct_wic > sanitize:
        failures.append("healthy JPEG fast path must run before ICC sanitization fallback")

    for retired_auto_ui in ("DrawStrengthPopupBackground", "strengthPopupVisible_",
                            "strengthToggleButton_", "EndStrengthSliderDrag"):
        if retired_auto_ui in main_cpp:
            failures.append(f"retired normal-browser Auto Optimize popup remains: {retired_auto_ui}")
    legacy_thumbnail_state = main_cpp + read_text_if_present(SRC / "split_ui.inc")
    if "thumbnailStripVisible_" in legacy_thumbnail_state or "splitPreviousThumbnailVisible_" in legacy_thumbnail_state:
        failures.append("retired bottom thumbnail-strip state still survives in main/split/selection UI")
    compare_toggle = extract_function(main_cpp, "void ToggleCompareMode()")

    rotate_body = extract_function(main_cpp, "void RotateCurrent(bool clockwise)")
    for token in (
        "CanUseLosslessSourceTransform", "CurrentSaveOverwriteBlockReason(rotateSourcePath)",
        "SaveImageOverOriginal(*rotated, &commitIdentity)", "currentImageMatchesSource_ = true"):
        if token not in rotate_body:
            failures.append(f"rotate/source-consistency regression: missing {token}")

    display_body = extract_function(main_cpp, "void DisplayLoadedImage(")
    apply_body = extract_function(main_cpp, "void ApplyEditedImage(")
    save_body = extract_function(main_cpp, "bool SaveCurrentEdits(const fasticc::ViewerSaveRequest& request = {})")
    reset_body = extract_function(main_cpp, "void ResetEditSession()")
    if "currentImageMatchesSource_ = true" not in display_body:
        failures.append("loaded source is not marked as matching disk")
    if "currentImageMatchesSource_ = false" not in apply_body:
        failures.append("edited image is not separated from disk source state")
    if "currentImageMatchesSource_ = decision.overwriteSource" not in save_body:
        failures.append("save-copy/overwrite source identity is not tracked")
    if "currentImageMatchesSource_ = false" not in reset_body:
        failures.append("edit reset leaves stale source identity")

    for signature in (
        "void ReloadCurrentFromDisk()", "void OpenResolvedPath(",
        "void Navigate(int direction)", "void NavigateTo(size_t index,"):
        body = extract_function(main_cpp, signature)
        confirm = body.find("ConfirmSaveOrDiscardEdits()")
        reset = body.find("ResetEditSession()")
        if confirm < 0 or reset < 0 or confirm > reset:
            failures.append(f"unsaved-edit guard regression in {signature}")

    undo_body = extract_function(main_cpp, "void UndoLastEdit()")
    for token in (
        'BuildSiblingTemporaryPath(snapshot.originalPath, L".undo")',
        "FileCommitTransaction::ReplaceSource(",
        "FileCommitTransaction::PublishNew(",
        "undoStack_.push_back(std::move(snapshot))",
        "redo.imageMatchesSource = false"):
        if token not in undo_body:
            failures.append(f"disk-undo safety regression: missing {token}")

    gif_start_body = extract_function(main_cpp, "void StartGifAnimation(")
    if "if (!animationTicker_.Start" not in gif_start_body or "SetTimer(hwnd_, kGifTimerId" not in gif_start_body:
        failures.append("GIF playback has no fallback when the high-resolution ticker cannot start")
    wnd_body = extract_function(main_cpp, "LRESULT WndProc(")
    if "wParam == kGifTimerId" not in wnd_body:
        failures.append("GIF fallback timer is not handled by the window procedure")

    ready_body = extract_function(main_cpp, "bool IsCurrentImageReadyForEditing() const")
    if "!files_.empty()" not in ready_body or "currentIndex_ < files_.size()" not in ready_body:
        failures.append("edit readiness does not verify a valid current source path")
    load_body = extract_function(main_cpp, "void LoadCurrent(")
    if load_body.find("foregroundLoadActive_.store(true)") > load_body.find("EnsureRenderTarget()"):
        failures.append("current image remains editable before foreground load is locked")
    # Render-target creation is intentionally primed only after the foreground
    # decode has been dispatched, so the old synchronous render-target failure
    # branch no longer exists. Source ownership must still be detached before any
    # early return, and the genuinely empty-source branch must release stale pixels.
    detach = load_body.find("currentImageMatchesSource_ = false")
    empty_guard = load_body.find("if (files_.empty() || currentIndex_ >= files_.size())")
    # A tiled presentation has both the legacy marker bitmap and its active tile
    # resources.  The shared release helper is the equivalent (and stronger)
    # empty-source cleanup path.
    empty_release = max(
        load_body.find("SafeRelease(bitmap_)", empty_guard),
        load_body.find("ReleaseCurrentImagePresentation()", empty_guard),
    )
    decode_queue = load_body.find("QueueCurrentDecode(")
    if detach < 0 or empty_guard < 0 or detach > empty_guard or empty_release < 0 or decode_queue < 0:
        failures.append("LoadCurrent source-detach/empty-source safety regression")

    folder_ready_body = extract_function(main_cpp, "void HandleFolderScanReady(")
    if "SetSequencePreviewEnabled(true)" in folder_ready_body:
        failures.append("folder scan must not auto-activate numbered sequences")
    if "IsSequenceWorkspace()" not in folder_ready_body or "DetectSequenceForCurrent" not in folder_ready_body:
        failures.append("manual sequence mode is not refreshed after folder indexing")

    compare_toggle_body = extract_function(main_cpp, "void ToggleCompareMode(")
    if "compareSession_.ClearAllPendingLoadsAndInvalidate()" not in compare_toggle_body:
        failures.append("leaving and re-entering comparison can accept a stale pane decode")
    compare_start_body = extract_function(main_cpp, "void StartCompareLoadForRole(")
    if ("compareSession_.BeginLoadRequest(roleIndex, source, reason, sourceIdentity)" not in compare_start_body or
            "compareSession_.PublishLoadRequest(roleIndex" not in compare_start_body):
        failures.append("comparison role decode path/generation is not retained independently")
    compare_permission_body = extract_function(main_cpp, "bool CanReplaceCompareRole(")
    request_replace_body = extract_function(main_cpp, "bool RequestReplaceCompareRole(")
    if "CompareRole::Original" not in compare_permission_body + request_replace_body:
        failures.append("comparison Original replacement policy missing: CompareRole::Original")
    if "SyncComparisonRolesForReplacementOriginal" in request_replace_body:
        failures.append("comparison Original replacement must not pre-dispatch follower decodes before A commits")
    if "StartCompareLoadForRole" not in request_replace_body:
        failures.append("comparison Original replacement no longer dispatches the requested role")
    for forbidden in ("CompareSessionKind", "compareSessionKind_", "compareManualOriginalReplaced_"):
        if forbidden in main_cpp:
            failures.append(f"legacy split comparison mode returned: {forbidden}")
    compare_layout_body = extract_function(main_cpp, "void SetCompareLayout(")
    if ("BuildCompareLayoutRoles(layout)" not in compare_layout_body or
            "Hidden roles keep image, pending load, generation" not in compare_layout_body):
        failures.append("comparison layout no longer preserves hidden role state")
    for forbidden in ("++compareSession_.LoadGeneration()", "compareSession_.PendingPathByPane()[",
                      "compareSession_.PendingSourceByRole()["):
        if forbidden in compare_layout_body:
            failures.append(f"comparison layout reduction destructively mutates hidden role state: {forbidden}")

    monitor_body = extract_function(main_cpp, "void ReloadForMonitorChange(")
    # Historical full-resolution snapshots stay in authoritative sRGB and are
    # color-converted lazily when restored. Eagerly walking undo/redo here can
    # freeze the UI for seconds on 40-100 MP edits.
    for forbidden in ("for (EditSnapshot& snapshot : undoStack_)",
                      "for (EditSnapshot& snapshot : redoStack_)",
                      "refresh(autoOptimizeSource_)", "refresh(autoOptimizeFull_)"):
        if forbidden in monitor_body:
            failures.append(f"monitor ICC eager-history regression returned: {forbidden}")
    restore_snapshot = extract_function(main_cpp, "void RestoreSnapshot(")
    if "RefreshDisplayPixels(*currentImage_)" not in restore_snapshot:
        failures.append("restored edit snapshots are not lazily converted for the active monitor profile")
    for token in ("restartForegroundLoad", "imageLoad_.AdvanceGeneration()", "LoadCurrent();",
                  "restartCompareSources", "compareSession_.PendingSourceByRole()",
                  "StartCompareLoadForRole(", "static_cast<CompareRole>(roleIndex)"):
        if token not in monitor_body:
            failures.append(f"monitor ICC in-flight decode restart regression: missing {token}")

    # MSVC-only regressions that GCC/Clang core tests do not compile through main.cpp.
    if "EditOutputKind outputKind = EditOutputKind::General;" not in main_cpp:
        failures.append("EditSnapshot is missing outputKind required by Undo/Redo")
    if "std::min<LONG>(static_cast<LONG>(x + cell), swatch.right)" not in main_cpp:
        failures.append("checkerboard RECT min must use LONG explicitly for MSVC")
    toolbar_measurement_removed = (
        "void UpdateToolbarMinimumWidth()" in main_cpp and
        "toolbarMinimumWindowWidth_ = 0;" in extract_function(main_cpp, "void UpdateToolbarMinimumWidth()")
    )
    if not toolbar_measurement_removed and (
            "std::max<int>(effectiveWidth" not in main_cpp or "static_cast<int>(measured.cx)" not in main_cpp):
        failures.append("toolbar minimum-width max must use an explicit common int type for MSVC")

    # Real-world consistency guards: compare panes load independently, destructive saves
    # cannot overwrite a source that changed after the displayed pixels were loaded, and
    # D2D upload stride arithmetic is checked before narrowing to UINT.
    if ("std::array<std::atomic<std::uint64_t>,4> upgradeGeneration_{}, loadGeneration_{}" not in compare_session_runtime or
            "std::array<std::wstring,4> pendingPathByPane_{}" not in compare_session_runtime):
        failures.append("comparison initial loads are not isolated per pane")
    if ("DisplayedSourceStillMatchesDisk" not in main_cpp or
            "原文件在当前画面加载后已被其他程序修改或替换" not in main_cpp):
        failures.append("destructive save can overwrite a source changed by another application")
    save_current_body = extract_function(main_cpp, "bool SaveCurrentEdits(const fasticc::ViewerSaveRequest& request = {})")
    if "(overwriteRequested || recipeSave) && !sourceStillMatchesDisplay" not in save_current_body:
        failures.append("recipe save-as-copy can re-decode a source changed after the displayed edit began")
    recipe_queue_body = extract_function(main_cpp, "bool QueueRecipeSaveSnapshot(")
    recipe_save_body = extract_function(main_cpp, "bool SaveRenderedRecipeResult(")
    if ("result->sourceToken.sourceIdentity = sourceFileIdentity" not in recipe_queue_body or
            "result.sourceToken.MatchesFile(source, currentSourceIdentity)" not in recipe_save_body or
            "result.sourceToken.MatchesSubmission(" not in recipe_save_body):
        failures.append("background recipe save is not anchored to the displayed source revision token")
    rotate_body = extract_function(main_cpp, "void RotateCurrent(bool clockwise)")
    if ("rotateExpectedSourceIdentity = displayedSourceIdentity_" not in rotate_body or
            rotate_body.count("const FileIdentityRecord expectedIdentity = rotateExpectedSourceIdentity;") != 2):
        failures.append("rotate auto-save can reacquire an externally replaced source identity")
    if ("image->width > std::numeric_limits<UINT>::max() / 4u" not in main_cpp or
            "currentImage_->width > std::numeric_limits<UINT>::max() / 4u" not in main_cpp):
        failures.append("D2D bitmap stride lacks checked-width overflow protection")

    sequence = (SRC / "sequence_runtime.cpp").read_text(encoding="utf-8")
    require_tokens("sequence runtime", sequence, (
        "ResolveSequencePlaybackMode", "FindBestReadyFrame", "fallbackFrames",
        "startupWindow", "0.20"), failures)

    if "const int desiredWidth = Scale(owner, 912);" not in settings_cpp or \
       "const int desiredHeight = Scale(owner, 700);" not in settings_cpp:
        failures.append("settings dialog size regression: expected compact 912x700 logical window before work-area clamping")
    runtime_tuning = (SRC / "runtime_tuning.h").read_text(encoding="utf-8")
    for hidden_token in ("kSequenceBufferSeconds", "kMaximumCacheMegabytes",
                         "kRawPrefetchAhead", "kRawForegroundTimeoutMs", "kUndoSteps"):
        if hidden_token not in runtime_tuning:
            failures.append(f"runtime tuning extraction regression: missing {hidden_token}")
    for user_setting_residue in ("sequenceBufferSeconds", "maximumCacheMegabytes", "rawCacheMegabytes",
                                 "rawBackgroundTimeoutMs", "rawForegroundTimeoutMs", "undoSteps"):
        if user_setting_residue in settings_h:
            failures.append(f"runtime-only field still leaks into AppSettings: {user_setting_residue}")
    if "-ScaleForSettings(state, 12)" not in settings_cpp:
        failures.append("settings dialog font regression: expected 12 logical pixels")

    animation = (SRC / "animation_runtime.cpp").read_text(encoding="utf-8")
    require_tokens("animation runtime", animation, (
        "BuildAnimationProxyPlan", "NormalizeAnimationDelayMs", "ResolveAnimationClockTarget"), failures)

    auto_optimize = (SRC / "auto_optimize.cpp").read_text(encoding="utf-8")
    require_tokens("auto optimize", auto_optimize, (
        "UnpremultiplyChannel", "PremultiplyChannel",
        "AnalyzeLevels", "MonotoneCurve", "BlendPixelBuffers",
        "CopyStaticImageMetadata"), failures)
    for forbidden in ("*full = source;", "*result = original;"):
        if forbidden in auto_optimize:
            failures.append(f"auto optimize duplicates full image state: {forbidden}")

    file_scan = (SRC / "file_scan.cpp").read_text(encoding="utf-8")
    require_tokens("folder scan cancellation", file_scan, (
        "const std::function<bool()>& shouldCancel",
        "shouldCancel && shouldCancel()"), failures)

    raw_worker = (SRC / "raw_worker.cpp").read_text(encoding="utf-8")
    require_tokens("RAW worker", raw_worker, (
        "PersistentPreviewPath", "PersistentFailurePath", "TrimPersistentRawCache",
        "JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE", "shouldCancel", "maximumCacheBytes",
        "ParseTiffPreviewCandidates"), failures)

    upscale = (SRC / "image_scale.cpp").read_text(encoding="utf-8")
    require_tokens("image scaling", upscale, (
        "BuildWeights", "Lanczos", "ApplyLightDeringAndSharpen",
        "CanScaleImage", "ScaleImage"), failures)

    chroma = (SRC / "chroma_key.cpp").read_text(encoding="utf-8")
    require_tokens("chroma key", chroma, (
        "ToOklab", "ColorDistance", "SoftenMask", "EstimateForeground",
        "ChromaKeySelectionMode::Local", "shouldCancel"), failures)

    tests = (ROOT / "tools" / "tests" / "test_core.cpp").read_text(encoding="utf-8")
    require_tokens("core tests", tests, (
        "TestSequenceRuntime", "TestAnimationRuntime", "TestSavePolicy",
        "TestAutoOptimize", "TestImageScale", "TestChromaKey", "BuildAnimationProxyPlan",
        "halfAlphaBlend", "ScaleImage", "ChromaKeySelectionMode::Local",
        "CanUseLosslessSourceTransform"), failures)

    save_policy = (SRC / "save_policy.cpp").read_text(encoding="utf-8")
    require_tokens("save/source transform policy", save_policy, (
        "CanUseLosslessSourceTransform(bool imageMatchesSource)",
        "return imageMatchesSource;"), failures)
    if "autoOptimizeEnabled" in save_policy or "autoOptimizeStrength" in save_policy:
        failures.append("save/source transform policy still depends on retired legacy Auto Optimize state")

    preview_proxy = (SRC / "preview_proxy.cpp").read_text(encoding="utf-8")
    require_tokens("2560 preview proxy", preview_proxy, (
        "ResolvePreviewProxyEdge", "BuildPreviewProxy", "ParallelFor"), failures)
    preview_header = (SRC / "preview_proxy.h").read_text(encoding="utf-8")
    if "kMaximumInteractivePreviewEdge = 2560u" not in preview_header:
        failures.append("interactive proxy maximum edge is not fixed at 2560")

    thread_pool = (SRC / "thread_pool.cpp").read_text(encoding="utf-8")
    thread_pool_header = (SRC / "thread_pool.h").read_text(encoding="utf-8")
    require_tokens("shared priority thread pool", thread_pool, (
        "GlobalThreadPool", "ScopedTaskPriority", "DefaultWorkerCount"), failures)
    require_tokens("thread pool priorities", thread_pool_header, (
        "Interactive = 0", "Background = 2", "ParallelFor"), failures)

    edit_recipe = (SRC / "edit_recipe.cpp").read_text(encoding="utf-8")
    require_tokens("non-destructive edit recipe", edit_recipe, (
        "ApplyEditRecipe", "ResolveEditRecipeDimensions",
        "EditOperationKind::AutoOptimize", "EditOperationKind::ChromaKey",
        "EditOperationKind::Scale"), failures)

    for token in (
        "QueueRecipeSaveSnapshot", "recipeSave_.StartWorker(", "recipeSave_.WaitTakeNext()",
        "recipeSave_.BeginSubmission(", "recipeSave_.EnqueueLatest(",
        "recipeSave_.FailedSaveSnapshots()", "recipeSave_.StoreFailedSave(",
        "RetryFailedRecipeSaves", "正在后台生成完整质量保存结果"):
        if token not in main_cpp:
            failures.append(f"4.5 background-save regression: missing {token}")

    for token in ("kMessagePrefetchFailed", "HandlePrefetchFailed"):
        if token not in main_cpp:
            failures.append(f"prefetch failure backoff regression: missing {token}")
    for token in ("IsPrefetchFailedForEpoch", "RecordPrefetchFailure", "prefetchFailedEpoch_"):
        if token not in image_cache_runtime:
            failures.append(f"prefetch failure backoff regression: missing runtime {token}")
    if "PostMessageW(hwnd_, kMessagePrefetchReady" not in main_cpp:
        failures.append("prefetch success notification missing")

    auto_optimize = (SRC / "auto_optimize.cpp").read_text(encoding="utf-8")
    for token in ("ToneCurveContext", "BuildToneCurveContext", "const ToneCurveContext toneCurve"):
        if token not in auto_optimize:
            failures.append(f"tone-curve precompute regression: missing {token}")
    if "std::nth_element(upperBegin, upperBegin" in auto_optimize:
        failures.append("Percentile still contains redundant upper nth_element")
    apply_auto = extract_function(auto_optimize, "std::shared_ptr<DecodedImage> ApplyAutoOptimize(")
    if "return BlendImages(source, *full" in apply_auto:
        failures.append("ApplyAutoOptimize still performs a second full-image blend pass")

    preview_proxy = (SRC / "preview_proxy.cpp").read_text(encoding="utf-8")
    if "std::make_shared<DecodedImage>(source)" in preview_proxy:
        failures.append("small preview proxy still deep-copies the whole DecodedImage")
    proxy_body = extract_function(preview_proxy, "std::shared_ptr<DecodedImage> BuildPreviewProxy(")
    display_opt_in = extract_function(proxy_body, "if (produceDisplayPixels)")
    if (not display_opt_in or "result->displayPixels" not in display_opt_in or
            "result->displayPixels" in proxy_body.replace(display_opt_in, "")):
        failures.append("preview proxy display plane is not explicitly opt-in")

    for token in (
        "ExtractEmbeddedRawPreview", "JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE",
        "JOB_OBJECT_LIMIT_PROCESS_MEMORY", "WriteBytesAtomic"):
        if token not in raw_worker:
            failures.append(f"bounded RAW worker regression: missing {token}")
    for forbidden in ("RunRawWorkerServerInternal", "PersistentRawWorkerClient", "PIPE_NOWAIT"):
        if forbidden in raw_worker:
            failures.append(f"resident RAW worker code returned: {forbidden}")
    raw_without_comments = re.sub(r"//.*?$|/\*.*?\*/", "", raw_worker, flags=re.MULTILINE | re.DOTALL)
    if "FlushFileBuffers(" in raw_without_comments:
        failures.append("disposable RAW cache still forces FlushFileBuffers")

    for token in (
        "SrgbByteLinearLut", "LinearRgbToLab", "kTransferLutSize",
        "LabPivotLut", "ParallelFor", "alpha == 255"):
        if token not in auto_optimize:
            failures.append(f"auto-optimize performance regression: missing {token}")

    if "ShowCenteredMessageBox" not in settings_cpp:
        failures.append("settings alerts are not routed through centered message boxes")

    diagnostics_cpp = (SRC / "diagnostics.cpp").read_text(encoding="utf-8")
    if "constexpr MINIDUMP_TYPE kCrashDumpType = static_cast<MINIDUMP_TYPE>(" not in diagnostics_cpp:
        failures.append("MiniDumpWriteDump flags must be explicitly cast to MINIDUMP_TYPE for MSVC")
    if re.search(r"MiniDumpWriteDump\s*\([^;]*MiniDumpWithThreadInfo\s*\|", diagnostics_cpp, re.S):
        failures.append("MiniDumpWriteDump still receives raw bitwise enum flags that MSVC treats as int")


    # 4.5.12 timeline/filmstrip/compare/save/current-info regressions.
    if "SetControlEnabledIfChanged" not in main_cpp or "LayoutToolbarButtons();\n        for (HWND control" in toolbar_4511:
        failures.append("sequence prefetch state updates can still relayout/repaint the whole toolbar and flicker")
    if "fpsMarkerBrush" not in main_cpp or "fpsMarkerStep" not in main_cpp or "std::to_wstring(index)" not in main_cpp:
        failures.append("FPS interval orange timeline markers/labels are missing")
    if "case kButtonPrevious: icon = Icon::ChevronLeft;" not in glyph_body or \
            "case kButtonNext: icon = Icon::ChevronRight;" not in glyph_body:
        failures.append("previous/next chevron direction regression")
    normal_browser_prefetch = extract_function(main_cpp, "void QueueNormalThumbnailBrowserPrefetch()")
    compare_browser_prefetch = extract_function(main_cpp, "void QueueCompareEmptyPickerPrefetch(int pane)")
    for token in ("layout.firstItem", "layout.visibleCapacity", "return candidate;",
                  "EnqueuePrefetchCandidates(paths, false, kThumbnailPreviewEdge"):
        if token not in normal_browser_prefetch:
            failures.append(f"viewport thumbnail prefetch regression: missing {token}")
    if "ComparePaneShowsThumbnailBrowser(pane)" not in compare_browser_prefetch or "layout.visibleCapacity" not in compare_browser_prefetch:
        failures.append("compare viewport thumbnail prefetch no longer follows visible pane cells")
    layout_4512 = extract_function(main_cpp, "void LayoutToolbarButtons()")
    toolbar_spec_4512 = extract_function(main_cpp, "fasticc::ToolbarPresentationSpec BuildToolbarPresentationSpec()")
    compare_isolated_4512 = (
        ("const WorkspaceMode effectiveMode = EffectiveWorkspaceMode()" in layout_4512 and
         "const WorkspaceSurface surface = ActiveWorkspaceSurface()" in layout_4512 and
         "if (compareWorkspace)" in layout_4512 and "if (normal)" in layout_4512) or
        ("effectiveMode == WorkspaceMode::Compare" in toolbar_spec_4512 and
         "surface == WorkspaceSurface::Compare" in toolbar_spec_4512 and
         "spec.mode = fasticc::ToolbarLayoutMode::Compare;" in toolbar_spec_4512 and
         "const bool compareWorkspace = toolbarMode == fasticc::ToolbarLayoutMode::Compare;" in layout_4512 and
         "if (compareWorkspace)" in layout_4512 and "if (normal)" in layout_4512)
    )
    if not compare_isolated_4512:
        failures.append("compare/normal toolbars are not isolated by the unified workspace mode")
    if "DrawCurrentImageInfo" not in main_cpp or "FormatFileSize" not in main_cpp:
        failures.append("bottom-right resolution/file-size overlay is missing")
    file_commit_tx = (ROOT / "src" / "file_commit_transaction.cpp").read_text(encoding="utf-8")
    if "BuildSiblingTemporaryPath" not in main_cpp or "Windows 错误代码" not in main_cpp + file_commit_tx:
        failures.append("save path robustness/diagnostic regression")
    if "CancelSpeculativePrefetch();" not in load_current_4510 or \
            "CancelForegroundDecoderSynchronousIo();" not in load_current_4510:
        failures.append("new foreground navigation does not immediately cancel obsolete foreground/prefetch decoder IO")

    # 4.5.13 JPEG/RAW+JPG/PSD/background-save/dead-code regressions.
    jpeg_fast = (SRC / "jpeg_fast_decoder.cpp").read_text(encoding="utf-8")
    raster_viewport_geometry = (SRC / "raster_viewport_geometry.h").read_text(encoding="utf-8")
    jpeg_header = (SRC / "jpeg_fast_decoder.h").read_text(encoding="utf-8")
    file_scan_header = (SRC / "file_scan.h").read_text(encoding="utf-8")
    file_scan_cpp = (SRC / "file_scan.cpp").read_text(encoding="utf-8")
    for token in ("FASTICC_HAVE_LIBJPEG", "FastJpegDecoderAvailable", "DecodeJpegFast"):
        if token not in jpeg_fast + jpeg_header + main_cpp:
            failures.append(f"4.5.13 fast JPEG integration missing: {token}")
    for token in ("libjpeg-turbo-3.2.0", "FASTICC_JPEG_TARGET", "src/jpeg_fast_decoder.cpp"):
        if token not in cmake:
            failures.append(f"4.5.13 CMake JPEG integration missing: {token}")
    if "FetchContent_MakeAvailable(libjpeg_turbo)" in cmake or "include(FetchContent)" in cmake:
        failures.append("libjpeg-turbo must not be embedded with FetchContent/add_subdirectory")
    build_bat = read_text_if_present(ROOT / "build_release.bat")
    vscode_build_bat = read_text_if_present(ROOT / "tools/vscode_build.bat")
    bootstrap_deps = read_text_if_present(ROOT / "tools/bootstrap_deps.ps1")
    for token in ("FASTICC_BUNDLED_DEPS_ROOT", "FASTICC_BUNDLED_JPEG_ROOT", "fasticc_jpeg_bundled", "project/_deps libjpeg-turbo"):
        if token not in cmake:
            failures.append(f"bundled offline libjpeg-turbo integration missing: {token}")
    for token in ("_deps\\libjpeg-turbo-install", "jpeg-static.lib",
                  "Using pinned local JPEG, TinyEXR, and LibRaw dependencies",
                  "FASTICC_FETCH_LIBJPEG_TURBO=OFF", "QIEWER_FETCH_LIBRAW=OFF", "QIEWER_FETCH_TINYEXR=OFF"):
        if token not in build_bat:
            failures.append(f"offline release dependency check missing: {token}")
    if "_deps.zip" in build_bat or "tar xvf" in build_bat:
        failures.append("build script must use already-extracted project/_deps and must not unpack _deps.zip")
    for token in ('option(FASTICC_FETCH_LIBJPEG_TURBO "Deprecated: use tools/bootstrap_deps.ps1" OFF)',
                  'option(QIEWER_FETCH_TINYEXR "Deprecated: use tools/bootstrap_deps.ps1" OFF)',
                  'option(QIEWER_FETCH_LIBRAW "Deprecated: use tools/bootstrap_deps.ps1" OFF)'):
        if token not in cmake:
            failures.append(f"offline configure option missing: {token}")
    for forbidden in ("file(DOWNLOAD", "ExternalProject_Add(", "file(REMOVE_RECURSE"):
        if forbidden in cmake:
            failures.append(f"normal CMake configure must not recover dependencies: {forbidden}")
    for token in ("libjpeg-turbo-3.2.0", "nasm-3.02-win64.zip", "CMAKE_ASM_NASM_COMPILER",
                  "setup_pdfium_runtime.ps1", "QiewerAdvancedPreview\\tools\\prepare_deps.ps1"):
        if token not in bootstrap_deps:
            failures.append(f"explicit dependency bootstrap missing: {token}")
    for script_name, script in (("release", build_bat), ("VS Code", vscode_build_bat)):
        if "setup_pdfium_runtime.ps1" in script or "prepare_deps.ps1" in script:
            failures.append(f"{script_name} build still invokes a dependency recovery script")
    if "_wfopen(" in jpeg_fast or "_wfopen(" in (ROOT / "tools/tests/test_core.cpp").read_text(encoding="utf-8"):
        failures.append("MSVC /WX regression: insecure _wfopen still used in JPEG path/tests")
    for token in ("_wfopen_s", "warning(disable: 4324)", "warning(disable: 4611)"):
        if token not in jpeg_fast + (ROOT / "tools/tests/test_core.cpp").read_text(encoding="utf-8"):
            failures.append(f"MSVC libjpeg warning fix missing: {token}")
    if "jpeg-static.lib" not in cmake:
        failures.append("offline libjpeg-turbo link integration is missing")
    if "jpeg_abort_decompress" not in jpeg_fast or "output_scanline & 15u" not in jpeg_fast:
        failures.append("fast JPEG decoder is not cooperatively cancellable per scanline batch")
    for token in ("JpegScaleFraction", "ChooseScaleFraction", "kNearTargetPercent = 90u",
                  "JpegScaleFraction{1u, 8u}", "JpegScaleFraction{2u, 8u}",
                  "JpegScaleFraction{4u, 8u}"):
        if token not in jpeg_fast:
            failures.append(f"fast JPEG decoder lost reduced-IDCT viewport selection: {token}")
    if "DecodeJpegFastMemory" not in main_cpp:
        failures.append("RAW embedded JPEG bytes no longer use the cancellable fast JPEG decoder")
    exif_rgb_body = extract_function(main_cpp, "HRESULT ConvertExifRgbBgraToSrgb(")
    for token in ("AcquireWorkerExifRgbContext(", "ConvertColorContextParallel("):
        if token not in exif_rgb_body:
            failures.append(f"Adobe RGB JPEG conversion lost worker-cache/parallel ICC path: {token}")
    if "CreateColorTransformer" in exif_rgb_body:
        failures.append("Adobe RGB JPEG conversion regressed to a dedicated serial color transform")
    wic_decoder_body = extract_function(main_cpp, "HRESULT DecodeWicDecoder(")
    if "ReleaseVectorStorage(nativeScaleBacking);" not in wic_decoder_body:
        failures.append("WIC native-scale backing survives into monitor ICC allocation")
    for token in ("fitViewportWidth", "fitViewportHeight",
                  "ComputeViewportScaledDimensions("):
        if token not in wic_decoder_body:
            failures.append(f"WIC ViewportReady sizing no longer consumes exact Fit dimensions: {token}")
    if "ComputeViewportScaledDimensions" not in wic_image_decode:
        failures.append("WIC viewport sizing helper is missing")
    if "FitViewportTargetEdge(" not in raster_viewport_geometry:
        failures.append("shared raster Fit geometry authority is missing")
    for unit_name, unit in (("JPEG", jpeg_fast), ("WIC", wic_image_decode)):
        if '#include "raster_viewport_geometry.h"' not in unit:
            failures.append(f"{unit_name} decoder no longer uses shared raster Fit geometry")
        if "constexpr UINT FitViewportTargetEdge(" in unit:
            failures.append(f"{unit_name} decoder duplicated raster Fit geometry authority")
    embedded_preview_body = extract_function(main_cpp, "HRESULT DecodeEmbeddedPreview(")
    for token in ("fitViewportWidth", "fitViewportHeight", "DecodeWithWicMemory("):
        if token not in embedded_preview_body:
            failures.append(f"embedded raster preview no longer consumes exact Fit geometry: {token}")
    shell_thumbnail_body = extract_function(main_cpp, "HRESULT DecodeShellThumbnail(")
    for token in ("fitViewportWidth", "fitViewportHeight", "ComputeViewportScaledDimensions("):
        if token not in shell_thumbnail_body:
            failures.append(f"Shell raster fallback no longer consumes exact Fit geometry: {token}")
    gdi_fallback_body = extract_function(main_cpp, "HRESULT DecodeWithGdiPlusIgnoringIcc(")
    for token in ("fitViewportWidth", "fitViewportHeight", "ComputeViewportScaledDimensions("):
        if token not in gdi_fallback_body:
            failures.append(f"GDI broken-ICC fallback no longer consumes exact Fit geometry: {token}")
    ai_pdf_body = extract_function(main_cpp, "HRESULT DecodePdfCompatibleAiThumbnail(")
    ai_native_body = extract_function(main_cpp, "HRESULT DecodeNativeAiVectorThumbnail(")
    ai_render_body = extract_function(main_cpp, "bool RenderAiPdfViewportPreview(")
    for label, body in (("PDF-compatible AI", ai_pdf_body), ("native AI", ai_native_body)):
        for token in ("fitViewportWidth", "fitViewportHeight", "RenderAiPdfViewportPreview("):
            if token not in body:
                failures.append(f"{label} viewport reraster lost exact Fit geometry: {token}")
    for token in ("PdfDocumentSession::Open(", "PageDescriptor(", "ResolveAiPdfViewportEdge("):
        if token not in ai_render_body:
            failures.append(f"AI viewport PDF renderer lost session/geometry contract: {token}")
    if "FitViewportAspectTargetEdge(" not in raster_viewport_geometry:
        failures.append("shared vector/raster Fit aspect authority is missing")
    if '#include "raster_viewport_geometry.h"' not in main_cpp:
        failures.append("AI viewport reraster no longer includes shared Fit geometry authority")
    if "HRESULT CreateDecoderNativeScaledSource(" in main_cpp:
        failures.append("dead duplicate WIC native-scale helper returned to main.cpp")
    if "void ComputeScaledDimensions(" in main_cpp:
        failures.append("dead duplicate raster edge scaler returned to main.cpp")
    if "HRESULT CreateScaledSource(" in main_cpp:
        failures.append("dead duplicate WIC scaler returned to main.cpp")
    psd_body = extract_function(main_cpp, "HRESULT DecodePsdComposite(")
    for token in ("fitViewportWidth", "fitViewportHeight",
                  "ComputeViewportScaledDimensions("):
        if token not in psd_body:
            failures.append(f"PSD ViewportReady sizing no longer consumes exact Fit dimensions: {token}")
    for token in ("ReleaseVectorStorage(accumulated);", "ReleaseVectorStorage(outputPixels);",
                  "ReleaseVectorStorage(cmykPixels);"):
        if token not in psd_body:
            failures.append(f"PSD viewport scratch/source buffer lifetime regression: {token}")
    if main_cpp.count("ReleaseVectorStorage(fastJpeg.bgraPixels);") < 2:
        failures.append("JPEG/RAW converted source buffers survive into monitor ICC allocation")
    thumbnail_prefetch_4513 = extract_function(main_cpp, "void QueueNormalThumbnailBrowserPrefetch()")
    if "imageCache_.IsViewportPrefetchPaused()" not in thumbnail_prefetch_4513:
        failures.append("viewport thumbnail decoding no longer yields while foreground interaction owns the viewport")
    proactive_4513 = extract_function(main_cpp, "void QueueProactiveFolderPrefetch()")
    if ("CalculateHardwareAdaptivePrefetchHorizon(" not in proactive_4513 or
            "BuildSettledWorkingSetOffsets(direction, horizon.ahead, horizon.behind)" not in proactive_4513 or
            "const bool navigationQuiet = !navigationState_.fast && navigationHeldKey_ == 0;" not in proactive_4513 or
            "quietElapsed >= kBrowseExpandedPrefetchSettleMs" not in proactive_4513):
        failures.append("folder prefetch no longer uses the adaptive settled/unsettled working-set authority")
    for token in ("struct PhotoAsset", "displayPath", "rawPath"):
        if token not in file_scan_header:
            failures.append(f"logical RAW+JPG PhotoAsset missing: {token}")
    if "result.assets" not in file_scan_cpp or "photoAssets_" not in main_cpp:
        failures.append("logical PhotoAsset index is not wired into folder browsing")
    psd_4513_start = main_cpp.find("HRESULT DecodePsdComposite(")
    psd_4513_end = main_cpp.find("bool ExtractPsdThumbnailJpeg", psd_4513_start)
    psd_4513 = main_cpp[psd_4513_start:psd_4513_end] if psd_4513_start >= 0 and psd_4513_end > psd_4513_start else ""
    for token in ("resourceId == 1039u", "ConvertEmbeddedIccBgraToSrgb",
                  "ConvertEmbeddedIccCmykToSrgb", "yContributions", "targetPixels"):
        if token not in psd_4513 and token not in main_cpp:
            failures.append(f"PSD ICC/direct-proxy regression: missing {token}")
    if "outputPixels.assign(targetPixels * 4u" not in psd_4513 or "cmykPixels.resize(targetPixels * 4u" not in psd_4513:
        failures.append("PSD composite decoder no longer allocates RGB/CMYK directly at proxy size")
    if "const bool rowNeeded = !yContributions[y].empty()" not in psd_4513 or "skipBytes(compressedLength)" not in psd_4513:
        failures.append("PSD proxy decoder is decompressing source rows that cannot contribute to the viewport")
    # Automatic viewport detail promotion was removed completely. Keeping an empty
    # timer/evaluator shell would be a zombie regression point for hidden decode.
    for forbidden in ("EvaluateCurrentViewportUpgrade", "kViewportUpgradeTimerId"):
        if forbidden in main_cpp:
            failures.append(f"zombie viewport-upgrade state survived: {forbidden}")
    set_actual = extract_function(main_cpp, "void SetActualSize()")
    toggle_actual = extract_function(main_cpp, "void StartToggleFitActualZoom(")
    if "ArmCurrentFullUpgrade(0u, 0u)" not in set_actual or \
            "ArmCurrentFullUpgrade(0u, 0u)" not in toggle_actual:
        failures.append("explicit 100%/actual-size is no longer an immediate source-detail demand")
    save_worker_4513 = extract_function(main_cpp, "void StartRecipeSaveWorker()")
    for token in ("CoCreateInstance", "SaveRenderedRecipeResult", "diskSaveAttempted", "diskSaved"):
        if token not in save_worker_4513:
            failures.append(f"background disk-save regression: missing {token}")
    handle_save_4513 = extract_function(main_cpp, "void HandleRecipeSaveReadyResult(")
    if "SaveRenderedRecipeResult(" in handle_save_4513:
        failures.append("UI thread still performs recipe encode/verify/disk commit")
    for token in ("ParentWatchProc", "OpenProcess(SYNCHRONIZE", "GetCurrentProcessId()"):
        if token not in raw_cpp:
            failures.append(f"RAW child parent-watch regression: missing {token}")
    for forbidden in ("BuildUniqueCropPath", "sequenceControlsVisible_", "ID2D1SolidColorBrush* labelBrush"):
        if forbidden in main_cpp:
            failures.append(f"4.5.13 dead-code cleanup regression: {forbidden}")
    if f"FILEVERSION {expected_rc_version}" not in read_text_if_present(ROOT / "resources/app.rc"):
        failures.append(f"resource version is not synchronized to version.iss ({expected_version})")

    ui_contract = ROOT / "tools" / "test_ui_interaction_contract.py"
    if not ui_contract.is_file():
        failures.append("UI interaction contract test is missing")
    if "add_test(NAME QiewerUiInteractionContract" not in cmake or "test_ui_interaction_contract.py" not in cmake:
        failures.append("UI interaction contract test is not wired into CTest")

    # 4.5.14/current compare/compression/selection/operation-menu/editor-auto regressions.
    for token in ("WorkspaceMode::Compare", "WorkspaceMode::CompressionCompare",
                  "kButtonOperations", "ShowOperationsMenu", "OperationAvailable"):
        if token not in main_cpp:
            failures.append(f"4.5.14 workspace/operation integration missing: {token}")
    for token in ("editorAutoStrengthButton_", "editorAutoLuminanceButton_", "editorAutoColorButton_",
                  'L"强度 "', 'L"明暗 "', 'L"颜色 "', "EnsureEditorAutoOptimizePlan"):
        if token not in main_cpp:
            failures.append(f"current EditWorkspace three-strength control missing: {token}")
    editor_auto_plan_4514 = extract_function(main_cpp, "bool EnsureEditorAutoOptimizePlan()")
    for token in ("autoState.enabled = true", "autoState.strength = 0.80f",
                  "autoState.luminanceStrength = 1.0f", "autoState.colorStrength = 1.0f"):
        if token not in editor_auto_plan_4514:
            failures.append(f"current EditWorkspace Auto Optimize state missing: {token}")
    for token in ("EditOperationKind::Invert", "BuildInvertedImage", "kOperationInvert"):
        if token not in main_cpp + (SRC / "edit_recipe.cpp").read_text(encoding="utf-8"):
            failures.append(f"4.5.14 invert integration missing: {token}")
    for token in ("StartCompression", "HandleCompressionReady", "CompressionCompare",
                  "ConfirmCompression", "CancelCompression", "EncodeJpegFast"):
        if token not in main_cpp + jpeg_fast:
            failures.append(f"4.5.14 adaptive compression integration missing: {token}")
    for token in ("CompareLayout::TwoVertical", "CompareLayout::TwoHorizontal",
                  "CompareLayout::ThreeColumns", "CompareLayout::FourGrid",
                  "compareSession_.SyncOperations()", "DrawComparePaneInfo"):
        if token not in main_cpp:
            failures.append(f"4.5.14 compare layout integration missing: {token}")
    if "MovePathsToRecycleBin" not in main_cpp or "PhotoAssetPaths" not in main_cpp:
        failures.append("4.5.14 RAW+JPG paired recycle-bin deletion is missing")
    for token in ("CompareRole::Original", "SwitchHiddenComparePaneRole",
                  "compareSession_.RoleMru()", "QueueCompareEmptyPickerPrefetch", "return candidate;"):
        if token not in main_cpp:
            failures.append(f"compare/RAW viewport-thumbnail regression missing: {token}")
    operation_hover = extract_function(main_cpp, "void HandleOperationMenuHover(")
    if "ShowOperationReasonTooltip" not in operation_hover or "OperationAvailable" not in operation_hover:
        failures.append("disabled 操作 menu items do not expose a hover reason")
    cmake_crop_scale = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
    if "next.scale = 1.0;" not in main_cpp or "crop.scale = 1.0;" not in main_cpp:
        failures.append("crop workflow must remain fixed at 1x output scale")
    for retired in ("kEditCropScale", "kButtonCropScaleLabel", "kButtonCropScaleUnit",
                    "cropScaleFactor_", "ConfirmLargeCropScalePrompt", "ReadCropScaleFactor",
                    "std::clamp(parsed, 1.0, 8.0)", 'L"放大 ×2"', "kOperationUpscale2x",
                    "upscaleBusy_", "image_upscale.cpp"):
        if retired in main_cpp or retired in cmake_crop_scale:
            failures.append(f"retired crop output-scale path remains: {retired}")
    if (SRC / "image_upscale.cpp").exists() or (SRC / "image_upscale.h").exists():
        failures.append("retired fixed-2x image_upscale module still exists")

    # 4.5.19 audited interaction/performance fixes.
    sequence_state_4519 = extract_function(main_cpp, "void UpdateToolbarState()")
    compression_4519 = extract_function(main_cpp, "void StartCompression()")
    if any(token in main_cpp for token in (
            "AutoOptimizeCacheEntry", "RestoreAutoOptimizeFromCache",
            "StoreAutoOptimizeCacheEntry", "autoOptimizeCache_")):
        failures.append("retired write-only auto-optimize cache remains in product source")
    if any(token in main_cpp for token in (
            "optimizeStrengthDragActive_", "autoOptimizeCompositePending_",
            "RefreshAutoOptimizeDragPreview", "SetAutoOptimizeStrengthValue")):
        failures.append("retired normal-browser Auto Optimize drag path remains")
    auto_optimize_cpp = (SRC / "auto_optimize.cpp").read_text(encoding="utf-8")
    if "BuildAutoOptimizeComponents" not in main_cpp + auto_optimize_cpp:
        failures.append("4.5.19 combined auto-optimize component pass missing")
    if "cancelled, false" not in main_cpp:
        failures.append("4.5.19 auto-optimize worker still creates unused display planes")
    sequence_spec_4519 = extract_function(main_cpp, "fasticc::ToolbarPresentationSpec BuildToolbarPresentationSpec()")
    sequence_exit_safe_4519 = (
        ("sequenceActive ||" in sequence_state_4519 and
         "normalWorkspace &&" in sequence_state_4519 and
         "sequenceSourceReady" in sequence_state_4519) or
        ("case fasticc::ToolbarLayoutMode::Sequence:" in sequence_spec_4519 and
         "add(kButtonSequence);" in sequence_spec_4519 and
         "sequenceSourceReady" in sequence_spec_4519)
    )
    if not sequence_exit_safe_4519:
        failures.append("4.5.19 sequence exit button can still be disabled by workspace gating")
    settings_h_quality = (SRC / "settings.h").read_text(encoding="utf-8")
    if ("quickJpegQuality = 90" not in settings_h_quality or
            "quickPngQuality = 90" not in settings_h_quality or
            "settings_.quickJpegQuality" not in compression_4519 or
            "settings_.quickPngQuality" not in compression_4519):
        failures.append("quick JPG/PNG quality settings (default 90) are not wired into compression")
    for forbidden in ("const int qualities[]", "EvaluateCompressionQuality", "qualityReference",
                      "视觉安全范围内没有找到合适的 JPEG"):
        if forbidden in compression_4519:
            failures.append(f"4.5.19 compression still performs quality probing: {forbidden}")
    if (SRC / "compression_quality.cpp").exists() or (SRC / "compression_quality.h").exists():
        failures.append("4.5.19 obsolete compression-quality probing module still exists")
    settings_cpp_4519 = (SRC / "settings.cpp").read_text(encoding="utf-8")
    if 'L"注册到“打开方式”"' not in settings_cpp_4519 or "AssociationMaskFromGroupChecks" not in settings_cpp_4519:
        failures.append("4.5.19 immediate file-association action missing")
    core_tests_4519 = (ROOT / "tools" / "tests" / "test_core.cpp").read_text(encoding="utf-8")
    for token in ("BuildAutoOptimizeComponentsResult(source, plan", "combined.luminance->displayPixels.empty()",
                  "onlyLum->srgbPixels == lum->srgbPixels"):
        if token not in core_tests_4519:
            failures.append(f"4.5.19 auto-optimize regression test missing: {token}")


    # 4.5.20 compression-compare quality fixes.
    if "result->sourcePreview" not in compression_4519 or "previewEdge" not in compression_4519 or "8192u" not in compression_4519:
        failures.append("4.5.20 compression compare does not build matched high-resolution source/candidate previews")
    compression_ready_4520 = extract_function(main_cpp, "void HandleCompressionReady(")
    if ("compareSession_.CommitPaneFilePreview(" not in compression_ready_4520 or
            "result->sourcePreview" not in compression_ready_4520):
        failures.append("4.5.20 compression original pane still reuses browsing proxy")

    # 4.5.21 Qiewer interaction-consistency upgrade.
    settings_h = (SRC / "settings.h").read_text(encoding="utf-8")
    settings_4521 = (SRC / "settings.cpp").read_text(encoding="utf-8")
    resource_4521 = read_text_if_present(ROOT / "resources" / "app.rc")
    if "project(Qiewer" not in cmake or 'L"Qiewer"' not in main_cpp or 'VALUE "ProductName", "Qiewer\\0"' not in resource_4521:
        failures.append("4.5.21 Qiewer product rename is incomplete")
    for token in ("FastICCView",):
        # Legacy name is allowed only in settings migration / registry cleanup.
        residues = []
        for path, text in (("main.cpp", main_cpp), ("CMakeLists.txt", cmake), ("app.rc", resource_4521)):
            if token in text:
                residues.append(path)
        if residues:
            failures.append("4.5.21 legacy product name remains outside migration: " + ", ".join(residues))
    for token in ('L"连通限制"', 'L"预览："', 'L"撤销"', 'L"应用"', 'L"整图"', 'L"区域"', 'L"移除"',
                  "kButtonChromaCancelSample", "kButtonChromaApplySample"):
        if token not in main_cpp:
            failures.append(f"4.5.21 chroma interaction wording/control missing: {token}")
    if 'chromaSample_.valid ? L"取消" : L"退出"' in main_cpp or 'chromaSample_.valid ? L"确认" : L"完成"' in main_cpp:
        failures.append("4.5.21 chroma top-level buttons still change meaning")
    if 'ShowToast(L"已保存 "' not in main_cpp and 'ShowActionToast(L"已保存 "' not in main_cpp:
        failures.append("4.5.21 successful saves still use blocking dialogs")
    if 'case fasticc::kSettingsRequestClearCaches' not in main_cpp or "kSettingsRequestClearCaches" not in settings_h:
        failures.append("4.5.21 immediate cache-clear settings action missing")
    for token in ('L"JPEG 保存质量"', 'L"保存时默认覆盖，不再询问"', 'L"切换图片时自动保存未保存编辑"',
                  'L"RAW 有同名成片时优先显示成片"', 'L"注册到“打开方式”"', 'L"移除打开方式"',
                  'L"设置默认应用…"', 'L"清空浏览缓存"'):
        if token not in settings_4521:
            failures.append(f"4.5.21 settings wording/action missing: {token}")
    # Toolbar rotation is now an immediate-persistence command whenever the
    # central overwrite-safety policy permits it. Keep the legacy setting field
    # only for config compatibility; it must not remain a user-facing switch or
    # gate RotateCurrent behavior.
    if 'L"旋转后立即保存"' in settings_4521:
        failures.append("toolbar rotation still exposes obsolete opt-in auto-save UI")
    if "bool rotateAutoSave = false" not in settings_h:
        failures.append("legacy RotateAutoSave config compatibility field was removed")
    if "settings_.rotateAutoSave" in rotate_body or "CurrentSaveOverwriteBlockReason(rotateSourcePath)" not in rotate_body:
        failures.append("toolbar rotation is not immediate-persistence under central overwrite safety")
    for token in ('imageInfoTextFormat_', 'DrawNavigationMetadataBand(backgroundRect)',
                  'compactText =', 'FormatModifiedTimeWithUnknown(', 'currentSourceFileSize_',
                  'FormatFileSizeWithUnknown'):
        if token not in main_cpp:
            failures.append(f"source-info overlay regression: missing {token}")
    for token in ('L"JPEG Q"', 'PNG 无损', 'DrawCompressionSummary', 'sourceIsPng', 'sourceIsJpeg',
                  'L"确认压缩"'):
        if token not in main_cpp:
            failures.append(f"4.5.21 compression workflow clarity missing: {token}")
    if 'PostMessageW(hwnd_, WM_CLOSE' in extract_function(main_cpp, "void HandleKey("):
        failures.append("4.5.21 ESC can still close Qiewer from normal browsing")
    for token in ('ToggleCompareFitAndActual', 'ComparePaneActualProxyScale', 'RefreshContextTooltips',
                  'EnsureEditorAutoOptimizePlan()'):
        if token not in main_cpp:
            failures.append(f"4.5.21 interaction responsiveness/control missing: {token}")
    for dead in ('StartAutoOptimizeVisualTransition', 'RunIsolatedCustomPngBatchEncode',
                 'NavigationImageOffset()', 'NavigationSpeedIntensity()', 'DrawNavigationProcessFeedback()',
                 'TriggerNavKineticImpulse', 'ToolbarOcclusionRect'):
        if dead in main_cpp:
            failures.append(f"retired UI/zombie path survived: {dead}")
    update_title = extract_function(main_cpp, "void UpdateTitle()")
    settings_window_4521 = settings_4521
    if 'state.liveSettings = &settings;' not in settings_window_4521 or \
            'state->liveSettings->associationExtensionMask = mask;' not in settings_window_4521:
        failures.append("4.5.21 immediate association action does not keep the UI settings state in sync")

    # 4.5.23 Windows compile regression guard.
    cmake_text_4523 = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
    if cmake_text_4523.count("option(FASTICC_FETCH_LIBJPEG_TURBO") != 1:
        failures.append("4.5.24 libjpeg fetch option must be declared exactly once at top level")

    # 4.5.27 Windows/MSVC compile-regression guards.
    png_info_block = extract_function(main_cpp, "struct PngLosslessInfo")
    if not png_info_block:
        # extract_function targets functions; fall back to a local regex for this POD struct.
        png_struct_match = re.search(r"struct\s+PngLosslessInfo\s*\{(.*?)\};", main_cpp, re.S)
        png_info_block = png_struct_match.group(1) if png_struct_match else ""
    for token in ("taggedSrgb", "hasExifChunk"):
        if token not in png_info_block:
            failures.append(f"4.5.27 PngLosslessInfo is missing referenced member: {token}")
    rounded_popup = extract_function(main_cpp, "void ShowRoundedContextPopup(")
    if "std::clamp<LONG>" not in rounded_popup or "static_cast<LONG>(width)" not in rounded_popup:
        failures.append("4.5.27 rounded context popup still has ambiguous LONG/int clamp arithmetic")
    seeded_test_match = re.search(r"for \(int step = 0; step < 4; \+\+step\) \{(.*?)\n    \}", (ROOT / "tools/tests/test_core.cpp").read_text(encoding="utf-8"), re.S)
    if seeded_test_match:
        seeded_block = seeded_test_match.group(1)
        for stale in ("const auto a =", "const auto b =", "const auto c ="):
            if stale in seeded_block:
                failures.append(f"4.5.27 MSVC /W4 shadowing regression remains in core test: {stale}")

    # 4.5.22 icon/stability/blocking audit.
    icon_path = ROOT / "resources" / "Qiewer.ico"
    if not icon_path.is_file():
        failures.append("4.5.22 Qiewer multi-resolution application icon is missing")
    else:
        try:
            icon_bytes = icon_path.read_bytes()
            if len(icon_bytes) < 6:
                raise ValueError("short ICO header")
            reserved, icon_type, icon_count = struct.unpack_from("<HHH", icon_bytes, 0)
            if reserved != 0 or icon_type != 1 or icon_count < 1:
                raise ValueError("invalid ICO directory")
            sizes: set[tuple[int, int]] = set()
            offset = 6
            for _ in range(icon_count):
                if offset + 16 > len(icon_bytes):
                    raise ValueError("truncated ICO directory")
                width, height = struct.unpack_from("<BB", icon_bytes, offset)
                sizes.add((256 if width == 0 else width, 256 if height == 0 else height))
                offset += 16
            for required_size in (16, 24, 32, 48, 64, 128, 256):
                if (required_size, required_size) not in sizes:
                    failures.append(f"4.5.22 ICO missing {required_size}x{required_size} frame")
        except Exception as exc:
            failures.append(f"4.5.22 invalid Qiewer.ico: {exc}")
    for token in ("LoadImageW(", "SM_CXICON", "SM_CXSMICON",
                  "WM_SETICON, ICON_BIG", "WM_SETICON, ICON_SMALL"):
        if token not in main_cpp:
            failures.append(f"4.5.22 Windows icon integration missing: {token}")

    title_writes = main_cpp.count("SetWindowTextW(hwnd_")
    allowed_title_writes = update_title.count("SetWindowTextW(hwnd_") + \
        extract_function(main_cpp, "void SetErrorTitle(").count("SetWindowTextW(hwnd_")
    if title_writes != allowed_title_writes:
        failures.append("4.5.22 title text is still written outside UpdateTitle/SetErrorTitle")
    for forbidden in ("[显示代理]", "[高质量预览]", "[快速预览]",
                      "[快速浏览]", "[正在加载序列帧]"):
        if forbidden in main_cpp:
            failures.append(f"4.5.22 technical browsing status leaked into title bar: {forbidden}")

    clear_case = extract_function(main_cpp, "void StartClearCachesAsync(")
    if not clear_case:
        failures.append("4.5.22 asynchronous cache clear entry point missing")
    else:
        for token in ("ClearAllMemoryCaches(true)", "auxiliaryThreads_.emplace_back",
                      "ClearRawPreviewCache", "kMessageCacheClearReady"):
            if token not in clear_case:
                failures.append(f"4.5.36 tracked async cache clear missing: {token}")
        if ".detach()" in clear_case:
            failures.append("4.5.36 cache clear regressed to an untracked detached thread")
    wnd_4522 = extract_function(main_cpp, "LRESULT WndProc(")
    request_pos = wnd_4522.find("case fasticc::kSettingsRequestClearCaches")
    request_end = wnd_4522.find("case kMessageCacheClearReady", request_pos)
    request_block = wnd_4522[request_pos:request_end] if request_pos >= 0 and request_end > request_pos else ""
    if "ClearRawPreviewCache()" in request_block or "StartClearCachesAsync" not in request_block:
        failures.append("4.5.22 Settings cache clear can still recursively delete files on the UI thread")
    if "PostMessageW(state->owner, kSettingsRequestClearCaches" not in settings_4521 or \
            'L"清理中…"' not in settings_4521 or "kSettingsCacheClearCompleted" not in settings_4521 + settings_h:
        failures.append("4.5.22 cache-clear dialog feedback/async request wiring is incomplete")

    monitor_4522 = extract_function(main_cpp, "void ReloadForMonitorChange(")
    monitor_ready_4522 = extract_function(main_cpp, "void HandleMonitorColorRefreshReady(")
    if "QueueMonitorColorRefresh(newProfilePath);" not in monitor_4522 or \
            "ReloadBitmapsAfterDeviceLoss();" in monitor_4522 or \
            monitor_ready_4522.count("ReloadBitmapsAfterDeviceLoss();") != 1:
        failures.append("4.5.22 monitor-profile refresh is not async with one final bitmap rebuild pass")
    if "CreateBitmapForImage(compareSession_.PaneImage()" in monitor_4522:
        failures.append("4.5.22 monitor-profile refresh still recreates compare bitmaps twice")

    backup_4522 = extract_function(main_cpp, "std::wstring CreateUndoBackup(")
    file_commit_4522 = (ROOT / "src" / "file_commit_transaction.cpp").read_text(encoding="utf-8")
    if not any(token in file_commit_4522 for token in (
            "CopyFileW", "CopyHandleToNewSibling(", "RestoreCheckpointNew(")):
        failures.append("reversible delete independent backup missing from FileCommitTransaction")
    if "FileCommitTransaction::CreateUndoCheckpoint" not in backup_4522:
        failures.append("reversible delete backup bypasses FileCommitTransaction")
    if "kSynchronousBackupCopyLimit" in file_commit_4522:
        failures.append("delete Undo silently drops large non-hardlink files again")
    shutdown_4522 = extract_function(main_cpp, "void CancelShutdownSynchronousIo()")
    for token in ("CancelAllDecoderSynchronousIo()", "folderBrowse_.ScanWorkerNativeHandle()",
                  "recipeSave_.WorkerJoinable()", "recipeSave_.WorkerNativeHandle()",
                  "auxiliaryThreads_"):
        if token not in shutdown_4522:
            failures.append(f"4.5.22 shutdown cancellation missing: {token}")
    watchdog_4535 = extract_function(main_cpp, "void ArmShutdownWatchdog()")
    for token in ("seconds(12)", "activeFileCommitCount_", "shutdownWatchdogThread_",
                  "shutdownWatchdogCondition_"):
        if token not in watchdog_4535:
            failures.append(f"4.5.36 shutdown watchdog lifecycle/commit protection missing: {token}")
    if ".detach()" in watchdog_4535:
        failures.append("4.5.36 shutdown watchdog regressed to a detached thread")
    close_block_4522 = extract_function(main_cpp, "LRESULT WndProc(")
    for token in ("取消尚未完成的保存并立即退出", "CancelPendingRecipeSavesForShutdown()"):
        if token not in close_block_4522:
            failures.append(f"4.5.22 close-with-pending-save escape path missing: {token}")
    recipe_worker_4522 = extract_function(main_cpp, "void StartRecipeSaveWorker()")
    if "AcquireHeavyOperation(fasticc::HeavyAdmissionLane::RecipeSave, cancelled)" not in recipe_worker_4522 or "shuttingDown_.load()" not in recipe_worker_4522:
        failures.append("4.5.22 recipe worker can still block indefinitely waiting for heavyOperationMutex")
    if "SetCurrentProcessExplicitAppUserModelID(L\"Qiewer.App\")" not in main_cpp:
        failures.append("4.5.22 explicit Qiewer taskbar identity is missing")
    manifest_text = read_text_if_present(ROOT / "resources" / "app.manifest")
    if "<description>Qiewer — Quick Viewer</description>" not in manifest_text:
        failures.append("4.5.22 manifest still exposes the legacy product description")

    compression_4522 = extract_function(main_cpp, "void StartCompression()")
    for token in ("BuildPreviewProxy(", "ConvertSrgbPixelsForMonitor(",
                  "const double compressionPlanes = (sourceIsPng && png) ? 1.5"):
        if token not in compression_4522:
            failures.append(f"4.5.22 compression memory/decode optimization missing: {token}")
    if "AcquireHeavyOperation(fasticc::HeavyAdmissionLane::Compression, cancelled)" not in compression_4522 or "shuttingDown_.load()" not in compression_4522:
        failures.append("4.5.22 compression worker can still block indefinitely waiting for heavyOperationMutex")


    # 4.5.15 audit fixes: immutable worker inputs, bounded UI pixels,
    # Davidson/Bradley-Terry ranking, perceptual compression and unified mode priority.
    audit_text = main_cpp
    for token in ("EffectiveWorkspaceMode", "GetMaximumBitmapSize",
                  "CloneSingleAuthoritativePlane"):
        if token not in audit_text + (SRC / "edit_recipe.cpp").read_text(encoding="utf-8"):
            failures.append(f"4.5.15 audit fix missing: {token}")
    if "editWorkspaceRuntime_.RecipeSourceImage() = result->rendered" in main_cpp:
        failures.append("full-resolution save render is still pinned in the UI after commit")
    editing_ready = extract_function(main_cpp, "bool IsCurrentImageReadyForEditing() const")
    if "!currentImage_->displayProxy" in editing_ready:
        failures.append("proxy-first edits are incorrectly blocked by displayProxy gating")
    if "cmykPlanes" in main_cpp:
        failures.append("PSD CMYK decoder still keeps four full channel planes")

    # 4.5.25 regressions: opaque PNGs are valid, similar culling uses the
    # randomized A/B tournament with at most one C confirmation, external drops
    # cannot mutate selection/compression transactions, and folder refresh/loop
    # controls remain wired through the normal UI.
    compression_4525 = extract_function(main_cpp, "void StartCompression()")
    for token in ("EncodePerceptualPngCandidate", "quickPngQuality",
                  "VerifyPngAlphaExact", "result->noSavings = true"):
        if token not in compression_4525:
            failures.append(f"PNG perceptual quick compression regression: missing {token}")
    if "RunIsolatedPngReencode" not in compression_4525 or "quickPngQuality == 100" not in compression_4525:
        failures.append("PNG Q100 strict-lossless quick path is missing")
    compression_ready_4525 = extract_function(main_cpp, "void HandleCompressionReady(")
    if "无损压缩后未变小，已保留原图" not in compression_ready_4525:
        failures.append("4.5.36 PNG no-savings result is not reported accurately")
    if "当前 PNG 已接近最优" in compression_ready_4525:
        failures.append("4.5.36 PNG no-savings message still overclaims optimality")
    drop_4525 = (
        extract_function(main_cpp, "void HandleDropFiles(") +
        extract_function(main_cpp, "void HandleDroppedImagePath(") +
        extract_function(main_cpp, "HRESULT HandleOleDrop(")
    )
    for token in ("WorkspaceMode::Compare", "CanReplaceCurrentSource"):
        if token not in drop_4525 + extract_function(main_cpp, "bool CanReplaceCurrentSource("):
            failures.append(f"4.5.25 drag/drop workspace guard missing: {token}")
    for retired_command in ("kContextRefreshFolder", "kContextLastSessionImage",
                            "kContextToggleViewLock", "kContextSortMenu",
                            "RefreshCurrentFolder(", "OpenLastSessionImage(",
                            "NormalViewLock", "normalViewLock", "SetBrowseSortMode(",
                            "ShowSortModeMenu(", "settings_.browseSortMode"):
        if retired_command in main_cpp:
            failures.append(f"retired viewer context-menu code remains: {retired_command}")
    for token in ("kButtonSequenceLoop", "sequenceLoopButton_", "settings_.sequenceAutoLoop"):
        if token not in main_cpp:
            failures.append(f"4.5.25 sequence loop toolbar toggle missing: {token}")


    # 4.5.26 close-out regressions: PNG must be pixel-safe instead of blindly
    # normalizing special PNGs, async compression owns an explicit transaction,
    # refresh distinguishes I/O failure from an empty folder and invalidates only
    # changed thumbnails, similar culling persists its per-session bracket seed
    # and retains one tied strong candidate, and the normal image context menu is
    # Qiewer's rounded popup rather than the square native HMENU.
    for token in ("ReadPngLosslessInfo", "VerifyPngNativePixelsExact", "VerifyPngPixelsExact",
                  "ApplyPngPerceptualQuantization"):
        if token not in main_cpp:
            failures.append(f"4.5.26 pixel-safe PNG compression missing: {token}")
    for token in ("CompressionTransaction", "compression_.busy = true", "if (compression_.busy) return reject",
                  "DeleteOwnedFile(result->temporaryPath, result->stagedIdentity)"):
        if token not in main_cpp:
            failures.append(f"compression transaction guard missing: {token}")
    file_scan_h_4526 = (SRC / "file_scan.h").read_text(encoding="utf-8")
    file_scan_cpp_4526 = (SRC / "file_scan.cpp").read_text(encoding="utf-8")
    for token in ("scanSucceeded", "errorCode", "FolderFileFingerprint", "fingerprints"):
        if token not in file_scan_h_4526 + file_scan_cpp_4526:
            failures.append(f"4.5.26 refresh scan status/fingerprint missing: {token}")
    refresh_ready_4526 = extract_function(main_cpp, "void HandleFolderScanReady(")
    for token in ("刷新失败，已保留当前文件列表", "folderBrowse_.ReplaceFolderFingerprints(", "visibleChangedOnDisk",
                  "InvalidateCachedPath"):
        if token not in refresh_ready_4526:
            failures.append(f"4.5.26 incremental refresh/failure guard missing: {token}")
    for token in ("QiewerContextPopup", "ShowRoundedContextPopup", "CreateRoundRectRgn"):
        if token not in main_cpp:
            failures.append(f"4.5.26 rounded context popup missing: {token}")
    operation_available_4526 = extract_function(main_cpp, "bool OperationAvailable(")

    # 4.5.28 startup/context/icon regressions.
    run_4528 = extract_function(main_cpp, "int Run(")
    if "startupControlsVisible_ = true" not in run_4528 or "RDW_ALLCHILDREN" not in run_4528:
        failures.append("4.5.28 startup first-frame gating is missing")
    create_owner_4528 = extract_function(main_cpp, "HWND CreateOwnerButton(")
    if "WS_VISIBLE" in create_owner_4528:
        failures.append("4.5.28 owner-draw controls are still born visible")
    image_context_4528 = extract_function(main_cpp, "void ShowImageContextMenu(")
    if 'L"压缩文件大小"' in image_context_4528 or 'L"放大 ×2"' in image_context_4528:
        failures.append("4.5.28 image context menu still contains compression/upscale")
    popup_4528 = extract_function(main_cpp, "void ShowRoundedContextPopup(")
    if "operationMenu ? 238 : 225" not in popup_4528:
        failures.append("4.5.28 context popup was not reduced by about 25 percent")
    glyph_4528 = extract_function(main_cpp, "void DrawToolbarGlyph(")
    # Native vector supersampling preserves the antialiasing requirement while
    # avoiding the measured process-wide GDI+ decoder/toolbar contention.
    lucide_renderer = (SRC / "ui/lucide_icons.h").read_text(encoding="utf-8")
    if "case kButtonOpen: icon = Icon::FolderOpen;" not in glyph_4528 or \
            "qiewer::lucide::Draw(dc, glyph, icon, color);" not in glyph_4528 or \
            any(token not in lucide_renderer for token in (
                "w * 4, h * 4", "HALFTONE", "ExtCreatePen", "PS_ENDCAP_ROUND",
                "Stroke(dc, highResolution, icon, color)",
                "DeleteObject(bitmap)", "DeleteDC(dc)", "DeleteObject(pen)")) or \
            "Gdiplus::" in lucide_renderer:
        failures.append("4.5.28 open-folder glyph is not using anti-aliased vector drawing")

    # 4.5.29 PNG/AI/editor-routing/startup transaction regressions.
    settings_4529 = settings_cpp
    editor_4529 = (SRC / "editor_integration.cpp").read_text(encoding="utf-8")
    for token in ('L".ai"', 'L"AI"', 'kIllustratorAssociationMask', 'kDefaultAssociationExtensionMask'):
        if token not in settings_4529:
            failures.append(f"4.5.29 AI association/default missing: {token}")
    if "kDefaultAssociationExtensionMask" not in settings_4529 or \
            "kPhotoshopAssociationMask | kIllustratorAssociationMask" not in settings_4529:
        failures.append("4.5.29 PSD/AI association defaults are not opt-in")
    for token in ("DetectInstalledEditors", 'L"Photoshop.exe"', 'L"Lightroom.exe"', 'L"Illustrator.exe"'):
        if token not in editor_4529:
            failures.append(f"4.5.29 Adobe editor detection missing: {token}")
    for token in ("StartEditorAutoDetection", "kMessageEditorsDetected", "editorAutoDetectionCompleted"):
        if token not in main_cpp + settings_4529 + settings_h:
            failures.append(f"4.5.29 background editor auto-detection missing: {token}")
    for token in ("PreferredEditorForPath", "EditorSettingSlotForPath", "externalEditWatchIdentity_",
                  "HandleExternalEditReturn", "EditorExecutableDisplayName"):
        if token not in main_cpp:
            failures.append(f"4.5.29 per-type editor routing/refresh missing: {token}")
    edit_4530 = extract_function(main_cpp, "void EditCurrentImage(")
    if "DetectInstalledEditors()" in edit_4530 or "RequestExternalEditorLaunch" not in edit_4530:
        failures.append("4.5.30 Edit still performs synchronous Adobe detection or bypasses async routing")
    decode_4529_start = main_cpp.find("HRESULT DecodeImageFileLegacy(")
    if decode_4529_start < 0:
        decode_4529_start = main_cpp.find("HRESULT DecodeImageFile(")
    decode_4529 = main_cpp[decode_4529_start:main_cpp.find("HRESULT DecodePath(", decode_4529_start)]
    if "IsAiExtension(path)" not in decode_4529 or "DecodeShellThumbnail" not in decode_4529:
        failures.append("4.5.29 AI preview does not use WIC/Shell thumbnail fallback")
    compression_4529 = extract_function(main_cpp, "void StartCompression()")
    if "没有明确的 sRGB 标记" in compression_4529:
        failures.append("4.5.29 untagged RGB/RGBA PNG is still rejected")
    if "preservePngColorSemantics" not in main_cpp or \
            "candidateInfo.taggedSrgb != sourcePngInfo.taggedSrgb" not in compression_4529:
        failures.append("4.5.29 PNG compression does not preserve/verify tag semantics")
    for token in ("ReencodePngNativeLossless", "VerifyPngNativePixelsExact", "sourceIsPng"):
        if token not in main_cpp:
            failures.append(f"4.5.29 native PNG recompression path missing: {token}")
    if "pngInfo.colorType" in compression_4529:
        failures.append("4.5.29 stale PNG variable name would fail MSVC compilation")
    run_4529 = extract_function(main_cpp, "int Run(")
    if "StartInitialPathResolve(startupPath)" not in run_4529 or "std::wstring startupPath = initialPath" not in run_4529:
        failures.append("4.5.30 initial path resolution is not fully backgrounded")
    startup_resolve_4529 = extract_function(main_cpp, "void StartInitialPathResolve(")
    if "constexpr UINT kStartupFirstFramePreviewEdge = 1440u;" not in main_cpp or \
            "coldLaunchFirstFrame" not in startup_resolve_4529 or \
            "startupHasInitialPath_ && !startupInitialImageRecorded_ && !IsWindowVisible(hwnd_)" not in startup_resolve_4529 or \
            "std::min<UINT>(normalPreviewEdge, kStartupFirstFramePreviewEdge)" not in startup_resolve_4529 or \
            "request.monitorProfilePath = monitorProfilePath_" not in startup_resolve_4529 or \
            "request.maximumEdge = initialPreviewEdge" not in startup_resolve_4529 or \
            "QueueInitialPathRequest(std::move(request))" not in startup_resolve_4529:
        failures.append("startup direct-file first frame is no longer a bounded draft before exact ViewportReady")
    startup_worker_4529 = extract_function(main_cpp, "void StartInitialPathResolveWorker()")
    open_initial_start_4529 = main_cpp.find("case kMessageOpenInitialPath:")
    open_initial_end_4529 = main_cpp.find("case kMessageEditorsDetected:", open_initial_start_4529)
    open_initial_4529 = main_cpp[open_initial_start_4529:open_initial_end_4529] if (
        open_initial_start_4529 >= 0 and open_initial_end_4529 > open_initial_start_4529) else ""
    if "deferStartupMonitorProfile" not in run_4529 or \
            "monitorProfilePath_.clear();" not in run_4529 or \
            "resolvedMonitorProfile = QueryMonitorProfilePath(hwnd_);" not in startup_worker_4529 or \
            "result->monitorProfilePath = resolvedMonitorProfile;" not in startup_worker_4529 or \
            "wicFactory, path, resolvedMonitorProfile" not in startup_worker_4529 or \
            "SetThumbnailMonitorProfile(result->monitorProfilePath);" not in open_initial_4529:
        failures.append("cold direct-image startup monitor profile lookup returned to the UI first-frame critical path")


    # 4.5.30 final transaction/chunk-preserving PNG regressions.
    png_reencode_4530 = extract_function(main_cpp, "HRESULT ReencodePngNativeLossless(")
    for token in ("SplicePngIdatPreservingChunks", "VerifyPngNativePixelsExact", ".wicstage"):
        if token not in png_reencode_4530:
            failures.append(f"4.5.30 PNG chunk-preserving path missing: {token}")
    png_splice_4530 = extract_function(main_cpp, "HRESULT SplicePngIdatPreservingChunks(")
    for token in ("candidateIdat", "sourceStructure.ihdr != candidateStructure.ihdr", "CopyFileRange"):
        if token not in png_splice_4530:
            failures.append(f"4.5.30 PNG IDAT splice guard missing: {token}")
    edit_4530 = extract_function(main_cpp, "void EditCurrentImage(")
    for token in ("ViewerSaveRequest", "EditCommitPostActionKind::OpenExternalEditor",
                  "SaveCurrentEdits", "放弃修改并打开外部编辑器"):
        if token not in edit_4530:
            failures.append(f"4.5.30 dirty external-edit transaction missing: {token}")
    if "pendingExternalEditAfterSavePath_" in main_cpp:
        failures.append("dirty external-edit still uses an ad-hoc pending-after-save global")
    settings_open_4530 = extract_function(main_cpp, "void OpenSettings(")
    settings_detection_4534 = extract_function(settings_cpp, "void StartSettingsEditorDetection(")
    settings_detection_async = (
        "std::thread" in settings_detection_4534 or
        "GlobalThreadPool().Submit" in settings_detection_4534
    )
    if "DetectInstalledEditors()" in settings_open_4530 or not settings_detection_async or \
            "DetectInstalledEditors(" not in settings_detection_4534:
        failures.append("4.5.30 Settings still performs synchronous Adobe detection")
    if "DecodePdfCompatibleAiThumbnail" not in main_cpp or "FindAiPdfCompatibleOffset" not in main_cpp:
        failures.append("4.5.30 PDF-compatible AI fallback is missing")

    # 4.5.31 stability/UI regressions.
    if "D2D1_PRESENT_OPTIONS_RETAIN_CONTENTS" not in main_cpp:
        failures.append("4.5.31 retained D2D contents missing; partial viewport repaint would corrupt UI")
    paint_4531 = extract_function(main_cpp, "void Paint(")
    for token in ("paint.rcPaint", "PushAxisAlignedClip", "FillRectangle(paintRect", "PopAxisAlignedClip"):
        if token not in paint_4531:
            failures.append(f"4.5.31 partial-paint guard missing: {token}")
    display_4531 = extract_function(main_cpp, "void DisplayLoadedImage(")
    if ("InvalidateImageViewport()" not in display_4531 and "InvalidateImagePresentation()" not in display_4531) or \
            "InvalidateRect(hwnd_, nullptr" in display_4531:
        failures.append("4.5.31 normal image display still repaints the whole toolbar")
    toolbar_4531 = extract_function(main_cpp, "void UpdateToolbarState(")
    toolbar_uses_stable_edit_presentation = (
        "IsCurrentImageVisuallyEditable()" in toolbar_4531 or
        ("CanPresentEditControls()" in toolbar_4531 and
         "state.currentImageVisuallyEditable = IsCurrentImageVisuallyEditable()" in main_cpp) or
        ("BuildToolbarPresentationSpec()" in toolbar_4531 and
         "state.currentImageVisuallyEditable = IsCurrentImageVisuallyEditable()" in main_cpp))
    if not toolbar_uses_stable_edit_presentation:
        failures.append("4.5.31 toolbar still flickers on foreground decode state")
    invert_4531 = extract_function(main_cpp, "void InvertCurrentImage(")
    for token in (
            "EnsureQuickRasterEditSession()",
            "SamePath(editWorkspaceRuntime_.SourcePath(), CurrentSourcePath())",
            "editWorkspaceRuntime_.Session().State().color.invert",
            "editWorkspaceRuntime_.Session().Checkpoint(L\"反相\");",
            "dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();",
            "RefreshEditSessionPreview()"):
        if token not in invert_4531:
            failures.append(f"4.5.31 Session invert integration missing: {token}")
    for token in ("EditOperationKind::Invert", "beforeFirstInvert", "RestoreSnapshot",
                  "AppendRecipeOperation", "invertToggle", "DisarmInvertToggle"):
        if token in invert_4531:
            failures.append(f"4.5.31 retired legacy invert writer remains reachable: {token}")
    edit_session_tests_4531 = read_text_if_present(SRC / "viewer_app_edit_session_tests.inc")
    for token in ("InvertCurrentImage();", "UndoEditSessionState();", "RedoEditSessionState();",
                  "quick invert writes Session color state",
                  "two quick inverts restore color while retaining crop edits",
                  "production Undo restores first invert",
                  "production Redo restores second invert",
                  "Session().HasUnsavedChanges() && dirty_"):
        if token not in edit_session_tests_4531:
            failures.append(f"4.5.31 controlled Session invert regression missing: {token}")
    if edit_session_tests_4531.count("InvertCurrentImage();") < 4:
        failures.append("4.5.31 controlled Session test does not exercise repeated invert")
    compression_4531 = extract_function(main_cpp, "void StartCompression(")
    if "RunIsolatedPngReencode" not in compression_4531:
        failures.append("4.5.31 PNG compression is not isolated from native WIC crashes")
    worker_4531 = extract_function(main_cpp, "static HRESULT RunIsolatedPngReencode(")
    for token in ("CreateProcessW", "--qiewer-png-worker", "CREATE_NO_WINDOW", "TerminateProcess"):
        if token not in worker_4531:
            failures.append(f"4.5.31 PNG worker isolation missing: {token}")
    png_reencode_4531 = extract_function(main_cpp, "static HRESULT ReencodePngNativeLossless(")
    if "WriteSource(" in png_reencode_4531 or "WritePixels(" not in png_reencode_4531:
        failures.append("4.5.31 PNG encoder still uses unsafe WIC WriteSource path")
    if "--qiewer-png-worker" not in main_cpp or "RunPngCompressionWorker" not in main_cpp:
        failures.append("4.5.31 PNG worker command-line entry is missing")
    if "cropOutputFolder" in settings_h or "CropOutputFolder" in settings_cpp or "DefaultCropOutputFolder" in settings_cpp:
        failures.append("retired crop-output-folder setting still remains")
    if "EditorDisplayName(" not in settings_cpp or "重新检测 Adobe 编辑器" not in settings_cpp:
        failures.append("4.5.31 compact settings editor UI missing")

    # 4.5.32 final stability regressions.
    editor_cpp_4532 = (ROOT / "src/editor_integration.cpp").read_text(encoding="utf-8")
    if 'Support Files" / L"Contents" / L"Windows"' not in editor_cpp_4532:
        failures.append("4.5.32 Illustrator nested Creative Cloud path fallback missing")
    apply_editors_4532 = extract_function(main_cpp, "void ApplyDetectedEditors(")
    for token in ("validExecutable", "repairSlot", "!validExecutable(slot)"):
        if token not in apply_editors_4532:
            failures.append(f"4.5.32 stale Adobe editor path repair missing: {token}")
    invert_4532 = extract_function(main_cpp, "void InvertCurrentImage(")
    for token in ("invertToggleArmed_", "invertToggleUndoDepth_", "invertToggleRecipeRevision_",
                  "invertToggleDirty_", "DisarmInvertToggle"):
        if token in invert_4532:
            failures.append(f"4.5.32 retired exact-state toggle writer remains reachable: {token}")
    for token in ("editWorkspaceRuntime_.Session().Checkpoint(L\"反相\");",
                  "editWorkspaceRuntime_.Session().HasUnsavedChanges()"):
        if token not in invert_4532:
            failures.append(f"4.5.32 Session invert dirty-state guard missing: {token}")
    png_worker_4532 = extract_function(main_cpp, "static HRESULT RunIsolatedPngReencode(")
    for token in ("kPngWorkerTimeoutMs", "ERROR_TIMEOUT", "TerminateProcess"):
        if token not in png_worker_4532:
            failures.append(f"4.5.32 PNG worker timeout guard missing: {token}")
    handle_key_4532 = extract_function(main_cpp, "void HandleKey(")
    input_route_policy_cpp = read_text_if_present(SRC / "input_route_policy.cpp")
    compression_esc_cancellable = (
        "compression_.busy && key == VK_ESCAPE" in handle_key_4532 or
        ("ResolveEscapeAction" in handle_key_4532 and
         "ctx.compressionBusy = compression_.busy;" in main_cpp and
         "if (ctx.compressionBusy) return EscapeActionTarget::CompressionBusy;" in input_route_policy_cpp and
         "case fasticc::EscapeActionTarget::CompressionBusy:" in main_cpp and
         "CancelCompression();" in main_cpp)
    )
    if not compression_esc_cancellable:
        failures.append("active compression is not cancellable with ESC")
    cancel_compression_4532 = extract_function(main_cpp, "void CancelCompression(")
    for token in ("CancelOverlayLeasesOfKind", "compression_.Clear()"):
        if token not in cancel_compression_4532:
            failures.append(f"compression cancel cleanup missing: {token}")
    save_original_4532 = extract_function(main_cpp, "bool SaveImageOverOriginal(")
    if "std::clamp(saveSettings.cropJpegQuality, 60, 100)" not in main_cpp or "settings_.cropJpegQuality" not in save_original_4532:
        failures.append("4.5.32 JPEG save quality setting not applied to overwrite saves")
    compression_4532 = extract_function(main_cpp, "void StartCompression(")
    png_lossless_core_4532 = extract_function(main_cpp, "static HRESULT ReencodePngNativeLossless(")
    if ("RunIsolatedPngReencode" not in compression_4532 or
            "EncodePerceptualPngCandidate" not in compression_4532 or
            "VerifyPngNativePixelsExact" not in png_lossless_core_4532 or
            "VerifyPngAlphaExact" not in compression_4532):
        failures.append("source PNG quick compression paths are not isolated/pixel-verified")
    if "WS_VSCROLL" not in settings_cpp or "UpdateSettingsScrollInfo" not in settings_cpp or "MonitorFromWindow" not in settings_cpp:
        failures.append("4.5.32 settings high-DPI scroll/work-area guard missing")
    if "ActiveSettingsContentHeightLogical" not in settings_cpp or \
            "static_cast<short>(HIWORD(wParam))" not in settings_cpp:
        failures.append("settings compact-scroll sizing/wheel handling regression")
    if "MonitorFromRect" not in settings_cpp or "maximumHeight" not in settings_cpp:
        failures.append("4.5.32 settings DPI-change work-area clamp missing")
    if "std::min<LONG>" not in settings_cpp or "workLeft = static_cast<int>(monitor.rcWork.left)" not in settings_cpp:
        failures.append("4.5.32 settings RECT/int template type guard missing")

    # 4.5.34 PNG spec/safety closure regressions.
    png_structure_h_4534 = (SRC / "png_structure.h").read_text(encoding="utf-8") if (SRC / "png_structure.h").exists() else ""
    png_structure_cpp_4534 = (SRC / "png_structure.cpp").read_text(encoding="utf-8") if (SRC / "png_structure.cpp").exists() else ""
    cmake_4534 = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
    build_release_4534 = read_text_if_present(ROOT / "build_release.bat")
    if cmake_4534.count("src/png_structure.cpp") < 2:
        failures.append("4.5.34 PNG structure validator is not linked into both GUI and CoreTests")
    for token in (
            "ReadValidatedPngStructure", "CrcMismatch", "UnknownCriticalChunk",
            "UnsafeUnknownAncillaryChunk", "0x7FFFFFFF", "idatRunEnded", "stream.eof()"):
        if token not in png_structure_h_4534 + png_structure_cpp_4534:
            failures.append(f"4.5.34 strict PNG structure validation missing: {token}")
    png_reencode_4534 = extract_function(main_cpp, "static HRESULT ReencodePngNativeLossless(")
    for token in ("InterlaceOption", "VT_BOOL", "sourceStructure.interlaced()",
                  "ReadValidatedPngStructure"):
        if token not in png_reencode_4534:
            failures.append(f"4.5.34 PNG native reencode safety missing: {token}")
    for token in ("sourceStructure.ihdr[9] == 4u", "source, outputCreator, 0u,"):
        if token not in png_reencode_4534:
            failures.append(f"GrayAlpha PNG lossless compatibility fallback missing: {token}")
    if "SetResolution(" in png_reencode_4534 or "sourceHasPhysicalResolution" in main_cpp:
        failures.append("4.5.34 PNG staging still writes redundant resolution metadata")
    png_splice_4534 = extract_function(main_cpp, "HRESULT SplicePngIdatPreservingChunks(")
    for token in ("candidateStructure", "ReadValidatedPngStructure",
                  "sourceStructure.ihdr != candidateStructure.ihdr", "candidateIdat"):
        if token not in png_splice_4534:
            failures.append(f"4.5.34 PNG splice does not validate source/candidate structure: {token}")
    if "test_png_worker.py" not in build_release_4534 or not (ROOT / "tools/test_png_worker.py").exists():
        failures.append("4.5.34 real Windows PNG-worker smoke test is not wired into release validation")
    if '--qiewer-png-worker' not in main_cpp or 'argc >= 4' not in main_cpp:
        failures.append("4.5.34 PNG worker command line does not match the hardened 2-path protocol")
    png_worker_entry_4534 = extract_function(main_cpp, "int ViewerApp::RunPngCompressionWorker(")
    for token in ("catch (const std::bad_alloc&)", "hr = E_OUTOFMEMORY", "catch (...)"):
        if token not in png_worker_entry_4534:
            failures.append(f"4.5.34 PNG worker exception containment missing: {token}")
    compression_4534_png = extract_function(main_cpp, "void StartCompression(")
    if "hr == WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT" not in compression_4534_png or \
            "result->noSavings = true" not in compression_4534_png:
        failures.append("4.5.34 unsupported-but-valid PNG formats still surface as destructive compression errors")
    # 4.5.33 quick/custom compression split and delivery-spec workflow.
    custom_cpp = (SRC / "custom_compression.cpp").read_text(encoding="utf-8") if (SRC / "custom_compression.cpp").exists() else ""
    custom_h = (SRC / "custom_compression.h").read_text(encoding="utf-8") if (SRC / "custom_compression.h").exists() else ""
    cmake_text_4533 = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
    operation_menu_4533 = extract_function(main_cpp, "void ShowOperationsMenu()")
    expected_operation_order = (
        'add(kOperationCompare, L"对比")',
        'add(kOperationSplit, L"切割拼图")',
        'add(kOperationCompress, L"快速压缩")',
        'add(kOperationCustomCompress, L"自定义压缩")',
        'ContextPopupItem{kOperationBatchConvert, L"批量格式转换", true, false}',
        'add(kOperationOcr, L"文字识别")')
    positions = [operation_menu_4533.find(token) for token in expected_operation_order]
    if any(position < 0 for position in positions) or positions != sorted(positions):
        failures.append("operations menu labels/order do not match the approved information architecture")
    expected_menu_sequence = '''        add(kOperationCompare, L"对比");
        add(kOperationSplit, L"切割拼图");
        items.push_back(ContextPopupItem{0u, L"", false, true});
        add(kOperationCompress, L"快速压缩");
        add(kOperationCustomCompress, L"自定义压缩");
        items.push_back(ContextPopupItem{kOperationBatchConvert, L"批量格式转换", true, false});
        items.push_back(ContextPopupItem{0u, L"", false, true});
        add(kOperationOcr, L"文字识别");'''
    if expected_menu_sequence not in operation_menu_4533:
        failures.append("operations menu separators/groups do not match the approved information architecture")
    image_context_4533 = extract_function(main_cpp, "void ShowImageContextMenu(")
    for token in ('L"文字识别"', 'L"粘贴图片"', 'L"复制图片"', 'L"复制文件路径"', 'L"打开文件所在位置"'):
        if token not in image_context_4533:
            failures.append(f"image context menu missing approved label: {token}")
    if 'L"OCR 识别文字"' in image_context_4533 or 'L"腾讯云 OCR"' in operation_menu_4533:
        failures.append("image/operations menus still expose OCR provider implementation labels")
    paste_pos = image_context_4533.rfind('items.push_back({kContextPasteImage, L"粘贴图片"')
    reveal_pos = image_context_4533.rfind('items.push_back({kContextReveal, L"打开文件所在位置"')
    if paste_pos < 0 or reveal_pos < 0 or paste_pos <= reveal_pos:
        failures.append("paste-image command is not the final standalone context-menu group")

    for token in ('add(kOperationCompress, L"快速压缩")', 'add(kOperationCustomCompress, L"自定义压缩")',
                  'void StartCustomCompression()', 'void StartCustomCompressionFromCrop('):
        if token not in main_cpp:
            failures.append(f"custom compression workflow missing: {token}")
    if 'custom_compression.cpp' not in cmake_text_4533 or not custom_cpp or not custom_h:
        failures.append("4.5.33 custom compression planning module is not built/tested")
    for token in ('CustomCompressionUnit::Pixels', 'Centimeters',
                  'RecommendedPrintPpi', 'ReduceDimensionsKeepingAspect'):
        if token not in custom_cpp and token not in custom_h:
            failures.append(f"4.5.33 custom compression planner missing: {token}")
    custom_ui_4534 = (SRC / "custom_compression_ui.cpp").read_text(encoding="utf-8")
    for token in ('L"宽度"', 'L"高度"', 'L"体积上限"', 'L"KB"', 'L"MB"', 'L"下一步"'):
        if token not in custom_ui_4534:
            failures.append(f"custom compression dialog missing: {token}")
    if 'useKb ? 1000.0 : 1000000.0' not in custom_ui_4534:
        failures.append("maximum-size KB/MB limits are not decimal byte limits")
    if 'BS_AUTORADIOBUTTON' not in custom_ui_4534 or 'kMaximumUnitKb' not in custom_ui_4534 or 'kMaximumUnitMb' not in custom_ui_4534:
        failures.append("maximum-size KB/MB controls are not two exclusive radio buttons")
    if 'dimensionAutoFillArmed' in custom_ui_4534 or 'TryAutoFillOtherDimension' in custom_ui_4534:
        failures.append("custom compression still performs implicit dimension auto-fill instead of explicit sync")
    for token in ('FormatDisplayAspectRatio', 'FormatDisplayFileSize', 'kSyncDimensions', 'sourceBytes', '体积上限必须小于原文件'):
        if token not in custom_ui_4534:
            failures.append(f"custom compression concise target UI regression: {token}")
    px_plan_block = extract_function(custom_cpp, "CustomCompressionPlan BuildCustomCompressionPlan(")
    if 'const double scale = std::min({1.0' not in px_plan_block or 'plan.requiresUpscale = false' not in px_plan_block:
        failures.append("custom compression pixel planner can still upscale beyond the source raster")
    if '目标像素尺寸超过裁切后的原图分辨率，将进行普通插值放大' in main_cpp:
        failures.append("custom compression still contains the old ordinary-upscale path")
    if '尺寸和体积上限至少填写一项' not in custom_ui_4534:
        failures.append("custom compression still requires dimensions when a size-only limit is valid")
    if 'customCompressionAspect_' not in main_cpp or 'ResetCustomCompressionCropRect' not in main_cpp or 'ClampAspectCropRect' not in main_cpp:
        failures.append("4.5.33 ratio-locked maximum-area crop flow is missing")
    custom_start_4533 = extract_function(main_cpp, "void StartCustomCompressionFromCrop(")
    for token in ('resolutionMayShrink', 'spec.maximumBytes',
                  'BuildCustomCompressionPlan', 'kCoarseQualities', 'EncodePerceptualPngCandidate',
                  'bestPngQuality', '该结果会严重损害画质', '结果已丢弃'):
        if token not in custom_start_4533:
            failures.append(f"4.5.33 hard-limit/quality optimization missing: {token}")
    if 'options.densityDpi' not in custom_start_4533:
        failures.append("4.5.33 cm output does not write automatic physical-resolution metadata")
    jpeg_fast_4533 = (SRC / "jpeg_fast_decoder.cpp").read_text(encoding="utf-8")
    if 'std::clamp(options.quality, 1, 100)' not in jpeg_fast_4533:
        failures.append("4.5.33 custom JPEG cannot enter severe quality range when a hard limit requires it")
    for token in ('encoderWorkedThisStep', 'kMaxResolutionSteps = 64',
                  'reductionFactor = resolutionStep < 6 ? 0.92 : 0.85',
                  'if (!encoded && !result->noSavings && result->error.empty() && !cancelled())'):
        if token not in custom_start_4533:
            failures.append(f"4.5.33 hard-limit termination/encoder-failure guard missing: {token}")
    if 'kMaximumRelativeAspectError = 0.001' not in custom_cpp or 'AspectRatioRelativeError' not in custom_cpp:
        failures.append("cm hard byte-limit search can still violate the requested aspect ratio")


    # 4.5.34 architecture reduction, lazy runtimes, compression hardening and help text.
    tooltip_catalog_4534 = (SRC / "tooltip_catalog.cpp").read_text(encoding="utf-8")
    custom_ui_4534 = (SRC / "custom_compression_ui.cpp").read_text(encoding="utf-8")
    runtime_tuning_4534 = (SRC / "runtime_tuning.h").read_text(encoding="utf-8")
    compression_runtime_h_4534 = (SRC / "compression_runtime.h").read_text(encoding="utf-8")
    compression_runtime_cpp_4534 = (SRC / "compression_runtime.cpp").read_text(encoding="utf-8")

    for forbidden in (
        "compareMode_", "cropMode_", "chromaMode_", "sequencePreviewEnabled_",
        "compareLeftPath_", "compareRightPath_", "compareLeftImage_", "compareRightImage_",
        "compareLeftBitmap_", "compareRightBitmap_", "MirrorLegacyComparePair"):
        if forbidden in main_cpp:
            failures.append(f"4.5.34 duplicate/legacy workspace state remains: {forbidden}")
    for token in ("IsCropMode()", "IsChromaMode()", "IsSequenceWorkspace()",
                  "workspaceMode_ == WorkspaceMode::Compare"):
        if token not in main_cpp:
            failures.append(f"4.5.34 single-source workspace state missing: {token}")

    for token in ("struct CompressionTransaction", "FileIdentityRecord sourceIdentity"):
        if token not in compression_runtime_h_4534 + compression_runtime_cpp_4534:
            failures.append(f"4.5.34 compression runtime module missing: {token}")
    for token in ("CompressionTransaction compression_", "compression_.Clear()"):
        if token not in main_cpp:
            failures.append(f"4.5.34 compression transaction integration missing: {token}")
    if "struct CompressionTransaction" in main_cpp or "CompressionSourceIdentity" in main_cpp:
        failures.append("compression runtime identity/state is duplicated in main.cpp")
    if any(token in compression_runtime_h_4534 + compression_runtime_cpp_4534
           for token in ("CompressionSourceIdentity", "QueryCompressionSourceIdentity", "SameCompressionSourceIdentity")):
        failures.append("compression runtime returned to a parallel file-identity authority")
    custom_start_4534 = extract_function(main_cpp, "void StartCustomCompressionFromCrop(")
    quick_start_4534 = extract_function(main_cpp, "void StartCompression(")
    compression_ready_4534 = extract_function(main_cpp, "void HandleCompressionReady(")
    compression_confirm_4534 = extract_function(main_cpp, "void ConfirmCompression(")
    for name, body in (("custom", custom_start_4534), ("quick", quick_start_4534)):
        if "QueryFileIdentity" not in body or "compression_.sourceIdentity = identity" not in body:
            failures.append(f"{name} compression does not snapshot canonical source identity")
    if "SameFileIdentity" not in compression_ready_4534:
        failures.append("compression result can enter compare after source file changed")
    if "SameFileIdentity" not in compression_confirm_4534:
        failures.append("final compression commit does not re-check canonical source identity")
    for token in ("ConfirmPngToJpegPrompt", "!HasMeaningfulAlpha(*currentImage_)",
                  "forceQuickCompressionJpeg_ = true", "StartCompression();"):
        if token not in compression_ready_4534:
            failures.append(f"opaque no-savings PNG does not offer JPEG fallback: {token}")
    if "currentImage_ && !currentImage_->IsAnimated()" not in compression_ready_4534:
        failures.append("animated PNG can incorrectly offer JPEG fallback")

    custom_compression_cpp_4534 = (SRC / "custom_compression.cpp").read_text(encoding="utf-8")
    for token in ("kMaximumRelativeAspectError = 0.001", "AspectRatioRelativeError",
                  "VisualDamageScorePbgra", "bandingPenalty", "alphaError"):
        if token not in custom_compression_cpp_4534:
            failures.append(f"4.5.34 custom-compression quality/aspect guard missing: {token}")
    png_batch_worker_4534 = extract_function(main_cpp, "int ViewerApp::RunCustomPngBatchWorker(")
    for token in ("--qiewer-custom-png-batch-worker", ".qresult", "VisualDamageScorePbgra",
                  "BuildPreviewProxy", "512u", "bestDamage"):
        if token not in main_cpp + png_batch_worker_4534:
            failures.append(f"4.5.34 batched PNG worker regression: {token}")
    if "RunIsolatedCustomPngEncode" in main_cpp:
        failures.append("4.5.34 custom PNG still launches one child process per color count")
    for token in ("searchJpeg(true)", "searchJpeg(false)", "options.chroma444 = chroma444",
                  "bestQuality = 93", "VisualDamageScorePbgra"):
        if token not in custom_start_4534:
            failures.append(f"4.5.34 JPEG 4:4:4/4:2:0 quality search regression: {token}")
    for token in ("finalBaseline", "role = pane == 0 ? L\"原图\"", "16 位 PNG"):
        if token not in main_cpp:
            failures.append(f"4.5.34 custom compare/16-bit disclosure regression: {token}")

    create_toolbar_4534 = extract_function(main_cpp, "void CreateToolbarButtons()")
    for lazy_token in ("kButtonCompareExit", "kButtonCompressionConfirm",
                       "kButtonSequencePlay", "kButtonChromaFinish"):
        if lazy_token in create_toolbar_4534:
            failures.append(f"4.5.34 feature control is still created eagerly: {lazy_token}")
    for ensure_name in ("EnsureCompareControls", "EnsureCompressionControls",
                        "EnsureSequenceControls", "EnsureChromaControls"):
        if f"void {ensure_name}()" not in main_cpp:
            failures.append(f"4.5.34 lazy feature control initializer missing: {ensure_name}")
    run_4534 = extract_function(main_cpp, "int Run(")
    initialize_4534 = extract_function(main_cpp, "HRESULT Initialize(")
    queue_recipe_4534 = extract_function(main_cpp, "bool QueueRecipeSaveSnapshot(")
    if "StartEditorAutoDetection" in run_4534:
        failures.append("4.5.34 Adobe editor detection still runs at startup")
    if "StartRecipeSaveWorker" in initialize_4534:
        failures.append("4.5.34 recipe-save worker is still created at startup")
    if "EnsureRecipeSaveWorker" not in queue_recipe_4534:
        failures.append("4.5.34 recipe-save worker is not started lazily on first save")
    operation_available_4534 = extract_function(main_cpp, "bool OperationAvailable(")

    for token in ("TooltipId::QuickCompression", "TooltipId::CustomCompression",
                  "TooltipId::AutoOptimize",
                  "TooltipId::CustomUnitPixels", "TooltipId::CustomUnitCentimeters",
                  "TooltipId::SettingsAssociations", "TooltipId::SettingsClearCache"):
        if token not in tooltip_catalog_4534:
            failures.append(f"4.5.34 tooltip catalog missing: {token}")
    operation_hover_4534 = extract_function(main_cpp, "void HandleOperationMenuHover(")
    if "OperationHelpText" not in operation_hover_4534 or "ShowOperationReasonTooltip(help)" not in operation_hover_4534:
        failures.append("4.5.34 enabled operation items do not show explanatory help")
    for token in ("TooltipId::CustomUnitPixels", "TooltipId::CustomUnitCentimeters",
                  "TooltipId::CustomMaximumSize", "TooltipId::CustomNext"):
        if token not in custom_ui_4534:
            failures.append(f"4.5.34 custom-compression help missing: {token}")
    if "300 PPI" in custom_ui_4534:
        failures.append("4.5.34 custom-compression unit tooltip still duplicates catalog wording")
    for token in ("kUnitPixels", "kUnitCentimeters", "BS_AUTORADIOBUTTON", "BS_PUSHLIKE"):
        if token not in custom_ui_4534:
            failures.append(f"4.5.36 px/cm push-button selector missing: {token}")
    if 'L"COMBOBOX"' in custom_ui_4534 or "CB_GETCURSEL" in custom_ui_4534:
        failures.append("4.5.36 px/cm selector regressed to a combo box")
    update_tooltips_4534 = extract_function(main_cpp, "void RefreshContextTooltips()")
    if "TooltipId::AutoOptimize" not in update_tooltips_4534:
        failures.append("4.5.34 Auto Optimize entry tooltip is not catalog-backed")
    for retired_tip in ("TooltipId::OptimizeMaster", "TooltipId::OptimizeLuminance", "TooltipId::OptimizeColor"):
        if retired_tip in tooltip_catalog_4534 or retired_tip in update_tooltips_4534:
            failures.append(f"retired normal-browser Auto Optimize tooltip remains: {retired_tip}")
    if "comparePanUsesLeft_" in main_cpp:
        failures.append("4.5.34 dead legacy comparePanUsesLeft_ state returned")
    if "defaultSequenceFps" in settings_h + settings_cpp + main_cpp:
        failures.append("4.5.34 sequence FPS still uses misleading defaultSequenceFps runtime name")
    if "lastSequenceFps" not in settings_h + settings_cpp + main_cpp or 'L"DefaultFps"' not in settings_cpp:
        failures.append("4.5.34 last-used sequence FPS semantic/legacy-key compatibility missing")
    for token in ("AddSwitchControl", "SettingsJpegQuality",
                  "SettingsOverwriteOriginal", "SettingsDetectEditors", "SettingsClearCache"):
        if token not in settings_cpp:
            failures.append(f"4.5.34 settings simplification/help regression: {token}")
    if "advancedControls" in settings_cpp:
        failures.append("settings tab layout regressed to legacy y-inferred advancedControls")
    if "高级选项  ▸" in settings_cpp or "advancedToggle" in settings_cpp or "SetAdvancedControlsVisible" in settings_cpp:
        failures.append("4.5.37 dead advanced-settings disclosure returned")
    for forbidden in ("默认序列 FPS", "自动优化强度"):
        if forbidden in settings_cpp:
            failures.append(f"4.5.34 duplicate settings entry returned: {forbidden}")
    if 'WriteIni(L"Editing", L"EditorExecutable"' in extract_function(settings_cpp, "bool SaveSettings("):
        failures.append("4.5.34 legacy single-editor key is still rewritten")
    if "editorExecutable" in settings_h:
        failures.append("4.5.34 legacy single-editor alias still lives in AppSettings")

    # 4.5.36 stability closure: disk commits must be undoable, thumbnail cache
    # entries carry file identity, cache clearing/watchdog are tracked, custom PNG
    # gets a real Windows integration test, and JPEG ICC stripping is streaming.
    for token in ("ThumbnailImageCacheEntry", "ThumbnailBitmapCacheEntry",
                  "FileIdentityRecord identity",
                  "InstallDiskCommitUndoBoundary", "FileCommitActivity",
                  "activeFileCommitCount_", "StripAllJpegIccBlocksFileInPlace",
                  "BuildJpegWithoutIccFile"):
        if token not in main_cpp:
            failures.append(f"4.5.36 stability closure missing: {token}")
    recipe_ready_4535 = extract_function(main_cpp, "void HandleRecipeSaveReadyResult(")
    if "InstallDiskCommitUndoBoundary" not in recipe_ready_4535:
        failures.append("4.5.36 recipe overwrite still does not install a disk undo boundary")
    compression_confirm_4535 = extract_function(main_cpp, "void ConfirmCompression()")
    for token in ("CreateUndoBackup", "InstallDiskCommitUndoBoundary",
                  "FileCommitTransaction::PublishNew", "SameFileIdentity"):
        if token not in compression_confirm_4535:
            failures.append(f"compression commit/undo protection missing: {token}")
    png_worker_test_4535 = read_text_if_present(ROOT / "tools" / "test_png_worker.py")
    if "--stress" not in png_worker_test_4535 or "stress_rgba_6mp.png" not in png_worker_test_4535:
        failures.append("4.5.36 PNG worker test does not include the multi-megapixel stress path")
    if "test_gui_stress.py" not in build_release_4534 or "1200 2" not in build_release_4534:
        failures.append("4.5.36 release build does not run a real-window navigation/start-close smoke test")
    if "Python is required for release validation" not in build_release_4534:
        failures.append("4.5.36 release build can still skip mandatory Python integration tests")
    windows_validation_4535 = (ROOT / "tools" / "run_windows_validation.bat").read_text(encoding="utf-8")
    if "test_gui_stress.py" not in windows_validation_4535 or "10000 10" not in windows_validation_4535:
        failures.append("4.5.36 full Windows validation does not include 10,000-message GUI stress")
    if "test_png_worker.py" not in windows_validation_4535 or "--stress" not in windows_validation_4535:
        failures.append("4.5.36 full Windows validation does not exercise the multi-megapixel PNG path")
    if "expect_smaller=True" not in (ROOT / "tools" / "test_png_worker.py").read_text(encoding="utf-8"):
        failures.append("4.5.36 fast PNG integration test does not require a genuinely smaller output")
    png_perceptual_cpp = (SRC / "png_perceptual.cpp").read_text(encoding="utf-8")
    png_perceptual_h = (SRC / "png_perceptual.h").read_text(encoding="utf-8")
    cmake_png = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
    for token in ("ApplyPngPerceptualQuantization", "PngAlphaKind",
                  "Alpha stays byte-exact", "quality == 100"):
        if token not in png_perceptual_cpp + png_perceptual_h:
            failures.append(f"perceptual Truecolor PNG core missing: {token}")
    if cmake_png.count("src/png_perceptual.cpp") < 2:
        failures.append("perceptual PNG core is not wired into both Qiewer and QiewerCoreTests")
    if "const UINT minimumPaletteColors = 2u;" in custom_start_4533:
        failures.append("active custom PNG path regressed to palette-first compression")
    if custom_start_4533.find("kCoarseQualities") > custom_start_4533.find("ReduceDimensionsKeepingAspect"):
        failures.append("custom PNG quality search must occur before resolution reduction")
    if "VerifyPngAlphaExact" not in custom_start_4533 or "pngQuality" not in custom_start_4533:
        failures.append("custom Truecolor PNG integration does not verify alpha/selected quality")
    encode_image_png = extract_function(main_cpp, "HRESULT EncodeImageToFile(")
    for token in ("requestedTargetFormat", "WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT",
                  "WICPngFilterAdaptive"):
        if token not in encode_image_png:
            failures.append(f"Truecolor PNG encoder negotiation/filter guard missing: {token}")
    for token in ("pngSearchMaximumBytes", "sourceBytes - 1u", "kCoarseQualities",
                  "bestPngQuality", "nativeQ100Eligible"):
        if token not in custom_start_4533:
            failures.append(f"custom PNG highest-quality/hard-cap search missing: {token}")
    require_tokens("full-resolution RAW WIC development", raw_worker, (
        "DecodeRawFullIsolated",
        "--raw-worker-full",
        "IWICDevelopRaw",
        "WICRawRenderModeBestQuality",
        "WINCODEC_ERR_COMPONENTNOTFOUND) return 10",
        "exitCode == 10u",
        "kMaximumFullRawBytes",
    ), failures)
    decode_path_raw = extract_function(main_cpp, "HRESULT DecodePath(")
    for token in ("DecodeRawFullIsolated", "maximumEdge == 0u", "fromRawPreview = false",
                  "RecordRawFullUnavailable", "fromRawPreview = true"):
        if token not in decode_path_raw:
            failures.append(f"RAW preview-to-full upgrade integration missing: {token}")
    actual_size_raw = extract_function(main_cpp, "void SetActualSize()")
    ready_raw = extract_function(main_cpp, "void HandleAsyncImageReady(")
    compare_ready_raw = extract_function(main_cpp, "void HandleCompareDetailReady(")
    for token, body, label in (
            ("imageLoad_.SetRawActualSizeUpgrade", actual_size_raw, "normal RAW 100% request tracking"),
            ("rawActualSizeRequest", ready_raw, "normal RAW 100% completion"),
            ("compareSession_.SetActualSizePending", compare_ready_raw, "compare RAW 100% completion")):
        if token not in body:
            failures.append(f"{label} missing: {token}")
    install_undo_4535 = extract_function(main_cpp, "void InstallDiskCommitUndoBoundary(")
    if "ClearEditHistory()" in install_undo_4535:
        failures.append("4.5.36 disk commit still destroys the pre-save multi-step undo history")
    if "CurrentDiskBaselineImage" not in main_cpp or "diskBaselineImage_" not in main_cpp:
        failures.append("4.5.36 repeated saves do not keep an explicit on-disk pixel baseline independent of Undo/Redo position")
    disk_baseline_4536 = extract_function(main_cpp, "std::shared_ptr<DecodedImage> CurrentDiskBaselineImage() const")
    if "return diskBaselineImage_ ? diskBaselineImage_ : currentImage_;" not in disk_baseline_4536:
        failures.append("4.5.36 disk baseline is still inferred from Undo/Redo history instead of tracked explicitly")
    commit_loaded_4536 = extract_function(main_cpp, "void CommitNormalForegroundImage(")
    if "diskBaselineImage_ = baselineOverride ? baselineOverride : currentImage_;" not in commit_loaded_4536:
        failures.append("successful source presentation commits do not refresh the explicit disk baseline")
    undo_last_4536 = extract_function(main_cpp, "void UndoLastEdit()")
    if "diskBaselineImage_ = snapshot.image;" not in undo_last_4536:
        failures.append("4.5.36 disk Undo restores the file but leaves the tracked disk baseline stale")
    trim_history_4536 = extract_function(main_cpp, "void TrimEditHistoryToBudget()")
    if "EraseOldestHistorySnapshotWithoutDiskCheckpoint" not in trim_history_4536:
        failures.append("4.5.36 history trimming can evict disk restore checkpoints before ordinary in-memory steps")
    if "Save-as-copy does not own/delete" not in recipe_ready_4535 or "ClearEditHistory()" in recipe_ready_4535:
        failures.append("4.5.36 recipe save-as-copy still clears edit history")
    save_chosen_4535 = extract_function(main_cpp, "bool SaveImageToChosenPath(")
    if "DeleteFileW(path.c_str())" in save_chosen_4535 or "MOVEFILE_REPLACE_EXISTING" in save_chosen_4535:
        failures.append("4.5.36 save-as-copy can still overwrite/delete a concurrently created destination")
    if "FileCommitActivity commitActivity(activeFileCommitCount_, fileCommitActivityRevision_, shuttingDown_, fileCommitAdmissionMutex_)" not in save_chosen_4535 or \
            "if (!commitActivity.Allowed())" not in save_chosen_4535:
        failures.append("4.5.36 new-file publish is not visible to shutdown commit protection")
    if ".detach()" in settings_cpp:
        failures.append("4.5.36 settings still contains an untracked detached lifecycle thread")
    raw_failure_struct_4535 = main_cpp[main_cpp.find("struct RawFailureRecord"):main_cpp.find("struct RawFailureRecord") + 350]
    if "FileIdentityRecord identity" not in raw_failure_struct_4535:
        failures.append("4.5.36 RAW failure cache is not using the shared file identity model")
    shared_identity_4536 = (ROOT / "src" / "file_identity.h").read_text(encoding="utf-8") + \
        (ROOT / "src" / "file_identity.cpp").read_text(encoding="utf-8")
    if "changeTime" not in shared_identity_4536 or "hasChangeTime" not in shared_identity_4536 or \
       "left.changeTime != right.changeTime" not in shared_identity_4536 or "FileBasicInfo" not in shared_identity_4536:
        failures.append("4.5.36 cache identity cannot detect same-size/same-mtime in-place NTFS rewrites")
    compression_identity_4536 = (ROOT / "src" / "compression_runtime.h").read_text(encoding="utf-8") + \
        (ROOT / "src" / "compression_runtime.cpp").read_text(encoding="utf-8")
    if "FileIdentityRecord sourceIdentity" not in compression_identity_4536 or \
            "CompressionSourceIdentity" in compression_identity_4536:
        failures.append("compression source identity does not use the shared FileIdentityRecord authority")
    operation_menu_4536 = extract_function(main_cpp, "void ShowOperationsMenu()")
    rounded_popup_4536 = extract_function(main_cpp, "void ShowRoundedContextPopup(")
    popup_proc_4536 = extract_function(main_cpp, "LRESULT ContextPopupWndProc(")
    layout_toolbar_4536 = extract_function(main_cpp, "void LayoutToolbarButtons()")
    if "ShowRoundedContextPopup(std::move(items), button.left, button.top, true, true)" not in operation_menu_4536 or \
       "CreateRoundRectRgn" not in rounded_popup_4536 or "contextPopupSpacious_" not in popup_proc_4536:
        failures.append("operation menu is not using the rounded spacious popup")
    if "OperationHelpText(id)" not in popup_proc_4536 or "ShowOperationReasonTooltip" not in popup_proc_4536:
        failures.append("operation menu items are missing hover tips")
    if "ContextPopupItemAtPoint(" not in popup_proc_4536 or "PtInRect" not in main_cpp:
        failures.append("context popup can activate an item while the pointer is outside its bounds")
    if "kMessageAcquireContextPopupCapture" not in rounded_popup_4536 or \
       "SetCapture(hwnd)" not in popup_proc_4536 or "WM_CAPTURECHANGED" not in popup_proc_4536:
        failures.append("rounded popup is not resilient to transient focus changes")
    if "rowPlacements" not in layout_toolbar_4536 or "centeredLeft" not in layout_toolbar_4536 or \
       "place(autoOptimizeButton_, x, rowY, optimizeWidth, buttonSize)" not in layout_toolbar_4536 or \
       "optimizeStrengthGap" in layout_toolbar_4536:
        failures.append("toolbar does not center live controls without a retired strength slot")
    gui_stress_4536 = (ROOT / "tools" / "test_gui_stress.py").read_text(encoding="utf-8")
    if 'class_name.value == "QiewerWindow"' not in gui_stress_4536:
        failures.append("GUI tests can confuse tooltip windows with the Qiewer main window")
    if "wchar_t pathBuffer[32768]" in diagnostics_cpp:
        failures.append("4.5.36 crash diagnostics still allocates a 64 KiB long-path buffer on stack")
    cmake_4536 = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
    if "QIEWER_SOURCE_FINGERPRINT" not in cmake_4536 or "QIEWER_SOURCE_FINGERPRINT" not in diagnostics_cpp:
        failures.append("4.5.36 crash diagnostics is missing the deterministic source fingerprint")
    for worker_signature in (
        "void StartChromaPreviewWorker(",
        "void StartCompareLoadWorker(",
        "void StartMonitorColorRefreshWorker(",
    ):
        worker_body = extract_function(main_cpp, worker_signature)
        if "fasticc::PrepareCurrentThreadCrashDiagnostics();" not in worker_body:
            failures.append(
                f"background image worker is missing crash-diagnostic stack preparation: {worker_signature}")
    # Guard helpers accidentally removed while replacing the old whole-file ICC fallback.
    for token in ("bool ExtractLargestEmbeddedJpeg(", "bool DecodePackBitsRow(", "bool ReadPsdDimensions("):
        if token not in main_cpp:
            failures.append(f"4.5.36 ICC refactor accidentally removed required PSD/RAW helper: {token}")
    preflight_4535 = (ROOT / "tools" / "check_qiewer_instance_preflight.py").read_text(encoding="utf-8")
    if "TerminateProcess" in preflight_4535 or "PROCESS_TERMINATE" in preflight_4535:
        failures.append("build preflight must never terminate unrelated Qiewer processes")
    if "return 23" not in preflight_4535 or "find_qiewer_processes()" not in preflight_4535:
        failures.append("build preflight must refuse running instances with a non-zero exit code")
    create_undo_4535 = extract_function(main_cpp, "std::wstring CreateUndoBackup(")
    file_commit_4535 = (ROOT / "src" / "file_commit_transaction.cpp").read_text(encoding="utf-8")
    if "FileCommitTransaction::CreateUndoCheckpoint" not in create_undo_4535:
        failures.append("Undo backup bridge bypasses FileCommitTransaction")
    checkpoint_4535 = extract_function(
        file_commit_4535, "FileCommitBackupResult FileCommitTransaction::CreateUndoCheckpoint(")
    if "CreateHardLinkW" in file_commit_4535:
        failures.append("Undo checkpoints must be independent copies, not writable aliases of the source")
    copy_checkpoint = "CopyFileW(source.c_str(), sibling.c_str(), TRUE)" in file_commit_4535
    handle_checkpoint = (
        "CopyHandleToNewSibling(" in checkpoint_4535 and
        "sourceHandle.value, identity, ready" in checkpoint_4535)
    if not (copy_checkpoint or handle_checkpoint):
        failures.append("Undo checkpoint must publish an independent copy")
    copy_guards = all(token in file_commit_4535 for token in (
        "SameFileIdentityIgnoringChangeTime", "QueryQuickFingerprint"))
    handle_guards = all(token in checkpoint_4535 for token in (
        "SameStableFileObject(copyIdentity, identity)",
        "SameFileIdentity(identity, sourceAfter)",
        "DeleteOwnedFile(ready, copyIdentity)"))
    if not (copy_guards or handle_guards):
        failures.append("Undo checkpoint transition identity guards are missing")
    if "sourceIdentityAfterBackup" not in create_undo_4535:
        failures.append("Undo backup bridge no longer returns the post-checkpoint source identity")
    if "SetFileAttributesW(sibling.c_str()" in file_commit_4535:
        failures.append("Undo hard-link checkpoint can still alter attributes on the user's original file")
    if 'L".qiewer_undo"' not in file_commit_4535 or "is_directory(siblingRoot" not in file_commit_4535:
        failures.append("Undo hard-link container is not isolated in a validated sibling directory")
    if "DeleteFileW(sibling.c_str())" in file_commit_4535 or "sequence.fetch_add" not in file_commit_4535:
        failures.append("Undo checkpoint naming can collide and delete an older hard-link backup")
    pdf_fallback_4535 = (SRC / "pdf_document_worker_proxy.cpp").read_text(encoding="utf-8")
    for token in ("fallbackCv.wait_for(lock, std::chrono::milliseconds(10))", "fallbackOpeningThread",
                  "lock.unlock();", "PdfDocumentSessionInProcess::Open(path, error, probe)",
                  "fallbackCv.notify_all()"):
        if token not in pdf_fallback_4535:
            failures.append(f"PDF fallback must initialize outside the state mutex: {token}")
    deleted_undo_4535 = extract_function(main_cpp, "bool UndoLastDeletedAsset()")
    restore_members_4535 = extract_function(main_cpp, "static void RestoreDeletedAssetUndoMembers(")
    restore_execution_4535 = deleted_undo_4535
    if "RestoreDeletedAssetUndoMembers(*result, cancelled)" in deleted_undo_4535:
        restore_execution_4535 += restore_members_4535
    if ("CreateHardLinkW(" in restore_execution_4535 or
        "DeleteFileW(path.c_str())" in restore_execution_4535 or
        "FileCommitTransaction::RestoreCheckpointNew(" not in restore_execution_4535):
        failures.append("deleted-asset Undo must use independent staged restore without path-only rollback")
    if "FileCommitTransaction::DeleteOwnedFile(" not in extract_function(main_cpp, "void UndoLastEdit()"):
        failures.append("ordinary disk Undo replacement cleanup is not identity-bound")
    attach_undo_4535 = extract_function(main_cpp, "void AttachBackupToLatestUndo(")
    if "committedIdentity = QueryFileIdentity(original)" not in attach_undo_4535:
        failures.append("4.5.36 rotation/direct-save disk Undo lacks external-file modification guard")
    undo_last_4535 = extract_function(main_cpp, "void UndoLastEdit(")
    if "QueryFileQuickFingerprint" not in main_cpp or "hasCommittedFingerprint" not in undo_last_4535:
        failures.append("4.5.36 disk Undo cannot detect same-size/same-mtime external rewrites")
    queue_scan_4536 = extract_function(main_cpp, "void QueueFolderScan(")
    handle_scan_4536 = extract_function(main_cpp, "void HandleFolderScanReady(")
    if "refreshCacheBaselines" not in queue_scan_4536 or \
            "refreshChangedCachePaths" not in handle_scan_4536 or \
            ("visibleChangedOnDisk = true" not in handle_scan_4536 and \
             "visibleChangedOnDisk = refresh" not in handle_scan_4536):
        failures.append("folder rescan does not preserve warm caches while validating same-size/same-mtime rewrites")
    for runtime_field in ("sequenceBufferSeconds", "maximumCacheMegabytes", "rawCacheMegabytes",
                          "rawBackgroundTimeoutMs", "rawForegroundTimeoutMs", "undoSteps",
                          "preserveFileTimesOnRotate", "preserveExif", "preserveIcc", "savePreviewBesideSource"):
        if runtime_field in settings_h:
            failures.append(f"4.5.34 runtime-only tuning still lives in AppSettings: {runtime_field}")
    for token in ("kSequenceBufferSeconds", "kMaximumCacheMegabytes", "kRawPrefetchAhead",
                  "kSequenceRasterPrefetchWorkerCount", "kRawCacheMegabytes",
                  "kRawBackgroundTimeoutMs", "kRawForegroundTimeoutMs", "kUndoSteps"):
        if token not in runtime_tuning_4534:
            failures.append(f"4.5.34 runtime_tuning missing: {token}")
    # 4.5.34 user-flow regressions found in real Windows use.
    if "std::array<char, 1024 * 1024>" in main_cpp or "std::array<char, 4 * 1024 * 1024>" in main_cpp:
        failures.append("4.5.34 large worker buffer returned to the Windows thread stack")
    if "wchar_t buffer[32768]" in main_cpp or "wchar_t folder[32768]" in (SRC / "editor_integration.cpp").read_text(encoding="utf-8"):
        failures.append("4.5.34 avoidable 64 KiB Windows path buffer returned to the thread stack")
    copy_range_4534 = extract_function(main_cpp, "static bool CopyFileRange(")
    if "std::vector<char> buffer" not in copy_range_4534 or "buffer.resize(1024u * 1024u)" not in copy_range_4534:
        failures.append("4.5.34 PNG worker copy buffer is not heap-backed")
    if "SequenceAvailableFramesAhead() == 0u" not in extract_function(main_cpp, "void RefreshSequencePlaybackMode()"):
        failures.append("4.5.34 disabling sequence loop at the last frame can re-enter fake buffering")
    prefetch_start_4534 = extract_function(main_cpp, "void StartPrefetchWorker()")
    for token in ("kSequenceRasterPrefetchWorkerCount", "burstOnlyRasterWorker",
                  "item.sequenceProxy", "item.parallelThumbnail"):
        if token not in prefetch_start_4534:
            failures.append(f"prefetch burst-lane regression: {token}")
    if "kSyncDimensions" not in custom_ui_4534 or "BS_PUSHLIKE" not in custom_ui_4534:
        failures.append("custom size explicit-sync/unit button interaction regression")
    if "保存为副本" not in main_cpp or "默认覆盖，下次不再出现提醒" not in main_cpp:
        failures.append("4.5.34 save copy/overwrite prompt is missing")
    draw_info_4534 = extract_function(main_cpp, "void DrawCurrentImageInfo(")
    if "GetClientRect(hwnd_, &viewport)" not in draw_info_4534:
        failures.append("normal file info is not anchored to the window client bottom-right")
    for token in ("compactText =", "expandedText =", "FormatModifiedTimeWithUnknown(",
                  "FormatFileSizeWithUnknown(fileBytes, fileSizeKnown)"):
        if token not in draw_info_4534:
            failures.append(f"normal file info lost its compact/expanded field: {token}")
    for token in ("DisplayRasterCompanionFormatName(path)", "FormatAspectRatio(width, height)", 'L" — "'):
        if token not in draw_info_4534:
            failures.append(f"normal metadata lane lost requested resolution-ratio-format-size field: {token}")
    if 'L" · "' in draw_info_4534 or "正在加载" in draw_info_4534:
        failures.append("normal metadata lane uses retired separator/loading status")
    if 'L" · 预览"' in draw_info_4534:
        failures.append("normal file info still changes shape for display proxies")
    compare_info_4537 = extract_function(main_cpp, "void DrawComparePaneInfo(")
    if 'L" · 预览"' in compare_info_4537:
        failures.append("compare file info still exposes the transient preview label")
    paint_4537 = extract_function(main_cpp, "void Paint()")
    if "autoOptimizeBitmap_" in paint_4537 or "else if (bitmap_)" not in paint_4537:
        failures.append("normal paint path still depends on retired Auto Optimize bitmap state")
    for token in ("StartWebpPhotoshopConversion", "GUID_ContainerFormatJpeg",
                  "kMessageExternalEditPrepared", "IsPhotoshopExecutable"):
        if token not in main_cpp:
            failures.append(f"WebP Photoshop JPEG preparation is incomplete: {token}")
    if "DWRITE_WORD_WRAPPING_NO_WRAP" not in extract_function(main_cpp, "void DrawComparePaneInfo("):
        failures.append("4.5.34 compression compare source label can wrap again")

    # 4.5.37 startup/security regressions. These are intentionally structural so
    # a future refactor cannot silently move expensive work back in front of the
    # first visible frame.
    initialize_4537 = extract_function(main_cpp, "HRESULT Initialize(HINSTANCE instance)")
    run_4537 = extract_function(main_cpp, "int Run(const std::wstring& initialPath)")
    for forbidden in ("StartFolderScanWorker()", "StartLoadWorkers()",
                      "StartUpgradeWorker()", "StartPrefetchWorker()",
                      "CreateToolbarTooltips()", "QueryMonitorProfilePath(hwnd_)"):
        if forbidden in initialize_4537:
            failures.append(f"4.5.37 startup regression: Initialize performs deferred work: {forbidden}")
    for token in ("RedrawWindow", "QueueDeferredStartupInitialization"):
        if token not in run_4537:
            failures.append(f"startup first-frame/deferred init missing: {token}")
    if run_4537.find("StartInitialPathResolve(initialPath)") > run_4537.find("ShowWindow(hwnd_, SW_SHOWMAXIMIZED)"):
        failures.append("startup path resolution no longer overlaps window presentation")
    if "SettingsPersistenceStore::Load()" not in settings_registration or "ReadProfileDocument" not in settings_registration:
        failures.append("4.5.37 settings startup path/bulk INI optimization missing")
    if "ProtectSecretForStorage" not in settings_registration or 'L"DPAPI:"' not in settings_registration:
        failures.append("4.5.37 OCR SecretKey is not DPAPI protected")
    diagnostics_4537 = (SRC / "diagnostics.cpp").read_text(encoding="utf-8")
    install_diag_4537 = extract_function(diagnostics_4537, "void InstallCrashDiagnostics()")
    if "ResolveLogFolder" in install_diag_4537 or 'AppendDiagnosticLog(L"START"' in install_diag_4537:
        failures.append("4.5.37 diagnostics still performs disk I/O on process entry")
    if 'LoadLibraryW(L"dbghelp.dll")' not in diagnostics_4537:
        failures.append("4.5.37 dbghelp is no longer crash-path lazy loaded")
    if "/DELAYLOAD:winhttp.dll" not in cmake or "/DELAYLOAD:bcrypt.dll" not in cmake or "/DELAYLOAD:crypt32.dll" not in cmake:
        failures.append("4.5.37 optional network/crypto DLLs are not delay-loaded")
    resolve_log_4537 = extract_function(diagnostics_4537, "std::wstring ResolveLogFolder()")
    if "gLogFolderLock" not in diagnostics_4537 or "TryAcquireSRWLock" not in resolve_log_4537:
        failures.append("4.5.37 lazy diagnostics path cache is not thread-safe/nonblocking")
    winmain_4537 = extract_function(main_cpp, "int WINAPI wWinMain(")
    if not winmain_4537 or winmain_4537.find("InstallCrashDiagnostics();") > winmain_4537.find("CommandLineToArgvW"):
        failures.append("4.5.37 crash diagnostics no longer covers helper process dispatch")
    folder_scan_worker_4537 = extract_function(main_cpp, "void StartFolderScanWorker()")
    if "THREAD_MODE_BACKGROUND_BEGIN" not in folder_scan_worker_4537 or "THREAD_MODE_BACKGROUND_END" not in folder_scan_worker_4537:
        failures.append("4.5.37 folder scan no longer uses Windows background resource mode")
    create_toolbar_4537 = extract_function(main_cpp, "void CreateToolbarButtons()")
    if "LayoutToolbarButtons()" in create_toolbar_4537:
        failures.append("4.5.37 hidden startup toolbar performs redundant pre-ShowWindow layout")
    load_ini_4537 = extract_function(settings_registration, "SettingsIniDocument ReadProfileDocument(")
    unquote_ini_4537 = extract_function(settings_registration, "std::wstring Unquote(")
    if "Unquote(" not in load_ini_4537 or "value.front()" not in unquote_ini_4537 or "value.back()" not in unquote_ini_4537:
        failures.append("4.5.37 bulk INI reader no longer preserves quoted-value compatibility")
    if "StopSettingsEditorDetection(*state, false, true)" in settings_registration:
        failures.append("4.5.37 settings close/save can block waiting for editor auto-detection")
    if 'AppendDiagnosticLogVerbose(L"NAV"' not in main_cpp or "VerboseDiagnosticsEnabled()" not in main_cpp:
        failures.append("4.5.37 high-frequency navigation logging is not zero-work verbose-gated")
    get_cached_4537 = extract_function(main_cpp, "std::shared_ptr<DecodedImage> GetCachedImage(")
    display_loaded_4537 = extract_function(main_cpp, "void DisplayLoadedImage(")
    select_gpu_4537 = extract_function(main_cpp, "bool SelectNormalGpuBitmap(")
    cache_gpu_4537 = extract_function(main_cpp, "bool CacheNormalGpuBitmap(")
    if ("FileIdentityRecord* identityOut" not in get_cached_4537 or
            "const FileIdentityRecord* knownIdentity" not in display_loaded_4537 or
            "const FileIdentityRecord* knownIdentity" not in select_gpu_4537 or
            "const FileIdentityRecord* knownIdentity" not in cache_gpu_4537 or
            "recentIdentityChecks_" in main_cpp):
        failures.append("4.5.37 cache identity deduplication is not exact per-navigation reuse")
    if ("QueryFileIdentity(" in get_cached_4537 or
            "NormalizeFallbackPath(" in get_cached_4537 or
            "CachedFolderIdentity(path)" not in get_cached_4537):
        failures.append("Stage 4 D2 cache-hit path performs synchronous identity/path filesystem work")
    if ("LookupInteractiveDisplayProxy(cacheKey, currentIdentity)" not in get_cached_4537 or
            "LookupCpuImage(cacheKey, currentIdentity" not in get_cached_4537):
        failures.append("Stage 4 D2 cache-hit path does not reuse one navigation identity snapshot")
    if "sequenceCandidates" not in file_scan_header or "sequenceSession_.CandidateFlags()" not in main_cpp:
        failures.append("4.5.37 sequence availability is not pre-indexed off the UI thread")
    startup_matrix_4537 = (ROOT / "tools" / "test_startup_matrix.py").read_text(encoding="utf-8")
    for token in ("window_found_ms", "initial_image_ms", "forward_ms",
                  "QIEWER_STARTUP_MAX_WINDOW_MS", "QIEWER_STARTUP_MAX_INITIAL_IMAGE_MS"):
        if token not in startup_matrix_4537:
            failures.append(f"4.5.37 startup performance regression test missing: {token}")
    if ("kMessageQueryStartupInitialImage" not in main_cpp or
            "case kMessageQueryStartupInitialImage:" not in main_cpp):
        failures.append("4.5.37 startup initial-image readiness is not externally measurable")

    build_release_4537 = read_text_if_present(ROOT / "build_release.bat")
    preflight_4537 = read_text_if_present(ROOT / "tools" / "check_qiewer_instance_preflight.py")
    require_tokens("release single-instance preflight", build_release_4537 + preflight_4537, (
        "check_qiewer_instance_preflight.py",
        "QueryFullProcessImageNameW",
        "find_qiewer_processes()",
        "preflight never terminates user processes",
        "return 23",
    ), failures)
    if "TerminateProcess" in preflight_4537 or "PROCESS_TERMINATE" in preflight_4537:
        failures.append("build preflight must never terminate unrelated Qiewer processes")
    require_tokens("release Python-gate exit propagation", build_release_4537, (
        "GUI_STRESS_ERROR=%ERRORLEVEL%",
        "ZOOM_STRESS_ERROR=%ERRORLEVEL%",
        "PNG_WORKER_ERROR=%ERRORLEVEL%",
        "goto :failed",
    ), failures)
    if build_release_4537.count("check_qiewer_instance_preflight.py") < 4:
        failures.append("4.5.37 release validation does not re-check Qiewer process contamination before loader/GUI tests")
    png_corpus_4537 = read_text_if_present(ROOT / "tools" / "test_png_corpus.py")
    if '"root_photo_source"' in png_corpus_4537 or "caBX" in png_corpus_4537:
        failures.append("4.5.37 PNG corpus still rejects the normal root_photo_source.png using the obsolete caBX expectation")
    png_edit_save_4537 = read_text_if_present(ROOT / "tools" / "test_png_edit_save.py")
    require_tokens("PNG edit/save setting contract", png_edit_save_4537, (
        "SettingsSnapshot",
        "set_overwrite(False)",
        "set_overwrite(True)",
        "snapshot.restore()",
        "default PNG copy-save passed",
        "explicit PNG overwrite passed",
    ), failures)

    product_policy_4534 = (SRC / "product_policy.h").read_text(encoding="utf-8")
    for token in ("kPreserveFileTimesOnRotate", "kPreserveExif", "kPreserveIcc", "kSavePreviewBesideSource"):
        if token not in product_policy_4534 or f"fasticc::policy::{token}" not in main_cpp:
            failures.append(f"4.5.34 fixed product save policy missing: {token}")

    # Ctrl+Y display-only OKLCH monochrome preview regression guard.
    oklch_cpp = read_text_if_present(SRC / "oklch_preview.cpp")
    oklch_h = read_text_if_present(SRC / "oklch_preview.h")
    cmake_bw = read_text_if_present(ROOT / "CMakeLists.txt")
    require_tokens("OKLCH black/white preview implementation", oklch_cpp, (
        "ConvertPremultipliedBgraToOklchGray",
        "0.4122214708f",
        "0.2104542553f",
        "lightness * lightness * lightness",
    ), failures)
    require_tokens("OKLCH black/white preview interface", oklch_h, (
        "ConvertPremultipliedBgraToOklchGray",
        "premultiplied BGRA8",
    ), failures)
    require_tokens("Ctrl+Y black/white preview wiring", main_cpp, (
        "ToggleBlackWhitePreview()",
        "if (control && key == 'Y')",
        "blackWhitePreview_",
        "BuildBlackWhitePreviewPixels",
        "黑白预览：开",
        "黑白预览：关",
    ), failures)
    if "if (control && key == 'Y') { RedoLastEdit(); return; }" in main_cpp:
        failures.append("Ctrl+Y is still bound to edit redo instead of black/white preview")
    if cmake_bw.count("src/oklch_preview.cpp") < 2:
        failures.append("OKLCH preview source is not linked into both Qiewer and QiewerCoreTests")

    if failures:
        print("VALIDATION FAILED")
        for failure in failures:
            print(f"- {failure}")
        return 1
    print("VALIDATION PASSED")
    print(f"- checked {len(source_paths)} source files")
    print("- 4.5 proxy/recipe/background-save integration tokens are present")
    print("- association extension count and AppSettings fields are consistent")
    print("- CMake application and core-test targets are present")
    print("- delimiters/comments/strings are balanced")
    return 0

# Installer shell-extension upgrade regression guard (4.5.76 cumulative fix).
def _validate_shell_installer_upgrade_contract():
    root = Path(__file__).resolve().parents[1]
    installer = (root / "installer" / "Qiewer.iss").read_text(encoding="utf-8-sig")
    main = (root / "src" / "main.cpp").read_text(encoding="utf-8-sig")
    thumb = (root / "src" / "thumbnail_registration.cpp").read_text(encoding="utf-8-sig")
    integrated = (root / "installer" / "qiewer-cmyk-thumbnail.ps1").read_text(encoding="utf-8-sig")
    default_associations = (root / "installer" / "qiewer-associations.ps1").read_text(encoding="utf-8-sig")
    user_cleanup = (root / "installer" / "qiewer-shell-user-cleanup.ps1").read_text(encoding="utf-8-sig")
    associations = (root / "src" / "file_associations.cpp").read_text(encoding="utf-8-sig")
    assert 'GetMD5OfFile(PackageStageDir + "\\QiewerThumbnail.dll")' in installer
    assert 'GetMD5OfFile("..\\dist\\QiewerThumbnail.dll")' not in installer
    assert 'DestName: "{#ShellProviderFileName}"' in installer
    package_stage_line = next(line for line in installer.splitlines() if 'Source: "{#PackageStageDir}\\QiewerThumbnail.dll"' in line)
    assert 'restartreplace' not in package_stage_line
    assert 'ShellProviderPath' in installer and 'ShellProviderPath' in thumb
    assert 'RasterThumbnailProviderPath' in installer and 'RasterThumbnailProviderPath' in thumb
    assert "RunQiewerThumbnailCommand('--thumbnail-takeover-all --no-shell-refresh'" in installer
    assert '--thumbnail-takeover-all' in main
    assert 'Source: "qiewer-associations.ps1"' in installer
    assert 'Source: "..\\third_party\\PS-SFTA\\SFTA.ps1"' in installer
    assert 'ApplySelectedUserChoiceAssociations' in installer
    assert 'RestoreUserChoiceAssociations' in installer
    assert "RunUserChoiceAssociationAction('Apply', Parameters)" in installer
    assert "RunUserChoiceAssociationAction('Restore', '')" in installer
    assert "Set-FTA -ProgId $ProgId -Extension $Extension -NoRefresh" in default_associations
    assert "Association verification failed" in default_associations
    assert "UserChoiceBackup" in default_associations
    assert "StartsWith('Qiewer.'" in default_associations
    assert "Reconcile-ManagedAssociations" in default_associations
    assert "Capture-ReconcileState" in default_associations
    assert "Restore-ReconcileState" in default_associations
    assert "Set-ExactChoice" in default_associations
    assert "for ($index = $changed.Count - 1; $index -ge 0; $index--)" in default_associations
    assert "Restore-ReconcileState $changed[$index]" in default_associations
    assert "Reconcile-UnselectedChoice" in default_associations
    assert "Restore-Choice" in default_associations
    assert 'RestoreAllPreviousAssociations' not in installer
    assert "'Software\\Qiewer\\Capabilities\\FileAssociations', Ext, ProgId" in installer
    assert "'Software\\Classes\\' + Ext + '\\OpenWithProgids'" in installer
    assert "'Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\' + Ext + '\\OpenWithProgids'" in installer
    assert "'Software\\Classes\\' + Ext, '', ProgId" not in installer
    assert "'\\OpenWithList'" not in installer
    assert 'OpenWithList' not in user_cleanup
    assert 'UserChoice' not in user_cleanup
    assert 'SetString, ClassesKey(extension), {}, progId' not in associations
    assert 'DeleteTreeIfPresent, fileExtsRoot + L"\\\\OpenWithList"' not in associations
    assert "$Extensions = @('.gif', '.exr', '.hdr', '.pic', '.tga', '.pxr', '.iff', '.eps', '.svg', '.jpg', '.jpeg', '.jpe', '.jfif', '.tif', '.tiff')" in integrated
    assert "$RetiredExtensions = @()" in integrated
    dll_tail = (root / "thumbnail" / "QiewerThumbnail.cpp").read_text(encoding="utf-8-sig")
    register_start = dll_tail.find('extern "C" HRESULT STDAPICALLTYPE DllRegisterServer()')
    unregister_start = dll_tail.find('extern "C" HRESULT STDAPICALLTYPE DllUnregisterServer()')
    dll_main_start = dll_tail.find('extern "C" BOOL WINAPI DllMain', unregister_start)
    assert 'SHChangeNotify(' not in dll_tail[register_start:unregister_start]
    assert 'SHChangeNotify(' not in dll_tail[unregister_start:dll_main_start]
    assert '--no-shell-refresh' in main
    assert 'qiewer-shell-user-cleanup.ps1' in installer
    assert 'RepairOriginalUserQiewerComShadow' in installer
    assert "Software\\Classes\\CLSID\\{#CompareDropClsid}\\InprocServer32" in installer
    assert 'RestartIfNeededByRun=no' in installer
    assert "Executed := Exec(ExpandConstant('{app}\\Qiewer.exe')," in installer

_validate_shell_installer_upgrade_contract()


if __name__ == "__main__":
    sys.exit(main())
