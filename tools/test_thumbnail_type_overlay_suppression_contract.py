from pathlib import Path
from contract_effective_sources import read_effective_installer

from viewer_app_source import read_viewer_app_main_body

ROOT = Path(__file__).resolve().parents[1]
CPP = (ROOT / "src/thumbnail_registration.cpp").read_text(encoding="utf-8-sig")
HDR = (ROOT / "src/thumbnail_registration.h").read_text(encoding="utf-8-sig")
POLICY = (ROOT / "src/thumbnail_badge_policy.h").read_text(encoding="utf-8-sig")
MAIN = read_viewer_app_main_body(ROOT)
ISS = read_effective_installer(ROOT)
AGENTS = (ROOT / "AGENTS.md").read_text(encoding="utf-8-sig")

# A real default owns the overlay slot. Suppression is restricted to the
# existing no-default policy; nonempty third-party values always win.
assert 'BakedBadgeOwnsProgramOverlay' in POLICY
assert 'IsStableProfessionalFormatBadge' in POLICY
assert '#include "thumbnail_badge_policy.h"' in CPP
assert 'MustPreserveWindowsProgramOverlay' not in CPP
sync = CPP[CPP.index('bool SynchronizeShellTypeOverlayWithActualDefault('):
           CPP.index('bool RestoreActualDefaultOverlayState(')]
actual_branch = sync[sync.index('if (!actualDefault.empty()) {'):sync.index('// Rule 3:')]
assert 'RestoreManagedTypeOverlay(' in actual_branch
assert 'SuppressShellTypeOverlay(' not in actual_branch
suppress = CPP[CPP.index('bool SuppressShellTypeOverlay('):CPP.index('bool RestoreManagedTypeOverlay(')]
assert 'if (currentRead == ThumbnailRegistryReadResult::Present) return true;' in suppress
assert 'ReadRegistryDword(HKEY_CURRENT_USER, backup, capturedName.c_str(), captured)' in CPP
assert 'currentRead == ThumbnailRegistryReadResult::Present && current.empty()' in CPP
assert 'if (hadPrevious == 0)' in CPP
assert 'WriteRegistryStringValue(HKEY_CURRENT_USER, userPath, L"TypeOverlay", previous)' in CPP
assert 'DeleteRegistryValue(HKEY_CURRENT_USER, userPath, L"TypeOverlay")' in CPP
assert 'if (!ok) return false;' in CPP

# Other formats retain their established default-app-aware overlay behavior;
# this TASK must not broaden the professional-format migration into unrelated
# thumbnail rules.
assert 'ActualDefaultProgIdForExtension(extension)' in CPP
assert 'actualDefault.empty()' in CPP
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

# Program-overlay refresh and baked-thumbnail pixel refresh remain separate,
# bounded paths. Explorer is never killed and thumbcache DB files are untouched.
assert 'bool RefreshExplorerAssociationOverlays();' in HDR
assert 'RefreshExplorerAssociationOverlays()' in CPP
assert 'SHCNE_ASSOCCHANGED' in CPP
assert '--shell-overlay-refresh-current-view' in MAIN
assert 'QueueAssociationOverlayRefresh' in ISS
assert '--shell-overlay-refresh-current-view' in ISS
assert 'QueueCurrentViewBadgeThumbnailRefresh' in ISS
assert 'if (changed && refreshShell) RefreshExplorerAssociationOverlays();' in CPP
assert 'fasticc::SynchronizeThumbnailProgramOverlaysWithWindowsDefaults(' in MAIN
assert 'const HWND possibleExplorerSource = CaptureExplorerStartupSource();' in MAIN
wwinmain = MAIN[MAIN.index('int WINAPI wWinMain('):]
assert wwinmain.index('IsRawWorkerInvocation(') < wwinmain.index('CaptureExplorerStartupSource()')
assert wwinmain.index('--qiewer-png-worker') < wwinmain.index('CaptureExplorerStartupSource()')
assert 'SynchronizeThumbnailProgramOverlaysWithWindowsDefaults(' not in wwinmain
assert "--thumbnail-takeover-all --no-shell-refresh" in ISS
assert 'Stop-Process' not in CPP
assert 'thumbcache_*.db' not in CPP

# Keep the contract tied to the repository-level separation of provider pixels,
# thumbnail cache, associations and shell overlay ownership. The old prose that
# made the program badge authoritative for PSD/PSB/AI is intentionally obsolete.
assert 'Provider 像素、Explorer 缓存、文件关联、ProgID、Thumbnail Handler、Icon Handler、叠加层必须分层取证' in AGENTS
assert '`DefaultIcon`、`IconHandler`、Thumbnail Handler、`TypeOverlay`、`Treatment` 职责独立' in AGENTS

print('PASS: actual defaults and nonempty overlays retain ownership; no-default suppression remains bounded')
