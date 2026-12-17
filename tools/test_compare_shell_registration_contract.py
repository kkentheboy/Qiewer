from pathlib import Path
import re, sys
from contract_effective_sources import read_effective_installer, read_effective_release

root=Path(__file__).resolve().parents[1]
text=read_effective_installer(root)
lines=[ln for ln in text.splitlines() if r'\shell\QiewerOpen\DropTarget"' in ln and 'Root: HKLM;' in ln]
if not lines:
    print('FAIL: no QiewerOpen DropTarget registry entries')
    sys.exit(1)
bad=[ln for ln in lines if 'ValueName: "Clsid"' not in ln or 'CompareDropClsidInno' not in ln]
if bad:
    print('FAIL: QiewerOpen DropTarget entries must use named Clsid value:')
    print('\n'.join(bad[:10]))
    sys.exit(1)
legacy_static=[ln for ln in text.splitlines()
               if r'\shell\QiewerCompare"' in ln and 'Root: HKLM;' in ln]
if legacy_static:
    print('FAIL: legacy QiewerCompare static verb is still registered')
    sys.exit(1)
if '使用 Qiewer 对比' in text:
    print('FAIL: legacy Compare menu label is still present')
    sys.exit(1)
if 'function VerifyOpenVerbBindings: Boolean;' not in text:
    print('FAIL: installer runtime Open verb verification missing')
    sys.exit(1)
if 'function RemoveLegacyCompareVerbs: Boolean;' not in text:
    print('FAIL: installer upgrade cleanup for legacy Compare verbs is missing')
    sys.exit(1)
open_verbs=set(re.findall(r'SystemFileAssociations\\(\.[A-Za-z0-9]+)\\shell\\QiewerOpen"', text, re.I))
drop_verbs=set(re.findall(r'SystemFileAssociations\\(\.[A-Za-z0-9]+)\\shell\\QiewerOpen\\DropTarget"', text, re.I))
missing=sorted(open_verbs - drop_verbs)
if missing:
    print('FAIL: QiewerOpen formats without unified selection routing: ' + ', '.join(missing))
    sys.exit(1)
provider=(root / 'thumbnail' / 'QiewerThumbnail.cpp').read_text(encoding='utf-8')
transport=(root / 'src' / 'shell_integration' / 'qiewer_shell_selection.cpp').read_text(encoding='utf-8')
implementation=provider + transport
provider_probe=(root / 'tools' / 'thumbnail_provider_probe.cpp').read_text(encoding='utf-8')
if 'HRESULT LaunchQiewerForShellSelection' not in implementation or \
   'ShellSelectionLaunchMode::Open' not in implementation or \
   'else if (paths.size() > 1u)' not in implementation:
    print('FAIL: QiewerOpen DropTarget does not route one file to normal open')
    sys.exit(1)
if 'command += L" --compare-files";' not in implementation:
    print('FAIL: QiewerOpen DropTarget does not route multiple files to Compare')
    sys.exit(1)
if 'bool IsUnifiedOpenShellPathSupported' not in implementation or 'std::array<std::wstring_view, 64>' not in implementation:
    print('FAIL: QiewerOpen DropTarget does not recognize every registered QiewerOpen format')
    sys.exit(1)
if 'ExtractShellSelection(dataObject, paths, 64u, true)' not in implementation or \
   'filterUnsupportedPaths && !IsUnifiedOpenShellPathSupported(path)' not in implementation:
    print('FAIL: QiewerOpen selection guard no longer preserves its 64-file supported-format behavior')
    sys.exit(1)

# The installer command rows are the participation authority; verify that the
# derived DropTarget metadata stays aligned without freezing a second whitelist.
conversion_exts = set(re.findall(
    r'SystemFileAssociations\\(\.[A-Za-z0-9]+)\\shell\\QiewerQuickCompress\\command"[^\n]*--quick-compress',
    text, re.I))
conversion_verbs = set(re.findall(
    r'SystemFileAssociations\\(\.[A-Za-z0-9]+)\\shell\\QiewerQuickCompress"', text, re.I))
if not conversion_exts or conversion_verbs != conversion_exts:
    print('FAIL: format-conversion verbs and command rows differ: ' +
          ', '.join(sorted(conversion_verbs)))
    sys.exit(1)
conversion_drop_lines = [ln for ln in text.splitlines()
                         if r'\shell\QiewerQuickCompress\DropTarget"' in ln and 'Root: HKLM;' in ln]
if len(conversion_drop_lines) != len(conversion_exts):
    print('FAIL: every format-conversion verb must have one DropTarget registration')
    sys.exit(1)
bad_conversion_drop = [ln for ln in conversion_drop_lines
                       if 'ValueName: "Clsid"' not in ln or
                       'FormatConversionDropClsidInno' not in ln]
if bad_conversion_drop:
    print('FAIL: format-conversion DropTarget entries must use the new named Clsid value:')
    print('\n'.join(bad_conversion_drop[:10]))
    sys.exit(1)
for ext in conversion_exts:
    prefix = f'SystemFileAssociations\\{ext}\\shell\\QiewerQuickCompress'
    ext_lines = [ln for ln in text.splitlines() if prefix in ln and 'Root: HKLM;' in ln]
    if not any('ValueName: ""; ValueData: "使用 Qiewer 格式转换"' in ln for ln in ext_lines):
        print(f'FAIL: {ext} does not use the unified format-conversion label')
        sys.exit(1)
    if not any('ValueName: "MultiSelectModel"; ValueData: "Player"' in ln for ln in ext_lines):
        print(f'FAIL: {ext} is missing MultiSelectModel=Player')
        sys.exit(1)
    if not any(r'\command"' in ln and '--quick-compress' in ln and '"%1"' in ln for ln in ext_lines):
        print(f'FAIL: {ext} lost the single-file --quick-compress command fallback')
        sys.exit(1)

# PSD/PSB/AI/RAW export rows are derived from the installer and cross-checked
# against the single RAW catalogue authority in format_catalogue.h.
catalogue_text = (
    root / 'external' / 'QiewerAdvancedPreview' / 'preview' / 'include' / 'qiewer_preview' / 'format_catalogue.h'
).read_text(encoding='utf-8')
catalogue_raw_exts = set(re.findall(r'\{L"(\.[a-z0-9]+)"[^\n]*FormatFeature::Raw', catalogue_text))
if len(catalogue_raw_exts) < 20:
    print('FAIL: could not parse FormatFeature::Raw extensions from format_catalogue.h')
    sys.exit(1)
expected_export_exts = {'.psd', '.psb', '.ai'} | catalogue_raw_exts
export_exts = set(re.findall(
    r'SystemFileAssociations\\(\.[A-Za-z0-9]+)\\shell\\QiewerExportImage\\command"[^\n]*--export-image',
    text, re.I))
export_verbs = set(re.findall(
    r'SystemFileAssociations\\(\.[A-Za-z0-9]+)\\shell\\QiewerExportImage"',
    text, re.I))
if export_exts != export_verbs or export_exts != expected_export_exts:
    print('FAIL: QiewerExportImage verbs/commands must match {.psd, .psb, .ai} | FormatFeature::Raw. '
          'Missing=' + ', '.join(sorted(expected_export_exts - export_exts)) +
          '; Extra=' + ', '.join(sorted(export_exts - expected_export_exts)))
    sys.exit(1)
for ext in sorted(export_exts):
    if ext in ('.psd', '.psb'):
        shell_prefix = f'SystemFileAssociations\\{ext}\\shell"'
        order_lines = [ln for ln in text.splitlines() if shell_prefix in ln and 'Root: HKLM;' in ln]
        if not any('ValueName: ""; ValueData: "open,edit,QiewerOpen,QiewerExportImage"' in ln for ln in order_lines):
            print(f'FAIL: {ext} Open and image export must be adjacent after canonical verbs')
            sys.exit(1)
    for verb in ('QiewerOpen', 'QiewerExportImage'):
        prefix = f'SystemFileAssociations\\{ext}\\shell\\{verb}"'
        if any(prefix in ln and 'ValueName: "Position"' in ln for ln in text.splitlines()):
            print(f'FAIL: {ext} must not detach {verb} to the top/bottom of the menu')
            sys.exit(1)
    prefix = f'SystemFileAssociations\\{ext}\\shell\\QiewerExportImage'
    ext_lines = [ln for ln in text.splitlines() if prefix in ln and 'Root: HKLM;' in ln]
    if not any('ValueName: ""; ValueData: "导出图片"' in ln for ln in ext_lines):
        print(f'FAIL: {ext} does not use the unified Export Image label')
        sys.exit(1)
    if not any('ValueName: "MultiSelectModel"; ValueData: "Player"' in ln for ln in ext_lines):
        print(f'FAIL: {ext} is missing MultiSelectModel=Player')
        sys.exit(1)
    if not any(r'\DropTarget"' in ln and 'ValueName: "Clsid"' in ln and
               'ExportImageDropClsidInno' in ln for ln in ext_lines):
        print(f'FAIL: {ext} is missing the explicit ExportImage DropTarget')
        sys.exit(1)
    if not any('ValueName: "Icon"; ValueData: "{app}\\{#MyAppExeName},0"' in ln
               for ln in ext_lines):
        print(f'FAIL: {ext} is missing the Qiewer executable icon')
        sys.exit(1)
    if not any(r'\command"' in ln and '--export-image' in ln and '"%1"' in ln
               for ln in ext_lines):
        print(f'FAIL: {ext} lost the single-file --export-image command')
        sys.exit(1)
verified_exports = set(re.findall(
    r"VerifyImageConversionVerbBinding\('(\.[a-z0-9]+)', 'QiewerExportImage'\)", text))
if verified_exports != export_exts:
    print('FAIL: installer runtime verification is out of sync with export verb participation')
    sys.exit(1)
if '使用 Qiewer 快速压缩' in text:
    print('FAIL: old Quick Compress menu label is still present')
    sys.exit(1)
for needle in (
    'kFormatConversionDropClsid',
    'kExportImageDropClsid',
    'kFormatConversionDropClassKey',
    'kExportImageDropClassKey',
    'QiewerFormatConversionDropTarget',
    'ShellSelectionLaunchMode::QuickCompression',
    'ShellSelectionLaunchMode::ExportImage',
    'ExtractShellSelection(dataObject, paths, 0u, false)',
    'command.size() >= kMaxCreateProcessCommand',
    'HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW)',
    'NotifyShellSelectionError',
    'QiewerComClass::FormatConversionDropTarget',
    'QiewerComClass::ExportImageDropTarget',
    'Qiewer Format Conversion Drop Target',
    'Qiewer Export Image Drop Target',
    'QiewerFormatConversionDropVersion',
    'QiewerExportImageDropVersion',
):
    if needle not in implementation:
        print(f'FAIL: conversion/export DropTarget implementation is missing {needle!r}')
        sys.exit(1)
if 'L" --quick-compress"' not in implementation:
    print('FAIL: conversion DropTarget implementation is missing the quick-compress transport command')
    sys.exit(1)
if 'L" --export-image"' not in implementation:
    print('FAIL: export DropTarget implementation is missing the export-image transport command')
    sys.exit(1)
for needle in (
    'CreateFormatConversionDropTarget(IDropTarget** target)',
    'CreateExportImageDropTarget(IDropTarget** target)',
    'IID_IDropTarget',
    'RunFormatConversionDropTargetSmoke',
    'target->Drop(nullptr',
):
    if needle not in provider_probe:
        print(f'FAIL: isolated DropTarget host coverage is missing {needle!r}')
        sys.exit(1)
if 'FormatConversionDropClsid' not in text or 'ExportImageDropClsid' not in text:
    print('FAIL: installer has no conversion/export DropTarget CLSID')
    sys.exit(1)
if 'function VerifyFormatConversionDropTargetClass: Boolean;' not in text or \
   'function VerifyFormatConversionVerbBindings: Boolean;' not in text:
    print('FAIL: installer conversion DropTarget verification is missing')
    sys.exit(1)
# Shell feedback is presentation-only and must remain visible even if the
# foreground HWND is too small. The monitor work area is the safe fallback.
prompt = (root / 'src/shell_integration/qiewer_shell_drop_host.cpp').read_text(encoding='utf-8')
assert 'measureArea(clipped)' in prompt and 'else if (!measureArea(area))' in prompt
assert 'bottomSpace - 2 * slideSpace' in prompt
assert 'WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE' in prompt
assert 'WS_EX_TRANSPARENT | WS_EX_LAYERED' in prompt and 'SW_SHOWNOACTIVATE' in prompt
assert 'case WM_NCHITTEST: return HTTRANSPARENT' in prompt
assert 'case WM_MOUSEACTIVATE: return MA_NOACTIVATE' in prompt
prompt_exe = 'QiewerShellDropHost.exe'
if f'Source: "{{#PackageStageDir}}\\{prompt_exe}"' not in text:
    raise AssertionError('installed Shell error prompt must be shipped with the adapter')
close_filter = re.search(r'^CloseApplicationsFilter=(.*)$', text, re.M)
assert close_filter and prompt_exe in close_filter.group(1).split(','), \
    'installer must handle a running prompt through its existing close/lock policy'
release = read_effective_release(root)
assert f'"build\\{prompt_exe}" "dist\\{prompt_exe}"' in release and \
    f'"build\\{prompt_exe}" "%PACKAGE_STAGE%\\{prompt_exe}"' in release, \
    'release must stage the built prompt for standalone and installer packages'
vscode_build = (root / 'tools/vscode_build.bat').read_text(encoding='utf-8-sig')
for package_loop in re.findall(r'for %%F in \((Qiewer\.exe [^\r\n]+)\) do', vscode_build):
    assert prompt_exe in package_loop.split(), \
        'package/dist/conflict handling must include the installed prompt dependency'
cleanup = (root / 'installer' / 'qiewer-shell-user-cleanup.ps1').read_text(encoding='utf-8')
for needle in (
    "Id = '{4B109C7B-E95F-4C82-9405-65EB6DBD64C1}'; Legacy = $false",
    "Id = '{7E3B5D92-4C18-4A65-B3E1-9F42D8C105A3}'; Legacy = $false",
    "'Qiewer Format Conversion Drop Target'",
    "'Qiewer Export Image Drop Target'",
    "'QiewerFormatConversionDropVersion'",
    "'QiewerExportImageDropVersion'",
):
    if needle not in cleanup:
        print(f'FAIL: user shadow cleanup does not cover conversion class field {needle!r}')
        sys.exit(1)
if sys.platform == 'win32':
    from shell_menu_order_probe import verify_shell_menu_order
    menu_cases = []
    for ext in ('.psd', '.psb'):
        def registry_value(suffix):
            pattern = (r'Subkey: "Software\\Classes\\SystemFileAssociations\\' +
                       re.escape(ext) + re.escape(suffix) +
                       r'"; ValueType: string; ValueName: ""; ValueData: "([^"]+)"')
            return re.search(pattern, text).group(1)
        menu_cases.append({'extension': ext, 'order': registry_value(r'\shell'),
                           'open_label': registry_value(r'\shell\QiewerOpen'),
                           'export_label': registry_value(r'\shell\QiewerExportImage')})
    verify_shell_menu_order(root, menu_cases)
else:
    print('NOT_RUN: native Shell menu ordering requires Windows')
print(f'UNIFIED SHELL OPEN + FORMAT CONVERSION CONTRACT PASS '
      f'({len(lines)} open DropTarget entries, {len(conversion_drop_lines)} conversion entries, '
      f'{len(export_exts)} PSD/PSB/AI/RAW export entries)')
