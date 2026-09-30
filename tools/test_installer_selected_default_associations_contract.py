from pathlib import Path
from contract_effective_sources import read_effective_installer


ROOT = Path(__file__).resolve().parents[1]
ISS = read_effective_installer(ROOT)
ASSOCIATIONS = (ROOT / "installer" / "qiewer-associations.ps1").read_text(
    encoding="utf-8-sig"
)


# Selecting a format is a real default-app choice, not only Open With discovery.
assert "勾选的格式将把 Qiewer 设为默认打开程序" in ISS
for source in (
    'Source: "qiewer-associations.ps1"',
    'Source: "..\\third_party\\PS-SFTA\\SFTA.ps1"',
    'Source: "..\\third_party\\PS-SFTA\\LICENSE"',
):
    assert source in ISS, source

assert "ApplySelectedUserChoiceAssociations" in ISS
assert "RestoreUserChoiceAssociations" in ISS
assert "ExrExtensions := '.exr'" in ISS
assert "RunUserChoiceAssociationAction('Apply', Parameters)" in ISS
assert "RunUserChoiceAssociationAction('Restore', '')" in ISS

post_install = ISS[ISS.index("procedure CurStepChanged"): ISS.index("function RestoreThumbnailHandlers")]
assert post_install.index("ConfigureSelectedCapabilities;") < post_install.index(
    "ApplySelectedUserChoiceAssociations"
)
assert post_install.index("ApplySelectedUserChoiceAssociations") < post_install.index(
    "InstallThumbnailProvider"
)

uninstall = ISS[ISS.index("procedure CurUninstallStepChanged"):]
assert uninstall.index("RestoreUserChoiceAssociations") < uninstall.index(
    "RegDeleteKeyIncludingSubkeys(HKLM, 'Software\\Qiewer')"
)

# Apply is now a compatibility alias for one desired-state reconcile authority.
# The authority must cover both selected and historically Qiewer-owned unchecked
# extensions, preserve newer third-party choices, and roll back partial changes
# to the exact pre-transaction choice/backup state.
for token in (
    "[ValidateSet('Apply', 'Reconcile', 'Restore')]",
    "Get-DesiredChoiceMap",
    "Get-ReconcileExtensionSet",
    "Reconcile-ManagedAssociations",
    "Capture-ReconcileState",
    "Restore-ReconcileState",
    "Set-ExactChoice",
    "Reconcile-UnselectedChoice",
    "UserChoiceBackup",
    "Repair-LegacyBackup",
    "Test-QiewerProgId",
    "Association verification failed",
    "Association restore verification failed",
    "Association removal verification failed",
    "Restore-Choice",
):
    assert token in ASSOCIATIONS, token

assert "foreach ($extension in $extensions)" in ASSOCIATIONS
assert "$desired.ContainsKey($extension)" in ASSOCIATIONS
assert "$current.Present -and (Test-QiewerProgId $current.ProgId)" in ASSOCIATIONS
assert "for ($index = $changed.Count - 1; $index -ge 0; $index--)" in ASSOCIATIONS
assert "Restore-ReconcileState $changed[$index]" in ASSOCIATIONS
assert "Apply is retained as an installer compatibility alias" in ASSOCIATIONS

# Never invent a replacement default app when Qiewer is unchecked. Only an
# exact trusted backup may be restored; otherwise an existing Qiewer UserChoice
# is removed and unrelated third-party choices stay untouched.
for guessed in ("Photoshop", "Applications\\Photos", "MSEdge", "AppX"):
    assert guessed not in ASSOCIATIONS

assert "catch {\n    # Non-fatal if protected" not in ASSOCIATIONS

# Post-install auto-launch contract: installer must not auto-launch Qiewer upon completion
assert "DisableFinishedPage=yes" in ISS
assert "ssDone" not in post_install
assert "--post-install-default-apps" not in post_install
main_text = (ROOT / "src/main.cpp").read_text(encoding="utf-8")
settings_text = (ROOT / "src/settings.cpp").read_text(encoding="utf-8")
assert "--post-install-default-apps" in main_text
assert "SetPostInstallDefaultApps" in main_text
assert "postInstallDefaultApps_" in main_text
assert "ms-settings:defaultapps?registeredAppMachine=Qiewer" in settings_text

# Ready-page format summary and post-install feedback contract
assert "function UpdateReadyMemo" in ISS
assert "关联默认打开格式：" in ISS
assert "SetInstallProgressStatus" in ISS
assert "正在配置默认打开程序..." in ISS
assert "正在注册缩略图服务组件..." in ISS
assert "正在配置缩略图接管策略..." in ISS
assert "正在刷新系统视图与角标缓存..." in ISS

# Classes root association and rollback contract
assert "Get-CurrentClassChoice" in ASSOCIATIONS
assert "Set-ClassChoice" in ASSOCIATIONS
assert "ClassPresent" in ASSOCIATIONS
assert "ClassProgId" in ASSOCIATIONS

# Existing matching associations short-circuit pre-check contract
assert "$currentChoice = Get-CurrentChoice $Extension" in ASSOCIATIONS
assert "$currentClass = Get-CurrentClassChoice $Extension" in ASSOCIATIONS
assert "$currentChoice.ProgId.Equals($ProgId" in ASSOCIATIONS
assert "$currentClass.ProgId.Equals($ProgId" in ASSOCIATIONS

# UserChoiceLatest cleanup contract for Windows 11 24H2/25H2
assert "DeleteCurrentUserTree" in ASSOCIATIONS
assert "UserChoiceLatest" in ASSOCIATIONS

print("PASS: selected installer formats reconcile verified UserChoice defaults with exact rollback and third-party preservation")
