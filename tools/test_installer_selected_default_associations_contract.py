from pathlib import Path
from contract_effective_sources import read_effective_installer


ROOT = Path(__file__).resolve().parents[1]
ISS = read_effective_installer(ROOT)
ASSOCIATIONS = (ROOT / "installer" / "qiewer-associations.ps1").read_text(
    encoding="utf-8-sig"
)


# Selecting a format is a real default-app choice, not only Open With discovery.
assert "勾选的格式将把 Qiewer 设为默认打开程序；未勾选格式保持不变。" in ISS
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
    "CleanupFormalRegistryValues"
)

# Apply and Reconcile act on the selected extensions and roll back partial
# changes to the exact pre-transaction choice and backup state.
for token in (
    "[ValidateSet('Apply', 'Reconcile', 'Restore')]",
    "Get-DesiredChoiceMap",
    "Reconcile-ManagedAssociations",
    "Capture-ReconcileState",
    "Restore-ReconcileState",
    "Set-ExactChoice",
    "UserChoiceBackup",
    "Repair-LegacyBackup",
    "Test-QiewerProgId",
    "Association verification failed",
    "Association restore verification failed",
    "Association removal verification failed",
    "Restore-Choice",
):
    assert token in ASSOCIATIONS, token

reconcile = ASSOCIATIONS[ASSOCIATIONS.index("function Reconcile-ManagedAssociations"):
                         ASSOCIATIONS.index("function Restore-Choice")]
assert "foreach ($extension in $desired.Keys)" in reconcile
assert "Reconcile-UnselectedChoice" not in ASSOCIATIONS
configure = ISS[ISS.index("procedure ConfigureSelectedCapabilities"):
                ISS.index("function VerifyModelThumbnailProviderClass")]
assert "CapabilitiesCleanup" not in configure
assert "RemoveQiewerCapabilityFileAssociations" not in ISS
assert "$current.Present -and (Test-QiewerProgId $current.ProgId)" in ASSOCIATIONS
assert "for ($index = $changed.Count - 1; $index -ge 0; $index--)" in ASSOCIATIONS
assert "Restore-ReconcileState $changed[$index]" in ASSOCIATIONS
assert "Apply is retained as an installer compatibility alias" in ASSOCIATIONS

# Uninstall and rollback use the saved prior choice.
for guessed in ("Photoshop", "Applications\\Photos", "MSEdge", "AppX"):
    assert guessed not in ASSOCIATIONS

assert "catch {\n    # Non-fatal if protected" not in ASSOCIATIONS

# Successful interactive setup stays on the built-in Finish page.
assert "DisableFinishedPage=no" in ISS
assert "FinishedHeadingLabel=安装完成" in ISS
assert "ClickFinish=点击“完成”关闭安装向导。" in ISS
assert "ButtonFinish=完成(&F)" in ISS
assert "[Run]" not in ISS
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
