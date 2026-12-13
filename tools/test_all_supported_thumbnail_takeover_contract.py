#!/usr/bin/env python3
import re
import shutil
import subprocess
import sys
from generate_installer_registry_cleanup import derive_plan
from pathlib import Path
from contract_effective_sources import read_effective_installer

ROOT = Path(__file__).resolve().parents[1]
CPP = (ROOT/'src/thumbnail_registration.cpp').read_text(encoding='utf-8-sig')
HDR = (ROOT/'src/thumbnail_registration.h').read_text(encoding='utf-8-sig')
STATE_HDR = (ROOT/'src/thumbnail_handler_state.h').read_text(encoding='utf-8-sig')
STATE_CPP = (ROOT/'src/thumbnail_handler_state.cpp').read_text(encoding='utf-8-sig')
ISS = read_effective_installer(ROOT)
VERS = (ROOT/'src/thumbnail_provider_versions.h').read_text(encoding='utf-8-sig')
CMAKE = (ROOT/'CMakeLists.txt').read_text(encoding='utf-8-sig')
PS1 = (ROOT/'installer/qiewer-cmyk-thumbnail.ps1').read_text(encoding='utf-8-sig')
POLICY = (ROOT/'src/image_format_policy.cpp').read_text(encoding='utf-8-sig')
PROBE = (ROOT/'external/QiewerAdvancedPreview/preview/src/preview_probe.cpp').read_text(encoding='utf-8-sig')

m = re.search(r'kAllSupportedThumbnailExtensions\s*=\s*\{(.*?)\};', CPP, re.S)
assert m, 'complete thumbnail extension table missing'
registered = set(re.findall(r'L"(\.[^"]+)"', m.group(1)))
# Browse policy and PreviewCore now derive their classifications from the same
# catalogue. Keep checking the independent registration table against it.
catalogue = (ROOT/'external/QiewerAdvancedPreview/preview/include/qiewer_preview/format_catalogue.h').read_text(encoding='utf-8-sig')
required = set(re.findall(r'\{L"(\.[A-Za-z0-9]+)",\s*FormatRoute::(?:HostRaster|DeferredPreview2D|Model3D)', catalogue))
assert 'DescribeFormat' in POLICY and 'DescribeFormat' in PROBE
required.add('.pdf')
assert len(required) == 64, sorted(required)
assert registered == required, f'missing={sorted(required-registered)} extra={sorted(registered-required)}'
assert 'std::array<const wchar_t*, 64> kAllSupportedThumbnailExtensions' in CPP
assert 'kRetiredThumbnailExtensions' in CPP and all(x in CPP for x in ('L".pxr"','L".iff"','L".eps"'))
detail = CPP[CPP.index('std::wstring ThumbnailProviderDetailText'): ]
assert 'L"PXR"' not in detail and 'L"IFF"' not in detail and 'L"EPS"' not in detail
assert 'for (const wchar_t* extension : kAllSupportedThumbnailExtensions)' in CPP
assert 'ExpectedHandlerForExtension(extension)' in CPP
assert 'UsesShellThumbnailProvider' in CPP
assert 'allSupportedOwnedCount' in HDR and 'allSupportedBindingCount' in HDR
assert '--thumbnail-takeover-all --no-shell-refresh' in ISS
assert 'TypeOverlay' not in CPP[CPP.index('bool ForceTakeoverPath'):CPP.index('bool RestoreTakeoverPath')]
# The Inno model-thumbnail backup schema is private state, but its container
# can be shared by diagnostics or an interrupted upgrade. Cleanup must remove
# only the three fields written by the installer and retain unknown values and
# subkeys.
model_backup_cleanup = ISS[
    ISS.index('procedure CleanupModelThumbnailBackupKey'):
    ISS.index('procedure RestoreLegacyModelTypeOverlay')
]
for token in ('RegDeleteValue(HKLM, BackupKey, \'Captured\')',
              'RegDeleteValue(HKLM, BackupKey, \'HadPrevious\')',
              'RegDeleteValue(HKLM, BackupKey, \'Previous\')',
              'RegDeleteValue(HKLM, BackupKey, \'PreviousKind\')',
              'RegDeleteValue(HKLM, BackupKey, \'PreviousRaw\')'):
    assert token in model_backup_cleanup, token
assert 'RegDeleteKeyIncludingSubkeys(HKLM, BackupKey)' not in ISS
assert 'RegDeleteKeyIfEmpty' not in ISS
assert 'RunModelThumbnailAction' in ISS
assert "RunModelThumbnailAction('ModelBind'" in ISS
assert "RunModelThumbnailAction('ModelRestore'" in ISS
assert "'ModelBind', 'ModelRestore'" in PS1
# Restoring a Qiewer-owned handler may remove only its default value. A later
# named value or subkey makes the registry key shared, so the empty-key prune
# must leave that content in place.
cleanup = CPP[CPP.index('bool DeleteRegistryDefaultAndPruneEmptyKey'):CPP.index('std::wstring ActualDefaultProgIdForExtension')]
for token in (
    'const std::wstring& expectedOwned',
    'ReadRawValueFromOpenKey(key, nullptr, current)',
    'RegistryValueAsString(current, currentText)',
    '_wcsicmp(currentText.c_str(), expectedOwned.c_str())',
    'RegDeleteValueW(key, nullptr)',
    'ReadRawValueFromOpenKey(key, nullptr, after)',
):
    assert token in cleanup, token
assert 'RegDeleteKeyExW(root, keyPath.c_str()' not in cleanup
assert 'RegQueryInfoKeyW(key' not in cleanup
for protected_scope in (
    'bool RestoreTakeoverPath',
    'bool RemoveGenericImageProgIdThumbnailBindingForCurrentUserIfOwned',
    'bool RemovePerUserQiewerProgIdThumbnailStateIfOwned',
):
    start = CPP.index(protected_scope)
    end = CPP.find('\n}\n', start)
    assert end != -1
    assert 'DeleteRegistryTree(HKEY_CURRENT_USER' not in CPP[start:end], protected_scope
assert 'DeleteRegistryDefaultAndPruneEmptyKey' in CPP[CPP.index('DeleteCurrentHandler'):CPP.index('ReadBackup')]
for token in ('ThumbnailRegistryValue', 'ReadCurrentHandlerValue',
              'WriteCurrentHandlerValue', 'PreviousHandler'):
    assert token in STATE_HDR or token in CPP, token
assert 'IsSameRegistryValue' in STATE_CPP
assert 'RegSetValueExW(key, L"PreviousHandler", 0, previousHandler.type' in CPP

installer_cleanup = PS1[PS1.index('function Remove-QiewerDefaultAndPruneEmptyHandler'):PS1.index('function Ensure-Backup')]
for token in ('GetValueNames()', 'DoNotExpandEnvironmentNames',
              '$key.DeleteValue(\'\', $false)', '$ExpectedOwned',
              'Qiewer-owned handler default could not be removed'):
    assert token in installer_cleanup, token
assert 'Remove-Item -LiteralPath $HandlerPath -Force' not in installer_cleanup
restore_one = PS1[PS1.index('function Restore-OneHandler'):PS1.index('function Restore-Handler')]
assert 'Remove-QiewerDefaultAndPruneEmptyHandler $HandlerPath' in restore_one
assert 'Remove-Item -LiteralPath $HandlerPath -Recurse' not in restore_one
uninstall_generic = PS1[PS1.index('$genericCurrent ='):PS1.index('    Remove-QiewerRasterClassValues $classKey')]
assert 'Remove-QiewerDefaultAndPruneEmptyHandler $GenericImageHandlerPath' in uninstall_generic
assert 'Remove-Item -LiteralPath $GenericImageHandlerPath -Recurse' not in uninstall_generic
assert 'kRasterProvider[] = L"1.27.0"' in VERS
assert 'VERSION "${QIEWER_RASTER_PROVIDER_VERSION}"' in CMAKE
assert '#define CmykThumbnailProviderVersion "1.27.0"' in ISS
assert '#define CmykThumbnailCacheRevision "27"' in ISS
assert "[string]$ProviderVersion = ''" in PS1
assert '[int]$CacheRevision = 0' in PS1

# Execute the production PowerShell restore/class/state helpers against the
# in-memory registry backend. The harness extracts only function definitions,
# so no installer/uninstaller body or host registry provider is touched.
# Derive package cleanup from the production registration table before running
# its in-memory behavior tests. No second format/ProgID list is maintained.
plan_output = ROOT / 'out/pr67-continuation/formal-registry-test-plan.json'
subprocess.run([sys.executable, str(ROOT / 'tools/generate_installer_registry_cleanup.py'),
                '--output', str(plan_output)], check=True, cwd=ROOT)
import json
plan = json.loads(plan_output.read_text(encoding='utf-8'))
owned = {(row.get('Root', 'HKLM'), row['Subkey'], row['ValueName'], row['ValueData'])
         for group in plan['Groups'] for row in group['Values']}
for prog_id in ('PSD', 'AI', 'PDF', 'HDR', 'EXR', 'PIC'):
    path = r'Software\Classes\Qiewer.' + prog_id + r'\ShellEx\{E357FCCD-A995-4576-B01F-234630154E96}'
    for hive in ('HKLM', 'HKCU'):
        assert any(root == hive and subkey == path and name == '' for root, subkey, name, data in owned), (hive, path)
for hive in ('HKLM', 'HKCU'):
    assert (hive, r'Software\Classes\Applications\Qiewer.exe\SupportedTypes', '.jpg', '') in owned
    assert (hive, r'Software\Classes\.jpg\OpenWithProgids', 'Qiewer.Image', '') in owned
assert ('HKCU', r'Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts\.jpg\OpenWithProgids', 'Qiewer.Image', '') in owned
assert ('HKCU', r'Software\Classes\Local Settings\Software\Microsoft\Windows\Shell\MuiCache',
        r'{app}\Qiewer.exe.FriendlyAppName', 'Qiewer') in owned
# A future dynamic write must be explicitly classified rather than omitted.
raw_iss = (ROOT / 'installer/Qiewer_core.iss').read_text(encoding='utf-8-sig')
version_source = (ROOT / 'version.iss').read_text(encoding='utf-8-sig')
try:
    derive_plan(raw_iss + "\nRegWriteStringValue(HKCU, 'Software\\Unexpected', '', 'Qiewer');\n", version_source)
except ValueError as error:
    assert 'Unclassified dynamic registry write' in str(error), error
else:
    raise AssertionError('unclassified dynamic registry write silently accepted')
# A non-string write inside a known procedure is not silently covered.
unsupported = raw_iss.replace('procedure RegisterCapability(const Ext: String; const ProgId: String);\nbegin',
    "procedure RegisterCapability(const Ext: String; const ProgId: String);\nbegin\n  RegWriteDWordValue(HKCU, 'Software\\Unexpected', 'Flag', 1);", 1)
assert unsupported != raw_iss
try:
    derive_plan(unsupported, version_source)
except ValueError as error:
    assert 'Unparsed dynamic registry writes' in str(error), error
else:
    raise AssertionError('unsupported dynamic registry type silently accepted')
registry_table = ISS.split('[Registry]', 1)[1].split('[Code]', 1)[0]
assert 'uninsdeletekey' not in registry_table
assert 'uninsdeletevalue' not in registry_table
assert 'CleanupFormalRegistryValues' in ISS
for build_entry in ('build_release_core.bat', 'tools/vscode_build.bat'):
    build_text = (ROOT / build_entry).read_text(encoding='utf-8-sig')
    assert build_text.index('generate_installer_registry_cleanup.py') < build_text.index('"%ISCC_EXE%" /Q')
fake_behavior = ROOT / 'tools/tests/test_shell_restore_behavior.ps1'
power_shell = shutil.which('pwsh') or shutil.which('powershell')
assert power_shell, 'PowerShell is required for the fake-registry Shell behavior test'
behavior = subprocess.run(
    [power_shell, '-NoProfile', '-NonInteractive', '-File', str(fake_behavior)],
    cwd=ROOT,
    capture_output=True,
    text=True,
)
assert behavior.returncode == 0, (
    'fake-registry Shell behavior test failed:\n' + behavior.stdout + behavior.stderr)
assert 'SHELL RESTORE BEHAVIOR PASS' in behavior.stdout

print('PASS: exact 64-format Qiewer browse set owns thumbnail routes; retired formats restore only; overlay stays independent')
