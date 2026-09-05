from pathlib import Path
from contract_effective_sources import read_effective_installer

ROOT = Path(__file__).resolve().parents[1]
CPP = (ROOT / "src/thumbnail_registration.cpp").read_text(encoding="utf-8-sig")
HDR = (ROOT / "src/thumbnail_registration.h").read_text(encoding="utf-8-sig")
MAIN = (ROOT / "src/main.cpp").read_text(encoding="utf-8-sig")
ISS = read_effective_installer(ROOT)
AGENTS = (ROOT / "AGENTS.md").read_text(encoding="utf-8-sig")

# PSD/PSB/AI always preserve Explorer's actual default-program logo. Their
# migration restores only an empty TypeOverlay that is still proven to be
# Qiewer-owned by the captured backup marker.
assert 'SuppressShellTypeOverlay' in CPP
assert 'MustPreserveWindowsProgramOverlay' in CPP
for extension in ('.psd', '.psb', '.ai'):
    assert f'L"{extension}"' in CPP
preserve_branch = CPP.index('if (MustPreserveWindowsProgramOverlay(extension))')
restore_call = CPP.index('RestoreManagedTypeOverlay(', preserve_branch)
suppress_call = CPP.index('SuppressShellTypeOverlay(', preserve_branch)
assert restore_call < suppress_call
assert 'L"ActualDefaultDirect"' in CPP[restore_call:suppress_call]
assert 'L"ActualDefaultSystem"' in CPP[restore_call:suppress_call]
assert 'ReadRegistryDword(HKEY_CURRENT_USER, backup, capturedName.c_str(), captured)' in CPP
assert 'currentRead == ThumbnailRegistryReadResult::Present && current.empty()' in CPP
assert 'if (hadPrevious == 0)' in CPP
assert 'WriteRegistryStringValue(HKEY_CURRENT_USER, userPath, L"TypeOverlay", previous)' in CPP
assert 'DeleteRegistryValue(HKEY_CURRENT_USER, userPath, L"TypeOverlay")' in CPP
assert 'if (!ok) return false;' in CPP

# Other formats retain the v4.5.163 suppression behavior; this fix must not
# broaden into the remaining thumbnail rules.
assert 'L"TypeOverlay", L""' in CPP
assert "'TypeOverlay', '');" not in ISS
assert 'ValueName: "TypeOverlay"; ValueData: ""' not in ISS
assert 'ForceTakeoverTypeOverlay' not in CPP
assert 'BackupAndSuppressModelTypeOverlay' not in ISS
assert 'VerifyProgIdThumbnailOverlaySuppression' not in ISS

# Upgrade migration must clean/restore only Qiewer's legacy empty values while
# preserving later non-empty third-party/default-app policy.
for token in (
    'RestoreLegacyTakeoverTypeOverlay',
    'MigrateLegacyTakeoverTypeOverlay',
    'kUserQiewerProgIdsWithLegacyTypeOverlay',
    'current.empty()',
):
    assert token in CPP, token
for token in (
    'CleanupLegacyEmptyProgIdTypeOverlay',
    'MigrateLegacyProgIdTypeOverlays',
    'RestoreLegacyModelTypeOverlay',
    "(Actual = '')",
):
    assert token in ISS, token

# Program-badge cache/association refresh is a separate path from baked thumbnail
# badge pixel refresh.
assert 'bool RefreshExplorerAssociationOverlays();' in HDR
assert 'RefreshExplorerAssociationOverlays()' in CPP
assert 'SHCNE_ASSOCCHANGED' in CPP
assert '--shell-overlay-refresh-current-view' in MAIN
assert 'QueueAssociationOverlayRefresh' in ISS
assert '--shell-overlay-refresh-current-view' in ISS
assert 'QueueCurrentViewBadgeThumbnailRefresh' in ISS
assert 'if (changed && refreshShell) RefreshExplorerAssociationOverlays();' in CPP
assert '(void)fasticc::SynchronizeThumbnailProgramOverlaysWithWindowsDefaults(true);' in MAIN
assert "--thumbnail-takeover-all --no-shell-refresh" in ISS

# Keep the contract tied to the current repository-level ownership rules without
# depending on legacy prose that expressed the same separation differently.
assert 'Provider 像素、Explorer 缓存、文件关联、ProgID、Thumbnail Handler、Icon Handler、叠加层必须分层取证' in AGENTS
assert '`DefaultIcon`、`IconHandler`、Thumbnail Handler、`TypeOverlay`、`Treatment` 职责独立' in AGENTS
assert '程序小标只服从 Windows 当前真实默认启动程序' in AGENTS

print('PASS: PSD/PSB/AI restore Qiewer-owned TypeOverlay suppression; other formats stay isolated')
